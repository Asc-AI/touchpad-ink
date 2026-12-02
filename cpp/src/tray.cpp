#include "tray.h"

#include <shellapi.h>

#include <cmath>
#include <cstdio>

#include "autostart.h"
#include "log.h"

namespace tpk {
namespace {

constexpr UINT kMenuAuto = 7;
constexpr UINT kMenuTyping = 1;
constexpr UINT kMenuDraw = 2;
constexpr UINT kMenuClear = 3;
constexpr UINT kMenuQuit = 4;
constexpr UINT kMenuPpt = 5;
constexpr UINT kMenuNote = 6;
constexpr UINT kMenuStartup = 8;

const wchar_t* const kModeOrder[] = {L"auto", L"typing", L"draw", L"ppt",
                                     L"note"};
const wchar_t* const kModeLabels[] = {
    L"\u81ea\u52a8\u8bc6\u522b", L"\u5c40\u90e8\u6253\u5b57",
    L"\u5168\u57df\u753b\u56fe", L"PPT \u58a8\u8ff9",
    L"Note \u58a8\u8ff9"};

int mode_index(const std::wstring& mode) {
    for (int i = 0; i < static_cast<int>(std::size(kModeOrder)); ++i) {
        if (mode == kModeOrder[i]) {
            return i;
        }
    }
    return -1;
}

struct Rgb {
    double r;
    double g;
    double b;
};

constexpr Rgb kBg = {14.0, 92.0, 85.0};
constexpr Rgb kEdge = {242.0, 251.0, 248.0};
constexpr Rgb kInk = {255.0, 158.0, 106.0};
constexpr double kPadLeft = 6.5;
constexpr double kPadTop = 9.0;
constexpr double kPadRight = 25.5;
constexpr double kPadBottom = 23.0;
constexpr double kPadRadius = 3.2;
constexpr double kPadStroke = 1.6;
constexpr double kIconPoints[] = {9.8, 18.6, 12.4, 14.2, 15.6, 19.6,
                                  19.2, 13.8, 22.4, 18.2};
constexpr int kIconPointCount =
    static_cast<int>(std::size(kIconPoints)) / 2;
constexpr double kInkStroke = 2.0;

double distance_to_segment(double px, double py, double ax, double ay,
                           double bx, double by) {
    double dx = bx - ax;
    double dy = by - ay;
    double length = dx * dx + dy * dy;
    if (length == 0.0) {
        return std::hypot(px - ax, py - ay);
    }
    double t = ((px - ax) * dx + (py - ay) * dy) / length;
    t = std::clamp(t, 0.0, 1.0);
    return std::hypot(px - ax - t * dx, py - ay - t * dy);
}

double rounded_rect_distance(double px, double py, double left, double top,
                             double right, double bottom, double radius) {
    double half_w = (right - left) / 2.0 - radius;
    double half_h = (bottom - top) / 2.0 - radius;
    double qx = std::abs(px - (left + right) / 2.0) - half_w;
    double qy = std::abs(py - (top + bottom) / 2.0) - half_h;
    return std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) +
           std::min(std::max(qx, qy), 0.0) - radius;
}

struct Sample {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t a = 0;
};

std::vector<Sample> render_samples(int size, int supersample) {
    int n = size * supersample;
    double scale = size / 32.0;
    double radius = size * 0.22;
    double margin = size * 0.055;
    double half = size / 2.0 - margin;
    double pad_l = kPadLeft * scale;
    double pad_t = kPadTop * scale;
    double pad_r = kPadRight * scale;
    double pad_b = kPadBottom * scale;
    double pad_radius = kPadRadius * scale;
    double pad_stroke = kPadStroke * scale / 2.0;
    double ink_stroke = kInkStroke * scale / 2.0;
    std::vector<Sample> samples(static_cast<size_t>(n) * n);
    for (int y = 0; y < n; ++y) {
        double py = (y + 0.5) / supersample;
        for (int x = 0; x < n; ++x) {
            double px = (x + 0.5) / supersample;
            double qx = std::abs(px - size / 2.0) - (half - radius);
            double qy = std::abs(py - size / 2.0) - (half - radius);
            double outside = std::hypot(std::max(qx, 0.0),
                                        std::max(qy, 0.0)) +
                             std::min(std::max(qx, qy), 0.0) - radius;
            Sample& sample = samples[static_cast<size_t>(y) * n + x];
            if (outside > 0.0) {
                continue;
            }
            Rgb color = kBg;
            double pad = rounded_rect_distance(px, py, pad_l, pad_t, pad_r,
                                               pad_b, pad_radius);
            if (std::abs(pad) <= pad_stroke) {
                color = kEdge;
            }
            double best = 1e9;
            for (int i = 0; i + 1 < kIconPointCount; ++i) {
                best = std::min(
                    best, distance_to_segment(px, py,
                                              kIconPoints[i * 2] * scale,
                                              kIconPoints[i * 2 + 1] * scale,
                                              kIconPoints[(i + 1) * 2] * scale,
                                              kIconPoints[(i + 1) * 2 + 1] *
                                                  scale));
            }
            if (best <= ink_stroke) {
                color = kInk;
            }
            sample.r = static_cast<uint8_t>(std::lround(color.r));
            sample.g = static_cast<uint8_t>(std::lround(color.g));
            sample.b = static_cast<uint8_t>(std::lround(color.b));
            sample.a = 255;
        }
    }
    return samples;
}

std::vector<uint8_t> render_icon_rgba(int size, int supersample) {
    std::vector<Sample> samples = render_samples(size, supersample);
    std::vector<uint8_t> out(static_cast<size_t>(size) * size * 4);
    int area = supersample * supersample;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            int red = 0;
            int green = 0;
            int blue = 0;
            int alpha = 0;
            for (int sy = 0; sy < supersample; ++sy) {
                for (int sx = 0; sx < supersample; ++sx) {
                    const Sample& sample =
                        samples[static_cast<size_t>(y * supersample + sy) *
                                    (size * supersample) +
                                x * supersample + sx];
                    red += sample.r * sample.a;
                    green += sample.g * sample.a;
                    blue += sample.b * sample.a;
                    alpha += sample.a;
                }
            }
            if (alpha) {
                red /= alpha;
                green /= alpha;
                blue /= alpha;
            }
            size_t index = (static_cast<size_t>(y) * size + x) * 4;
            out[index] = static_cast<uint8_t>(red);
            out[index + 1] = static_cast<uint8_t>(green);
            out[index + 2] = static_cast<uint8_t>(blue);
            out[index + 3] = static_cast<uint8_t>(alpha / area);
        }
    }
    return out;
}

