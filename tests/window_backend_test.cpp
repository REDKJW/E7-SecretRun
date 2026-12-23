#include "windows_backend.h"
#include "recognition.h"
#include "shop_layout.h"
#include "automatic_shop.h"
#include "diagnostic_log.h"
#include "diagnostic_settings.h"
#include "diagnostic_timing.h"
#include "overseer.h"

#include <dwmapi.h>
#include <windowsx.h>
#include <winrt/base.h>

#include <iostream>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {

constexpr wchar_t class_name[] = L"SecretShopBackendFixture";
constexpr BYTE target_red = 40;
constexpr BYTE target_green = 90;
constexpr BYTE target_blue = 160;
constexpr COLORREF target_color = RGB(target_red, target_green, target_blue);
constexpr COLORREF cover_color = RGB(160, 90, 40);

void check(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

LRESULT CALLBACK handle_message(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_NCCREATE) {
        const auto* creation = reinterpret_cast<const CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(creation->lpCreateParams));
    }
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        const auto dc = BeginPaint(window, &paint);
        const auto color = static_cast<COLORREF>(GetWindowLongPtrW(window, GWLP_USERDATA));
        const auto brush = CreateSolidBrush(color);
        FillRect(dc, &paint.rcPaint, brush);
        DeleteObject(brush);
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcW(window, message, wp, lp);
}

class FixtureWindow {
public:
    FixtureWindow(HINSTANCE instance, COLORREF color, DWORD style = WS_POPUP) {
        RECT area{};
        check(SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0) != FALSE, "Could not read work area");
        handle = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, class_name, L"Secret Shop Test Fixture",
                                style, area.left + 32, area.top + 32, 320, 240, nullptr, nullptr, instance,
                                reinterpret_cast<void*>(static_cast<std::uintptr_t>(color)));
        check(handle != nullptr, "Could not create fixture window");
    }

    ~FixtureWindow() { DestroyWindow(handle); }
    FixtureWindow(const FixtureWindow&) = delete;
    FixtureWindow& operator=(const FixtureWindow&) = delete;

    HWND handle;
};

void verify_exact_client_resize(HINSTANCE instance) {
    FixtureWindow window(instance, target_color, WS_OVERLAPPEDWINDOW);
    const auto foreground = GetForegroundWindow();
    RECT before{}, after{};
    check(GetWindowRect(window.handle, &before), "Could not measure the original fixture position");
    for (const auto requested : {SIZE{280, 150}, SIZE{763, 429}, SIZE{763, 429}, SIZE{280, 150}}) {
        const auto actual = desktop::set_window_client_size(window.handle, requested);
        check(actual.cx == requested.cx && actual.cy == requested.cy, "The exact client resize did not reach its target");
        check(GetWindowRect(window.handle, &after) && before.left == after.left && before.top == after.top,
              "Resizing the fixture changed its position");
    }
    check(GetForegroundWindow() == foreground, "Resizing the fixture changed focus");
}

void verify_messages(HWND window, bool interactive = false) {
    const auto foreground = GetForegroundWindow();
    POINT cursor_before{}, cursor_after{};
    const bool cursor_available = GetCursorPos(&cursor_before) != FALSE;
    check(!interactive || cursor_available, "Could not read initial cursor position");
    POINT point{23, 45};
    auto screen_point = point;
    check(ClientToScreen(window, &screen_point) != FALSE, "Could not translate client coordinates");
    desktop::post_click(window, point);
    desktop::post_wheel(window, point, WHEEL_DELTA);
    desktop::post_wheel(window, point, -WHEEL_DELTA);

    std::vector<UINT> messages;
    std::vector<short> wheel_deltas;
    MSG result{};
    while (PeekMessageW(&result, window, WM_MOUSEFIRST, WM_MOUSELAST, PM_REMOVE)) {
        messages.push_back(result.message);
        const bool is_wheel = result.message == WM_MOUSEWHEEL;
        const auto expected = is_wheel ? screen_point : point;
        check(GET_X_LPARAM(result.lParam) == expected.x && GET_Y_LPARAM(result.lParam) == expected.y,
              "Wrong mouse coordinates");
        if (is_wheel) {
            wheel_deltas.push_back(GET_WHEEL_DELTA_WPARAM(result.wParam));
        }
        check(result.message != WM_LBUTTONDOWN || result.wParam == MK_LBUTTON, "Missing pressed button flag");
    }
    check(messages == std::vector<UINT>{WM_MOUSEMOVE, WM_LBUTTONDOWN, WM_LBUTTONUP, WM_MOUSEWHEEL, WM_MOUSEWHEEL},
          "Wrong mouse message sequence");
    check(wheel_deltas == std::vector<short>{WHEEL_DELTA, -WHEEL_DELTA}, "Wrong wheel directions");
    check(!cursor_available || (GetCursorPos(&cursor_after) != FALSE && cursor_before.x == cursor_after.x &&
                                  cursor_before.y == cursor_after.y), "Cursor changed during the check");
    check(GetForegroundWindow() == foreground, "Foreground window changed during the check");

    const POINT end{point.x, point.y + 120};
    desktop::post_drag(window, point, end, {});
    messages.clear();
    std::size_t drag_steps = 0;
    while (PeekMessageW(&result, window, WM_MOUSEFIRST, WM_MOUSELAST, PM_REMOVE)) {
        messages.push_back(result.message);
        if (result.message == WM_MOUSEMOVE && result.wParam == MK_LBUTTON) {
            ++drag_steps;
        }
        if (result.message == WM_LBUTTONUP) {
            check(GET_X_LPARAM(result.lParam) == end.x && GET_Y_LPARAM(result.lParam) == end.y,
                  "Wrong drag endpoint");
        }
    }
    check(messages.size() >= 4 && messages[0] == WM_MOUSEMOVE && messages[1] == WM_LBUTTONDOWN &&
              messages.back() == WM_LBUTTONUP && drag_steps > 0, "Wrong drag message sequence");
    check(GetForegroundWindow() == foreground, "Foreground window changed during the drag");
}

