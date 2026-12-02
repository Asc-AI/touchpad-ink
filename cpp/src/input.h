#pragma once

#include <condition_variable>
#include <thread>

#include "common.h"

namespace tpk {

struct LiveInputOptions {
    bool allow_capture = true;
    bool fallback_hotkey = false;
    bool start_hotkey = true;
    bool alt_releases = true;
    bool alt_stops = true;
    bool alt_hold = false;
};

class LiveInput {
public:
    LiveInput(std::shared_ptr<EventQueue> events, HWND owner,
              LiveInputOptions options = {});
    ~LiveInput();

    LiveInput(const LiveInput&) = delete;
    LiveInput& operator=(const LiveInput&) = delete;

    void start();
    void stop();
    bool running() const { return running_; }

    void request(const std::wstring& name, const std::wstring& arg = L"");
    void request_start() { request(L"start"); }
    void request_release(const std::wstring& reason) { request(L"release", reason); }
    void request_select_on(int limit) {
        request(L"select_on", std::to_wstring(limit));
    }
    void request_select_off() { request(L"select_off"); }

    void consume_alt();
    void cancel_alt_replay();
    bool alt_down() const;
    bool inherit_deferred_alt(const LiveInput& other);

    bool defer_alt() const { return defer_alt_; }
    bool continuous() const { return continuous_; }
    void set_continuous(bool value) { continuous_ = value; }
    bool suppress() const { return suppress_; }
    void set_suppress(bool value) { suppress_ = value; }
    bool free_hold() const { return free_hold_; }
    void set_free_hold(bool value) { free_hold_ = value; }
    void set_prearm_aborting(bool value) { prearm_aborting_ = value; }
    void heartbeat() { heartbeat_ = now_s(); }
    void set_target(HWND target) { target_ = target; }
    HWND target() const { return target_; }
    HWND owner() const { return owner_; }
    bool focused() const;
    bool guard_active() const { return guard_active_; }
    const std::wstring& hotkey_label() const { return hotkey_label_; }
    const std::wstring& quit_key_label() const { return quit_key_label_; }
    bool global_f8() const { return hotkey_ == 1; }
    bool global_quit() const { return quit_hotkey_ == 2; }
    const std::wstring& pad_path() const { return path_; }

private:
    struct Command {
        std::wstring name;
        std::wstring arg;
    };

    static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam,
                                        LPARAM lparam);
    static LRESULT CALLBACK mouse_proc(int code, WPARAM wparam, LPARAM lparam);
    static LRESULT CALLBACK key_proc(int code, WPARAM wparam, LPARAM lparam);
    LRESULT handle_message(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT on_mouse(int code, WPARAM wparam, LPARAM lparam);
    LRESULT on_keyboard(int code, WPARAM wparam, LPARAM lparam);

    void run();
    void on_input(LPARAM lparam);
    void safety();
    void begin();
    void release(const std::wstring& reason);
    void emit(EventType type, const std::wstring& text = L"");
    void emit_notice(const std::wstring& text);
    void emit_error(const std::wstring& text);

    bool device_matches(HANDLE device);
    bool alt_menu_target();
    bool browser_target();
    bool defer_alt_key(uint32_t vk, UINT message);
    void inject_alt(uint32_t vk, bool down);
    void schedule_alt_replay(uint32_t vk);
    void replay_loop();
    void replay_alt_tap(uint32_t vk, uint64_t generation);
    void start_replay_thread();
    void stop_replay_thread();

    void select_on(int limit);
    void select_off();
    bool modified() const;

    void install_missing_key_hook();
    bool register_one_hotkey(int id, UINT modifiers, const wchar_t* label,
                             std::wstring& out_label);
    bool pop_command(Command& command);

    std::shared_ptr<EventQueue> events_;
    HWND owner_ = nullptr;
    LiveInputOptions options_;
    bool allow_capture_ = true;
    bool fallback_hotkey_ = false;
    bool start_hotkey_ = true;
    bool alt_releases_ = true;
    bool alt_stops_ = true;
    bool alt_hold_ = false;

    std::atomic<bool> stopping_{false};
    std::atomic<bool> running_{false};
    std::thread thread_;

    std::mutex command_mutex_;
    std::deque<Command> commands_;

    std::atomic<HWND> target_{nullptr};
    std::atomic<bool> guard_active_{false};
    std::atomic<double> heartbeat_{0.0};
    std::atomic<double> started_{0.0};
    std::atomic<double> last_input_{0.0};

    std::atomic<bool> continuous_{false};
    std::atomic<bool> suppress_{true};
    std::atomic<bool> free_hold_{false};
    std::atomic<bool> prearm_aborting_{false};
    bool exit_pass_ = false;

    bool defer_alt_ = false;
    std::atomic<bool> alt_deferred_{false};
    std::atomic<bool> alt_consumed_{false};
    std::atomic<uint32_t> alt_vk_{0x12};
    std::atomic<bool> injecting_alt_{false};
    std::atomic<bool> alt_replaying_{false};
    std::atomic<uint64_t> alt_replay_generation_{0};
    std::unordered_map<HWND, std::pair<double, bool>> alt_menu_cache_;

    std::mutex replay_mutex_;
    std::condition_variable replay_cv_;
    std::optional<std::pair<uint32_t, uint64_t>> replay_pending_;
    bool replay_stop_ = false;
    std::thread replay_thread_;

    bool selecting_ = false;
    int select_limit_ = 0;
    double select_deadline_ = 0.0;
    bool select_blocked_ = false;
    std::unordered_set<UINT> swallowed_;

    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    std::wstring class_name_;
    HHOOK mouse_hook_ = nullptr;
    HHOOK key_hook_ = nullptr;
    int hotkey_ = 0;
    int quit_hotkey_ = 0;
    std::wstring hotkey_label_ = L"F8";
    std::wstring quit_key_label_ = L"Ctrl+F8";

    std::wstring path_;
    std::unique_ptr<class HidReader> reader_;
    std::unordered_map<HANDLE, bool> devices_;
};

}  // namespace tpk
