#include "windows_backend.h"
#include "diagnostics_ui.h"

#include <winrt/base.h>

#include <cerrno>
#include <cstdlib>
#include <cwctype>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {

void print_usage() {
    std::wcout << L"secret-shop [gui]\n"
                  L"secret-shop list [title substring]\n"
                  L"secret-shop capture <HWND> <output.png>\n"
                  L"secret-shop resize <HWND> <max-client-width> <max-client-height>\n"
                  L"secret-shop input <HWND> move|click <client-x> <client-y>\n"
                  L"secret-shop input <HWND> wheel <client-x> <client-y> <delta>\n";
}

long number(const wchar_t* text) {
    wchar_t* end = nullptr;
    errno = 0;
    const auto value = std::wcstol(text, &end, 10);
    if (end == text || *end || errno == ERANGE) {
        throw std::invalid_argument("Expected a decimal integer.");
    }
    return value;
}

HWND window_handle(const wchar_t* text) {
    wchar_t* end = nullptr;
    errno = 0;
    const auto value = std::wcstoull(text, &end, 16);
    if (end == text || *end || errno == ERANGE || value == 0 ||
        value > std::numeric_limits<std::uintptr_t>::max()) {
        throw std::invalid_argument("Expected a hexadecimal HWND from list.");
    }
    return reinterpret_cast<HWND>(static_cast<std::uintptr_t>(value));
}

std::wstring lowercase(std::wstring text) {
    for (auto& character : text) {
        character = static_cast<wchar_t>(std::towlower(character));
    }
    return text;
}

void write_window(const desktop::Window& window) {
    std::wostringstream out;
    out << L"0x" << std::hex << reinterpret_cast<std::uintptr_t>(window.handle)
        << std::dec << L"  pid=" << window.process_id << L"  " << window.title << L'\n';
    const auto value = out.str();
    DWORD written = 0;
    if (!WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), value.data(), static_cast<DWORD>(value.size()),
                       &written, nullptr)) {
        std::cout << winrt::to_string(value);
    }
}

int run_command(int argc, wchar_t** argv) {
    if (argc < 2 || std::wstring_view(argv[1]) == L"--help") {
        print_usage();
        return 0;
    }
    const std::wstring_view command = argv[1];
    if (command == L"list" && argc <= 3) {
        const auto filter = lowercase(argc == 3 ? argv[2] : L"");
        for (const auto& window : desktop::list_windows()) {
            if (lowercase(window.title).find(filter) != std::wstring::npos) {
                write_window(window);
            }
        }
        return 0;
    }
    if (command == L"capture" && argc == 4) {
        desktop::WindowCapture capture(window_handle(argv[2]));
        const auto frame = capture.capture();
        desktop::save_png(frame, argv[3]);
        std::wcout << frame.width << L'x' << frame.height << L" | client in frame "
                   << frame.client_area.left << L',' << frame.client_area.top << L" to "
                   << frame.client_area.right << L',' << frame.client_area.bottom << L'\n';
        return 0;
    }
    if (command == L"resize" && argc == 5) {
        const auto result = desktop::fit_window(window_handle(argv[2]), {number(argv[3]), number(argv[4])});
        std::wcout << L"Client size: " << result.cx << L'x' << result.cy << L'\n';
        return 0;
    }
    if (command == L"input" && (argc == 6 || argc == 7)) {
        const auto window = window_handle(argv[2]);
        const std::wstring_view input = argv[3];
        const POINT point{number(argv[4]), number(argv[5])};
        if (input == L"move" && argc == 6) {
            desktop::post_mouse_move(window, point);
        } else if (input == L"click" && argc == 6) {
            desktop::post_click(window, point);
        } else if (input == L"wheel" && argc == 7) {
            const auto delta = number(argv[6]);
            if (delta == 0 || delta < std::numeric_limits<short>::min() ||
                delta > std::numeric_limits<short>::max()) {
                throw std::invalid_argument("Wheel delta must be a nonzero signed 16-bit integer.");
            }
            desktop::post_wheel(window, point, static_cast<short>(delta));
        } else {
            print_usage();
            return 1;
        }
        std::wcout << L"Message queued. Check whether the target acted on it.\n";
        return 0;
    }
    print_usage();
    return 1;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    const bool graphical = argc < 2 || (argc == 2 && std::wstring_view(argv[1]) == L"gui");
    try {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        if (graphical) {
            FreeConsole();
            return run_diagnostics_ui();
        }
        winrt::init_apartment();
        const auto status = run_command(argc, argv);
        winrt::uninit_apartment();
        return status;
    } catch (const winrt::hresult_error& error) {
        if (graphical) {
            MessageBoxW(nullptr, error.message().c_str(), L"비밀상점 진단", MB_OK | MB_ICONERROR);
            return 1;
        }
        std::cerr << "Windows error 0x" << std::hex << static_cast<unsigned long>(error.code().value)
                  << ": " << winrt::to_string(error.message()) << '\n';
    } catch (const std::exception& error) {
        if (graphical) {
            MessageBoxW(nullptr, winrt::to_hstring(error.what()).c_str(), L"비밀상점 진단", MB_OK | MB_ICONERROR);
            return 1;
        }
        std::cerr << error.what() << '\n';
    }
    return 1;
}