void verify_covered_capture(HINSTANCE instance, HWND target, const wchar_t* png_path) {
    FixtureWindow cover(instance, cover_color);
    check(SetWindowPos(target, HWND_TOP, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE | SWP_SHOWWINDOW),
          "Could not show capture target");
    UpdateWindow(target);
    check(SetWindowPos(cover.handle, HWND_TOPMOST, 0, 0, 0, 0,
                       SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE | SWP_SHOWWINDOW),
          "Could not show cover");
    UpdateWindow(cover.handle);
    winrt::check_hresult(DwmFlush());
    POINT center{160, 120};
    check(ClientToScreen(target, &center) && WindowFromPoint(center) == cover.handle,
          "The fixture is not covered at its center");

    desktop::WindowCapture capture(target);
    const auto frame = capture.capture();
    check(frame.width == 320 && frame.height == 240, "Captured incorrect fixture dimensions");
    const auto index = (static_cast<std::size_t>(frame.width) * 120 + 160) * 4;
    check(frame.bgra[index] == target_blue && frame.bgra[index + 1] == target_green &&
              frame.bgra[index + 2] == target_red,
          "Captured pixel does not belong to the covered window");
    desktop::save_png(frame, png_path);
    verify_messages(target, true);
    const auto resized = desktop::fit_window(target, {160, 160});
    check(resized.cx == 160 && resized.cy == 120, "Window resize did not preserve the client aspect ratio");
}

void verify_recognition() {
    desktop::Frame sample{64, 48, {0, 0, 64, 48}, std::vector<std::uint8_t>(64 * 48 * 4)};
    auto moved = sample;
    const auto paint = [](desktop::Frame& frame, int left, int top) {
        for (int y = 0; y < 9; ++y) {
            for (int x = 0; x < 11; ++x) {
                const auto index = (static_cast<std::size_t>(top + y) * frame.width + left + x) * 4;
                frame.bgra[index] = static_cast<std::uint8_t>(35 + (x * 97 + y * 37 + x * y * 23) % 180);
                frame.bgra[index + 1] = static_cast<std::uint8_t>(25 + (x * 63 + y * 117 + x * y * 19) % 190);
                frame.bgra[index + 2] = static_cast<std::uint8_t>(40 + (x * 41 + y * 59 + x * y * 31) % 170);
            }
        }
    };
    paint(sample, 4, 7);
    paint(moved, 26, 13);
    const auto reference = recognition::make_template(sample, {4, 7, 15, 16});
    const auto result = recognition::find(moved, reference, moved.client_area);
    check(result && result->bounds.left == 26 && result->bounds.top == 13 && result->similarity == 1.0,
          "Recognition did not locate a shifted reference image");
    check(!recognition::find(moved, reference, {0, 0, 25, 40}), "Recognition ignored the slot bounds");
    check(!recognition::find(moved, reference, {24, 14, 64, 48}), "Recognition accepted an incomplete reference");

    auto scaled = sample;
    for (int y = 0; y < 18; ++y) {
        for (int x = 0; x < 22; ++x) {
            const auto origin = (static_cast<std::size_t>(7 + y / 2) * sample.width + 4 + x / 2) * 4;
            const auto target = (static_cast<std::size_t>(22 + y) * scaled.width + 32 + x) * 4;
            for (std::size_t channel = 0; channel < 3; ++channel) {
                scaled.bgra[target + channel] = static_cast<std::uint8_t>(std::min(255, sample.bgra[origin + channel] + 20));
            }
        }
    }
    const RECT search{32, 22, 54, 40};
    const auto tolerant = recognition::find_scaled(scaled, reference, search, 2.0, 0.90);
    check(tolerant && EqualRect(&tolerant->bounds, &search), "Scaled reference failed at the lower score threshold");
    check(!recognition::find_scaled(scaled, reference, search, 2.0, 0.98), "Above-threshold score was not required");
}

