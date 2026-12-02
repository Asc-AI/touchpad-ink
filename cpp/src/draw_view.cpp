#include "draw_view.h"

#include "gfx.h"
#include "gesture.h"
#include "log.h"
#include "pad.h"

namespace tpk {
namespace {

constexpr uint32_t kBaseInk = 0x1E3350;
constexpr uint32_t kHalo = 0xFFFFFF;
constexpr uint32_t kKey = 0xFF00FF;
constexpr double kDrawGate = 0.15;

RECT monitor_rect_at(int x, int y) {
    POINT point = {x, y};
    HMONITOR monitor = MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    if (monitor && GetMonitorInfoW(monitor, &info)) {
        RECT rect = info.rcMonitor;
        return rect;
    }
    RECT rect = {0, 0, GetSystemMetrics(SM_CXSCREEN),
                 GetSystemMetrics(SM_CYSCREEN)};
    return rect;
}

}  // namespace

DrawView::DrawView(bool safe_preview) : safe_preview_(safe_preview) {
    kind = L"draw";
    ui_ = ui_scale();
    ink_w_ = std::max(4.0, 4.5 * ui_);
    halo_w_ = ink_w_ + 2.0 * ui_;
    window_.create(kAppTitle,
                   kWsExToolWindow | kWsExNoActivate | kWsExLayered |
                       kWsExTransparent);
    window_.set_color_key(kKey);
    window_.set_click_through(true);
    window_.set_paint([this](HDC dc) { paint(dc); });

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

DrawView::~DrawView() { close(); }

void DrawView::show(const RECT& rect) {
    rect_ = rect;
    clear_ink();
    window_.place(rect.left, rect.top, rect.right - rect.left,
                  rect.bottom - rect.top);
    window_.show_no_activate();
    visible = true;
    window_.invalidate();
}

void DrawView::hide() {
    window_.hide();
    visible = false;
}

void DrawView::clear_ink() {
    strokes_.clear();
    active_stroke_.clear();
    tracker_.reset();
    if (visible) {
        window_.invalidate();
    }
}

void DrawView::clear_annotation() {
    if (state == L"capturing") {
        expect_ = L"cancel";
        worker->request(L"release");
    }
    clear_ink();
    hide();
    state = L"idle";
    expect_.clear();
    target_ = nullptr;
    worker->set_target(nullptr);
}

void DrawView::map_point(double x, double y, double& px,
                         double& py) const {
    const PadInfo& pad = pad_info();
    px = x * (rect_.right - rect_.left) / std::max(1, pad.max_x);
    py = y * (rect_.bottom - rect_.top) / std::max(1, pad.max_y);
}

void DrawView::poll_alt(double now) {
    if (!ready_ || safe_preview_) {
        return;
    }
    bool down = worker->alt_down();
    if (down && !alt_held_) {
        alt_held_ = true;
        alt_since_ = now;
        alt_blocked_ = any_key_down(AutoSelector::kBlockKeys,
                                    std::size(AutoSelector::kBlockKeys));
        if (state != L"idle") {
            alt_blocked_ = true;
        }
        show_status(L"\u51c6\u5907\u5199\u5b57");
        return;
    }
    if (!down) {
        auto_pending = false;
        if (alt_held_) {
            alt_held_ = false;
            if (state == L"capturing") {
                expect_ = L"cancel";
                worker->request(L"release");
            }
        }
        return;
    }
    if (auto_pending) {
        auto_pending = false;
        if (state == L"idle") {
            alt_blocked_ = true;
            start();
        }
        return;
    }
    if (!trigger_enabled) {
        return;
    }
    if (alt_blocked_ || now - alt_since_ < kDrawGate) {
        return;
    }
    if (state != L"idle") {
        return;
    }
    if (key_down(VK_TAB) || key_down(VK_SPACE) || key_down(VK_F4)) {
        alt_blocked_ = true;
        return;
    }
    alt_blocked_ = true;
    start();
}

void DrawView::start() {
    if (!ready_ || safe_preview_) {
        return;
    }
    HWND foreground = GetForegroundWindow();
    if (!foreground || foreground == window_.hwnd() ||
        IsIconic(foreground)) {
        return;
    }
    POINT cursor = cursor_pos();
    RECT rect = monitor_rect_at(cursor.x, cursor.y);
    target_ = foreground;
    worker->set_target(foreground);
    show(rect);
    SetForegroundWindow(foreground);
    state = L"starting";
    expect_ = L"start";
    worker->request_start();
}

void DrawView::cancel() {
    if (state == L"capturing") {
        expect_ = L"cancel";
        worker->request(L"release");
    } else {
        clear_annotation();
    }
}

void DrawView::draw(const Frame& frame) {
    std::vector<StrokeSegment> segments = tracker_.update(frame);
    for (const StrokeSegment& segment : segments) {
        double px = 0.0;
        double py = 0.0;
        map_point(segment.x, segment.y, px, py);
        int cid = segment.contact;
        auto found = active_stroke_.find(cid);
        if (!segment.has_previous || found == active_stroke_.end()) {
            InkStroke stroke;
            stroke.contact = cid;
            stroke.points.push_back({px, py});
            strokes_.push_back(std::move(stroke));
            active_stroke_[cid] = strokes_.size() - 1;
        } else {
            strokes_[found->second].points.push_back({px, py});
        }
    }
    for (auto it = active_stroke_.begin(); it != active_stroke_.end();) {
        if (!tracker_.active.count(it->first)) {
            it = active_stroke_.erase(it);
        } else {
            ++it;
        }
    }
    window_.invalidate();
}

void DrawView::show_status(const std::wstring& state_text) {
    if (!hud_) {
        hud_ = std::make_unique<StatusHud>();
    }
    hud_->show(L"\u5168\u57df\u753b\u56fe",
               {L"\u72b6\u6001\uff1a" + state_text,
                L"\u6309\u4f4f Alt \u5199 \u00b7 \u677e\u5f00\u4fdd\u7559",
                L"Esc \u6e05\u9664 \u00b7 Ctrl+F8 \u9000\u51fa"},
               1.8);
}

void DrawView::handle_event(const Event& event) {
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
        case EventType::Started:
            if (!visible || state != L"starting") {
                worker->request(L"release");
                return;
            }
            session_ = std::make_unique<Session>(
                event.path, L"draw", pad_info().max_x, pad_info().max_y);
            last_path_ = session_->base_path() + L".jsonl";
            clear_ink();
            state = L"capturing";
            expect_ = L"cancel";
            if (!worker->alt_down()) {
                worker->request(L"release");
            }
            break;
        case EventType::Frame:
            if (session_) {
                session_->write(event.frame);
                if (state == L"capturing") {
                    draw(event.frame);
                }
            }
            break;
        case EventType::Stopped: {
            tracker_.clear_active();
            if (session_) {
                session_->close(event.text);
                session_.reset();
            }
            state = L"idle";
            expect_.clear();
            HWND target = target_;
            target_ = nullptr;
            worker->set_target(nullptr);
            if (target && IsWindow(target)) {
                send_cancel_mode(target);
            }
            if (event.text.find(L"Esc") != std::wstring::npos) {
                clear_ink();
                hide();
            } else if (strokes_.empty()) {
                hide();
            }
            break;
        }
        case EventType::Notice:
        case EventType::Error:
            log_console(L"draw mode: " + event.text);
            if (event.type == EventType::Error) {
                ready_ = false;
            }
            if (state == L"starting") {
                state = L"idle";
                if (strokes_.empty()) {
                    hide();
                }
            } else if (event.type == EventType::Error) {
                clear_annotation();
            }
            break;
        default:
            break;
    }
}

void DrawView::tick() {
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
    poll_alt(now_s());
    if (hud_) {
        hud_->tick();
    }
    if (visible && !safe_preview_ && key_down(VK_ESCAPE) && !esc_down_) {
        cancel();
    }
    esc_down_ = key_down(VK_ESCAPE);
}

void DrawView::paint(HDC dc) {
    RECT client = {};
    GetClientRect(window_.hwnd(), &client);
    fill_rect(dc, client, kKey);
    int halo_px = static_cast<int>(halo_w_ + 0.5);
    int ink_px = static_cast<int>(ink_w_ + 0.5);
    for (const InkStroke& stroke : strokes_) {
        if (stroke.points.empty()) {
            continue;
        }
        if (stroke.points.size() == 1) {
            fill_circle(dc, stroke.points[0].x, stroke.points[0].y, halo_w_,
                        kHalo);
            fill_circle(dc, stroke.points[0].x, stroke.points[0].y, ink_w_,
                        kBaseInk);
            continue;
        }
        for (size_t index = 1; index < stroke.points.size(); ++index) {
            draw_segment(dc, stroke.points[index - 1].x,
                         stroke.points[index - 1].y, stroke.points[index].x,
                         stroke.points[index].y, halo_px, kHalo);
        }
        for (size_t index = 1; index < stroke.points.size(); ++index) {
            draw_segment(dc, stroke.points[index - 1].x,
                         stroke.points[index - 1].y, stroke.points[index].x,
                         stroke.points[index].y, ink_px, kBaseInk);
        }
    }
}

void DrawView::request_release() {
    if (worker && worker->guard_active()) {
        worker->request(L"release");
    }
}

void DrawView::inherit_alt(const LiveInput& other) {
    if (worker && worker->inherit_deferred_alt(other)) {
        alt_held_ = true;
    }
}

void DrawView::on_error() { clear_annotation(); }

void DrawView::close() {
    if (closing_) {
        return;
    }
    closing_ = true;
    if (worker) {
        worker->stop();
    }
    if (hud_) {
        hud_->close();
        hud_.reset();
    }
    if (session_) {
        session_->close(L"\u753b\u56fe\u5c42\u5173\u95ed");
        session_.reset();
    }
    window_.destroy();
}

}  // namespace tpk