HICON icon_from_rgba(const std::vector<uint8_t>& rgba, int size) {
    BITMAPV5HEADER header = {};
    header.bV5Size = sizeof(header);
    header.bV5Width = size;
    header.bV5Height = -size;
    header.bV5Planes = 1;
    header.bV5BitCount = 32;
    header.bV5Compression = BI_BITFIELDS;
    header.bV5RedMask = 0x00FF0000;
    header.bV5GreenMask = 0x0000FF00;
    header.bV5BlueMask = 0x000000FF;
    header.bV5AlphaMask = 0xFF000000;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) {
        return nullptr;
    }
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(
        dc, reinterpret_cast<BITMAPINFO*>(&header), DIB_RGB_COLORS, &bits,
        nullptr, 0);
    if (!bitmap || !bits) {
        if (bitmap) {
            DeleteObject(bitmap);
        }
        DeleteDC(dc);
        return nullptr;
    }
    auto* pixels = static_cast<uint32_t*>(bits);
    for (int i = 0; i < size * size; ++i) {
        uint8_t r = rgba[static_cast<size_t>(i) * 4];
        uint8_t g = rgba[static_cast<size_t>(i) * 4 + 1];
        uint8_t b = rgba[static_cast<size_t>(i) * 4 + 2];
        uint8_t a = rgba[static_cast<size_t>(i) * 4 + 3];
        pixels[i] = (static_cast<uint32_t>(a) << 24) |
                    (static_cast<uint32_t>(r) << 16) |
                    (static_cast<uint32_t>(g) << 8) | b;
    }
    int stride = ((size + 15) / 16) * 2;
    std::vector<uint8_t> mask(static_cast<size_t>(stride) * size, 0);
    HBITMAP mask_bitmap = CreateBitmap(size, size, 1, 1, mask.data());
    ICONINFO info = {};
    info.fIcon = TRUE;
    info.hbmMask = mask_bitmap;
    info.hbmColor = bitmap;
    HICON icon = CreateIconIndirect(&info);
    if (mask_bitmap) {
        DeleteObject(mask_bitmap);
    }
    DeleteObject(bitmap);
    DeleteDC(dc);
    return icon;
}

