#pragma once

#include "gesture.h"
#include "hud.h"
#include "overlay.h"
#include "session.h"
#include "tracker.h"

namespace tpk {

class PptView : public ViewBase {
public:
    struct Options {
        bool safe_preview = false;
        bool trigger_enabled = true;
        std::wstring prefix = L"ppt";
        std::wstring only_process;
        std::wstring label = L"ppt ink";
    };

    explicit PptView(const Options& options = {});
    ~PptView() override;

    void tick() override;
    void close() override;
    void request_release() override;
    bool enter_continuous() override;
    void exit_continuous(
        const std::wstring& message = L"\u5df2\u9000\u51fa\u8fde\u5199") override;
    void preview_region() override;
    void clear_annotation() override;
    void inherit_alt(const LiveInput& other) override;
    void on_error() override;

    const std::wstring& last_path() const { return last_path_; }
    bool self_check_failed() const { return self_check_failed_; }

private:
    void handle_event(const Event& event);
    void poll_alt(double now);
    void poll_continuous(const wchar_t* gesture, bool down,
                         const wchar_t* exit_press);
    bool prepare_target(bool keep_anchor);
    void anchor_region(const wchar_t* reason = nullptr);
    void anchor_at_pointer();
    void start();
    void begin_capture(bool continuous_mode, bool keep_flash);
    void begin_move();
    void end_move();
    void follow_move();
    bool set_scale(double scale, bool live);
    void zoom_wheel(int delta);
    void end_zoom();
    std::vector<const Contact*> tips(const Frame& frame) const;
    bool pinch(const Frame& frame, const std::vector<const Contact*>& tips);
    void show_frame();
    void hide_frame();
    void flash_region(bool restart = true);
    std::vector<std::wstring> status_text(
        const std::wstring& state,
        const std::vector<std::wstring>& extra = {}) const;
    std::pair<std::wstring, std::vector<std::wstring>> frame_state() const;
    void show_status(const std::wstring& state,
                     const std::vector<std::wstring>& extra = {},
                     double seconds = 1.8);
    void cancel();
    void inject(const Frame& frame);
    void track_motion(const Frame& frame);
    double travel(int cid, double x, double y) const;
    bool start_allowed(int cid, const std::pair<double, double>& point) const;
    void notice_edge_down(int cid,
                          const std::pair<double, double>& point);
    std::optional<StrokeSegment> pick_segment(
        const std::vector<StrokeSegment>& segments);
    void expire_if_stale();
    void press(const std::pair<double, double>& point);
    void move(const std::pair<double, double>& point, bool exact = false);
    void move_to(int px, int py);
    void release_stroke();
    void reset_pen();
    std::pair<double, double> smooth(const std::pair<double, double>& point);
    std::pair<double, double> map(double x, double y) const;
    std::pair<double, double> map_scale() const;
    std::pair<double, double> clamp_point(
        std::pair<double, double> point) const;

    struct Motion {
        double t = 0.0;
        double x = 0.0;
        double y = 0.0;
    };

    bool safe_preview_ = false;
    std::wstring prefix_;
    std::wstring only_process_;
    std::wstring label_;
    bool reanchor_strokes_ = true;
    double default_region_scale_ = 3.0;
    bool region_from_env_ = true;

    bool ready_ = false;
    bool closing_ = false;
    bool alt_held_ = false;
    bool alt_blocked_ = false;
    double alt_since_ = 0.0;
    bool esc_down_ = false;
    std::wstring expect_;
    HWND target_ = nullptr;
    RECT rect_ = {0, 0, 0, 0};
    RECT region_ = {0, 0, 0, 0};
    HWND region_target_ = nullptr;
    RECT region_used_ = {0, 0, 0, 0};
    bool anchor_valid_ = false;
    double anchor_x_ = 0.0;
    double anchor_y_ = 0.0;
    HWND anchor_target_ = nullptr;
    RECT anchor_rect_ = {0, 0, 0, 0};
    bool moving_ = false;
    bool move_shown_valid_ = false;
    int move_shown_x_ = 0;
    int move_shown_y_ = 0;
    bool zooming_ = false;
    bool zoom_hold_ = false;
    double zoom_prev_ = 0.0;
    std::optional<std::pair<int, int>> pinch_pair_;
    bool pinch_origin_valid_ = false;
    double pinch_mid_x_ = 0.0;
    double pinch_mid_y_ = 0.0;
    double pinch_span_ = 0.0;
    bool zoom_mid_valid_ = false;
    double zoom_mid_x_ = 0.0;
    double zoom_mid_y_ = 0.0;
    double zoom_show_at_ = 0.0;
    std::unordered_map<int, Motion> motion_;
    std::unordered_map<int, std::pair<double, double>> contact_origin_;
    std::unordered_set<int> edge_ignored_;
    double edge_start_x_ = 0.0;
    double edge_start_y_ = 0.0;
    double frame_deadline_ = 0.0;
    TapDetector taps_;
    DoublePress exit_press_;
    std::unique_ptr<StatusHud> hud_;
    std::unique_ptr<RegionFrame> frame_;
    bool frame_shown_ = false;
    std::vector<RECT> frame_rects_;
    std::vector<std::wstring> status_lines_;
    double region_scale_ = 3.0;
    double smooth_alpha_ = 0.55;
    double min_step_ = 2.0;
    bool smooth_valid_ = false;
    double smooth_x_ = 0.0;
    double smooth_y_ = 0.0;
    bool pen_xy_valid_ = false;
    double pen_xy_x_ = 0.0;
    double pen_xy_y_ = 0.0;
    bool pen_pad_valid_ = false;
    double pen_pad_x_ = 0.0;
    double pen_pad_y_ = 0.0;
    bool affine_valid_ = false;
    double affine_x_ = 0.0;
    double affine_y_ = 0.0;
    double affine_pad_x_ = 0.0;
    double affine_pad_y_ = 0.0;
    bool pen_anchor_valid_ = false;
    double pen_anchor_x_ = 0.0;
    double pen_anchor_y_ = 0.0;
    double stroke_scale_x_ = 1.0;
    double stroke_scale_y_ = 1.0;
    int virtual_x_ = 0;
    int virtual_y_ = 0;
    int virtual_w_ = 0;
    int virtual_h_ = 0;
    std::unique_ptr<Session> session_;
    std::wstring last_path_;
    StrokeTracker tracker_;
    std::optional<int> active_id_;
    bool pressed_ = false;
    bool last_px_valid_ = false;
    int last_px_x_ = 0;
    int last_px_y_ = 0;
    bool last_point_valid_ = false;
    double last_point_x_ = 0.0;
    double last_point_y_ = 0.0;
    double last_move_t_ = -1.0;
    double last_frame_wall_ = 0.0;
    bool self_check_failed_ = false;
};

}  // namespace tpk
