#include "overlay.h"

#include "gfx.h"

#include <mutex>
#include <unordered_map>

namespace tpk {
namespace {

std::mutex g_window_mutex;
std::unordered_map<HWND, OverlayWindow*> g_windows;
std::once_flag g_class_once;

constexpr wchar_t kOverlayClass[] = L"TouchpadOverlayWindow";

void ensure_class() {
    WNDCLASSEXW info = {};
    info.cbSize = sizeof(info);
    info.style = CS_DBLCLKS;
    info.lpfnWndProc = OverlayWindow::window_proc;
    info.hInstance = GetModuleHandleW(nullptr);
    info.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    info.lpszClassName = kOverlayClass;
    RegisterClassExW(&info);
}

}  // namespace

OverlayWindow::~OverlayWindow() {
    destroy();
}

bool OverlayWindow::create(const std::wstring& title, DWORD ex_style) {
    std::call_once(g_class_once, ensure_class);
    hwnd_ = CreateWindowExW(ex_style, kOverlayClass, title.c_str(),
                            WS_POPUP, -4000, -4000, 1, 1, nullptr, nullptr,
                            GetModuleHandleW(nullptr), nullptr);
    if (!hwnd_) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(g_window_mutex);
        g_windows[hwnd_] = this;
    }
    return true;
}

void OverlayWindow::destroy() {
    if (!hwnd_) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(g_window_mutex);
        g_windows.erase(hwnd_);
    }
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
}

void OverlayWindow::set_color_key(uint32_t key, BYTE alpha) {
    if (!hwnd_) {
        return;
    }
    SetLayeredWindowAttributes(hwnd_, rgb(key), alpha, LWA_COLORKEY | LWA_ALPHA);
}

void OverlayWindow::set_click_through(bool enabled) {
    if (!hwnd_) {
        return;
    }
    LONG_PTR style = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    if (enabled) {
        style |= WS_EX_TRANSPARENT;
    } else {
        style &= ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT);
    }
    SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, style);
}

void OverlayWindow::place(int x, int y, int w, int h) {
    if (!hwnd_) {
        return;
    }
    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, w, h,
                 SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

void OverlayWindow::show_no_activate() {
    if (!hwnd_) {
        return;
    }
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void OverlayWindow::hide() {
    if (hwnd_) {
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void OverlayWindow::raise() {
    if (hwnd_) {
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                         SWP_NOOWNERZORDER);
    }
}

void OverlayWindow::invalidate(const RECT* rect) {
    if (hwnd_) {
        InvalidateRect(hwnd_, rect, FALSE);
    }
}

RECT OverlayWindow::rect() const {
    RECT out = {};
    if (hwnd_) {
        GetWindowRect(hwnd_, &out);
    }
    return out;
}

LRESULT CALLBACK OverlayWindow::window_proc(HWND hwnd, UINT message,
                                            WPARAM wparam, LPARAM lparam) {
    OverlayWindow* window = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_window_mutex);
        auto found = g_windows.find(hwnd);
        if (found != g_windows.end()) {
            window = found->second;
        }
    }
    if (window) {
        return window->handle(message, wparam, lparam);
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT OverlayWindow::handle(UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
        case WM_PAINT: {
            PAINTSTRUCT paint = {};
            HDC dc = BeginPaint(hwnd_, &paint);
            if (paint_ && dc) {
                RECT client = {};
                GetClientRect(hwnd_, &client);
                int width = client.right - client.left;
                int height = client.bottom - client.top;
                if (width > 0 && height > 0) {
                    HDC memory = CreateCompatibleDC(dc);
                    HBITMAP bitmap =
                        CreateCompatibleBitmap(dc, width, height);
                    if (memory && bitmap) {
                        HGDIOBJ old_bitmap = SelectObject(memory, bitmap);
                        paint_(memory);
                        BitBlt(dc, client.left, client.top, width, height,
                               memory, 0, 0, SRCCOPY);
                        SelectObject(memory, old_bitmap);
                    }
                    if (bitmap) {
                        DeleteObject(bitmap);
                    }
                    if (memory) {
                        DeleteDC(memory);
                    }
                }
            }
            EndPaint(hwnd_, &paint);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_MOUSEMOVE:
            if (mouse_) {
                mouse_(message, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
            }
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd_, message, wparam, lparam);
}

}  // namespace tpk