HICON build_tray_icon() {
    std::vector<uint8_t> rgba = render_icon_rgba(32, 4);
    return icon_from_rgba(rgba, 32);
}

}  // namespace

TrayIcon::TrayIcon(CommandFn commands) : commands_(std::move(commands)) {}

TrayIcon::~TrayIcon() { stop(); }

std::wstring TrayIcon::error() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return error_;
}

std::wstring TrayIcon::tip() {
    std::lock_guard<std::mutex> lock(mutex_);
    int index = mode_index(mode_);
    std::wstring label =
        index >= 0 ? kModeLabels[index] : std::wstring(kModeLabels[0]);
    return std::wstring(kAppTitle) + L" \u00b7 " + label;
}

void TrayIcon::start() {
    if (thread_.joinable()) {
        return;
    }
    thread_ = std::thread(&TrayIcon::run, this);
}

void TrayIcon::stop(double timeout) {
    HWND hwnd = hwnd_.load();
    if (hwnd) {
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }
    if (!thread_.joinable()) {
        return;
    }
    if (thread_.get_id() == std::this_thread::get_id()) {
        thread_.detach();
        return;
    }
    DWORD milliseconds = static_cast<DWORD>(timeout * 1000);
    if (milliseconds == 0) {
        milliseconds = 2000;
    }
    HANDLE handle = reinterpret_cast<HANDLE>(thread_.native_handle());
    if (WaitForSingleObject(handle, milliseconds) == WAIT_OBJECT_0) {
        thread_.join();
    } else {
        thread_.detach();
    }
}

void TrayIcon::set_mode(const std::wstring& mode) {
    int index = mode_index(mode);
    if (index < 0) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        mode_ = kModeOrder[index];
    }
    HWND hwnd = hwnd_.load();
    if (hwnd) {
        PostMessageW(hwnd, wm_mode_, static_cast<WPARAM>(index), 0);
    }
}

HICON TrayIcon::load_icon() {
    HICON icon = build_tray_icon();
    if (!icon) {
        fallback_icon_ = LoadIconW(nullptr, IDI_APPLICATION);
        return fallback_icon_;
    }
    return icon;
}

void TrayIcon::add_icon(HWND hwnd) {
    NOTIFYICONDATAW data = {};
    data.cbSize = sizeof(data);
    data.hWnd = hwnd;
    data.uID = 1;
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_INFO;
    data.uCallbackMessage = wm_tray_;
    data.hIcon = hicon_;
    std::wstring text = tip();
    wcsncpy_s(data.szTip, text.c_str(), _TRUNCATE);
    std::wstring title = std::wstring(kAppTitle) + L"\u5df2\u5e38\u9a7b";
    wcsncpy_s(data.szInfoTitle, title.c_str(), _TRUNCATE);
    const wchar_t* info =
        L"\u53f3\u952e\u6216\u5de6\u952e\u56fe\u6807\u5207\u6362 "
        L"\u81ea\u52a8\u8bc6\u522b / \u5c40\u90e8\u6253\u5b57 / "
        L"\u5168\u57df\u753b\u56fe / PPT \u58a8\u8ff9 / Note \u58a8\u8ff9\uff1b"
        L"\u81ea\u52a8\u8bc6\u522b\u53ea\u5728\u6309\u4f4f Alt "
        L"\u65f6\u5224\u65ad\u4e00\u6b21\uff1aOneNote "
        L"\u5199\u8fdb\u7b14\u8bb0\u81ea\u5df1\u7684\u58a8\u8ff9\uff0cPPT "
        L"\u653e\u6620\u7528\u653e\u6620\u7684\u7b14\uff0c"
        L"\u6587\u672c\u6846\u65c1\u8d70\u5c40\u90e8\u6253\u5b57\u3002"
        L"\u6240\u6709\u624b\u5199\u90fd\u662f\u6309\u4f4f Alt "
        L"\u5199\u3001\u677e\u5f00\u7ed3\u675f\u3002Windows 11 "
        L"\u82e5\u628a\u65b0\u56fe\u6807\u6536\u8fdb ^ "
        L"\u9690\u85cf\u533a\uff0c\u53ef\u62d6\u5230\u4efb\u52a1\u680f\u3002";
    wcsncpy_s(data.szInfo, info, _TRUNCATE);
    data.dwInfoFlags = NIIF_INFO;
    data.uTimeout = 5000;
    if (!Shell_NotifyIconW(NIM_ADD, &data)) {
        log_auto(L"tray: Shell_NotifyIconW NIM_ADD failed");
        std::lock_guard<std::mutex> lock(mutex_);
        error_ = L"Shell_NotifyIconW NIM_ADD failed";
        return;
    }
    log_auto(L"tray: icon added");
    added_ = true;
    removed_ = false;
}

