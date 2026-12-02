#pragma once

#include <deque>

#include "gesture.h"
#include "hud.h"
#include "overlay.h"
#include "session.h"
#include "tracker.h"
#include "uia.h"

namespace tpk {

class TypingView : public ViewBase {
public:
    explicit TypingView(bool safe_preview = false);
    ~TypingView() override;

    void tick() override;
    void close() override;
    void request_release() override;
    bool enter_continuous() override;
    void exit_continuous(
        const std::wstring& message = L"\u5df2\u9000\u51fa\u8fde\u5199") override;
    bool prearm() override;
    void inherit_alt(const LiveInput& other) override;
    void on_error() override;

private:
    struct Located {
        HWND target = nullptr;
        int x = 0;
        int y = 0;
    };
    struct DisplayItem {
        bool dot = false;
        double x0 = 0.0;
        double y0 = 0.0;
        double x1 = 0.0;
        double y1 = 0.0;
    };
    struct RecordedPoint {
        double t = 0.0;
        double x = 0.0;
        double y = 0.0;
    };
    struct RecordedStroke {
        int contact = 0;
        std::vector<RecordedPoint> points;
    };
    struct CandidateHit {
        int left = 0;
        int right = 0;
    };
    using StrokeList = std::vector<std::vector<std::pair<double, double>>>;

    void show(int x, int y);
    void hide();
    void schedule_hide(int delay_ms);
    void refocus_target();
    void flash(const std::wstring& message);

    void poll_alt(double now);
    HWND foreground_target() const;
    void remember_focus();
    void drop_focus_element();
    void regain_caret();
    std::optional<Located> locate_overlay(HWND foreground = nullptr);
    bool prearm_impl(bool defer_focus);
    void abort_prearm();
    void new_round();
    void arm_continuous();
    void show_idle_hint();
    void begin_worker(bool start);
    void start();
    void cancel();

    void clear_ink();
    void clear_candidates();
    void map_point(double x, double y, double& px, double& py) const;
    void draw(const Frame& frame);
    void track_strokes(const Frame& frame,
                       const std::vector<StrokeSegment>& segments);
    StrokeList finished_strokes() const;
    void trim_ink_step(int budget = 300);

    void recognize(const StrokeList& strokes);
    bool live_recognize();
    void show_recognition(const RecognitionResult& result, bool live);
    std::vector<std::wstring> candidate_entries(
        const RecognitionResult& result) const;
    void draw_candidates();
    std::optional<int> candidate_index(int x, int y) const;
    void choose(std::wstring text, const std::wstring& source);
    bool send_verified(const std::wstring& text);
    void copy_text(const std::wstring& text);

    void handle_event(const Event& event);
    void paint(HDC dc);
    void on_mouse(UINT message, int x, int y);
    int close_width() const;

    OverlayWindow window_;
    bool safe_preview_ = false;
    double ui_ = 1.0;
    int width_ = 0;
    int pad_h_ = 0;
    int bar_h_ = 0;
    int height_ = 0;
    double ink_scale_ = 1.0;
    double ox_ = 0.0;
    double oy_ = 0.0;
    double ink_w_ = 3.0;
    double halo_w_ = 5.0;
    int bar_radius_ = 8;
    int edge_px_ = 1;

    bool ready_ = false;
    bool closing_ = false;
    bool alt_held_ = false;
    bool alt_blocked_ = false;
    double alt_since_ = 0.0;
    std::wstring expect_;
    HWND target_ = nullptr;
    ComPtr<IUIAutomationElement> focus_element_;
    POINT pos_ = {0, 0};

    std::unique_ptr<Session> session_;
    std::wstring last_path_;
    StrokeTracker tracker_;
    std::vector<RecordedStroke> recording_strokes_;
    std::unordered_map<int, size_t> recording_active_;
    std::deque<DisplayItem> items_;
    int ink_items_ = 0;
    int halo_items_ = 0;
    bool trim_pending_ = false;
    StrokeList last_strokes_;

    uint64_t recognition_token_ = 0;
    std::vector<std::wstring> candidate_texts_;
    std::vector<CandidateHit> candidate_hits_;
    int candidate_origin_ = 0;
    int hover_ = -1;
    bool close_hover_ = false;

    bool esc_down_ = false;
    uint64_t hide_token_ = 0;
    double hide_at_ = 0.0;
    uint64_t hide_at_token_ = 0;
    bool show_due_ = false;
    bool prearm_focus_pending_ = false;
    double refocus_at_ = 0.0;
    double regain_at_ = 0.0;

    bool live_pending_ = false;
    bool live_ready_ = false;
    int live_version_ = -1;
    double last_live_wall_ = 0.0;
    int stroke_version_ = 0;
    int ink_version_ = 0;

    std::wstring info_text_;
    TapDetector taps_;
    DoublePress exit_press_;

    HFONT candidate_font_ = nullptr;
    HFONT digit_font_ = nullptr;
    HFONT info_font_ = nullptr;
};

}  // namespace tpk
