#include "diagnostics_ui.h"

#include "app_icon.h"
#include "automatic_shop.h"
#include "diagnostic_log.h"
#include "diagnostic_settings.h"
#include "diagnostic_timing.h"
#include "diagnostic_audit.h"

#include <commctrl.h>
#include <windowsx.h>
#include <winrt/base.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <future>
#include <stop_token>
#include <system_error>
#include <stdexcept>
#include <thread>

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace {

using namespace std::chrono_literals;
using namespace shop_session;

constexpr wchar_t window_class[] = L"SecretShopDiagnostics";
constexpr wchar_t preview_class[] = L"SecretShopPreview";
constexpr std::array frame_names{L"현재", L"상단", L"하단"};
constexpr COLORREF panel_color = RGB(246, 248, 251);
constexpr COLORREF footer_color = RGB(231, 238, 245);

enum Control {
    target_box = 100, reload_windows, resize_width, resize_height, resize_button,
    capture_current, wheel_up, wheel_down, capture_top, capture_bottom, drag_scroll,
    reroll_button, reroll_confirm_button, purchase_button, purchase_confirm_button, move_button, click_point_button, purchase_in_order,
    automatic_start, automatic_repetitions, automatic_stop, covenant_count, mystic_count,
    frame_box, frame_info, label_box, save_reference, erase_reference, slot_box, save_slot, erase_slot,
    recognize_one, recognize_both, overseer_check, threshold_percent, overseer_percent, save_settings_button,
    result_box, footer, log_box, timing_input_base,
    stage_input_base = timing_input_base + static_cast<int>(diagnostic_timing::fields.size())
};

Control timing_input(std::size_t index) {
    return static_cast<Control>(timing_input_base + index);
}

Control stage_input(std::size_t index) {
    return static_cast<Control>(stage_input_base + index);
}

struct AutomaticProgress {
    std::size_t limit = 0;
    std::atomic<std::size_t> round{1};
    std::atomic<std::size_t> slot{0};
    std::atomic<std::size_t> covenant{0};
    std::atomic<std::size_t> mystic{0};
    std::atomic<automatic_shop::Stage> stage{automatic_shop::Stage::scanning};
};

std::optional<shop::Edge> frame_edge(int index) {
    if (index == 1) {
        return shop::Edge::top;
    }
    if (index == 2) {
        return shop::Edge::bottom;
    }
    return std::nullopt;
}

class Diagnostics {
public:
    explicit Diagnostics(shop_layout::Assets assets) : assets_(std::move(assets)) {}
    static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    static LRESULT CALLBACK preview_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

private:
    void create_controls();
    void layout(int width, int height);
    void set_fonts();
    void paint_window();
    void paint_preview();
    void command(Control control, WORD notification);
    void reload_targets();
    void reset_target(HWND handle);
    void select(int index);
    void update_preview();
    void clear_analysis();
    void capture(Control control);
    void recognize(bool both);
    void input(bool move_only);
    void purchase_action(bool confirm);
    void reroll_action(bool confirm);
    void purchase_all();
    void start_automatic();
    void update_automatic_progress();
    void show_purchase_counts(automatic_shop::PurchaseCounts counts);
    void update_log();
    std::optional<diagnostic_timing::Setting> read_timing_field(std::size_t index) const;
    RunTiming timing_settings(const automatic_shop::Selection& stages = automatic_shop::all_stages);
    void load_preferences();
    void save_preferences();
    int overseer_percentage() const;
    void inspect_saved_frame();
    void resize_target();
    void register_area(bool reference, bool erase);
    void pointer_event(UINT message, POINT pos);
    void poll_operation();
    void working(bool busy);
    double item_threshold() const;

    template<class Work> void run(std::wstring status, Work work);

    HWND add(Control id, const wchar_t* type, const wchar_t* text, DWORD style);
    HWND control(Control id) const { return GetDlgItem(window_, id); }
    int value(Control id) const { return static_cast<int>(SendMessageW(control(id), CB_GETCURSEL, 0, 0)); }
    void status(const std::wstring& text) const { SetWindowTextW(control(footer), text.c_str()); }
    int px(int units) const { return MulDiv(units, static_cast<int>(dpi_), 96); }
    RECT image_rect() const;
    POINT to_frame(POINT point) const;
    const desktop::Window& target() const;
    const Snapshot& snapshot() const { return snapshots_[active_frame_]; }

    HWND window_ = nullptr;
    HWND preview_ = nullptr;
    HFONT font_ = nullptr;
    HFONT heading_font_ = nullptr;
    HBRUSH panel_brush_ = nullptr;
    HBRUSH footer_brush_ = nullptr;
    UINT dpi_ = 96;
    int rail_left_ = 0;
    int rail_right_ = 0;
    int timing_rail_ = 0;
    std::vector<desktop::Window> targets_;
    HWND target_handle_ = nullptr;
    std::array<Snapshot, frame_count> snapshots_{};
    shop_layout::Assets assets_;
    References references_{};
    std::array<Zones, frame_count> zones_{};
    std::wstring comparison_;
    int active_frame_ = 0;
    std::optional<POINT> click_point_;
    std::optional<RECT> selection_;
    std::optional<POINT> drag_start_;
    std::optional<RECT> drag_area_;
    std::future<Update> operation_;
    std::stop_source stop_;
    std::optional<PendingPurchase> pending_purchase_;
    std::shared_ptr<AutomaticProgress> automatic_progress_;
    automatic_shop::PurchaseCounts displayed_counts_;
    std::wstring progress_text_;
    std::shared_ptr<RunLog> log_ = std::make_shared<RunLog>();
    std::size_t displayed_log_ = 0;
    bool explicit_slot_ = false;
    bool closing_ = false;
};

HWND Diagnostics::add(Control id, const wchar_t* type, const wchar_t* text, DWORD style) {
    const auto result = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style,
                                        0, 0, 0, 0, window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                        GetModuleHandleW(nullptr), nullptr);
    if (!result) {
        throw std::runtime_error("Could not create a diagnostic control.");
    }
    return result;
}

