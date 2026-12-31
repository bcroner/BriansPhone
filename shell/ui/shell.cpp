// SPDX-License-Identifier: AGPL-3.0-or-later
#include "shell.hpp"
#include "../core/utf8.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <set>

namespace bphone {
namespace {
constexpr Color BG = 0x0F1417, CARD = 0x1B2227, CARD2 = 0x29333A, INK = 0xECF0F2, SOFT = 0x9DAAB3, FAINT = 0x66737C,
                TEAL = 0x4FD1B5, AMBER = 0xF2B84B, RED = 0xE95B5B, GREEN = 0x3FBF7F, DARK = 0x0B1512;
constexpr Color APP_COLOR[] = {0x2FA96B, 0x3D7BE0, 0xE0883A, 0x2B343B, 0xD7A62E, 0x7A5CD6, 0x3A8FA6, 0xC8506E, 0x64727C};
constexpr float TERM_SIZE = 11.6f, TERM_ROW = 14.6f;

std::string duration(int s) {
    char b[32];
    if (s >= 3600) std::snprintf(b, sizeof b, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else std::snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60);
    return b;
}
std::string watts(int mw) {
    char b[32];
    if (mw < 1000) std::snprintf(b, sizeof b, "%d mW", mw); else std::snprintf(b, sizeof b, "%.1f W", mw / 1000.0);
    return b;
}
std::string pretty(const std::string& n) {                       // 5550100123 -> (555) 010-0123
    if (n.size() == 12 && n.compare(0, 2, "+1") == 0) return "+1 (" + n.substr(2, 3) + ") " + n.substr(5, 3) + "-" + n.substr(8);
    if (n.size() == 10 && n.find_first_not_of("0123456789") == std::string::npos) return "(" + n.substr(0, 3) + ") " + n.substr(3, 3) + "-" + n.substr(6);
    return n;
}
} // namespace

const char* app_name(App a) {
    constexpr const char* n[] = {"Phone", "Messages", "Contacts", "Terminal", "Files", "Calculator", "Clock", "Dies", "Settings"};
    return n[int(a)];
}

// Emergency numbers a phone must accept with no SIM and while locked (3GPP TS 22.101, 10.1).
bool is_emergency_number(const std::string& n) {
    static const std::set<std::string> s{"112", "911", "000", "08", "110", "999", "118", "119"};
    return s.count(n) > 0;
}

double calculate(const std::string& in, bool& ok) {
    std::string e;
    for (size_t i = 0; i < in.size();) {
        uint32_t c = next_utf8(in, i);
        put_utf8(e, c == 0xD7 ? '*' : c == 0xF7 ? '/' : c == 0x2212 ? '-' : c);
    }
    struct P {
        const std::string& s; size_t i = 0; bool ok = true; int depth = 0;
        double sum() { double v = product(); while (i < s.size() && (s[i] == '+' || s[i] == '-')) { char o = s[i++]; double r = product(); v = o == '+' ? v + r : v - r; } return v; }
        double product() {
            double v = unary();
            while (i < s.size() && (s[i] == '*' || s[i] == '/')) { char o = s[i++]; double r = unary(); if (o == '/' && r == 0) ok = false; else v = o == '*' ? v * r : v / r; }
            return v;
        }
        double unary() { bool neg = false; while (i < s.size() && s[i] == '-') { neg = !neg; i++; } double v = atom(); return neg ? -v : v; }
        double atom() {
            if (i < s.size() && s[i] == '(') {
                if (++depth > 50) { ok = false; return 0; }
                i++; double v = sum(); depth--;
                if (i < s.size() && s[i] == ')') i++; else ok = false;
                return percent(v);
            }
            size_t a = i; int dots = 0;
            while (i < s.size() && ((s[i] >= '0' && s[i] <= '9') || s[i] == '.')) dots += s[i++] == '.';
            if (a == i || dots > 1 || (i == a + 1 && dots)) { ok = false; return 0; }
            return percent(std::strtod(s.substr(a, i - a).c_str(), nullptr));
        }
        double percent(double v) { while (i < s.size() && s[i] == '%') { v /= 100; i++; } return v; }
    } p{e};
    double v = p.sum();
    ok = p.ok && p.i == e.size() && std::isfinite(v);
    return v;
}

Shell::Shell(Store& st, Modem& m, SimModem* sim, int rounds) : store_(st), modem_(m), sim_(sim), pin_(st, rounds) {
    const char* h = std::getenv("HOME");
    dir_ = h && *h ? h : "/";
    modem_.on.call_changed = [this](CallState s) {
        if (s == CallState::Incoming || s == CallState::Dialing) { call_open_ = true; call_pad_ = false; dtmf_.clear(); hide_keyboard(); shade_ = false; wake(); }
        if (s == CallState::None) { call_open_ = false; }
        dirty_ = true;
    };
    modem_.on.call_ended = [this](const std::string& n, bool in, bool answered, int secs) {
        store_.add_call({wall_, n, in, answered, secs});
        if (in && !answered) notify({App::Phone, "Missed call", store_.name_for(n), n, wall_});
        else if (!in && !answered) toast("Call ended");
        else toast("Call ended, " + duration(secs));
    };
    modem_.on.sms = [this](const SmsIn& s) {
        bool looking = !locked_ && on_ && where_ == Where::App && app_ == App::Messages && same_number(thread_, s.number);
        store_.add_message({wall_, s.number, s.text, looking ? MsgState::Received : MsgState::Unread});
        if (!looking) notify({App::Messages, store_.name_for(s.number), s.text, s.number, wall_});
        dirty_ = true;
    };
    modem_.on.sms_sent = [this](int id, bool ok) {
        auto i = sending_.find(id);
        if (i != sending_.end()) { store_.set_message(i->second, ok ? MsgState::Sent : MsgState::Failed); sending_.erase(i); }
        if (!ok) toast("Text not sent");
        dirty_ = true;
    };
    locked_ = pin_.enabled();
}

// ---------------------------------------------------------------- time

void Shell::tick(int64_t now, int64_t wall) {
    if (!now_) { last_touch_ = last_power_ = now; dirty_ = true; }
    now_ = now; wall_ = wall;
    if (sim_) sim_->now = now;
    modem_.tick(now);
    if (pty_.running()) {
        std::string s = pty_.read();
        if (!s.empty()) {
            screen_.feed(s);
            if (auto r = screen_.take_reply(); !r.empty()) pty_.write(r);
            if (where_ == Where::App && app_ == App::Terminal) dirty_ = true;
        }
        if (!pty_.running()) { screen_.feed("\r\n[The shell has ended. Tap for a new one.]\r\n"); dirty_ = true; }
    }
    if (now - last_power_ >= 500) { run_power(now - last_power_); last_power_ = now; }
    int64_t tenth = where_ == Where::App && app_ == App::Clock && timer_on_ ? 100 : 1000;
    if (now / tenth != last_second_) { last_second_ = now / tenth; dirty_ = dirty_ || on_; }
    if (toast_until_ && now >= toast_until_) { toast_until_ = 0; dirty_ = true; }
    int idle = std::atoi(store_.get("sleep_s", "120").c_str());
    if (on_ && !down_ && modem_.call() == CallState::None && idle > 0 && now - last_touch_ > idle * 1000LL) { lock(); on_ = false; }
}

void Shell::run_power(int64_t dt) {
    dt = std::min<int64_t>(dt, 5000);
    bool call = modem_.call() != CallState::None;
    // What each die would like. With real hardware these come from the drivers' load counters.
    std::array<int32_t, DIES> want{on_ ? 880 : call ? 400 : 0, on_ ? 500 : 0, load_agi_, load_super_};
    if (on_ && pty_.running() && where_ == Where::App && app_ == App::Terminal) want[DIE_CPU] += 600;
    int bright = std::clamp(std::atoi(store_.get("brightness", "60").c_str()), 5, 100);
    if (gov_.dim()) bright = std::min(bright, 20);
    int32_t other = (on_ ? 300 + 1000 * bright / 100 + 250 : 6) + (call ? 1020 : 15);
    gov_.tick(int32_t(dt), want, other, body_.skin_mc, battery_, charging_);
    body_.tick(int32_t(dt), gov_.total_mw());
    if (!have_battery_) {                                        // no gauge: run the numbers on the design's 22.6 Wh cell
        sim_charge_ = std::max(0.0, sim_charge_ - double(gov_.total_mw()) * double(dt) / 3.6e9 / 22.6 * 100);
        battery_ = int(std::ceil(sim_charge_));
    }
}

std::string Shell::clock_text(int64_t w, const char* f) const {
    std::time_t t = std::time_t(w / 1000);
    std::tm tm{};
    localtime_r(&t, &tm);
    char b[80];
    std::strftime(b, sizeof b, f, &tm);
    return b;
}
std::string Shell::when_text(int64_t w) const {
    if (clock_text(w, "%Y%j") == clock_text(wall_, "%Y%j")) return clock_text(w, "%H:%M");
    return clock_text(w, clock_text(w, "%Y") == clock_text(wall_, "%Y") ? "%-d %b" : "%-d %b %Y");
}

// ---------------------------------------------------------------- input

void Shell::wake() { if (!on_) { on_ = true; dirty_ = true; } last_touch_ = now_; }

void Shell::touch_down(float x, float y) {
    bool was = on_;
    wake();
    if (!was) { down_ = false; return; }                         // the first touch only wakes the screen
    down_ = true; dragged_ = false; scrolling_ = false;
    dx0_ = dx_ = x; dy0_ = dy_ = y; down_at_ = now_;
    from_bottom_ = y > H_ - 26; from_top_ = y < 26; from_left_ = x < 14 && !from_bottom_ && !from_top_;
    scroll_start_ = scroll_id_ ? scroll_[scroll_id_] : 0;
}
void Shell::touch_move(float x, float y) {
    if (!down_) return;
    dx_ = x; dy_ = y;
    if (std::hypot(x - dx0_, y - dy0_) > 9) dragged_ = true;
    bool on_keys = kb_ != Kb::None && dy0_ > area_bottom();
    if (dragged_ && !from_bottom_ && !from_top_ && !from_left_ && !on_keys && !shade_ && scroll_id_) {
        scrolling_ = true;
        scroll_[scroll_id_] = std::clamp(scroll_start_ + dy0_ - y, 0.f, scroll_max_);
        dirty_ = true;
    }
    last_touch_ = now_;
}
void Shell::touch_up(float x, float y) {
    if (!down_) return;
    touch_move(x, y);
    down_ = false; dirty_ = true;
    float vx = x - dx0_, vy = y - dy0_;
    bool call_up = modem_.call() != CallState::None && call_open_;
    if (from_bottom_ && vy < -40) {
        if (shade_) shade_ = false;
        else if (call_up) { if (!locked_ && modem_.call() != CallState::Incoming) call_open_ = false; }
        else if (locked_) emergency_ = false;
        else if (vy < -H_ * .28f || now_ - down_at_ > 450) { hide_keyboard(); where_ = Where::Recents; }
        else go_home();
        return;
    }
    if (from_top_ && vy > 40 && !call_up) { shade_ = !emergency_; hide_keyboard(); return; }
    if (from_left_ && vx > 45) { back(); return; }
    if (shade_ && vy < -40) { shade_ = false; return; }
    if (scrolling_) return;
    bool still = std::hypot(vx, vy) < 14;
    // The topmost control that holds both the first and the last touch. Keys go by where the finger landed.
    for (size_t i = zones_.size(); i-- > 0;) {
        const Zone& z = zones_[i];
        auto in = [&](float px, float py) { return px >= z.x && px < z.x + z.w && py >= z.y && py < z.y + z.h; };
        if (!in(dx0_, dy0_)) continue;
        if (z.key || (still && in(x, y))) { auto f = z.tap; if (f) f(); }
        return;
    }
}

void Shell::key(Key k) {
    if (k == Key::Power) {
        if (on_) { lock(); on_ = false; } else wake();           // a call goes on, but the phone is locked behind it
        dirty_ = true;
        return;
    }
    bool was = on_;
    wake(); dirty_ = true;
    if (!was) return;
    if (k == Key::Home) { if (!locked_ && !(call_open_ && modem_.call() == CallState::Incoming)) go_home(); return; }
    if (k == Key::Back) { back(); return; }
    if (k == Key::Recents) { if (!locked_) { hide_keyboard(); shade_ = false; where_ = Where::Recents; } return; }
    if (locked_) {
        if (k == Key::Backspace) pop_utf8(emergency_ ? dial_ : pin_entry_);
        if (k == Key::Enter && !emergency_ && !pin_entry_.empty()) unlock_with(pin_entry_);
        if (k == Key::Escape) emergency_ = false;
        return;
    }
    if (!focus_ && where_ == Where::App && app_ == App::Terminal) {
        if (shade_ || call_open_) { if (k == Key::Escape) back(); return; }
        bool a = screen_.app_keys();
        switch (k) {
            case Key::Enter: term_send("\r"); break;
            case Key::Backspace: term_send("\x7f"); break;
            case Key::Escape: term_send("\x1b"); break;
            case Key::Tab: term_send("\t"); break;
            case Key::Up: term_send(a ? "\x1bOA" : "\x1b[A"); break;
            case Key::Down: term_send(a ? "\x1bOB" : "\x1b[B"); break;
            case Key::Right: term_send(a ? "\x1bOC" : "\x1b[C"); break;
            case Key::Left: term_send(a ? "\x1bOD" : "\x1b[D"); break;
            default: break;
        }
        return;
    }
    if (k == Key::Backspace) {
        if (focus_) pop_utf8(*focus_);
        else if (where_ == Where::App && app_ == App::Calculator) press("⌫");
        else if (where_ == Where::App && app_ == App::Phone) pop_utf8(dial_);
    } else if (k == Key::Enter) { if (focus_ || (where_ == Where::App && app_ == App::Calculator)) press("⏎"); }
    else if (k == Key::Escape) back();
}

void Shell::type(std::string_view s, bool ctrl) {
    bool was = on_;
    wake(); dirty_ = true;
    if (!was) return;
    if (locked_) {
        std::string& t = emergency_ ? dial_ : pin_entry_;
        for (char c : s) if (c >= '0' && c <= '9' && t.size() < 12) t += c;
        return;
    }
    if (call_open_ && modem_.call() == CallState::Active) { for (char c : s) { modem_.dtmf(c); dtmf_ += c; } return; }
    if (focus_) {
        if (kb_ == Kb::Digits) { for (char c : s) if (std::string("0123456789+*#").find(c) != std::string::npos) *focus_ += c; }
        else *focus_ += s;
        return;
    }
    if (where_ != Where::App) return;
    if (app_ == App::Terminal) {
        if (ctrl && s.size() == 1) { char c = char(s[0] & 0x1f); term_send({&c, 1}); }
        else term_send(s);
    } else if (app_ == App::Phone && phone_tab_ == 0) dial_ += clean_number(s);
    else if (app_ == App::Calculator) for (char c : s) press(c == '*' ? "×" : c == '/' ? "÷" : c == '-' ? "−" : std::string(1, c));
}

bool Shell::tap_label(const std::string& l) {
    for (size_t i = zones_.size(); i-- > 0;) if (zones_[i].label == l) { last_touch_ = now_; dirty_ = true; auto f = zones_[i].tap; f(); return true; }
    return false;
}
bool Shell::has_label(const std::string& l) const { return std::any_of(zones_.begin(), zones_.end(), [&](auto& z) { return z.label == l; }); }
std::string Shell::terminal_text() const { std::string s; for (int y = 0; y < screen_.rows(); y++) s += screen_.text_row(y) + "\n"; return s; }

// ---------------------------------------------------------------- actions

void Shell::go_home() { hide_keyboard(); shade_ = false; call_open_ = false; where_ = Where::Home; }

void Shell::open(App a) {
    if (locked_) return;
    hide_keyboard(); shade_ = false;
    app_ = a; where_ = Where::App;
    recents_.erase(std::remove(recents_.begin(), recents_.end(), a), recents_.end());
    recents_.insert(recents_.begin(), a);
    if (a == App::Terminal) {
        if (!pty_.running()) { const char* h = std::getenv("HOME"); if (!pty_.start(screen_.cols(), screen_.rows(), h ? h : "")) screen_.feed("Could not start a shell.\r\n"); }
        show_keyboard(nullptr, Kb::Text);
    }
    if (a == App::Files) list_dir();
}

void Shell::back() {
    dirty_ = true;
    if (shade_) { shade_ = false; return; }
    if (locked_) { emergency_ = false; pin_entry_.clear(); return; }
    if (call_open_ && modem_.call() != CallState::None) { if (modem_.call() != CallState::Incoming) call_open_ = false; return; }
    if (kb_ != Kb::None) { hide_keyboard(); return; }
    if (where_ != Where::App) { where_ = Where::Home; return; }
    if (app_ == App::Messages && (composing_ || !thread_.empty())) { composing_ = false; thread_.clear(); return; }
    if (app_ == App::Contacts && (adding_ || remove_contact_ >= 0)) { adding_ = false; remove_contact_ = -1; return; }
    if (app_ == App::Settings && setting_pin_) { setting_pin_ = false; new_pin_.clear(); return; }
    if (app_ == App::Files && !viewing_.empty()) { viewing_.clear(); return; }
    if (app_ == App::Files && dir_.has_relative_path()) { dir_ = dir_.parent_path(); list_dir(); return; }
    go_home();
}

void Shell::lock() {
    hide_keyboard(); shade_ = false; emergency_ = false; pin_entry_.clear(); dial_.clear();
    new_pin_.clear(); setting_pin_ = false;
    locked_ = true; dirty_ = true;
}

void Shell::unlock_with(std::string p) {
    pin_entry_.clear();
    if (pin_.check(p, wall_)) { locked_ = false; emergency_ = false; }
    else if (int w = pin_.wait_s(wall_)) toast("Wrong PIN. Wait " + duration(w));
    else toast("Wrong PIN");
}

void Shell::notify(Notice n) {
    if (n.app == App::Messages) std::erase_if(notices_, [&](auto& o) { return o.app == n.app && same_number(o.number, n.number); });
    notices_.insert(notices_.begin(), std::move(n));
    if (notices_.size() > 20) notices_.pop_back();
    wake(); dirty_ = true;
}

void Shell::open_thread(const std::string& n) {
    thread_ = n; composing_ = false; sms_text_.clear();
    store_.mark_read(n);
    std::erase_if(notices_, [&](auto& o) { return o.app == App::Messages && same_number(o.number, n); });
    open(App::Messages);
    scroll_[20] = 1e6f;                                          // the newest text is at the bottom
}

void Shell::send_text() {
    std::string to = composing_ ? clean_number(sms_to_) : thread_;
    if (composing_ && to.empty())
        for (auto& c : store_.contacts) if (c.name == sms_to_) to = clean_number(c.number);
    if (to.empty()) { toast("Enter a phone number"); return; }
    if (sms_text_.empty()) return;
    if (!modem_.registered()) { toast("No network"); return; }
    int id = modem_.send_sms(to, sms_text_);
    if (id < 0) { toast("Text not sent"); return; }
    sending_[id] = store_.add_message({wall_, to, sms_text_, MsgState::Sending});
    sms_text_.clear();
    if (composing_) { composing_ = false; sms_to_.clear(); thread_ = to; hide_keyboard(); }
    scroll_[20] = 1e6f;
}

void Shell::term_send(std::string_view s) {
    if (!pty_.running()) { open(App::Terminal); return; }
    term_scroll_ = 0;
    pty_.write(s);
}

void Shell::list_dir() {
    files_.clear(); viewing_.clear(); scroll_[30] = 0;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir_, std::filesystem::directory_options::skip_permission_denied, ec), end; !ec && it != end && files_.size() < 2000; it.increment(ec)) {
        std::string n = it->path().filename().string();
        std::error_code e2;
        if (n.empty() || n[0] == '.') continue;
        files_.emplace_back(n, it->is_directory(e2));
    }
    if (ec) toast("Can't open this folder");
    std::sort(files_.begin(), files_.end(), [](auto& a, auto& b) { return a.second != b.second ? a.second : a.first < b.first; });
}

