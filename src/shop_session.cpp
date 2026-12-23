#include "shop_session.h"

#include <winrt/base.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <iomanip>
#include <sstream>

namespace shop_session {

using namespace std::chrono_literals;

std::wstring describe_delay(const diagnostic_timing::Setting& setting) {
    return std::to_wstring(setting.delay.count()) + (setting.use_default ? L" ms (기본)" : L" ms");
}

bool RunTiming::pause(diagnostic_timing::Stage stage, std::stop_token stop) const {
    if (stop.stop_requested()) {
        return false;
    }
    const auto index = static_cast<std::size_t>(stage);
    const auto& setting = profile[index];
    log->add(std::wstring(diagnostic_timing::fields[index].label) + L" 대기 · " + describe_delay(setting));
    return diagnostic_timing::wait(setting.delay, stop);
}

std::wstring percent(double value) {
    std::wostringstream text;
    text << std::fixed << std::setprecision(1) << value * 100 << L'%';
    return text.str();
}

std::wstring windows_error_text(const std::system_error& error) {
    const auto code = error.code().value();
    std::array<wchar_t, 512> buffer{};
    const auto length = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                                       code, 0, buffer.data(), static_cast<DWORD>(buffer.size()), nullptr);
    std::wstring message(buffer.data(), length);
    const auto end = message.find_last_not_of(L"\r\n ");
    if (end != std::wstring::npos) {
        message.resize(end + 1);
    }
    auto result = L"Windows 오류 " + std::to_wstring(code);
    if (!message.empty()) {
        result += L"  ·  " + message;
    }
    if (code == ERROR_ACCESS_DENIED && std::string_view(error.what()).starts_with("WM_")) {
        result += L"  게임과 이 앱의 실행 권한을 확인하세요.";
    }
    return result;
}

std::optional<recognition::Match> match_label(const desktop::Frame& frame, const References& references,
                                             Label label, RECT zone) {
    return references[label] ? recognition::find(frame, *references[label], zone) : std::nullopt;
}

ItemDecision identify_item(const desktop::Frame& frame, const shop_layout::Assets& assets, const References& refs,
                           RECT area, double threshold) {
    const auto minimum = std::max(0.65, threshold - 0.08);
    ItemDecision result;
    result.mystic = shop_layout::match_item(frame, assets, shop::Item::mystic_bookmark, area, minimum,
                                            refs[mystic] ? &*refs[mystic] : nullptr);
    result.covenant = shop_layout::match_item(frame, assets, shop::Item::covenant_bookmark, area, minimum,
                                              refs[covenant] ? &*refs[covenant] : nullptr);
    const auto first = result.mystic ? result.mystic->similarity : 0.0;
    const auto second = result.covenant ? result.covenant->similarity : 0.0;
    if (std::max(first, second) >= threshold) {
        result.reading = std::abs(first - second) < 0.035 ? SlotReading::ambiguous
            : (first > second ? SlotReading::mystic : SlotReading::covenant);
    }
    return result;
}

std::optional<shop::Item> recognized_item(SlotReading reading) {
    if (reading == SlotReading::mystic) {
        return shop::Item::mystic_bookmark;
    }
    if (reading == SlotReading::covenant) {
        return shop::Item::covenant_bookmark;
    }
    return std::nullopt;
}

std::wstring item_report(const ItemDecision& item) {
    switch (item.reading) {
    case SlotReading::mystic: return std::wstring(label_names[mystic]) + L" " + percent(item.mystic->similarity);
    case SlotReading::covenant: return std::wstring(label_names[covenant]) + L" " + percent(item.covenant->similarity);
    case SlotReading::ambiguous: return L"두 기준 유사 · 확인 필요";
    case SlotReading::other: {
        auto text = std::wstring(L"갈피 미검출");
        const auto first = item.mystic ? item.mystic->similarity : 0.0;
        const auto second = item.covenant ? item.covenant->similarity : 0.0;
        if (const auto score = std::max(first, second); score > 0) {
            text += L" · 최고 " + percent(score);
        }
        return text;
    }
    }
    return {};
}

shop::Slots buyable_slots(const Snapshot& shot) {
    shop::Slots slots{};
    for (std::size_t i = 0; i < slots.size(); ++i) {
        if (shot.list_edge == shop_layout::purchase_edge(i) && shot.slots[i] && shot.rows[i] && shot.rows[i]->buy_button) {
            slots[i] = recognized_item(*shot.slots[i]);
        }
    }
    return slots;
}

