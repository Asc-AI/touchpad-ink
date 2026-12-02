#pragma once

#include "common.h"
#include "overlay.h"

namespace tpk {

class StatusHud {
public:
    StatusHud();
    ~StatusHud();

    StatusHud(const StatusHud&) = delete;
    StatusHud& operator=(const StatusHud&) = delete;

    void show(const std::wstring& title,
              const std::vector<std::wstring>& lines = {},
              double seconds = 1.8);
    void hide(uint64_t token = 0);
    void close();
    void tick();

private:
    void ensure_window();
    void release_fonts();
    void paint(HDC dc);

    std::unique_ptr<OverlayWindow> window_;
    uint64_t token_ = 0;
    bool visible_ = false;
    double hide_at_ = 0.0;
    double scale_ = 1.0;
    int width_ = 0;
    int height_ = 0;
    int radius_ = 4;
    std::wstring title_;
    std::vector<std::wstring> lines_;
    HFONT title_font_ = nullptr;
    HFONT body_font_ = nullptr;
};

class RegionFrame {
public:
    RegionFrame();
    ~RegionFrame();

    RegionFrame(const RegionFrame&) = delete;
    RegionFrame& operator=(const RegionFrame&) = delete;

    void show(const RECT& rect, const std::vector<std::wstring>& status = {},
              const std::vector<RECT>& extra = {});
    void set_status(const std::vector<std::wstring>& status);
    void hide();
    void close();

private:
    void ensure_window();
    void release_font();
    void paint(HDC dc);

    std::unique_ptr<OverlayWindow> window_;
    std::vector<RECT> boxes_;
    std::vector<std::wstring> status_;
    RECT geom_ = {};
    bool has_geom_ = false;
    bool shown_ = false;
    double scale_ = 1.0;
    int radius_ = 4;
    HFONT status_font_ = nullptr;
};

}  // namespace tpk
