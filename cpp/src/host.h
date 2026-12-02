#pragma once

#include <deque>
#include <mutex>

#include "gesture.h"
#include "overlay.h"
#include "tray.h"

namespace tpk {

class Host {
public:
    explicit Host(bool safe_preview = false, bool with_tray = true);
    ~Host();

    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;

    int run();
    void quit();
    void post_command(const std::wstring& name, const std::wstring& arg);
    void switch_mode(const std::wstring& mode);
    void start_self_check();
    bool self_check_ok() const { return self_check_ok_; }

    const std::wstring& mode() const { return mode_; }
    ViewBase* view() const { return view_.get(); }
    const std::wstring& view_kind() const { return view_kind_; }

private:
    static LRESULT CALLBACK window_proc(HWND hwnd, UINT message,
                                        WPARAM wparam, LPARAM lparam);
    LRESULT handle_message(HWND hwnd, UINT message, WPARAM wparam,
                           LPARAM lparam);
    void tick();
    void process_commands();
    void handle_command(const std::wstring& name, const std::wstring& arg);
    void auto_press(double now);
    void preview_press();
    void prearm_typing();
    bool auto_continuous();
    void clear();
    void toggle_startup();
    ViewBase* open_view(const std::wstring& kind, bool trigger_enabled);
    void close_view();
    void finish_quit();
    void self_check_tick();

    HWND hwnd_ = nullptr;
    bool safe_preview_ = false;
    bool closing_ = false;
    std::unique_ptr<TrayIcon> tray_;
    std::unique_ptr<ViewBase> view_;
    std::wstring view_kind_;
    std::wstring mode_;
    AutoSelector selector_;
    TapDetector taps_;
    DoublePress exit_press_;
    bool alt_was_down_ = false;
    std::wstring down_kind_;
    HWND down_fg_ = nullptr;
    std::mutex command_mutex_;
    std::deque<std::pair<std::wstring, std::wstring>> commands_;
    bool self_check_running_ = false;
    int self_check_step_ = 0;
    bool self_check_ok_ = true;
};

}  // namespace tpk