// A key on the screen keyboard or the calculator.
void Shell::press(const std::string& k) {
    dirty_ = true;
    if (where_ == Where::App && app_ == App::Calculator && !focus_) {
        if (k == "C") { calc_.clear(); calc_result_.clear(); }
        else if (k == "⌫") pop_utf8(calc_);
        else if (k == "=" || k == "⏎") {
            bool ok; double v = calculate(calc_, ok);
            if (calc_.empty()) return;
            if (!ok) { calc_result_ = "Can't work that out"; return; }
            char b[40]; std::snprintf(b, sizeof b, "%.12g", v);
            calc_ = b; calc_result_.clear();
        } else if (calc_.size() < 60 && std::string("0123456789.+()%×÷−").find(k) != std::string::npos) { calc_ += k; calc_result_.clear(); }
        return;
    }
    if (k == "⇧") { shift_ = !shift_; return; }
    if (k == "?123" || k == "ABC") { symbols_ = !symbols_; return; }
    if (k == "Ctrl") { ctrl_ = !ctrl_; return; }
    if (!focus_) {
        if (where_ != Where::App || app_ != App::Terminal) return;
        if (k == "⌫") key(Key::Backspace); else if (k == "⏎") key(Key::Enter);
        else if (k == "Esc") key(Key::Escape); else if (k == "Tab") key(Key::Tab);
        else if (k == "↑") key(Key::Up); else if (k == "↓") key(Key::Down);
        else if (k == "←") key(Key::Left); else if (k == "→") key(Key::Right);
        else type(k, std::exchange(ctrl_, false));
        shift_ = false;
        return;
    }
    if (k == "⌫") pop_utf8(*focus_);
    else if (k == "⏎") {
        if (focus_ == &sms_text_) *focus_ += "\n";
        else if (focus_ == &sms_to_) show_keyboard(&sms_text_, Kb::Text);
        else if (focus_ == &contact_name_) show_keyboard(&contact_number_, Kb::Digits);
        else hide_keyboard();
    } else if (focus_->size() < 4000) { *focus_ += k; shift_ = false; }
}

