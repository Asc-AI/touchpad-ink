#include "input.h"

#include <condition_variable>
#include <cstdlib>
#include <iterator>
#include <thread>

#include "log.h"
#include "gesture.h"
#include "pad.h"
#include "uia.h"

namespace tpk {

constexpr double kAltReplayDelay = kDoubleWindow + 0.01;
constexpr double kAltTapSeconds = 0.02;
constexpr double kSelectSeconds = 30.0;
constexpr UINT kLLKHFInjected = 0x10;
constexpr DWORD kLLMHFInjected = 0x00000001;
constexpr int kHotkeyF8 = 1;
constexpr int kHotkeyQuit = 2;
constexpr int kHotkeyStartFallback1 = 3;
constexpr int kHotkeyStartFallback2 = 4;
constexpr int kHotkeyQuitFallback1 = 5;
constexpr int kHotkeyQuitFallback2 = 6;
constexpr UINT kModAlt = 0x0001;
constexpr UINT kModControl = 0x0002;
constexpr UINT kModShift = 0x0004;
constexpr UINT kModNoRepeat = 0x4000;
constexpr UINT kVkF8 = 0x77;
constexpr UINT kExitMessages[] = {WM_LBUTTONDOWN, WM_LBUTTONUP,
                                  WM_LBUTTONDBLCLK, WM_RBUTTONDOWN,
                                  WM_RBUTTONUP, WM_RBUTTONDBLCLK};

namespace {
thread_local LiveInput* hook_owner = nullptr;

struct InitFailure {};

const int kAltKeys[] = {0x12, 0xA4, 0xA5};
const int kModifierKeys[] = {0x10, 0x11, 0x12, 0x5B, 0x5C};
const UINT kKeyMessages[] = {WM_KEYDOWN, WM_KEYUP, WM_SYSKEYDOWN, WM_SYSKEYUP};

const std::wstring kAltMenuClasses[] = {L"opusapp", L"xlmain", L"pptframeclass"};
const std::wstring kAltMenuProcesses[] = {L"winword.exe", L"wps.exe",
                                          L"et.exe", L"wpp.exe"};
// Browser Alt taps activate the browser menu: the autocomplete popup closes
// and AX focus can jump to the toolbar, so the whole gesture is swallowed
// and never replayed into these processes.
const std::wstring kBrowserProcesses[] = {
    L"chrome.exe",  L"msedge.exe", L"firefox.exe", L"brave.exe",
    L"vivaldi.exe", L"opera.exe",  L"360se.exe",   L"360chrome.exe",
    L"qqbrowser.exe", L"sogouexplorer.exe", L"iexplore.exe"};

bool in_set(uint32_t value, const int* items, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (static_cast<int>(value) == items[i]) {
            return true;
        }
    }
    return false;
}

bool in_messages(UINT message, const UINT* items, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (message == items[i]) {
            return true;
        }
    }
    return false;
}

bool is_typing_key(uint32_t vk) {
    if (vk == 0x08 || vk == 0x0D || vk == 0x20 || vk == 0xE2) {
        return true;
    }
    if (vk >= 0x30 && vk <= 0x39) {
        return true;
    }
    if (vk >= 0x41 && vk <= 0x5A) {
        return true;
    }
    if (vk >= 0xBA && vk <= 0xC0) {
        return true;
    }
    if (vk >= 0xDB && vk <= 0xDE) {
        return true;
    }
    return false;
}

std::wstring pad_failure() {
    std::wstring text = L"\u672a\u627e\u5230\u53ef\u7528\u7684 Windows \u7cbe\u5bc6\u89e6\u63a7\u677f\uff080x0D/0x05\uff09";
    const auto& errors = configured_errors();
    if (!errors.empty()) {
        text += L"\uff1a";
        for (size_t i = 0; i < errors.size(); ++i) {
            if (i) {
                text += L"; ";
            }
            text += errors[i];
        }
    }
    return text;
}

}  // namespace

LiveInput::LiveInput(std::shared_ptr<EventQueue> events, HWND owner,
                     LiveInputOptions options)
    : events_(std::move(events)),
      owner_(owner),
      options_(options),
      allow_capture_(options.allow_capture),
      fallback_hotkey_(options.fallback_hotkey),
      start_hotkey_(options.start_hotkey),
      alt_releases_(options.alt_releases),
      alt_stops_(options.alt_stops),
      alt_hold_(options.alt_hold),
      defer_alt_(options.allow_capture && !options.start_hotkey &&
                 !options.alt_releases) {
    instance_ = GetModuleHandleW(nullptr);
    wchar_t buffer[64];
    swprintf_s(buffer, L"TouchpadLive_%llu",
               static_cast<unsigned long long>(GetTickCount64()));
    class_name_ = buffer;
}