std::wstring plan_numbers(const std::vector<shop_layout::PurchaseTarget>& plan) {
    std::wstring numbers;
    for (const auto& entry : plan) {
        if (!numbers.empty()) {
            numbers += L" → ";
        }
        numbers += std::to_wstring(entry.index + 1) + L"번";
    }
    return numbers;
}

Snapshot analyze(FramePtr frame, const shop_layout::Assets& assets, const References& references,
                 const Zones& zones, std::optional<shop::Edge> edge, double threshold) {
    Snapshot snapshot{std::move(frame)};
    const auto& image = *snapshot.frame;
    const auto show_match = [&](const ItemDecision& item) {
        if (item.reading == SlotReading::mystic || item.reading == SlotReading::ambiguous) {
            snapshot.highlights.push_back({*item.mystic, mystic});
        }
        if (item.reading == SlotReading::covenant || item.reading == SlotReading::ambiguous) {
            snapshot.highlights.push_back({*item.covenant, covenant});
        }
    };
    std::wstring report = L"상품 기준 점수 " + percent(threshold) + L"\r\n\r\n";
    snapshot.reroll_confirmation = shop_layout::locate_reroll_confirmation(image, assets);
    if (snapshot.reroll_confirmation) {
        snapshot.report = report + L"하늘석 즉시 갱신 확인창\r\n파란색 확인 버튼 감지";
        return snapshot;
    }
    snapshot.dialog = shop_layout::locate_purchase(image, assets);
    if (snapshot.dialog) {
        const auto item = identify_item(image, assets, references, snapshot.dialog->item_image, threshold);
        show_match(item);
        snapshot.report = report + L"상품 구입 확인창\r\n" + item_report(item) + L"\r\n구매 버튼 확인";
        return snapshot;
    }

    snapshot.rows = shop_layout::locate_rows(image, assets, edge);
    if (snapshot.rows[0] || snapshot.rows[1]) {
        snapshot.list_edge = shop::Edge::top;
    } else if (snapshot.rows[4] || snapshot.rows[5]) {
        snapshot.list_edge = shop::Edge::bottom;
    }
    report += L"슬롯별 상품 이미지 / 구입 버튼\r\n";
    for (int slot = 0; slot < slot_count; ++slot) {
        report += std::to_wstring(slot + 1) + L"번  ";
        const auto& row = snapshot.rows[slot];
        const auto area = zones[slot] ? zones[slot] : (row ? std::optional<RECT>(row->item_image) : std::nullopt);
        if (!area) {
            report += L"화면 밖 또는 위치 미확인\r\n";
            continue;
        }
        const auto result = identify_item(image, assets, references, *area, threshold);
        snapshot.slots[slot] = result.reading;
        show_match(result);
        report += item_report(result) + (row && row->buy_button ? L" · 구입\r\n" : L" · 버튼 미확인\r\n");
    }
    report += L"\r\n등록된 화면 기준\r\n";
    for (int label = reroll; label < label_count; ++label) {
        report += std::wstring(label_names[label]) + L"  ";
        if (!references[label]) {
            report += label == reroll || label == reroll_confirm ? L"기본 기준 사용\r\n" : L"추가 기준 없음\r\n";
            continue;
        }
        const auto match = match_label(image, references, static_cast<Label>(label), image.client_area);
        if (match) {
            snapshot.highlights.push_back({*match, static_cast<Label>(label)});
            report += L"감지 " + percent(match->similarity);
            if (label == low_gold || label == low_skystones) {
                report += L"  ·  중단 조건";
            }
            report += L"\r\n";
        } else {
            report += L"미검출\r\n";
        }
    }
    snapshot.report = std::move(report);
    return snapshot;
}

std::wstring combine(const Snapshot& top, const Snapshot& bottom) {
    const auto plan = shop_layout::purchase_plan(buyable_slots(top), buyable_slots(bottom));
    std::wstring text = plan.empty() ? L"구매 후보 없음\r\n" : L"구매 순서  " + plan_numbers(plan) + L"\r\n";
    text += L"1~4번 상단 · 5~6번 하단\r\n";
    for (int slot = 0; slot < slot_count; ++slot) {
        text += std::to_wstring(slot + 1) + L"번  ";
        const auto& shot = shop_layout::purchase_edge(slot) == shop::Edge::top ? top : bottom;
        const auto item = shot.slots[slot];
        if (item == SlotReading::ambiguous) {
            text += L"두 기준 감지 · 확인 필요";
        } else if (!item) {
            text += L"미확인";
        } else if (*item == SlotReading::other) {
            text += L"갈피 미검출";
        } else {
            text += label_names[*item == SlotReading::mystic ? mystic : covenant];
            if (!shot.rows[slot] || !shot.rows[slot]->buy_button) {
                text += L" · 구입 버튼 미확인";
            }
        }
        text += L"\r\n";
    }
    return text + L"\r\n";
}