desktop::Frame read_fixture(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::array<std::int32_t, 6> header{};
    file.read(reinterpret_cast<char*>(header.data()), sizeof(header));
    check(file.good() && header[0] > 0 && header[0] <= 4096 && header[1] > 0 && header[1] <= 2160,
          "Could not read layout fixture header");
    desktop::Frame frame{header[0], header[1], {header[2], header[3], header[4], header[5]},
                         std::vector<std::uint8_t>(static_cast<std::size_t>(header[0]) * header[1] * 4)};
    file.read(reinterpret_cast<char*>(frame.bgra.data()), static_cast<std::streamsize>(frame.bgra.size()));
    check(file.good(), "Missing layout fixture pixels");
    return frame;
}

void verify_shop_images(const std::filesystem::path& path, const shop_layout::Assets& assets) {
    using enum shop::Item;
    const auto top = read_fixture(path / L"layout-top.bgra");
    const auto upper = shop_layout::locate_rows(top, assets, shop::Edge::top);
    const auto refresh_button = shop_layout::locate_reroll_button(top, assets);
    check(refresh_button && PtInRect(&*refresh_button, {185, 490}) && !shop_layout::locate_reroll_confirmation(top, assets),
          "Normal shop did not identify only the immediate refresh button");
    check(!shop_layout::locate_purchase(top, assets), "A green list button was mistaken for a purchase confirmation");
    for (int i = 0; i < 4; ++i) {
        check(upper[i] && upper[i]->buy_button, "A fully visible top slot was not mapped to its button");
        check(upper[i]->item_image.left < upper[i]->buy_button->left, "Wrong shop columns");
        check(!shop_layout::match_item(top, assets, mystic_bookmark, upper[i]->item_image, 0.88) &&
                  !shop_layout::match_item(top, assets, covenant_bookmark, upper[i]->item_image, 0.88),
              "A non-bookmark top item was incorrectly accepted at the default threshold");
    }
    check(!upper[4] && !upper[5], "A cropped or hidden top slot was accepted");
    check(!shop_layout::locate_rows(top, assets, shop::Edge::bottom)[5], "Top frame was accepted as slot six");
    check(shop_layout::same_list_end(top, top, assets, shop::Edge::top), "A stationary top page was not confirmed");

    auto one_row_short = top;
    const auto pitch = upper[1]->item_image.top - upper[0]->item_image.top;
    const auto left = upper[0]->item_image.left;
    const auto right = upper[0]->buy_button->right;
    const auto width = static_cast<std::size_t>(right - left) * 4;
    for (auto y = upper[0]->item_image.top - 4; y + pitch < top.client_area.bottom; ++y) {
        const auto destination = (static_cast<std::size_t>(y) * top.width + left) * 4;
        const auto source = destination + static_cast<std::size_t>(pitch) * top.width * 4;
        std::copy_n(top.bgra.begin() + source, width, one_row_short.bgra.begin() + destination);
    }
    const auto shifted_rows = shop_layout::locate_rows(one_row_short, assets, shop::Edge::top);
    check(shifted_rows[0] && shifted_rows[0]->buy_button && shifted_rows[3],
          "The one-row offset fixture no longer aliases the top button grid");
    check(!shop_layout::same_list_end(one_row_short, top, assets, shop::Edge::top),
          "The first actual row was not distinguished from a page offset by one row");

    const auto bottom = read_fixture(path / L"layout-bottom.bgra");
    const auto lower = shop_layout::locate_rows(bottom, assets, shop::Edge::bottom);
    check(shop_layout::changed_visible_items(top, top, assets) == 0 &&
          shop_layout::changed_visible_items(top, bottom, assets).value_or(0) >= 2,
          "New-list verification did not distinguish the original list from changed rows across scroll positions");
    check(!lower[0] && !lower[1], "A cropped or hidden bottom slot was accepted");
    for (int i = 2; i < 6; ++i) {
        check(lower[i] && lower[i]->buy_button, "A fully visible bottom slot was not mapped to its button");
    }
    check(shop_layout::same_list_end(bottom, bottom, assets, shop::Edge::bottom),
          "A stationary bottom page was not confirmed");
    auto matching_bottom = bottom;
    auto offset_bottom = bottom;
    for (const auto slot : {2, 3}) {
        const auto source = upper[slot]->item_image;
        const auto dest = lower[slot]->item_image;
        for (auto y = dest.top; y < dest.bottom; ++y) {
            for (auto x = dest.left; x < dest.right; ++x) {
                const auto source_x = source.left + (x - dest.left) * (source.right - source.left) / (dest.right - dest.left);
                const auto source_y = source.top + (y - dest.top) * (source.bottom - source.top) / (dest.bottom - dest.top);
                const auto from = (static_cast<std::size_t>(source_y) * top.width + source_x) * 4;
                const auto to = (static_cast<std::size_t>(y) * bottom.width + x) * 4;
                std::copy_n(top.bgra.begin() + from, 4, matching_bottom.bgra.begin() + to);
                const auto shifted = to + (8 * static_cast<std::size_t>(bottom.width) + 3) * 4;
                std::copy_n(top.bgra.begin() + from, 4, offset_bottom.bgra.begin() + shifted);
            }
        }
    }
    check(shop_layout::changed_visible_items(top, matching_bottom, assets) == 0 &&
          shop_layout::changed_visible_items(one_row_short, matching_bottom, assets).value_or(0) > 0,
          "Comparing slots three and four did not distinguish the actual top from a one-row offset");
    const auto offset_overlap = shop_layout::compare_scroll_overlap(top, offset_bottom, assets);
    check(shop_layout::changed_visible_items(top, offset_bottom, assets).value_or(0) > 0 &&
          offset_overlap && offset_overlap->matches(),
          "A few pixels of icon displacement should not make the same stock disagree");
    const auto wrong_overlap = shop_layout::compare_scroll_overlap(one_row_short, matching_bottom, assets);
    check(wrong_overlap && !wrong_overlap->matches(),
          "Allowing small icon offsets must not hide a one-row scroll error");
    auto last_sold = bottom;
    const auto sold_button = *lower[5]->buy_button;
    for (long y = sold_button.top; y < sold_button.bottom; ++y) {
        const auto start = (static_cast<std::size_t>(y) * last_sold.width + sold_button.left) * 4;
        std::fill_n(last_sold.bgra.begin() + start, (sold_button.right - sold_button.left) * 4, std::uint8_t{});
    }
    const auto lower_sold = shop_layout::locate_rows(last_sold, assets, shop::Edge::bottom);
    check(lower_sold[4] && lower_sold[4]->buy_button && lower_sold[5] && !lower_sold[5]->buy_button,
          "Sold slot six incorrectly shifted or hid slot five in the bottom layout");

    const auto reported = read_fixture(path / L"layout-reported-bottom.bgra");
    const auto reported_rows = shop_layout::locate_rows(reported, assets, shop::Edge::bottom);
    check(reported_rows[5] && reported_rows[5]->buy_button &&
          PtInRect(&*reported_rows[5]->buy_button, {565, 338}), "The reported screenshot did not locate slot six's button");

    const auto modal = read_fixture(path / L"layout-modal.bgra");
    const auto dialog = shop_layout::locate_purchase(modal, assets);
    check(dialog && PtInRect(&dialog->confirm_button, {551, 333}) && PtInRect(&dialog->item_image, {361, 224}),
          "Attached purchase dialog did not map its icon and green confirmation button");
    check(!shop_layout::locate_reroll_confirmation(modal, assets), "Purchase was mistaken for an immediate refresh confirmation");
    check(!shop_layout::match_item(modal, assets, mystic_bookmark, dialog->item_image, 0.88) &&
              !shop_layout::match_item(modal, assets, covenant_bookmark, dialog->item_image, 0.88),
          "Equipment in the attached confirmation was accepted as a bookmark");

    const auto positive = read_fixture(path / L"layout-modal-mystic.bgra");
    const auto candidate = shop_layout::match_item(positive, assets, mystic_bookmark, dialog->item_image, 0.88);
    check(candidate && PtInRect(&candidate->bounds, {360, 225}), "A resized medal in a confirmation did not match");

    const auto small_dialog = read_fixture(path / L"layout-reported-purchase-763.bgra");
    const auto small_purchase = shop_layout::locate_purchase(small_dialog, assets);
    check(small_purchase && PtInRect(&small_purchase->confirm_button, {487, 303}) &&
          !PtInRect(&small_purchase->confirm_button, {286, 303}),
          "The reported 763 x 429 dialog did not isolate the green purchase button");
    check(shop_layout::match_item(small_dialog, assets, covenant_bookmark, small_purchase->item_image,
                                 shop_layout::default_item_similarity).has_value(),
          "The reported 763 x 429 dialog did not recognize the Covenant Bookmark");

    const auto inventory = read_fixture(path / L"layout-inventory.bgra");
    const auto medal = shop_layout::match_item(inventory, assets, mystic_bookmark, {271, 72, 329, 130}, 0.88);
    const auto bookmark = shop_layout::match_item(inventory, assets, covenant_bookmark, {131, 257, 191, 315}, 0.88);
    check(medal && bookmark, "Could not locate both attached inventory icons");
    std::cout << "Inventory similarities " << medal->similarity << ", " << bookmark->similarity
              << "; resized confirmation " << candidate->similarity << '\n';

    const auto refresh = read_fixture(path / L"layout-reroll.bgra");
    const auto confirm = shop_layout::locate_reroll_confirmation(refresh, assets);
    check(confirm && PtInRect(&*confirm, {519, 350}) && !PtInRect(&*confirm, {364, 350}),
          "Attached immediate refresh confirmation did not locate the blue confirmation separately from cancel");
    check(!shop_layout::is_shop(refresh, assets) && !shop_layout::locate_purchase(refresh, assets) &&
              !shop_layout::locate_reroll_button(refresh, assets),
          "An immediate refresh confirmation was mistaken for a regular purchase or refresh entry button");

    const auto plan_top = read_fixture(path / L"layout-plan-top.bgra");
    const auto plan_bottom = read_fixture(path / L"layout-plan-bottom.bgra");
    const auto rows_top = shop_layout::locate_rows(plan_top, assets, shop::Edge::top);
    const auto rows_bottom = shop_layout::locate_rows(plan_bottom, assets, shop::Edge::bottom);
    check(rows_top[1] && rows_top[1]->buy_button && rows_bottom[4] && rows_bottom[4]->buy_button &&
          shop_layout::match_item(plan_top, assets, covenant_bookmark, rows_top[1]->item_image, 0.88) &&
          shop_layout::match_item(plan_bottom, assets, mystic_bookmark, rows_bottom[4]->item_image, 0.88),
          "The ordered purchase fixtures did not recognize the two items in their canonical views");
}