LiveInput::~LiveInput() {
    stop();
}

void LiveInput::start() {
    if (running_) {
        return;
    }
    stopping_ = false;
    running_ = true;
    thread_ = std::thread(&LiveInput::run, this);
}

void LiveInput::stop() {
    stopping_ = true;
    {
        std::lock_guard<std::mutex> lock(replay_mutex_);
        replay_stop_ = true;
        replay_cv_.notify_all();
    }
    if (replay_thread_.joinable()) {
        replay_thread_.join();
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    running_ = false;
}

void LiveInput::request(const std::wstring& name, const std::wstring& arg) {
    std::lock_guard<std::mutex> lock(command_mutex_);
    commands_.push_back(Command{name, arg});
}

bool LiveInput::pop_command(Command& command) {
    std::lock_guard<std::mutex> lock(command_mutex_);
    if (commands_.empty()) {
        return false;
    }
    command = std::move(commands_.front());
    commands_.pop_front();
    return true;
}

void LiveInput::emit(EventType type, const std::wstring& text) {
    Event event;
    event.type = type;
    event.text = text;
    events_->push(std::move(event));
}

void LiveInput::emit_notice(const std::wstring& text) {
    emit(EventType::Notice, text);
}

void LiveInput::emit_error(const std::wstring& text) {
    emit(EventType::Error, text);
}

void LiveInput::consume_alt() {
    alt_consumed_ = true;
}

void LiveInput::cancel_alt_replay() {
    {
        std::lock_guard<std::mutex> lock(replay_mutex_);
        ++alt_replay_generation_;
        replay_pending_.reset();
    }
}

bool LiveInput::alt_down() const {
    return !alt_replaying_ && (alt_deferred_ || key_down(VK_MENU));
}

bool LiveInput::inherit_deferred_alt(const LiveInput& other) {
    if (!other.alt_deferred_) {
        return false;
    }
    alt_deferred_ = true;
    alt_consumed_ = false;
    alt_vk_ = other.alt_vk_.load();
    return true;
}

bool LiveInput::focused() const {
    if (prearm_aborting_) {
        return true;
    }
    HWND window = target_ ? target_.load() : owner_;
    if (!window || IsIconic(window)) {
        return false;
    }
    HWND foreground = GetForegroundWindow();
    if (foreground == window || foreground == owner_) {
        return true;
    }
    if (!foreground) {
        return false;
    }
    DWORD pid = process_id(window);
    return pid != 0 && process_id(foreground) == pid;
}

void LiveInput::safety() {
    if (!guard_active_) {
        return;
    }
    double now = now_s();
    bool alt = alt_releases_ && !continuous_ && alt_down();
    bool escape = key_down(VK_ESCAPE);
    if (alt) {
        release(L"Alt\uff1a\u9f20\u6807\u5df2\u91ca\u653e");
        return;
    }
    if (escape) {
        release(L"Esc\uff1a\u9f20\u6807\u5df2\u91ca\u653e");
        return;
    }
    if (!focused()) {
        HWND window = target_ ? target_.load() : owner_;
        log_input(L"guard: focus lost target[" + describe_window(window) +
                  L"] foreground[" +
                  describe_window(GetForegroundWindow()) + L"]");
        release(L"\u7a97\u53e3\u5931\u53bb\u7126\u70b9\uff1a\u9f20\u6807\u5df2\u91ca\u653e");
        return;
    }
    if (now - heartbeat_ > 2.0) {
        release(L"\u754c\u9762\u54cd\u5e94\u8d85\u65f6\uff1a\u9f20\u6807\u5df2\u91ca\u653e");
        return;
    }
    if (now - last_input_ > 90.0) {
        release(L"90 \u79d2\u65e0\u89e6\u63a7\u8f93\u5165\uff1a\u9f20\u6807\u5df2\u91ca\u653e");
        return;
    }
    if (now - started_ > 600.0) {
        release(L"\u5355\u6b21\u8fbe\u5230 10 \u5206\u949f\uff1a\u5df2\u505c\u6b62\u5e76\u91ca\u653e");
    }
}

void LiveInput::install_missing_key_hook() {
    if (key_hook_) {
        return;
    }
    key_hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, key_proc, instance_, 0);
}