// ---------------------------------------------------------------- building blocks

void Shell::zone(float x, float y, float w, float h, std::string l, std::function<void()> f, bool k) { zones_.push_back({x, y, w, h, std::move(l), std::move(f), k}); }

void Shell::button(Canvas& c, float x, float y, float w, float h, const std::string& l, Color bg, Color fg, std::function<void()> f) {
    c.box(x, y, w, h, bg, h / 2);
    c.text(x + w / 2, y + h / 2 + 5, l, 14, fg, Face::Medium, Align::Center);
    zone(x, y, w, h, l, std::move(f));
}

void Shell::title_bar(Canvas& c, const std::string& t, std::function<void()> b) {
    float x = 20;
    if (b) {
        c.line(28, 58, 20, 66, 2, INK); c.line(20, 66, 28, 74, 2, INK); c.line(20, 66, 36, 66, 2, INK);
        zone(4, 42, 48, 48, "Back", b);
        x = 56;
    }
    c.text(x, 73, c.fit(t, 250, 22, Face::Medium), 22, INK, Face::Medium);
}

void Shell::text_field(Canvas& c, float x, float y, float w, float h, std::string& v, const std::string& hint, Kb k) {
    bool f = focus_ == &v;
    c.box(x, y, w, h, CARD2, 14);
    if (f) { c.box(x, y, w, h, TEAL, 14); c.box(x + 1.5f, y + 1.5f, w - 3, h - 3, CARD2, 12.5f); }
    auto lines = c.wrap(v, w - 32, 15);
    size_t room = std::max<size_t>(1, size_t((h - 16) / 20)), from = lines.size() > room ? lines.size() - room : 0;
    float ty = room == 1 ? y + h / 2 + 5 : y + 26;
    if (v.empty()) c.text(x + 16, ty, hint, 15, FAINT);
    for (size_t i = from; i < lines.size(); i++, ty += 20) {
        float wd = c.text(x + 16, ty, lines[i], 15, INK);
        if (f && i + 1 == lines.size()) c.box(x + 17 + wd, ty - 14, 1.5f, 18, TEAL);
    }
    zone(x, y, w, h, hint, [this, &v, k] { show_keyboard(&v, k); });
}

bool Shell::toggle(Canvas& c, float y, const std::string& l, const std::string& note, bool on) {
    c.text(20, y + 24, l, 16, INK);
    if (!note.empty()) c.text(20, y + 43, note, 13, SOFT);
    c.box(294, y + 14, 46, 26, on ? TEAL : CARD2, 13);
    c.disc(on ? 327 : 307, y + 27, 9.5f, on ? DARK : SOFT);
    return on;
}

void Shell::row_line(Canvas& c, float y) { c.box(20, y, 320, 1, CARD2); }

void Shell::begin_scroll(Canvas& c, float top, float bottom) {
    scroll_max_ = 0;
    c.clip(0, top, 360, bottom - top);
}
void Shell::end_scroll(Canvas& c, float content) {
    c.unclip();
    // Contents are drawn shifted by the last frame's scroll; keep it inside what there is.
    float& s = scroll_[scroll_id_];
    scroll_max_ = std::max(0.f, content + s - area_bottom());
    if (s > scroll_max_) { s = scroll_max_; dirty_ = true; }
}

void Shell::icon(Canvas& c, App a, float x, float y, float z) {
    float u = z / 48, cx = x + z / 2, cy = y + z / 2;
    c.box(x, y, z, z, APP_COLOR[int(a)], z * .3f);
    auto L = [&](float x0, float y0, float x1, float y1, float w = 3) { c.line(cx + x0 * u, cy + y0 * u, cx + x1 * u, cy + y1 * u, w * u, 0xFFFFFF); };
    auto B = [&](float px, float py, float w, float h, float r, Color k = 0xFFFFFF) { c.box(cx + px * u, cy + py * u, w * u, h * u, k, r * u); };
    Color own = APP_COLOR[int(a)];
    switch (a) {
        case App::Phone: L(-9, -8, -8, -2, 5.5f); L(-8, -2, 2, 8, 4); L(2, 8, 8, 9, 5.5f); break;
        case App::Messages: B(-12, -10, 24, 17, 5); L(-6, 6, -8, 12, 5); B(-7, -5, 14, 2, 1, own); B(-7, 0, 9, 2, 1, own); break;
        case App::Contacts: c.disc(cx, cy - 5 * u, 5.5f * u, 0xFFFFFF); B(-10, 3, 20, 9, 4.5f); break;
        case App::Terminal: c.line(cx - 10 * u, cy - 7 * u, cx - 3 * u, cy, 3 * u, TEAL); c.line(cx - 3 * u, cy, cx - 10 * u, cy + 7 * u, 3 * u, TEAL); L(0, 8, 10, 8); break;
        case App::Files: B(-12, -10, 11, 8, 2); B(-12, -6, 24, 16, 2.5f); break;
        case App::Calculator: L(-9, -7, -3, -7, 2.5f); L(-6, -10, -6, -4, 2.5f); L(3, -7, 9, -7, 2.5f); L(-8, 4, -4, 9, 2.5f); L(-4, 4, -8, 9, 2.5f); L(3, 5, 9, 5, 2.5f); L(3, 9, 9, 9, 2.5f); break;
        case App::Clock: c.ring(cx, cy, 11 * u, 2.5f * u, 0xFFFFFF); L(0, 0, 0, -7, 2.5f); L(0, 0, 5, 3, 2.5f); break;
        case App::Dies: for (int i = 0; i < 4; i++) B(i % 2 ? 1.5f : -10.5f, i / 2 ? 1.5f : -10.5f, 9, 9, 2); break;
        case App::Settings:
            for (int i = 0; i < 3; i++) { float ly = float(i) * 8 - 8; L(-11, ly, 11, ly, 2.2f); c.disc(cx + (i == 1 ? 5 : -4) * u, cy + ly * u, 3.6f * u, 0xFFFFFF); }
            break;
        default: break;
    }
}