void ensure_target(const desktop::Window& target) {
    DWORD pid = 0;
    if (!GetWindowThreadProcessId(target.handle, &pid) || pid != target.process_id || IsIconic(target.handle)) {
        throw std::runtime_error("선택한 창이 바뀌었거나 최소화되어 있습니다.");
    }
}

FramePtr capture_window(const desktop::Window& target) {
    ensure_target(target);
    desktop::WindowCapture capture(target.handle);
    return std::make_shared<desktop::Frame>(capture.capture());
}

FramePtr capture_window(const desktop::Window& target, std::stop_token stop) {
    auto frame = await_frame(target, 3s, stop, [](const desktop::Frame&) { return true; });
    if (!frame && !stop.stop_requested()) {
        throw std::runtime_error("게임 창에서 새 화면을 캡처하지 못했습니다.");
    }
    return frame;
}

std::vector<std::uint8_t> scroll_signature(const desktop::Frame& frame) {
    const auto client = frame.client_area;
    const auto width = client.right - client.left;
    const auto height = client.bottom - client.top;
    std::vector<std::uint8_t> values;
    for (int y = 14; y < 98; y += 3) {
        for (int x : {45, 47, 49, 85, 91, 95}) {
            const auto pixel = (static_cast<std::size_t>(client.top + height * y / 100) * frame.width +
                                client.left + width * x / 100) * 4;
            values.insert(values.end(), frame.bgra.begin() + pixel, frame.bgra.begin() + pixel + 3);
        }
    }
    return values;
}

bool wait_for_scroll(const desktop::Window& target, std::stop_token stop) {
    desktop::WindowCapture capture(target.handle);
    const auto deadline = std::chrono::steady_clock::now() + 1250ms;
    auto stable_since = std::chrono::steady_clock::now();
    std::vector<std::uint8_t> previous;
    while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline) {
        if (const auto frame = capture.capture_for(80ms)) {
            auto current = scroll_signature(*frame);
            std::size_t differences = 0;
            if (previous.empty()) {
                differences = current.size();
            } else {
                for (std::size_t i = 0; i < current.size(); ++i) {
                    differences += std::abs(static_cast<int>(current[i]) - previous[i]) > 18;
                }
            }
            if (differences * 25 > current.size()) {
                stable_since = std::chrono::steady_clock::now();
            } else if (std::chrono::steady_clock::now() - stable_since >= 105ms) {
                return true;
            }
            previous = std::move(current);
        } else if (!previous.empty() && std::chrono::steady_clock::now() - stable_since >= 160ms) {
            return true;
        }
    }
    return false;
}

POINT center(RECT rect) {
    return {rect.left + (rect.right - rect.left) / 2, rect.top + (rect.bottom - rect.top) / 2};
}

POINT client_point(const desktop::Window& target, const desktop::Frame& frame, POINT point) {
    ensure_target(target);
    RECT client{};
    if (!GetClientRect(target.handle, &client) || client.right != frame.client_area.right - frame.client_area.left ||
        client.bottom != frame.client_area.bottom - frame.client_area.top || !PtInRect(&frame.client_area, point)) {
        throw std::runtime_error("Capture geometry changed. Capture the window again.");
    }
    return {point.x - frame.client_area.left, point.y - frame.client_area.top};
}

POINT purchase_confirmation_point(RECT button) {
    auto point = center(button);
    point.x += (button.right - button.left) / 4;
    return point;
}

bool covers_edge(const shop_layout::Rows& rows, shop::Edge edge) {
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (shop_layout::purchase_edge(i) == edge && !rows[i]) {
            return false;
        }
    }
    return true;
}

