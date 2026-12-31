// SPDX-License-Identifier: AGPL-3.0-or-later
#include "term.hpp"
#include "utf8.hpp"
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif

namespace bphone {
namespace {
uint32_t palette(int n) {
    static constexpr uint32_t base[16] = {0x2B3036,0xE5695E,0x7FC77F,0xE0B84E,0x6CA8F0,0xC58AE6,0x57C4C0,0xD5DAE0,
                                          0x68717C,0xFF8A80,0xA4E3A0,0xFFD770,0x92C4FF,0xDDAAFF,0x83E3DE,0xFFFFFF};
    if (n < 16) return base[n];
    if (n < 232) {
        auto v = [](int k) { return uint32_t(k ? 55 + 40 * k : 0); };
        n -= 16;
        return std::max<uint32_t>(1, v(n / 36) << 16 | v(n / 6 % 6) << 8 | v(n % 6));   // 0 means "default"
    }
    uint32_t g = uint32_t(8 + (n - 232) * 10);
    return g << 16 | g << 8 | g;
}
} // namespace

void Screen::resize(int w, int h) {
    w = std::clamp(w, 2, 500); h = std::clamp(h, 2, 300);
    if (w == w_ && h == h_) return;
    int drop = std::max(0, y_ - h + 1);                             // keep the cursor's line on the screen
    auto fit = [&](std::vector<Cell>& o, int d) {
        std::vector<Cell> n(size_t(w * h));
        for (int y = 0; y < std::min(h, h_ - d); y++)
            for (int x = 0; x < std::min(w, w_); x++) n[size_t(y * w + x)] = o[size_t((y + d) * w_ + x)];
        o = std::move(n);
    };
    if (!alt_) for (int y = 0; y < drop; y++) hist_.emplace_back(g_.begin() + y * w_, g_.begin() + (y + 1) * w_);
    fit(g_, drop);
    if (alt_) fit(saved_, 0);
    w_ = w; h_ = h; top_ = 0; bot_ = h - 1;
    x_ = std::min(x_, w - 1); y_ = std::clamp(y_ - drop, 0, h - 1);
    sx_ = std::min(sx_, w - 1); sy_ = std::min(sy_, h - 1);
}

std::string Screen::text_row(int y) const {
    std::string s;
    for (int x = 0; x < w_; x++) put_utf8(s, at(x, y).ch);
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

void Screen::fill(int x0, int y0, int x1, int y1) {
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) g_[size_t(y * w_ + x)] = blank();
}

void Screen::scroll(int top, int bot, int n) {                      // n > 0: lines move up
    int span = bot - top + 1, k = std::min(std::abs(n), span);
    if (k == 0) return;
    if (n > 0) {
        if (top == 0 && !alt_) for (int i = 0; i < k; i++) {
            hist_.emplace_back(g_.begin() + i * w_, g_.begin() + (i + 1) * w_);
            if (hist_.size() > 2000) hist_.pop_front();
        }
        std::move(g_.begin() + (top + k) * w_, g_.begin() + (bot + 1) * w_, g_.begin() + top * w_);
        fill(0, bot - k + 1, w_ - 1, bot);
    } else {
        std::move_backward(g_.begin() + top * w_, g_.begin() + (bot + 1 - k) * w_, g_.begin() + (bot + 1) * w_);
        fill(0, top, w_ - 1, top + k - 1);
    }
}

void Screen::newline() { if (y_ == bot_) scroll(top_, bot_, 1); else if (y_ < h_ - 1) y_++; }

void Screen::put(uint32_t c) {
    if (x_ >= w_) { if (wrap_) { x_ = 0; newline(); } else x_ = w_ - 1; }
    Cell& k = g_[size_t(y_ * w_ + x_)];
    k.ch = c; k.bold = bold_; k.fg = fg_; k.bg = bg_;
    if (inverse_) { k.fg = bg_ ? bg_ : 0x14181C; k.bg = fg_ ? fg_ : 0xD5DAE0; }
    x_++;
}

void Screen::control(uint8_t c) {
    switch (c) {
        case '\r': x_ = 0; break;
        case '\n': case 11: case 12: newline(); break;
        case '\b': x_ = std::max(0, std::min(x_, w_ - 1) - 1); break;
        case '\t': x_ = std::min(w_ - 1, (x_ / 8 + 1) * 8); break;
        default: break;
    }
}

void Screen::alt(bool on) {
    if (on == alt_) return;
    alt_ = on;
    if (on) { saved_ = g_; sx_ = x_; sy_ = y_; fill(0, 0, w_ - 1, h_ - 1); }
    else { g_ = saved_; x_ = sx_; y_ = sy_; }
    top_ = 0; bot_ = h_ - 1;
}

void Screen::sgr() {
    if (p_.empty()) p_.push_back(0);
    for (size_t i = 0; i < p_.size(); i++) {
        int n = p_[i];
        if (n <= 0) { fg_ = bg_ = 0; bold_ = inverse_ = false; }
        else if (n == 1) bold_ = true;
        else if (n == 22) bold_ = false;
        else if (n == 7) inverse_ = true;
        else if (n == 27) inverse_ = false;
        else if (n >= 30 && n < 38) fg_ = palette(n - 30);
        else if (n >= 40 && n < 48) bg_ = palette(n - 40);
        else if (n >= 90 && n < 98) fg_ = palette(n - 82);
        else if (n >= 100 && n < 108) bg_ = palette(n - 92);
        else if (n == 39) fg_ = 0;
        else if (n == 49) bg_ = 0;
        else if (n == 38 || n == 48) {
            uint32_t c = 0;
            if (i + 2 < p_.size() && p_[i + 1] == 5) { c = palette(std::clamp(p_[i + 2], 0, 255)); i += 2; }
            else if (i + 4 < p_.size() && p_[i + 1] == 2) {
                for (size_t k = 2; k < 5; k++) c = c << 8 | uint32_t(std::clamp(p_[i + k], 0, 255));
                c = std::max(c, 1u); i += 4;
            } else break;
            (n == 38 ? fg_ : bg_) = c;
        }
    }
}

void Screen::csi(char f) {
    int n = arg(0, 1), z = p_.empty() ? 0 : std::max(0, p_[0]);
    int cx = std::min(x_, w_ - 1);
    if (inter_) return;
    if (priv_) {
        if (f == 'h' || f == 'l') for (int m : p_) {
            bool on = f == 'h';
            if (m == 25) show_ = on;
            else if (m == 1049 || m == 47 || m == 1047) alt(on);
            else if (m == 7) wrap_ = on;
            else if (m == 1) appkeys_ = on;
        }
        return;
    }
    switch (f) {
        case 'A': y_ = std::max(y_ >= top_ ? top_ : 0, y_ - n); x_ = cx; break;
        case 'B': case 'e': y_ = std::min(y_ <= bot_ ? bot_ : h_ - 1, y_ + n); x_ = cx; break;
        case 'C': case 'a': x_ = std::min(w_ - 1, cx + n); break;
        case 'D': x_ = std::max(0, cx - n); break;
        case 'E': y_ = std::min(h_ - 1, y_ + n); x_ = 0; break;
        case 'F': y_ = std::max(0, y_ - n); x_ = 0; break;
        case 'G': case '`': x_ = std::min(w_, n) - 1; break;
        case 'd': y_ = std::min(h_, n) - 1; break;
        case 'H': case 'f': y_ = std::min(h_, n) - 1; x_ = std::min(w_, arg(1, 1)) - 1; break;
        case 'J':
            if (z == 0) { fill(cx, y_, w_ - 1, y_); fill(0, y_ + 1, w_ - 1, h_ - 1); }
            else if (z == 1) { fill(0, 0, w_ - 1, y_ - 1); fill(0, y_, cx, y_); }
            else if (z == 2) fill(0, 0, w_ - 1, h_ - 1);
            else if (z == 3) hist_.clear();
            break;
        case 'K': fill(z == 0 ? cx : 0, y_, z == 1 ? cx : w_ - 1, y_); break;
        case 'L': if (y_ >= top_ && y_ <= bot_) scroll(y_, bot_, -n); break;
        case 'M': if (y_ >= top_ && y_ <= bot_) {
            bool a = alt_; alt_ = true;                             // deleted lines are not history
            scroll(y_, bot_, n); alt_ = a;
        } break;
        case 'S': scroll(top_, bot_, n); break;
        case 'T': scroll(top_, bot_, -n); break;
        case '@': case 'P': {
            int k = std::min(n, w_ - cx);
            auto r = g_.begin() + y_ * w_;
            if (f == '@') { std::move_backward(r + cx, r + w_ - k, r + w_); fill(cx, y_, cx + k - 1, y_); }
            else { std::move(r + cx + k, r + w_, r + cx); fill(w_ - k, y_, w_ - 1, y_); }
            break;
        }
        case 'X': fill(cx, y_, std::min(w_, cx + n) - 1, y_); break;
        case 'r': {
            int t = arg(0, 1) - 1, b = std::min(arg(1, h_), h_) - 1;
            if (t < b) { top_ = t; bot_ = b; x_ = y_ = 0; }
            break;
        }
        case 'm': sgr(); break;
        case 's': sx_ = cx; sy_ = y_; break;
        case 'u': x_ = sx_; y_ = sy_; break;
        case 'n': if (z == 6) reply_ += "\x1b[" + std::to_string(y_ + 1) + ";" + std::to_string(cx + 1) + "R";
                  else if (z == 5) reply_ += "\x1b[0n";
                  break;
        case 'c': reply_ += "\x1b[?6c"; break;
        default: break;
    }
}

void Screen::feed(std::string_view s) {
    for (char ch : s) {
        uint8_t c = uint8_t(ch);
        switch (st_) {
            case Ground:
                if (!u8_.empty() && (c & 0xC0) != 0x80) { u8_.clear(); put(0xFFFD); }
                if (c >= 0x80) {
                    if (u8_.empty() && (c & 0xC0) == 0x80) { put(0xFFFD); break; }
                    u8_ += ch;
                    size_t need = uint8_t(u8_[0]) >= 0xF0 ? 4 : uint8_t(u8_[0]) >= 0xE0 ? 3 : 2;
                    if (u8_.size() == need) { size_t i = 0; uint32_t v = next_utf8(u8_, i); u8_.clear(); put(v); }
                } else if (c == 27) st_ = Esc;
                else if (c < 32) control(c);
                else if (c != 127) put(c);
                break;
            case Esc:
                st_ = Ground;
                if (c == '[') { st_ = Csi; p_.clear(); priv_ = false; inter_ = 0; }
                else if (c == ']' || c == 'P' || c == '_' || c == '^') st_ = Osc;
                else if (c == '(' || c == ')' || c == '#' || c == '%') st_ = Skip;
                else if (c == '7') { sx_ = std::min(x_, w_ - 1); sy_ = y_; }
                else if (c == '8') { x_ = sx_; y_ = sy_; }
                else if (c == 'M') { if (y_ == top_) scroll(top_, bot_, -1); else if (y_ > 0) y_--; }
                else if (c == 'D') newline();
                else if (c == 'E') { x_ = 0; newline(); }
                else if (c == 'c') { alt(false); fg_ = bg_ = 0; bold_ = inverse_ = false; x_ = y_ = 0; show_ = wrap_ = true; fill(0, 0, w_ - 1, h_ - 1); }
                break;
            case Csi:
                if (c >= '0' && c <= '9') { if (p_.empty()) p_.push_back(0); if (p_.back() < 0) p_.back() = 0; p_.back() = std::min(99999, p_.back() * 10 + c - '0'); }
                else if (c == ';' || c == ':') { if (p_.empty()) p_.push_back(-1); if (p_.size() < 32) p_.push_back(-1); }
                else if (c == '?') priv_ = true;
                else if (c >= 0x20 && c < 0x40) inter_ = ch;
                else if (c >= 0x40 && c < 0x7F) { csi(ch); st_ = Ground; }
                else if (c == 27) st_ = Esc;
                else if (c < 32) control(c);
                break;
            case Osc: if (c == 7) st_ = Ground; else if (c == 27) st_ = OscEsc; break;
            case OscEsc: st_ = c == '\\' ? Ground : Osc; break;
            case Skip: st_ = Ground; break;
        }
    }
}

bool Pty::start(int cols, int rows, const std::string& home) {
    stop();
    winsize ws{};
    ws.ws_col = uint16_t(cols); ws.ws_row = uint16_t(rows);
    pid_ = ::forkpty(&fd_, nullptr, nullptr, &ws);
    if (pid_ < 0) { fd_ = -1; return false; }
    if (pid_ == 0) {
        ::setenv("TERM", "xterm-256color", 1);
        if (!home.empty() && ::chdir(home.c_str()) != 0) {}
        const char* sh = std::getenv("SHELL");
        if (sh && *sh) ::execl(sh, sh, "-i", nullptr);
        ::execl("/bin/sh", "sh", "-i", nullptr);
        ::_exit(127);
    }
    ::fcntl(fd_, F_SETFL, O_NONBLOCK);
    ::fcntl(fd_, F_SETFD, FD_CLOEXEC);
    return true;
}
void Pty::stop() {
    if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
    if (pid_ <= 0) return;
    ::kill(pid_, SIGHUP);
    for (int i = 0; i < 20 && ::waitpid(pid_, nullptr, WNOHANG) == 0; i++) {
        if (i == 15) ::kill(pid_, SIGKILL);
        ::usleep(5000);
    }
    pid_ = -1;
}
std::string Pty::read() {
    std::string s;
    char b[8192];
    while (fd_ >= 0 && s.size() < 262144) {
        ssize_t n = ::read(fd_, b, sizeof b);
        if (n > 0) { s.append(b, size_t(n)); continue; }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno == EAGAIN) break;
        stop();                                                     // the shell has ended
    }
    return s;
}
void Pty::write(std::string_view s) {
    for (int tries = 0; fd_ >= 0 && !s.empty() && tries < 200;) {
        ssize_t n = ::write(fd_, s.data(), s.size());
        if (n > 0) s.remove_prefix(size_t(n));
        else if (errno == EAGAIN) { ::usleep(1000); tries++; }
        else if (errno != EINTR) break;
    }
}
void Pty::resize(int cols, int rows) {
    winsize ws{};
    ws.ws_col = uint16_t(cols); ws.ws_row = uint16_t(rows);
    if (fd_ >= 0) ::ioctl(fd_, TIOCSWINSZ, &ws);
}

} // namespace bphone