void Shell::dial_pad(Canvas& c, float y, std::function<void(char)> f) {
    const char* sub[] = {"", "ABC", "DEF", "GHI", "JKL", "MNO", "PQRS", "TUV", "WXYZ", "", "+", ""};
    for (int i = 0; i < 12; i++) {
        char k = "123456789*0#"[i];
        float x = 68 + float(i % 3) * 112, ky = y + float(i / 3) * 68;
        c.disc(x, ky + 30, 30, CARD2);
        c.text(x, ky + (sub[i][0] ? 33 : 39), std::string(1, k), 24, INK, Face::Regular, Align::Center);
        c.text(x, ky + 47, sub[i], 9, SOFT, Face::Medium, Align::Center);
        zone(x - 40, ky, 80, 62, std::string(1, k), [f, k] { f(k); }, true);
    }
}

// ---------------------------------------------------------------- frame

void Shell::draw(Canvas& c) {
    H_ = c.height();
    zones_.clear();
    int shown = scroll_id_;
    scroll_id_ = 0; scroll_max_ = 0;
    dirty_ = false;
    c.unclip();
    if (!on_) { c.box(0, 0, 360, H_, 0x000000); return; }
    bool call = call_open_ && modem_.call() != CallState::None;
    if (call) draw_call(c);
    else if (locked_) draw_lock(c);
    else if (where_ == Where::Home) draw_home(c);
    else if (where_ == Where::Recents) draw_recents(c);
    else {
        c.box(0, 0, 360, H_, BG);
        switch (app_) {
            case App::Phone: draw_phone(c, false); break;
            case App::Messages: draw_messages(c); break;
            case App::Contacts: draw_contacts(c); break;
            case App::Terminal: draw_terminal(c); break;
            case App::Files: draw_files(c); break;
            case App::Calculator: draw_calculator(c); break;
            case App::Clock: draw_clock(c); break;
            case App::Dies: draw_dies(c); break;
            case App::Settings: draw_settings(c); break;
            default: break;
        }
    }
    if (kb_ != Kb::None && !call && !locked_) draw_keyboard(c);
    if (modem_.call() != CallState::None && !call) {              // a call behind another app
        c.box(80, 26, 200, 26, GREEN, 13);
        c.text(180, 44, "Return to call  " + duration(modem_.call_seconds()), 13, DARK, Face::Medium, Align::Center);
        zone(80, 26, 200, 26, "Return to call", [this] { call_open_ = true; hide_keyboard(); });
    }
    if (shade_ && !call) draw_shade(c);
    draw_status(c, true);
    c.box(126, H_ - 11, 108, 4, INK, 2, .75f);
    if (toast_until_) {
        float w = c.measure(toast_, 14) + 36, y = 34;
        c.box(180 - w / 2, y, w, 36, 0xE4E9EC, 18);
        c.text(180, y + 23, toast_, 14, 0x182026, Face::Regular, Align::Center);
    }
    if (shown != scroll_id_ && scroll_id_) dirty_ = true;
    int limit = std::clamp(std::atoi(store_.get("brightness", "60").c_str()), 5, 100);
    if (gov_.dim()) c.dim(limit > 20 ? .45f : 0);
}

void Shell::draw_status(Canvas& c, bool) {
    c.text(18, 19, clock_text(wall_, "%H:%M"), 13, INK, Face::Medium);
    float x = 342;
    std::string b = std::to_string(battery_) + "%";
    c.text(x, 19, b, 12, INK, Face::Medium, Align::Right);
    x -= c.measure(b, 12, Face::Medium) + 26;
    c.box(x, 9, 19, 10, INK, 3, .35f); c.box(x + 19.5f, 12, 2, 4, INK, 1, .35f);
    c.box(x + 1.5f, 10.5f, 16 * float(battery_) / 100, 7, charging_ ? GREEN : battery_ < 15 ? RED : INK, 1.5f);
    x -= 22;
    for (int i = 0; i < 4; i++) c.box(x + float(i) * 4, 17 - float(i) * 2.6f - 2, 3, float(i) * 2.6f + 4, INK, 1, i < modem_.bars() ? 1 : .3f);
    std::string net = !modem_.ready() ? "No modem" : !modem_.registered() ? "No service" : modem_.simulated() ? "Simulated" : modem_.carrier();
    c.text(x - 8, 19, c.fit(net, 90, 11), 11, modem_.simulated() ? AMBER : INK, Face::Regular, Align::Right);
    float nx = 60;
    for (size_t i = 0; i < std::min<size_t>(3, notices_.size()); i++, nx += 11) c.disc(nx, 14, 3.2f, APP_COLOR[int(notices_[i].app)] == 0x3D7BE0 ? 0x7FB0FF : GREEN);
}

void Shell::draw_lock(Canvas& c) {
    c.gradient(0x14342F, 0x0B1013);
    if (emergency_) { draw_phone(c, true); return; }
    c.text(180, 150, clock_text(wall_, "%H:%M"), 76, INK, Face::Regular, Align::Center);
    c.text(180, 182, clock_text(wall_, "%A %-d %B"), 16, 0xC2D2CE, Face::Regular, Align::Center);
    float y = 208;
    size_t room = pin_.enabled() ? 1 : 4;
    for (size_t i = 0; i < std::min(room, notices_.size()); i++, y += 62) {
        auto& n = notices_[i];
        c.box(20, y, 320, 54, 0xFFFFFF, 16, .09f);
        icon(c, n.app, 32, y + 12, 30);
        // With a PIN set, the lock screen says that something came, not what it says.
        c.text(74, y + 23, c.fit(pin_.enabled() ? (n.app == App::Messages ? "New text" : n.title) : n.title, 220, 14, Face::Medium), 14, INK, Face::Medium);
        c.text(74, y + 42, c.fit(pin_.enabled() ? "Unlock to see it" : n.body, 250, 13), 13, 0xC2D2CE);
    }
    if (!pin_.enabled()) {
        c.text(180, H_ - 74, "Tap to unlock", 15, 0xC2D2CE, Face::Regular, Align::Center);
        zone(0, 30, 360, H_ - 60, "Tap to unlock", [this] { locked_ = false; });
        return;
    }
    int w = pin_.wait_s(wall_);
    if (w) c.text(180, 302, "Too many tries. Wait " + duration(w), 15, AMBER, Face::Regular, Align::Center);
    else if (pin_entry_.empty()) c.text(180, 302, "Enter your PIN", 15, 0xC2D2CE, Face::Regular, Align::Center);
    else for (size_t i = 0; i < pin_entry_.size(); i++) c.disc(180 + (float(i) - float(pin_entry_.size() - 1) / 2) * 18, 297, 5, INK);
    for (int i = 0; i < 12; i++) {
        std::string k = i < 9 ? std::to_string(i + 1) : i == 9 ? "⌫" : i == 10 ? "0" : "OK";
        float x = 76 + float(i % 3) * 104, ky = 326 + float(i / 3) * 84;
        c.disc(x, ky + 36, 35, i == 11 ? TEAL : 0xFFFFFF, i == 11 ? 1 : i == 9 ? 0 : .1f);
        if (i == 9) { c.line(x - 9, ky + 36, x + 10, ky + 36, 2, INK); c.line(x - 9, ky + 36, x - 2, ky + 29, 2, INK); c.line(x - 9, ky + 36, x - 2, ky + 43, 2, INK); }
        else c.text(x, ky + (i == 11 ? 42 : 46), k, i == 11 ? 17 : 28, i == 11 ? DARK : INK, i == 11 ? Face::Medium : Face::Regular, Align::Center);
        zone(x - 40, ky, 80, 76, k, [this, k] {
            if (k == "⌫") pop_utf8(pin_entry_);
            else if (k == "OK") { if (!pin_entry_.empty()) unlock_with(pin_entry_); }
            else if (pin_entry_.size() < 12) pin_entry_ += k;
        }, true);
    }
    c.text(180, H_ - 66, "Emergency call", 15, INK, Face::Medium, Align::Center);
    zone(100, H_ - 94, 160, 48, "Emergency call", [this] { emergency_ = true; dial_.clear(); });
}

void Shell::draw_home(Canvas& c) {
    c.gradient(0x17423B, 0x0C1114);
    c.text(28, 132, clock_text(wall_, "%H:%M"), 64, INK);
    c.text(31, 160, clock_text(wall_, "%A %-d %B"), 16, 0xC2D2CE);
    const App grid[] = {App::Contacts, App::Files, App::Calculator, App::Clock, App::Dies, App::Settings};
    auto put = [&](App a, float x, float y, bool label) {
        icon(c, a, x - 28, y, 56);
        if (label) c.text(x, y + 76, app_name(a), 12.5f, INK, Face::Regular, Align::Center);
        if (a == App::Messages && store_.unread()) {
            c.disc(x + 24, y + 4, 10, RED);
            c.text(x + 24, y + 8.5f, std::to_string(std::min(99, store_.unread())), 12, 0xFFFFFF, Face::Medium, Align::Center);
        }
        zone(x - 42, y - 8, 84, 92, app_name(a), [this, a] { open(a); });
    };
    for (size_t i = 0; i < std::size(grid); i++) put(grid[i], 60 + float(i % 4) * 80, H_ - 358 + float(i / 4) * 104, true);
    c.box(16, H_ - 122, 328, 84, 0xFFFFFF, 28, .08f);
    const App dock[] = {App::Phone, App::Messages, App::Terminal};
    for (size_t i = 0; i < 3; i++) put(dock[i], 74 + float(i) * 106, H_ - 108, false);
}

