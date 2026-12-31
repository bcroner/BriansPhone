// SPDX-License-Identifier: AGPL-3.0-or-later
// The phone's screen: lock screen, home, apps, notifications, keyboard, calls.
// It owns no hardware: whoever runs it passes in touches, keys and the time,
// and asks for a picture.
#pragma once
#include "../core/modem.hpp"
#include "../core/power.hpp"
#include "../core/sim_modem.hpp"
#include "../core/store.hpp"
#include "../core/term.hpp"
#include "canvas.hpp"
#include <functional>
#include <optional>

namespace bphone {

enum class App : uint8_t { Phone, Messages, Contacts, Terminal, Files, Calculator, Clock, Dies, Settings, Count };
enum class Key : uint8_t { Enter, Backspace, Escape, Tab, Up, Down, Left, Right, Home, Back, Recents, Power };

const char* app_name(App);
double calculate(const std::string& expression, bool& ok);
bool is_emergency_number(const std::string&);

class Shell {
public:
    Shell(Store&, Modem&, SimModem* sim, int pin_rounds = 100000);

    // Time: steady for timing, wall for clocks and records. Both in milliseconds.
    void tick(int64_t steady_ms, int64_t wall_ms);
    void draw(Canvas&);
    bool dirty() const { return dirty_; }

    void touch_down(float x, float y);
    void touch_move(float x, float y);
    void touch_up(float x, float y);
    void key(Key);
    void type(std::string_view utf8, bool ctrl = false);
    void set_battery(int percent, bool charging) { battery_ = percent; charging_ = charging; have_battery_ = true; }

    // For the tests.
    bool locked() const { return locked_; }
    bool screen_on() const { return on_; }
    std::optional<App> app() const { return where_ == Where::App ? std::optional<App>(app_) : std::nullopt; }
    Governor& power() { return gov_; }
    BodyModel& body() { return body_; }
    std::string terminal_text() const;
    bool tap_label(const std::string&);                   // presses the control with this label; false if there is none
    bool has_label(const std::string&) const;
    std::string field() const { return focus_ ? *focus_ : ""; }
    void open(App);

private:
    enum class Where : uint8_t { Home, App, Recents };
    enum class Kb : uint8_t { None, Text, Digits };
    struct Zone { float x, y, w, h; std::string label; std::function<void()> tap; bool key; };
    struct Notice { App app; std::string title, body, number; int64_t when; };

    // building blocks
    void zone(float x, float y, float w, float h, std::string label, std::function<void()> f, bool key = false);
    void button(Canvas&, float x, float y, float w, float h, const std::string& label, Color bg, Color fg, std::function<void()>);
    void title_bar(Canvas&, const std::string& title, std::function<void()> back = {});
    void text_field(Canvas&, float x, float y, float w, float h, std::string& value, const std::string& hint, Kb);
    bool toggle(Canvas&, float y, const std::string& label, const std::string& note, bool on);
    void icon(Canvas&, App, float x, float y, float size);
    void begin_scroll(Canvas&, float top, float bottom);
    void end_scroll(Canvas&, float content_bottom);
    void row_line(Canvas&, float y);
    void dial_pad(Canvas&, float y, std::function<void(char)>);

    // screens
    void draw_status(Canvas&, bool on_wallpaper);
    void draw_lock(Canvas&);
    void draw_home(Canvas&);
    void draw_recents(Canvas&);
    void draw_shade(Canvas&);
    void draw_keyboard(Canvas&);
    void draw_call(Canvas&);
    void draw_phone(Canvas&, bool emergency_only);
    void draw_messages(Canvas&);
    void draw_contacts(Canvas&);
    void draw_terminal(Canvas&);
    void draw_files(Canvas&);
    void draw_calculator(Canvas&);
    void draw_clock(Canvas&);
    void draw_dies(Canvas&);
    void draw_settings(Canvas&);

    // actions
    void go_home();
    void back();
    void lock();
    void wake();
    void unlock_with(std::string pin);              // by value: it empties the entry box first
    void open_thread(const std::string& number);
    void send_text();
    void press(const std::string& key_label);
    void term_send(std::string_view);
    void toast(std::string s) { toast_ = std::move(s); toast_until_ = now_ + 2600; dirty_ = true; }
    void notify(Notice);
    void show_keyboard(std::string* f, Kb k) { focus_ = f; kb_ = k; shift_ = symbols_ = false; dirty_ = true; }
    void hide_keyboard() { focus_ = nullptr; kb_ = Kb::None; dirty_ = true; }
    void list_dir();
    void run_power(int64_t dt);
    std::string clock_text(int64_t wall, const char* fmt) const;
    std::string when_text(int64_t wall) const;
    float kb_height() const { return kb_ == Kb::None ? 0 : KB_H + (term_keys() ? 40 : 0); }
    float area_bottom() const { return H_ - 24 - kb_height(); }
    bool term_keys() const { return !focus_ && kb_ == Kb::Text; }

    static constexpr float KB_H = 222;
    Store& store_; Modem& modem_; SimModem* sim_; PinLock pin_;
    Governor gov_; BodyModel body_;
    int64_t now_ = 0, wall_ = 0, last_touch_ = 0, last_power_ = 0, last_second_ = 0;
    float H_ = 780;
    bool dirty_ = true, on_ = true, locked_ = true, shade_ = false, emergency_ = false, call_open_ = false, call_pad_ = false;
    int battery_ = 86; bool charging_ = false, have_battery_ = false;
    double sim_charge_ = 86;
    Where where_ = Where::Home; App app_ = App::Phone;
    std::vector<App> recents_;
    std::vector<Zone> zones_;
    std::vector<Notice> notices_;
    std::string toast_; int64_t toast_until_ = 0;
    std::map<int, size_t> sending_;

    // touch
    bool down_ = false, dragged_ = false, from_bottom_ = false, from_top_ = false, from_left_ = false;
    float dx0_ = 0, dy0_ = 0, dx_ = 0, dy_ = 0; int64_t down_at_ = 0;
    std::map<int, float> scroll_; int scroll_id_ = 0; float scroll_max_ = 0, scroll_start_ = 0; bool scrolling_ = false;

    // text entry
    std::string* focus_ = nullptr; Kb kb_ = Kb::None; bool shift_ = false, symbols_ = false, ctrl_ = false;

    // app state
    std::string pin_entry_, dial_, sms_text_, sms_to_, thread_, contact_name_, contact_number_, new_pin_, dtmf_, calc_, calc_result_;
    int phone_tab_ = 0; bool composing_ = false, adding_ = false, setting_pin_ = false;
    int remove_contact_ = -1;
    Screen screen_{50, 30}; Pty pty_; float term_scroll_ = 0;
    std::filesystem::path dir_; std::vector<std::pair<std::string, bool>> files_; std::string viewing_, view_text_;
    int64_t timer_start_ = 0, timer_kept_ = 0; bool timer_on_ = false;
    int32_t load_agi_ = 0, load_super_ = 0;
};

} // namespace bphone