void LiveInput::begin() {
    if (stopping_) {
        return;
    }
    if (!allow_capture_) {
        emit_notice(L"\u5b89\u5168\u9884\u89c8\u6a21\u5f0f\uff1a\u4e0d\u4f1a\u6355\u83b7\u9f20\u6807");
        return;
    }
    std::wstring phrase =
        start_hotkey_ ? L"\u6309 " + hotkey_label_ : L"\u6309\u4f4f Alt";
    if (guard_active_) {
        return;
    }
    if (target_) {
        HWND target = target_.load();
        if (!IsWindow(target) || IsIconic(target)) {
            emit_notice(L"\u76ee\u6807\u8f93\u5165\u7a97\u53e3\u5df2\u5173\u95ed\u6216\u6700\u5c0f\u5316");
            return;
        }
        if (GetForegroundWindow() != target) {
            emit_notice(L"\u76ee\u6807\u8f93\u5165\u6846\u5df2\u5931\u7126\uff0c\u8bf7\u91cd\u65b0" +
                        phrase);
            return;
        }
    } else if (!focused()) {
        emit_notice(L"\u8bf7\u5148\u9009\u4e2d\u8f68\u8ff9\u7a97\u53e3\uff0c\u518d" + phrase);
        return;
    }
    if (alt_hold_ && !free_hold_ && !alt_down()) {
        emit_notice(L"\u8bf7\u6309\u4f4f Alt \u518d\u5199");
        return;
    }
    const int blocked[] = {1, 2, 4, 5, 6, 0x1B,
                           alt_releases_ ? 0x12 : 0};
    size_t blocked_count = 6;
    if (alt_releases_) {
        blocked_count = 7;
    }
    bool blocked_down = false;
    for (size_t i = 0; i < blocked_count; ++i) {
        if (key_down(blocked[i])) {
            blocked_down = true;
            break;
        }
    }
    if (blocked_down) {
        std::wstring keys = alt_releases_
                                ? L"\u9f20\u6807\u6309\u94ae\u3001Alt \u548c Esc"
                                : L"\u9f20\u6807\u6309\u94ae\u548c Esc";
        emit_notice(L"\u8bf7\u677e\u5f00" + keys + L"\uff0c\u518d" + phrase);
        return;
    }
    selecting_ = false;
    select_limit_ = 0;
    suppress_ = true;
    install_missing_key_hook();
    if (!key_hook_) {
        std::wstring error = win_error_text(GetLastError());
        emit_notice(L"\u65e0\u6cd5\u6355\u83b7\uff0c\u9f20\u6807\u672a\u9501\u5b9a\uff1a" + error);
        return;
    }
    mouse_hook_ = SetWindowsHookExW(WH_MOUSE_LL, mouse_proc, instance_, 0);
    if (!mouse_hook_) {
        std::wstring error = win_error_text(GetLastError());
        emit_notice(L"\u65e0\u6cd5\u6355\u83b7\uff0c\u9f20\u6807\u672a\u9501\u5b9a\uff1a" + error);
        return;
    }
    if (stopping_) {
        release(L"\u9f20\u6807\u5df2\u91ca\u653e");
        return;
    }
    double now = now_s();
    started_ = now;
    last_input_ = now;
    heartbeat_ = now;
    guard_active_ = true;
    Event event;
    event.type = EventType::Started;
    event.path = path_;
    event.number = now;
    events_->push(std::move(event));
}

void LiveInput::release(const std::wstring& reason) {
    prearm_aborting_ = false;
    bool was_active = guard_active_;
    guard_active_ = false;
    selecting_ = false;
    select_limit_ = 0;
    select_deadline_ = 0.0;
    select_blocked_ = false;
    swallowed_.clear();
    continuous_ = false;
    suppress_ = true;
    free_hold_ = false;
    exit_pass_ = false;
    if (mouse_hook_) {
        UnhookWindowsHookEx(mouse_hook_);
        mouse_hook_ = nullptr;
    }
    if (key_hook_ && !defer_alt_) {
        UnhookWindowsHookEx(key_hook_);
        key_hook_ = nullptr;
    }
    if (was_active) {
        Event event;
        event.type = EventType::Stopped;
        event.text = reason;
        events_->push(std::move(event));
    }
}

void LiveInput::select_on(int limit) {
    limit = std::max(0, std::min(limit, 9));
    HWND target = target_;
    bool composing = limit != 0 && ime_composing(target);
    if (stopping_ || !limit || composing) {
        if (composing && !select_blocked_) {
            select_blocked_ = true;
            log_input(L"select blocked: IME composing target=" +
                      std::to_wstring(reinterpret_cast<uintptr_t>(target)));
            emit(EventType::SelectBlocked,
                 L"\u8f93\u5165\u6cd5\u7ec4\u8bcd\u4e2d");
        }
        select_off();
        return;
    }
    select_blocked_ = false;
    if (!key_hook_) {
        key_hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, key_proc, instance_, 0);
        if (!key_hook_) {
            selecting_ = false;
            emit(EventType::SelectFailed,
                 L"\u65e0\u6cd5\u5b89\u88c5\u6570\u5b57\u9009\u5b57\u952e\u76d8\u94a9\u5b50");
            return;
        }
    }
    if (!selecting_ && target) {
        log_input(L"select_on limit=" + std::to_wstring(limit) +
                  L" composing=False target=" +
                  std::to_wstring(reinterpret_cast<uintptr_t>(target)));
    }
    select_limit_ = limit;
    selecting_ = true;
    select_deadline_ = now_s() + kSelectSeconds;
    swallowed_.clear();
}

