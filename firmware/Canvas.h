#pragma once
// Anti-aliased vector drawing into a 320x240 RGB565 buffer. No hardware access, so the scene can
// also be rendered on a desktop.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ui {

constexpr int kWidth = 320;
constexpr int kHeight = 240;

struct Rgb {
    uint8_t r, g, b;
};

inline float clamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline Rgb mix(Rgb a, Rgb b, float t) {
    t = clamp01(t);
    return {static_cast<uint8_t>(lerp(a.r, b.r, t)), static_cast<uint8_t>(lerp(a.g, b.g, t)),
            static_cast<uint8_t>(lerp(a.b, b.b, t))};
}

struct Vec {
    float x, y;
};
inline Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y}; }
inline Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y}; }
inline Vec operator*(Vec a, float s) { return {a.x * s, a.y * s}; }
inline float length(Vec a) { return std::sqrt(a.x * a.x + a.y * a.y); }
inline Vec lerp(Vec a, Vec b, float t) { return a + (b - a) * t; }
inline Vec normalized(Vec a) {
    const float l = length(a);
    return l > 1e-4f ? a * (1.f / l) : Vec{1.f, 0.f};
}

class Canvas {
public:
    explicit Canvas(uint16_t* pixels) : px_(pixels) {}

    // 0 = full colour, 1 = dim greyscale (bypass).
    void setFade(float f) { fade_ = clamp01(f); }

    void clear() { std::fill(px_, px_ + kWidth * kHeight, uint16_t{0}); }

    void blend(int x, int y, Rgb c, float a) {
        if (a <= 0.f || x < 0 || y < 0 || x >= kWidth || y >= kHeight) return;
        uint16_t& p = px_[y * kWidth + x];
        const int k = a >= 1.f ? 256 : static_cast<int>(a * 256.f);
        const int r = (p >> 8) & 0xF8, g = (p >> 3) & 0xFC, b = (p << 3) & 0xF8;
        p = pack(r + (((c.r - r) * k) >> 8), g + (((c.g - g) * k) >> 8),
                 b + (((c.b - b) * k) >> 8));
    }

    void rect(int x, int y, int w, int h, Rgb c) {
        c = shade(c);
        const uint16_t v = pack(c.r, c.g, c.b);
        const int x1 = std::min(x + w, kWidth), y1 = std::min(y + h, kHeight);
        for (int yy = std::max(y, 0); yy < y1; ++yy)
            for (int xx = std::max(x, 0); xx < x1; ++xx) px_[yy * kWidth + xx] = v;
    }

    // Round-capped stroke.
    void line(Vec a, Vec b, float width, Rgb c, float alpha = 1.f) {
        c = shade(c);
        const float r = width * 0.5f;
        const Vec d = b - a;
        const float dd = d.x * d.x + d.y * d.y;
        const float inv = dd > 1e-6f ? 1.f / dd : 0.f;
        const Box box = bounds(std::min(a.x, b.x) - r, std::min(a.y, b.y) - r,
                               std::max(a.x, b.x) + r, std::max(a.y, b.y) + r);
        for (int y = box.y0; y <= box.y1; ++y)
            for (int x = box.x0; x <= box.x1; ++x) {
                const float px = x - a.x, py = y - a.y;
                const float t = clamp01((px * d.x + py * d.y) * inv);
                const float ex = px - d.x * t, ey = py - d.y * t;
                const float e2 = ex * ex + ey * ey;
                if (e2 < (r + 0.5f) * (r + 0.5f)) blend(x, y, c, cover(std::sqrt(e2) - r) * alpha);
            }
    }

    void disc(Vec c, float r, Rgb col, float alpha = 1.f) { line(c, c, r * 2.f, col, alpha); }

    // Filled and outlined ellipse. Rows at or below clipY are not drawn.
    void ellipse(Vec c, float rx, float ry, Rgb fill, Rgb stroke, float width, int clipY = kHeight) {
        fill = shade(fill);
        stroke = shade(stroke);
        const float scale = std::min(rx, ry), h = width * 0.5f;
        Box box = bounds(c.x - rx - h, c.y - ry - h, c.x + rx + h, c.y + ry + h);
        box.y1 = std::min(box.y1, clipY - 1);
        for (int y = box.y0; y <= box.y1; ++y)
            for (int x = box.x0; x <= box.x1; ++x) {
                const float u = (x - c.x) / rx, v = (y - c.y) / ry;
                const float d = (std::sqrt(u * u + v * v) - 1.f) * scale;
                blend(x, y, fill, cover(d));
                blend(x, y, stroke, cover(std::fabs(d) - h));
            }
    }

    // Filled triangle with rounded, stroked edges.
    void triangle(Vec a, Vec b, Vec c, Rgb fill, Rgb stroke, float width) {
        const Rgb f = shade(fill);
        const Box box = bounds(std::min({a.x, b.x, c.x}), std::min({a.y, b.y, c.y}),
                               std::max({a.x, b.x, c.x}), std::max({a.y, b.y, c.y}));
        auto side = [](Vec p, Vec q, float x, float y) {
            return (q.x - p.x) * (y - p.y) - (q.y - p.y) * (x - p.x);
        };
        for (int y = box.y0; y <= box.y1; ++y)
            for (int x = box.x0; x <= box.x1; ++x) {
                const float s = side(a, b, x, y), t = side(b, c, x, y), u = side(c, a, x, y);
                if ((s >= 0 && t >= 0 && u >= 0) || (s <= 0 && t <= 0 && u <= 0)) blend(x, y, f, 1.f);
            }
        line(a, b, width, stroke);
        line(b, c, width, stroke);
        line(c, a, width, stroke);
    }

    void arc(Vec c, float r, float from, float to, float width, Rgb col) {
        const int n = std::max(2, static_cast<int>(std::fabs(to - from) * r * 0.25f));
        Vec prev{c.x + std::cos(from) * r, c.y + std::sin(from) * r};
        for (int i = 1; i <= n; ++i) {
            const float a = lerp(from, to, static_cast<float>(i) / n);
            const Vec p{c.x + std::cos(a) * r, c.y + std::sin(a) * r};
            line(prev, p, width, col);
            prev = p;
        }
    }

private:
    struct Box {
        int x0, y0, x1, y1;
    };
    static Box bounds(float x0, float y0, float x1, float y1) {
        return {std::max(0, static_cast<int>(x0) - 1), std::max(0, static_cast<int>(y0) - 1),
                std::min(kWidth - 1, static_cast<int>(x1) + 1),
                std::min(kHeight - 1, static_cast<int>(y1) + 1)};
    }
    static float cover(float d) { return clamp01(0.5f - d); }
    static uint16_t pack(int r, int g, int b) {
        return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    }
    Rgb shade(Rgb c) const {
        if (fade_ <= 0.f) return c;
        const uint8_t l = static_cast<uint8_t>((c.r * 77 + c.g * 150 + c.b * 29) >> 9);
        return mix(c, {l, l, l}, fade_);
    }

    uint16_t* px_;
    float fade_ = 0.f;
};

}  // namespace ui