void Shell::draw_recents(Canvas& c) {
    c.gradient(0x10262A, 0x0C1114);
    c.text(20, 73, "Recent apps", 22, INK, Face::Medium);
    if (recents_.empty()) c.text(180, H_ / 2, "Nothing open", 16, SOFT, Face::Regular, Align::Center);
    float y = 100;
    for (App a : recents_) {
        c.box(16, y, 328, 60, CARD, 18);
        icon(c, a, 28, y + 12, 36);
        c.text(78, y + 36, app_name(a), 17, INK);
        zone(16, y, 270, 60, app_name(a), [this, a] { open(a); });
        c.line(308, y + 24, 320, y + 36, 2, SOFT); c.line(320, y + 24, 308, y + 36, 2, SOFT);
        zone(290, y, 54, 60, std::string("Close ") + app_name(a), [this, a] {
            recents_.erase(std::remove(recents_.begin(), recents_.end(), a), recents_.end());
            if (a == App::Terminal) { pty_.stop(); screen_ = Screen(50, 30); }
        });
        y += 68;
    }
}

void Shell::draw_shade(Canvas& c) {
    zone(0, 0, 360, H_, "", [this] { shade_ = false; });
    c.box(0, 0, 360, H_, 0x000000, 0, .55f);
    float h = 152 + (locked_ && pin_.enabled() ? 26 : std::max<float>(1, float(std::min<size_t>(notices_.size(), 6))) * 66);
    c.box(8, 30, 344, h, CARD, 24);
    zone(8, 30, 344, h, "", [] {});
    int br = std::clamp(std::atoi(store_.get("brightness", "60").c_str()), 5, 100);
    c.text(28, 62, "Brightness", 13, SOFT);
    c.box(28, 74, 304, 34, CARD2, 17); c.box(28, 74, std::max(34.f, 304 * float(br) / 100), 34, TEAL, 17);
    for (int i = 0; i < 10; i++) zone(28 + float(i) * 30.4f, 68, 30.4f, 46, "Brightness " + std::to_string(i * 10 + 10), [this, i] { store_.set("brightness", std::to_string(i * 10 + 10)); }, true);
    char b[90];
    std::snprintf(b, sizeof b, "%s of %s", watts(gov_.total_mw()).c_str(), watts(gov_.budget_mw()).c_str());
    c.text(28, 138, "Power now", 13, SOFT); c.text(332, 138, b, 13, INK, Face::Regular, Align::Right);
    std::snprintf(b, sizeof b, "%.1f °C", body_.skin_mc / 1000.0);
    c.text(28, 160, "Body temperature", 13, SOFT); c.text(332, 160, b, 13, INK, Face::Regular, Align::Right);
    if (locked_ && pin_.enabled()) { c.text(180, 192, "Unlock to see notifications", 13, SOFT, Face::Regular, Align::Center); return; }
    float y = 178;
    if (notices_.empty()) c.text(180, y + 36, "No notifications", 14, SOFT, Face::Regular, Align::Center);
    for (size_t i = 0; i < std::min<size_t>(6, notices_.size()); i++, y += 66) {
        auto n = notices_[i];
        c.box(18, y, 324, 58, CARD2, 16);
        icon(c, n.app, 30, y + 13, 32);
        c.text(74, y + 25, c.fit(n.title, 190, 15, Face::Medium), 15, INK, Face::Medium);
        c.text(74, y + 44, c.fit(n.body, 254, 13), 13, SOFT);
        c.text(330, y + 24, when_text(n.when), 11, SOFT, Face::Regular, Align::Right);
        zone(18, y, 324, 58, "Notification " + n.title, [this, n, i] {
            notices_.erase(notices_.begin() + long(i)); shade_ = false; locked_ = false;
            if (n.app == App::Messages) open_thread(n.number); else { phone_tab_ = 1; open(App::Phone); }
        });
    }
}

void Shell::draw_keyboard(Canvas& c) {
    float y = area_bottom();
    c.box(0, y, 360, H_ - y, 0x161C20);
    zone(0, y, 360, H_ - y - 26, "", [] {});
    auto keycap = [&](float x, float ky, float w, const std::string& k, const std::string& show, bool special, bool on = false) {
        c.box(x + 2.5f, ky + 3, w - 5, 40, on ? TEAL : special ? 0x222B31 : 0x313C44, 8);
        Color ink = on ? DARK : INK;
        float mx = x + w / 2, my = ky + 23;
        if (k == "⌫") { c.line(mx - 8, my, mx + 9, my, 2, ink); c.line(mx - 8, my, mx - 2, my - 6, 2, ink); c.line(mx - 8, my, mx - 2, my + 6, 2, ink); }
        else if (k == "⇧") { c.line(mx, my - 7, mx - 7, my, 2, ink); c.line(mx, my - 7, mx + 7, my, 2, ink); c.line(mx, my - 6, mx, my + 8, 2, ink); }
        else if (k == "⏎") { c.line(mx + 8, my - 6, mx + 8, my + 2, 2, ink); c.line(mx + 8, my + 2, mx - 7, my + 2, 2, ink); c.line(mx - 7, my + 2, mx - 2, my - 3, 2, ink); c.line(mx - 7, my + 2, mx - 2, my + 7, 2, ink); }
        else c.text(mx, ky + 29, show, show.size() > 2 ? 13 : 19, ink, Face::Regular, Align::Center);
        zone(x, ky, w, 46, k, [this, k] { press(k); }, true);
    };
    if (kb_ == Kb::Digits) {
        const char* k[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "+", "0", "⌫"};
        for (int i = 0; i < 12; i++) keycap(8 + float(i % 3) * 114.7f, y + 8 + float(i / 3) * 50, 114.7f, k[i], k[i], i == 9 || i == 11);
        return;
    }
    if (term_keys()) {
        const char* k[] = {"Esc", "Tab", "Ctrl", "←", "↓", "↑", "→"};
        for (int i = 0; i < 7; i++) {
            bool on = i == 2 && ctrl_;
            c.box(6 + float(i) * 49.8f, y + 8, 46, 30, on ? TEAL : 0x222B31, 8);
            c.text(29 + float(i) * 49.8f, y + 28, k[i], 13, on ? DARK : INK, i > 2 ? Face::Mono : Face::Regular, Align::Center);
            zone(4 + float(i) * 49.8f, y + 4, 49.8f, 38, k[i], [this, s = std::string(k[i])] { press(s); }, true);
        }
        y += 40;
    }
    const char* rows[2][3] = {{"qwertyuiop", "asdfghjkl", "zxcvbnm"}, {"1234567890", "@#$%&-+()", "*\"':;!?"}};
    const char* rows2[3] = {"1234567890", "~`|{}[]<>", "=_^\\/;\""};
    y += 8;
    for (int r = 0; r < 3; r++) {
        std::string k = symbols_ ? (shift_ ? rows2[r] : rows[1][r]) : rows[0][r];
        float x = 180 - float(k.size()) * 17.6f;
        for (char ch : k) { std::string s(1, shift_ && !symbols_ ? char(std::toupper(ch)) : ch); keycap(x, y + float(r) * 50, 35.2f, s, s, false); x += 35.2f; }
    }
    keycap(4, y + 100, 50, "⇧", "", true, shift_); keycap(306, y + 100, 50, "⌫", "", true);
    keycap(4, y + 150, 56, symbols_ ? "ABC" : "?123", symbols_ ? "ABC" : "?123", true);
    keycap(60, y + 150, 36, ",", ",", true);
    keycap(96, y + 150, 168, " ", "", false);
    keycap(264, y + 150, 36, symbols_ ? "/" : ".", symbols_ ? "/" : ".", true);
    keycap(300, y + 150, 56, "⏎", "", true, focus_ != nullptr);
}

// ---------------------------------------------------------------- calls

void Shell::draw_call(Canvas& c) {
    CallState s = modem_.call();
    c.gradient(s == CallState::Incoming ? 0x1B4A3A : 0x16303A, 0x0B1013);
    std::string n = modem_.peer(), who = store_.name_for(n);
    const char* st = s == CallState::Incoming ? "Incoming call" : s == CallState::Dialing ? "Calling" : s == CallState::Ringing ? "Ringing" : "";
    c.text(180, 108, *st ? st : duration(modem_.call_seconds()), 16, 0xC2D2CE, Face::Regular, Align::Center);
    c.text(180, 152, c.fit(who == n ? pretty(n) : who, 330, 32), 32, INK, Face::Regular, Align::Center);
    if (who != n) c.text(180, 180, pretty(n), 15, 0xC2D2CE, Face::Regular, Align::Center);
    if (modem_.simulated()) c.text(180, 208, "Simulated call, no sound", 13, AMBER, Face::Regular, Align::Center);
    auto round = [&](float x, float y, Color k, const std::string& l, bool down, std::function<void()> f) {
        c.disc(x, y, 34, k);
        float d = down ? 1 : 0;                                  // handset, lying flat to hang up
        if (d > 0) { c.line(x - 13, y + 3, x - 12, y + 1, 9, 0xFFFFFF); c.line(x - 10, y - 1, x + 10, y - 1, 6, 0xFFFFFF); c.line(x + 13, y + 3, x + 12, y + 1, 9, 0xFFFFFF); }
        else { c.line(x - 10, y - 9, x - 9, y - 3, 7, 0xFFFFFF); c.line(x - 9, y - 3, x + 3, y + 9, 5, 0xFFFFFF); c.line(x + 3, y + 9, x + 9, y + 10, 7, 0xFFFFFF); }
        c.text(x, y + 56, l, 13, INK, Face::Regular, Align::Center);
        zone(x - 44, y - 44, 88, 108, l, std::move(f));
    };
    if (s == CallState::Incoming) {
        round(96, H_ - 150, RED, "Decline", true, [this] { modem_.hang_up(); });
        round(264, H_ - 150, GREEN, "Answer", false, [this] { modem_.answer(); });
        return;
    }
    if (call_pad_) {
        c.text(180, 260, c.fit(dtmf_, 320, 22), 22, INK, Face::Regular, Align::Center);
        dial_pad(c, 286, [this](char k) { modem_.dtmf(k); dtmf_ += k; });
    }
    if (s == CallState::Active) button(c, 120, H_ - 236, 120, 38, call_pad_ ? "Hide keypad" : "Keypad", 0x2B4650, INK, [this] { call_pad_ = !call_pad_; });
    round(180, H_ - 140, RED, "Hang up", true, [this] { modem_.hang_up(); });
}

