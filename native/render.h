#pragma once
#include "core.h"

struct Surface {
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;
    int width, height;
    void *pixels = nullptr;

    Surface(int w, int h) : width(w), height(h) {
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (bitmap)
            previous = SelectObject(dc, bitmap);
    }
    ~Surface() {
        if (previous)
            SelectObject(dc, previous);
        if (bitmap)
            DeleteObject(bitmap);
        DeleteDC(dc);
    }
};

wstring fields(const Stats &stat, int metrics) {
    wstring result;
    if (metrics & 1)
        result = L"    " + std::to_wstring(stat.low) + L"  1% LOW";
    if (metrics & 2) {
        wchar_t duration[40];
        swprintf(duration, 40, L"    %.1f ms", stat.ms);
        result += duration;
    }
    return result;
}

void paintBadge(Gdiplus::Graphics &graphics, const Expression &cat, const Stats &stat, const Json &style,
                int w, int h, bool dragging, const wstring &status = L"") {
    using namespace Gdiplus;
    const float scale = h / 30.f;
    graphics.SetSmoothingMode(SmoothingModeAntiAlias);
    graphics.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    const bool clear = style.at("transparent");
    if (!clear || dragging) {
        GraphicsPath box;
        float r = 18 * scale;
        box.AddArc(0.f, 0.f, r, r, 180, 90);
        box.AddArc(w - r, 0.f, r, r, 270, 90);
        box.AddArc(w - r, h - r, r, r, 0, 90);
        box.AddArc(0.f, h - r, r, r, 90, 90);
        box.CloseFigure();
        SolidBrush background(Color(218, 13, 15, 20));
        graphics.FillPath(&background, &box);
        if (dragging) {
            Pen border(Color(255, 165, 237, 203), 2);
            graphics.DrawPath(&border, &box);
        }
    }
    StringFormat centered;
    centered.SetAlignment(StringAlignmentCenter);
    centered.SetLineAlignment(StringAlignmentCenter);
    auto text = [&](const wstring &value, float x, float y, float size, const wchar_t *fontName, DWORD color,
                    int weight = FontStyleRegular) {
        Font font(fontName, size * scale, weight, UnitPixel);
        SolidBrush ink(Color(0xff000000 | color)), shadow(Color(200, 5, 7, 10));
        if (clear && !dragging)
            graphics.DrawString(value.c_str(), -1, &font, PointF(x * scale + 1, y * scale + 1), &centered,
                                &shadow);
        graphics.DrawString(value.c_str(), -1, &font, PointF(x * scale, y * scale), &centered, &ink);
    };
    for (size_t i = 0; i < cat.face.size(); i++) {
        wchar_t glyph = cat.face[i];
        if (glyph == L'ﾟ')
            glyph = L'°';
        bool symbol = wcschr(L"✧★≧≦", glyph);
        text(wstring(1, glyph), 12 + 8.3f * i, i == 3 ? 15.8f : 15.f, symbol ? 12 : 15,
             symbol ? L"Segoe UI Symbol" : L"Consolas", cat.colour,
             symbol ? FontStyleRegular : FontStyleBold);
    }
    if (!status.empty()) {
        text(status, 101, 14, 14, L"Segoe UI Semibold", 0xffffff);
        return;
    }
    text(std::to_wstring(stat.fps), 87, 14, 17, L"Segoe UI Semibold", 0xffffff);
    text(L"FPS", 116, 15, 10, L"Segoe UI Semibold", 0xced2da);
    if (int metrics = style.at("metrics"); metrics)
        text(fields(stat, metrics), (130 + w / scale) / 2 - 6, 15, 11, L"Segoe UI Semibold", 0xe6e8ed);
}

class Hud {
    HWND hwnd;
    std::unique_ptr<Surface> surface;
    wstring last;
    ULONGLONG lastTopmost = 0;

    void ensureTopmost(ULONGLONG now, bool force) {
        if (force || now - lastTopmost >= 1000) {
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
            lastTopmost = now;
        }
    }

  public:
    explicit Hud(HWND window) : hwnd(window) {}
    void hide() {
        if (!last.empty())
            ShowWindow(hwnd, SW_HIDE);
        last.clear();
        lastTopmost = 0;
    }

    void draw(const RECT &area, const Json &style, const Expression &cat, Stats stat, bool dragging,
              const wstring &status = {}, bool raise = false) {
        int metrics = status.empty() ? style.at("metrics").get<int>() : 0;
        int h = 2 * style.at("size").get<int>();
        int w = MulDiv(136 + ((metrics & 1) ? 87 : 0) + ((metrics & 2) ? 68 : 0), h, 30);
        int corner = style.at("corner");
        int x = (corner < 2 ? area.right - w - 16 : area.left + 16);
        int y = (corner == 0 || corner == 3 ? area.top + 16 : area.bottom - h - 16);
        if (style.at("x") >= 0) {
            x = area.left + MulDiv(area.right - area.left - w, style.at("x").get<int>(), 10000);
            y = area.top + MulDiv(area.bottom - area.top - h, style.at("y").get<int>(), 10000);
        }
        if (dragging && IsWindowVisible(hwnd)) {
            RECT old{};
            GetWindowRect(hwnd, &old);
            x = old.left;
            y = old.top;
        }
        int opacity = style.at("opacity");
        wstring frame = cat.face + L"/" + status + fields(stat, metrics);
        for (auto part : {x, y, w, h, opacity, int(cat.colour), stat.fps, int(dragging),
                          int(style.at("transparent").get<bool>())})
            frame += L"/" + std::to_wstring(part);
        ULONGLONG now = GetTickCount64();
        if (frame == last) {
            if (!dragging)
                ensureTopmost(now, raise);
            return;
        }
        if (!surface || surface->width != w || surface->height != h)
            surface = std::make_unique<Surface>(w, h);
        if (!surface->pixels)
            return;
        {
            Gdiplus::Bitmap image(w, h, w * 4, PixelFormat32bppPARGB, (BYTE *)surface->pixels);
            Gdiplus::Graphics graphics(&image);
            graphics.Clear(Gdiplus::Color(0, 0, 0, 0));
            paintBadge(graphics, cat, stat, style, w, h, dragging, status);
        }
        POINT at{x, y}, origin{};
        SIZE size{w, h};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, BYTE(255 * opacity / 100), AC_SRC_ALPHA};
        if (UpdateLayeredWindow(hwnd, nullptr, &at, &size, surface->dc, &origin, 0, &blend, ULW_ALPHA)) {
            bool wasHidden = last.empty();
            last = frame;
            ensureTopmost(now, wasHidden || raise);
        }
    }
};
