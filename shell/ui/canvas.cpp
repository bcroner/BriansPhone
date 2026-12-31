// SPDX-License-Identifier: AGPL-3.0-or-later
#include "canvas.hpp"
#include "../core/utf8.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "../third_party/stb_truetype.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace bphone {

Fonts::Fonts() = default;
Fonts::~Fonts() = default;

bool Fonts::load(const std::string& dir) {
    const char* names[3] = {"Roboto-Regular.ttf", "Roboto-Medium.ttf", "DejaVuSansMono.ttf"};
    for (int i = 0; i < 3; i++) {
        std::ifstream in(dir + "/" + names[i], std::ios::binary);
        f_[i].bytes.assign(std::istreambuf_iterator<char>(in), {});
        f_[i].info = std::make_unique<stbtt_fontinfo>();
        if (f_[i].bytes.size() < 1000 || !stbtt_InitFont(f_[i].info.get(), f_[i].bytes.data(), 0)) return false;
    }
    return true;
}

float Fonts::ascent(Face f, int px) const {
    int a, d, g;
    stbtt_GetFontVMetrics(f_[int(f)].info.get(), &a, &d, &g);
    return float(a) * stbtt_ScaleForMappingEmToPixels(f_[int(f)].info.get(), float(px));
}

const Fonts::Glyph& Fonts::glyph(Face f, int px, uint32_t ch) {
    uint64_t key = uint64_t(f) << 60 | uint64_t(px) << 32 | ch;
    auto it = cache_.find(key);
    if (it != cache_.end()) return it->second;
    if (cache_.size() > 20000) cache_.clear();
    const stbtt_fontinfo* in = f_[int(f)].info.get();
    int g = stbtt_FindGlyphIndex(in, int(ch));
    if (!g) {                                                   // not in this face: try the others, then a box
        for (auto& o : f_) if (int k = stbtt_FindGlyphIndex(o.info.get(), int(ch))) { in = o.info.get(); g = k; break; }
    }
    float s = stbtt_ScaleForMappingEmToPixels(in, float(px));
    Glyph r;
    int adv, lsb, x0, y0, x1, y1;
    stbtt_GetGlyphHMetrics(in, g, &adv, &lsb);
    stbtt_GetGlyphBitmapBox(in, g, s, s, &x0, &y0, &x1, &y1);
    r.adv = float(adv) * s; r.w = x1 - x0; r.h = y1 - y0; r.ox = x0; r.oy = y0;
    if (r.w > 0 && r.h > 0) {
        r.a.resize(size_t(r.w * r.h));
        stbtt_MakeGlyphBitmap(in, r.a.data(), r.w, r.h, r.w, s, s, g);
    }
    return cache_.emplace(key, std::move(r)).first->second;
}

void Canvas::gradient(Color a, Color b) {
    for (int y = 0; y < h_; y++) {
        uint32_t c = 0xFF;
        for (int k = 16; k >= 0; k -= 8) {
            int u = int(a >> k & 255), v = int(b >> k & 255);
            c = c << 8 | uint32_t(u + (v - u) * y / h_);
        }
        std::fill(p_ + y * w_, p_ + (y + 1) * w_, c);
    }
}

void Canvas::dim(float t) {
    uint32_t k = uint32_t(std::clamp(1 - t, 0.f, 1.f) * 256);
    for (int i = 0; i < w_ * h_; i++) p_[i] = 0xFF000000 | ((p_[i] & 0xFF00FF) * k >> 8 & 0xFF00FF) | ((p_[i] & 0xFF00) * k >> 8 & 0xFF00);
}

void Canvas::clip(float x, float y, float w, float h) {
    cx0_ = std::max(0, int(std::lround(x * s_))); cy0_ = std::max(0, int(std::lround(y * s_)));
    cx1_ = std::min(w_, int(std::lround((x + w) * s_))); cy1_ = std::min(h_, int(std::lround((y + h) * s_)));
}

void Canvas::box(float x, float y, float w, float h, Color c, float r, float a) {
    if (w <= 0 || h <= 0) return;
    x *= s_; y *= s_; w *= s_; h *= s_;
    r = std::min({r * s_, w / 2, h / 2});
    int y0 = std::max(cy0_, int(std::floor(y))), y1 = std::min(cy1_, int(std::ceil(y + h)));
    int x0 = std::max(cx0_, int(std::floor(x))), x1 = std::min(cx1_, int(std::ceil(x + w)));
    int full = int(a * 256 + .5f);
    for (int j = y0; j < y1; j++) {
        float py = float(j) + .5f, dy = std::max({y + r - py, py - (y + h - r), 0.f});
        // Away from the corners and edges every pixel in the row is the same.
        int in0 = x1, in1 = x1;
        if (py - y >= .5f && y + h - py >= .5f) {
            float side = dy > 0 ? r : 0;
            in0 = std::clamp(int(std::ceil(x + side)) + 1, x0, x1);
            in1 = std::clamp(int(std::floor(x + w - side)) - 1, in0, x1);
        }
        auto edge = [&](int i) {
            float px = float(i) + .5f, dx = std::max({x + r - px, px - (x + w - r), 0.f});
            float cov;
            if (r > 0 && dx > 0 && dy > 0) cov = r - std::sqrt(dx * dx + dy * dy) + .5f;
            else cov = std::min({px - x, x + w - px, py - y, y + h - py}) + .5f;
            blend(i, j, c, int(std::clamp(cov, 0.f, 1.f) * float(full)));
        };
        for (int i = x0; i < in0; i++) edge(i);
        if (full >= 256) std::fill(p_ + j * w_ + in0, p_ + j * w_ + in1, 0xFF000000 | c);
        else for (int i = in0; i < in1; i++) blend(i, j, c, full);
        for (int i = std::max(in1, in0); i < x1; i++) edge(i);
    }
}

