#pragma once

#include <atomic>
#include <mutex>
#include <thread>

#include "common.h"

namespace tpk {

class TrayIcon {
public:
    using CommandFn =
        std::function<void(const std::wstring& name, const std::wstring& arg)>;

    explicit TrayIcon(CommandFn commands);
    ~TrayIcon();

    TrayIcon(const TrayIcon&) = delete;
    TrayIcon& operator=(const TrayIcon&) = delete;

    void start();
    void stop(double timeout = 2.0);
    void set_mode(const std::wstring& mode);

    bool added() const { return added_; }
    std::wstring error() const;

private:
    void run();
    static LRESULT CALLBACK window_proc(HWND hwnd, UINT message,
                                        WPARAM wparam, LPARAM lparam);
    LRESULT handle_message(HWND hwnd, UINT message, WPARAM wparam,
                           LPARAM lparam);
    std::wstring tip();
    HICON load_icon();
    void add_icon(HWND hwnd);
    void modify_tip();
    void remove_icon();
    HMENU build_menu();
    void popup(HWND hwnd);
    void handle_menu(UINT command);

    CommandFn commands_;
    std::thread thread_;
    mutable std::mutex mutex_;
    std::wstring mode_ = L"auto";
    std::wstring error_;
    std::wstring class_name_;
    std::atomic<HWND> hwnd_{nullptr};
    HINSTANCE hinst_ = nullptr;
    std::atomic<bool> added_{false};
    bool removed_ = false;
    UINT taskbar_created_ = 0;
    HICON hicon_ = nullptr;
    HICON fallback_icon_ = nullptr;
    UINT wm_tray_ = WM_APP + 20;
    UINT wm_mode_ = WM_APP + 21;
};

}  // namespace tpk