void LiveInput::select_off() {
    selecting_ = false;
    select_limit_ = 0;
    select_deadline_ = 0.0;
    if (!guard_active_ && key_hook_ && !defer_alt_) {
        UnhookWindowsHookEx(key_hook_);
        key_hook_ = nullptr;
    }
}

bool LiveInput::modified() const {
    for (int key : kModifierKeys) {
        if (key_down(key)) {
            return true;
        }
    }
    return false;
}

bool LiveInput::alt_menu_target() {
    HWND foreground = GetForegroundWindow();
    if (!foreground) {
        return false;
    }
    std::wstring cls = lower_w(window_class(foreground));
    for (const auto& item : kAltMenuClasses) {
        if (cls == item) {
            return true;
        }
    }
    double now = now_s();
    auto cached = alt_menu_cache_.find(foreground);
    if (cached != alt_menu_cache_.end() && now - cached->second.first < 5.0) {
        return cached->second.second;
    }
    std::wstring name = process_name(foreground);
    bool result = false;
    for (const auto& item : kAltMenuProcesses) {
        if (name == item) {
            result = true;
            break;
        }
    }
    alt_menu_cache_[foreground] = {now, result};
    return result;
}

bool LiveInput::browser_target() {
    HWND foreground = GetForegroundWindow();
    if (!foreground) {
        return false;
    }
    std::wstring name = lower_w(process_name(foreground));
    for (const auto& item : kBrowserProcesses) {
        if (name == item) {
            return true;
        }
    }
    return false;
}

void LiveInput::inject_alt(uint32_t vk, bool down) {
    injecting_alt_ = true;
    UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    keybd_event(static_cast<BYTE>(vk), static_cast<BYTE>(scan),
                down ? 0 : KEYEVENTF_KEYUP, 0);
    injecting_alt_ = false;
}

void LiveInput::schedule_alt_replay(uint32_t vk) {
    std::lock_guard<std::mutex> lock(replay_mutex_);
    uint64_t generation = ++alt_replay_generation_;
    replay_pending_ = std::make_pair(vk, generation);
    replay_cv_.notify_all();
}

void LiveInput::replay_alt_tap(uint32_t vk, uint64_t generation) {
    if (generation != alt_replay_generation_) {
        return;
    }
    if (stopping_) {
        return;
    }
    alt_replaying_ = true;
    inject_alt(vk, true);
    Sleep(static_cast<DWORD>(kAltTapSeconds * 1000));
    inject_alt(vk, false);
    alt_replaying_ = false;
}

void LiveInput::replay_loop() {
    while (true) {
        std::pair<uint32_t, uint64_t> item{};
        {
            std::unique_lock<std::mutex> lock(replay_mutex_);
            replay_cv_.wait(lock, [this] {
                return replay_stop_ || replay_pending_.has_value();
            });
            if (replay_stop_) {
                break;
            }
            item = *replay_pending_;
            replay_pending_.reset();
        }
        if (stopping_) {
            break;
        }
        double deadline = now_s() + kAltReplayDelay;
        while (!stopping_ && now_s() < deadline) {
            Sleep(5);
        }
        if (stopping_) {
            break;
        }
        if (item.second == alt_replay_generation_) {
            replay_alt_tap(item.first, item.second);
        }
    }
}

void LiveInput::start_replay_thread() {
    replay_stop_ = false;
    replay_thread_ = std::thread(&LiveInput::replay_loop, this);
}

void LiveInput::stop_replay_thread() {
    {
        std::lock_guard<std::mutex> lock(replay_mutex_);
        replay_stop_ = true;
        replay_cv_.notify_all();
    }
    if (replay_thread_.joinable()) {
        replay_thread_.join();
    }
}