void Shell::draw_phone(Canvas& c, bool sos) {
    auto dial = [this](const std::string& n) {
        if (!is_emergency_number(n) && !modem_.registered()) toast("No network");
        else if (!modem_.dial(n)) toast("Can't call that number");
        else dial_.clear();
    };
    if (sos) {
        c.text(180, 78, "Emergency call", 20, INK, Face::Medium, Align::Center);
        if (modem_.simulated()) c.text(180, 100, "Simulated: this cannot reach emergency services", 13, AMBER, Face::Regular, Align::Center);
    } else {
        title_bar(c, "Phone");
        const char* tabs[] = {"Keypad", "Recent"};
        for (int i = 0; i < 2; i++) {
            float x = 20 + float(i) * 92;
            c.box(x, 88, 84, 32, phone_tab_ == i ? TEAL : CARD2, 16);
            c.text(x + 42, 109, tabs[i], 14, phone_tab_ == i ? DARK : INK, Face::Medium, Align::Center);
            zone(x, 84, 84, 40, tabs[i], [this, i] { phone_tab_ = i; if (i == 1) std::erase_if(notices_, [](auto& n) { return n.app == App::Phone; }); });
        }
        if (phone_tab_ == 1) {
            scroll_id_ = 10;
            begin_scroll(c, 130, area_bottom());
            float y = 130 - scroll_[10];
            if (store_.calls.empty()) c.text(180, 300, "No calls yet", 16, SOFT, Face::Regular, Align::Center);
            for (size_t i = store_.calls.size(); i-- > 0; y += 62) {
                if (y < 60 || y > H_) continue;
                auto r = store_.calls[i];
                bool missed = r.incoming && !r.answered;
                std::string nm = store_.name_for(r.number);
                float d = r.incoming ? 1 : -1;                   // the arrow points in or out
                Color k = missed ? RED : r.incoming ? TEAL : SOFT;
                c.line(24, y + 38 - 4 * d - 4, 34, y + 26 + 4 * d + 4, 2, k);
                if (r.incoming) { c.line(34, y + 34, 34, y + 26, 2, k, 0); c.line(24, y + 30, 34, y + 34, 2, k, 0); }
                c.disc(r.incoming ? 34 : 34, r.incoming ? y + 34 : y + 26, 2.6f, k);
                c.text(52, y + 27, c.fit(nm == r.number ? pretty(nm) : nm, 210, 16), 16, missed ? RED : INK);
                c.text(52, y + 46, missed ? "Missed" : !r.answered ? "No answer" : std::string(r.incoming ? "Incoming, " : "Outgoing, ") + duration(r.secs), 13, SOFT);
                c.text(340, y + 27, when_text(r.when), 12, SOFT, Face::Regular, Align::Right);
                row_line(c, y + 60);
                zone(0, std::max(130.f, y), 360, 60, "Call " + nm, [dial, r] { dial(r.number); });
            }
            end_scroll(c, y);
            return;
        }
    }
    float py = H_ - 400;
    std::string shown = dial_, name = store_.name_for(dial_);
    float size = shown.size() > 14 ? 24 : 34;
    c.text(180, py - 60, c.fit(pretty(shown), 320, size), size, INK, Face::Regular, Align::Center);
    if (!dial_.empty() && name != dial_ && !sos) c.text(180, py - 30, name, 15, TEAL, Face::Regular, Align::Center);
    dial_pad(c, py, [this](char k) { if (dial_.size() < 20) dial_ += k; });
    float by = py + 308;
    c.disc(180, by, 32, GREEN);
    c.line(170, by - 9, 171, by - 3, 7, 0xFFFFFF); c.line(171, by - 3, 183, by + 9, 5, 0xFFFFFF); c.line(183, by + 9, 189, by + 10, 7, 0xFFFFFF);
    zone(140, by - 34, 80, 68, "Call", [this, dial, sos] {
        if (dial_.empty()) { if (!sos && !store_.calls.empty()) dial_ = store_.calls.back().number; return; }
        if (sos && !is_emergency_number(dial_)) { toast("Emergency numbers only"); return; }
        dial(dial_);
    });
    if (!dial_.empty()) {
        c.line(283, by, 302, by, 2, INK); c.line(283, by, 290, by - 7, 2, INK); c.line(283, by, 290, by + 7, 2, INK);
        zone(262, by - 34, 70, 68, "Delete", [this] { pop_utf8(dial_); }, true);
    }
    if (sos) { c.text(68, by + 5, "Cancel", 15, INK, Face::Medium, Align::Center); zone(28, by - 34, 80, 68, "Cancel", [this] { emergency_ = false; dial_.clear(); }); }
}

// ---------------------------------------------------------------- texts and contacts

void Shell::draw_messages(Canvas& c) {
    auto send_box = [&] {
        size_t lines = std::clamp<size_t>(c.wrap(sms_text_, 226, 15).size(), 1, 4);
        float h = 28 + float(lines) * 20, y = area_bottom() - h - 8;
        text_field(c, 12, y, 270, h, sms_text_, "Text message", Kb::Text);
        bool can = !sms_text_.empty();
        c.disc(320, y + h - 24, 24, can ? TEAL : CARD2);
        c.line(311, y + h - 24, 329, y + h - 24, 2.5f, can ? DARK : SOFT); c.line(329, y + h - 24, 322, y + h - 31, 2.5f, can ? DARK : SOFT); c.line(329, y + h - 24, 322, y + h - 17, 2.5f, can ? DARK : SOFT);
        zone(292, y + h - 52, 64, 56, "Send", [this] { send_text(); });
        int parts = sms_parts(sms_text_);
        if (parts > 1) c.text(282, y - 6, std::to_string(parts) + " texts", 12, SOFT, Face::Regular, Align::Right);
        return y - (parts > 1 ? 20.f : 6.f);
    };
    if (composing_) {
        title_bar(c, "New text", [this] { hide_keyboard(); back(); });
        text_field(c, 12, 96, 336, 48, sms_to_, "Name or number", Kb::Text);
        float y = 156;
        if (focus_ == &sms_to_)
            for (auto& p : store_.contacts) {
                if (y > area_bottom() - 100) break;
                auto low = [](std::string s) { std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) { return char(std::tolower(ch)); }); return s; };
                if (low(p.name).find(low(sms_to_)) == std::string::npos || p.name == sms_to_) continue;
                c.text(28, y + 24, c.fit(p.name, 180, 16), 16, INK); c.text(332, y + 24, pretty(p.number), 13, SOFT, Face::Regular, Align::Right);
                zone(12, y, 336, 38, "To " + p.name, [this, p] { sms_to_ = p.name; show_keyboard(&sms_text_, Kb::Text); });
                y += 38;
            }
        send_box();
        return;
    }
    if (thread_.empty()) {
        title_bar(c, "Messages");
        scroll_id_ = 21;
        begin_scroll(c, 88, area_bottom());
        float y = 88 - scroll_[21];
        std::vector<const Message*> last;
        for (size_t i = store_.messages.size(); i-- > 0;) {
            auto& m = store_.messages[i];
            if (std::none_of(last.begin(), last.end(), [&](auto* o) { return same_number(o->number, m.number); })) last.push_back(&m);
        }
        if (last.empty()) c.text(180, 300, "No texts yet", 16, SOFT, Face::Regular, Align::Center);
        for (auto* m : last) {
            bool un = m->state == MsgState::Unread;
            std::string nm = store_.name_for(m->number), num = m->number;
            c.disc(40, y + 34, 20, un ? TEAL : CARD2);
            size_t k = 0; std::string first; put_utf8(first, nm.empty() || nm[0] == '+' || std::isdigit(uint8_t(nm[0])) ? '#' : next_utf8(nm, k));
            c.text(40, y + 40, first, 17, un ? DARK : INK, Face::Medium, Align::Center);
            c.text(74, y + 29, c.fit(nm == num ? pretty(nm) : nm, 200, 16, un ? Face::Medium : Face::Regular), 16, INK, un ? Face::Medium : Face::Regular);
            std::string t = m->text; std::replace(t.begin(), t.end(), '\n', ' ');
            c.text(74, y + 49, c.fit((m->mine() ? "You: " : "") + t, 262, 14), 14, un ? INK : SOFT);
            c.text(340, y + 28, when_text(m->when), 12, SOFT, Face::Regular, Align::Right);
            zone(0, std::max(88.f, y), 360, 68, nm, [this, num] { open_thread(num); });
            y += 68;
        }
        end_scroll(c, y + 70);
        button(c, 226, area_bottom() - 60, 118, 46, "New text", TEAL, DARK, [this] { composing_ = true; sms_to_.clear(); sms_text_.clear(); show_keyboard(&sms_to_, Kb::Text); });
        return;
    }
    std::string nm = store_.name_for(thread_);
    float bottom = send_box();
    scroll_id_ = 20;
    begin_scroll(c, 92, bottom);
    float y = 100 - scroll_[20];
    int64_t before = 0;
    for (auto& m : store_.messages) {
        if (!same_number(m.number, thread_)) continue;
        if (m.when - before > 3600000) { c.text(180, y + 18, clock_text(m.when, "%-d %b, %H:%M"), 12, FAINT, Face::Regular, Align::Center); y += 30; }
        before = m.when;
        auto lines = c.wrap(m.text, 236, 15);
        float w = 0, h = float(lines.size()) * 20 + 16;
        for (auto& l : lines) w = std::max(w, c.measure(l, 15));
        w += 26;
        float x = m.mine() ? 348 - w : 12;
        if (y + h > 60 && y < H_) {
            c.box(x, y, w, h, m.mine() ? 0x1F6F5F : CARD2, 16);
            for (size_t i = 0; i < lines.size(); i++) c.text(x + 13, y + 23 + float(i) * 20, lines[i], 15, INK);
        }
        y += h + 6;
        if (m.state == MsgState::Failed || m.state == MsgState::Sending) {
            c.text(348, y + 8, m.state == MsgState::Failed ? "Not sent" : "Sending", 12, m.state == MsgState::Failed ? RED : SOFT, Face::Regular, Align::Right);
            y += 18;
        }
    }
    c.unclip();
    float& s = scroll_[20];
    scroll_max_ = std::max(0.f, y + s - bottom + 4);
    if (s > scroll_max_) { s = scroll_max_; dirty_ = true; }
    title_bar(c, nm == thread_ ? pretty(nm) : nm, [this] { hide_keyboard(); back(); });
    c.line(318, 58, 319, 63, 5, TEAL); c.line(319, 63, 329, 73, 3.5f, TEAL); c.line(329, 73, 334, 74, 5, TEAL);
    zone(300, 42, 56, 48, "Call", [this] { if (!modem_.dial(thread_)) toast("Can't call that number"); });
}

