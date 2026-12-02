#include "hud.h"

#include "gfx.h"

#include <algorithm>

namespace tpk {
namespace {

constexpr uint32_t kHudKey = 0x010203;
constexpr uint32_t kHudBg = 0xEAF5FF;
constexpr uint32_t kHudEdge = 0x7FB8E6;
constexpr uint32_t kHudTitle = 0x123A56;
constexpr uint32_t kHudText = 0x33546C;
constexpr uint32_t kFrameEdge = 0x7CC5F0;
constexpr BYTE kHudAlpha = 240;

std::wstring join_lines(const std::vector<std::wstring>& lines,
                        bool skip_empty) {
    std::wstring text;
    for (const auto& line : lines) {
        if (skip_empty && line.empty()) {
            continue;
        }
        if (!text.empty() || (!skip_empty && &line != &lines.front())) {
            text += L'\n';
        }
        text += line;
    }
    return text;
}

int lines_height(HDC dc, const std::vector<std::wstring>& lines,
                 HFONT font) {
    int height = text_height(dc, L"\u56fdAg", font);
    if (height < 1) {
        height = 1;
    }
    return height * static_cast<int>(lines.size());
}

int lines_width(HDC dc, const std::vector<std::wstring>& lines,
                HFONT font) {
    int width = 0;
    for (const auto& line : lines) {
        width = std::max(width, text_width(dc, line, font));
    }
    return width;
}

}  // namespace

StatusHud::StatusHud() { ensure_window(); }

StatusHud::~StatusHud() { close(); }

void StatusHud::ensure_window() {
    if (window_) {
        return;
    }
    window_ = std::make_unique<OverlayWindow>();
    window_->create(L"TouchpadHud",
                    kWsExToolWindow | kWsExNoActivate | kWsExLayered);
    window_->set_color_key(kHudKey, kHudAlpha);
    window_->set_click_through(true);
    window_->set_paint([this](HDC dc) { paint(dc); });
}

void StatusHud::release_fonts() {
    if (title_font_) {
        DeleteObject(title_font_);
        title_font_ = nullptr;
    }
    if (body_font_) {
        DeleteObject(body_font_);
        body_font_ = nullptr;
    }
}

void StatusHud::show(const std::wstring& title,
                     const std::vector<std::wstring>& lines,
                     double seconds) {
    ensure_window();
    ++token_;
    title_ = title;
    lines_.clear();
    for (const auto& line : lines) {
        if (!line.empty()) {
            lines_.push_back(line);
        }
    }
    scale_ = ui_scale();
    radius_ = std::max(4, static_cast<int>(8 * scale_));
    release_fonts();
    title_font_ = make_font(std::max(9.0, 9.0 * scale_), true);
    body_font_ = make_font(std::max(8.0, 8.0 * scale_), false);

    HDC dc = GetDC(window_->hwnd());
    int pad_x = static_cast<int>(8 * scale_);
    int title_height = text_height(dc, L"\u56fdAg", title_font_);
    int body_height = text_height(dc, L"\u56fdAg", body_font_);
    width_ = std::max(text_width(dc, title_, title_font_),
                      lines_width(dc, lines_, body_font_)) +
             pad_x * 2;
    width_ = std::max(width_, static_cast<int>(118 * scale_));
    height_ = static_cast<int>(4 * scale_) + title_height +
              static_cast<int>(1 * scale_) + body_height +
              static_cast<int>(4 * scale_);
    (void)body_height;
    ReleaseDC(window_->hwnd(), dc);

    POINT cursor = {};
    GetCursorPos(&cursor);
    RECT area = work_area_at(cursor.x, cursor.y);
    int gx = std::min(std::max(area.left + 4,
                               cursor.x + static_cast<int>(14 * scale_)),
                      area.right - width_ - 4);
    int gy = std::min(std::max(area.top + 4,
                               cursor.y + static_cast<int>(16 * scale_)),
                      area.bottom - height_ - 4);
    window_->place(gx, gy, width_, height_);
    window_->show_no_activate();
    window_->invalidate();
    visible_ = true;
    hide_at_ = now_s() + seconds;
}

void StatusHud::hide(uint64_t token) {
    if (token != 0 && token != token_) {
        return;
    }
    ++token_;
    visible_ = false;
    if (window_) {
        window_->hide();
    }
}

void StatusHud::close() {
    visible_ = false;
    release_fonts();
    window_.reset();
}

void StatusHud::tick() {
    if (visible_ && now_s() >= hide_at_) {
        hide();
    }
}

void StatusHud::paint(HDC dc) {
    RECT client = {};
    GetClientRect(window_->hwnd(), &client);
    fill_rect(dc, client, kHudKey);
    RECT card = {0, 0, width_, height_};
    round_rect(dc, card, radius_, kHudBg, kHudEdge, 1);

    int pad_x = static_cast<int>(8 * scale_);
    int title_height = text_height(dc, L"\u56fdAg", title_font_);
    int body_height = text_height(dc, L"\u56fdAg", body_font_);
    int y = static_cast<int>(4 * scale_);
    RECT title_rect = {pad_x, y, width_ - pad_x, y + title_height + 2};
    draw_text(dc, title_, title_rect, kHudTitle, title_font_,
              DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    y += title_height + static_cast<int>(1 * scale_);
    std::wstring body = join_lines(lines_, true);
    RECT body_rect = {pad_x, y, width_ - pad_x,
                      y + body_height * static_cast<int>(
                              std::max<size_t>(1, lines_.size())) +
                          2};
    draw_text(dc, body, body_rect, kHudText, body_font_,
              DT_LEFT | DT_TOP | DT_NOPREFIX);
}

RegionFrame::RegionFrame() { ensure_window(); }

RegionFrame::~RegionFrame() { close(); }

void RegionFrame::ensure_window() {
    if (window_) {
        return;
    }
    window_ = std::make_unique<OverlayWindow>();
    window_->create(L"TouchpadRegion",
                    kWsExToolWindow | kWsExNoActivate | kWsExLayered);
    window_->set_color_key(kHudKey);
    window_->set_click_through(true);
    window_->set_paint([this](HDC dc) { paint(dc); });
}

void RegionFrame::release_font() {
    if (status_font_) {
        DeleteObject(status_font_);
        status_font_ = nullptr;
    }
}

void RegionFrame::show(const RECT& rect,
                       const std::vector<std::wstring>& status,
                       const std::vector<RECT>& extra) {
    ensure_window();
    std::vector<RECT> boxes;
    auto add_box = [&boxes](const RECT& box) {
        if (box.right - box.left >= 4 && box.bottom - box.top >= 4) {
            boxes.push_back(box);
        }
    };
    add_box(rect);
    for (const auto& box : extra) {
        add_box(box);
    }
    if (boxes.empty()) {
        return;
    }
    RECT union_rect = boxes.front();
    for (const auto& box : boxes) {
        union_rect.left = std::min(union_rect.left, box.left);
        union_rect.top = std::min(union_rect.top, box.top);
        union_rect.right = std::max(union_rect.right, box.right);
        union_rect.bottom = std::max(union_rect.bottom, box.bottom);
    }
    boxes_ = std::move(boxes);
    status_ = status;
    double scale = ui_scale();
    if (!status_font_ || std::abs(scale - scale_) > 1e-6) {
        scale_ = scale;
        radius_ = std::max(4, static_cast<int>(8 * scale_));
        release_font();
        status_font_ = make_font(std::max(8.0, 9.0 * scale_), false);
    }

    bool geom_changed =
        !has_geom_ || union_rect.left != geom_.left ||
        union_rect.top != geom_.top ||
        union_rect.right - union_rect.left != geom_.right - geom_.left ||
        union_rect.bottom - union_rect.top != geom_.bottom - geom_.top;
    if (geom_changed) {
        geom_ = union_rect;
        has_geom_ = true;
        window_->place(union_rect.left, union_rect.top,
                       union_rect.right - union_rect.left,
                       union_rect.bottom - union_rect.top);
    }
    window_->invalidate();
    if (!shown_) {
        shown_ = true;
        window_->show_no_activate();
    }
}

void RegionFrame::set_status(const std::vector<std::wstring>& status) {
    status_ = status;
    if (shown_ && window_) {
        window_->invalidate();
    }
}

void RegionFrame::hide() {
    shown_ = false;
    if (window_) {
        window_->hide();
    }
}

void RegionFrame::close() {
    shown_ = false;
    release_font();
    window_.reset();
}

void RegionFrame::paint(HDC dc) {
    RECT client = {};
    GetClientRect(window_->hwnd(), &client);
    fill_rect(dc, client, kHudKey);
    int width = client.right;
    int height = client.bottom;
    for (size_t index = 0; index < boxes_.size(); ++index) {
        const RECT& box = boxes_[index];
        RECT local = {box.left - geom_.left + 2, box.top - geom_.top + 2,
                      box.right - geom_.left - 2,
                      box.bottom - geom_.top - 2};
        stroke_round_rect(dc, local, radius_, 4, kFrameEdge);
    }
    if (status_.empty() || !status_font_) {
        return;
    }
    int pad_x = static_cast<int>(7 * scale_);
    int pad_y = static_cast<int>(4 * scale_);
    int anchor_x = static_cast<int>(15 * scale_);
    int anchor_bottom = height - static_cast<int>(13 * scale_);
    int text_w = lines_width(dc, status_, status_font_);
    int text_h = lines_height(dc, status_, status_font_);
    int chip_radius = std::max(3, static_cast<int>(6 * scale_));
    RECT chip = {anchor_x - pad_x, anchor_bottom - text_h - pad_y,
                 anchor_x + text_w + pad_x, anchor_bottom + pad_y};
    round_rect(dc, chip, chip_radius, kHudBg, kHudEdge, 1);
    std::wstring text = join_lines(status_, false);
    RECT text_rect = {anchor_x, anchor_bottom - text_h,
                      anchor_x + text_w + 4, anchor_bottom};
    draw_text(dc, text, text_rect, kHudText, status_font_,
              DT_LEFT | DT_TOP | DT_NOPREFIX);
    (void)width;
}

}  // namespace tpk