FramePtr reach_shop_edge(const desktop::Window& target, const shop_layout::Assets& assets,
                         shop::Edge edge, ScrollMode scroll, std::stop_token stop, const RunTiming& timing,
                         std::optional<POINT> anchor) {
    constexpr int maximum_scrolls = 4;
    const auto edge_name = edge == shop::Edge::top ? std::wstring(L"최상단") : std::wstring(L"최하단");
    FramePtr before_probe;
    bool wheel_move_sent = false;
    for (int attempt = 0; attempt <= maximum_scrolls && !stop.stop_requested(); ++attempt) {
        const auto frame = capture_window(target, stop);
        if (!frame || stop.stop_requested() || !shop_layout::is_shop(*frame, assets) ||
            shop_layout::locate_purchase(*frame, assets) || shop_layout::locate_reroll_confirmation(*frame, assets)) {
            break;
        }
        const bool aligned = covers_edge(shop_layout::locate_rows(*frame, assets, edge), edge);
        if (before_probe) {
            const auto unchanged = aligned && shop_layout::same_list_end(*before_probe, *frame, assets, edge);
            timing.log->add(edge_name + (unchanged ? L" · 휠 재확인 후 목록 유지" : L" · 휠 재확인 후 목록 변경"));
            if (unchanged) {
                return frame;
            }
        } else if (wheel_move_sent && aligned) {
            timing.log->add(edge_name + L" · 휠 이동 후 끝 위치 후보 감지");
        }
        if (attempt == maximum_scrolls || stop.stop_requested()) {
            break;
        }
        // A drag can overscroll and bounce even at the boundary. Use the wheel to probe an aligned view.
        before_probe = aligned ? frame : nullptr;
        const bool drag_to_edge = !aligned && (scroll == ScrollMode::drag || (scroll == ScrollMode::automatic && attempt > 0));
        wheel_move_sent = !aligned && !drag_to_edge;
        const auto width = frame->client_area.right - frame->client_area.left;
        const auto height = frame->client_area.bottom - frame->client_area.top;
        const auto into_bottom = edge == shop::Edge::bottom;
        const POINT start = anchor.value_or(POINT{width * 7 / 10, height * (into_bottom ? 88 : 24) / 100});
        if (drag_to_edge) {
            ensure_target(target);
            const auto distance = height * (into_bottom ? -64 : 64) / 100;
            const auto finish = std::clamp(start.y + distance, 0L, height - 1);
            if (std::abs(finish - start.y) < 24) {
                throw std::runtime_error("현재 시작점으로는 드래그 거리가 짧습니다. 목록 안쪽을 다시 선택하세요.");
            }
            timing.log->add(edge_name + L" · 드래그 이동");
            desktop::post_drag(target.handle, start, {start.x, finish}, stop);
        } else {
            timing.log->add(edge_name + (aligned ? L" · 휠로 끝 위치 재확인" : L" · 휠 이동"));
            desktop::post_mouse_move(target.handle, start);
            const int ticks = aligned ? 3 : 10;
            for (int tick = 0; tick < ticks && !stop.stop_requested(); ++tick) {
                ensure_target(target);
                desktop::post_wheel(target.handle, start, into_bottom ? -WHEEL_DELTA : WHEEL_DELTA);
                if (tick + 1 < ticks && !diagnostic_timing::wait(65ms, stop)) {
                    return {};
                }
            }
        }
        if (!timing.pause(diagnostic_timing::Stage::after_scroll, stop)) {
            break;
        }
        if (!wait_for_scroll(target, stop)) {
            timing.log->add(edge_name + L" · 스크롤 후 목록 안정 확인 실패");
            before_probe.reset();
        }
    }
    return {};
}

bool is_game(const desktop::Window& window) {
    auto title = window.title;
    for (auto& character : title) {
        character = static_cast<wchar_t>(std::towlower(character));
    }
    if (title.find(L"에픽세븐") != std::wstring::npos || title.find(L"epic seven") != std::wstring::npos ||
        title.find(L"epicseven") != std::wstring::npos) {
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, window.process_id);
        if (process) {
            std::array<wchar_t, 1024> path{};
            DWORD size = static_cast<DWORD>(path.size());
            const auto known = QueryFullProcessImageNameW(process, 0, path.data(), &size);
            CloseHandle(process);
            if (known) {
                const auto file = std::filesystem::path(std::wstring_view(path.data(), size)).filename();
                return _wcsicmp(file.c_str(), L"EpicSeven.exe") == 0;
            }
        }
    }
    return false;
}

