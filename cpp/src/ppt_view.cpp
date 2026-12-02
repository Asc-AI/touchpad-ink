#include "ppt_view.h"

#include <algorithm>
#include <cwchar>

#include "log.h"
#include "pad.h"
#include "uia.h"

namespace tpk {
namespace {

constexpr double kDefaultRegionScale = 3.0;
constexpr double kRegionAnchorX = 0.28;
constexpr double kRegionAnchorY = 0.30;
constexpr double kRegionMinScale = 1.0;
constexpr double kRegionMaxScale = 6.0;
constexpr double kSmoothAlpha = 0.72;
constexpr double kMinStep = 2.0;
constexpr double kZoomStep = 1.12;
constexpr double kZoomUiSeconds = 0.03;
constexpr double kZoomFrameSeconds = 1.0;
constexpr double kStartFrameSeconds = 0.8;
constexpr double kPinchMinMove = 3.0;
constexpr double kPinchTravel = 5.0;
constexpr double kPinchArm = 6.0;
constexpr double kPinchMaxSpan = 300.0;
constexpr double kPinchMidRatio = 0.30;
constexpr double kPinchMidSlack = 4.0;
constexpr double kMotionWindow = 0.12;
constexpr double kPrimaryTravel = 3.0;
constexpr double kStickyRadius = 24.0;
constexpr double kEdgeRatioX = 110.0 / 1332.0;
constexpr double kEdgeRatioY = 60.0 / 828.0;

RECT monitor_rect_at(int x, int y) {
    POINT point = {x, y};
    HMONITOR monitor = MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    if (monitor && GetMonitorInfoW(monitor, &info)) {
        return info.rcMonitor;
    }
    RECT rect = {0, 0, GetSystemMetrics(SM_CXSCREEN),
                 GetSystemMetrics(SM_CYSCREEN)};
    return rect;
}

std::optional<RECT> client_rect(HWND hwnd) {
    if (!hwnd) {
        return std::nullopt;
    }
    RECT rect = {};
    if (!GetClientRect(hwnd, &rect)) {
        return std::nullopt;
    }
    int width = rect.right - rect.left;
    int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) {
        return std::nullopt;
    }
    POINT point = {0, 0};
    if (!ClientToScreen(hwnd, &point)) {
        return std::nullopt;
    }
    return RECT{point.x, point.y, point.x + width, point.y + height};
}

RECT virtual_screen() {
    RECT rect = {};
    rect.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    rect.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    rect.right = rect.left + (GetSystemMetrics(SM_CXVIRTUALSCREEN)
                                  ? GetSystemMetrics(SM_CXVIRTUALSCREEN)
                                  : GetSystemMetrics(SM_CXSCREEN));
    rect.bottom = rect.top + (GetSystemMetrics(SM_CYVIRTUALSCREEN)
                                  ? GetSystemMetrics(SM_CYVIRTUALSCREEN)
                                  : GetSystemMetrics(SM_CYSCREEN));
    return rect;
}

std::pair<LONG, LONG> absolute(int px, int py, const RECT& desktop) {
    int span_x = std::max(1, static_cast<int>(desktop.right - desktop.left) - 1);
    int span_y = std::max(1, static_cast<int>(desktop.bottom - desktop.top) - 1);
    long nx = std::lround(static_cast<double>(px - desktop.left) * 65535 / span_x);
    long ny = std::lround(static_cast<double>(py - desktop.top) * 65535 / span_y);
    nx = std::clamp(nx, 0L, 65535L);
    ny = std::clamp(ny, 0L, 65535L);
    return {nx, ny};
}

void send_mouse(DWORD flags, LONG dx = 0, LONG dy = 0) {
    INPUT event = {};
    event.type = INPUT_MOUSE;
    event.mi.dx = dx;
    event.mi.dy = dy;
    event.mi.dwFlags = flags;
    SendInput(1, &event, sizeof(INPUT));
}

std::pair<double, double> pad_to_screen(const RECT& rect, double x,
                                        double y) {
    const PadInfo& pad = pad_info();
    return {rect.left + x * (rect.right - rect.left) /
                          std::max(1, pad.max_x),
            rect.top + y * (rect.bottom - rect.top) /
                         std::max(1, pad.max_y)};
}

RECT region_rect(const RECT& rect, bool has_cursor, double cx, double cy,
                 double scale, double anchor_x, double anchor_y) {
    double left = rect.left;
    double top = rect.top;
    double width = rect.right - rect.left;
    double height = rect.bottom - rect.top;
    scale = std::max(kRegionMinScale, scale);
    if (scale <= kRegionMinScale) {
        return rect;
    }
    const PadInfo& pad = pad_info();
    double rw = width / scale;
    double rh = rw * pad.max_y / std::max(1, pad.max_x);
    if (rh > height) {
        rh = height;
        rw = rh * pad.max_x / std::max(1, pad.max_y);
    }
    rw = std::min(rw, width);
    rh = std::min(rh, height);
    if (!has_cursor || cx < left || cx > left + width || cy < top ||
        cy > top + height) {
        cx = left + width / 2.0;
        cy = top + height / 2.0;
    }
    anchor_x = std::clamp(anchor_x, 0.0, 1.0);
    anchor_y = std::clamp(anchor_y, 0.0, 1.0);
    double rl = std::min(std::max(left, cx - rw * anchor_x),
                         left + width - rw);
    double rt = std::min(std::max(top, cy - rh * anchor_y),
                         top + height - rh);
    RECT out = {static_cast<LONG>(std::lround(rl)),
                static_cast<LONG>(std::lround(rt)),
                static_cast<LONG>(std::lround(rl + rw)),
                static_cast<LONG>(std::lround(rt + rh))};
    return out;
}

bool rect_equal(const RECT& a, const RECT& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right &&
           a.bottom == b.bottom;
}

double env_region_scale(double fallback) {
    DWORD size = GetEnvironmentVariableW(L"TOUCHPAD_INK_REGION", nullptr, 0);
    if (!size) {
        return fallback;
    }
    std::wstring buffer(size, L'\0');
    DWORD written =
        GetEnvironmentVariableW(L"TOUCHPAD_INK_REGION", buffer.data(), size);
    buffer.resize(written);
    while (!buffer.empty() &&
           (buffer.back() == L' ' || buffer.back() == L'\t')) {
        buffer.pop_back();
    }
    if (buffer.empty()) {
        return fallback;
    }
    wchar_t* end = nullptr;
    double value = wcstod(buffer.c_str(), &end);
    if (end == buffer.c_str() || !std::isfinite(value)) {
        return fallback;
    }
    return std::clamp(value, kRegionMinScale, kRegionMaxScale);
}

std::wstring scale_text(double scale) {
    wchar_t buffer[32];
    swprintf_s(buffer, L"%.2f", scale);
    return buffer;
}

std::wstring point_text(double x, double y) {
    wchar_t buffer[48];
    swprintf_s(buffer, L"%d,%d", static_cast<int>(std::lround(x)),
               static_cast<int>(std::lround(y)));
    return buffer;
}

std::wstring rect_text(const RECT& rect) {
    wchar_t buffer[64];
    swprintf_s(buffer, L"%d,%d,%d,%d", rect.left, rect.top, rect.right,
               rect.bottom);
    return buffer;
}

}  // namespace

