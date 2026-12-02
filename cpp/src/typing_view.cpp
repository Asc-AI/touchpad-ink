#include "typing_view.h"

#include <algorithm>

#include <oleauto.h>

#include "gfx.h"
#include "gesture.h"
#include "ink_engine.h"
#include "log.h"
#include "pad.h"

namespace tpk {
namespace {

constexpr uint32_t kBaseInk = 0x1E3350;
constexpr uint32_t kHalo = 0xFFFFFF;
constexpr uint32_t kKey = 0xFF00FF;
constexpr uint32_t kBarBg = 0xF6F6F6;
constexpr uint32_t kBarEdge = 0xCFCFCF;
constexpr uint32_t kBarText = 0x1F1F1F;
constexpr uint32_t kBarMuted = 0x7B7B7B;
constexpr uint32_t kBarSelBg = 0xDCE8FB;
constexpr uint32_t kBarSelText = 0x0B4EA2;
constexpr uint32_t kBarHover = 0xECEFF4;
constexpr uint32_t kCloseGrey = 0x8A8A8A;
constexpr uint32_t kCloseRed = 0xC0392B;
constexpr double kLiveRefresh = 0.12;
constexpr double kFocusSettle = 0.05;
constexpr int kMaxCandidates = 5;
constexpr int kCandidateLimit = 7;

const wchar_t* kFocusFocused = L"focused";
const wchar_t* kFocusRestored = L"restored";
const wchar_t* kFocusLost = L"lost";
const wchar_t* kFocusUnknown = L"unknown";

struct CaretPoint {
    int x = 0;
    int y = 0;
    int height = 18;
};

CaretPoint caret_point(HWND target, int fallback_height) {
    GUITHREADINFO info = {};
    info.cbSize = sizeof(info);
    if (GetGUIThreadInfo(0, &info) && info.hwndCaret &&
        IsWindow(info.hwndCaret) &&
        GetAncestor(info.hwndCaret, GA_ROOT) == target) {
        RECT caret = info.rcCaret;
        int height = caret.bottom - caret.top;
        if (caret.right > caret.left && height > 0) {
            POINT point = {caret.left, caret.bottom};
            if (ClientToScreen(info.hwndCaret, &point)) {
                return {point.x, point.y, height};
            }
        }
    }
    auto bounds = caret_bounds(target);
    if (bounds) {
        int height = std::max(1, std::min(bounds->height, 400));
        return {bounds->x, bounds->y, height};
    }
    POINT point = cursor_pos();
    return {point.x, point.y, fallback_height};
}

void place_window(int caret_x, int caret_y, int caret_height, int width,
                  int height, const RECT& work, int gap, int margin, int& x,
                  int& y) {
    int left = static_cast<int>(work.left);
    int top = static_cast<int>(work.top);
    int right = static_cast<int>(work.right);
    int bottom = static_cast<int>(work.bottom);
    int max_x = std::max(left + margin, right - width - margin);
    x = std::min(std::max(caret_x - width / 5, left + margin), max_x);
    y = caret_y + gap;
    if (y + height > bottom - margin) {
        y = caret_y - std::max(caret_height, 1) - height - gap;
    }
    int max_y = std::max(top + margin, bottom - height - margin);
    y = std::min(std::max(y, top + margin), max_y);
}

bool web_target(HWND target) {
    if (!target) {
        return false;
    }
    auto chromey = [](const std::wstring& cls) {
        return cls.find(L"chrome") != std::wstring::npos;
    };
    if (chromey(lower_w(window_class(target)))) {
        return true;
    }
    DWORD thread = GetWindowThreadProcessId(target, nullptr);
    GUITHREADINFO info = {};
    info.cbSize = sizeof(info);
    if (thread && GetGUIThreadInfo(thread, &info) && info.hwndFocus &&
        chromey(lower_w(window_class(info.hwndFocus)))) {
        return true;
    }
    return false;
}

std::wstring focus_ready(HWND target, IUIAutomationElement* saved, bool web) {
    if (!target) {
        return kFocusLost;
    }
    auto current = focused_editable(process_id(target));
    if (current &&
        (!web || element_control_type(current.Get()) == kUiaEdit)) {
        return kFocusFocused;
    }
    if (saved && set_focus(saved)) {
        Sleep(static_cast<DWORD>(kFocusSettle * 1000));
        int type = focus_control_type();
        if (type == kUiaEdit || (!web && type == kUiaDocument)) {
            return kFocusRestored;
        }
    }
    if (web) {
        // A web page's RootWebArea/Document is not a DOM editable; text
        // injected there vanishes silently. Only a real Edit counts.
        auto edit = find_edit(target);
        if (edit && set_focus(edit.Get())) {
            Sleep(static_cast<DWORD>(kFocusSettle * 1000));
            if (focus_control_type() == kUiaEdit) {
                return kFocusRestored;
            }
        }
        return kFocusLost;
    }
    return saved ? kFocusLost : kFocusUnknown;
}

bool window_matches(HWND target, HWND other) {
    if (!other) {
        return false;
    }
    return other == target || GetAncestor(other, GA_ROOT) == target;
}

bool office_typing_process(HWND target) {
    if (!target) {
        return false;
    }
    static const wchar_t* const kOffice[] = {
        L"winword.exe", L"wps.exe",      L"excel.exe",
        L"et.exe",      L"powerpnt.exe", L"wpp.exe"};
    std::wstring name = process_name(target);
    for (const wchar_t* item : kOffice) {
        if (name == item) {
            return true;
        }
    }
    return false;
}

// WM_CANCELMODE dismisses Chromium native popups (autocomplete dropdowns),
// so it must not be posted into browsers while the user may still be
// picking a suggestion.
bool browser_process(HWND target) {
    if (!target) {
        return false;
    }
    static const wchar_t* const kBrowsers[] = {
        L"chrome.exe",    L"msedge.exe",        L"firefox.exe",
        L"brave.exe",     L"vivaldi.exe",       L"opera.exe",
        L"360se.exe",     L"360chrome.exe",     L"qqbrowser.exe",
        L"sogouexplorer.exe", L"iexplore.exe"};
    std::wstring name = process_name(target);
    for (const wchar_t* item : kBrowsers) {
        if (name == item) {
            return true;
        }
    }
    return false;
}

void tap_escape() {
    keybd_event(VK_ESCAPE, 0, 0, 0);
    keybd_event(VK_ESCAPE, 0, KEYEVENTF_KEYUP, 0);
}

std::optional<POINT> click_point(IUIAutomationElement* element) {
    if (!element) {
        return std::nullopt;
    }
    RECT rect = {};
    if (FAILED(element->get_CurrentBoundingRectangle(&rect))) {
        return std::nullopt;
    }
    LONG width = rect.right - rect.left;
    LONG height = rect.bottom - rect.top;
    if (width < 8 || height < 8) {
        return std::nullopt;
    }
    POINT point = {};
    point.x = rect.left + width / 2;
    point.y = rect.top + height / 2;
    return point;
}

bool click_element_point(IUIAutomationElement* element) {
    auto point = click_point(element);
    if (!point) {
        return false;
    }
    SetCursorPos(point->x, point->y);
    INPUT inputs[2] = {};
    inputs[0].type = INPUT_MOUSE;
    inputs[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    inputs[1].type = INPUT_MOUSE;
    inputs[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(2, inputs, sizeof(INPUT));
    return true;
}

std::wstring element_rect_text(IUIAutomationElement* element) {
    RECT rect = {};
    if (!element || FAILED(element->get_CurrentBoundingRectangle(&rect))) {
        return L"-";
    }
    return std::to_wstring(rect.left) + L"," + std::to_wstring(rect.top) +
           L"," + std::to_wstring(rect.right) + L"," +
           std::to_wstring(rect.bottom);
}

std::wstring element_at_text(POINT point) {
    auto uia = automation();
    if (!uia) {
        return L"-";
    }
    ComPtr<IUIAutomationElement> under;
    if (FAILED(uia->ElementFromPoint(point, under.GetAddressOf())) || !under) {
        return L"-";
    }
    std::wstring name;
    BSTR bstr = nullptr;
    if (SUCCEEDED(under->get_CurrentName(&bstr)) && bstr) {
        name.assign(bstr, SysStringLen(bstr));
        SysFreeString(bstr);
    }
    return uia_label(element_control_type(under.Get())) + L"'" + name + L"'";
}

std::wstring key_state_text() {
    struct KeyName {
        int vk;
        const wchar_t* name;
    };
    static const KeyName kKeys[] = {{VK_LMENU, L"alt"},   {VK_RMENU, L"ralt"},
                                    {VK_CONTROL, L"ctrl"}, {VK_SHIFT, L"shift"},
                                    {VK_LWIN, L"lwin"},   {VK_RWIN, L"rwin"}};
    std::wstring text;
    for (const auto& key : kKeys) {
        if (GetAsyncKeyState(key.vk) & 0x8000) {
            if (!text.empty()) {
                text += L",";
            }
            text += key.name;
        }
    }
    return text.empty() ? L"-" : text;
}

void clear_modifiers() {
    static const int kKeys[] = {VK_LMENU, VK_RMENU, VK_LCONTROL, VK_RCONTROL,
                                VK_LSHIFT, VK_RSHIFT, VK_LWIN, VK_RWIN};
    INPUT inputs[std::size(kKeys)] = {};
    UINT count = 0;
    for (int vk : kKeys) {
        if (GetAsyncKeyState(vk) & 0x8000) {
            inputs[count].type = INPUT_KEYBOARD;
            inputs[count].ki.wVk = static_cast<WORD>(vk);
            inputs[count].ki.dwFlags = KEYEVENTF_KEYUP;
            ++count;
        }
    }
    if (count) {
        SendInput(count, inputs, sizeof(INPUT));
    }
}

std::wstring thread_state_text(HWND target) {
    DWORD thread = GetWindowThreadProcessId(target, nullptr);
    GUITHREADINFO info = {};
    info.cbSize = sizeof(info);
    if (!thread || !GetGUIThreadInfo(thread, &info)) {
        return L"-";
    }
    return L"active=" + std::to_wstring(static_cast<unsigned long long>(
                            reinterpret_cast<uintptr_t>(info.hwndActive))) +
           L" gui=" + std::to_wstring(info.flags) + L" keys=" +
           key_state_text();
}

std::wstring focused_name() {
    auto element = focused_element();
    if (!element) {
        return L"-";
    }
    std::wstring name;
    BSTR bstr = nullptr;
    if (SUCCEEDED(element->get_CurrentName(&bstr)) && bstr) {
        name.assign(bstr, SysStringLen(bstr));
        SysFreeString(bstr);
    }
    return uia_label(element_control_type(element.Get())) + L"'" + name + L"'";
}

bool office_chrome_type(int type) {
    switch (type) {
        case 50000:  // Button
        case 50010:  // MenuBar
        case 50019:  // Tab
        case 50020:  // TabItem
        case 50021:  // ToolBar
            return true;
        default:
            return false;
    }
}

bool should_recognize(const std::wstring& reason, const std::wstring& expect) {
    if (reason.empty() || expect == L"cancel") {
        return false;
    }
    if (reason.find(L"Alt") != std::wstring::npos) {
        return true;
    }
    static const wchar_t* const kStops[] = {
        L"Esc",     L"\u5931\u53bb\u7126\u70b9",
        L"\u8d85\u65f6", L"90 \u79d2",
        L"10 \u5206\u949f", L"\u7a97\u53e3\u5173\u95ed",
        L"\u79ef\u538b", L"\u5f02\u5e38"};
    for (const wchar_t* word : kStops) {
        if (reason.find(word) != std::wstring::npos) {
            return false;
        }
    }
    return expect == L"start" || expect == L"recognize" ||
           expect == L"keep";
}

bool set_clipboard_text(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) {
        return false;
    }
    bool ok = false;
    if (EmptyClipboard()) {
        size_t bytes = (text.size() + 1) * sizeof(wchar_t);
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (memory) {
            void* target = GlobalLock(memory);
            if (target) {
                memcpy(target, text.c_str(), bytes);
                GlobalUnlock(memory);
                if (SetClipboardData(CF_UNICODETEXT, memory)) {
                    ok = true;
                    memory = nullptr;
                }
            }
            if (memory) {
                GlobalFree(memory);
            }
        }
    }
    CloseClipboard();
    return ok;
}

}  // namespace

TypingView::TypingView(bool safe_preview) : safe_preview_(safe_preview) {
    kind = L"typing";
    ui_ = ui_scale();
    const PadInfo& pad = pad_info();
    width_ = static_cast<int>(304 * ui_);
    pad_h_ = static_cast<int>(190 * ui_);
    bar_h_ = static_cast<int>(44 * ui_);
    height_ = pad_h_ + bar_h_;
    int inset = static_cast<int>(12 * ui_);
    int pad_w = std::max(1, pad.max_x);
    int pad_h_px = std::max(1, pad.max_y);
    ink_scale_ = std::min(
        static_cast<double>(width_ - 2 * inset) / pad_w,
        static_cast<double>(pad_h_ - 2 * inset) / pad_h_px);
    ox_ = (width_ - ink_scale_ * pad_w) / 2.0;
    oy_ = (pad_h_ - ink_scale_ * pad_h_px) / 2.0;
    ink_w_ = std::max(2.0, 3.0 * ui_);
    halo_w_ = ink_w_ + 2.0 * ui_;
    bar_radius_ = std::max(4, static_cast<int>(8 * ui_));
    edge_px_ = std::max(1, static_cast<int>(ui_));

    window_.create(kAppTitle,
                   kWsExToolWindow | kWsExNoActivate | kWsExLayered);
    window_.set_color_key(kKey);
    window_.set_paint([this](HDC dc) { paint(dc); });
    window_.set_mouse(
        [this](UINT message, int x, int y) { on_mouse(message, x, y); });

    candidate_font_ = make_font(12.0, false);
    digit_font_ = make_font(7.0, false);
    info_font_ = make_font(9.0, false);

    LiveInputOptions options;
    options.allow_capture = !safe_preview_;
    options.fallback_hotkey = !safe_preview_;
    options.start_hotkey = false;
    options.alt_releases = false;
    worker = std::make_shared<LiveInput>(events, window_.hwnd(), options);
    worker->start();
    alt_held_ = worker->alt_down();
    alt_blocked_ = alt_held_;
}

TypingView::~TypingView() {
    close();
    if (candidate_font_) {
        DeleteObject(candidate_font_);
    }
    if (digit_font_) {
        DeleteObject(digit_font_);
    }
    if (info_font_) {
        DeleteObject(info_font_);
    }
}

void TypingView::show(int x, int y) {
    ++hide_token_;
    if (target_ && IsWindow(target_) &&
        !window_matches(target_, GetForegroundWindow())) {
        SetForegroundWindow(target_);
    }
    bool moved = !visible || pos_.x != x || pos_.y != y;
    pos_.x = x;
    pos_.y = y;
    if (moved) {
        window_.place(x, y, width_, height_);
    }
    if (!visible) {
        window_.show_no_activate();
    }
    visible = true;
    hide_at_ = 0.0;
    refocus_at_ = now_s() + 0.01;
    window_.invalidate();
}

void TypingView::hide() {
    ++hide_token_;
    continuous = false;
    prearmed = false;
    show_due_ = false;
    live_pending_ = false;
    live_ready_ = false;
    live_version_ = -1;
    taps_.reset();
    exit_press_.reset();
    hide_at_ = 0.0;
    refocus_at_ = 0.0;
    regain_at_ = 0.0;
    if (worker) {
        worker->set_continuous(false);
        worker->set_free_hold(false);
        worker->request_select_off();
        if (worker->guard_active()) {
            worker->request(L"release");
        }
    }
    window_.hide();
    visible = false;
    state = L"idle";
    expect_.clear();
    ++recognition_token_;
    clear_ink();
    clear_candidates();
    info_text_.clear();
    drop_focus_element();
    target_ = nullptr;
    if (worker) {
        worker->set_target(nullptr);
    }
    window_.invalidate();
}

void TypingView::schedule_hide(int delay_ms) {
    hide_at_token_ = hide_token_;
    hide_at_ = now_s() + delay_ms / 1000.0;
}

void TypingView::flash(const std::wstring& message) {
    int x = pos_.x;
    int y = pos_.y;
    show(x, y);
    info_text_ = message;
    window_.invalidate();
    schedule_hide(1800);
}

void TypingView::refocus_target() {
    if (!visible || !target_ || !IsWindow(target_)) {
        return;
    }
    if (continuous) {
        if (!browser_process(target_)) {
            send_cancel_mode(target_);
        }
        bool restored = focus_element_ && set_focus(focus_element_.Get());
        if (!restored && office_typing_process(target_)) {
            auto editable = find_editable(target_);
            if (editable) {
                set_focus(editable.Get());
            }
        }
    }
    if (!window_matches(target_, GetForegroundWindow())) {
        SetForegroundWindow(target_);
    }
}

void TypingView::poll_alt(double now) {
    if (!ready_ || safe_preview_) {
        return;
    }
    bool down = worker->alt_down();
    const wchar_t* gesture = taps_.update(down, now);
    const wchar_t* exit_press = exit_press_.update(down, now);
    auto is = [](const wchar_t* value, const wchar_t* expected) {
        return value && wcscmp(value, expected) == 0;
    };
    if (continuous) {
        alt_held_ = down;
        if ((is(exit_press, L"double") || is(gesture, L"double")) &&
            trigger_enabled) {
            exit_continuous();
        } else if (is(gesture, L"tap")) {
            new_round();
        }
        return;
    }
    if (is(gesture, L"double") && trigger_enabled) {
        alt_held_ = false;
        enter_continuous();
        return;
    }
    if (down && !alt_held_) {
        alt_held_ = true;
        alt_since_ = now;
        alt_blocked_ = any_key_down(AutoSelector::kBlockKeys,
                                    std::size(AutoSelector::kBlockKeys));
        if (state != L"idle" && state != L"choosing") {
            alt_blocked_ = true;
        }
        if (trigger_enabled) {
            if (!alt_blocked_ && state == L"idle") {
                prearm_impl(false);
            }
        }
        return;
    }
    if (!down) {
        auto_pending = false;
        if (alt_held_) {
            alt_held_ = false;
            if (prearmed && !visible) {
                abort_prearm();
            } else if (state == L"capturing") {
                if (live_ready_ && !candidate_texts_.empty() &&
                    live_version_ == ink_version_) {
                    expect_ = L"keep";
                } else {
                    expect_ = L"recognize";
                }
                worker->request(L"release");
                regain_at_ = now_s() + 0.22;
            }
        }
        return;
    }
    if (auto_pending) {
        auto_pending = false;
        if (state == L"idle" || state == L"choosing") {
            alt_blocked_ = true;
            start();
        }
        return;
    }
    if (!trigger_enabled) {
        return;
    }
    if (alt_blocked_) {
        return;
    }
    if (key_down(VK_TAB) || key_down(VK_SPACE) || key_down(VK_F4)) {
        alt_blocked_ = true;
        if (prearmed) {
            abort_prearm();
        }
        return;
    }
    if (now - alt_since_ < kStartGate) {
        return;
    }
    if (prearmed && (state == L"starting" || state == L"capturing")) {
        alt_blocked_ = true;
        start();
        return;
    }
    if (state != L"idle" && state != L"choosing") {
        return;
    }
    alt_blocked_ = true;
    start();
}

HWND TypingView::foreground_target() const {
    HWND foreground = GetForegroundWindow();
    if (foreground == window_.hwnd() && target_ && IsWindow(target_)) {
        foreground = target_;
    }
    if (!foreground || foreground == window_.hwnd() ||
        IsIconic(foreground)) {
        return nullptr;
    }
    return foreground;
}

void TypingView::remember_focus() {
    if (!target_) {
        return;
    }
    auto element = focused_editable(process_id(target_));
    if (!element) {
        return;
    }
    if (web_target(target_) &&
        element_control_type(element.Get()) != kUiaEdit) {
        return;
    }
    focus_element_ = element;
}

void TypingView::drop_focus_element() {
    focus_element_.Reset();
}

void TypingView::regain_caret() {
    if (continuous || !target_ || !focus_element_) {
        return;
    }
    std::wstring ready =
        focus_ready(target_, focus_element_.Get(), web_target(target_));
    if (ready == kFocusRestored) {
        log_input(L"focus: caret restored after Alt [" +
                  describe_window(target_, true) + L"]");
    } else if (ready == kFocusLost) {
        log_input(L"focus: caret restore failed after Alt [" +
                  describe_window(target_, true) + L"]");
    }
}

std::optional<TypingView::Located> TypingView::locate_overlay(
    HWND foreground) {
    if (!foreground) {
        foreground = foreground_target();
    }
    if (!foreground) {
        return std::nullopt;
    }
    CaretPoint caret = caret_point(foreground, static_cast<int>(18 * ui_));
    RECT work = work_area_at(caret.x, caret.y);
    Located located;
    located.target = foreground;
    place_window(caret.x, caret.y, caret.height, width_, height_, work,
                 static_cast<int>(10 * ui_), static_cast<int>(4 * ui_),
                 located.x, located.y);
    return located;
}

bool TypingView::prearm_impl(bool defer_focus) {
    if (prearmed || state != L"idle") {
        return false;
    }
    HWND target = foreground_target();
    if (!target) {
        return false;
    }
    target_ = target;
    worker->set_target(target);
    worker->set_prearm_aborting(false);
    prearm_focus_pending_ = defer_focus;
    if (!defer_focus) {
        remember_focus();
    }
    ++recognition_token_;
    clear_ink();
    clear_candidates();
    last_strokes_.clear();
    live_ready_ = false;
    live_pending_ = false;
    live_version_ = -1;
    state = L"starting";
    expect_ = L"start";
    continuous = false;
    prearmed = true;
    begin_worker(true);
    return true;
}

bool TypingView::prearm() { return prearm_impl(false); }

void TypingView::abort_prearm() {
    prearmed = false;
    prearm_focus_pending_ = false;
    show_due_ = false;
    expect_ = L"cancel";
    state = L"idle";
    ++recognition_token_;
    live_pending_ = false;
    live_ready_ = false;
    if (worker) {
        worker->set_prearm_aborting(true);
        worker->request(L"release", L"\u9884\u6355\u83b7\u53d6\u6d88");
    }
    target_ = nullptr;
    if (worker) {
        worker->set_target(nullptr);
    }
}

void TypingView::begin_worker(bool start) {
    worker->set_continuous(continuous);
    worker->set_free_hold(continuous);
    worker->set_suppress(true);
    worker->request_select_off();
    if (start) {
        worker->request_start();
    }
}

void TypingView::start() {
    if (!ready_ || safe_preview_) {
        return;
    }
    HWND foreground = foreground_target();
    if (!foreground) {
        if (prearmed) {
            abort_prearm();
        }
        return;
    }
    bool keep = prearmed &&
                (state == L"starting" || state == L"capturing") &&
                target_ == foreground;
    if (prearmed && !keep) {
        abort_prearm();
    }
    target_ = foreground;
    worker->set_target(foreground);
    remember_focus();
    prearm_focus_pending_ = false;
    if (!keep) {
        ++recognition_token_;
        clear_ink();
        clear_candidates();
        last_strokes_.clear();
        live_ready_ = false;
        live_pending_ = false;
        live_version_ = -1;
        info_text_.clear();
        state = L"starting";
        expect_ = L"start";
        continuous = false;
        begin_worker(true);
    }
    prearmed = false;
    auto found = locate_overlay(foreground);
    if (!found) {
        if (state == L"starting" || state == L"capturing") {
            expect_ = L"cancel";
            worker->request(L"release");
        }
        return;
    }
    show(found->x, found->y);
    SetForegroundWindow(foreground);
}

void TypingView::cancel() {
    if (state == L"capturing") {
        expect_ = L"cancel";
        worker->request(L"release");
    } else {
        hide();
    }
}

bool TypingView::enter_continuous() {
    if (!ready_ || safe_preview_ || continuous) {
        return false;
    }
    auto found = locate_overlay();
    if (!found) {
        return false;
    }
    bool live = prearmed &&
                (state == L"starting" || state == L"capturing") &&
                target_ == found->target;
    prearmed = false;
    continuous = true;
    taps_.reset();
    exit_press_.reset();
    target_ = found->target;
    worker->set_target(target_);
    worker->cancel_alt_replay();
    if (!browser_process(target_)) {
        send_cancel_mode(target_);
    }
    if (focus_element_) {
        set_focus(focus_element_.Get());
    }
    remember_focus();
    log_input(L"enter_continuous focus ax=" + focused_name() + L" rect=" +
              (focus_element_ ? element_rect_text(focus_element_.Get())
                              : std::wstring(L"-")));
    prearm_focus_pending_ = false;
    show(found->x, found->y);
    if (!window_matches(target_, GetForegroundWindow())) {
        SetForegroundWindow(target_);
    }
    refocus_at_ = now_s() + 0.06;
    ++recognition_token_;
    clear_ink();
    clear_candidates();
    last_strokes_.clear();
    live_ready_ = false;
    live_pending_ = false;
    live_version_ = -1;
    if (live) {
        worker->set_continuous(true);
        worker->set_free_hold(true);
        worker->set_suppress(true);
        if (state == L"capturing") {
            expect_ = L"recognize";
            worker->request_select_off();
        } else {
            expect_ = L"start";
            begin_worker(false);
        }
    } else {
        state = L"starting";
        expect_ = L"start";
        begin_worker(true);
    }
    show_idle_hint();
    return true;
}

void TypingView::exit_continuous(const std::wstring& message) {
    (void)message;
    if (!continuous) {
        return;
    }
    worker->consume_alt();
    continuous = false;
    alt_held_ = false;
    taps_.reset();
    exit_press_.reset();
    worker->set_continuous(false);
    worker->set_free_hold(false);
    if (info_text_ == L"\u8fde\u5199\u4e2d") {
        info_text_.clear();
    }
    if (state == L"capturing" || state == L"starting") {
        expect_ = L"cancel";
        worker->request(L"release");
    } else if (state == L"choosing" || state == L"recognizing") {
        worker->request_select_off();
        if (visible) {
            schedule_hide(2600);
        }
    }
}

void TypingView::new_round() {
    ++recognition_token_;
    live_pending_ = false;
    live_ready_ = false;
    live_version_ = -1;
    clear_ink();
    clear_candidates();
    worker->request_select_off();
    if (state == L"capturing" || state == L"starting") {
        show_idle_hint();
    } else {
        arm_continuous();
    }
}

void TypingView::arm_continuous() {
    if (!continuous) {
        return;
    }
    auto found = locate_overlay();
    if (!found) {
        exit_continuous(L"\u8fde\u5199\u76ee\u6807\u5df2\u5173\u95ed");
        hide();
        return;
    }
    HWND old_target = target_;
    target_ = found->target;
    worker->set_target(target_);
    remember_focus();
    prearm_focus_pending_ = false;
    show(found->x, found->y);
    clear_ink();
    clear_candidates();
    last_strokes_.clear();
    live_ready_ = false;
    live_pending_ = false;
    live_version_ = -1;
    state = L"starting";
    expect_ = L"start";
    if (worker->guard_active() && old_target == target_) {
        state = L"capturing";
        expect_ = L"recognize";
        worker->set_continuous(true);
        worker->set_free_hold(true);
        worker->set_suppress(true);
        worker->request_select_off();
    } else {
        begin_worker(true);
    }
    show_idle_hint();
}

void TypingView::show_idle_hint() {
    if (!visible || !continuous || !candidate_texts_.empty() ||
        !recording_strokes_.empty() || !tracker_.active.empty()) {
        return;
    }
    info_text_ = L"\u8fde\u5199\u4e2d";
    window_.invalidate();
}

void TypingView::clear_ink() {
    items_.clear();
    ink_items_ = 0;
    halo_items_ = 0;
    trim_pending_ = false;
    tracker_.reset();
    recording_strokes_.clear();
    recording_active_.clear();
    ++stroke_version_;
    if (visible) {
        window_.invalidate();
    }
}

void TypingView::clear_candidates() {
    candidate_texts_.clear();
    candidate_hits_.clear();
    hover_ = -1;
    candidate_origin_ = 0;
    if (visible) {
        window_.invalidate();
    }
}

void TypingView::map_point(double x, double y, double& px,
                           double& py) const {
    px = ox_ + x * ink_scale_;
    py = oy_ + y * ink_scale_;
}

void TypingView::draw(const Frame& frame) {
    std::vector<StrokeSegment> segments = tracker_.update(frame);
    track_strokes(frame, segments);
    for (const StrokeSegment& segment : segments) {
        double px = 0.0;
        double py = 0.0;
        map_point(segment.x, segment.y, px, py);
        DisplayItem item;
        if (!segment.has_previous) {
            item.dot = true;
            item.x0 = px;
            item.y0 = py;
            item.x1 = px;
            item.y1 = py;
            ++ink_items_;
        } else {
            double x0 = 0.0;
            double y0 = 0.0;
            map_point(segment.previous_x, segment.previous_y, x0, y0);
            item.x0 = x0;
            item.y0 = y0;
            item.x1 = px;
            item.y1 = py;
            ++ink_items_;
            ++halo_items_;
        }
        items_.push_back(item);
    }
    if (ink_items_ > 9000 || halo_items_ > 9000) {
        trim_pending_ = true;
    }
    window_.invalidate();
}

void TypingView::track_strokes(
    const Frame& frame, const std::vector<StrokeSegment>& segments) {
    for (const StrokeSegment& segment : segments) {
        ++ink_version_;
        int cid = segment.contact;
        auto found = recording_active_.find(cid);
        if (!segment.has_previous || found == recording_active_.end()) {
            ++stroke_version_;
            RecordedStroke stroke;
            stroke.contact = cid;
            stroke.points.push_back({frame.t, segment.x, segment.y});
            recording_strokes_.push_back(std::move(stroke));
            recording_active_[cid] = recording_strokes_.size() - 1;
        } else {
            recording_strokes_[found->second].points.push_back(
                {frame.t, segment.x, segment.y});
        }
    }
    for (auto it = recording_active_.begin(); it != recording_active_.end();) {
        if (!tracker_.active.count(it->first)) {
            it = recording_active_.erase(it);
        } else {
            ++it;
        }
    }
}

TypingView::StrokeList TypingView::finished_strokes() const {
    StrokeList strokes;
    for (const RecordedStroke& stroke : recording_strokes_) {
        if (stroke.points.empty()) {
            continue;
        }
        std::vector<std::pair<double, double>> points;
        points.reserve(stroke.points.size());
        for (const RecordedPoint& point : stroke.points) {
            points.emplace_back(point.x, point.y);
        }
        strokes.push_back(std::move(points));
    }
    return strokes;
}

void TypingView::trim_ink_step(int budget) {
    if (!trim_pending_) {
        return;
    }
    int excess_ink = ink_items_ - 4000;
    if (excess_ink > 0) {
        int remove = std::min(budget, excess_ink);
        while (remove > 0 && !items_.empty()) {
            if (!items_.front().dot) {
                --halo_items_;
            }
            items_.pop_front();
            --remove;
        }
        ink_items_ = static_cast<int>(items_.size());
    }
    int excess_halo = halo_items_ - 4000;
    if (excess_halo > 0) {
        int remove = std::min(budget, excess_halo);
        while (remove > 0 && !items_.empty()) {
            if (!items_.front().dot) {
                --halo_items_;
                --remove;
            }
            items_.pop_front();
        }
        ink_items_ = static_cast<int>(items_.size());
    }
    trim_pending_ = ink_items_ > 4000 || halo_items_ > 4000;
    window_.invalidate();
}

void TypingView::recognize(const StrokeList& strokes) {
    ++recognition_token_;
    state = L"recognizing";
    expect_.clear();
    clear_candidates();
    live_ready_ = false;
    std::vector<InkStroke> ink;
    ink.reserve(strokes.size());
    for (const auto& stroke : strokes) {
        InkStroke value;
        value.points = stroke;
        ink.push_back(std::move(value));
    }
    recognize_async(std::move(ink), kMaxCandidates, recognition_token_, events);
}

bool TypingView::live_recognize() {
    StrokeList strokes = finished_strokes();
    if (strokes.empty() || live_pending_) {
        return false;
    }
    live_pending_ = true;
    live_ready_ = false;
    live_version_ = ink_version_;
    last_live_wall_ = now_s();
    ++recognition_token_;
    std::vector<InkStroke> ink;
    ink.reserve(strokes.size());
    for (const auto& stroke : strokes) {
        InkStroke value;
        value.points = stroke;
        ink.push_back(std::move(value));
    }
    recognize_async(std::move(ink), kMaxCandidates, recognition_token_, events);
    return true;
}

std::vector<std::wstring> TypingView::candidate_entries(
    const RecognitionResult& result) const {
    std::vector<std::wstring> entries;
    if (result.results.empty()) {
        return entries;
    }
    std::wstring tail;
    for (size_t index = 1; index < result.results.size(); ++index) {
        tail += result.results[index].top;
    }
    for (const auto& candidate : result.results.front().candidates) {
        std::wstring value = candidate + tail;
        if (!value.empty() &&
            std::find(entries.begin(), entries.end(), value) == entries.end()) {
            entries.push_back(value);
        }
    }
    if (static_cast<int>(entries.size()) > kCandidateLimit) {
        entries.resize(kCandidateLimit);
    }
    return entries;
}

void TypingView::show_recognition(const RecognitionResult& result, bool live) {
    std::vector<std::wstring> candidates = candidate_entries(result);
    if (live && !candidates.empty() && candidates == candidate_texts_) {
        live_ready_ = true;
        worker->request_select_on(static_cast<int>(candidates.size()));
        return;
    }
    clear_candidates();
    info_text_.clear();
    window_.invalidate();
    if (!live) {
        state = L"choosing";
        live_ready_ = false;
    }
    if (!result.error.empty()) {
        if (!live) {
            info_text_ = L"\u8bc6\u522b\u4e0d\u53ef\u7528 \u00b7 "
                         L"\u539f\u59cb\u6570\u636e\u5df2\u4fdd\u5b58";
            worker->request_select_off();
        }
        window_.invalidate();
        return;
    }
    if (candidates.empty()) {
        if (!live) {
            worker->request_select_off();
        }
        window_.invalidate();
        return;
    }
    candidate_texts_ = candidates;
    draw_candidates();
    worker->request_select_on(static_cast<int>(candidates.size()));
    if (live) {
        live_ready_ = true;
    } else {
        live_ready_ = false;
        regain_caret();
    }
}

void TypingView::draw_candidates() {
    candidate_hits_.clear();
    HDC dc = GetDC(window_.hwnd());
    int pad = static_cast<int>(2 * ui_);
    int x = static_cast<int>(2 * ui_);
    for (const auto& value : candidate_texts_) {
        int width = std::max(static_cast<int>(30 * ui_),
                             text_width(dc, value, candidate_font_) +
                                 static_cast<int>(18 * ui_));
        CandidateHit hit;
        hit.left = x;
        hit.right = x + width;
        candidate_hits_.push_back(hit);
        x = hit.right + pad;
    }
    ReleaseDC(window_.hwnd(), dc);
    window_.invalidate();
}

std::optional<int> TypingView::candidate_index(int x, int y) const {
    if (y < 0 || y > bar_h_) {
        return std::nullopt;
    }
    for (size_t index = 0; index < candidate_hits_.size(); ++index) {
        if (x >= candidate_hits_[index].left &&
            x <= candidate_hits_[index].right) {
            return static_cast<int>(index);
        }
    }
    return std::nullopt;
}

bool TypingView::send_verified(const std::wstring& text) {
    DWORD pid = process_id(target_);
    ComPtr<IUIAutomationElement> element;
    // In continuous mode the field was fixed when the round started. A
    // browser may keep AX focus on its toolbar while the real caret is
    // still in the page field, so the remembered element wins there.
    if (continuous && focus_element_ && element_process_id(focus_element_.Get()) == pid &&
        element_control_type(focus_element_.Get()) == kUiaEdit) {
        element = focus_element_;
    } else {
        element = focused_editable(pid);
        if (element && element_control_type(element.Get()) != kUiaEdit) {
            element.Reset();
        }
        if (!element) {
            element = find_edit(target_);
        }
    }
    if (element) {
        // A Chromium focus report can be stale after the overlay/foreground
        // dance; SetFocus on the real Edit syncs the DOM before injecting.
        set_focus(element.Get());
        Sleep(static_cast<DWORD>(kFocusSettle * 1000));
    }
    std::wstring before;
    bool can_read = read_element_text(element.Get(), before);
    log_input(L"choose: sending to ax=" + focused_name() + L" rect=" +
              (element ? element_rect_text(element.Get()) : L"-") + L" " +
              thread_state_text(target_));
    if (!send_unicode_text(text)) {
        log_input(L"choose: SendInput failed");
        return false;
    }
    if (!can_read || !element) {
        return true;
    }
    auto landed = [&](IUIAutomationElement* el) {
        std::wstring last;
        bool readable = false;
        for (int attempt = 0; attempt < 10; ++attempt) {
            Sleep(25);
            std::wstring value;
            if (!read_element_text(el, value)) {
                return true;
            }
            readable = true;
            last = value;
            if (value != before && value.find(text) != std::wstring::npos) {
                return true;
            }
        }
        if (readable) {
            log_input(L"choose: landed poll last[" + last + L"] want[" + text +
                      L"]");
        }
        return false;
    };
    if (landed(element.Get())) {
        return true;
    }
    RECT overlay = {};
    GetWindowRect(window_.hwnd(), &overlay);
    POINT cursor = cursor_pos();
    log_input(L"choose: verify missed [" + before + L"] ax=" +
              focused_name() + L" overlay=" + std::to_wstring(overlay.left) +
              L"," + std::to_wstring(overlay.top) + L"," +
              std::to_wstring(overlay.right) + L"," +
              std::to_wstring(overlay.bottom) + L" shown=" +
              (IsWindowVisible(window_.hwnd()) ? L"True" : L"False") +
              L" cursor=" + std::to_wstring(cursor.x) + L"," +
              std::to_wstring(cursor.y) + L" " + thread_state_text(target_));
    // A held modifier turns WM_CHAR into WM_SYSCHAR inside Chromium and the
    // text is discarded silently; never leave one behind before resending.
    std::wstring stuck = key_state_text();
    if (stuck != L"-") {
        log_input(L"choose: clearing keys " + stuck);
        clear_modifiers();
        Sleep(40);
    }
    ComPtr<IUIAutomationElement> retry = find_edit(target_);
    if (!retry) {
        log_input(L"choose: retry found no edit");
        return false;
    }
    auto point = click_point(retry.Get());
    // Chromium ignores UIA SetFocus while its accessibility layer believes
    // the element still has focus, which is exactly the stale case here;
    // only a real click puts the DOM focus back into the field.
    bool clicked = false;
    if (point) {
        // Our own topmost overlay must not swallow the click, so hide it
        // first and probe what the click will actually hit. Keep the view
        // state otherwise intact so arm_continuous/show can bring it back.
        window_.hide();
        visible = false;
        Sleep(30);
        log_input(L"choose: retry click " + std::to_wstring(point->x) + L"," +
                  std::to_wstring(point->y) + L" at[" +
                  element_at_text(*point) + L"] rect=" +
                  element_rect_text(retry.Get()));
        clicked = click_element_point(retry.Get());
        SetCursorPos(cursor.x, cursor.y);
    }
    if (clicked) {
        Sleep(static_cast<DWORD>(kFocusSettle * 1000));
        log_input(L"choose: after click ax=" + focused_name() +
                  (point ? L" at[" + element_at_text(*point) + L"]" : L"") +
                  L" " + thread_state_text(target_));
    } else if (!set_focus(retry.Get())) {
        return false;
    }
    bool retry_read = read_element_text(retry.Get(), before);
    if (!send_unicode_text(text)) {
        return false;
    }
    if (!retry_read) {
        return true;
    }
    bool ok = landed(retry.Get());
    if (!ok) {
        log_input(L"choose: retry failed [" + before + L"] ax=" +
                  focused_name() + L" " + thread_state_text(target_));
    }
    return ok;
}

void TypingView::choose(std::wstring text, const std::wstring& source) {
    HWND target = target_;
    bool was_continuous = continuous;
    log_input(L"choose \"" + text + L"\" source=" + source + L" continuous=" +
              (was_continuous ? L"True" : L"False") + L" target[" +
              describe_window(target) + L"]");
    if (was_continuous) {
        clear_ink();
        clear_candidates();
        ++recognition_token_;
        live_pending_ = false;
        live_ready_ = false;
        live_version_ = -1;
    }
    if (!target || !IsWindow(target)) {
        log_input(L"choose: target gone, copying");
        if (was_continuous) {
            exit_continuous(L"\u76ee\u6807\u7a97\u53e3\u5df2\u5173\u95ed");
        }
        hide();
        copy_text(text);
        return;
    }
    if (!window_matches(target, GetForegroundWindow())) {
        log_input(L"choose: refocus from [" +
                  describe_window(GetForegroundWindow()) + L"]");
        SetForegroundWindow(target);
        Sleep(60);
    }
    if (!window_matches(target, GetForegroundWindow())) {
        log_input(L"choose: refocus failed, copying");
        if (was_continuous) {
            exit_continuous(L"\u76ee\u6807\u8f93\u5165\u6846\u5df2\u5931\u7126");
        }
        hide();
        copy_text(text);
        return;
    }
    if (!browser_process(target)) {
        send_cancel_mode(target);
    }
    bool web = web_target(target);
    std::wstring focus = focus_ready(target, focus_element_.Get(), web);
    bool office = office_typing_process(target);
    if (office && focus != kFocusFocused && focus != kFocusRestored) {
        // A bare Alt (our single-Alt replay) parks Word/WPS focus on the
        // ribbon or the Tell-Me box; Unicode text injected from there is
        // discarded. Put the focus back into the document first.
        auto editable = find_editable(target);
        if (editable && set_focus(editable.Get())) {
            Sleep(static_cast<DWORD>(kFocusSettle * 1000));
            int type = focus_control_type();
            if (type == kUiaEdit || type == kUiaDocument) {
                focus = kFocusRestored;
            }
        }
        if (focus != kFocusRestored && !worker->guard_active()) {
            // Only when no capture is running: an injected Esc would trip
            // the LiveInput Esc-release guard otherwise.
            tap_escape();
            Sleep(60);
            int type = focus_control_type();
            if (type == kUiaEdit || type == kUiaDocument) {
                focus = kFocusRestored;
            } else if (office_chrome_type(type)) {
                focus = kFocusLost;
            }
            log_input(L"choose: office focus rescue -> " + focus +
                      L" type=" + uia_label(type));
        }
    }
    log_input(L"choose: focus " + focus);
    std::wstring before =
        describe_window(GetForegroundWindow(), true);
    bool sent = false;
    if (focus == kFocusFocused || focus == kFocusRestored ||
        focus == kFocusUnknown) {
        sent = web ? send_verified(text) : send_unicode_text(text);
    }
    log_input(L"choose: sent=" + std::wstring(sent ? L"True" : L"False") +
              L" before[" + before + L"] after[" +
              describe_window(GetForegroundWindow(), true) + L"]");
    if (was_continuous) {
        arm_continuous();
    } else {
        hide();
    }
    if (!sent) {
        copy_text(text);
    }
}

void TypingView::copy_text(const std::wstring& text) {
    if (!set_clipboard_text(window_.hwnd(), text)) {
        return;
    }
    flash(L"\u5df2\u590d\u5236\uff1a" + text +
          L"    \u6309 Ctrl+V \u7c98\u8d34");
}

void TypingView::handle_event(const Event& event) {
    switch (event.type) {
        case EventType::Ready:
            ready_ = true;
            break;
        case EventType::Quit:
            if (on_quit) {
                on_quit();
            } else {
                close();
            }
            break;
        case EventType::Started: {
            if (state != L"starting" || (!visible && !prearmed)) {
                worker->request(L"release");
                return;
            }
            session_ = std::make_unique<Session>(
                event.path, L"ime", pad_info().max_x, pad_info().max_y);
            last_path_ = session_->base_path() + L".jsonl";
            clear_ink();
            state = L"capturing";
            expect_ = L"recognize";
            worker->set_continuous(continuous);
            worker->set_free_hold(continuous);
            if (!continuous && !worker->alt_down()) {
                expect_ = L"cancel";
            }
            break;
        }
        case EventType::Frame: {
            if (prearm_focus_pending_) {
                remember_focus();
                prearm_focus_pending_ = false;
            }
            if (session_) {
                session_->write(event.frame);
                if (state == L"capturing") {
                    int version = stroke_version_;
                    draw(event.frame);
                    if (stroke_version_ != version) {
                        info_text_.clear();
                        if (prearmed && !visible) {
                            show_due_ = true;
                        }
                    }
                }
            }
            break;
        }
        case EventType::Stopped: {
            const std::wstring& reason = event.text;
            if (reason == L"\u9884\u6355\u83b7\u53d6\u6d88" &&
                (continuous || prearmed)) {
                return;
            }
            std::wstring expect = expect_;
            StrokeList stroke_points = finished_strokes();
            last_strokes_ = stroke_points;
            recording_strokes_.clear();
            recording_active_.clear();
            tracker_.clear_active();
            if (session_) {
                session_->close(reason);
                session_.reset();
            }
            bool should_run = should_recognize(reason, expect);
            bool keep = should_run && !candidate_texts_.empty() &&
                        live_ready_ && live_version_ == ink_version_ &&
                        (expect == L"keep" || expect == L"recognize");
            if (continuous &&
                (expect != L"recognize" || !should_run)) {
                continuous = false;
                worker->set_continuous(false);
                worker->set_free_hold(false);
                taps_.reset();
                exit_press_.reset();
            }
            expect_.clear();
            prearmed = false;
            prearm_focus_pending_ = false;
            show_due_ = false;
            live_pending_ = false;
            if (!visible) {
                state = L"idle";
                target_ = nullptr;
                worker->set_target(nullptr);
                if (reason != L"\u9884\u6355\u83b7\u53d6\u6d88") {
                    drop_focus_element();
                }
                return;
            }
            if (keep) {
                state = L"choosing";
                live_ready_ = false;
                info_text_.clear();
                worker->request_select_on(
                    static_cast<int>(candidate_texts_.size()));
                regain_caret();
                window_.invalidate();
            } else if (!should_run) {
                hide();
            } else if (!stroke_points.empty()) {
                recognize(stroke_points);
            } else {
                hide();
            }
            break;
        }
        case EventType::Recognized: {
            if (event.recog.token != recognition_token_) {
                return;
            }
            if (!visible) {
                live_pending_ = false;
                return;
            }
            bool live = live_pending_ && state == L"capturing";
            live_pending_ = false;
            show_recognition(event.recog, live);
            break;
        }
        case EventType::Select: {
            int value = event.value;
            if (value >= 1 &&
                value <= static_cast<int>(candidate_texts_.size()) &&
                (state == L"choosing" ||
                 (state == L"capturing" && live_ready_))) {
                if (state == L"capturing" &&
                    (!recording_active_.empty() ||
                     live_version_ != ink_version_)) {
                    // The visible candidates were recognized before the
                    // latest ink; selecting them would type the stale (often
                    // partial-stroke) text. Swallow this press and refresh.
                    log_input(L"select ignored: ink changed");
                    if (recording_active_.empty()) {
                        live_ready_ = false;
                        live_recognize();
                    }
                    break;
                }
                choose(candidate_texts_[value - 1], L"digit");
            }
            break;
        }
        case EventType::SelectBlocked:
            log_input(L"view: digits unavailable: " + event.text);
            if (visible) {
                info_text_ = L"\u8f93\u5165\u6cd5\u7ec4\u8bcd\u4e2d\uff1a"
                             L"\u6570\u5b57\u6682\u4e0d\u53ef\u9009";
                window_.invalidate();
            }
            break;
        case EventType::ExitContinuous:
            exit_continuous(event.text.empty()
                                ? L"\u53f3\u952e\u9000\u51fa\u8fde\u5199"
                                : event.text);
            break;
        case EventType::Typing:
            if (state == L"choosing") {
                hide();
            }
            break;
        case EventType::SelectFailed:
            break;
        case EventType::Notice:
        case EventType::Error:
            expect_.clear();
            if (prearmed) {
                prearmed = false;
                prearm_focus_pending_ = false;
                show_due_ = false;
                state = L"idle";
                target_ = nullptr;
                worker->set_target(nullptr);
            }
            info_text_ = event.text;
            if (event.type == EventType::Error) {
                ready_ = false;
            }
            window_.invalidate();
            if (visible) {
                schedule_hide(2200);
            }
            break;
        case EventType::Closed:
        case EventType::Toggle:
        case EventType::Wheel:
            break;
    }
}

void TypingView::tick() {
    if (closing_) {
        return;
    }
    if (worker) {
        worker->heartbeat();
    }
    for (int i = 0; i < 400; ++i) {
        Event event;
        if (!events->pop(event)) {
            break;
        }
        handle_event(event);
        if (closing_) {
            return;
        }
    }
    double now = now_s();
    poll_alt(now);
    trim_ink_step();
    if (show_due_) {
        show_due_ = false;
        if (prearmed && !visible &&
            (state == L"starting" || state == L"capturing")) {
            start();
        }
    }
    if (visible && state == L"capturing" && expect_ == L"recognize" &&
        !prearmed && !live_pending_ && !recording_strokes_.empty() &&
        ink_version_ != live_version_ &&
        now - last_live_wall_ >= kLiveRefresh) {
        live_recognize();
    }
    if (visible && !safe_preview_) {
        bool down = key_down(VK_ESCAPE);
        if (down && !esc_down_) {
            if (state == L"capturing") {
                cancel();
            } else {
                hide();
            }
        }
        esc_down_ = down;
        if ((state == L"choosing" || state == L"recognizing") && target_ &&
            IsWindow(target_) && GetForegroundWindow() != target_ &&
            GetForegroundWindow() != window_.hwnd()) {
            hide();
        }
    }
    if (refocus_at_ && now >= refocus_at_) {
        refocus_at_ = 0.0;
        refocus_target();
    }
    if (regain_at_ && now >= regain_at_) {
        regain_at_ = 0.0;
        regain_caret();
    }
    if (hide_at_ && visible && now >= hide_at_) {
        if (hide_at_token_ == hide_token_) {
            hide();
        }
        hide_at_ = 0.0;
    }
}

void TypingView::paint(HDC dc) {
    RECT client = {};
    GetClientRect(window_.hwnd(), &client);
    fill_rect(dc, client, kKey);

    for (const DisplayItem& item : items_) {
        if (item.dot) {
            fill_circle(dc, item.x0, item.y0, ink_w_, kBaseInk);
        } else {
            draw_segment(dc, item.x0, item.y0, item.x1, item.y1,
                         static_cast<int>(halo_w_ + 0.5), kHalo);
            draw_segment(dc, item.x0, item.y0, item.x1, item.y1,
                         static_cast<int>(ink_w_ + 0.5), kBaseInk);
        }
    }

    RECT bar = {0, pad_h_, width_, height_};
    round_rect(dc, bar, bar_radius_, kBarBg, kBarEdge, edge_px_);

    int close_w = close_width();
    int close_left = width_ - close_w;
    int save = SaveDC(dc);
    IntersectClipRect(dc, 0, pad_h_, close_left, height_);
    int info_x = static_cast<int>(12 * ui_);
    RECT info_rect = {info_x, pad_h_, close_left, height_};
    draw_text(dc, info_text_, info_rect, kBarMuted, info_font_,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    candidate_origin_ = static_cast<int>(12 * ui_) + static_cast<int>(4 * ui_);
    if (!info_text_.empty()) {
        candidate_origin_ += text_width(dc, info_text_, info_font_);
    }
    int cell_height = std::max(bar_h_ - 2, static_cast<int>(40 * ui_));
    int top = static_cast<int>(3 * ui_);
    int bottom = cell_height - static_cast<int>(3 * ui_);
    for (size_t index = 0; index < candidate_texts_.size(); ++index) {
        int left = 0;
        int right = 0;
        if (index < candidate_hits_.size()) {
            left = candidate_origin_ + candidate_hits_[index].left;
            right = candidate_origin_ + candidate_hits_[index].right;
        } else {
            int width = std::max(
                static_cast<int>(30 * ui_),
                text_width(dc, candidate_texts_[index], candidate_font_) +
                    static_cast<int>(18 * ui_));
            left = candidate_origin_ + static_cast<int>(2 * ui_);
            right = left + width;
        }
        RECT cell = {left, pad_h_ + top, right, pad_h_ + bottom};
        uint32_t fill = kBarBg;
        if (index == 0) {
            fill = kBarSelBg;
        } else if (static_cast<int>(index) == hover_) {
            fill = kBarHover;
        }
        round_rect(dc, cell, bar_radius_, fill, 0, 0);
        int width = cell.right - cell.left;
        int center = (cell.left + cell.right) / 2;
        int digit_height = static_cast<int>(10 * ui_);
        RECT digit = {center - width / 2, cell.top + static_cast<int>(1 * ui_),
                      center + width / 2,
                      cell.top + static_cast<int>(1 * ui_) + digit_height};
        draw_text(dc, std::to_wstring(index + 1), digit,
                  index == 0 ? kBarSelText : kBarMuted, digit_font_,
                  DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
        RECT value_rect = {cell.left + 2,
                           cell.top + static_cast<int>(12 * ui_),
                           cell.right - 2, cell.bottom};
        draw_text(dc, candidate_texts_[index], value_rect,
                  index == 0 ? kBarSelText : kBarText, candidate_font_,
                  DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    }
    RestoreDC(dc, save);

    RECT close_rect = {close_left, pad_h_, width_, height_};
    draw_text(dc, L"\u00d7", close_rect,
              close_hover_ ? kCloseRed : kCloseGrey, candidate_font_,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

int TypingView::close_width() const {
    HDC dc = GetDC(window_.hwnd());
    int width = text_width(dc, L"\u00d7", candidate_font_) +
                static_cast<int>(20 * ui_);
    ReleaseDC(window_.hwnd(), dc);
    return width;
}

void TypingView::on_mouse(UINT message, int x, int y) {
    if (!visible) {
        return;
    }
    if (message == WM_MOUSEMOVE) {
        bool close_hover = y >= pad_h_ && x >= width_ - close_width();
        int hover = -1;
        if (y >= pad_h_) {
            auto index =
                candidate_index(x - candidate_origin_, y - pad_h_);
            if (index) {
                hover = *index;
            }
        }
        if (hover != hover_ || close_hover != close_hover_) {
            hover_ = hover;
            close_hover_ = close_hover;
            window_.invalidate();
        }
        return;
    }
    if (message == WM_LBUTTONUP) {
        if (y >= pad_h_ && x >= width_ - close_width()) {
            cancel();
            return;
        }
        auto index = candidate_index(x - candidate_origin_, y - pad_h_);
        if (index && *index >= 0 &&
            *index < static_cast<int>(candidate_texts_.size())) {
            choose(candidate_texts_[*index], L"click");
        }
    }
}

void TypingView::request_release() {
    if (worker && worker->guard_active()) {
        worker->request(L"release");
    }
}

void TypingView::inherit_alt(const LiveInput& other) {
    if (worker && worker->inherit_deferred_alt(other)) {
        alt_held_ = true;
    }
}

void TypingView::on_error() {
    if (worker) {
        worker->request(L"release");
    }
    if (session_) {
        session_->close(L"\u754c\u9762\u5f02\u5e38\uff1b\u672c\u6bb5"
                        L"\u6570\u636e\u53ef\u80fd\u4e0d\u5b8c\u6574");
        session_.reset();
    }
    if (!closing_) {
        hide();
    }
}

void TypingView::close() {
    if (closing_) {
        return;
    }
    closing_ = true;
    if (worker) {
        worker->stop();
    }
    drop_focus_element();
    if (session_) {
        session_->close(L"\u6d6e\u5c42\u5173\u95ed");
        session_.reset();
    }
    window_.destroy();
}

}  // namespace tpk