automatic_shop::Step buy_one(const desktop::Window& window, const shop_layout::Assets& assets,
                             const References& refs, double threshold, ScrollMode scroll, const RunTiming& timing,
                             std::stop_token token, const shop_layout::PurchaseTarget& item, Update* preview) {
    if (preview) {
        preview->select_slot = item.index;
    }
    const auto failure = [&](const std::wstring& message) {
        return automatic_shop::Step{false, std::to_wstring(item.index + 1) + L"번 · " + message};
    };
    try {
        const auto fresh = reach_shop_edge(window, assets, item.edge, scroll, token, timing);
        if (!fresh) {
            return failure(item.edge == shop::Edge::top ? L"목록의 최상단을 확인하지 못했습니다."
                                                        : L"목록의 최하단을 확인하지 못했습니다.");
        }
        const auto rows = shop_layout::locate_rows(*fresh, assets, item.edge);
        const auto& row = rows[item.index];
        if (!row || !row->buy_button || recognized_item(identify_item(*fresh, assets, refs, row->item_image, threshold).reading)
                                           != item.item) {
            return failure(L"상품 또는 구입 버튼이 현재 화면과 일치하지 않습니다.");
        }
        if (token.stop_requested()) {
            return failure(L"정지 요청");
        }
        desktop::post_click(window.handle, client_point(window, *fresh, center(*row->buy_button)));
        timing.log->add(std::to_wstring(item.index + 1) + L"번 구입 클릭 전송");
        if (preview) {
            preview->pending_purchase = PendingPurchase{static_cast<int>(item.index), item.item};
        }
        const auto dialog_frame = confirmation_after_delay(window, 1050ms, diagnostic_timing::Stage::before_purchase_confirm,
                timing, token, [&](const auto& frame) {
            return shop_layout::locate_purchase(frame, assets).has_value();
        });
        if (!dialog_frame) {
            return failure(L"상품 구입 확인창을 확인하지 못했습니다.");
        }
        const auto dialog = shop_layout::locate_purchase(*dialog_frame, assets);
        if (!dialog || recognized_item(identify_item(*dialog_frame, assets, refs, dialog->item_image, threshold).reading)
                           != item.item) {
            if (preview) {
                preview->snapshots[0] = analyze(dialog_frame, assets, refs, {}, std::nullopt, threshold);
                preview->select_frame = 0;
            }
            return failure(L"구매 확인창의 상품이 일치하지 않습니다.");
        }
        if (token.stop_requested()) {
            return failure(L"정지 요청");
        }
        desktop::post_click(window.handle, client_point(window, *dialog_frame, purchase_confirmation_point(dialog->confirm_button)));
        if (preview) {
            preview->pending_purchase.reset();
        }
        timing.log->add(L"구매 확인 클릭 전송");
        if (!timing.pause(diagnostic_timing::Stage::after_purchase_confirm, token)) {
            return failure(L"정지 요청");
        }
        bool gold_shortage = false;
        const auto bought = await_frame(window, 1500ms, token, [&](const auto& frame) {
            gold_shortage = match_label(frame, refs, low_gold, frame.client_area).has_value();
            return gold_shortage || (shop_layout::is_shop(frame, assets) &&
                !shop_layout::locate_purchase(frame, assets) && !shop_layout::locate_reroll_confirmation(frame, assets) &&
                EqualRect(&frame.client_area, &fresh->client_area) && !shop_layout::active_buy_button(frame, *row->buy_button));
        });
        if (!bought || gold_shortage) {
            return failure(gold_shortage ? L"골드 부족을 감지했습니다." : L"구매 후 버튼 상태를 확인하지 못했습니다.");
        }
        if (preview) {
            preview->snapshots[0] = analyze(bought, assets, refs, {}, item.edge, threshold);
            preview->select_frame = 0;
        }
        return {true, {}};
    } catch (const winrt::hresult_error& error) {
        return failure(error.message().c_str());
    } catch (const std::system_error& error) {
        return failure(windows_error_text(error));
    } catch (const std::runtime_error& error) {
        return failure(winrt::to_hstring(error.what()).c_str());
    }
}

bool has_visible_list(const desktop::Frame& frame, const shop_layout::Assets& assets) {
    const auto rows = shop_layout::locate_rows(frame, assets, std::nullopt);
    return std::count_if(rows.begin(), rows.end(), [](const auto& row) { return row.has_value(); }) >= 2;
}