PptView::PptView(const Options& options)
    : safe_preview_(options.safe_preview),
      prefix_(options.prefix),
      only_process_(options.only_process),
      label_(options.label) {
    kind = prefix_ == L"note" ? L"note" : L"ppt";
    if (kind == L"note") {
        default_region_scale_ = 1.0;
        region_from_env_ = false;
        reanchor_strokes_ = false;
    }
    region_scale_ =
        region_from_env_ ? env_region_scale(default_region_scale_)
                         : default_region_scale_;
    smooth_alpha_ = kSmoothAlpha;
    min_step_ = kMinStep;
    tracker_.grace = 0.07;
    const PadInfo& pad = pad_info();
    edge_start_x_ = kind == L"note" ? 0.0 : pad.max_x * kEdgeRatioX;
    edge_start_y_ = kind == L"note" ? 0.0 : pad.max_y * kEdgeRatioY;
    trigger_enabled = options.trigger_enabled;

    LiveInputOptions worker_options;
    worker_options.allow_capture = !safe_preview_;
    worker_options.fallback_hotkey = !safe_preview_;
    worker_options.start_hotkey = false;
    worker_options.alt_releases = false;
    worker_options.alt_stops = true;
    worker_options.alt_hold = true;
    worker = std::make_shared<LiveInput>(events, nullptr, worker_options);
    worker->start();
    alt_held_ = worker->alt_down();
    alt_blocked_ = alt_held_;
}

PptView::~PptView() { close(); }

std::pair<double, double> PptView::map(double x, double y) const {
    RECT rect = (region_.right > region_.left && region_.bottom > region_.top)
                    ? region_
                    : rect_;
    return pad_to_screen(rect, x, y);
}

std::pair<double, double> PptView::map_scale() const {
    RECT rect = (region_.right > region_.left && region_.bottom > region_.top)
                    ? region_
                    : rect_;
    const PadInfo& pad = pad_info();
    return {static_cast<double>(rect.right - rect.left) /
                std::max(1, pad.max_x),
            static_cast<double>(rect.bottom - rect.top) /
                std::max(1, pad.max_y)};
}

std::pair<double, double> PptView::clamp_point(
    std::pair<double, double> point) const {
    RECT rect = (region_.right > region_.left && region_.bottom > region_.top)
                    ? region_
                    : rect_;
    int width = rect.right - rect.left;
    int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) {
        return point;
    }
    point.first =
        std::min(std::max(point.first, static_cast<double>(rect.left)),
                 static_cast<double>(rect.right - 1));
    point.second =
        std::min(std::max(point.second, static_cast<double>(rect.top)),
                 static_cast<double>(rect.bottom - 1));
    return point;
}

void PptView::reset_pen() {
    smooth_valid_ = false;
    pen_xy_valid_ = false;
    pen_pad_valid_ = false;
}

std::pair<double, double> PptView::smooth(
    const std::pair<double, double>& point) {
    if (!smooth_valid_) {
        smooth_valid_ = true;
        smooth_x_ = point.first;
        smooth_y_ = point.second;
        return point;
    }
    smooth_x_ += (point.first - smooth_x_) * smooth_alpha_;
    smooth_y_ += (point.second - smooth_y_) * smooth_alpha_;
    return {smooth_x_, smooth_y_};
}