void verify_slot_choice() {
    using enum shop::Item;
    using enum shop::Edge;
    shop::Slots upper{};
    shop::Slots lower{};
    lower[5] = mystic_bookmark;
    check(shop_layout::choose_slot(lower, 0) == 5, "The only buyable slot six did not replace the unavailable default slot one");
    check(!shop_layout::choose_slot(lower, 0, false), "An explicit slot selection was silently replaced");
    lower[4] = covenant_bookmark;
    check(!shop_layout::choose_slot(lower, 0) && shop_layout::choose_slot(lower, 5) == 5,
          "Multiple available slots should respect an explicit valid selection");
    upper[1] = covenant_bookmark;
    upper[4] = covenant_bookmark;
    lower[1] = mystic_bookmark;
    lower[4] = mystic_bookmark;
    lower[5] = other;
    const auto plan = shop_layout::purchase_plan(upper, lower);
    check(plan.size() == 2 && plan[0].index == 1 && plan[0].edge == top && plan[0].item == covenant_bookmark &&
          plan[1].index == 4 && plan[1].edge == bottom && plan[1].item == mystic_bookmark,
          "Expected slot two from top followed by slot five from bottom, ignoring noncanonical detections");
}

void verify_automatic_order() {
    using namespace automatic_shop;
    const shop_layout::PurchaseTarget medal{5, shop::Item::mystic_bookmark, shop::Edge::bottom};
    const shop_layout::PurchaseTarget bookmark{1, shop::Item::covenant_bookmark, shop::Edge::top};
    std::vector<Stage> history;
    int refresh_calls = 0;
    PurchaseCounts displayed;
    const auto record = [&](Stage stage, std::size_t, std::optional<std::size_t>) { history.push_back(stage); };
    const auto ok = [] { return Step{true, {}}; };
    Actions actions{
        [&] { return Scan{std::vector{bookmark, medal}, {}}; },
        [](const auto&) { return Step{true, {}}; },
        [&](const auto& receipts) {
            check(receipts.size() == 2 && receipts[1].index == 5, "Overseer did not receive the claimed purchase");
            return Step{false, L"remaining medal", 5};
        },
        [&] { ++refresh_calls; return Step{true, {}}; }, ok, ok, record, {},
        [&](PurchaseCounts counts) { displayed = counts; }
    };
    const auto blocked = run(actions, {}, 1);
    check(blocked.rounds == 0 && blocked.purchases == 1 && blocked.refreshes == 0 &&
          blocked.items == PurchaseCounts{5, 0} && displayed == blocked.items &&
          blocked.reason == L"remaining medal" && refresh_calls == 0 &&
          history == std::vector{Stage::scanning, Stage::buying, Stage::buying, Stage::checking},
          "An overseer veto failed to stop refresh or rolled back the wrong count");

    int scans = 0;
    history.clear();
    actions.scan = [&] {
        return ++scans <= 2 ? Scan{std::vector{medal}, {}} : Scan{std::nullopt, L"missing frame"};
    };
    actions.verify = [](const auto& receipts) {
        check(receipts.size() == 1, "A prior round's receipt leaked into a new round");
        return Step{true, {}};
    };
    const auto repeated = run(actions, {});
    check(repeated.rounds == 2 && repeated.refreshes == 2 && repeated.purchases == 2 && repeated.items.mystic == 100 &&
          refresh_calls == 2 && repeated.reason == L"missing frame" &&
          history == std::vector{Stage::scanning, Stage::buying, Stage::checking, Stage::opening_refresh,
                                 Stage::confirming_refresh, Stage::checking_new_list, Stage::scanning, Stage::buying,
                                 Stage::checking, Stage::opening_refresh, Stage::confirming_refresh,
                                 Stage::checking_new_list, Stage::scanning},
          "Automatic mode did not alternate purchase, verify and refresh, or failed to stop without a frame");

    std::stop_source stop;
    actions.scan = [] { return Scan{std::vector<shop_layout::PurchaseTarget>{}, {}}; };
    actions.verify = [&](const auto&) { stop.request_stop(); return Step{true, {}}; };
    check(run(actions, stop.get_token()).refreshes == 0 && refresh_calls == 2,
          "Stop requested during verification still allowed an immediate refresh");

    actions.scan = [&] { return Scan{std::vector{medal}, {}}; };
    actions.verify = [](const auto&) { return Step{true, {}}; };
    for (const auto limit : std::array<std::size_t, 2>{1, 2}) {
        history.clear();
        const auto before = refresh_calls;
        const auto limited = run(actions, {}, limit);
        check(limited.rounds == limit && limited.purchases == limit && limited.refreshes == limit &&
              refresh_calls - before == static_cast<int>(limit) && history.back() == Stage::checking_new_list,
              "Each finite round must include refresh and new-list verification");
    }

    history.clear();
    actions.scan = [&] { return Scan{std::vector{bookmark, medal}, {}}; };
    actions.verify = {};
    const auto runner = run(actions, {}, 1, runner_stages);
    check(runner.rounds == 1 && runner.refreshes == 1 && runner.purchases == 2 &&
          runner.items.covenant / covenant_per_purchase == 1 && runner.items.mystic / mystic_per_purchase == 1 &&
          history == std::vector{Stage::scanning, Stage::buying, Stage::buying, Stage::opening_refresh,
                                 Stage::confirming_refresh, Stage::checking_new_list},
          "Runner must scan, buy, and verify new stock without an overseer callback");

    history.clear();
    constexpr Selection refresh_only{false, false, false, true, true, true};
    const auto isolated = run(actions, {}, 1, refresh_only);
    check(isolated.rounds == 1 && isolated.refreshes == 1 && isolated.items == PurchaseCounts{} &&
          history == std::vector{Stage::opening_refresh, Stage::confirming_refresh, Stage::checking_new_list},
          "Refresh-only testing ran a disabled scan, purchase, or audit");

    history.clear();
    constexpr Selection confirm_only{false, false, false, false, true, false};
    const auto confirm = run(actions, {}, 1, confirm_only);
    check(confirm.rounds == 1 && confirm.refreshes == 0 && history == std::vector{Stage::confirming_refresh},
          "Checking only confirm also opened or verified the refresh");

    history.clear();
    check(run(actions, {}, 1, {}).rounds == 0 && history.empty(), "An empty stage selection started work");

    constexpr Selection purchase_only{false, true, false, false, false, false};
    actions.use_saved_plan = [&] { return Scan{std::vector{bookmark, medal}, {}}; };
    const auto saved = run(actions, {}, 1, purchase_only);
    check(saved.rounds == 1 && saved.items == PurchaseCounts{5, 50} && displayed == saved.items &&
          history == std::vector{Stage::buying, Stage::buying},
          "Purchase-only should honor the saved plan and update both counters");
}