void Canvas::line(float ax, float ay, float bx, float by, float wd, Color c, float a) {
    ax *= s_; ay *= s_; bx *= s_; by *= s_;
    float r = wd * s_ / 2, vx = bx - ax, vy = by - ay, len = vx * vx + vy * vy;
    for (int j = int(std::min(ay, by) - r - 1); j <= int(std::max(ay, by) + r + 1); j++)
        for (int i = int(std::min(ax, bx) - r - 1); i <= int(std::max(ax, bx) + r + 1); i++) {
            float px = float(i) + .5f - ax, py = float(j) + .5f - ay;
            float t = len > 0 ? std::clamp((px * vx + py * vy) / len, 0.f, 1.f) : 0;
            float d = std::hypot(px - t * vx, py - t * vy);
            blend(i, j, c, int(std::clamp(r - d + .5f, 0.f, 1.f) * a * 256));
        }
}

void Canvas::ring(float x, float y, float r, float wd, Color c, float from, float to) {
    x *= s_; y *= s_; r *= s_; wd *= s_ / 2;
    int R = int(r + wd + 2);
    for (int j = int(y) - R; j <= int(y) + R; j++) for (int i = int(x) - R; i <= int(x) + R; i++) {
        float px = float(i) + .5f - x, py = float(j) + .5f - y, d = std::fabs(std::hypot(px, py) - r);
        if (d > wd + 1) continue;
        float t = std::atan2(px, -py) / 6.2831853f;
        if (t < 0) t += 1;
        if (from <= to ? (t < from || t > to) : (t < from && t > to)) continue;
        blend(i, j, c, int(std::clamp(wd - d + .5f, 0.f, 1.f) * 256));
    }
}

float Canvas::measure(std::string_view s, float size, Face f) {
    int px = std::max(1, int(std::lround(size * s_)));
    float x = 0;
    for (size_t i = 0; i < s.size();) x += f_.glyph(f, px, next_utf8(s, i)).adv;
    return x / s_;
}

float Canvas::text(float x, float y, std::string_view s, float size, Color c, Face f, Align al, float a) {
    float w = al == Align::Left ? 0 : measure(s, size, f);
    float at = (x - (al == Align::Center ? w / 2 : al == Align::Right ? w : 0)) * s_;
    int px = std::max(1, int(std::lround(size * s_))), base = int(std::lround(y * s_));
    float start = at;
    for (size_t i = 0; i < s.size();) {
        const auto& g = f_.glyph(f, px, next_utf8(s, i));
        int gx = int(std::lround(at)) + g.ox, gy = base + g.oy;
        for (int j = 0; j < g.h; j++) for (int k = 0; k < g.w; k++)
            if (int v = g.a[size_t(j * g.w + k)]) blend(gx + k, gy + j, c, int(float(v * 257 >> 8) * a));
        at += g.adv;
    }
    return (at - start) / s_;
}

std::string Canvas::fit(std::string_view s, float w, float size, Face f) {
    if (measure(s, size, f) <= w) return std::string(s);
    std::string r(s);
    while (!r.empty() && measure(r + "…", size, f) > w) pop_utf8(r);
    while (!r.empty() && r.back() == ' ') r.pop_back();
    return r + "…";
}

std::vector<std::string> Canvas::wrap(std::string_view s, float w, float size, Face f) {
    std::vector<std::string> out(1);
    std::string word;
    auto flush = [&] {
        if (word.empty()) return;
        if (!out.back().empty() && measure(out.back() + word, size, f) > w) out.emplace_back();
        for (size_t i = 0; i < word.size();) {                  // words wider than the line are cut
            size_t k = i;
            next_utf8(word, i);
            std::string ch = word.substr(k, i - k);
            if (!out.back().empty() && measure(out.back() + ch, size, f) > w) out.emplace_back();
            out.back() += ch;
        }
        word.clear();
    };
    for (char c : s) {
        if (c == '\n') { flush(); out.emplace_back(); }
        else if (c == ' ') { flush(); if (!out.back().empty()) out.back() += ' '; }
        else word += c;
    }
    flush();
    return out;
}

} // namespace bphone