void PptView::press(const std::pair<double, double>& point) {
    smooth_valid_ = true;
    smooth_x_ = point.first;
    smooth_y_ = point.second;
    auto scale = map_scale();
    stroke_scale_x_ = scale.first;
    stroke_scale_y_ = scale.second;
    if (reanchor_strokes_) {
        // 会话内固定映射：第一笔把触控板起点校准到笔尖（会话锚点/光标），
        // 之后触控板坐标按同一仿射直接换算成屏幕坐标。同一手位永远落在
        // 同一墨位，抬手、换手、来回挪手都不会带动墨迹。
        if (!affine_valid_) {
            affine_valid_ = true;
            affine_x_ = pen_anchor_x_;
            affine_y_ = pen_anchor_y_;
            affine_pad_x_ = point.first;
            affine_pad_y_ = point.second;
        }
        std::pair<double, double> start = clamp_point(
            {affine_x_ + (point.first - affine_pad_x_) * stroke_scale_x_,
             affine_y_ + (point.second - affine_pad_y_) * stroke_scale_y_});
        pen_xy_valid_ = true;
        pen_xy_x_ = start.first;
        pen_xy_y_ = start.second;
    } else {
        auto mapped = map(point.first, point.second);
        pen_xy_valid_ = true;
        pen_xy_x_ = mapped.first;
        pen_xy_y_ = mapped.second;
    }
    pen_pad_valid_ = true;
    pen_pad_x_ = point.first;
    pen_pad_y_ = point.second;
    int px = static_cast<int>(std::lround(pen_xy_x_));
    int py = static_cast<int>(std::lround(pen_xy_y_));
    move_to(px, py);
    last_px_valid_ = true;
    last_px_x_ = px;
    last_px_y_ = py;
    send_mouse(MOUSEEVENTF_LEFTDOWN);
    pressed_ = true;
}

void PptView::move(const std::pair<double, double>& point, bool exact) {
    if (!pen_xy_valid_) {
        auto mapped = map(point.first, point.second);
        pen_xy_valid_ = true;
        pen_xy_x_ = mapped.first;
        pen_xy_y_ = mapped.second;
        pen_pad_valid_ = true;
        pen_pad_x_ = point.first;
        pen_pad_y_ = point.second;
        auto scale = map_scale();
        stroke_scale_x_ = scale.first;
        stroke_scale_y_ = scale.second;
    }
    std::pair<double, double> pad = exact ? point : smooth(point);
    if (exact) {
        smooth_valid_ = true;
        smooth_x_ = point.first;
        smooth_y_ = point.second;
    }
    if (reanchor_strokes_ && affine_valid_) {
        // 同 press()：绝对换算、不累积增量，并限制在区域框内。
        auto clamped = clamp_point(
            {affine_x_ + (pad.first - affine_pad_x_) * stroke_scale_x_,
             affine_y_ + (pad.second - affine_pad_y_) * stroke_scale_y_});
        pen_xy_x_ = clamped.first;
        pen_xy_y_ = clamped.second;
    } else {
        double dx = pad.first - pen_pad_x_;
        double dy = pad.second - pen_pad_y_;
        if (dx != 0.0 || dy != 0.0) {
            pen_pad_x_ = pad.first;
            pen_pad_y_ = pad.second;
            pen_xy_x_ += dx * stroke_scale_x_;
            pen_xy_y_ += dy * stroke_scale_y_;
        }
    }
    int px = static_cast<int>(std::lround(pen_xy_x_));
    int py = static_cast<int>(std::lround(pen_xy_y_));
    if (last_px_valid_ && last_px_x_ == px && last_px_y_ == py) {
        return;
    }
    if (!exact && last_px_valid_) {
        double sx = px - last_px_x_;
        double sy = py - last_px_y_;
        if (sx * sx + sy * sy < min_step_ * min_step_) {
            return;
        }
    }
    last_px_valid_ = true;
    last_px_x_ = px;
    last_px_y_ = py;
    move_to(px, py);
}

void PptView::move_to(int px, int py) {
    RECT desktop = {virtual_x_, virtual_y_,
                    virtual_x_ + virtual_w_, virtual_y_ + virtual_h_};
    auto point = absolute(px, py, desktop);
    send_mouse(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE |
                   MOUSEEVENTF_VIRTUALDESK,
               point.first, point.second);
}

void PptView::release_stroke() {
    if (pressed_ && last_point_valid_) {
        move({last_point_x_, last_point_y_}, true);
    }
    if (pressed_) {
        send_mouse(MOUSEEVENTF_LEFTUP);
        pressed_ = false;
        if (reanchor_strokes_ && pen_xy_valid_) {
            pen_anchor_valid_ = true;
            pen_anchor_x_ = pen_xy_x_;
            pen_anchor_y_ = pen_xy_y_;
        }
    }
    last_point_valid_ = false;
    reset_pen();
}

void PptView::inject(const Frame& frame) {
    track_motion(frame);
    if (pinch(frame, tips(frame))) {
        return;
    }
    if (moving_) {
        return;
    }
    std::vector<StrokeSegment> segments = tracker_.update(frame);
    if (active_id_ && !tracker_.active.count(*active_id_)) {
        release_stroke();
        active_id_.reset();
    }
    auto segment = pick_segment(segments);
    if (!segment) {
        return;
    }
    int cid = segment->contact;
    if (!active_id_) {
        active_id_ = cid;
        press({segment->x, segment->y});
        last_move_t_ = frame.t - 0.02;
    } else if (!segment->has_previous) {
        release_stroke();
        press({segment->x, segment->y});
        last_move_t_ = frame.t - 0.02;
    } else if (frame.t - last_move_t_ < 0.008) {
        // Keep every 125 Hz pad report; the host ink queue stays short
        // enough and the pen follows the hand without visible lag.
    } else {
        last_move_t_ = frame.t;
        move({segment->x, segment->y});
    }
    last_point_valid_ = true;
    last_point_x_ = segment->x;
    last_point_y_ = segment->y;
}

