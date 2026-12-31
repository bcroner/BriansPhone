// SPDX-License-Identifier: AGPL-3.0-or-later
// Draws into plain memory, so the same picture comes out on a phone panel, in a
// window and in a test. Coordinates are "points": the screen is always 360 wide.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct stbtt_fontinfo;

namespace bphone {

using Color = uint32_t;                     // 0xRRGGBB
enum class Face : uint8_t { Regular, Medium, Mono };
enum class Align : uint8_t { Left, Center, Right };

class Fonts {
public:
    Fonts();
    ~Fonts();
    bool load(const std::string& dir);
    struct Glyph { int w = 0, h = 0, ox = 0, oy = 0; float adv = 0; std::vector<uint8_t> a; };
    const Glyph& glyph(Face, int px, uint32_t ch);
    float ascent(Face, int px) const;
private:
    struct Data { std::vector<uint8_t> bytes; std::unique_ptr<stbtt_fontinfo> info; };
    Data f_[3];
    std::unordered_map<uint64_t, Glyph> cache_;
};

class Canvas {
public:
    Canvas(uint32_t* px, int w, int h, Fonts& f) : p_(px), w_(w), h_(h), s_(float(w) / 360.f), f_(f), cx1_(w), cy1_(h) {}
    float width() const { return 360.f; }
    float height() const { return float(h_) / s_; }

    void gradient(Color top, Color bottom);
    void dim(float amount);                                     // 0 leaves it alone, 1 is black
    void box(float x, float y, float w, float h, Color c, float r = 0, float a = 1);
    void disc(float x, float y, float r, Color c, float a = 1) { box(x - r, y - r, 2 * r, 2 * r, c, r, a); }
    void line(float x0, float y0, float x1, float y1, float width, Color c, float a = 1);
    void ring(float x, float y, float r, float width, Color c, float from = 0, float to = 1);   // clockwise from 12
    float text(float x, float baseline, std::string_view s, float size, Color c, Face f = Face::Regular, Align al = Align::Left, float a = 1);
    float measure(std::string_view s, float size, Face f = Face::Regular);
    std::string fit(std::string_view s, float width, float size, Face f = Face::Regular);         // shortened with an ellipsis
    std::vector<std::string> wrap(std::string_view s, float width, float size, Face f = Face::Regular);
    void clip(float x, float y, float w, float h);
    void unclip() { cx0_ = cy0_ = 0; cx1_ = w_; cy1_ = h_; }

private:
    void blend(int x, int y, Color c, int a) {                  // a: 0..256
        if (x < cx0_ || y < cy0_ || x >= cx1_ || y >= cy1_ || a <= 0) return;
        uint32_t& d = p_[y * w_ + x];
        if (a >= 256) { d = 0xFF000000 | c; return; }
        uint32_t rb = d & 0xFF00FF, g = d & 0x00FF00, u = uint32_t(a);
        rb += ((c & 0xFF00FF) - rb) * u >> 8; g += ((c & 0x00FF00) - g) * u >> 8;
        d = 0xFF000000 | (rb & 0xFF00FF) | (g & 0x00FF00);
    }
    uint32_t* p_; int w_, h_; float s_; Fonts& f_;
    int cx0_ = 0, cy0_ = 0, cx1_, cy1_;
};

} // namespace bphone
