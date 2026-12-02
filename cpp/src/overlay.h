#pragma once

#include "common.h"
#include "input.h"

namespace tpk {

constexpr DWORD kWsExToolWindow = 0x00000080;
constexpr DWORD kWsExNoActivate = 0x08000000;
constexpr DWORD kWsExTransparent = 0x00000020;
constexpr DWORD kWsExLayered = 0x00080000;

class OverlayWindow {
public:
    using PaintFn = std::function<void(HDC dc)>;
    using MouseFn = std::function<void(UINT message, int x, int y)>;

    OverlayWindow() = default;
    ~OverlayWindow();

    OverlayWindow(const OverlayWindow&) = delete;
    OverlayWindow& operator=(const OverlayWindow&) = delete;

    bool create(const std::wstring& title, DWORD ex_style);
    void destroy();
    HWND hwnd() const { return hwnd_; }

    void set_paint(PaintFn paint) { paint_ = std::move(paint); }
    void set_mouse(MouseFn mouse) { mouse_ = std::move(mouse); }
    void set_color_key(uint32_t key, BYTE alpha = 255);
    void set_click_through(bool enabled);

    void place(int x, int y, int w, int h);
    void show_no_activate();
    void hide();
    void raise();
    void invalidate(const RECT* rect = nullptr);

    RECT rect() const;

    static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam,
                                        LPARAM lparam);

private:
    LRESULT handle(UINT message, WPARAM wparam, LPARAM lparam);

    HWND hwnd_ = nullptr;
    PaintFn paint_;
    MouseFn mouse_;
};

class ViewBase {
public:
    virtual ~ViewBase() = default;
    virtual void tick() = 0;
    virtual void close() = 0;
    virtual void request_release() {}
    virtual bool enter_continuous() { return false; }
    virtual void exit_continuous(const std::wstring& /*message*/ = L"") {}
    virtual void preview_region() {}
    virtual void inherit_alt(const LiveInput& /*other*/) {}
    virtual bool prearm() { return false; }
    virtual void clear_annotation() {}
    virtual void on_error() {}

    std::shared_ptr<LiveInput> worker;
    std::shared_ptr<EventQueue> events = std::make_shared<EventQueue>();
    std::wstring kind;
    std::wstring state = L"idle";
    bool trigger_enabled = true;
    bool auto_pending = false;
    bool continuous = false;
    bool visible = false;
    bool prearmed = false;
    std::function<void()> on_quit;
};

}  // namespace tpk