void TrayIcon::modify_tip() {
    if (!added_) {
        return;
    }
    NOTIFYICONDATAW data = {};
    data.cbSize = sizeof(data);
    data.hWnd = hwnd_.load();
    data.uID = 1;
    data.uFlags = NIF_TIP;
    data.uCallbackMessage = wm_tray_;
    data.hIcon = hicon_;
    std::wstring text = tip();
    wcsncpy_s(data.szTip, text.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &data);
}

void TrayIcon::remove_icon() {
    if (!added_ || removed_) {
        return;
    }
    NOTIFYICONDATAW data = {};
    data.cbSize = sizeof(data);
    data.hWnd = hwnd_.load();
    data.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &data);
    removed_ = true;
    added_ = false;
}

HMENU TrayIcon::build_menu() {
    std::wstring mode;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        mode = mode_;
    }
    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return nullptr;
    }
    struct Item {
        const wchar_t* label;
        UINT id;
        const wchar_t* mode;
        bool grayed;
        bool startup;
    };
    const Item items[] = {
        {L"\u81ea\u52a8\u8bc6\u522b\uff08\u63a8\u8350\uff09", kMenuAuto,
         L"auto", false, false},
        {L"\u5c40\u90e8\u6253\u5b57\uff08\u5149\u6807\u65c1\uff09", kMenuTyping,
         L"typing", false, false},
        {L"\u5168\u57df\u753b\u56fe\uff08\u94fa\u6ee1\u5c4f\u5e55\uff09",
         kMenuDraw, L"draw", false, false},
        {L"PPT \u58a8\u8ff9\uff08\u5de6\u952e\u7b14\u753b\uff09", kMenuPpt,
         L"ppt", false, false},
        {L"Note \u58a8\u8ff9\uff08OneNote \u5de6\u952e\u7b14\u753b\uff09",
         kMenuNote, L"note", false, false},
    };
    for (const Item& item : items) {
        UINT flags = MF_STRING;
        if (mode == item.mode) {
            flags |= MF_CHECKED;
        }
        AppendMenuW(menu, flags, item.id, item.label);
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    UINT startup_flags = MF_STRING;
    if (startup_enabled()) {
        startup_flags |= MF_CHECKED;
    }
    AppendMenuW(menu, startup_flags, kMenuStartup,
                L"\u5f00\u673a\u81ea\u542f\u52a8");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    UINT clear_flags = MF_STRING;
    if (mode != L"draw") {
        clear_flags |= MF_GRAYED;
    }
    AppendMenuW(menu, clear_flags, kMenuClear,
                L"\u6e05\u9664\u5168\u5c4f\u7b14\u8ff9");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuQuit, L"\u9000\u51fa");
    UINT default_id = kMenuAuto;
    if (mode == L"typing") {
        default_id = kMenuTyping;
    } else if (mode == L"draw") {
        default_id = kMenuDraw;
    } else if (mode == L"ppt") {
        default_id = kMenuPpt;
    } else if (mode == L"note") {
        default_id = kMenuNote;
    }
    SetMenuDefaultItem(menu, default_id, 0);
    return menu;
}