void PptView::track_motion(const Frame& frame) {
    const PadInfo& pad = pad_info();
    double now = frame.t;
    std::unordered_set<int> live;
    for (const Contact& contact : frame.contacts) {
        if (!contact.tip || !contact.confidence) {
            continue;
        }
        if (!(0 <= contact.x && contact.x <= pad.max_x && 0 <= contact.y &&
              contact.y <= pad.max_y)) {
            continue;
        }
        int cid = contact.id;
        live.insert(cid);
        if (!contact_origin_.count(cid)) {
            contact_origin_[cid] = {contact.x, contact.y};
        }
        auto found = motion_.find(cid);
        if (found == motion_.end() || now - found->second.t > kMotionWindow) {
            motion_[cid] = {now, static_cast<double>(contact.x),
                            static_cast<double>(contact.y)};
        }
    }
    for (auto it = motion_.begin(); it != motion_.end();) {
        it = live.count(it->first) ? std::next(it) : motion_.erase(it);
    }
    for (auto it = contact_origin_.begin(); it != contact_origin_.end();) {
        it = live.count(it->first) ? std::next(it)
                                   : contact_origin_.erase(it);
    }
    for (auto it = edge_ignored_.begin(); it != edge_ignored_.end();) {
        it = live.count(*it) ? std::next(it) : edge_ignored_.erase(it);
    }
}

double PptView::travel(int cid, double x, double y) const {
    auto found = motion_.find(cid);
    if (found == motion_.end()) {
        return 0.0;
    }
    return std::hypot(x - found->second.x, y - found->second.y);
}

bool PptView::start_allowed(int cid,
                            const std::pair<double, double>& point) const {
    if (edge_start_x_ <= 0.0 && edge_start_y_ <= 0.0) {
        return true;
    }
    const PadInfo& pad = pad_info();
    std::pair<double, double> origin = point;
    auto found = contact_origin_.find(cid);
    if (found != contact_origin_.end()) {
        origin = found->second;
    }
    return edge_start_x_ <= origin.first &&
           origin.first <= pad.max_x - edge_start_x_ &&
           edge_start_y_ <= origin.second &&
           origin.second <= pad.max_y - edge_start_y_;
}

void PptView::notice_edge_down(
    int cid, const std::pair<double, double>& point) {
    if (edge_ignored_.count(cid)) {
        return;
    }
    edge_ignored_.insert(cid);
    std::pair<double, double> origin = point;
    auto found = contact_origin_.find(cid);
    if (found != contact_origin_.end()) {
        origin = found->second;
    }
    wchar_t buffer[160];
    swprintf_s(buffer, L" edge pen-down ignored at (%d, %d)",
               static_cast<int>(std::lround(origin.first)),
               static_cast<int>(std::lround(origin.second)));
    log_console(label_ + L":" + buffer);
}

std::optional<StrokeSegment> PptView::pick_segment(
    const std::vector<StrokeSegment>& segments) {
    if (active_id_) {
        for (const StrokeSegment& segment : segments) {
            if (segment.contact == *active_id_) {
                return segment;
            }
        }
    }
    std::vector<StrokeSegment> allowed;
    for (const StrokeSegment& segment : segments) {
        if (start_allowed(segment.contact, {segment.x, segment.y})) {
            allowed.push_back(segment);
        } else {
            notice_edge_down(segment.contact, {segment.x, segment.y});
        }
    }
    if (allowed.empty()) {
        return std::nullopt;
    }
    if (allowed.size() == 1) {
        const StrokeSegment& segment = allowed[0];
        if (segment.has_previous &&
            travel(segment.contact, segment.x, segment.y) < kPrimaryTravel) {
            return std::nullopt;
        }
        return segment;
    }
    std::sort(allowed.begin(), allowed.end(),
              [this](const StrokeSegment& a, const StrokeSegment& b) {
                  return travel(a.contact, a.x, a.y) >
                         travel(b.contact, b.x, b.y);
              });
    const StrokeSegment& best = allowed[0];
    const StrokeSegment& other = allowed[1];
    double best_travel = travel(best.contact, best.x, best.y);
    if (best_travel >= kPrimaryTravel &&
        best_travel >= travel(other.contact, other.x, other.y) + 1.0) {
        return best;
    }
    std::vector<StrokeSegment> fresh;
    for (const StrokeSegment& segment : allowed) {
        if (!segment.has_previous) {
            fresh.push_back(segment);
        }
    }
    if (fresh.size() == 1) {
        return fresh[0];
    }
    return std::nullopt;
}

void PptView::expire_if_stale() {
    if (!pressed_) {
        return;
    }
    if (now_s() - last_frame_wall_ <= 0.08) {
        return;
    }
    release_stroke();
    active_id_.reset();
    tracker_.active.clear();
}

void PptView::clear_annotation() {
    release_stroke();
    active_id_.reset();
    if (state == L"capturing") {
        expect_ = L"cancel";
        worker->request(L"release");
    }
}

