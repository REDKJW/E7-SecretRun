#include "windows_backend.h"

#include <d3d11.h>
#include <dwmapi.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <wincodec.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Foundation.Metadata.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <thread>

namespace desktop {
namespace {

using namespace std::chrono_literals;
using namespace winrt::Windows::Graphics::Capture;
using winrt::Windows::Graphics::DirectX::DirectXPixelFormat;
using winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;
using ::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess;

void require_window(HWND window) {
    if (!IsWindow(window)) {
        throw std::invalid_argument("Invalid window handle. Run list again.");
    }
}

void check_win32(BOOL success, const char* operation) {
    if (!success) {
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), operation);
    }
}

void require_client_point(HWND window, POINT point) {
    require_window(window);
    RECT client{};
    check_win32(GetClientRect(window, &client), "GetClientRect");
    if (IsIconic(GetAncestor(window, GA_ROOT)) || !PtInRect(&client, point)) {
        throw std::invalid_argument("Target is minimized or the point is outside the client area.");
    }
}

LPARAM mouse_coordinates(POINT point) {
    constexpr auto min_coord = std::numeric_limits<short>::min();
    constexpr auto max_coord = std::numeric_limits<short>::max();
    if (point.x < min_coord || point.x > max_coord || point.y < min_coord || point.y > max_coord) {
        throw std::invalid_argument("Point does not fit in a Win32 mouse message.");
    }
    return MAKELPARAM(static_cast<WORD>(point.x), static_cast<WORD>(point.y));
}

winrt::Windows::Foundation::TimeSpan capture_clock_now() {
    LARGE_INTEGER counter{}, frequency{};
    QueryPerformanceCounter(&counter);
    QueryPerformanceFrequency(&frequency);
    constexpr std::int64_t ticks_per_second = 10'000'000;
    const auto seconds = counter.QuadPart / frequency.QuadPart;
    const auto remainder = counter.QuadPart % frequency.QuadPart;
    return winrt::Windows::Foundation::TimeSpan{
        seconds * ticks_per_second + remainder * ticks_per_second / frequency.QuadPart};
}

} // namespace

std::vector<Window> list_windows() {
    std::vector<Window> windows;
    const auto collect = [](HWND window, LPARAM context) -> BOOL {
        DWORD cloaked = 0;
        if (!IsWindowVisible(window) ||
            (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)) {
            return TRUE;
        }
        const int length = GetWindowTextLengthW(window);
        if (length == 0) {
            return TRUE;
        }
        std::wstring title(static_cast<std::size_t>(length) + 1, L'\0');
        title.resize(static_cast<std::size_t>(GetWindowTextW(window, title.data(), length + 1)));
        if (!title.empty()) {
            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);
            reinterpret_cast<std::vector<Window>*>(context)->push_back({window, pid, std::move(title)});
        }
        return TRUE;
    };
    SetLastError(ERROR_SUCCESS);
    if (!EnumWindows(collect, reinterpret_cast<LPARAM>(&windows))) {
        if (GetLastError() == ERROR_SUCCESS) {
            throw std::runtime_error("Could not enumerate windows on the current desktop.");
        }
        check_win32(FALSE, "EnumWindows");
    }
    return windows;
}

namespace {

void require_resizable_window(HWND window, SIZE requested) {
    require_window(window);
    if (GetAncestor(window, GA_ROOT) != window || IsIconic(window) || requested.cx <= 0 || requested.cy <= 0) {
        throw std::invalid_argument("Resize requires a non-minimized top-level window and positive bounds.");
    }
}

SIZE resize_client_area(HWND window, SIZE current, SIZE requested) {
    RECT outer{};
    check_win32(GetWindowRect(window, &outer), "GetWindowRect");
    check_win32(SetWindowPos(window, nullptr, 0, 0,
                            requested.cx + outer.right - outer.left - current.cx,
                            requested.cy + outer.bottom - outer.top - current.cy,
                            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER),
                "SetWindowPos");
    return window_client_size(window);
}

} // namespace

SIZE window_client_size(HWND window) {
    RECT client{};
    check_win32(GetClientRect(window, &client), "GetClientRect");
    if (client.right <= 0 || client.bottom <= 0) {
        throw std::runtime_error("Window has an empty client area.");
    }
    return {client.right, client.bottom};
}

SIZE fit_window(HWND window, SIZE client_bounds) {
    require_resizable_window(window, client_bounds);
    if (IsZoomed(window)) {
        throw std::invalid_argument("Resize requires a normal top-level window.");
    }
    const auto client = window_client_size(window);
    const auto scale = std::min({1.0, static_cast<double>(client_bounds.cx) / client.cx,
                                static_cast<double>(client_bounds.cy) / client.cy});
    if (scale < 1.0) {
        const auto width = std::max(1L, static_cast<LONG>(client.cx * scale));
        const auto height = std::max(1L, static_cast<LONG>(client.cy * scale));
        return resize_client_area(window, client, {width, height});
    }
    return client;
}