void Shell::draw_contacts(Canvas& c) {
    if (adding_) {
        title_bar(c, "New contact", [this] { hide_keyboard(); back(); });
        text_field(c, 12, 100, 336, 50, contact_name_, "Name", Kb::Text);
        text_field(c, 12, 162, 336, 50, contact_number_, "Phone number", Kb::Digits);
        button(c, 12, 228, 336, 48, "Save", TEAL, DARK, [this] {
            std::string n = clean_number(contact_number_);
            if (contact_name_.empty()) { toast("Enter a name"); return; }
            if (n.empty()) { toast("Enter a phone number"); return; }
            store_.add_contact({contact_name_, n});
            contact_name_.clear(); contact_number_.clear(); adding_ = false; hide_keyboard();
        });
        return;
    }
    if (remove_contact_ >= 0 && size_t(remove_contact_) < store_.contacts.size()) {
        auto p = store_.contacts[size_t(remove_contact_)];
        title_bar(c, p.name, [this] { back(); });
        c.text(20, 116, pretty(p.number), 18, SOFT);
        button(c, 12, 144, 336, 48, "Call", GREEN, DARK, [this, p] { if (!modem_.dial(p.number)) toast("Can't call that number"); });
        button(c, 12, 202, 336, 48, "Send a text", TEAL, DARK, [this, p] { remove_contact_ = -1; open_thread(clean_number(p.number)); });
        button(c, 12, 284, 336, 48, "Delete contact", CARD2, RED, [this] { store_.remove_contact(size_t(remove_contact_)); remove_contact_ = -1; toast("Contact deleted"); });
        return;
    }
    title_bar(c, "Contacts");
    scroll_id_ = 25;
    begin_scroll(c, 88, area_bottom());
    float y = 88 - scroll_[25];
    if (store_.contacts.empty()) c.text(180, 300, "No contacts yet", 16, SOFT, Face::Regular, Align::Center);
    for (size_t i = 0; i < store_.contacts.size(); i++, y += 56) {
        auto& p = store_.contacts[i];
        size_t k = 0; std::string f; if (!p.name.empty()) put_utf8(f, next_utf8(p.name, k));
        c.disc(40, y + 28, 18, CARD2); c.text(40, y + 34, f, 16, TEAL, Face::Medium, Align::Center);
        c.text(72, y + 25, c.fit(p.name, 260, 16), 16, INK); c.text(72, y + 44, pretty(p.number), 13, SOFT);
        zone(0, std::max(88.f, y), 360, 56, p.name, [this, i] { remove_contact_ = int(i); });
    }
    end_scroll(c, y + 70);
    button(c, 208, area_bottom() - 60, 136, 46, "New contact", TEAL, DARK, [this] { adding_ = true; contact_name_.clear(); contact_number_.clear(); show_keyboard(&contact_name_, Kb::Text); });
}

// ---------------------------------------------------------------- the other apps

void Shell::draw_terminal(Canvas& c) {
    float cw = c.measure("M", TERM_SIZE, Face::Mono), bottom = area_bottom();
    int cols = int(352 / cw), rows = std::max(4, int((bottom - 34) / TERM_ROW));
    if (cols != screen_.cols() || rows != screen_.rows()) { screen_.resize(cols, rows); pty_.resize(cols, rows); }
    c.box(0, 0, 360, H_, 0x0B0F11);
    int hist = int(screen_.history().size());
    scroll_id_ = 0;
    auto draw_row = [&](const Cell* r, int n, float y) {
        for (int x = 0; x < n; x++) {
            float px = 4 + float(x) * cw;
            if (r[x].bg) c.box(px, y, cw + .3f, TERM_ROW, r[x].bg);
            if (r[x].ch != ' ') { std::string s; put_utf8(s, r[x].ch); c.text(px, y + 11.2f, s, TERM_SIZE, r[x].fg ? r[x].fg : r[x].bold ? 0xFFFFFF : 0xD5DAE0, Face::Mono); }
        }
    };
    if (down_ && dragged_ && dy0_ > 30 && dy0_ < bottom && !from_left_) term_scroll_ = std::clamp(term_scroll_ + (dy_ - dy0_) / 90, 0.f, float(hist));
    int up = std::min(int(term_scroll_), hist);
    for (int y = 0; y < rows; y++) {
        int k = y - up;
        float py = 32 + float(y) * TERM_ROW;
        if (k >= 0) { if (k < screen_.rows()) draw_row(&screen_.at(0, k), screen_.cols(), py); }
        else { auto& r = screen_.history()[size_t(hist + k)]; draw_row(r.data(), std::min(int(r.size()), cols), py); }
    }
    if (screen_.cursor_visible() && !up) c.box(4 + float(screen_.cx()) * cw, 32 + float(screen_.cy()) * TERM_ROW, cw, TERM_ROW, TEAL, 1, .6f);
    zone(0, 30, 360, bottom - 30, "Terminal screen", [this] {
        if (!pty_.running()) open(App::Terminal);
        else if (kb_ == Kb::None) show_keyboard(nullptr, Kb::Text);
    });
}

void Shell::draw_files(Canvas& c) {
    scroll_id_ = viewing_.empty() ? 30 : 31;
    float y = 88 - scroll_[scroll_id_];
    begin_scroll(c, 88, area_bottom());
    if (!viewing_.empty()) {
        int n = 0;
        for (auto& l : c.wrap(view_text_, 328, 12, Face::Mono)) { if (y > 70 && y < H_) c.text(16, y + 14, l, 12, INK, Face::Mono); y += 16; if (++n > 3000) break; }
        end_scroll(c, y);
        title_bar(c, viewing_, [this] { back(); });
        return;
    }
    if (files_.empty()) c.text(180, 300, "This folder is empty", 16, SOFT, Face::Regular, Align::Center);
    for (auto& [n, d] : files_) {
        if (y > 40 && y < H_) {
            if (d) { c.box(20, y + 14, 11, 7, AMBER, 2); c.box(20, y + 17, 26, 18, AMBER, 3); }
            else { c.box(23, y + 11, 20, 26, CARD2, 3); c.box(27, y + 19, 12, 2, SOFT, 1); c.box(27, y + 25, 12, 2, SOFT, 1); }
            c.text(60, y + 30, c.fit(n, 284, 15), 15, INK);
            zone(0, std::max(88.f, y), 360, 48, n, [this, n = n, d = d] {
                if (d) { dir_ /= n; list_dir(); return; }
                std::error_code ec;
                if (!std::filesystem::is_regular_file(dir_ / n, ec)) { toast("Can't open this"); return; }
                std::ifstream in(dir_ / n, std::ios::binary);
                std::string t(65536, 0);
                in.read(t.data(), long(t.size())); t.resize(size_t(in.gcount()));
                if (!in.eof() && !in) { toast("Can't open this file"); return; }
                if (t.find('\0') != std::string::npos) { toast("Not a text file"); return; }
                view_text_ = t; viewing_ = n; scroll_[31] = 0;
            });
        }
        y += 48;
    }
    end_scroll(c, y);
    std::string t = dir_.filename().string();
    title_bar(c, t.empty() ? "Files" : t, dir_.has_relative_path() ? std::function<void()>([this] { back(); }) : std::function<void()>{});
}