void Diagnostics::create_controls() {
    panel_brush_ = CreateSolidBrush(panel_color);
    footer_brush_ = CreateSolidBrush(footer_color);
    constexpr DWORD dropdown = CBS_DROPDOWNLIST | WS_VSCROLL;
    add(target_box, L"COMBOBOX", L"", dropdown);
    add(frame_box, L"COMBOBOX", L"", dropdown);
    add(label_box, L"COMBOBOX", L"", dropdown);
    add(slot_box, L"COMBOBOX", L"", dropdown);
    add(resize_width, L"EDIT", L"960", WS_BORDER | ES_NUMBER | ES_CENTER);
    add(resize_height, L"EDIT", L"540", WS_BORDER | ES_NUMBER | ES_CENTER);
    const auto default_threshold = std::to_wstring(std::lround(shop_layout::default_item_similarity * 100));
    add(threshold_percent, L"EDIT", default_threshold.c_str(), WS_BORDER | ES_NUMBER | ES_CENTER);
    SendMessageW(control(threshold_percent), EM_SETLIMITTEXT, 3, 0);
    const auto audit_default = std::to_wstring(diagnostic_settings::default_overseer_percent);
    add(overseer_percent, L"EDIT", audit_default.c_str(), WS_BORDER | ES_NUMBER | ES_CENTER);
    SendMessageW(control(overseer_percent), EM_SETLIMITTEXT, 3, 0);
    add(automatic_repetitions, L"EDIT", L"0", WS_BORDER | ES_NUMBER | ES_CENTER);
    SendMessageW(control(automatic_repetitions), EM_SETLIMITTEXT, 10, 0);
    add(covenant_count, L"EDIT", L"0", WS_BORDER | ES_CENTER | ES_READONLY);
    add(mystic_count, L"EDIT", L"0", WS_BORDER | ES_CENTER | ES_READONLY);
    add(frame_info, L"STATIC", L"", SS_RIGHT | SS_CENTERIMAGE);
    add(footer, L"STATIC", L"", SS_LEFT | SS_CENTERIMAGE);
    add(drag_scroll, L"BUTTON", L"드래그 방식", BS_AUTOCHECKBOX);
    add(result_box, L"EDIT", L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL);
    add(log_box, L"EDIT", L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL);
    for (std::size_t i = 0; i < diagnostic_timing::fields.size(); ++i) {
        const auto edit = add(timing_input(i), L"EDIT", L"", WS_BORDER | ES_NUMBER | ES_CENTER);
        const auto cue = std::to_wstring(diagnostic_timing::fields[i].default_delay.count());
        SendMessageW(edit, EM_SETLIMITTEXT, 10, 0);
        SendMessageW(edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue.c_str()));
    }
    for (std::size_t i = 0; i < stage_labels.size(); ++i) {
        const auto check = add(stage_input(i), L"BUTTON", stage_labels[i], BS_AUTOCHECKBOX);
        SendMessageW(check, BM_SETCHECK, BST_CHECKED, 0);
    }

    const std::pair<Control, const wchar_t*> buttons[]{
        {reload_windows, L"창 목록 새로 고침"}, {resize_button, L"축소"}, {capture_current, L"현재 화면 캡처"},
        {wheel_up, L"맨 위로"}, {wheel_down, L"맨 아래로"},
        {capture_top, L"상단으로 저장"}, {capture_bottom, L"하단으로 저장"},
        {reroll_button, L"리롤 클릭"}, {reroll_confirm_button, L"리롤 확인"},
        {purchase_button, L"구입 클릭"}, {purchase_confirm_button, L"구매 확인"},
        {move_button, L"포인터 이동"}, {click_point_button, L"선택점 클릭"},
        {purchase_in_order, L"감지된 상품 순서대로 구매"},
        {automatic_start, L"자동 진행"}, {automatic_stop, L"자동 정지"},
        {save_reference, L"기준 등록"}, {erase_reference, L"기준 지우기"},
        {save_slot, L"슬롯 등록"}, {erase_slot, L"슬롯 지우기"},
        {recognize_one, L"이 화면 인식"}, {recognize_both, L"상·하단 합쳐 인식"},
        {overseer_check, L"오버시어 검사"}, {save_settings_button, L"설정 저장"}
    };
    for (const auto& [id, title] : buttons) {
        add(id, L"BUTTON", title, BS_PUSHBUTTON);
    }

    for (const auto* name : frame_names) {
        const auto text = std::wstring(name) + L" 캡처";
        SendMessageW(control(frame_box), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
    }
    for (const auto* name : label_names) {
        SendMessageW(control(label_box), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
    }
    for (int slot = 0; slot < slot_count; ++slot) {
        const auto name = std::to_wstring(slot + 1) + L"번 슬롯";
        SendMessageW(control(slot_box), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
    }
    SendMessageW(control(label_box), CB_SETCURSEL, 0, 0);
    SendMessageW(control(slot_box), CB_SETCURSEL, 0, 0);
    preview_ = CreateWindowExW(0, preview_class, L"캡처 미리보기", WS_CHILD | WS_VISIBLE,
                               0, 0, 0, 0, window_, nullptr, GetModuleHandleW(nullptr), this);
    if (!preview_) {
        throw std::runtime_error("Could not create the preview window.");
    }
    dpi_ = GetDpiForWindow(window_);
    set_fonts();
    reload_targets();
    select(0);
    working(false);
    load_preferences();
    log_->add(L"진단 앱 시작 · 빈 대기 시간은 기본값을 사용합니다.");
    update_log();
}

void Diagnostics::set_fonts() {
    const auto old_font = font_;
    const auto old_heading = heading_font_;
    font_ = CreateFontW(-px(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"맑은 고딕");
    heading_font_ = CreateFontW(-px(23), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"맑은 고딕");
    EnumChildWindows(window_, [](HWND child, LPARAM font) -> BOOL {
        SendMessageW(child, WM_SETFONT, font, TRUE);
        return TRUE;
    }, reinterpret_cast<LPARAM>(font_));
    DeleteObject(old_font);
    DeleteObject(old_heading);
}

void Diagnostics::layout(int width, int height) {
    if (!preview_) {
        return;
    }
    const int left = 16, top = 72, tools = 226, right = 284, timing = 240, gap = 16;
    const int logical_width = MulDiv(width, 96, dpi_);
    const int logical_height = MulDiv(height, 96, dpi_);
    const int middle = left + tools + 18;
    const int side = std::max(middle + 95, logical_width - right - timing - gap - left);
    const int preview_width = side - middle - 16;
    const int body_bottom = std::max(440, logical_height - 47);
    rail_left_ = middle;
    rail_right_ = side;
    timing_rail_ = side + right + gap;
    const auto put = [this](Control id, int x, int y, int w, int h) {
        MoveWindow(control(id), px(x), px(y), px(w), px(h), TRUE);
    };
    const auto pair = [&](Control first, Control second, int x, int y, int space) {
        const auto half = (space - 8) / 2;
        put(first, x, y, half, 29);
        put(second, x + half + 8, y, space - half - 8, 29);
    };
    put(target_box, left, top + 25, tools, 260);
    SendMessageW(control(target_box), CB_SETDROPPEDWIDTH, px(400), 0);
    put(reload_windows, left, 131, tools, 29);
    put(resize_width, left, 189, 65, 26);
    put(resize_height, left + 73, 189, 65, 26);
    put(resize_button, left + 146, 188, 80, 29);
    put(capture_current, left, 246, tools, 30);
    put(drag_scroll, left + 128, 218, 98, 26);
    pair(wheel_up, wheel_down, left, 283, tools);
    pair(capture_top, capture_bottom, left, 319, tools);
    pair(reroll_button, reroll_confirm_button, left, 383, tools);
    pair(purchase_button, purchase_confirm_button, left, 419, tools);
    pair(move_button, click_point_button, left, 455, tools);
    put(purchase_in_order, left, 492, tools, 30);
    put(automatic_start, left, 529, 108, 29);
    put(automatic_repetitions, left + 153, 530, tools - 153, 27);
    put(automatic_stop, left, 566, 108, 29);
    put(covenant_count, left, 622, 108, 26);
    put(mystic_count, left + 118, 622, 108, 26);

    put(frame_box, middle, 98, 130, 140);
    put(frame_info, middle + 136, 98, std::max(0, preview_width - 136), 25);
    MoveWindow(preview_, px(middle), px(134), px(preview_width), px(body_bottom - 134), TRUE);

    put(label_box, side, 98, right, 250);
    pair(save_reference, erase_reference, side, 132, right);
    put(slot_box, side, 175, right, 220);
    pair(save_slot, erase_slot, side, 209, right);
    pair(recognize_one, recognize_both, side, 251, right);
    put(overseer_check, side, 286, right, 29);
    put(threshold_percent, side + 231, 320, 52, 25);
    put(result_box, side, 349, right, body_bottom - 349);
    for (std::size_t i = 0; i < diagnostic_timing::fields.size(); ++i) {
        put(timing_input(i), timing_rail_ + timing - 65, 98 + static_cast<int>(i) * 37, 65, 26);
    }
    for (std::size_t i = 0; i < stage_labels.size(); ++i) {
        put(stage_input(i), timing_rail_ + static_cast<int>(i % 2) * 120,
            365 + static_cast<int>(i / 2) * 26, 120, 24);
    }
    put(log_box, timing_rail_, 471, timing, std::max(1, body_bottom - 510));
    put(overseer_percent, timing_rail_ + 92, body_bottom - 28, 45, 26);
    put(save_settings_button, timing_rail_ + 146, body_bottom - 29, timing - 146, 28);
    put(footer, left, body_bottom + 8, std::max(100, logical_width - 2 * left), 28);
    InvalidateRect(window_, nullptr, TRUE);
}

void Diagnostics::paint_window() {
    PAINTSTRUCT paint{};
    const auto dc = BeginPaint(window_, &paint);
    RECT bounds{};
    GetClientRect(window_, &bounds);
    const auto fill = [&](RECT rect, COLORREF color) {
        const auto brush = CreateSolidBrush(color);
        FillRect(dc, &rect, brush);
        DeleteObject(brush);
    };
    fill(bounds, panel_color);
    fill({0, 0, bounds.right, px(59)}, RGB(24, 41, 62));
    fill({0, bounds.bottom - px(39), bounds.right, bounds.bottom}, footer_color);
    SetBkMode(dc, TRANSPARENT);
    const auto original = SelectObject(dc, heading_font_);
    SetTextColor(dc, RGB(247, 250, 255));
    RECT title{px(16), px(9), bounds.right - px(16), px(48)};
    DrawTextW(dc, L"비밀상점 진단", -1, &title, DT_SINGLELINE | DT_VCENTER);

    SelectObject(dc, font_);
    SetTextColor(dc, RGB(30, 54, 79));
    const auto caption = [&](int x, int y, int w, int h, const wchar_t* text, UINT flags = DT_SINGLELINE) {
        RECT area{px(x), px(y), px(x + w), px(y + h)};
        DrawTextW(dc, text, -1, &area, flags | DT_NOPREFIX);
    };
    caption(16, 72, 226, 21, L"대상 창");
    caption(16, 166, 226, 21, L"클라이언트 크기 상한 (px)");
    caption(16, 223, 226, 21, L"캡처와 스크롤");
    caption(16, 360, 226, 21, L"개별 입력");
    caption(rail_left_, 72, 200, 21, L"캡처 미리보기");
    caption(rail_right_, 72, 284, 21, L"이미지 인식");
    caption(rail_right_, 324, 110, 22, L"인식 결과");
    caption(rail_right_ + 120, 324, 110, 22, L"상품 기준 (%)");
    caption(timing_rail_, 72, 240, 21, L"단계별 대기 시간 (ms)");
    for (std::size_t i = 0; i < diagnostic_timing::fields.size(); ++i) {
        caption(timing_rail_, 102 + static_cast<int>(i) * 37, 167, 22, diagnostic_timing::fields[i].label.data());
    }
    caption(timing_rail_, 323, 240, 21, L"빈 칸은 기본값을 사용합니다.");
    caption(timing_rail_, 343, 240, 21, L"자동 진행 단계");
    caption(timing_rail_, 450, 240, 21, L"실행 로그 · secret-shop.log");
    const auto body_bottom = std::max(440, MulDiv(bounds.bottom, 96, dpi_) - 47);
    caption(timing_rail_, body_bottom - 23, 92, 19, L"오버시어 (%)");
    SetTextColor(dc, RGB(62, 81, 102));
    caption(136, 535, 32, 20, L"횟수");
    caption(136, 571, 106, 21, L"0은 무제한");
    caption(16, 602, 108, 19, L"성약의 책갈피");
    caption(134, 602, 108, 19, L"신비의 메달");
    SelectObject(dc, original);
    EndPaint(window_, &paint);
}

RECT Diagnostics::image_rect() const {
    RECT viewport{};
    GetClientRect(preview_, &viewport);
    const auto& frame = snapshot().frame;
    if (!frame || IsRectEmpty(&viewport)) {
        return {};
    }
    const auto scale = std::min(static_cast<double>(viewport.right) / frame->width,
                                static_cast<double>(viewport.bottom) / frame->height);
    const auto width = std::max(1L, static_cast<LONG>(frame->width * scale));
    const auto height = std::max(1L, static_cast<LONG>(frame->height * scale));
    const auto x = (viewport.right - width) / 2;
    const auto y = (viewport.bottom - height) / 2;
    return {x, y, x + width, y + height};
}

POINT Diagnostics::to_frame(POINT point) const {
    const auto image = image_rect();
    const auto& frame = *snapshot().frame;
    return {std::clamp(MulDiv(point.x - image.left, frame.width, image.right - image.left), 0, frame.width - 1),
            std::clamp(MulDiv(point.y - image.top, frame.height, image.bottom - image.top), 0, frame.height - 1)};
}

void Diagnostics::paint_preview() {
    PAINTSTRUCT paint{};
    const auto dc = BeginPaint(preview_, &paint);
    RECT viewport{};
    GetClientRect(preview_, &viewport);
    const auto background = CreateSolidBrush(RGB(16, 27, 42));
    FillRect(dc, &viewport, background);
    DeleteObject(background);
    const auto font = SelectObject(dc, font_);
    SetBkMode(dc, TRANSPARENT);
    const auto& shot = snapshot();
    const auto image = image_rect();
    if (!shot.frame || IsRectEmpty(&image)) {
        SetTextColor(dc, RGB(190, 205, 222));
        DrawTextW(dc, L"캡처할 창을 선택하고 화면을 저장하세요.", -1, &viewport,
                  DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    } else {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = shot.frame->width;
        info.bmiHeader.biHeight = -shot.frame->height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        StretchDIBits(dc, image.left, image.top, image.right - image.left, image.bottom - image.top,
                      0, 0, shot.frame->width, shot.frame->height, shot.frame->bgra.data(), &info,
                      DIB_RGB_COLORS, SRCCOPY);

        const auto map = [&](POINT point) -> POINT {
            return {image.left + MulDiv(point.x, image.right - image.left, shot.frame->width),
                    image.top + MulDiv(point.y, image.bottom - image.top, shot.frame->height)};
        };
        const auto saved = SaveDC(dc);
        IntersectClipRect(dc, image.left, image.top, image.right, image.bottom);
        SelectObject(dc, GetStockObject(NULL_BRUSH));
        const auto outline = [&](RECT area, COLORREF color, const wchar_t* name) {
            const auto top_left = map({area.left, area.top});
            const auto bottom_right = map({area.right, area.bottom});
            const auto pen = CreatePen(PS_SOLID, std::max(1, px(2)), color);
            const auto before = SelectObject(dc, pen);
            Rectangle(dc, top_left.x, top_left.y, bottom_right.x, bottom_right.y);
            SelectObject(dc, before);
            DeleteObject(pen);
            if (name) {
                SetBkColor(dc, RGB(16, 27, 42));
                SetBkMode(dc, OPAQUE);
                SetTextColor(dc, color);
                TextOutW(dc, top_left.x + px(2), top_left.y + px(2), name, lstrlenW(name));
                SetBkMode(dc, TRANSPARENT);
            }
        };
        for (int slot = 0; slot < slot_count; ++slot) {
            const auto& row = shot.rows[slot];
            const auto& manual = zones_[active_frame_][slot];
            const auto area = manual ? manual : (row ? std::optional<RECT>(row->item_image) : std::nullopt);
            if (area) {
                const auto name = std::to_wstring(slot + 1);
                outline(*area, RGB(118, 194, 255), name.c_str());
                if (row && row->buy_button) {
                    outline(*row->buy_button, RGB(118, 194, 255), name.c_str());
                }
            }
        }
        if (shot.dialog) {
            outline(shot.dialog->item_image, RGB(118, 194, 255), L"상품 이미지");
            outline(shot.dialog->confirm_button, RGB(118, 194, 255), L"구매 확인");
        }
        if (shot.reroll_confirmation) {
            outline(*shot.reroll_confirmation, RGB(118, 194, 255), L"리롤 확인");
        }
        for (const auto& item : shot.highlights) {
            const auto color = item.label == low_gold || item.label == low_skystones
                ? RGB(255, 158, 113) : RGB(116, 255, 184);
            outline(item.match.bounds, color, label_names[item.label]);
        }
        if (const auto area = drag_area_ ? drag_area_ : selection_) {
            outline(*area, RGB(255, 220, 115), nullptr);
        }
        if (click_point_) {
            const auto point = map(*click_point_);
            const auto pen = CreatePen(PS_SOLID, std::max(1, px(2)), RGB(255, 220, 115));
            const auto old_pen = SelectObject(dc, pen);
            MoveToEx(dc, point.x - px(8), point.y, nullptr);
            LineTo(dc, point.x + px(9), point.y);
            MoveToEx(dc, point.x, point.y - px(8), nullptr);
            LineTo(dc, point.x, point.y + px(9));
            SelectObject(dc, old_pen);
            DeleteObject(pen);
        }
        RestoreDC(dc, saved);
    }
    SelectObject(dc, font);
    EndPaint(preview_, &paint);
}

void Diagnostics::pointer_event(UINT message, POINT pos) {
    if (operation_.valid() || !snapshot().frame) {
        return;
    }
    const auto image = image_rect();
    if (message == WM_LBUTTONDOWN && PtInRect(&image, pos)) {
        drag_start_ = pos;
        drag_area_.reset();
        SetCapture(preview_);
    } else if (drag_start_ && (message == WM_MOUSEMOVE || message == WM_LBUTTONUP)) {
        const auto start = to_frame(*drag_start_);
        const auto end = to_frame(pos);
        RECT chosen{std::min(start.x, end.x), std::min(start.y, end.y),
                    std::max(start.x, end.x) + 1, std::max(start.y, end.y) + 1};
        const auto is_drag = std::abs(pos.x - drag_start_->x) >= px(4) ||
                             std::abs(pos.y - drag_start_->y) >= px(4);
        RECT clipped{};
        drag_area_.reset();
        if (is_drag && IntersectRect(&clipped, &chosen, &snapshot().frame->client_area)) {
            drag_area_ = clipped;
        }
        if (message == WM_LBUTTONUP) {
            selection_ = drag_area_;
            click_point_.reset();
            if (selection_) {
                status(L"영역 선택됨  ·  " + std::to_wstring(selection_->right - selection_->left) + L" × " +
                       std::to_wstring(selection_->bottom - selection_->top) + L" px");
            } else if (!is_drag && PtInRect(&snapshot().frame->client_area, end)) {
                click_point_ = end;
                const auto& rows = snapshot().rows;
                const auto row = std::find_if(rows.begin(), rows.end(), [&](const auto& entry) {
                    return entry && (PtInRect(&entry->item_image, end) ||
                                     (entry->buy_button && PtInRect(&*entry->buy_button, end)));
                });
                if (row == rows.end()) {
                    status(L"입력점 선택됨  ·  프레임 좌표 " + std::to_wstring(end.x) + L", " + std::to_wstring(end.y));
                } else {
                    const auto index = row - rows.begin();
                    SendMessageW(control(slot_box), CB_SETCURSEL, index, 0);
                    explicit_slot_ = true;
                    status(std::to_wstring(index + 1) + L"번 슬롯을 선택했습니다.");
                }
            }
            drag_start_.reset();
            drag_area_.reset();
            ReleaseCapture();
        }
        InvalidateRect(preview_, nullptr, FALSE);
    }
}

const desktop::Window& Diagnostics::target() const {
    const auto index = value(target_box);
    if (index <= 0 || static_cast<std::size_t>(index) > targets_.size()) {
        throw std::runtime_error("먼저 대상 창을 선택하세요.");
    }
    return targets_[index - 1];
}

void Diagnostics::reset_target(HWND handle) {
    if (target_handle_ != handle) {
        target_handle_ = handle;
        snapshots_ = {};
        references_ = {};
        zones_ = {};
        pending_purchase_.reset();
        explicit_slot_ = false;
        comparison_.clear();
        select(0);
    }
}

void Diagnostics::reload_targets() {
    targets_ = desktop::list_windows();
    std::erase_if(targets_, [](const auto& item) { return item.process_id == GetCurrentProcessId(); });
    const auto combo = control(target_box);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"대상 창 선택"));
    int previous = 0;
    int game = 0;
    int game_windows = 0;
    for (std::size_t i = 0; i < targets_.size(); ++i) {
        const auto& candidate = targets_[i];
        const auto title = candidate.title + L"  (PID " + std::to_wstring(candidate.process_id) + L")";
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(title.c_str()));
        if (candidate.handle == target_handle_) {
            previous = static_cast<int>(i + 1);
        }
        if (is_game(candidate)) {
            game = static_cast<int>(i + 1);
            ++game_windows;
        }
    }
    const auto index = previous ? previous : (game_windows == 1 ? game : 0);
    SendMessageW(combo, CB_SETCURSEL, index, 0);
    reset_target(index ? targets_[index - 1].handle : nullptr);
    if (index) {
        status(L"대상 창  ·  " + target().title);
    } else {
        status(L"대상 창을 선택하세요. 게임을 연 뒤 창 목록을 새로 고칠 수 있습니다.");
    }
}

void Diagnostics::select(int index) {
    if (active_frame_ != index) {
        explicit_slot_ = false;
    }
    active_frame_ = index;
    SendMessageW(control(frame_box), CB_SETCURSEL, index, 0);
    click_point_.reset();
    selection_.reset();
    drag_start_.reset();
    drag_area_.reset();
    update_preview();
}

void Diagnostics::update_preview() {
    const auto& shot = snapshot();
    const auto dims = shot.frame ? std::to_wstring(shot.frame->width) + L" × " + std::to_wstring(shot.frame->height) : L"";
    SetWindowTextW(control(frame_info), dims.c_str());
    const auto text = comparison_ + (shot.report.empty() ? L"화면을 캡처하고 인식을 실행하세요." : shot.report);
    SetWindowTextW(control(result_box), text.c_str());
    InvalidateRect(preview_, nullptr, FALSE);
}

void Diagnostics::clear_analysis() {
    comparison_.clear();
    for (auto& shot : snapshots_) {
        shot.highlights.clear();
        shot.report.clear();
        shot.slots = {};
        shot.rows = {};
        shot.dialog.reset();
        shot.reroll_confirmation.reset();
        shot.list_edge.reset();
    }
    update_preview();
}

template<class Work> void Diagnostics::run(std::wstring message, Work work) {
    if (operation_.valid()) {
        return;
    }
    log_->add(message);
    stop_ = std::stop_source{};
    const auto token = stop_.get_token();
    operation_ = std::async(std::launch::async, [work = std::move(work), token] {
        winrt::init_apartment();
        struct Apartment { ~Apartment() { winrt::uninit_apartment(); } } apartment;
        return work(token);
    });
    working(true);
    status(message);
    update_log();
    SetTimer(window_, 1, 16, nullptr);
}

void Diagnostics::working(bool busy) {
    for (const auto id : {wheel_up, wheel_down, threshold_percent, purchase_in_order, purchase_button,
                          purchase_confirm_button, reroll_button, reroll_confirm_button, automatic_start,
                          automatic_repetitions, overseer_check, overseer_percent, save_settings_button}) {
        EnableWindow(control(id), !busy);
    }
    EnableWindow(control(automatic_stop), busy && automatic_progress_ && !stop_.stop_requested());
    for (std::size_t i = 0; i < diagnostic_timing::fields.size(); ++i) {
        EnableWindow(control(timing_input(i)), !busy);
    }
    for (std::size_t i = 0; i < stage_labels.size(); ++i) {
        EnableWindow(control(stage_input(i)), !busy);
    }
}

void Diagnostics::show_purchase_counts(automatic_shop::PurchaseCounts counts) {
    if (counts != displayed_counts_) {
        SetWindowTextW(control(covenant_count), std::to_wstring(counts.covenant).c_str());
        SetWindowTextW(control(mystic_count), std::to_wstring(counts.mystic).c_str());
        displayed_counts_ = counts;
    }
}

void Diagnostics::update_log() {
    if (auto text = log_->read(displayed_log_)) {
        const auto box = control(log_box);
        SetWindowTextW(box, text->c_str());
        SendMessageW(box, EM_SETSEL, text->size(), text->size());
        SendMessageW(box, EM_SCROLLCARET, 0, 0);
    }
}

std::optional<diagnostic_timing::Setting> Diagnostics::read_timing_field(std::size_t index) const {
    std::array<wchar_t, 12> text{};
    const auto length = GetWindowTextW(control(timing_input(index)), text.data(), static_cast<int>(text.size()));
    return diagnostic_timing::parse(diagnostic_timing::fields[index],
                                    std::wstring_view(text.data(), static_cast<std::size_t>(length)));
}

RunTiming Diagnostics::timing_settings(const automatic_shop::Selection& stages) {
    using automatic_shop::selected;
    using automatic_shop::Stage;
    const auto buying = selected(stages, Stage::buying);
    const auto auditing = selected(stages, Stage::checking);
    const auto confirming = selected(stages, Stage::confirming_refresh);
    const std::array used{selected(stages, Stage::scanning) || buying || auditing, buying, buying, auditing,
                          confirming, confirming || selected(stages, Stage::checking_new_list)};
    auto profile = diagnostic_timing::defaults();
    for (std::size_t i = 0; i < profile.size(); ++i) {
        if (!used[i]) {
            continue;
        }
        const auto value = read_timing_field(i);
        if (!value) {
            SetFocus(control(timing_input(i)));
            throw std::invalid_argument(winrt::to_string(std::wstring(diagnostic_timing::fields[i].label) +
                                                         L" 대기 시간은 빈 칸이나 0 이상의 정수로 입력하세요."));
        }
        profile[i] = *value;
    }
    return {profile, log_};
}

int Diagnostics::overseer_percentage() const {
    std::array<wchar_t, 4> input{};
    const auto length = GetWindowTextW(control(overseer_percent), input.data(), static_cast<int>(input.size()));
    const std::wstring_view entered(input.data(), static_cast<std::size_t>(length));
    BOOL valid = FALSE;
    const auto value = GetDlgItemInt(window_, overseer_percent, &valid, FALSE);
    if (!valid || entered.find_first_not_of(L"0123456789") != std::wstring_view::npos ||
        value < diagnostic_settings::min_overseer_percent || value > diagnostic_settings::max_overseer_percent) {
        SetFocus(control(overseer_percent));
        throw std::invalid_argument("오버시어 기준은 70~100 사이의 정수로 입력하세요.");
    }
    return static_cast<int>(value);
}

void Diagnostics::load_preferences() {
    try {
        const auto settings = diagnostic_settings::load(diagnostic_settings::user_path());
        if (settings) {
            for (std::size_t i = 0; i < settings->timing.size(); ++i) {
                const auto& setting = settings->timing[i];
                const auto value = setting.use_default ? std::wstring{} : std::to_wstring(setting.delay.count());
                SetWindowTextW(control(timing_input(i)), value.c_str());
            }
            SetWindowTextW(control(overseer_percent), std::to_wstring(settings->overseer_percent).c_str());
            status(L"저장한 대기 시간과 오버시어 기준을 불러왔습니다.");
        }
    } catch (const std::exception&) {
        status(L"저장한 설정을 읽지 못했습니다. 기본값을 사용합니다.");
    }
}

void Diagnostics::save_preferences() {
    const diagnostic_settings::Values settings{timing_settings().profile, overseer_percentage()};
    diagnostic_settings::save(diagnostic_settings::user_path(), settings);
    status(L"단계별 대기 시간과 오버시어 기준을 저장했습니다.");
}

void Diagnostics::update_automatic_progress() {
    if (!automatic_progress_ || stop_.stop_requested()) {
        return;
    }
    const auto& progress = *automatic_progress_;
    std::wstring text = L"자동 진행 · " + std::to_wstring(progress.round.load());
    if (progress.limit) {
        text += L"/" + std::to_wstring(progress.limit);
    }
    text += L"회차 · ";
    switch (progress.stage.load()) {
    case automatic_shop::Stage::scanning: text += L"상단·하단 캡처 및 상품 탐색"; break;
    case automatic_shop::Stage::buying: text += std::to_wstring(progress.slot.load() + 1) + L"번 구매 확인"; break;
    case automatic_shop::Stage::checking: text += L"오버시어가 상품 목록을 다시 검사하는 중"; break;
    case automatic_shop::Stage::opening_refresh: text += L"즉시 갱신 클릭"; break;
    case automatic_shop::Stage::confirming_refresh: text += L"갱신 확인창 검사 및 클릭"; break;
    case automatic_shop::Stage::checking_new_list: text += L"신규 목록 확인"; break;
    }
    if (text != progress_text_) {
        status(text);
        progress_text_ = std::move(text);
    }
}

double Diagnostics::item_threshold() const {
    BOOL valid = FALSE;
    const auto threshold = GetDlgItemInt(window_, threshold_percent, &valid, FALSE);
    if (!valid || threshold < 70 || threshold > 100) {
        throw std::invalid_argument("상품 기준 점수를 70~100 사이의 정수로 입력하세요.");
    }
    return threshold / 100.0;
}

void Diagnostics::poll_operation() {
    update_log();
    if (automatic_progress_) {
        show_purchase_counts({automatic_progress_->covenant.load(), automatic_progress_->mystic.load()});
    }
    if (!operation_.valid() || operation_.wait_for(0ms) != std::future_status::ready) {
        update_automatic_progress();
        return;
    }
    KillTimer(window_, 1);
    try {
        auto update = operation_.get();
        if (update.clear_calibration) {
            snapshots_ = {};
            references_ = {};
            zones_ = {};
            pending_purchase_.reset();
        }
        if (update.clear_pending_purchase) {
            pending_purchase_.reset();
        }
        if (update.clear_saved_frames) {
            snapshots_ = {};
            comparison_.clear();
        }
        if (update.pending_purchase) {
            pending_purchase_ = update.pending_purchase;
        }
        if (update.clear_calibration || update.select_frame || !update.comparison.empty()) {
            comparison_ = std::move(update.comparison);
        }
        for (int index = 0; index < frame_count; ++index) {
            if (update.snapshots[index]) {
                auto replacement = std::move(*update.snapshots[index]);
                const auto& old = snapshots_[index].frame;
                if (old && !EqualRect(&old->client_area, &replacement.frame->client_area)) {
                    zones_[index] = {};
                }
                snapshots_[index] = std::move(replacement);
            }
        }
        if (update.select_frame) {
            select(*update.select_frame);
        } else {
            update_preview();
        }
        if (update.select_slot) {
            SendMessageW(control(slot_box), CB_SETCURSEL, *update.select_slot, 0);
        }
        status(update.status);
        if (!update.status.empty()) {
            log_->add(update.status);
        }
    } catch (const winrt::hresult_error& error) {
        const auto message = L"Windows 오류  ·  " + std::wstring(error.message().c_str());
        status(message);
        log_->add(message);
    } catch (const std::system_error& error) {
        const auto message = windows_error_text(error);
        status(message);
        log_->add(message);
    } catch (const std::exception& error) {
        const auto message = L"작업 중단  ·  " + std::wstring(winrt::to_hstring(error.what()).c_str());
        status(message);
        log_->add(message);
    }
    update_log();
    automatic_progress_.reset();
    progress_text_.clear();
    if (closing_) {
        DestroyWindow(window_);
    } else {
        working(false);
    }
}

void Diagnostics::capture(Control id) {
    const auto window = target();
    const bool scroll = id == wheel_up || id == wheel_down;
    const auto index = id == capture_top ? 1 : (id == capture_bottom ? 2 : 0);
    const auto old_frame = snapshot().frame;
    const auto point = click_point_;
    const bool drag = SendMessageW(control(drag_scroll), BM_GETCHECK, 0, 0) == BST_CHECKED;
    const auto timing = scroll ? std::optional<RunTiming>(timing_settings()) : std::nullopt;
    run(scroll ? L"스크롤 입력을 보내는 중…" : L"대상 창의 화면을 캡처하는 중…",
        [window, id, index, scroll, drag, old_frame, point, timing, assets = assets_](std::stop_token token) {
            Update update;
            ensure_target(window);
            if (scroll) {
                const auto anchor = old_frame && point ? std::optional(client_point(window, *old_frame, *point)) : std::nullopt;
                const auto edge = id == wheel_up ? shop::Edge::top : shop::Edge::bottom;
                const auto mode = drag ? ScrollMode::drag : ScrollMode::wheel;
                const auto frame = reach_shop_edge(window, assets, edge, mode, token, *timing, anchor);
                update.status = frame
                    ? (edge == shop::Edge::top ? L"목록 최상단을 확인했습니다." : L"목록 최하단을 확인했습니다.")
                    : (edge == shop::Edge::top ? L"목록 최상단을 확인하지 못했습니다." : L"목록 최하단을 확인하지 못했습니다.");
            } else {
                update.snapshots[index] = Snapshot{capture_window(window)};
                update.select_frame = index;
                update.status = std::wstring(frame_names[index]) + L" 화면을 캡처했습니다.";
            }
            return update;
        });
}

void Diagnostics::recognize(bool both) {
    const auto current = active_frame_;
    const auto first = both ? snapshots_[1].frame : snapshot().frame;
    const auto second = both ? snapshots_[2].frame : nullptr;
    if (!first || (both && !second)) {
        status(both ? L"상단·하단 화면을 각각 캡처하세요." : L"먼저 화면을 캡처하세요.");
        return;
    }
    if (both && !EqualRect(&first->client_area, &second->client_area)) {
        status(L"같은 창 크기에서 상단·하단 화면을 다시 캡처하세요.");
        return;
    }
    const auto threshold = item_threshold();
    const auto selected_slot = value(slot_box);
    const auto allow_fallback = !explicit_slot_;
    run(L"저장된 이미지에서 등록한 기준을 찾는 중…",
        [first, second, current, both, refs = references_, zones = zones_, assets = assets_, threshold,
         selected_slot, allow_fallback](std::stop_token token) {
            Update update;
            if (both) {
                update.snapshots[1] = analyze(first, assets, refs, zones[1], shop::Edge::top, threshold);
                if (token.stop_requested()) {
                    return update;
                }
                update.snapshots[2] = analyze(second, assets, refs, zones[2], shop::Edge::bottom, threshold);
                update.comparison = combine(*update.snapshots[1], *update.snapshots[2]);
            } else {
                update.snapshots[current] = analyze(first, assets, refs, zones[current], frame_edge(current), threshold);
            }
            auto selected_frame = both && current == 0 ? 1 : current;
            if (both) {
                const auto plan = shop_layout::purchase_plan(buyable_slots(*update.snapshots[1]),
                                                             buyable_slots(*update.snapshots[2]));
                if (allow_fallback && plan.size() == 1) {
                    selected_frame = plan.front().edge == shop::Edge::top ? 1 : 2;
                    update.select_slot = plan.front().index;
                }
            }
            if (!update.select_slot) {
                update.select_slot = shop_layout::choose_slot(buyable_slots(*update.snapshots[selected_frame]), selected_slot,
                                                             allow_fallback);
            }
            update.select_frame = selected_frame;
            update.status = both ? L"상단·하단 통합 인식을 완료했습니다." : L"이 화면의 인식을 완료했습니다.";
            if (update.select_slot) {
                update.status += L"  " + std::to_wstring(*update.select_slot + 1) + L"번 슬롯 선택";
            }
            return update;
        });
}

void Diagnostics::register_area(bool reference, bool erase) {
    if (reference) {
        const auto label = value(label_box);
        if (erase) {
            references_[label].reset();
        } else {
            if (!selection_ || !snapshot().frame) {
                status(L"미리보기에서 대상 이미지 위를 드래그하세요.");
                return;
            }
            references_[label] = recognition::make_template(*snapshot().frame, *selection_);
        }
        clear_analysis();
        status(std::wstring(label_names[label]) + (erase ? L" 기준을 지웠습니다." : L" 기준을 등록했습니다."));
    } else {
        const auto slot = value(slot_box);
        if (!erase && !selection_) {
            status(L"미리보기에서 해당 상품 슬롯 전체를 드래그하세요.");
            return;
        }
        zones_[active_frame_][slot] = erase ? std::nullopt : selection_;
        clear_analysis();
        status(std::wstring(frame_names[active_frame_]) + L" 화면의 " + std::to_wstring(slot + 1) +
               (erase ? L"번 슬롯 영역을 지웠습니다." : L"번 슬롯 영역을 등록했습니다."));
    }
}

void Diagnostics::resize_target() {
    const auto window = target();
    const auto read_size = [&](Control id) {
        BOOL valid = FALSE;
        const auto number = GetDlgItemInt(window_, id, &valid, FALSE);
        if (!valid || number == 0 || number > 16'384) {
            throw std::invalid_argument("창 크기를 1~16384 사이의 픽셀 값으로 입력하세요.");
        }
        return static_cast<LONG>(number);
    };
    const SIZE requested{read_size(resize_width), read_size(resize_height)};
    run(L"대상 창의 크기를 조정하는 중…", [window, requested](std::stop_token token) {
        ensure_target(window);
        if (token.stop_requested()) {
            return Update{};
        }
        RECT before{};
        GetClientRect(window.handle, &before);
        const auto actual = desktop::fit_window(window.handle, requested);
        Update update;
        update.status = L"클라이언트 크기  ·  " + std::to_wstring(actual.cx) + L" × " + std::to_wstring(actual.cy);
        update.clear_calibration = actual.cx != before.right || actual.cy != before.bottom;
        if (update.clear_calibration) {
            update.select_frame = 0;
            update.status += L"  ·  다시 캡처하고 기준을 등록하세요.";
        }
        return update;
    });
}

void Diagnostics::input(bool move_only) {
    const auto window = target();
    const auto point = click_point_;
    const auto old_frame = snapshot().frame;
    if (!point || !old_frame) {
        status(L"미리보기에서 입력점을 클릭하세요.");
        return;
    }
    run(L"현재 대상 화면에서 입력 위치를 확인하는 중…",
        [window, move_only, point = *point, old_frame](std::stop_token token) {
            const auto fresh = capture_window(window);
            if (!EqualRect(&old_frame->client_area, &fresh->client_area)) {
                throw std::runtime_error("대상 창 크기가 달라졌습니다. 다시 캡처하세요.");
            }
            if (!move_only) {
                RECT area{point.x - 10, point.y - 10, point.x + 11, point.y + 11};
                IntersectRect(&area, &area, &old_frame->client_area);
                const auto patch = recognition::make_template(*old_frame, area);
                if (!recognition::find(*fresh, patch, area)) {
                    throw std::runtime_error("선택한 위치의 이미지가 변했습니다. 다시 캡처한 뒤 선택하세요.");
                }
            }
            if (token.stop_requested()) {
                return Update{};
            }
            const auto coordinates = client_point(window, *fresh, point);
            if (move_only) {
                desktop::post_mouse_move(window.handle, coordinates);
            } else {
                desktop::post_click(window.handle, coordinates);
            }
            Update update;
            update.status = move_only ? L"포인터 이동 메시지를 보냈습니다." : L"클릭 메시지 전송  ·  새 캡처로 반응을 확인하세요.";
            return update;
        });
}

void Diagnostics::purchase_action(bool confirm) {
    const auto window = target();
    const auto pending = pending_purchase_;
    if (confirm && !pending) {
        status(L"먼저 슬롯을 골라 구입 클릭으로 확인창을 여세요.");
        return;
    }
    const auto previous = snapshot().frame;
    if (!confirm && !previous) {
        status(L"상단 또는 하단 목록을 캡처한 뒤 구매할 슬롯을 고르세요.");
        return;
    }
    const auto edge = frame_edge(active_frame_);
    const auto slot = value(slot_box);
    const auto allow_fallback = !explicit_slot_;
    const auto threshold = item_threshold();
    const auto timing = timing_settings();
    run(confirm ? L"구매 확인창의 상품 이미지를 확인하는 중…" : L"선택한 슬롯의 상품과 구입 버튼을 확인하는 중…",
        [window, pending, previous, confirm, slot, edge, threshold, refs = references_, assets = assets_,
         allow_fallback, timing](std::stop_token token) {
            Update update;
            if (confirm) {
                const auto fresh = capture_window(window);
                const auto dialog = shop_layout::locate_purchase(*fresh, assets);
                if (!dialog || recognized_item(identify_item(*fresh, assets, refs, dialog->item_image, threshold).reading)
                                   != pending->item) {
                    update.snapshots[0] = analyze(fresh, assets, refs, {}, std::nullopt, threshold);
                    update.select_frame = 0;
                    update.clear_pending_purchase = !dialog && shop_layout::is_shop(*fresh, assets) &&
                        !shop_layout::locate_reroll_confirmation(*fresh, assets);
                    update.status = L"구매 확인창의 상품이 앞서 선택한 상품과 일치하는지 확인하지 못했습니다.";
                    return update;
                }
                if (!token.stop_requested()) {
                    desktop::post_click(window.handle, client_point(window, *fresh, purchase_confirmation_point(dialog->confirm_button)));
                    update.clear_pending_purchase = true;
                    timing.log->add(L"구매 확인 클릭 전송");
                    timing.pause(diagnostic_timing::Stage::after_purchase_confirm, token);
                    update.status = L"구매 확인 클릭을 보냈습니다. 새 캡처로 구매 결과를 확인하세요.";
                }
                return update;
            }

            const auto old_candidates = buyable_slots(analyze(previous, assets, refs, {}, edge, threshold));
            const auto selected = shop_layout::choose_slot(old_candidates, slot, allow_fallback);
            if (!selected) {
                update.status = allow_fallback ? L"구매할 번호를 선택하세요. 1~4번은 상단, 5~6번은 하단을 사용합니다."
                    : L"선택한 " + std::to_wstring(slot + 1) + L"번의 상품과 구입 버튼을 함께 확인하지 못했습니다.";
                return update;
            }
            const auto index = *selected;
            update.select_slot = index;
            const auto fresh = capture_window(window);
            const auto rows = shop_layout::locate_rows(*fresh, assets, shop_layout::purchase_edge(index));
            if (!EqualRect(&previous->client_area, &fresh->client_area) || !rows[index] || !rows[index]->buy_button) {
                update.status = std::to_wstring(index + 1) + L"번 구입 버튼을 확인할 수 없습니다. 해당 상단 또는 하단을 다시 확인하세요.";
                return update;
            }
            const auto expected = old_candidates[index];
            if (recognized_item(identify_item(*fresh, assets, refs, rows[index]->item_image, threshold).reading) != expected) {
                update.status = L"선택한 슬롯의 상품 이미지가 기준과 일치하는지 확인하지 못했습니다.";
                return update;
            }
            if (token.stop_requested()) {
                return update;
            }
            desktop::post_click(window.handle, client_point(window, *fresh, center(*rows[index]->buy_button)));
            timing.log->add(std::to_wstring(index + 1) + L"번 구입 클릭 전송");
            update.pending_purchase = PendingPurchase{static_cast<int>(index), *expected};
            update.status = L"구입 클릭을 보냈습니다. 확인창을 캡처하거나 구매 확인을 누르세요.";

            // Retain the pending item even if the target is slow to produce another frame.
            try {
                if (auto after = confirmation_after_delay(window, 1050ms, diagnostic_timing::Stage::before_purchase_confirm,
                        timing, token, [&](const auto& frame) {
                        return shop_layout::locate_purchase(frame, assets).has_value();
                    })) {
                    update.snapshots[0] = analyze(after, assets, refs, {}, std::nullopt, threshold);
                    update.select_frame = 0;
                    update.status = std::to_wstring(index + 1) + L"번의 상품 구입 확인창을 확인했습니다.";
                }
            } catch (const winrt::hresult_error&) {
                // A new capture can be requested without posting the first click again.
            } catch (const std::runtime_error&) {
                // Preserve the pending item when capture or target geometry changes.
            }
            return update;
        });
}

void Diagnostics::reroll_action(bool confirm) {
    const auto window = target();
    const auto threshold = item_threshold();
    const auto timing = timing_settings();
    run(confirm ? L"즉시 갱신 확인창을 확인하는 중…" : L"비밀상점의 즉시 갱신 버튼을 확인하는 중…",
        [window, confirm, threshold, timing, assets = assets_, refs = references_](std::stop_token token) {
            Update update;
            const auto fresh = capture_window(window);
            const auto location = confirm ? shop_layout::locate_reroll_confirmation(*fresh, assets)
                                          : shop_layout::locate_reroll_button(*fresh, assets);
            if (!location) {
                update.status = confirm ? L"하늘석 즉시 갱신 문구와 파란 확인 버튼을 찾지 못했습니다."
                                        : L"비밀상점에서 즉시 갱신 버튼을 찾지 못했습니다.";
                return update;
            }
            if (token.stop_requested()) {
                return update;
            }
            desktop::post_click(window.handle, client_point(window, *fresh, center(*location)));
            update.clear_pending_purchase = true;
            if (confirm) {
                update.clear_saved_frames = true;
                update.select_frame = 0;
                timing.log->add(L"리롤 확인 클릭 전송");
                timing.pause(diagnostic_timing::Stage::after_reroll_confirm, token);
                update.status = L"즉시 갱신 확인 클릭을 보냈습니다. 갱신 후 상단·하단을 새로 캡처하세요.";
                return update;
            }
            timing.log->add(L"리롤 클릭 전송");
            update.status = L"즉시 갱신 클릭을 보냈습니다. 확인창이 뜨면 리롤 확인을 누르세요.";
            try {
                if (auto after = confirmation_after_delay(window, 1200ms, diagnostic_timing::Stage::before_reroll_confirm,
                        timing, token, [&](const auto& frame) {
                        return shop_layout::locate_reroll_confirmation(frame, assets).has_value();
                    })) {
                    update.snapshots[0] = analyze(after, assets, refs, {}, std::nullopt, threshold);
                    update.select_frame = 0;
                    update.status = L"즉시 갱신 확인창을 감지했습니다. 리롤 확인 버튼으로 진행할 수 있습니다.";
                }
            } catch (const winrt::hresult_error&) {
                // The next explicit capture can inspect a slow confirmation.
            } catch (const std::runtime_error&) {
                // Preserve the posted-input status if capture was interrupted.
            }
            return update;
        });
}

void Diagnostics::inspect_saved_frame() {
    const auto frame = snapshot().frame;
    if (!frame) {
        status(L"오버시어 검사에 사용할 화면을 먼저 저장하세요.");
        return;
    }
    const auto view = active_frame_;
    const auto threshold = item_threshold();
    const auto audit_threshold = overseer_percentage() / 100.0;
    run(L"저장한 화면을 오버시어로 검사하는 중…", [frame, view, threshold, audit_threshold, refs = references_, assets = assets_]
        (std::stop_token token) {
            Update update;
            auto edge = frame_edge(view);
            if (!edge) {
                const auto rows = shop_layout::locate_rows(*frame, assets, std::nullopt);
                edge = covers_edge(rows, shop::Edge::top) ? shop::Edge::top : shop::Edge::bottom;
            }
            const auto result = audit_frame(frame, assets, refs, *edge, {}, threshold, audit_threshold, token, update, view);
            if (result.success) {
                update.snapshots[view] = analyze(frame, assets, refs, {}, *edge, threshold);
                update.snapshots[view]->report = L"오버시어: 남은 갈피 미검출\r\n\r\n" + update.snapshots[view]->report;
                update.select_frame = view;
            }
            update.status = result.success ? L"저장한 화면에서 남은 갈피를 발견하지 못했습니다." : result.message;
            return update;
        });
}

void Diagnostics::purchase_all() {
    const auto window = target();
    const auto top = snapshots_[1].frame;
    const auto bottom = snapshots_[2].frame;
    if (!top || !bottom || !EqualRect(&top->client_area, &bottom->client_area)) {
        status(L"같은 창 크기에서 상단과 하단 화면을 각각 저장하세요.");
        return;
    }
    const auto threshold = item_threshold();
    const bool drag = SendMessageW(control(drag_scroll), BM_GETCHECK, 0, 0) == BST_CHECKED;
    const auto timing = timing_settings();
    run(L"상단 1~4번과 하단 5~6번의 구매 순서를 확인하는 중…",
        [window, top, bottom, threshold, drag, timing, refs = references_, assets = assets_](std::stop_token token) {
            Update update;
            const auto upper = analyze(top, assets, refs, {}, shop::Edge::top, threshold);
            const auto lower = analyze(bottom, assets, refs, {}, shop::Edge::bottom, threshold);
            if (upper.list_edge != shop::Edge::top || lower.list_edge != shop::Edge::bottom) {
                update.status = L"상단과 하단의 위치를 확인할 수 없습니다. 각각 다시 캡처하세요.";
                return update;
            }
            const auto overlap = shop_layout::compare_scroll_overlap(*top, *bottom, assets);
            if (!overlap || !overlap->matches()) {
                update.status = L"상·하단에서 3·4번 상품의 일치를 확인하지 못했습니다. 두 화면을 다시 저장하세요.";
                return update;
            }
            const auto plan = shop_layout::purchase_plan(buyable_slots(upper), buyable_slots(lower));
            update.comparison = combine(upper, lower);
            if (plan.empty()) {
                update.status = L"구입 버튼과 갈피가 함께 확인된 슬롯이 없습니다.";
                return update;
            }
            const auto initial = capture_window(window);
            if (shop_layout::locate_purchase(*initial, assets) || shop_layout::locate_reroll_confirmation(*initial, assets)) {
                update.status = L"열려 있는 확인창을 먼저 처리하세요.";
                return update;
            }
            update.clear_pending_purchase = true;
            std::size_t completed = 0;
            for (const auto& item : plan) {
                if (token.stop_requested()) {
                    break;
                }
                update.select_slot = item.index;
                const auto result = buy_one(window, assets, refs, threshold, drag ? ScrollMode::drag : ScrollMode::wheel, timing, token, item, &update);
                if (!result.success) {
                    update.status = std::to_wstring(completed) + L"건 구매 확인 · " + result.message;
                    return update;
                }
                ++completed;
            }
            update.status = std::to_wstring(completed) + L"건 구매 확인 · " + plan_numbers(plan);
            return update;
        });
}

void Diagnostics::start_automatic() {
    const auto window = target();
    automatic_shop::Selection selection{};
    std::wstring selected_stages = L"자동 진행 단계";
    for (std::size_t i = 0; i < selection.size(); ++i) {
        selection[i] = SendMessageW(control(stage_input(i)), BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (selection[i]) {
            selected_stages += L" · " + std::wstring(stage_labels[i]);
        }
    }
    if (std::none_of(selection.begin(), selection.end(), [](bool enabled) { return enabled; })) {
        status(L"자동 진행 단계를 하나 이상 선택하세요.");
        return;
    }
    using automatic_shop::Stage;
    using automatic_shop::selected;
    const auto threshold = selected(selection, Stage::scanning) || selected(selection, Stage::buying)
        ? item_threshold() : shop_layout::default_item_similarity;
    const auto audit_threshold = selected(selection, Stage::checking)
        ? overseer_percentage() / 100.0 : diagnostic_settings::default_overseer_percent / 100.0;
    std::optional<std::vector<shop_layout::PurchaseTarget>> saved_plan;
    if (selected(selection, Stage::buying) && !selected(selection, Stage::scanning)) {
        const auto& upper = snapshots_[1];
        const auto& lower = snapshots_[2];
        if (upper.list_edge != shop::Edge::top || lower.list_edge != shop::Edge::bottom ||
            !upper.frame || !lower.frame || !EqualRect(&upper.frame->client_area, &lower.frame->client_area)) {
            status(L"구매만 실행하려면 상·하단을 저장하고 상·하단 합쳐 인식을 먼저 실행하세요.");
            return;
        }
        const auto overlap = shop_layout::compare_scroll_overlap(*upper.frame, *lower.frame, assets_);
        if (!overlap || !overlap->matches()) {
            status(L"상·하단에서 3·4번 상품의 일치를 확인하지 못했습니다. 두 화면을 다시 저장하세요.");
            return;
        }
        saved_plan = shop_layout::purchase_plan(buyable_slots(upper), buyable_slots(lower));
    }
    std::array<wchar_t, 11> repetitions{};
    const auto length = GetWindowTextW(control(automatic_repetitions), repetitions.data(),
                                       static_cast<int>(repetitions.size()));
    const std::wstring_view entered(repetitions.data(), static_cast<std::size_t>(length));
    BOOL valid = FALSE;
    const auto round_limit = GetDlgItemInt(window_, automatic_repetitions, &valid, FALSE);
    if (!valid || entered.empty() || entered.find_first_not_of(L"0123456789") != std::wstring_view::npos) {
        status(L"반복 횟수를 0 이상의 정수로 입력하세요. 0은 무제한입니다.");
        SetFocus(control(automatic_repetitions));
        return;
    }
    const bool drag = SendMessageW(control(drag_scroll), BM_GETCHECK, 0, 0) == BST_CHECKED;
    const auto timing = timing_settings(selection);
    timing.log->add(selected_stages);
    automatic_progress_ = std::make_shared<AutomaticProgress>();
    automatic_progress_->limit = round_limit;
    automatic_progress_->stage.store(automatic_shop::stages[std::find(selection.begin(), selection.end(), true) - selection.begin()]);
    try {
        const auto scroll = drag ? ScrollMode::drag : ScrollMode::wheel;
        run(L"자동 진행을 시작합니다.", [window, timing, refs = references_, assets = assets_,
             progress = automatic_progress_, audit_threshold,
             options = Options{threshold, scroll, round_limit, selection, std::move(saved_plan)}]
             (std::stop_token token) {
            Update update;
            const auto audit = [&](const std::vector<shop_layout::PurchaseTarget>& receipts, FramePtr& audited_top) {
                return audit_shop(window, assets, refs, options.item_threshold, audit_threshold, options.scroll,
                                  timing, token, receipts, audited_top, update);
            };
            const auto result = shop_session::run(window, assets, refs, timing, options, token,
                [progress](Stage stage, std::size_t round, std::optional<std::size_t> slot) {
                    progress->round.store(round);
                    progress->slot.store(slot.value_or(0));
                    progress->stage.store(stage);
                },
                [progress](automatic_shop::PurchaseCounts counts) {
                    progress->covenant.store(counts.covenant);
                    progress->mystic.store(counts.mystic);
                }, &update, audit);
            update.status = summary(result);
            return update;
        });
        show_purchase_counts({});
    } catch (...) {
        automatic_progress_.reset();
        throw;
    }
}

void Diagnostics::command(Control id, WORD notification) {
    if (id == automatic_stop && notification == BN_CLICKED && automatic_progress_ && operation_.valid()) {
        stop_.request_stop();
        EnableWindow(control(automatic_stop), FALSE);
        constexpr auto message = L"정지 요청을 받았습니다. 진행 중인 캡처나 입력 처리를 마치는 중…";
        status(message);
        log_->add(message);
        update_log();
        return;
    }
    if (operation_.valid() || closing_) {
        if (id == target_box) {
            const auto old = std::find_if(targets_.begin(), targets_.end(),
                                          [&](const auto& candidate) { return candidate.handle == target_handle_; });
            SendMessageW(control(target_box), CB_SETCURSEL, old == targets_.end() ? 0 : old - targets_.begin() + 1, 0);
        } else if (id == frame_box) {
            SendMessageW(control(frame_box), CB_SETCURSEL, active_frame_, 0);
        }
        return;
    }
    if (notification == CBN_SELCHANGE && id == target_box) {
        const auto index = value(target_box);
        reset_target(index > 0 ? target().handle : nullptr);
        status(index > 0 ? L"대상 창  ·  " + target().title : L"대상 창을 선택하세요.");
        return;
    }
    if (notification == CBN_SELCHANGE && id == frame_box) {
        select(value(frame_box));
        return;
    }
    if (notification == CBN_SELCHANGE && id == slot_box) {
        explicit_slot_ = true;
        return;
    }
    if (notification == EN_CHANGE && id == threshold_percent && preview_) {
        clear_analysis();
        return;
    }
    if (notification != BN_CLICKED) {
        return;
    }
    switch (id) {
    case reload_windows: reload_targets(); break;
    case resize_button: resize_target(); break;
    case capture_current: case wheel_up: case wheel_down: case capture_top: case capture_bottom: capture(id); break;
    case reroll_button: reroll_action(false); break;
    case reroll_confirm_button: reroll_action(true); break;
    case purchase_button: purchase_action(false); break;
    case purchase_confirm_button: purchase_action(true); break;
    case move_button: input(true); break;
    case click_point_button: input(false); break;
    case purchase_in_order: purchase_all(); break;
    case automatic_start: start_automatic(); break;
    case save_reference: register_area(true, false); break;
    case erase_reference: register_area(true, true); break;
    case save_slot: register_area(false, false); break;
    case erase_slot: register_area(false, true); break;
    case recognize_one: recognize(false); break;
    case recognize_both: recognize(true); break;
    case overseer_check: inspect_saved_frame(); break;
    case save_settings_button: save_preferences(); break;
    default: break;
    }
}

LRESULT CALLBACK Diagnostics::window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        const auto* creation = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        auto* ui = static_cast<Diagnostics*>(creation->lpCreateParams);
        ui->window_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ui));
    }
    auto* ui = reinterpret_cast<Diagnostics*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!ui) {
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
    try {
        switch (message) {
        case WM_CREATE: ui->create_controls(); return 0;
        case WM_SIZE: ui->layout(LOWORD(lparam), HIWORD(lparam)); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: ui->paint_window(); return 0;
        case WM_COMMAND: ui->command(static_cast<Control>(LOWORD(wparam)), HIWORD(wparam)); return 0;
        case WM_TIMER: ui->poll_operation(); return 0;
        case WM_GETMINMAXINFO: {
            auto& metrics = *reinterpret_cast<MINMAXINFO*>(lparam);
            metrics.ptMinTrackSize = {ui->px(1020), ui->px(742)};
            return 0;
        }
        case WM_DPICHANGED: {
            ui->dpi_ = HIWORD(wparam);
            ui->set_fonts();
            const auto& wanted = *reinterpret_cast<const RECT*>(lparam);
            SetWindowPos(hwnd, nullptr, wanted.left, wanted.top, wanted.right - wanted.left, wanted.bottom - wanted.top,
                         SWP_NOACTIVATE | SWP_NOZORDER);
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            const auto dc = reinterpret_cast<HDC>(wparam);
            const auto child = reinterpret_cast<HWND>(lparam);
            SetTextColor(dc, RGB(30, 54, 79));
            if (child == ui->control(result_box) || child == ui->control(log_box) ||
                child == ui->control(covenant_count) || child == ui->control(mystic_count)) {
                SetBkColor(dc, RGB(255, 255, 255));
                return reinterpret_cast<LRESULT>(GetStockObject(WHITE_BRUSH));
            }
            const bool is_footer = child == ui->control(footer);
            SetBkMode(dc, OPAQUE);
            SetBkColor(dc, is_footer ? footer_color : panel_color);
            return reinterpret_cast<LRESULT>(is_footer ? ui->footer_brush_ : ui->panel_brush_);
        }
        case WM_CLOSE:
            if (ui->operation_.valid()) {
                ui->closing_ = true;
                ui->stop_.request_stop();
                ui->status(L"진행 중인 작업을 마치고 창을 닫는 중…");
            } else {
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_DESTROY:
            DeleteObject(ui->font_);
            DeleteObject(ui->heading_font_);
            DeleteObject(ui->panel_brush_);
            DeleteObject(ui->footer_brush_);
            PostQuitMessage(0);
            return 0;
        default: break;
        }
    } catch (const std::system_error& error) {
        if (message == WM_CREATE) {
            return -1;
        }
        ui->status(windows_error_text(error));
        return 0;
    } catch (const std::exception& error) {
        if (message == WM_CREATE) {
            return -1;
        }
        ui->status(L"작업 중단  ·  " + std::wstring(winrt::to_hstring(error.what()).c_str()));
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT CALLBACK Diagnostics::preview_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        const auto* creation = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(creation->lpCreateParams));
    }
    auto* ui = reinterpret_cast<Diagnostics*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (ui) {
        switch (message) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: ui->paint_preview(); return 0;
        case WM_LBUTTONDOWN: case WM_MOUSEMOVE: case WM_LBUTTONUP:
            ui->pointer_event(message, {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
            return 0;
        case WM_RBUTTONUP:
            if (!ui->operation_.valid()) {
                ui->select(ui->active_frame_);
                ui->status(L"미리보기 선택을 지웠습니다.");
            }
            return 0;
        case WM_CAPTURECHANGED:
            ui->drag_start_.reset();
            ui->drag_area_.reset();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        default: break;
        }
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

} // namespace

int run_diagnostics_ui() {
    winrt::init_apartment();
    struct Apartment { ~Apartment() { winrt::uninit_apartment(); } } apartment;
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW type{};
    type.cbSize = sizeof(type);
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_SECRET_SHOP));
    type.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_SECRET_SHOP),
        IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    type.style = CS_HREDRAW | CS_VREDRAW;
    type.lpszClassName = window_class;
    type.lpfnWndProc = Diagnostics::window_proc;
    const auto window_registered = RegisterClassExW(&type);
    type.lpszClassName = preview_class;
    type.lpfnWndProc = Diagnostics::preview_proc;
    type.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    if (!window_registered || !RegisterClassExW(&type)) {
        throw std::runtime_error("진단 창을 등록할 수 없습니다.");
    }

    Diagnostics ui(shop_layout::load_assets());
    const auto dpi = GetDpiForSystem();
    RECT work_area{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work_area, 0);
    const auto width = std::min<LONG>(MulDiv(1440, dpi, 96), work_area.right - work_area.left);
    const auto height = std::min<LONG>(MulDiv(780, dpi, 96), work_area.bottom - work_area.top);
    const auto hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, window_class, L"에픽세븐 비밀상점 진단",
                                     WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                     CW_USEDEFAULT, CW_USEDEFAULT, width, height,
                                     nullptr, nullptr, instance, &ui);
    if (!hwnd) {
        throw std::runtime_error("진단 창을 열 수 없습니다.");
    }
    ShowWindow(hwnd, SW_SHOWNORMAL);
    UpdateWindow(hwnd);
    MSG message{};
    int result;
    while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        if (!IsDialogMessageW(hwnd, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    return result == -1 ? 1 : static_cast<int>(message.wParam);
}