void TrayIcon::handle_menu(UINT command) {
    if (!commands_) {
        return;
    }
    switch (command) {
        case kMenuAuto:
            commands_(L"mode", L"auto");
            break;
        case kMenuTyping:
            commands_(L"mode", L"typing");
            break;
        case kMenuDraw:
            commands_(L"mode", L"draw");
            break;
        case kMenuPpt:
            commands_(L"mode", L"ppt");
            break;
        case kMenuNote:
            commands_(L"mode", L"note");
            break;
        case kMenuStartup:
            commands_(L"startup", L"");
            break;
        case kMenuClear:
            commands_(L"clear", L"");
            break;
        case kMenuQuit:
            commands_(L"quit", L"");
            break;
        default:
            break;
    }
}

void TrayIcon::popup(HWND hwnd) {
    HMENU menu = build_menu();
    if (!menu) {
        return;
    }
    POINT point = {};
    GetCursorPos(&point);
    SetForegroundWindow(hwnd);
    UINT command = static_cast<UINT>(TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, hwnd,
        nullptr));
    DestroyMenu(menu);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    if (command) {
        handle_menu(command);
    }
}

LRESULT CALLBACK TrayIcon::window_proc(HWND hwnd, UINT message,
                                       WPARAM wparam, LPARAM lparam) {
    TrayIcon* self = nullptr;
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        self = static_cast<TrayIcon*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<TrayIcon*>(
            GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->handle_message(hwnd, message, wparam, lparam);
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT TrayIcon::handle_message(HWND hwnd, UINT message, WPARAM wparam,
                                 LPARAM lparam) {
    try {
        if (message == wm_tray_) {
            UINT event = static_cast<UINT>(lparam) & 0xFFFF;
            if (event == WM_LBUTTONUP || event == WM_RBUTTONUP ||
                event == WM_LBUTTONDBLCLK || event == WM_CONTEXTMENU) {
                popup(hwnd);
            }
        } else if (message == wm_mode_) {
            if (wparam < std::size(kModeOrder)) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    mode_ = kModeOrder[wparam];
                }
                modify_tip();
            }
        } else if (taskbar_created_ && message == taskbar_created_) {
            remove_icon();
            add_icon(hwnd);
        } else if (message == WM_CLOSE) {
            DestroyWindow(hwnd);
        } else if (message == WM_DESTROY) {
            remove_icon();
            PostQuitMessage(0);
        }
    } catch (...) {
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

void TrayIcon::run() {
    try {
        hinst_ = GetModuleHandleW(nullptr);
        wchar_t suffix[32];
        swprintf_s(suffix, L"%08lX%08llX",
                   static_cast<unsigned long>(GetCurrentProcessId()),
                   static_cast<unsigned long long>(GetTickCount64()));
        class_name_ = std::wstring(L"TouchpadTray_") + suffix;
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &TrayIcon::window_proc;
        wc.hInstance = hinst_;
        wc.lpszClassName = class_name_.c_str();
        if (!RegisterClassExW(&wc)) {
            log_auto(L"tray: RegisterClassExW failed");
            std::lock_guard<std::mutex> lock(mutex_);
            error_ = L"RegisterClassExW failed";
            return;
        }
        HWND hwnd = CreateWindowExW(0, class_name_.c_str(), L"TouchpadTray",
                                    0, 0, 0, 1, 1, nullptr, nullptr, hinst_,
                                    this);
        if (!hwnd) {
            log_auto(L"tray: CreateWindowExW failed");
            std::lock_guard<std::mutex> lock(mutex_);
            error_ = L"CreateWindowExW failed";
            UnregisterClassW(class_name_.c_str(), hinst_);
            return;
        }
        hwnd_ = hwnd;
        hicon_ = load_icon();
        taskbar_created_ = RegisterWindowMessageW(L"TaskbarCreated");
        add_icon(hwnd);
        MSG msg = {};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    } catch (...) {
        log_auto(L"tray: thread failed");
        std::lock_guard<std::mutex> lock(mutex_);
        error_ = L"tray thread failed";
    }
    remove_icon();
    HWND hwnd = hwnd_.exchange(nullptr);
    if (hwnd) {
        DestroyWindow(hwnd);
    }
    if (hinst_) {
        UnregisterClassW(class_name_.c_str(), hinst_);
        hinst_ = nullptr;
    }
    if (hicon_) {
        DestroyIcon(hicon_);
        hicon_ = nullptr;
    }
}

}  // namespace tpk
