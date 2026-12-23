#include "app_icon.h"
#include "diagnostic_settings.h"
#include "shop_session.h"

#include <hidusage.h>
#include <winrt/base.h>

#include <algorithm>
#include <future>
#include <stdexcept>

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace {

using namespace std::chrono_literals;

constexpr wchar_t window_class[] = L"SecretShopRunner";
constexpr wchar_t window_title[] = L"에픽세븐 비밀상점";
constexpr DWORD window_style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
constexpr int client_width = 264;
constexpr int client_height = 358;
constexpr UINT_PTR progress_timer = 1;

enum Control { target_label = 100, target_box, refresh, repetitions_label, repetitions, start,
               covenant_label, covenant_count, mystic_label, mystic_count, stop_button, footer };

struct Progress {
    std::size_t round = 1;
    automatic_shop::Stage stage = automatic_shop::Stage::scanning;
    automatic_shop::PurchaseCounts items;
};

struct RunState {
    std::mutex mutex;
    Progress progress;
};

RECT window_bounds(UINT dpi) {
    RECT bounds{0, 0, MulDiv(client_width, dpi, 96), MulDiv(client_height, dpi, 96)};
    AdjustWindowRectExForDpi(&bounds, window_style, FALSE, WS_EX_CONTROLPARENT, dpi);
    return bounds;
}

class Runner {
public:
    static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    ~Runner() {
        if (font_) {
            DeleteObject(font_);
        }
    }

private:
    HWND control(Control id) const { return GetDlgItem(window_, id); }
    void add(Control id, const wchar_t* type, const wchar_t* title, DWORD style, DWORD extended = 0);
    void create_controls();
    void layout(UINT dpi);
    void reload();
    const desktop::Window* selected_target() const;
    void show_target_status();
    void begin();
    void request_stop();
    void poll();
    void set_busy(bool busy);
    void status(std::wstring message);
    void show_counts(automatic_shop::PurchaseCounts items);
    bool register_escape(bool active) const;
    void on_raw_input(HRAWINPUT input);
    void draw_stop(const DRAWITEMSTRUCT& event) const;

    HWND window_ = nullptr;
    HFONT font_ = nullptr;
    std::vector<desktop::Window> targets_;
    std::wstring status_;
    std::shared_ptr<RunLog> log_ = std::make_shared<RunLog>();
    std::shared_ptr<RunState> state_;
    std::future<automatic_shop::Result> operation_;
    std::stop_source stop_;
    automatic_shop::PurchaseCounts displayed_items_;
    UINT limit_ = 0;
    bool background_escape_ = false;
    bool closing_ = false;
};

void Runner::add(Control id, const wchar_t* type, const wchar_t* title, DWORD style, DWORD extended) {
    if (!CreateWindowExW(extended, type, title, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, window_,
                         reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr)) {
        throw std::runtime_error("실사용 앱의 화면을 만들 수 없습니다.");
    }
}

void Runner::create_controls() {
    add(target_label, L"STATIC", L"대상 창", 0);
    add(target_box, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST);
    add(refresh, L"BUTTON", L"창 목록 새로 고침", WS_TABSTOP);
    add(repetitions_label, L"STATIC", L"반복 횟수", SS_CENTER | SS_CENTERIMAGE);
    add(repetitions, L"EDIT", L"1", WS_TABSTOP | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE);
    SendMessageW(control(repetitions), EM_SETLIMITTEXT, 10, 0);
    add(start, L"BUTTON", L"자동 진행", WS_TABSTOP);
    add(covenant_label, L"STATIC", L"성약의 책갈피 구매 횟수", SS_CENTERIMAGE);
    add(covenant_count, L"EDIT", L"0", ES_READONLY | ES_RIGHT | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE);
    add(mystic_label, L"STATIC", L"신비의 메달 구매 횟수", SS_CENTERIMAGE);
    add(mystic_count, L"EDIT", L"0", ES_READONLY | ES_RIGHT | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE);
    add(stop_button, L"BUTTON", L"중지 (Esc)", BS_OWNERDRAW | WS_TABSTOP);
    add(footer, L"STATIC", L"", SS_LEFT | SS_NOPREFIX);
    layout(GetDpiForWindow(window_));
    set_busy(false);
}

void Runner::layout(UINT dpi) {
    const auto scale = [dpi](int value) { return MulDiv(value, dpi, 96); };
    const auto next_font = CreateFontW(-scale(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                       DEFAULT_PITCH, L"Segoe UI");
    const auto font = next_font ? next_font : GetStockObject(DEFAULT_GUI_FONT);
    const auto put = [&](Control id, int x, int y, int width, int height) {
        const auto hwnd = control(id);
        SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        MoveWindow(hwnd, scale(x), scale(y), scale(width), scale(height), TRUE);
    };
    put(target_label, 12, 12, 240, 18);
    put(target_box, 12, 34, 240, 192);
    SendMessageW(control(target_box), CB_SETDROPPEDWIDTH, scale(360), 0);
    put(refresh, 12, 66, 240, 30);
    put(repetitions_label, 158, 106, 94, 19);
    put(start, 12, 128, 134, 32);
    put(repetitions, 158, 130, 94, 28);
    put(covenant_label, 12, 170, 160, 26);
    put(covenant_count, 182, 170, 70, 26);
    put(mystic_label, 12, 202, 160, 26);
    put(mystic_count, 182, 202, 70, 26);
    put(stop_button, 12, 240, 240, 42);
    put(footer, 12, 294, 240, 56);
    if (font_) {
        DeleteObject(font_);
    }
    font_ = next_font;
}

const desktop::Window* Runner::selected_target() const {
    const auto index = SendMessageW(control(target_box), CB_GETCURSEL, 0, 0);
    return index > 0 && static_cast<std::size_t>(index) <= targets_.size() ? &targets_[index - 1] : nullptr;
}

void Runner::show_target_status() {
    status(selected_target() ? L"비밀상점을 열고 자동 진행을 누르세요." : L"목록에서 게임 창을 선택하세요.");
}

void Runner::reload() {
    const auto combo = control(target_box);
    const auto* previous_target = selected_target();
    const auto previous = previous_target ? *previous_target : desktop::Window{};
    auto targets = desktop::list_windows();
    const auto own_pid = GetCurrentProcessId();
    std::erase_if(targets, [own_pid](const auto& target) { return target.process_id == own_pid; });
    targets_ = std::move(targets);

    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    const auto add_entry = [&](const wchar_t* label) {
        const auto index = SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        if (index < 0) {
            SendMessageW(combo, CB_RESETCONTENT, 0, 0);
            throw std::runtime_error("창 목록을 표시할 수 없습니다.");
        }
        return index;
    };
    const auto placeholder = add_entry(L"대상 창 선택");
    auto selected = placeholder;
    auto game = placeholder;
    std::size_t games = 0;
    for (const auto& candidate : targets_) {
        const auto label = candidate.title + L"  (PID " + std::to_wstring(candidate.process_id) + L")";
        const auto index = add_entry(label.c_str());
        if (candidate.handle == previous.handle && candidate.process_id == previous.process_id) {
            selected = index;
        }
        if (shop_session::is_game(candidate)) {
            game = index;
            ++games;
        }
    }
    if (selected == placeholder && games == 1) {
        selected = game;
    }
    SendMessageW(combo, CB_SETCURSEL, selected, 0);
    show_target_status();
}

void Runner::set_busy(bool busy) {
    for (const auto id : {target_box, refresh, repetitions, start}) {
        EnableWindow(control(id), !busy);
    }
    EnableWindow(control(stop_button), busy);
    InvalidateRect(control(stop_button), nullptr, TRUE);
}

void Runner::status(std::wstring message) {
    if (message != status_) {
        status_ = std::move(message);
        SetWindowTextW(control(footer), status_.c_str());
    }
}

void Runner::show_counts(automatic_shop::PurchaseCounts items) {
    if (displayed_items_ != items) {
        displayed_items_ = items;
        SetWindowTextW(control(covenant_count), std::to_wstring(items.covenant / automatic_shop::covenant_per_purchase).c_str());
        SetWindowTextW(control(mystic_count), std::to_wstring(items.mystic / automatic_shop::mystic_per_purchase).c_str());
    }
}

bool Runner::register_escape(bool active) const {
    const auto flags = static_cast<DWORD>(active ? RIDEV_INPUTSINK : RIDEV_REMOVE);
    const RAWINPUTDEVICE device{HID_USAGE_PAGE_GENERIC, HID_USAGE_GENERIC_KEYBOARD,
                                flags, active ? window_ : nullptr};
    return RegisterRawInputDevices(&device, 1, sizeof(device)) != FALSE;
}

void Runner::on_raw_input(HRAWINPUT input) {
    if (!operation_.valid()) {
        return;
    }
    RAWINPUT data{};
    UINT size = sizeof(data);
    const auto copied = GetRawInputData(input, RID_INPUT, &data, &size, sizeof(RAWINPUTHEADER));
    if (copied != static_cast<UINT>(-1) && copied >= sizeof(RAWINPUTHEADER) + sizeof(RAWKEYBOARD) &&
        data.header.dwType == RIM_TYPEKEYBOARD && data.data.keyboard.VKey == VK_ESCAPE &&
        !(data.data.keyboard.Flags & RI_KEY_BREAK)) {
        request_stop();
    }
}

void Runner::begin() {
    if (operation_.valid()) {
        return;
    }
    const auto* selected = selected_target();
    if (!selected) {
        show_target_status();
        SetFocus(control(target_box));
        return;
    }
    std::array<wchar_t, 11> text{};
    const auto length = GetWindowTextW(control(repetitions), text.data(), static_cast<int>(text.size()));
    const std::wstring_view value(text.data(), length);
    BOOL valid = FALSE;
    limit_ = GetDlgItemInt(window_, repetitions, &valid, FALSE);
    if (!valid || !limit_ || value.find_first_not_of(L"0123456789") != std::wstring_view::npos) {
        status(L"반복 횟수에 1 이상의 정수를 입력하세요.");
        SetFocus(control(repetitions));
        return;
    }

    const auto target = *selected;
    shop_session::ensure_target(target);
    state_ = std::make_shared<RunState>();
    stop_ = std::stop_source{};
    if (!SetTimer(window_, progress_timer, 40, nullptr)) {
        throw std::runtime_error("진행 상태 타이머를 시작할 수 없습니다.");
    }
    background_escape_ = register_escape(true);
    try {
        operation_ = std::async(std::launch::async, [target, rounds = limit_, token = stop_.get_token(), log = log_, state = state_] {
            winrt::init_apartment();
            struct Apartment { ~Apartment() { winrt::uninit_apartment(); } } apartment;
            const auto settings = diagnostic_settings::load(diagnostic_settings::user_path()).value_or(diagnostic_settings::Values{});
            const auto assets = shop_layout::load_assets();
            log->add(L"실사용 자동 진행 시작 · " + std::to_wstring(rounds) + L"회");
            const shop_session::Options options{
                shop_layout::default_item_similarity, shop_session::ScrollMode::automatic, rounds,
                automatic_shop::runner_stages, std::nullopt
            };
            return shop_session::run(target, assets, {}, {settings.timing, log}, options, token,
                [&](automatic_shop::Stage stage, std::size_t round, std::optional<std::size_t>) {
                    std::lock_guard lock(state->mutex);
                    state->progress.round = round;
                    state->progress.stage = stage;
                },
                [&](automatic_shop::PurchaseCounts items) {
                    std::lock_guard lock(state->mutex);
                    state->progress.items = items;
                });
        });
    } catch (...) {
        if (background_escape_) {
            register_escape(false);
        }
        KillTimer(window_, progress_timer);
        throw;
    }
    show_counts({});
    set_busy(true);
    SetFocus(control(stop_button));
    status(L"자동 진행을 시작합니다.");
}

void Runner::request_stop() {
    if (operation_.valid() && stop_.request_stop()) {
        EnableWindow(control(stop_button), FALSE);
        status(L"중지 중 · 현재 작업을 정리하고 있습니다.");
    }
}

void Runner::poll() {
    if (!operation_.valid()) {
        return;
    }
    const auto finished = operation_.wait_for(0ms) == std::future_status::ready;
    Progress progress;
    {
        std::lock_guard lock(state_->mutex);
        progress = state_->progress;
    }
    show_counts(progress.items);
    if (!finished) {
        if (!stop_.stop_requested()) {
            auto message = std::to_wstring(progress.round) + L"/" + std::to_wstring(limit_) + L"회차 · " +
                shop_session::stage_labels[static_cast<std::size_t>(progress.stage)];
            if (!background_escape_) {
                message += L"\r\nEsc는 이 창에 포커스가 있을 때 작동합니다.";
            }
            status(std::move(message));
        }
        return;
    }

    KillTimer(window_, progress_timer);
    if (background_escape_) {
        register_escape(false);
        background_escape_ = false;
    }
    std::wstring message;
    std::wstring log_message;
    try {
        const auto result = operation_.get();
        show_counts(result.items);
        message = std::to_wstring(result.rounds) + L"회차 완료\r\n" + result.reason;
        log_message = shop_session::summary(result);
    } catch (const winrt::hresult_error& error) {
        message = error.message().c_str();
    } catch (const std::system_error& error) {
        message = shop_session::windows_error_text(error);
    } catch (const std::exception& error) {
        message = winrt::to_hstring(error.what()).c_str();
    }
    state_.reset();
    log_->add(log_message.empty() ? message : log_message);
    set_busy(false);
    status(std::move(message));
    if (closing_) {
        DestroyWindow(window_);
    }
}

void Runner::draw_stop(const DRAWITEMSTRUCT& event) const {
    const bool disabled = (event.itemState & ODS_DISABLED) != 0;
    const bool pressed = (event.itemState & ODS_SELECTED) != 0;
    auto area = event.rcItem;
    const auto brush = CreateSolidBrush(disabled ? RGB(224, 226, 231) : pressed ? RGB(146, 28, 37) : RGB(184, 39, 50));
    FillRect(event.hDC, &area, brush);
    DeleteObject(brush);
    const auto font = reinterpret_cast<HFONT>(SendMessageW(event.hwndItem, WM_GETFONT, 0, 0));
    const auto previous_font = SelectObject(event.hDC, font);
    SetBkMode(event.hDC, TRANSPARENT);
    SetTextColor(event.hDC, disabled ? RGB(100, 103, 109) : RGB(255, 255, 255));
    DrawTextW(event.hDC, L"중지 (Esc)", -1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(event.hDC, previous_font);
    if (event.itemState & ODS_FOCUS) {
        InflateRect(&area, -4, -4);
        DrawFocusRect(event.hDC, &area);
    }
}

LRESULT CALLBACK Runner::window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        auto* self = static_cast<Runner*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
        self->window_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<Runner*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) {
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
    try {
        switch (message) {
        case WM_CREATE:
            self->create_controls();
            self->reload();
            return 0;
        case WM_DPICHANGED: {
            const auto dpi = LOWORD(wparam);
            const auto origin = reinterpret_cast<const RECT*>(lparam);
            const auto bounds = window_bounds(dpi);
            SetWindowPos(hwnd, nullptr, origin->left, origin->top, bounds.right - bounds.left,
                         bounds.bottom - bounds.top, SWP_NOACTIVATE | SWP_NOZORDER);
            self->layout(dpi);
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wparam) == target_box && HIWORD(wparam) == CBN_SELCHANGE) {
                self->show_target_status();
                return 0;
            }
            if (HIWORD(wparam) == BN_CLICKED) {
                switch (LOWORD(wparam)) {
                case refresh: self->reload(); return 0;
                case start: self->begin(); return 0;
                case stop_button: self->request_stop(); return 0;
                }
            }
            break;
        case WM_INPUT:
            self->on_raw_input(reinterpret_cast<HRAWINPUT>(lparam));
            break;
        case WM_TIMER:
            if (wparam == progress_timer) {
                self->poll();
            }
            return 0;
        case WM_DRAWITEM:
            if (wparam == stop_button) {
                self->draw_stop(*reinterpret_cast<const DRAWITEMSTRUCT*>(lparam));
                return TRUE;
            }
            break;
        case WM_CLOSE:
            if (self->operation_.valid()) {
                self->closing_ = true;
                self->request_stop();
            } else {
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_DESTROY:
            self->stop_.request_stop();
            PostQuitMessage(0);
            return 0;
        }
    } catch (const std::exception& error) {
        self->status(winrt::to_hstring(error.what()).c_str());
        return message == WM_CREATE ? -1 : 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    try {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        WNDCLASSEXW type{};
        type.cbSize = sizeof(type);
        type.hInstance = instance;
        type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        type.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_SECRET_SHOP));
        type.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_SECRET_SHOP),
            IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
        type.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
        type.lpszClassName = window_class;
        type.lpfnWndProc = Runner::window_proc;
        if (!RegisterClassExW(&type)) {
            throw std::runtime_error("실사용 앱의 창을 등록할 수 없습니다.");
        }
        Runner runner;
        const auto bounds = window_bounds(GetDpiForSystem());
        const auto window = CreateWindowExW(WS_EX_CONTROLPARENT, window_class, window_title, window_style,
                                            CW_USEDEFAULT, CW_USEDEFAULT, bounds.right - bounds.left,
                                            bounds.bottom - bounds.top, nullptr, nullptr, instance, &runner);
        if (!window) {
            throw std::runtime_error("실사용 앱의 창을 열 수 없습니다.");
        }
        ShowWindow(window, show);
        MSG message{};
        int result;
        while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0) {
            if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE &&
                (message.hwnd == window || IsChild(window, message.hwnd))) {
                SendMessageW(window, WM_COMMAND, MAKEWPARAM(stop_button, BN_CLICKED), 0);
            } else if (!IsDialogMessageW(window, &message)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }
        return result == -1 ? 1 : static_cast<int>(message.wParam);
    } catch (const std::exception& error) {
        MessageBoxW(nullptr, winrt::to_hstring(error.what()).c_str(), window_title, MB_OK | MB_ICONERROR);
        return 1;
    }
}
