#include "gfx.h"

#include <cstring>

namespace tpk {

COLORREF rgb(uint32_t value) {
    return RGB((value >> 16) & 0xFF, (value >> 8) & 0xFF, value & 0xFF);
}

void fill_rect(HDC dc, const RECT& rect, uint32_t color) {
    HBRUSH brush = CreateSolidBrush(rgb(color));
    FillRect(dc, &rect, brush);
    DeleteObject(brush);
}

void fill_circle(HDC dc, double cx, double cy, double diameter,
                 uint32_t color) {
    HBRUSH brush = CreateSolidBrush(rgb(color));
    HGDIOBJ old_brush = SelectObject(dc, brush);
    HGDIOBJ old_pen = SelectObject(dc, GetStockObject(NULL_PEN));
    int radius = static_cast<int>(diameter / 2.0 + 0.5);
    if (radius < 1) {
        radius = 1;
    }
    Ellipse(dc, static_cast<int>(cx) - radius, static_cast<int>(cy) - radius,
            static_cast<int>(cx) + radius, static_cast<int>(cy) + radius);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    DeleteObject(brush);
}

void draw_segment(HDC dc, double x0, double y0, double x1, double y1,
                  int width, uint32_t color) {
    if (width < 1) {
        width = 1;
    }
    HPEN segment_pen = CreatePen(PS_SOLID, width, rgb(color));
    HGDIOBJ old_pen = SelectObject(dc, segment_pen);
    MoveToEx(dc, static_cast<int>(x0), static_cast<int>(y0), nullptr);
    LineTo(dc, static_cast<int>(x1), static_cast<int>(y1));
    SelectObject(dc, old_pen);
    DeleteObject(segment_pen);
    // GDI pens have square ends; round caps keep joins gap-free like Tk.
    fill_circle(dc, x0, y0, width, color);
    fill_circle(dc, x1, y1, width, color);
}

void round_rect(HDC dc, const RECT& rect, int radius, uint32_t fill,
                uint32_t edge, int edge_width) {
    if (radius < 1) {
        radius = 1;
    }
    HBRUSH brush = fill ? CreateSolidBrush(rgb(fill)) : nullptr;
    HPEN border_pen =
        edge ? CreatePen(PS_SOLID, edge_width, rgb(edge))
             : static_cast<HPEN>(GetStockObject(NULL_PEN));
    HGDIOBJ old_brush =
        SelectObject(dc, brush ? brush : GetStockObject(NULL_BRUSH));
    HGDIOBJ old_pen = SelectObject(dc, border_pen);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius * 2,
              radius * 2);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    if (border_pen != GetStockObject(NULL_PEN)) {
        DeleteObject(border_pen);
    }
    if (brush) {
        DeleteObject(brush);
    }
}

void fill_round_rect(HDC dc, const RECT& rect, int radius, uint32_t fill) {
    round_rect(dc, rect, radius, fill, 0, 0);
}

void stroke_round_rect(HDC dc, const RECT& rect, int radius, int width,
                       uint32_t color) {
    round_rect(dc, rect, radius, 0, color, width);
}

void stipple_round_rect(HDC dc, const RECT& rect, int radius,
                        uint32_t color, uint32_t key) {
    static HBITMAP pattern = nullptr;
    if (!pattern) {
        uint8_t bits[8] = {0x01, 0, 0, 0, 0, 0, 0, 0};
        pattern = CreateBitmap(8, 8, 1, 1, bits);
    }
    COLORREF old_text = SetTextColor(dc, rgb(color));
    COLORREF old_back = SetBkColor(dc, rgb(key));
    HBRUSH brush = CreatePatternBrush(pattern);
    HGDIOBJ old_brush = SelectObject(dc, brush);
    HGDIOBJ old_pen = SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius * 2,
              radius * 2);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    DeleteObject(brush);
    SetTextColor(dc, old_text);
    SetBkColor(dc, old_back);
}

int font_px(double points) {
    int px = static_cast<int>(points * 96.0 / 72.0 * ui_scale() + 0.5);
    return px < 7 ? 7 : px;
}

HFONT make_font(double points, bool bold) {
    LOGFONTW info = {};
    info.lfHeight = -font_px(points);
    info.lfWeight = bold ? FW_BOLD : FW_NORMAL;
    info.lfCharSet = DEFAULT_CHARSET;
    info.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(info.lfFaceName, L"Microsoft YaHei UI");
    return CreateFontIndirectW(&info);
}

void draw_text(HDC dc, const std::wstring& text, const RECT& rect,
               uint32_t color, HFONT font, UINT format) {
    HGDIOBJ old_font = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, rgb(color));
    RECT area = rect;
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &area, format);
    SelectObject(dc, old_font);
}

int text_width(HDC dc, const std::wstring& text, HFONT font) {
    HGDIOBJ old_font = SelectObject(dc, font);
    SIZE size = {};
    GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()),
                          &size);
    SelectObject(dc, old_font);
    return size.cx;
}

int text_height(HDC dc, const std::wstring& text, HFONT font) {
    HGDIOBJ old_font = SelectObject(dc, font);
    SIZE size = {};
    GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()),
                          &size);
    SelectObject(dc, old_font);
    return size.cy;
}

bool Dib::create(int w, int h) {
    destroy();
    HDC screen = GetDC(nullptr);
    dc = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    if (!dc) {
        return false;
    }
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* data = nullptr;
    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &data, nullptr, 0);
    if (!bitmap) {
        DeleteDC(dc);
        dc = nullptr;
        return false;
    }
    old_bitmap = SelectObject(dc, bitmap);
    bits = data;
    width = w;
    height = h;
    return true;
}

void Dib::destroy() {
    if (dc) {
        if (old_bitmap) {
            SelectObject(dc, old_bitmap);
            old_bitmap = nullptr;
        }
        DeleteDC(dc);
        dc = nullptr;
    }
    if (bitmap) {
        DeleteObject(bitmap);
        bitmap = nullptr;
    }
    bits = nullptr;
    width = height = 0;
}

void Dib::fill(uint32_t color) {
    if (!bits) {
        return;
    }
    uint32_t pixel = color;
    size_t count = static_cast<size_t>(width) * height;
    auto* target = static_cast<uint32_t*>(bits);
    for (size_t i = 0; i < count; ++i) {
        target[i] = pixel;
    }
}

}  // namespace tpk
