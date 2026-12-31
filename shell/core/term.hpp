// SPDX-License-Identifier: AGPL-3.0-or-later
// A terminal: a real shell on a pseudo-terminal, and the screen it draws on
// (the common part of VT100 / xterm: colours, cursor moves, scroll regions,
// the alternate screen).
#pragma once
#include <cstdint>
#include <algorithm>
#include <deque>
#include <utility>
#include <string>
#include <string_view>
#include <vector>

namespace bphone {

struct Cell { uint32_t ch = ' '; uint32_t fg = 0, bg = 0; bool bold = false; };   // 0 = the default colour

class Screen {
public:
    Screen(int cols, int rows) { resize(cols, rows); }
    void resize(int cols, int rows);
    void feed(std::string_view);
    int cols() const { return w_; }
    int rows() const { return h_; }
    const Cell& at(int x, int y) const { return g_[size_t(y * w_ + x)]; }
    int cx() const { return std::min(x_, w_ - 1); }
    int cy() const { return y_; }
    bool cursor_visible() const { return show_; }
    bool app_keys() const { return appkeys_; }
    std::string text_row(int y) const;
    std::string take_reply() { return std::exchange(reply_, {}); }     // answers to "where is the cursor?"
    const std::deque<std::vector<Cell>>& history() const { return hist_; }

private:
    void put(uint32_t);
    void control(uint8_t);
    void csi(char);
    void sgr();
    void scroll(int top, int bottom, int n);
    void newline();
    void fill(int x0, int y0, int x1, int y1);
    void alt(bool);
    int arg(size_t i, int d) const { return i < p_.size() && p_[i] > 0 ? p_[i] : d; }
    Cell blank() const { Cell c; c.bg = inverse_ ? 0 : bg_; return c; }

    int w_ = 0, h_ = 0, x_ = 0, y_ = 0, sx_ = 0, sy_ = 0, top_ = 0, bot_ = 0;
    std::vector<Cell> g_, saved_;
    std::deque<std::vector<Cell>> hist_;
    uint32_t fg_ = 0, bg_ = 0;
    bool bold_ = false, inverse_ = false, show_ = true, alt_ = false, wrap_ = true, appkeys_ = false;
    enum { Ground, Esc, Csi, Osc, OscEsc, Skip } st_ = Ground;
    std::vector<int> p_;
    bool priv_ = false;
    char inter_ = 0;
    std::string u8_, reply_;
};

class Pty {
public:
    ~Pty() { stop(); }
    bool start(int cols, int rows, const std::string& home);
    void stop();
    bool running() const { return fd_ >= 0; }
    std::string read();
    void write(std::string_view);
    void resize(int cols, int rows);
private:
    int fd_ = -1, pid_ = -1;
};

} // namespace bphone