void verify_diagnostic_timing() {
    using namespace std::chrono_literals;
    using namespace diagnostic_timing;
    const auto& reroll = fields[static_cast<std::size_t>(Stage::before_reroll_confirm)];
    check(parse(reroll, L"") == Setting{750ms, true} && parse(reroll, L"  ") == Setting{750ms, true} &&
          parse(reroll, L"0") == Setting{0ms, false} && parse(reroll, L" 1200 ") == Setting{1200ms, false},
          "Blank timing must use the default and explicit zero must remain zero");
    check(!parse(reroll, L"-1") && !parse(reroll, L"750 ms") && !parse(reroll, L"4294967296"),
          "An invalid delay value was accepted");

    std::vector<int> events;
    int observations = 0;
    const auto start = std::chrono::steady_clock::now();
    const auto fresh = observe_after_wait([&] {
        events.push_back(1);
        return std::optional<int>(++observations);
    }, [&] { events.push_back(2); return wait(35ms, {}); });
    check(fresh == 2 && events == std::vector{1, 2, 1} && std::chrono::steady_clock::now() - start >= 35ms,
          "A confirmation was accepted without waiting and using a fresh observation");

    observations = 0;
    const auto disappeared = observe_after_wait([&]() -> std::optional<int> {
        if (++observations == 1) {
            return 1;
        }
        return {};
    }, [] { return true; });
    check(!disappeared, "A confirmation that disappeared during the delay was accepted");

    std::stop_source stop;
    std::jthread cancel([&] { std::this_thread::sleep_for(25ms); stop.request_stop(); });
    observations = 0;
    const auto cancel_start = std::chrono::steady_clock::now();
    const auto cancelled = observe_after_wait([&] { return std::optional<int>(++observations); },
                                               [&] { return wait(5s, stop.get_token()); });
    check(!cancelled && observations == 1 && std::chrono::steady_clock::now() - cancel_start < 2s,
          "Stop during the delay failed to cancel the fresh confirmation check promptly");
}