void Shell::draw_calculator(Canvas& c) {
    title_bar(c, "Calculator");
    float size = calc_.size() > 14 ? 26 : 42;
    auto l = c.wrap(calc_.empty() ? "0" : calc_, 320, size);
    float y = 250;
    for (size_t i = l.size() > 3 ? l.size() - 3 : 0; i < l.size(); i++) c.text(340, y - float(l.size() - 1 - i) * (size + 6), l[i], size, calc_.empty() ? FAINT : INK, Face::Regular, Align::Right);
    bool ok; double v = calculate(calc_, ok);
    std::string r = calc_result_;
    if (r.empty() && ok && calc_.find_first_not_of("0123456789.") != std::string::npos) { char b[40]; std::snprintf(b, sizeof b, "= %.12g", v); r = b; }
    c.text(340, 290, r, 18, SOFT, Face::Regular, Align::Right);
    const char* k[] = {"C", "(", ")", "÷", "7", "8", "9", "×", "4", "5", "6", "−", "1", "2", "3", "+", "0", ".", "%", "="};
    float top = H_ - 446;
    for (int i = 0; i < 20; i++) {
        float x = 52 + float(i % 4) * 85.3f, ky = top + float(i / 4) * 82;
        bool op = i % 4 == 3, eq = i == 19, fn = i < 3;
        c.disc(x, ky + 36, 36, eq ? TEAL : op ? 0x2F4F4A : fn ? 0x222B31 : CARD2);
        c.text(x, ky + 45, k[i], 25, eq ? DARK : op ? TEAL : INK, Face::Regular, Align::Center);
        zone(x - 42, ky, 84, 76, k[i], [this, s = std::string(k[i])] { press(s); }, true);
    }
}

void Shell::draw_clock(Canvas& c) {
    title_bar(c, "Clock");
    c.text(180, 190, clock_text(wall_, "%H:%M:%S"), 58, INK, Face::Regular, Align::Center);
    c.text(180, 222, clock_text(wall_, "%A %-d %B %Y"), 16, SOFT, Face::Regular, Align::Center);
    c.text(180, 244, clock_text(wall_, "UTC%z"), 13, FAINT, Face::Regular, Align::Center);
    int64_t t = timer_kept_ + (timer_on_ ? now_ - timer_start_ : 0);
    c.box(16, 290, 328, 210, CARD, 24);
    c.text(180, 326, "Stopwatch", 14, SOFT, Face::Regular, Align::Center);
    c.text(180, 396, duration(int(t / 1000)) + "." + std::to_string(t / 100 % 10), 48, INK, Face::Regular, Align::Center);
    button(c, 40, 430, 132, 46, timer_on_ ? "Stop" : "Start", timer_on_ ? RED : TEAL, DARK, [this] {
        if (timer_on_) timer_kept_ += now_ - timer_start_; else timer_start_ = now_;
        timer_on_ = !timer_on_;
    });
    button(c, 188, 430, 132, 46, "Reset", CARD2, INK, [this] { timer_kept_ = 0; timer_start_ = now_; });
}

void Shell::draw_dies(Canvas& c) {
    title_bar(c, "Dies");
    c.text(20, 96, "Simulated: there are no drivers for the dies yet", 13, AMBER);
    const char* job[] = {"Runs Linux and every app", "Draws the screen", "For the assistant, not written yet", "For the 3SAT solver"};
    float y = 110;
    for (int i = 0; i < DIES; i++) {
        auto& d = gov_.die(i);
        c.box(12, y, 336, 92, CARD, 18);
        Color k = d.state == DieState::Run ? TEAL : d.state == DieState::Idle ? AMBER : FAINT;
        c.disc(32, y + 24, 5, k);
        c.text(46, y + 29, die_name(i), 15, INK, Face::Medium);
        c.text(332, y + 29, watts(gov_.die_mw(i)), 15, INK, Face::Regular, Align::Right);
        c.text(46, y + 49, job[i], 13, SOFT);
        std::string st = gov_.parked(i) ? "Resting, too warm" : (i == DIE_AGI ? load_agi_ : i == DIE_SUPER ? load_super_ : 0) && !Governor::allowed(i, battery_, charging_) ? "Held, low battery" : state_name(d.state);
        c.text(46, y + 71, st, 13, k == FAINT ? SOFT : k);
        c.box(46, y + 80, 286, 4, CARD2, 2);
        c.box(46, y + 80, 286 * std::min(1.f, float(gov_.die_mw(i)) / float(gov_.cfg.max_mw[i])), 4, k, 2);
        if (i >= DIE_AGI) {
            int32_t& load = i == DIE_AGI ? load_agi_ : load_super_;
            bool on = load > 0;
            c.box(236, y + 42, 96, 30, on ? TEAL : CARD2, 15);
            c.text(284, y + 62, on ? "Stop test" : "Test load", 13, on ? DARK : INK, Face::Medium, Align::Center);
            zone(226, y + 36, 116, 44, std::string(on ? "Stop " : "Test ") + die_name(i), [this, i, &load] { load = load ? 0 : gov_.cfg.max_mw[i]; });
        }
        y += 100;
    }
    c.box(12, y, 336, 122, CARD, 18);
    char b[64];
    c.text(32, y + 28, "Body", 14, SOFT); std::snprintf(b, sizeof b, "%.1f °C, limit %d °C", body_.skin_mc / 1000.0, gov_.cfg.limit_mc / 1000);
    c.text(332, y + 28, b, 14, INK, Face::Regular, Align::Right);
    float t = std::clamp((float(body_.skin_mc) - 20000) / 23000, 0.f, 1.f);
    c.box(32, y + 38, 300, 6, CARD2, 3); c.box(32, y + 38, std::max(6.f, 300 * t), 6, t > .93f ? RED : t > .75f ? AMBER : TEAL, 3);
    c.text(32, y + 68, "Using", 14, SOFT); c.text(332, y + 68, watts(gov_.total_mw()), 14, INK, Face::Regular, Align::Right);
    c.text(32, y + 90, "Allowed now", 14, SOFT); c.text(332, y + 90, watts(gov_.budget_mw()), 14, INK, Face::Regular, Align::Right);
    c.text(32, y + 111, gov_.dim() ? "Too warm: screen dimmed" : gov_.held_back() ? "Slowed to stay under the limit" : "Nothing is being slowed", 13, gov_.held_back() ? AMBER : SOFT);
}

void Shell::draw_settings(Canvas& c) {
    if (setting_pin_) {
        title_bar(c, pin_.enabled() ? "Change PIN" : "Set a PIN", [this] { hide_keyboard(); back(); });
        text_field(c, 12, 100, 336, 50, new_pin_, "4 to 12 digits", Kb::Digits);
        button(c, 12, 164, 336, 48, "Save PIN", TEAL, DARK, [this] {
            if (!pin_.set(new_pin_)) { toast("Use 4 to 12 digits"); return; }
            new_pin_.clear(); setting_pin_ = false; hide_keyboard(); toast("PIN set");
        });
        c.text(20, 242, "There is no way to recover a forgotten PIN.", 13, SOFT);
        return;
    }
    title_bar(c, "Settings");
    scroll_id_ = 40;
    begin_scroll(c, 88, area_bottom());
    float y = 88 - scroll_[40];
    auto row = [&](const std::string& l, const std::string& v, std::function<void()> f) {
        c.text(20, y + 32, l, 16, INK); c.text(340, y + 32, c.fit(v, 190, 14), 14, SOFT, Face::Regular, Align::Right);
        row_line(c, y + 52);
        if (f) zone(0, std::max(88.f, y), 360, 52, l, std::move(f));
        y += 53;
    };
    auto head = [&](const std::string& l) { c.text(20, y + 30, l, 13, TEAL, Face::Medium); y += 38; };
    head("Security");
    row(pin_.enabled() ? "Change PIN" : "Set a PIN", pin_.enabled() ? "On" : "Off", [this] { setting_pin_ = true; new_pin_.clear(); show_keyboard(&new_pin_, Kb::Digits); });
    if (pin_.enabled()) row("Turn off PIN", "", [this] { pin_.clear(); toast("PIN turned off"); });
    head("Screen");
    int sl = std::atoi(store_.get("sleep_s", "120").c_str());
    row("Turn off after", sl == 0 ? "Never" : sl < 60 ? std::to_string(sl) + " seconds" : std::to_string(sl / 60) + (sl < 120 ? " minute" : " minutes"),
        [this, sl] { store_.set("sleep_s", sl == 30 ? "60" : sl == 60 ? "120" : sl == 120 ? "600" : sl == 600 ? "0" : "30"); });
    row("Brightness", store_.get("brightness", "60") + "%", [this] { shade_ = true; });
    head("Network");
    row("Carrier", !modem_.ready() ? "No modem" : modem_.registered() ? modem_.carrier() : "No service", {});
    if (sim_) {
        row("Try an incoming call", "Simulated", [this] { sim_->incoming_call("+15550100142"); });
        row("Try an incoming text", "Simulated", [this] { sim_->incoming_sms("+15550100142", "Hello from the simulated network."); });
    }
    head("About");
    row("BriansPhone", "4 dies, 256 GB, 16 TB", {});
    row("Storage", store_.ok() ? "Working" : "Can't save", {});
    end_scroll(c, y + 20);
}

} // namespace bphone
