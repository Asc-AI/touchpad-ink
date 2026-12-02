#pragma once

#include "common.h"

namespace tpk {

COLORREF rgb(uint32_t value);
void fill_rect(HDC dc, const RECT& rect, uint32_t color);
void fill_circle(HDC dc, double cx, double cy, double diameter, uint32_t color);
void draw_segment(HDC dc, double x0, double y0, double x1, double y1,
                  int width, uint32_t color);
void round_rect(HDC dc, const RECT& rect, int radius, uint32_t fill,
                uint32_t edge, int edge_width);
void fill_round_rect(HDC dc, const RECT& rect, int radius, uint32_t fill);
void stroke_round_rect(HDC dc, const RECT& rect, int radius, int width,
                       uint32_t color);
void stipple_round_rect(HDC dc, const RECT& rect, int radius, uint32_t color,
                        uint32_t key);

int font_px(double points);
HFONT make_font(double points, bool bold);
void draw_text(HDC dc, const std::wstring& text, const RECT& rect,
               uint32_t color, HFONT font, UINT format);
int text_width(HDC dc, const std::wstring& text, HFONT font);
int text_height(HDC dc, const std::wstring& text, HFONT font);

struct Dib {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ old_bitmap = nullptr;
    void* bits = nullptr;
    int width = 0;
    int height = 0;

    bool create(int w, int h);
    void destroy();
    void fill(uint32_t color);
};

}  // namespace tpk