automatic_shop::Step open_refresh(const desktop::Window& window, const shop_layout::Assets& assets,
                                   const FramePtr& audit, bool compare_list, const RunTiming& timing,
                                   std::stop_token token, FramePtr& baseline) {
    if (token.stop_requested()) {
        return {false, L"정지 요청"};
    }
    const auto latest = capture_window(window, token);
    if (!latest) {
        return {false, L"정지 요청"};
    }
    if (audit) {
        if (shop_layout::changed_visible_items(*audit, *latest, assets, shop::Edge::top) != 0) {
            return {false, L"오버시어 검사 뒤 상단 상품이 바뀌었습니다."};
        }
        const auto old_rows = shop_layout::locate_rows(*audit, assets, shop::Edge::top);
        const auto new_rows = shop_layout::locate_rows(*latest, assets, shop::Edge::top);
        for (std::size_t i = 0; i < old_rows.size(); ++i) {
            if (shop_layout::purchase_edge(i) == shop::Edge::top &&
                old_rows[i]->buy_button.has_value() != new_rows[i]->buy_button.has_value()) {
                return {false, L"오버시어 검사 뒤 구입 버튼 상태가 바뀌었습니다."};
            }
        }
    }
    if (compare_list && !has_visible_list(*latest, assets)) {
        return {false, L"신규 목록 비교를 위해 현재 화면을 상단이나 하단에 맞추세요."};
    }
    const auto button = shop_layout::locate_reroll_button(*latest, assets);
    if (!button || token.stop_requested()) {
        return {false, L"즉시 갱신 버튼을 확인하지 못했습니다."};
    }
    desktop::post_click(window.handle, client_point(window, *latest, center(*button)));
    baseline = latest;
    timing.log->add(L"리롤 클릭 전송");
    return {true, {}};
}

automatic_shop::Step confirm_refresh(const desktop::Window& window, const shop_layout::Assets& assets,
                                      const References& refs, const RunTiming& timing, std::stop_token token,
                                      Update* preview) {
    bool skystones_shortage = false;
    const auto ready_or_shortage = [&](const auto& frame) {
        skystones_shortage = match_label(frame, refs, low_skystones, frame.client_area).has_value();
        return skystones_shortage || shop_layout::locate_reroll_confirmation(frame, assets).has_value();
    };
    bool observed_prompt = false;
    const auto confirm = diagnostic_timing::observe_after_wait([&]() -> FramePtr {
        auto frame = await_frame(window, 1200ms, token, ready_or_shortage);
        if (skystones_shortage) {
            return {};
        }
        observed_prompt = observed_prompt || static_cast<bool>(frame);
        return frame;
    }, [&] { return timing.pause(diagnostic_timing::Stage::before_reroll_confirm, token); });
    if (skystones_shortage) {
        return {false, L"하늘석 부족을 감지했습니다."};
    }
    if (token.stop_requested()) {
        return {false, L"정지 요청"};
    }
    if (!confirm) {
        return {false, observed_prompt ? L"설정한 대기 시간 뒤 즉시 갱신 확인창을 다시 확인하지 못했습니다."
                                       : L"즉시 갱신 확인창을 확인하지 못했습니다."};
    }
    const auto location = shop_layout::locate_reroll_confirmation(*confirm, assets);
    if (!location) {
        return {false, L"즉시 갱신 확인 버튼을 확인하지 못했습니다."};
    }
    if (token.stop_requested()) {
        return {false, L"정지 요청"};
    }
    desktop::post_click(window.handle, client_point(window, *confirm, center(*location)));
    timing.log->add(L"리롤 확인 클릭 전송");
    if (preview) {
        preview->clear_saved_frames = true;
        preview->snapshots = {};
        preview->comparison.clear();
    }
    if (!timing.pause(diagnostic_timing::Stage::after_reroll_confirm, token)) {
        return {false, L"정지 요청"};
    }
    return {true, {}};
}

automatic_shop::Step check_new_shop(const desktop::Window& window, const shop_layout::Assets& assets,
                                     const References& refs, const FramePtr& baseline, const RunTiming& timing,
                                     std::stop_token token, Update* preview) {
    bool skystones_shortage = false;
    bool still_confirming = false;
    const auto result = await_frame(window, 2600ms, token, [&](const auto& frame) {
        skystones_shortage = match_label(frame, refs, low_skystones, frame.client_area).has_value();
        still_confirming = shop_layout::locate_reroll_confirmation(frame, assets).has_value();
        return skystones_shortage || (!still_confirming && has_visible_list(frame, assets) &&
            (!baseline || shop_layout::changed_visible_items(*baseline, frame, assets).value_or(0) >= 2));
    });
    if (skystones_shortage) {
        return {false, L"하늘석 부족을 감지했습니다."};
    }
    if (!result) {
        return {false, still_confirming ? L"즉시 갱신 확인창이 아직 열려 있습니다."
                                       : L"갱신 뒤 새 상품 목록을 확인하지 못했습니다."};
    }
    const auto message = baseline ? L"리롤 후 새 상품 목록 확인" : L"상점 목록 표시 확인 · 비교할 갱신 전 화면 없음";
    if (preview) {
        preview->snapshots[0] = Snapshot{result};
        preview->snapshots[0]->report = message;
        preview->select_frame = 0;
    }
    timing.log->add(message);
    return {true, {}};
}