void PptView::poll_alt(double now) {
    if (!ready_ || safe_preview_) {
        return;
    }
    bool down = worker->alt_down();
    const wchar_t* gesture = taps_.update(down, now);
    const wchar_t* exit_press = exit_press_.update(down, now);
    if (continuous) {
        poll_continuous(gesture, down, exit_press);
        return;
    }
    if (gesture && std::wcscmp(gesture, L"double") == 0 && trigger_enabled &&
        state == L"idle") {
        alt_held_ = false;
        enter_continuous();
        return;
    }
    if (state != L"idle") {
        alt_held_ = down;
        auto_pending = false;
        return;
    }
    if (!down) {
        alt_held_ = false;
        alt_blocked_ = false;
        auto_pending = false;
        return;
    }
    if (!alt_held_) {
        alt_held_ = true;
        alt_since_ = now;
        alt_blocked_ = any_key_down(AutoSelector::kBlockKeys,
                                    std::size(AutoSelector::kBlockKeys));
        if (trigger_enabled && !alt_blocked_) {
            preview_region();
            show_status(L"\u51c6\u5907\u5199\u5b57");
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
    if (alt_blocked_) {
        return;
    }
    if (key_down(VK_TAB) || key_down(VK_SPACE) || key_down(VK_F4)) {
        alt_blocked_ = true;
        return;
    }
    if (now - alt_since_ < kStartGate) {
        return;
    }
    alt_blocked_ = true;
    start();
}

void PptView::poll_continuous(const wchar_t* gesture, bool down,
                              const wchar_t* exit_press) {
    if (exit_press && std::wcscmp(exit_press, L"double") == 0 &&
        trigger_enabled) {
        exit_continuous(L"\u5df2\u9000\u51fa\u8fde\u5199");
        return;
    }
    if (gesture && std::wcscmp(gesture, L"double") == 0 &&
        trigger_enabled) {
        exit_continuous(L"\u5df2\u9000\u51fa\u8fde\u5199");
        return;
    }
    // 连写期间区域保持静止：只有双击 Alt 退出。点按/按住 Alt 都会
    // 被手掌或习惯性余压误触发，而注入的鼠标移动又把光标带到笔尖，
    // 框就会看起来"跟着笔走"。挪框不再提供连写内手势。
    if (down) {
        return;
    }
    if (moving_) {
        end_move();
    }
}

bool PptView::prepare_target(bool keep_anchor) {
    HWND foreground = GetForegroundWindow();
    if (!foreground || IsIconic(foreground)) {
        return false;
    }
    HWND target = resolve_uwp(foreground);
    if (!only_process_.empty() && !process_matches(target, only_process_)) {
        log_console(label_ + L": foreground is not " + only_process_ +
                    L"; not capturing");
        return false;
    }
    std::optional<RECT> rect = client_rect(target);
    POINT cursor = cursor_pos();
    double ax = cursor.x;
    double ay = cursor.y;
    if (!rect) {
        rect = monitor_rect_at(cursor.x, cursor.y);
    }
    // 区域框粘性锚定：指针还停在上一笔墨迹末端（写字后注入把光标留在
    // 笔尖）→ 视为继续写，沿用上次的锚点；指针明显移开（>24px）→ 视为
    // 用户刻意指了新位置，按光标重锚。锚点记录它所属的窗口句柄/矩形——
    // 不能用 target_ 判断，会话结束（Stopped）会把 target_ 清空。
    bool near_tip = pen_anchor_valid_ &&
                    std::abs(cursor.x - pen_anchor_x_) <= kStickyRadius &&
                    std::abs(cursor.y - pen_anchor_y_) <= kStickyRadius;
    bool kept = keep_anchor && anchor_valid_ && anchor_target_ == target &&
                rect_equal(anchor_rect_, *rect) && near_tip;
    if (kept) {
        ax = anchor_x_;
        ay = anchor_y_;
    }
    log_console(label_ + L": prepare " + (kept ? L"keep " : L"cursor ") +
                point_text(ax, ay));
    target_ = target;
    worker->set_target(target);
    rect_ = *rect;
    anchor_valid_ = true;
    anchor_x_ = ax;
    anchor_y_ = ay;
    anchor_region(L"prepare");
    if (!kept) {
        pen_anchor_valid_ = true;
        pen_anchor_x_ = ax;
        pen_anchor_y_ = ay;
    }
    return true;
}

void PptView::anchor_region(const wchar_t* reason) {
    RECT previous = region_;
    region_ = region_rect(rect_, anchor_valid_, anchor_x_, anchor_y_,
                          region_scale_, kRegionAnchorX, kRegionAnchorY);
    region_target_ = target_;
    region_used_ = rect_;
    anchor_target_ = target_;
    anchor_rect_ = rect_;
    if (reason && previous.right > previous.left &&
        !rect_equal(previous, region_)) {
        log_console(label_ + L": region " + rect_text(previous) + L" -> " +
                    rect_text(region_) + L" (" + reason + L")");
    }
}

void PptView::anchor_at_pointer() {
    release_stroke();
    active_id_.reset();
    tracker_.active.clear();
    reset_pen();
    POINT point = cursor_pos();
    anchor_valid_ = true;
    anchor_x_ = point.x;
    anchor_y_ = point.y;
    anchor_region(L"pointer");
    pen_anchor_valid_ = true;
    pen_anchor_x_ = point.x;
    pen_anchor_y_ = point.y;
    flash_region();
}

void PptView::start() {
    if (!ready_ || safe_preview_ || state != L"idle") {
        return;
    }
    if (!prepare_target(true)) {
        return;
    }
    bool keep_flash = frame_deadline_ > now_s();
    continuous = false;
    begin_capture(false, keep_flash);
    flash_region(!keep_flash);
}

void PptView::preview_region() {
    if (kind != L"ppt" || continuous || safe_preview_ ||
        state != L"idle") {
        return;
    }
    if (!prepare_target(true)) {
        return;
    }
    flash_region();
}

void PptView::begin_capture(bool continuous_mode, bool keep_flash) {
    RECT desktop = virtual_screen();
    virtual_x_ = desktop.left;
    virtual_y_ = desktop.top;
    virtual_w_ = desktop.right - desktop.left;
    virtual_h_ = desktop.bottom - desktop.top;
    tracker_ = StrokeTracker();
    tracker_.grace = 0.07;
    active_id_.reset();
    pressed_ = false;
    last_px_valid_ = false;
    last_point_valid_ = false;
    affine_valid_ = false;
    reset_pen();
    last_move_t_ = -1.0;
    last_frame_wall_ = 0.0;
    moving_ = false;
    zooming_ = false;
    zoom_hold_ = false;
    pinch_pair_.reset();
    pinch_origin_valid_ = false;
    zoom_mid_valid_ = false;
    motion_.clear();
    contact_origin_.clear();
    edge_ignored_.clear();
    if (!keep_flash) {
        frame_deadline_ = 0.0;
        hide_frame();
    }
    worker->set_continuous(continuous_mode);
    worker->set_free_hold(continuous_mode);
    worker->set_suppress(true);
    state = L"starting";
    expect_ = L"start";
    worker->request_start();
}

bool PptView::enter_continuous() {
    if (!ready_ || safe_preview_) {
        return false;
    }
    if (continuous && (state == L"starting" || state == L"capturing")) {
        return true;
    }
    if (state != L"idle") {
        return false;
    }
    if (!prepare_target(true)) {
        return false;
    }
    continuous = true;
    taps_.reset();
    exit_press_.reset();
    begin_capture(true, false);
    flash_region();
    return true;
}

void PptView::exit_continuous(const std::wstring& message) {
    bool was = continuous;
    continuous = false;
    moving_ = false;
    zooming_ = false;
    zoom_hold_ = false;
    pinch_pair_.reset();
    pinch_origin_valid_ = false;
    zoom_mid_valid_ = false;
    worker->set_continuous(false);
    worker->set_free_hold(false);
    worker->set_suppress(true);
    hide_frame();
    taps_.reset();
    exit_press_.reset();
    if (state == L"capturing" || state == L"starting") {
        expect_ = L"cancel";
        worker->request(L"release");
    }
    if (was) {
        show_status(message.empty() ? L"\u5df2\u9000\u51fa\u8fde\u5199"
                                    : message,
                    {}, 1.4);
    }
}

void PptView::begin_move() {
    moving_ = true;
    zoom_hold_ = false;
    release_stroke();
    active_id_.reset();
    tracker_.active.clear();
    reset_pen();
    last_point_valid_ = false;
    zooming_ = false;
    pinch_pair_.reset();
    pinch_origin_valid_ = false;
    zoom_mid_valid_ = false;
    worker->set_suppress(false);
    move_shown_valid_ = false;
    follow_move();
}

void PptView::follow_move() {
    if (!moving_ || zooming_) {
        return;
    }
    POINT point = cursor_pos();
    if (frame_shown_ && move_shown_valid_ && point.x == move_shown_x_ &&
        point.y == move_shown_y_) {
        return;
    }
    move_shown_valid_ = true;
    move_shown_x_ = point.x;
    move_shown_y_ = point.y;
    anchor_valid_ = true;
    anchor_x_ = point.x;
    anchor_y_ = point.y;
    anchor_region(L"follow");
    frame_rects_.clear();
    frame_deadline_ = 0.0;
    status_lines_ = status_text(L"\u79fb\u52a8\u533a\u57df",
                                {L"\u677e\u5f00 Alt \u5efa\u65b0\u57df"});
    show_frame();
}

void PptView::end_move() {
    if (!moving_) {
        return;
    }
    moving_ = false;
    zoom_hold_ = false;
    move_shown_valid_ = false;
    worker->set_suppress(true);
    anchor_at_pointer();
    tracker_ = StrokeTracker();
    tracker_.grace = 0.07;
    show_status(L"\u8fde\u5199\u4e2d",
                {L"\u5df2\u6309\u6307\u9488\u91cd\u5efa"});
}

bool PptView::set_scale(double scale, bool live) {
    scale = std::clamp(scale, kRegionMinScale, kRegionMaxScale);
    if (std::abs(scale - region_scale_) < 0.01) {
        return false;
    }
    region_scale_ = scale;
    if (rect_.right > rect_.left && rect_.bottom > rect_.top) {
        anchor_region(L"zoom");
        frame_rects_.clear();
        if (live) {
            double now = now_s();
            if (now - zoom_show_at_ < kZoomUiSeconds) {
                return true;
            }
            zoom_show_at_ = now;
        }
        if (zooming_) {
            status_lines_ = status_text(L"\u533a\u57df\u7f29\u653e");
        }
        show_frame();
    }
    return true;
}

void PptView::zoom_wheel(int delta) {
    if (!delta || moving_) {
        return;
    }
    double factor = delta > 0 ? 1.0 / kZoomStep : kZoomStep;
    set_scale(region_scale_ * factor, false);
    show_status(L"\u533a\u57df\u7f29\u653e");
    frame_deadline_ = now_s() + kZoomFrameSeconds;
    log_console(label_ + L": region scale " + scale_text(region_scale_) +
                L" ->");
}

std::vector<const Contact*> PptView::tips(const Frame& frame) const {
    const PadInfo& pad = pad_info();
    std::vector<const Contact*> result;
    for (const Contact& contact : frame.contacts) {
        if (contact.tip && contact.confidence && 0 <= contact.x &&
            contact.x <= pad.max_x && 0 <= contact.y &&
            contact.y <= pad.max_y) {
            result.push_back(&contact);
        }
    }
    return result;
}

void PptView::end_zoom() {
    zooming_ = false;
    pinch_pair_.reset();
    pinch_origin_valid_ = false;
    zoom_mid_valid_ = false;
    hide_frame();
    if (zoom_hold_) {
        zoom_hold_ = false;
        if (moving_) {
            worker->set_suppress(false);
            move_shown_valid_ = false;
            show_status(L"\u79fb\u52a8\u533a\u57df",
                        {L"\u677e\u5f00 Alt \u5efa\u65b0\u57df"});
        }
    }
}

bool PptView::pinch(const Frame& /*frame*/,
                    const std::vector<const Contact*>& tips) {
    if (tips.size() < 2) {
        if (zooming_) {
            end_zoom();
            tracker_.active.clear();
            active_id_.reset();
            reset_pen();
            return true;
        }
        pinch_pair_.reset();
        pinch_origin_valid_ = false;
        return false;
    }
    const Contact& a = *tips[0];
    const Contact& b = *tips[1];
    std::pair<int, int> pair = {a.id, b.id};
    if (pair.first > pair.second) {
        std::swap(pair.first, pair.second);
    }
    if (!pinch_pair_ || *pinch_pair_ != pair) {
        if (zooming_) {
            end_zoom();
        }
        pinch_pair_ = pair;
        pinch_origin_valid_ = false;
    }
    double span = std::hypot(static_cast<double>(b.x - a.x),
                             static_cast<double>(b.y - a.y));
    double mid_x = (a.x + b.x) / 2.0;
    double mid_y = (a.y + b.y) / 2.0;
    if (!zooming_) {
        double travelled = std::min(travel(a.id, a.x, a.y),
                                    travel(b.id, b.x, b.y));
        if (travelled < kPinchTravel || span > kPinchMaxSpan) {
            pinch_origin_valid_ = false;
            return false;
        }
        if (!pinch_origin_valid_) {
            pinch_origin_valid_ = true;
            pinch_mid_x_ = mid_x;
            pinch_mid_y_ = mid_y;
            pinch_span_ = span;
            return false;
        }
        double old_mid_x = pinch_mid_x_;
        double old_mid_y = pinch_mid_y_;
        double old_span = pinch_span_;
        double change = std::abs(span - old_span);
        double drift = std::hypot(mid_x - old_mid_x, mid_y - old_mid_y);
        if (change < kPinchArm) {
            return false;
        }
        if (drift > kPinchMidRatio * change + kPinchMidSlack ||
            travelled < 0.4 * change) {
            pinch_origin_valid_ = false;
            return false;
        }
        zooming_ = true;
        zoom_prev_ = span;
        zoom_mid_valid_ = true;
        zoom_mid_x_ = mid_x;
        zoom_mid_y_ = mid_y;
        if (moving_) {
            zoom_hold_ = true;
            worker->set_suppress(true);
        }
        release_stroke();
        active_id_.reset();
        tracker_.active.clear();
        reset_pen();
        show_status(L"\u533a\u57df\u7f29\u653e");
        zoom_show_at_ = now_s();
        log_console(label_ + L": pinch zoom at scale " +
                    scale_text(region_scale_));
        return true;
    }
    if (span < 8.0) {
        return true;
    }
    if (zoom_prev_ >= 8.0 &&
        std::abs(span - zoom_prev_) >= kPinchMinMove) {
        double drift = std::hypot(mid_x - zoom_mid_x_, mid_y - zoom_mid_y_);
        double change = std::abs(span - zoom_prev_);
        if (drift > kPinchMidRatio * change + 2 * kPinchMidSlack) {
            end_zoom();
            tracker_.active.clear();
            active_id_.reset();
            reset_pen();
            return true;
        }
        set_scale(region_scale_ * zoom_prev_ / span, true);
        zoom_prev_ = span;
        zoom_mid_x_ = mid_x;
        zoom_mid_y_ = mid_y;
    }
    return true;
}

void PptView::show_frame() {
    if (!frame_) {
        frame_ = std::make_unique<RegionFrame>();
    }
    std::vector<std::wstring> status = status_lines_;
    if (status.empty()) {
        auto state_info = frame_state();
        status = status_text(state_info.first, state_info.second);
    }
    frame_->show(region_, status, frame_rects_);
    frame_shown_ = true;
}

void PptView::hide_frame() {
    status_lines_.clear();
    frame_rects_.clear();
    frame_shown_ = false;
    if (frame_) {
        frame_->hide();
    }
}

void PptView::flash_region(bool restart) {
    if (kind != L"ppt" || rect_.right <= rect_.left ||
        rect_.bottom <= rect_.top) {
        return;
    }
    double now = now_s();
    frame_rects_.clear();
    show_frame();
    if (restart || now >= frame_deadline_) {
        frame_deadline_ = now + kStartFrameSeconds;
    }
}

std::vector<std::wstring> PptView::status_text(
    const std::wstring& state_name,
    const std::vector<std::wstring>& extra) const {
    std::wstring title = kind == L"note" ? L"Note \u58a8\u8ff9"
                                         : L"PPT \u58a8\u8ff9";
    wchar_t buffer[128];
    swprintf_s(buffer, L"\u533a\u57df %d\u00d7%d \u00b7 \u7cbe\u5ea6 %.1f\u00d7",
               region_.right - region_.left, region_.bottom - region_.top,
               region_scale_);
    std::vector<std::wstring> lines;
    lines.push_back(title + L" \u00b7 " + state_name);
    lines.push_back(buffer);
    lines.push_back(
        continuous
            ? L"\u76f4\u63a5\u5199 \u00b7 "
              L"\u53cc\u6309\u9000\u51fa"
            : L"\u53cc\u6309 Alt \u8fde\u5199 \u00b7 \u634f\u5408/\u6eda\u8f6e"
              L"\u7f29\u653e");
    for (const std::wstring& line : extra) {
        lines.push_back(line);
    }
    return lines;
}

std::pair<std::wstring, std::vector<std::wstring>> PptView::frame_state()
    const {
    if (moving_) {
        return {L"\u79fb\u52a8\u533a\u57df",
                {L"\u677e\u5f00 Alt \u5efa\u65b0\u57df"}};
    }
    if (zooming_) {
        return {L"\u533a\u57df\u7f29\u653e", {}};
    }
    if (state == L"capturing") {
        return {continuous ? L"\u8fde\u5199\u4e2d"
                           : L"\u77ed\u65f6\u6279\u6ce8",
                {}};
    }
    return {L"\u51c6\u5907\u5199\u5b57", {}};
}

void PptView::show_status(const std::wstring& state_name,
                          const std::vector<std::wstring>& extra,
                          double seconds) {
    std::wstring title = kind == L"note" ? L"Note \u58a8\u8ff9"
                                         : L"PPT \u58a8\u8ff9";
    std::vector<std::wstring> lines = status_text(state_name, extra);
    if (kind == L"ppt") {
        status_lines_ = lines;
        double now = now_s();
        if (frame_deadline_ < now) {
            frame_deadline_ = now + seconds;
        }
        show_frame();
        return;
    }
    if (!hud_) {
        hud_ = std::make_unique<StatusHud>();
    }
    std::vector<std::wstring> shown;
    shown.push_back(L"\u72b6\u6001\uff1a" + state_name);
    for (size_t i = 1; i < lines.size(); ++i) {
        shown.push_back(lines[i]);
    }
    hud_->show(title, shown, seconds);
}

void PptView::cancel() {
    release_stroke();
    active_id_.reset();
    if (state == L"capturing") {
        expect_ = L"cancel";
        worker->request(L"release");
    }
}

void PptView::handle_event(const Event& event) {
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
            if (state != L"starting") {
                worker->request(L"release");
                return;
            }
            session_ = std::make_unique<Session>(
                event.path, prefix_, pad_info().max_x, pad_info().max_y);
            last_path_ = session_->base_path() + L".jsonl";
            state = L"capturing";
            expect_ = L"cancel";
            continuous = worker->continuous();
            if (target_ && IsWindow(target_)) {
                PostMessageW(target_, WM_CANCELMODE, 0, 0);
            }
            if (!continuous && !worker->alt_down()) {
                worker->request(L"release");
                return;
            }
            if (continuous) {
                show_status(L"\u8fde\u5199\u4e2d");
            } else {
                show_status(L"\u77ed\u65f6\u6279\u6ce8");
            }
            break;
        case EventType::Frame:
            last_frame_wall_ = now_s();
            if (state == L"capturing") {
                inject(event.frame);
            }
            if (session_) {
                session_->write(event.frame);
            }
            break;
        case EventType::Wheel:
            if (state == L"capturing") {
                zoom_wheel(event.value);
            }
            break;
        case EventType::ExitContinuous:
            if (continuous) {
                exit_continuous(
                    event.text.empty()
                        ? L"\u53f3\u952e\u9000\u51fa\u8fde\u5199"
                        : event.text);
            }
            break;
        case EventType::Stopped:
            release_stroke();
            active_id_.reset();
            moving_ = false;
            zooming_ = false;
            zoom_hold_ = false;
            pinch_pair_.reset();
            pinch_origin_valid_ = false;
            zoom_mid_valid_ = false;
            motion_.clear();
            contact_origin_.clear();
            edge_ignored_.clear();
            hide_frame();
            worker->set_suppress(true);
            if (continuous) {
                continuous = false;
                worker->set_continuous(false);
                worker->set_free_hold(false);
                taps_.reset();
                exit_press_.reset();
            }
            if (target_ && IsWindow(target_)) {
                PostMessageW(target_, WM_CANCELMODE, 0, 0);
            }
            if (session_) {
                session_->close(event.text);
                session_.reset();
            }
            state = L"idle";
            expect_.clear();
            target_ = nullptr;
            worker->set_target(nullptr);
            break;
        case EventType::Notice:
        case EventType::Error:
            log_console(label_ + L": " + event.text);
            if (event.type == EventType::Error) {
                ready_ = false;
            }
            release_stroke();
            active_id_.reset();
            hide_frame();
            if (state == L"starting") {
                state = L"idle";
                continuous = false;
                worker->set_continuous(false);
                worker->set_free_hold(false);
            } else if (event.type == EventType::Error) {
                clear_annotation();
            }
            break;
        default:
            break;
    }
}

void PptView::tick() {
    if (closing_) {
        return;
    }
    if (worker) {
        worker->heartbeat();
    }
    try {
        for (int i = 0; i < 400; ++i) {
            Event event;
            if (!events->pop(event)) {
                break;
            }
            handle_event(event);
        }
        double now = now_s();
        poll_alt(now);
        if (moving_ && !zooming_) {
            follow_move();
        }
        if (frame_deadline_ != 0.0 && !moving_ && !zooming_ &&
            now > frame_deadline_) {
            frame_deadline_ = 0.0;
            hide_frame();
        }
        if (state == L"capturing") {
            expire_if_stale();
            bool down = key_down(VK_ESCAPE);
            if (down && !esc_down_) {
                cancel();
            }
            esc_down_ = down;
        }
    } catch (...) {
        on_error();
    }
}

void PptView::on_error() {
    release_stroke();
    if (!closing_) {
        cancel();
    }
}

void PptView::request_release() {
    if (worker && worker->guard_active()) {
        worker->request(L"release");
    }
}

void PptView::inherit_alt(const LiveInput& other) {
    if (worker && worker->inherit_deferred_alt(other)) {
        alt_held_ = true;
    }
}

void PptView::close() {
    if (closing_) {
        return;
    }
    closing_ = true;
    release_stroke();
    if (worker) {
        worker->stop();
    }
    if (hud_) {
        hud_->close();
    }
    if (frame_) {
        frame_->close();
    }
    if (session_) {
        session_->close(label_ + L" \u5173\u95ed");
    }
}

}  // namespace tpk
