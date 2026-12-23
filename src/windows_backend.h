#pragma once

#include <windows.h>

#include <cstdint>
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace desktop {

struct Window {
    HWND handle;
    DWORD process_id;
    std::wstring title;
};

std::vector<Window> list_windows();
SIZE window_client_size(HWND window);
SIZE fit_window(HWND window, SIZE client_bounds);
SIZE set_window_client_size(HWND window, SIZE requested);
void post_mouse_move(HWND window, POINT client_point);
void post_click(HWND window, POINT client_point);
void post_wheel(HWND window, POINT client_point, short delta);
void post_drag(HWND window, POINT from, POINT to, std::stop_token stop);

struct Frame {
    int width;
    int height;
    RECT client_area; // Client bounds in frame pixels.
    std::vector<std::uint8_t> bgra;
};

class WindowCapture {
public:
    explicit WindowCapture(HWND window);
    ~WindowCapture();
    // Read a frame rendered after the call began, or fail on timeout.
    Frame capture();
    std::optional<Frame> capture_for(std::chrono::milliseconds timeout);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

void save_png(const Frame& frame, const std::filesystem::path& path);

} // namespace desktop
