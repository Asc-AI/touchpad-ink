#pragma once

#include "hud.h"
#include "overlay.h"
#include "session.h"
#include "tracker.h"

namespace tpk {

class DrawView : public ViewBase {
public:
    explicit DrawView(bool safe_preview = false);
    ~DrawView() override;

    void tick() override;
    void close() override;
    void request_release() override;
    void clear_annotation() override;
    void inherit_alt(const LiveInput& other) override;
    void on_error() override;

private:
    void poll_alt(double now);
    void start();
    void cancel();
    void show(const RECT& rect);
    void hide();
    void clear_ink();
    void draw(const Frame& frame);
    void show_status(const std::wstring& state);
    void handle_event(const Event& event);
    void paint(HDC dc);
    void map_point(double x, double y, double& px, double& py) const;

    struct InkPoint {
        double x = 0.0;
        double y = 0.0;
    };
    struct InkStroke {
        int contact = 0;
        std::vector<InkPoint> points;
    };

    OverlayWindow window_;
    bool safe_preview_ = false;
    double ui_ = 1.0;
    double ink_w_ = 4.0;
    double halo_w_ = 6.0;
    bool ready_ = false;
    bool closing_ = false;
    bool alt_held_ = false;
    bool alt_blocked_ = false;
    double alt_since_ = 0.0;
    bool esc_down_ = false;
    std::wstring expect_;
    HWND target_ = nullptr;
    RECT rect_ = {0, 0, 0, 0};
    std::unique_ptr<Session> session_;
    std::wstring last_path_;
    StrokeTracker tracker_;
    std::vector<InkStroke> strokes_;
    std::unordered_map<int, size_t> active_stroke_;
    std::unique_ptr<StatusHud> hud_;
};

}  // namespace tpk