void verify_diagnostic_log() {
    const auto file = std::filesystem::temp_directory_path() /
        (L"secret-shop-log-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L".log");
    constexpr std::wstring_view wait = L"리롤 확인창 → 클릭 대기 · 1000 ms";
    constexpr std::wstring_view sent = L"리롤 확인 클릭 전송";
    std::size_t displayed = 0;
    {
        RunLog log(file);
        log.add(wait);
        const auto visible = log.read(displayed);
        check(visible && visible->find(wait) != std::wstring::npos && !log.read(displayed),
              "The actual execution delay was not available in the live log view");
    }
    RunLog next_session(file);
    next_session.add(sent);
    std::string bytes;
    {
        std::ifstream input(file, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }
    std::filesystem::remove(file);
    const auto earlier = bytes.find(winrt::to_string(wait));
    const auto later = bytes.find(winrt::to_string(sent));
    check(earlier != std::string::npos && later != std::string::npos && earlier < later,
          "The previous session's UTF-8 timing log was not preserved when adding a new event");
}

void verify_preferences() {
    using namespace std::chrono_literals;
    const auto folder = std::filesystem::temp_directory_path() /
        (L"secret-shop-settings-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    const auto file = folder / L"settings.ini";
    check(!diagnostic_settings::load(file), "A missing settings file incorrectly returned a saved profile");

    diagnostic_settings::Values first;
    first.timing[1] = {0ms, false};
    first.timing[4] = {200ms, false};
    first.overseer_percent = 93;
    diagnostic_settings::save(file, first);
    check(diagnostic_settings::load(file) == first, "Saved default, explicit zero, or overseer percentage did not round-trip");

    auto replacement = first;
    replacement.timing[1] = diagnostic_timing::defaults()[1];
    replacement.timing[2] = {350ms, false};
    replacement.overseer_percent = 90;
    diagnostic_settings::save(file, replacement);
    check(diagnostic_settings::load(file) == replacement, "A second save did not replace the previous preferences");

    auto invalid = replacement;
    invalid.overseer_percent = 101;
    bool rejected = false;
    try {
        diagnostic_settings::save(file, invalid);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    check(rejected && diagnostic_settings::load(file) == replacement, "An invalid save changed the last valid preferences");
    std::filesystem::remove(file);
    std::filesystem::remove(folder);
}

void verify_overseer(const std::filesystem::path& path, const shop_layout::Assets& assets) {
    constexpr auto threshold = shop_layout::default_item_similarity;
    const auto normal = read_fixture(path / L"layout-top.bgra");
    const auto start = std::chrono::steady_clock::now();
    const auto empty = overseer::inspect(normal, assets, shop::Edge::top, {}, threshold);
    const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::cout << "Independent list audit " << elapsed << " ms on the actual top capture\n";
    if (empty.match) {
        std::cout << "Unexpected audit match: " << empty.match->similarity << " at " << empty.match->bounds.left
                  << ',' << empty.match->bounds.top << '\n';
    }
    check(empty.state == overseer::State::clear, "A non-bookmark was accepted while auditing the unmodified shop");

    auto shifted = read_fixture(path / L"layout-overseer-shifted.bgra");
    check(overseer::same_list_view(normal, normal) && !overseer::same_list_view(normal, shifted),
          "A changed list reused the prior verification");
    const auto rows = shop_layout::locate_rows(shifted, assets, shop::Edge::top);
    const auto area = rows[1]->item_image;
    check(!shop_layout::match_item(shifted, assets, shop::Item::covenant_bookmark, area, threshold),
          "The shifted fixture should fall outside the regular item region");
    const std::array receipts{shop_layout::PurchaseTarget{1, shop::Item::covenant_bookmark, shop::Edge::top}};
    const auto report = overseer::inspect(shifted, assets, shop::Edge::top, receipts, threshold);
    check(report.state == overseer::State::item_remaining && report.slot == 1 && report.match &&
          report.match->bounds.left >= area.right, "Audit missed the shifted bookmark after a claimed purchase");
    check(overseer::inspect(shifted, assets, shop::Edge::top, receipts, 1.0).state == overseer::State::clear,
          "A user-defined stricter overseer threshold was silently capped at the old shared threshold");
    const automatic_shop::Actions simulate{
        [] { return automatic_shop::Scan{std::vector<shop_layout::PurchaseTarget>{}, {}}; },
        [](const auto&) { throw std::runtime_error("Missed items must not appear in the fast plan"); return automatic_shop::Step{}; },
        [&](const auto& completed) {
            const auto decision = overseer::inspect(shifted, assets, shop::Edge::top, completed, threshold);
            return automatic_shop::Step{decision.state == overseer::State::clear, L"independent veto"};
        },
        [] { throw std::runtime_error("A shifted item must block refresh"); return automatic_shop::Step{}; },
        {}, {}, [](auto, auto, auto) {}, {}, {}
    };
    check(automatic_shop::run(simulate, {}).reason == L"independent veto", "Verifier did not veto an empty fast plan");

    const auto bottom = read_fixture(path / L"layout-overseer-shifted-bottom.bgra");
    const auto bottom_report = overseer::inspect(bottom, assets, shop::Edge::bottom, {}, threshold);
    check(bottom_report.state == overseer::State::item_remaining && bottom_report.slot == 4 &&
          bottom_report.item == shop::Item::mystic_bookmark && bottom_report.match && bottom_report.match->bounds.left < 350,
          "A smaller medal shifted left on the bottom page was missed");

    const auto button = *rows[1]->buy_button;
    for (long y = button.top; y < button.bottom; ++y) {
        const auto offset = (static_cast<std::size_t>(y) * shifted.width + button.left) * 4;
        std::fill_n(shifted.bgra.begin() + offset, (button.right - button.left) * 4, std::uint8_t{});
    }
    check(overseer::inspect(shifted, assets, shop::Edge::top, {}, threshold).state == overseer::State::unverified,
          "A missing green button alone was accepted as a completed purchase");
    check(overseer::inspect(shifted, assets, shop::Edge::top, receipts, threshold).state == overseer::State::clear,
          "A matching disabled row with a verified purchase continued to block the refresh");
    const auto modal = read_fixture(path / L"layout-reroll.bgra");
    check(overseer::inspect(modal, assets, shop::Edge::top, {}, threshold).state == overseer::State::unverified,
          "An open confirmation modal was accepted as an audited list");
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        verify_recognition();
        verify_slot_choice();
        verify_automatic_order();
        verify_diagnostic_timing();
        verify_diagnostic_log();
        verify_preferences();
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        winrt::init_apartment();
        const auto assets = shop_layout::load_assets();
        check(assets.items[0][0].size.cx == 46 && assets.items[1][0].size.cx == 47,
              "Embedded shop icon crops were not loaded");
        if (argc == 3 && std::wstring_view(argv[1]) == L"--layout-fixtures") {
            verify_shop_images(argv[2], assets);
            verify_overseer(argv[2], assets);
        }
        const auto instance = GetModuleHandleW(nullptr);
        WNDCLASSW type{};
        type.lpfnWndProc = handle_message;
        type.hInstance = instance;
        type.lpszClassName = class_name;
        check(RegisterClassW(&type) != 0, "Could not register fixture window class");
        verify_exact_client_resize(instance);
        {
            FixtureWindow target(instance, target_color);
            verify_messages(target.handle);
            if (argc == 3 && std::wstring_view(argv[1]) == L"--capture") {
                verify_covered_capture(instance, target.handle, argv[2]);
            }
        }
        winrt::uninit_apartment();
    } catch (const winrt::hresult_error& error) {
        std::cerr << "Capture error 0x" << std::hex << static_cast<unsigned long>(error.code().value)
                  << ": " << winrt::to_string(error.message()) << '\n';
        return 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "Window backend checks passed.\n";
}