SIZE set_window_client_size(HWND window, SIZE requested) {
    require_resizable_window(window, requested);
    if (IsZoomed(window)) {
        ShowWindow(window, SW_SHOWNOACTIVATE);
        if (IsZoomed(window)) {
            throw std::runtime_error("최대화된 창을 일반 창으로 전환하지 못했습니다.");
        }
    }
    const auto current = window_client_size(window);
    if (current.cx == requested.cx && current.cy == requested.cy) {
        return current;
    }
    return resize_client_area(window, current, requested);
}

void post_mouse_move(HWND window, POINT point) {
    require_client_point(window, point);
    check_win32(PostMessageW(window, WM_MOUSEMOVE, 0, mouse_coordinates(point)), "WM_MOUSEMOVE");
}

void post_click(HWND window, POINT point) {
    post_mouse_move(window, point);
    const auto position = mouse_coordinates(point);
    check_win32(PostMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, position), "WM_LBUTTONDOWN");
    check_win32(PostMessageW(window, WM_LBUTTONUP, 0, position), "WM_LBUTTONUP");
}

void post_wheel(HWND window, POINT point, short delta) {
    require_client_point(window, point);
    check_win32(ClientToScreen(window, &point), "ClientToScreen");
    check_win32(PostMessageW(window, WM_MOUSEWHEEL, MAKEWPARAM(0, delta), mouse_coordinates(point)),
                "WM_MOUSEWHEEL");
}

void post_drag(HWND window, POINT from, POINT to, std::stop_token stop) {
    require_client_point(window, from);
    require_client_point(window, to);
    if (stop.stop_requested()) {
        return;
    }
    post_mouse_move(window, from);
    check_win32(PostMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, mouse_coordinates(from)), "WM_LBUTTONDOWN");
    auto position = from;
    try {
        constexpr long steps = 12;
        for (long i = 1; i <= steps && !stop.stop_requested(); ++i) {
            std::this_thread::sleep_for(16ms);
            position = {from.x + (to.x - from.x) * i / steps, from.y + (to.y - from.y) * i / steps};
            check_win32(PostMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, mouse_coordinates(position)), "WM_MOUSEMOVE");
        }
    } catch (...) {
        PostMessageW(window, WM_LBUTTONUP, 0, mouse_coordinates(from));
        throw;
    }
    check_win32(PostMessageW(window, WM_LBUTTONUP, 0, mouse_coordinates(position)), "WM_LBUTTONUP");
}

struct WindowCapture::Impl {
    HWND window;
    winrt::com_ptr<ID3D11Device> device;
    winrt::com_ptr<ID3D11DeviceContext> context;
    IDirect3DDevice winrt_device{nullptr};
    Direct3D11CaptureFramePool pool{nullptr};
    GraphicsCaptureSession session{nullptr};
    winrt::Windows::Graphics::SizeInt32 size{};
    winrt::com_ptr<ID3D11Texture2D> staging;
    std::optional<winrt::Windows::Foundation::TimeSpan> started_at;

    static constexpr auto pixel_format = DirectXPixelFormat::B8G8R8A8UIntNormalized;