bool LiveInput::defer_alt_key(uint32_t vk, UINT message) {
    bool is_alt = in_set(vk, kAltKeys, std::size(kAltKeys));
    bool is_down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
    bool is_up = message == WM_KEYUP || message == WM_SYSKEYUP;
    if (is_alt && is_down) {
        if (alt_deferred_) {
            return true;
        }
        cancel_alt_replay();
        bool menu = alt_menu_target();
        bool browser = !menu && browser_target();
        if (!menu && !browser) {
            return false;
        }
        log_input(std::wstring(L"alt defer ") + (menu ? L"menu" : L"browser"));
        alt_deferred_ = true;
        alt_consumed_ = false;
        alt_vk_ = vk;
        return true;
    }
    if (is_alt && is_up) {
        if (!alt_deferred_) {
            return false;
        }
        bool consumed = alt_consumed_;
        uint32_t alt_vk = alt_vk_;
        bool continuous = continuous_;
        bool guard_active = guard_active_;
        alt_deferred_ = false;
        alt_consumed_ = false;
        if (guard_active && alt_stops_ && !continuous && consumed) {
            release(L"Alt\uff1a\u677e\u5f00\u5e76\u8bc6\u522b");
        }
        if (!consumed && !continuous && alt_menu_target()) {
            schedule_alt_replay(alt_vk);
        }
        return true;
    }
    if (is_down && alt_deferred_) {
        if (vk == VK_ESCAPE) {
            cancel_alt_replay();
            alt_deferred_ = false;
            alt_consumed_ = false;
            return false;
        }
        cancel_alt_replay();
        inject_alt(alt_vk_, true);
        alt_deferred_ = false;
        alt_consumed_ = false;
    }
    return false;
}

bool LiveInput::device_matches(HANDLE device) {
    auto cached = devices_.find(device);
    if (cached != devices_.end()) {
        return cached->second;
    }
    UINT size = 0;
    GetRawInputDeviceInfoW(device, RIDI_DEVICENAME, nullptr, &size);
    if (!size) {
        return false;
    }
    std::wstring name(size + 1, L'\0');
    UINT result = GetRawInputDeviceInfoW(device, RIDI_DEVICENAME, name.data(),
                                         &size);
    if (result == static_cast<UINT>(-1)) {
        return false;
    }
    name.resize(size ? size : 0);
    size_t nul = name.find(L'\0');
    if (nul != std::wstring::npos) {
        name.resize(nul);
    }
    bool matches = lower_w(name) == lower_w(path_);
    devices_[device] = matches;
    return matches;
}

void LiveInput::on_input(LPARAM lparam) {
    if (!guard_active_) {
        return;
    }
    UINT size = 0;
    UINT header_size = sizeof(RAWINPUTHEADER);
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam), RID_INPUT, nullptr,
                        &size, header_size) == static_cast<UINT>(-1)) {
        emit_notice(L"GetRawInputData failed: " + win_error_text(GetLastError()));
        return;
    }
    if (size < header_size + 8 || size > 65536) {
        emit_notice(L"Unexpected RAWINPUT size");
        return;
    }
    std::vector<uint8_t> buffer(size);
    UINT got = GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam), RID_INPUT,
                               buffer.data(), &size, header_size);
    if (got == static_cast<UINT>(-1) || got < header_size + 8) {
        emit_notice(L"GetRawInputData failed: " + win_error_text(GetLastError()));
        return;
    }
    auto* raw = reinterpret_cast<RAWINPUT*>(buffer.data());
    if (raw->header.dwType != RIM_TYPEHID ||
        !device_matches(raw->header.hDevice)) {
        return;
    }
    UINT size_hid = raw->data.hid.dwSizeHid;
    UINT count = raw->data.hid.dwCount;
    int expected = configured_pad() ? configured_pad()->layout.input_length : 0;
    if (size_hid != static_cast<UINT>(expected) ||
        header_size + 8 + static_cast<uint64_t>(size_hid) * count > got) {
        emit_notice(L"Unexpected HID packet layout");
        return;
    }
    double now = now_s();
    last_input_ = now;
    if (events_->size() > 4096) {
        release(L"\u754c\u9762\u5904\u7406\u79ef\u538b\uff1a\u5df2\u91ca\u653e\uff1b\u672c\u6bb5\u6570\u636e\u53ef\u80fd\u4e0d\u5b8c\u6574");
        return;
    }
    const uint8_t* base = buffer.data() + header_size + 8;
    for (UINT i = 0; i < count; ++i) {
        std::vector<uint8_t> report(base + static_cast<size_t>(i) * size_hid,
                                    base + static_cast<size_t>(i) * size_hid +
                                        size_hid);
        auto frame = reader_ ? reader_->read(report) : std::nullopt;
        if (!frame) {
            continue;
        }
        if (alt_deferred_) {
            for (const Contact& contact : frame->contacts) {
                if (contact.tip && contact.confidence) {
                    alt_consumed_ = true;
                    break;
                }
            }
        }
        double relative = now - started_;
        frame->t = std::round(relative * 1e6) / 1e6;
        Event event;
        event.type = EventType::Frame;
        event.frame = std::move(*frame);
        events_->push(std::move(event));
    }
}

LRESULT CALLBACK LiveInput::mouse_proc(int code, WPARAM wparam, LPARAM lparam) {
    LiveInput* self = hook_owner;
    if (!self) {
        return CallNextHookEx(nullptr, code, wparam, lparam);
    }
    return self->on_mouse(code, wparam, lparam);
}