automatic_shop::Result run(const desktop::Window& window, const shop_layout::Assets& assets, const References& refs,
                           const RunTiming& timing, const Options& options, std::stop_token token,
                           const Progress& progress, const CountsChanged& counts_changed,
                           Update* preview, const Audit& audit) {
    using automatic_shop::Scan;
    using automatic_shop::Step;
    using automatic_shop::Stage;
    using automatic_shop::selected;
    FramePtr audited_top;
    FramePtr refresh_baseline;
    bool used_saved_plan = false;
    std::size_t logged_round = 0;
    const auto& selection = options.stages;
    if (selected(selection, Stage::checking) && !audit) {
        automatic_shop::Result result;
        result.reason = L"오버시어 단계에 검사 모듈이 연결되지 않았습니다.";
        return result;
    }
    // Client size measured on the working Epic Seven window at 96 DPI.
    constexpr SIZE automatic_client_size{763, 429};
    const auto size_text = [](SIZE size) {
        return std::to_wstring(size.cx) + L" × " + std::to_wstring(size.cy) + L"px";
    };
    if (token.stop_requested()) {
        return {.reason = L"사용자가 정지했습니다."};
    }
    ensure_target(window);
    const auto before = desktop::window_client_size(window.handle);
    if (before.cx != automatic_client_size.cx || before.cy != automatic_client_size.cy || IsZoomed(window.handle)) {
        if (!is_game(window)) {
            return {.reason = L"에픽세븐 게임 창을 선택해야 자동으로 창 크기를 조정할 수 있습니다."};
        }
        if (token.stop_requested()) {
            return {.reason = L"사용자가 정지했습니다."};
        }
        const auto actual = desktop::set_window_client_size(window.handle, automatic_client_size);
        timing.log->add(L"자동 진행 창 내부 크기 · " + size_text(before) + L" → " + size_text(actual));
        if (preview && (actual.cx != before.cx || actual.cy != before.cy)) {
            preview->clear_saved_frames = true;
            preview->clear_pending_purchase = true;
        }
        if (actual.cx != automatic_client_size.cx || actual.cy != automatic_client_size.cy) {
            return {.reason = L"게임 창 내부를 " + size_text(automatic_client_size) +
                              L"로 맞추지 못했습니다. 실제 크기 " + size_text(actual)};
        }
        const auto fresh = await_frame(window, 3s, token, [&](const desktop::Frame& frame) {
            const auto area = frame.client_area;
            return area.right - area.left == automatic_client_size.cx && area.bottom - area.top == automatic_client_size.cy;
        });
        if (!fresh) {
            return {.reason = token.stop_requested()
                ? L"사용자가 정지했습니다."
                : L"크기를 조정한 게임 창에서 새 화면을 확인하지 못했습니다."};
        }
    } else {
        timing.log->add(L"자동 진행 창 내부 크기 · " + size_text(before));
    }
    const auto threshold = options.item_threshold;
    const auto scroll = options.scroll;
    const auto& saved_plan = options.saved_plan;
    const auto plan_from_frames = [&](const FramePtr& top, const FramePtr& bottom) -> Scan {
        if (!top || !bottom || !EqualRect(&top->client_area, &bottom->client_area)) {
            return {std::nullopt, L"상단·하단 목록을 같은 창 크기에서 확인하지 못했습니다."};
        }
        auto upper = analyze(top, assets, refs, {}, shop::Edge::top, threshold);
        auto lower = analyze(bottom, assets, refs, {}, shop::Edge::bottom, threshold);
        const auto edges_confirmed = upper.list_edge == shop::Edge::top && lower.list_edge == shop::Edge::bottom;
        auto plan = edges_confirmed ? shop_layout::purchase_plan(buyable_slots(upper), buyable_slots(lower))
                                    : std::vector<shop_layout::PurchaseTarget>{};
        if (preview) {
            if (edges_confirmed) {
                preview->clear_pending_purchase = true;
                preview->comparison = combine(upper, lower);
            }
            preview->snapshots[1] = std::move(upper);
            preview->snapshots[2] = std::move(lower);
            preview->select_frame = 2;
        }
        if (!edges_confirmed) {
            return {std::nullopt, L"상단 또는 하단 위치를 확인하지 못했습니다."};
        }
        return {std::move(plan), {}};
    };
    const automatic_shop::Actions actions{
        [&]() -> Scan {
            std::wstring reason = L"최상단과 최하단에서 본 3·4번 상품을 대조하지 못했습니다.";
            for (int attempt = 0; attempt < 2 && !token.stop_requested(); ++attempt) {
                const auto top = reach_shop_edge(window, assets, shop::Edge::top, scroll, token, timing);
                if (!top) {
                    return {std::nullopt, L"목록의 최상단을 확인하지 못했습니다."};
                }
                const auto bottom = reach_shop_edge(window, assets, shop::Edge::bottom, scroll, token, timing);
                if (!bottom) {
                    return {std::nullopt, L"목록의 최하단을 확인하지 못했습니다."};
                }
                const auto overlap = shop_layout::compare_scroll_overlap(*top, *bottom, assets);
                if (overlap && overlap->matches()) {
                    return plan_from_frames(top, bottom);
                }
                if (overlap) {
                    reason = L"상·하단 상품 이미지 불일치 · 비교 지점 49개 중 3번 " +
                        std::to_wstring(overlap->different_samples[0]) + L"개, 4번 " +
                        std::to_wstring(overlap->different_samples[1]) + L"개 차이";
                } else {
                    reason = L"상·하단 공통 3·4번 영역을 찾지 못했습니다. 창 크기와 스크롤 위치를 확인하세요.";
                }
                timing.log->add(reason);
                if (preview && !token.stop_requested()) {
                    preview->snapshots[1] = analyze(top, assets, refs, {}, shop::Edge::top, threshold);
                    preview->snapshots[2] = analyze(bottom, assets, refs, {}, shop::Edge::bottom, threshold);
                    preview->select_frame = 2;
                    preview->comparison = reason;
                    preview->clear_pending_purchase = true;
                }
            }
            return {std::nullopt, std::move(reason)};
        },
        [&](const shop_layout::PurchaseTarget& item) {
            return buy_one(window, assets, refs, threshold, scroll, timing, token, item, preview);
        },
        [&](const std::vector<shop_layout::PurchaseTarget>& receipts) -> Step {
            return audit(receipts, audited_top);
        },
        [&]() -> Step {
            return open_refresh(window, assets, audited_top, selected(selection, Stage::checking_new_list),
                                timing, token, refresh_baseline);
        },
        [&]() -> Step {
            return confirm_refresh(window, assets, refs, timing, token, preview);
        },
        [&]() -> Step {
            if (!selected(selection, Stage::confirming_refresh) &&
                !timing.pause(diagnostic_timing::Stage::after_reroll_confirm, token)) {
                return {false, L"정지 요청"};
            }
            return check_new_shop(window, assets, refs, refresh_baseline, timing, token, preview);
        },
        [&](automatic_shop::Stage stage, std::size_t round, std::optional<std::size_t> slot) {
            progress(stage, round, slot);
            if (round != logged_round) {
                logged_round = round;
                timing.log->add(std::to_wstring(round) + L"회차 시작");
            }
        },
        [&]() -> Scan {
            if (used_saved_plan || !saved_plan) {
                return {std::nullopt, L"다음 회차에서 구매하려면 상·하단 인식을 선택하거나 목록을 새로 인식하세요."};
            }
            used_saved_plan = true;
            return {saved_plan, {}};
        },
        counts_changed
    };
    const auto result = automatic_shop::run(actions, token, options.round_limit, selection);
    timing.log->add(L"자동 구매 수량 · 성약의 책갈피 " + std::to_wstring(result.items.covenant) +
                    L" · 신비의 메달 " + std::to_wstring(result.items.mystic));
    return result;
}

std::wstring summary(const automatic_shop::Result& result) {
    return L"자동 진행 종료 · " + std::to_wstring(result.rounds) + L"회차 완료 · 갱신 " +
           std::to_wstring(result.refreshes) + L"회 · 구매 확인 " + std::to_wstring(result.purchases) +
           L"건 · " + result.reason;
}

} // namespace shop_session