    explicit Impl(HWND handle) : window(handle) {
        require_window(window);
        if (IsIconic(window) || !GraphicsCaptureSession::IsSupported()) {
            throw std::runtime_error("Capture requires a non-minimized window and WGC support.");
        }
        const auto interop = winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        GraphicsCaptureItem item{nullptr};
        winrt::check_hresult(interop->CreateForWindow(window, winrt::guid_of<GraphicsCaptureItem>(),
                                                      winrt::put_abi(item)));
        size = item.Size();
        if (size.Width <= 0 || size.Height <= 0) {
            throw std::runtime_error("Capture item has no area.");
        }

        winrt::check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                              D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                              device.put(), nullptr, context.put()));
        winrt::com_ptr<IInspectable> inspectable;
        winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(device.as<IDXGIDevice>().get(),
                                                                 inspectable.put()));
        winrt_device = inspectable.as<IDirect3DDevice>();
        pool = Direct3D11CaptureFramePool::CreateFreeThreaded(winrt_device, pixel_format, 2, size);
        session = pool.CreateCaptureSession(item);
        if (winrt::Windows::Foundation::Metadata::ApiInformation::IsPropertyPresent(
                L"Windows.Graphics.Capture.GraphicsCaptureSession", L"IsCursorCaptureEnabled")) {
            session.IsCursorCaptureEnabled(false);
        }
        started_at = capture_clock_now();
        session.StartCapture();
    }

    ~Impl() {
        try { session.Close(); } catch (...) {}
        try { pool.Close(); } catch (...) {}
    }

    Frame read(const Direct3D11CaptureFrame& frame) {
        const auto source = frame.Surface().as<IDirect3DDxgiInterfaceAccess>();
        winrt::com_ptr<ID3D11Texture2D> texture;
        winrt::check_hresult(source->GetInterface(__uuidof(ID3D11Texture2D), texture.put_void()));
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        if (desc.Width != static_cast<UINT>(size.Width) || desc.Height != static_cast<UINT>(size.Height)) {
            throw std::runtime_error("Capture texture dimensions did not match the frame pool.");
        }
        if (!staging) {
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            desc.MiscFlags = 0;
            winrt::check_hresult(device->CreateTexture2D(&desc, nullptr, staging.put()));
        }
        RECT bounds{}, client{};
        POINT origin{};
        winrt::check_hresult(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds)));
        check_win32(GetClientRect(window, &client), "GetClientRect");
        check_win32(ClientToScreen(window, &origin), "ClientToScreen");
        const RECT client_area{origin.x - bounds.left, origin.y - bounds.top,
                               origin.x - bounds.left + client.right, origin.y - bounds.top + client.bottom};
        if (bounds.right - bounds.left != size.Width || bounds.bottom - bounds.top != size.Height ||
            client_area.left < 0 || client_area.top < 0 || client_area.right > size.Width ||
            client_area.bottom > size.Height || IsRectEmpty(&client_area)) {
            throw std::runtime_error("Capture and client geometry do not match. Keep the window size fixed.");
        }
        context->CopyResource(staging.get(), texture.get());
        const auto stride = static_cast<std::size_t>(size.Width) * 4;
        Frame result{size.Width, size.Height, client_area, std::vector<std::uint8_t>(stride * size.Height)};
        D3D11_MAPPED_SUBRESOURCE data{};
        winrt::check_hresult(context->Map(staging.get(), 0, D3D11_MAP_READ, 0, &data));
        const auto* pixels = static_cast<const std::uint8_t*>(data.pData);
        for (int y = 0; y < size.Height; ++y) {
            std::memcpy(result.bgra.data() + y * stride, pixels + y * std::size_t{data.RowPitch}, stride);
        }
        context->Unmap(staging.get(), 0);
        return result;
    }
};

WindowCapture::WindowCapture(HWND window) : impl_(std::make_unique<Impl>(window)) {}
WindowCapture::~WindowCapture() = default;

Frame WindowCapture::capture() {
    if (auto frame = capture_for(3s)) {
        return std::move(*frame);
    }
    throw std::runtime_error("Timed out waiting for a newly rendered window frame.");
}

std::optional<Frame> WindowCapture::capture_for(std::chrono::milliseconds timeout) {
    auto& capture = *impl_;
    const auto after = capture.started_at.value_or(capture_clock_now());
    capture.started_at.reset();
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        require_window(capture.window);
        if (IsIconic(capture.window)) {
            throw std::runtime_error("Target was minimized during capture.");
        }
        if (auto frame = capture.pool.TryGetNextFrame()) {
            const auto size = frame.ContentSize();
            if (size.Width > 0 && size.Height > 0 &&
                (size.Width != capture.size.Width || size.Height != capture.size.Height)) {
                frame.Close();
                capture.staging = nullptr;
                capture.pool.Recreate(capture.winrt_device, Impl::pixel_format, 2, size);
                capture.size = size;
            } else if (size.Width > 0 && size.Height > 0 && frame.SystemRelativeTime() >= after) {
                return capture.read(frame);
            }
        } else {
            std::this_thread::sleep_for(5ms);
        }
    }
    return std::nullopt;
}

void save_png(const Frame& frame, const std::filesystem::path& path) {
    auto factory = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    winrt::com_ptr<IWICStream> stream;
    winrt::check_hresult(factory->CreateStream(stream.put()));
    winrt::check_hresult(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE));
    winrt::com_ptr<IWICBitmapEncoder> encoder;
    winrt::check_hresult(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.put()));
    winrt::check_hresult(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache));
    winrt::com_ptr<IWICBitmapFrameEncode> png;
    winrt::check_hresult(encoder->CreateNewFrame(png.put(), nullptr));
    winrt::check_hresult(png->Initialize(nullptr));
    winrt::check_hresult(png->SetSize(frame.width, frame.height));
    auto format = GUID_WICPixelFormat32bppBGRA;
    winrt::check_hresult(png->SetPixelFormat(&format));
    if (format != GUID_WICPixelFormat32bppBGRA) {
        throw std::runtime_error("PNG encoder did not accept BGRA.");
    }
    winrt::check_hresult(png->WritePixels(frame.height, frame.width * 4, static_cast<UINT>(frame.bgra.size()),
                                          const_cast<BYTE*>(frame.bgra.data())));
    winrt::check_hresult(png->Commit());
    winrt::check_hresult(encoder->Commit());
}

} // namespace desktop