LRESULT LiveInput::on_mouse(int code, WPARAM wparam, LPARAM lparam) {
    try {
        if (code >= 0 && guard_active_) {
            safety();
            if (guard_active_ && lparam) {
                auto* info = reinterpret_cast<MSLLHOOKSTRUCT*>(lparam);
                if (wparam == WM_MOUSEWHEEL) {
                    if (info->flags & kLLMHFInjected) {
                        return 1;
                    }
                    bool ctrl = key_down(VK_CONTROL);
                    if (ctrl && !suppress_) {
                        return 1;
                    }
                    if (suppress_) {
                        short delta = static_cast<short>(HIWORD(info->mouseData));
                        Event event;
                        event.type = EventType::Wheel;
                        event.value = delta;
                        events_->push(std::move(event));
                        return 1;
                    }
                }
                if (info->flags & kLLMHFInjected) {
                    return CallNextHookEx(nullptr, code, wparam, lparam);
                }
                bool exit_message = in_messages(
                    static_cast<UINT>(wparam), kExitMessages,
                    std::size(kExitMessages));
                if (continuous_ && exit_message) {
                    if (wparam == WM_RBUTTONUP || wparam == WM_LBUTTONUP) {
                        exit_pass_ = false;
                    } else {
                        exit_pass_ = true;
                        Event event;
                        event.type = EventType::ExitContinuous;
                        event.text =
                            (wparam == WM_LBUTTONDOWN ||
                             wparam == WM_LBUTTONDBLCLK)
                                ? L"\u5de6\u952e\u9000\u51fa\u8fde\u5199"
                                : L"\u53f3\u952e\u9000\u51fa\u8fde\u5199";
                        events_->push(std::move(event));
                    }
                    return CallNextHookEx(nullptr, code, wparam, lparam);
                }
                if (exit_pass_ && exit_message) {
                    if (wparam == WM_RBUTTONUP || wparam == WM_LBUTTONUP) {
                        exit_pass_ = false;
                    }
                    return CallNextHookEx(nullptr, code, wparam, lparam);
                }
            }
            if (!suppress_) {
                return CallNextHookEx(nullptr, code, wparam, lparam);
            }
            return 1;
        }
    } catch (...) {
        release(L"\u9f20\u6807\u5904\u7406\u5f02\u5e38\uff1a\u5df2\u91ca\u653e");
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

LRESULT CALLBACK LiveInput::key_proc(int code, WPARAM wparam, LPARAM lparam) {
    LiveInput* self = hook_owner;
    if (!self) {
        return CallNextHookEx(nullptr, code, wparam, lparam);
    }
    return self->on_keyboard(code, wparam, lparam);
}

LRESULT LiveInput::on_keyboard(int code, WPARAM wparam, LPARAM lparam) {
    try {
        UINT message = static_cast<UINT>(wparam);
        if (code >= 0 &&
            in_messages(message, kKeyMessages, std::size(kKeyMessages))) {
            uint32_t vk = 0;
            DWORD flags = 0;
            if (defer_alt_) {
                auto* info = reinterpret_cast<KBDLLHOOKSTRUCT*>(lparam);
                vk = info->vkCode;
                flags = info->flags;
            } else {
                vk = static_cast<uint32_t>(wparam);
            }
            if (injecting_alt_ || alt_replaying_ ||
                (flags & kLLKHFInjected)) {
                return CallNextHookEx(nullptr, code, wparam, lparam);
            }
            if (defer_alt_ && defer_alt_key(vk, message)) {
                return 1;
            }
            bool is_down = message == WM_KEYDOWN;
            bool is_mod = is_down && modified();
            if (message == WM_KEYUP && swallowed_.count(vk)) {
                swallowed_.erase(vk);
                return 1;
            }
            if (is_down && swallowed_.count(vk)) {
                return 1;
            }
            if (is_down && selecting_ && select_deadline_ &&
                now_s() > select_deadline_) {
                select_off();
                emit(EventType::Typing);
            }
            if (is_down && selecting_ && vk >= 0x31 && vk <= 0x39 &&
                static_cast<int>(vk - 0x30) <= select_limit_ && is_mod) {
                log_input(L"digit " + std::to_wstring(vk - 0x30) +
                          L" passed: modifier held");
            }
            if (is_down && selecting_ && vk >= 0x31 && vk <= 0x39 &&
                static_cast<int>(vk - 0x30) <= select_limit_ && !is_mod) {
                if (ime_composing(target_)) {
                    log_input(L"digit " + std::to_wstring(vk - 0x30) +
                              L" passed: IME composing");
                    select_off();
                    emit(EventType::Typing);
                } else {
                    log_input(L"digit " + std::to_wstring(vk - 0x30) +
                              L" selected");
                    swallowed_.insert(vk);
                    Event event;
                    event.type = EventType::Select;
                    event.value = static_cast<int>(vk - 0x30);
                    events_->push(std::move(event));
                    return 1;
                }
            }
            if (selecting_ && is_down && is_typing_key(vk) && !is_mod) {
                select_off();
                emit(EventType::Typing);
            }
            if (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) {
                if (alt_releases_ && in_set(vk, kAltKeys, std::size(kAltKeys))) {
                    release(L"Alt\uff1a\u9f20\u6807\u5df2\u91ca\u653e");
                } else if (vk == VK_ESCAPE) {
                    release(L"Esc\uff1a\u53d6\u6d88\u5e76\u91ca\u653e");
                } else if (vk == VK_LWIN || vk == VK_RWIN) {
                    release(L"Windows \u952e\uff1a\u9f20\u6807\u5df2\u91ca\u653e");
                }
            } else if ((message == WM_KEYUP || message == WM_SYSKEYUP) &&
                       in_set(vk, kAltKeys, std::size(kAltKeys))) {
                if (alt_stops_ && guard_active_ && !continuous_) {
                    release(L"Alt\uff1a\u677e\u5f00\u5e76\u8bc6\u522b");
                }
            }
        }
    } catch (...) {
        release(L"\u91ca\u653e\u952e\u5904\u7406\u5f02\u5e38\uff1a\u5df2\u91ca\u653e");
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

LRESULT CALLBACK LiveInput::window_proc(HWND hwnd, UINT message,
                                        WPARAM wparam, LPARAM lparam) {
    LiveInput* self = nullptr;
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        self = static_cast<LiveInput*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<LiveInput*>(
            GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        LRESULT result = self->handle_message(hwnd, message, wparam, lparam);
        if (result != -1) {
            return result;
        }
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT LiveInput::handle_message(HWND hwnd, UINT message, WPARAM wparam,
                                  LPARAM lparam) {
    if (message == WM_INPUT) {
        try {
            on_input(lparam);
        } catch (...) {
            release(L"\u8f93\u5165\u5f02\u5e38\uff1a\u9f20\u6807\u5df2\u91ca\u653e");
            emit_notice(L"\u539f\u59cb\u8f93\u5165\u5904\u7406\u5931\u8d25");
        }
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
    if (message == WM_HOTKEY) {
        int id = static_cast<int>(wparam);
        if (id == kHotkeyF8 || id == kHotkeyStartFallback1 ||
            id == kHotkeyStartFallback2) {
            emit(EventType::Toggle);
        } else if (id == kHotkeyQuit || id == kHotkeyQuitFallback1 ||
                   id == kHotkeyQuitFallback2) {
            emit(EventType::Quit);
        }
        return 0;
    }
    return -1;
}

bool LiveInput::register_one_hotkey(int id, UINT modifiers,
                                    const wchar_t* label,
                                    std::wstring& out_label) {
    if (RegisterHotKey(hwnd_, id, modifiers, kVkF8)) {
        out_label = label;
        return true;
    }
    return false;
}

void LiveInput::run() {
    hook_owner = this;
    bool registered_class = false;
    try {
        if (!configured_pad()) {
            configure_pad();
        }
        auto pad = configured_pad();
        if (!pad) {
            emit_error(pad_failure());
            throw InitFailure{};
        }
        path_ = pad->path;
        reader_ = std::make_unique<HidReader>(*pad);
        if (!reader_->ok()) {
            emit_error(L"\u65e0\u6cd5\u6253\u5f00\u89e6\u63a7\u677f\uff1a" + path_);
            reader_.reset();
            throw InitFailure{};
        }
        WNDCLASSEXW window_class_info = {};
        window_class_info.cbSize = sizeof(window_class_info);
        window_class_info.lpfnWndProc = &LiveInput::window_proc;
        window_class_info.hInstance = instance_;
        window_class_info.lpszClassName = class_name_.c_str();
        if (!RegisterClassExW(&window_class_info)) {
            emit_error(win_error_text(GetLastError()));
            throw InitFailure{};
        }
        registered_class = true;
        hwnd_ = CreateWindowExW(0, class_name_.c_str(), L"PTP raw input", 0, 0,
                                0, 1, 1, nullptr, nullptr, instance_, this);
        if (!hwnd_) {
            emit_error(win_error_text(GetLastError()));
            throw InitFailure{};
        }
        RAWINPUTDEVICE device = {0x0D, 0x05, RIDEV_INPUTSINK, hwnd_};
        if (!RegisterRawInputDevices(&device, 1, sizeof(device))) {
            emit_error(win_error_text(GetLastError()));
            throw InitFailure{};
        }
        start_replay_thread();
        if (defer_alt_) {
            key_hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, key_proc, instance_, 0);
            if (!key_hook_) {
                defer_alt_ = false;
                emit_notice(L"\u65e0\u6cd5\u5b89\u88c5 Word/WPS Alt \u4fdd\u62a4\u952e\u76d8\u94a9\u5b50");
            }
        }
        hotkey_ = 0;
        hotkey_label_ = L"F8";
        if (start_hotkey_) {
            if (register_one_hotkey(kHotkeyF8, kModNoRepeat, L"F8",
                                    hotkey_label_)) {
                hotkey_ = kHotkeyF8;
            } else if (fallback_hotkey_ &&
                       register_one_hotkey(kHotkeyStartFallback1,
                                           kModShift | kModNoRepeat,
                                           L"Shift+F8", hotkey_label_)) {
                hotkey_ = kHotkeyStartFallback1;
            } else if (fallback_hotkey_ &&
                       register_one_hotkey(kHotkeyStartFallback2,
                                           kModControl | kModAlt | kModNoRepeat,
                                           L"Ctrl+Alt+F8", hotkey_label_)) {
                hotkey_ = kHotkeyStartFallback2;
            } else {
                hotkey_label_ = L"F8";
            }
        } else {
            hotkey_label_ = L"Alt";
        }
        quit_hotkey_ = 0;
        quit_key_label_ = L"Ctrl+F8";
        if (register_one_hotkey(kHotkeyQuit, kModControl | kModNoRepeat,
                                L"Ctrl+F8", quit_key_label_)) {
            quit_hotkey_ = kHotkeyQuit;
        } else if (fallback_hotkey_ &&
                   register_one_hotkey(kHotkeyQuitFallback1,
                                       kModControl | kModShift | kModNoRepeat,
                                       L"Ctrl+Shift+F8", quit_key_label_)) {
            quit_hotkey_ = kHotkeyQuitFallback1;
        } else if (fallback_hotkey_ &&
                   register_one_hotkey(kHotkeyQuitFallback2,
                                       kModControl | kModAlt | kModShift |
                                           kModNoRepeat,
                                       L"Ctrl+Alt+Shift+F8",
                                       quit_key_label_)) {
            quit_hotkey_ = kHotkeyQuitFallback2;
        } else {
            quit_key_label_ = L"Ctrl+F8";
        }
        Event ready;
        ready.type = EventType::Ready;
        ready.global_f8 = hotkey_ == kHotkeyF8;
        ready.global_quit = quit_hotkey_ == kHotkeyQuit;
        ready.start_hotkey = start_hotkey_;
        ready.hotkey = hotkey_label_;
        ready.flag = quit_hotkey_ != 0;
        ready.quit_key = quit_key_label_;
        ready.path = path_;
        events_->push(std::move(ready));

        while (!stopping_) {
            safety();
            MSG message;
            for (int i = 0; i < 256; ++i) {
                if (!PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    break;
                }
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            for (int i = 0; i < 32; ++i) {
                if (stopping_) {
                    break;
                }
                Command command;
                if (!pop_command(command)) {
                    break;
                }
                if (command.name == L"start") {
                    begin();
                } else if (command.name == L"release") {
                    release(command.arg.empty() ? L"\u9f20\u6807\u5df2\u91ca\u653e"
                                                : command.arg);
                } else if (command.name == L"select_on") {
                    select_on(_wtoi(command.arg.c_str()));
                } else if (command.name == L"select_off") {
                    select_off();
                }
            }
            Sleep(3);
        }
    } catch (const InitFailure&) {
    } catch (...) {
        emit_error(L"\u8f93\u5165\u7ebf\u7a0b\u5f02\u5e38");
    }

    stopping_ = true;
    release(L"\u7a97\u53e3\u5173\u95ed\uff1a\u9f20\u6807\u5df2\u91ca\u653e");
    stop_replay_thread();
    if (key_hook_) {
        UnhookWindowsHookEx(key_hook_);
        key_hook_ = nullptr;
    }
    if (hotkey_) {
        UnregisterHotKey(hwnd_, hotkey_);
        hotkey_ = 0;
    }
    if (quit_hotkey_) {
        UnregisterHotKey(hwnd_, quit_hotkey_);
        quit_hotkey_ = 0;
    }
    if (hwnd_) {
        RAWINPUTDEVICE device = {0x0D, 0x05, RIDEV_REMOVE, nullptr};
        RegisterRawInputDevices(&device, 1, sizeof(device));
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    if (registered_class) {
        UnregisterClassW(class_name_.c_str(), instance_);
    }
    reader_.reset();
    emit(EventType::Closed);
    running_ = false;
    hook_owner = nullptr;
}

}  // namespace tpk
