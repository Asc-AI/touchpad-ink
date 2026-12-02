#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace tpk {

using Clock = std::chrono::steady_clock;

double now_s();
double wall_s();
std::wstring lower_w(std::wstring value);
std::string to_utf8(const std::wstring& value);
std::wstring from_utf8(const std::string& value);
std::wstring basename_of(const std::wstring& path);
std::wstring bytes_hex(const std::vector<uint8_t>& data);
std::wstring format_seconds(double value, int precision = 6);
std::wstring json_escape(const std::wstring& value);

struct Contact {
    int slot = 0;
    int id = 0;
    int x = 0;
    int y = 0;
    bool tip = false;
    bool confidence = false;
    int flags = 0;
};

struct Frame {
    double t = 0.0;
    int scan = 0;
    int count = 0;
    int buttons = 0;
    std::vector<Contact> contacts;
    std::wstring hex;
};

struct InkLine {
    std::vector<std::wstring> candidates;
    std::wstring top;
};

struct RecognitionResult {
    std::vector<InkLine> results;
    std::wstring text;
    std::vector<std::wstring> candidates;
    std::wstring error;
    uint64_t token = 0;
};

enum class EventType {
    Ready,
    Started,
    Stopped,
    Frame,
    Recognized,
    Select,
    SelectBlocked,
    SelectFailed,
    Typing,
    Notice,
    Error,
    Closed,
    Toggle,
    Quit,
    Wheel,
    ExitContinuous,
};

struct Event {
    EventType type = EventType::Notice;
    Frame frame;
    RecognitionResult recog;
    std::wstring text;
    int value = 0;
    bool flag = false;
    double number = 0.0;
    bool global_f8 = false;
    bool global_quit = false;
    bool start_hotkey = true;
    std::wstring hotkey;
    std::wstring quit_key;
    std::wstring path;
};

class EventQueue {
public:
    void push(Event event) {
        std::lock_guard<std::mutex> lock(mutex_);
        events_.push_back(std::move(event));
    }

    bool pop(Event& event) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (events_.empty()) {
            return false;
        }
        event = std::move(events_.front());
        events_.pop_front();
        return true;
    }

    size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return events_.size();
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        events_.clear();
    }

private:
    mutable std::mutex mutex_;
    std::deque<Event> events_;
};

inline bool key_down(int vk) {
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

constexpr wchar_t kAppTitle[] = L"\u89e6\u63a7\u677f\u624b\u5199";

double ui_scale();
RECT work_area_at(int x, int y);
RECT monitor_rect(HWND hwnd);
void enable_dpi_awareness();
std::wstring win_error_text(DWORD code);
void send_cancel_mode(HWND hwnd);
bool send_unicode_text(const std::wstring& text);
POINT cursor_pos();

}  // namespace tpk
