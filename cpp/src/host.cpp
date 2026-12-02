#include "host.h"

#include <algorithm>

#include "autostart.h"
#include "draw_view.h"
#include "log.h"
#include "ppt_view.h"
#include "typing_view.h"
#include "uia.h"

namespace tpk {
namespace {

constexpr UINT kTickTimer = 1;
constexpr UINT kSelfCheckTimer = 2;
constexpr UINT kQuitMessage = WM_APP + 30;
constexpr UINT kCommandMessage = WM_APP + 31;
constexpr wchar_t kHostClass[] = L"TouchpadHost";

bool valid_mode(const std::wstring& mode) {
    return mode == L"auto" || mode == L"typing" || mode == L"draw" ||
           mode == L"ppt" || mode == L"note";
}

bool free_state(const std::wstring& state) {
    return state == L"idle" || state == L"choosing";
}

}  // namespace

Host::Host(bool safe_preview, bool with_tray) : safe_preview_(safe_preview) {
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &Host::window_proc;
    wc.hInstance = instance;
    wc.lpszClassName = kHostClass;
    RegisterClassExW(&wc);
    hwnd_ = CreateWindowExW(0, kHostClass, L"TouchpadHost", 0, 0, 0, 1, 1,
                            HWND_MESSAGE, nullptr, instance, this);
    if (hwnd_) {
        SetTimer(hwnd_, kTickTimer, 8, nullptr);
    }
    if (!safe_preview && with_tray) {
        tray_ = std::make_unique<TrayIcon>(
            [this](const std::wstring& name, const std::wstring& arg) {
                post_command(name, arg);
            });
        tray_->start();
    }
    switch_mode(L"auto");
    if (tray_) {
        tray_->set_mode(mode_);
    }
}

Host::~Host() {
    finish_quit();
    if (hwnd_) {
        UnregisterClassW(kHostClass, GetModuleHandleW(nullptr));
    }
}

LRESULT CALLBACK Host::window_proc(HWND hwnd, UINT message, WPARAM wparam,
                                   LPARAM lparam) {
    Host* self = nullptr;
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        self = static_cast<Host*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<Host*>(
            GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->handle_message(hwnd, message, wparam, lparam);
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT Host::handle_message(HWND hwnd, UINT message, WPARAM wparam,
                             LPARAM lparam) {
    switch (message) {
        case WM_TIMER:
            if (wparam == kTickTimer) {
                tick();
            } else if (wparam == kSelfCheckTimer) {
                self_check_tick();
            }
            return 0;
        case kCommandMessage:
            process_commands();
            return 0;
        case kQuitMessage:
            finish_quit();
            PostQuitMessage(0);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

void Host::start_self_check() {
    if (!hwnd_) {
        return;
    }
    self_check_running_ = true;
    self_check_step_ = 0;
    self_check_ok_ = true;
    SetTimer(hwnd_, kSelfCheckTimer, 500, nullptr);
}

void Host::self_check_tick() {
    bool ok = true;
    std::wstring step;
    switch (self_check_step_) {
        case 0:
            ok = mode_ == L"auto" && view_ && view_kind_ == L"typing" &&
                 !view_->trigger_enabled;
            step = L"auto";
            switch_mode(L"typing");
            break;
        case 1:
            ok = mode_ == L"typing" && view_ &&
                 view_kind_ == L"typing" && view_->trigger_enabled;
            step = L"typing";
            switch_mode(L"draw");
            break;
        case 2:
            ok = mode_ == L"draw" && view_ && view_kind_ == L"draw";
            step = L"draw";
            switch_mode(L"ppt");
            break;
        case 3:
            ok = mode_ == L"ppt" && view_ && view_kind_ == L"ppt";
            step = L"ppt";
            switch_mode(L"note");
            break;
        case 4:
            ok = mode_ == L"note" && view_ && view_kind_ == L"note";
            step = L"note";
            switch_mode(L"auto");
            break;
        default:
            ok = mode_ == L"auto" && view_ && view_kind_ == L"typing" &&
                 !view_->trigger_enabled;
            step = L"auto-return";
            self_check_ok_ = self_check_ok_ && ok;
            log_auto(std::wstring(L"host self-check: modes ok=") +
                     (self_check_ok_ ? L"True" : L"False"));
            KillTimer(hwnd_, kSelfCheckTimer);
            self_check_running_ = false;
            quit();
            return;
    }
    if (!ok) {
        log_auto(L"host self-check step failed: " + step + L" mode=" + mode_ +
                 L" view=" + view_kind_);
    }
    self_check_ok_ = self_check_ok_ && ok;
    ++self_check_step_;
}

void Host::post_command(const std::wstring& name, const std::wstring& arg) {
    {
        std::lock_guard<std::mutex> lock(command_mutex_);
        commands_.push_back({name, arg});
    }
    if (hwnd_) {
        PostMessageW(hwnd_, kCommandMessage, 0, 0);
    }
}

int Host::run() {
    MSG message = {};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    finish_quit();
    return self_check_ok_ ? 0 : 1;
}

void Host::quit() {
    if (closing_) {
        return;
    }
    closing_ = true;
    if (hwnd_) {
        PostMessageW(hwnd_, kQuitMessage, 0, 0);
    } else {
        finish_quit();
    }
}

void Host::finish_quit() {
    closing_ = true;
    close_view();
    if (tray_) {
        tray_->stop();
        tray_.reset();
    }
    if (hwnd_) {
        KillTimer(hwnd_, kTickTimer);
        KillTimer(hwnd_, kSelfCheckTimer);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void Host::process_commands() {
    std::deque<std::pair<std::wstring, std::wstring>> pending;
    {
        std::lock_guard<std::mutex> lock(command_mutex_);
        pending.swap(commands_);
    }
    for (const auto& command : pending) {
        handle_command(command.first, command.second);
    }
}

void Host::handle_command(const std::wstring& name,
                          const std::wstring& arg) {
    if (name == L"mode") {
        switch_mode(arg);
    } else if (name == L"startup") {
        toggle_startup();
    } else if (name == L"clear") {
        clear();
    } else if (name == L"quit") {
        quit();
    }
}

void Host::switch_mode(const std::wstring& mode) {
    if (closing_ || !valid_mode(mode)) {
        return;
    }
    if (mode == mode_ && (mode == L"auto" || view_)) {
        return;
    }
    mode_ = mode;
    selector_.reset();
    taps_.reset();
    exit_press_.reset();
    log_auto(L"mode -> " + mode);
    if (mode == L"auto") {
        if (!view_ || view_kind_ != L"typing") {
            open_view(L"typing", false);
        } else {
            view_->trigger_enabled = false;
        }
    } else {
        open_view(mode, true);
    }
    if (tray_) {
        tray_->set_mode(mode);
    }
}

ViewBase* Host::open_view(const std::wstring& kind, bool trigger_enabled) {
    std::shared_ptr<LiveInput> old_worker = view_ ? view_->worker : nullptr;
    close_view();
    std::unique_ptr<ViewBase> view;
    if (kind == L"typing") {
        view = std::make_unique<TypingView>(safe_preview_);
    } else if (kind == L"draw") {
        view = std::make_unique<DrawView>(safe_preview_);
    } else if (kind == L"ppt") {
        PptView::Options options;
        options.safe_preview = safe_preview_;
        options.prefix = L"ppt";
        options.label = L"ppt ink";
        view = std::make_unique<PptView>(options);
    } else if (kind == L"note") {
        PptView::Options options;
        options.safe_preview = safe_preview_;
        options.prefix = L"note";
        options.label = L"note ink";
        options.only_process = L"onenote";
        view = std::make_unique<PptView>(options);
    } else {
        return nullptr;
    }
    view->trigger_enabled = trigger_enabled;
    view->on_quit = [this]() { quit(); };
    if (view->worker && old_worker) {
        view->inherit_alt(*old_worker);
    }
    view_kind_ = kind;
    view_ = std::move(view);
    return view_.get();
}

void Host::close_view() {
    std::unique_ptr<ViewBase> view = std::move(view_);
    view_kind_.clear();
    if (view) {
        view->close();
    }
}

void Host::tick() {
    if (closing_) {
        return;
    }
    process_commands();
    if (mode_ == L"auto" && !safe_preview_) {
        auto_press(now_s());
    }
    if (view_) {
        view_->tick();
    }
}

void Host::auto_press(double now) {
    std::shared_ptr<LiveInput> worker = view_ ? view_->worker : nullptr;
    bool down = worker ? worker->alt_down() : key_down(VK_MENU);
    bool blocked = any_key_down(AutoSelector::kBlockKeys,
                                std::size(AutoSelector::kBlockKeys));
    const wchar_t* gesture = taps_.update(down, now);
    const wchar_t* exit_press = exit_press_.update(down, now);
    bool down_edge = down && !alt_was_down_;
    bool up_edge = alt_was_down_ && !down;
    alt_was_down_ = down;
    if (down_edge) {
        log_auto(L"alt down (mode=" + mode_ +
                 L" blocked=" + (blocked ? L"True" : L"False") + L")");
    } else if (up_edge) {
        log_auto(L"alt up");
    }
    ViewBase* view = view_.get();
    if (view && view->continuous) {
        if ((exit_press && std::wcscmp(exit_press, L"double") == 0) ||
            (gesture && std::wcscmp(gesture, L"double") == 0)) {
            if (!blocked) {
                log_auto(L"double alt: leave continuous");
                view->exit_continuous();
                taps_.reset();
                exit_press_.reset();
            }
        }
        return;
    }
    if (exit_press && std::wcscmp(exit_press, L"double") == 0 && !blocked) {
        bool entered = auto_continuous();
        if (entered) {
            taps_.reset();
            exit_press_.reset();
        }
        return;
    }
    view = view_.get();
    std::wstring view_state = view ? view->state : L"idle";
    bool hidden_prearm = (view_state == L"starting" ||
                          view_state == L"capturing") &&
                         view && view->prearmed && !view->visible;
    if (gesture && std::wcscmp(gesture, L"double") == 0 && !blocked &&
        (free_state(view_state) || hidden_prearm)) {
        bool entered = auto_continuous();
        if (entered) {
            taps_.reset();
            exit_press_.reset();
        }
        return;
    }
    if (down_edge) {
        down_kind_.clear();
        down_fg_ = nullptr;
        if (!blocked) {
            preview_press();
            prearm_typing();
        }
    }
    if (!selector_.poll(now, down, blocked)) {
        return;
    }
    log_auto(L"alt gate fired");
    view = view_.get();
    if (view && !free_state(view->state)) {
        log_auto(L"live view busy: " + view->state);
        return;
    }
    HWND foreground = GetForegroundWindow();
    std::wstring kind;
    if (down_fg_ && foreground == down_fg_ && !down_kind_.empty()) {
        kind = down_kind_;
    } else {
        kind = foreground_kind();
    }
    if (kind.empty()) {
        log_auto(L"no view for the current foreground");
        return;
    }
    if (!view || view_kind_ != kind) {
        view = open_view(kind, false);
    }
    if (!view) {
        log_auto(L"could not create the " + kind + L" view");
        return;
    }
    view->auto_pending = true;
    log_auto(L"handed the press to " + kind);
}

void Host::preview_press() {
    ViewBase* view = view_.get();
    if (view && view->continuous) {
        return;
    }
    if (view && !free_state(view->state)) {
        return;
    }
    HWND foreground = GetForegroundWindow();
    std::wstring kind = foreground_kind(nullptr, true);
    down_fg_ = foreground;
    down_kind_ = kind;
    if (kind != L"ppt") {
        return;
    }
    if (!view || view_kind_ != L"ppt") {
        view = open_view(L"ppt", false);
    }
    if (!view) {
        return;
    }
    view->preview_region();
    log_auto(L"preview ppt region");
}

void Host::prearm_typing() {
    if (safe_preview_ || down_kind_ != L"typing") {
        return;
    }
    ViewBase* view = view_.get();
    if (!view || view_kind_ != L"typing") {
        view = open_view(L"typing", false);
    }
    if (view) {
        view->prearm();
    }
}

bool Host::auto_continuous() {
    HWND foreground = GetForegroundWindow();
    std::wstring kind;
    if (down_fg_ && down_fg_ == foreground && !down_kind_.empty()) {
        kind = down_kind_;
    } else {
        kind = foreground_kind();
    }
    if (kind.empty() || kind == L"draw") {
        log_auto(L"double alt: no continuous view for " +
                 (kind.empty() ? std::wstring(L"-") : kind));
        return false;
    }
    ViewBase* view = view_.get();
    if (!view || view_kind_ != kind) {
        view = open_view(kind, false);
    }
    if (!view || !view->enter_continuous()) {
        log_auto(L"double alt: could not enter continuous " + kind);
        return false;
    }
    log_auto(L"double alt: continuous " + kind);
    return true;
}

void Host::clear() {
    if (view_kind_ == L"draw" && view_) {
        view_->clear_annotation();
    }
}

void Host::toggle_startup() {
    std::optional<bool> state = startup_toggle();
    std::wstring message;
    if (!state) {
        message = L"startup: could not update the Run key";
    } else {
        message = *state ? L"startup -> on" : L"startup -> off";
    }
    log_auto(message);
}

}  // namespace tpk
