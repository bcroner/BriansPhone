// SPDX-License-Identifier: AGPL-3.0-or-later
// Uses the phone the way a person would: finds controls by their labels, taps
// them at their place on the screen, and looks at what happened.
// With a folder as the second argument it also saves pictures of the screens.
#include "check.hpp"
#include "../ui/shell.hpp"
#include <cstdlib>
#include <ctime>
#include <unistd.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "../third_party/stb_image_write.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
using namespace bphone;

struct Phone {
    Store store{""};
    SimModem sim;
    Modem modem{sim};
    Shell sh{store, modem, &sim, 1000};
    Fonts& fonts;
    std::string shots;
    int w = 720, h = 1560;
    std::vector<uint32_t> px;
    int64_t t = 1000, wall = 1798718400000 + 9 * 3600000 + 41 * 60000;   // 31 Dec 2026
    Phone(Fonts& f, std::string s) : fonts(f), shots(std::move(s)), px(size_t(w * h)) { run(1500); }
    void frame() { Canvas c(px.data(), w, h, fonts); sh.draw(c); }
    void run(int ms) { for (int i = 0; i < ms; i += 50) { t += 50; wall += 50; sh.tick(t, wall); } frame(); }
    void tap(const std::string& l) {
        bool ok = sh.tap_label(l);
        if (!ok) std::cerr << "no control called \"" << l << "\"\n";
        CHECK(ok);
        run(100);
    }
    void swipe(float x0, float y0, float x1, float y1) { sh.touch_down(x0, y0); for (int i = 1; i <= 5; i++) sh.touch_move(x0 + (x1 - x0) * float(i) / 5, y0 + (y1 - y0) * float(i) / 5); sh.touch_up(x1, y1); run(100); }
    void touch(float x, float y) { sh.touch_down(x, y); sh.touch_up(x, y); run(100); }
    void type(const std::string& s) { for (char c : s) { std::string k(1, c); tap(k == "\n" ? "⏎" : k); } }
    void shot(const std::string& n) {
        if (shots.empty()) return;
        frame();
        std::vector<uint8_t> rgb(px.size() * 3);
        for (size_t i = 0; i < px.size(); i++) { rgb[3 * i] = uint8_t(px[i] >> 16); rgb[3 * i + 1] = uint8_t(px[i] >> 8); rgb[3 * i + 2] = uint8_t(px[i]); }
        stbi_write_png((shots + "/" + n + ".png").c_str(), w, h, 3, rgb.data(), w * 3);
    }
};

int main(int argc, char** argv) {
    ::setenv("TZ", "UTC", 1); ::tzset();
    ::setenv("SHELL", "/bin/sh", 1); ::setenv("PS1", "$ ", 1); ::unsetenv("ENV");
    char tmp[] = "/tmp/bphone-home-XXXXXX";
    std::string home = ::mkdtemp(tmp);
    ::setenv("HOME", home.c_str(), 1);
    Fonts fonts;
    if (!fonts.load(argc > 1 ? argv[1] : "shell/fonts")) { std::cerr << "fonts not found\n"; return 1; }
    Phone p(fonts, argc > 2 ? argv[2] : "");

    // Sums
    auto calc = [](const std::string& s) { bool ok; double v = calculate(s, ok); return ok ? v : -12345; };
    CHECK_EQ(calc("2+3×4"), 14.0); CHECK_EQ(calc("(2+3)×4−10÷4"), 17.5); CHECK_EQ(calc("−3−−2"), -1.0); CHECK_EQ(calc("50%×8"), 4.0);
    for (auto bad : {"", "2+", "1÷0", "(1", "1.2.3", ".", "2(3)", "abc"}) CHECK_EQ(calc(bad), -12345.0);
    CHECK_EQ(calc(std::string(500, '(')), -12345.0);

    // Home, with nothing set up
    CHECK(!p.sh.locked());
    p.shot("home");
    for (int a = 0; a < int(App::Count); a++) CHECK(p.sh.has_label(app_name(App(a))));

    // Contacts through the screen keyboard
    p.tap("Contacts"); p.tap("New contact");
    p.tap("⇧"); p.type("A"); p.type("da"); CHECK_EQ(p.sh.field(), "Ada");
    p.tap("⏎"); p.type("5550100123"); p.tap("Save");
    CHECK_EQ(p.store.contacts.size(), size_t(1)); CHECK_EQ(p.store.contacts[0].number, "5550100123");
    p.store.add_contact({"Grace", "+15550100142"}); p.store.add_contact({"Linus", "5550100177"});
    p.shot("contacts");
    p.tap("Ada"); p.tap("Call"); p.run(300);
    CHECK(p.modem.call() == CallState::Dialing);
    p.run(6000); CHECK(p.modem.call() == CallState::Active);
    p.shot("call");
    p.tap("Keypad"); p.tap("5"); CHECK_EQ(std::count(p.sim.log.begin(), p.sim.log.end(), "AT+VTS=5"), 1);
    // Leave the call for another app and come back
    p.sh.key(Key::Back); p.run(100); p.sh.key(Key::Home); p.run(100); CHECK(p.modem.call() == CallState::Active);
    p.tap("Return to call"); p.tap("Hang up"); p.run(300);
    CHECK(p.modem.call() == CallState::None); CHECK_EQ(p.store.calls.size(), size_t(1)); CHECK(p.store.calls[0].answered);

    // Dial by hand; the keypad key under the finger, at its place on the screen
    p.sh.open(App::Phone); p.run(100);
    p.touch(180, 780 - 400 + 30); CHECK(p.sh.has_label("Delete"));        // "2"
    p.tap("Delete"); CHECK(!p.sh.has_label("Delete"));
    for (char c : std::string("5550100177")) p.tap(std::string(1, c));
    p.shot("keypad");
    p.tap("Call"); p.run(300); CHECK_EQ(p.modem.peer(), "5550100177"); p.tap("Hang up"); p.run(300);
    CHECK_EQ(p.store.calls.size(), size_t(2)); CHECK(!p.store.calls[1].answered);

    // Texts
    p.sh.open(App::Messages); p.run(100); p.tap("New text"); p.type("gra"); p.tap("To Grace"); p.type("hi there"); 
    CHECK(p.sh.tap_label("Send")); CHECK(p.store.messages[0].state == MsgState::Sending);
    p.run(500); CHECK(p.store.messages[0].state == MsgState::Sent); CHECK_EQ(p.sim.sent[0].text, "hi there"); CHECK_EQ(p.sim.sent[0].number, "+15550100142");
    p.run(4000); CHECK_EQ(p.store.messages.size(), size_t(2)); CHECK(p.store.messages[1].state == MsgState::Received);   // it was on the screen
    p.sim.auto_reply = false;
    p.tap("Text message"); p.sh.type("Long one: grüße, 日本 🎉 " + std::string(150, 'x')); p.run(50); p.tap("Send"); p.run(800);
    CHECK_EQ(p.sim.sent.size(), size_t(4)); p.shot("texts");
    p.sh.key(Key::Home); p.run(50);
    p.sim.incoming_sms("+15550100142", "See you at 8?"); p.run(500); CHECK_EQ(p.store.unread(), 1);
    p.swipe(180, 5, 180, 300); p.shot("shade");
    p.tap("Notification Grace"); CHECK(p.sh.app() == App::Messages); CHECK_EQ(p.store.unread(), 0);

    // Terminal: a real shell, typed on the screen keyboard
    p.sh.open(App::Terminal); p.run(300);
    p.type("echo brian"); p.tap("?123"); p.type("$(("); p.type("6*7))"); p.tap("ABC"); p.tap("⏎");
    for (int i = 0; i < 100 && p.sh.terminal_text().find("brian42") == std::string::npos; i++) { ::usleep(20000); p.run(50); }
    CHECK(p.sh.terminal_text().find("brian42") != std::string::npos);
    p.sh.type("uname -sm; ls -d /usr /etc; printf '\\033[32mgreen \\033[1;34mblue\\033[0m\\n'\r"); for (int i = 0; i < 25; i++) { ::usleep(20000); p.run(50); }
    p.shot("terminal");
    p.sh.type("sleep 60\r"); for (int i = 0; i < 20; i++) { ::usleep(20000); p.run(50); } p.tap("Ctrl"); p.type("c"); p.sh.type("echo back\r");
    for (int i = 0; i < 100 && p.sh.terminal_text().find("\nback") == std::string::npos; i++) { ::usleep(20000); p.run(50); }
    CHECK(p.sh.terminal_text().find("\nback") != std::string::npos);

    // Files
    { std::filesystem::create_directory(home + "/notes"); FILE* f = std::fopen((home + "/notes/todo.txt").c_str(), "w"); std::fputs("buy milk\n", f); std::fclose(f); }
    p.sh.open(App::Files); p.run(50); p.tap("notes"); p.tap("todo.txt"); p.sh.key(Key::Back); p.run(50); CHECK(p.sh.has_label("todo.txt"));

    p.sh.open(App::Calculator); p.run(50); for (auto k : {"1", "2", "×", "3", ".", "5"}) p.tap(k);
    p.shot("calculator"); p.tap("=");
    p.sh.open(App::Clock); p.run(50); p.tap("Start"); p.run(65300); p.tap("Stop"); p.shot("clock");
    p.sh.open(App::Settings); p.run(50); p.shot("settings");

    // Dies: load the two big ones and watch the controller keep the body cool
    p.sh.open(App::Dies); p.run(50); p.tap("Test BriansAGIOptimizer"); p.tap("Test BriansSupercompute"); p.run(20000);
    CHECK(p.sh.power().total_mw() > 15000); p.shot("dies");
    int32_t hottest = 0;
    for (int i = 0; i < 90; i++) { p.sh.touch_move(1, 1); p.sh.type(""); p.run(20000); hottest = std::max(hottest, p.sh.body().skin_mc); }
    CHECK(hottest > 42000 && hottest <= 43100); CHECK(p.sh.power().total_mw() < 5500);

    // Lock
    p.sh.open(App::Settings); p.run(50); p.tap("Set a PIN"); p.type("4821"); p.tap("Save PIN");
    p.sh.key(Key::Power); p.run(50); CHECK(!p.sh.screen_on() && p.sh.locked());
    p.touch(180, 700); CHECK(p.sh.screen_on() && p.sh.locked());
    p.sim.incoming_sms("+15550100142", "secret plans"); p.run(500);
    p.shot("lock");
    CHECK(!p.sh.has_label("Notification Grace")); p.swipe(180, 5, 180, 300); CHECK(!p.sh.has_label("Notification Grace")); p.sh.key(Key::Back); p.run(50);
    p.sh.key(Key::Home); p.run(50); CHECK(p.sh.locked()); p.swipe(180, 775, 180, 500); CHECK(p.sh.locked()); p.sh.open(App::Terminal); CHECK(p.sh.app() != App::Terminal);
    for (int i = 0; i < 5; i++) { for (char c : std::string("0000")) p.tap(std::string(1, c)); p.tap("OK"); }
    for (char c : std::string("4821")) p.tap(std::string(1, c));
    p.tap("OK"); CHECK(p.sh.locked());                             // has to wait 30 s now
    // Emergency calls work while locked, other calls do not
    p.tap("Emergency call"); for (char c : std::string("5550100")) p.tap(std::string(1, c)); p.tap("Call"); p.run(300); CHECK(p.modem.call() == CallState::None);
    p.tap("Cancel"); p.tap("Emergency call"); for (char c : std::string("112")) p.tap(std::string(1, c)); p.tap("Call"); p.run(300);
    CHECK(p.modem.call() == CallState::Dialing); CHECK_EQ(p.modem.peer(), "112");
    p.swipe(180, 775, 180, 600); CHECK(p.sh.has_label("Hang up")); p.tap("Hang up"); p.run(300); CHECK(p.sh.locked());
    // Answering while locked does not unlock
    p.sim.incoming_call("5550100123"); p.run(500); p.shot("incoming"); p.tap("Answer"); p.run(1500); CHECK(p.modem.call() == CallState::Active);
    p.sh.key(Key::Back); p.run(50); p.tap("Hang up"); p.run(300); CHECK(p.sh.locked());
    p.run(31000); p.sh.key(Key::Back); p.run(50); for (char c : std::string("4821")) p.tap(std::string(1, c));
    p.tap("OK"); CHECK(!p.sh.locked());
    // The screen goes off by itself, and power during a call locks the phone behind it
    p.run(125000); CHECK(!p.sh.screen_on() && p.sh.locked());
    p.touch(1, 300); for (char c : std::string("4821")) p.tap(std::string(1, c));
    p.tap("OK"); CHECK(!p.sh.locked());
    p.sh.open(App::Phone); p.run(50); for (char c : std::string("5550100")) p.tap(std::string(1, c)); p.tap("Call"); p.run(6000);
    p.sh.key(Key::Power); p.run(100); CHECK(p.sh.locked() && p.modem.call() == CallState::Active);
    p.sim.remote_hang_up(); p.run(1500); p.sh.key(Key::Power); p.run(100); CHECK(p.sh.locked());

    // Random fingers and keys, at several screen shapes: nothing may crash, and the PIN holds.
    std::srand(1);
    for (auto [w, h] : {std::pair{360, 780}, {480, 800}, {1080, 1920}}) {
        p.w = w; p.h = h; p.px.assign(size_t(w * h), 0);
        for (int i = 0; i < 1500; i++) {
            float x = float(std::rand() % 380 - 10), y = float(std::rand() % 800 - 10);
            if (std::rand() % 4) p.touch(x, y); else p.swipe(x, y, float(std::rand() % 360), float(std::rand() % 780));
            if (std::rand() % 20 == 0) p.sh.key(Key(std::rand() % 12));
            if (std::rand() % 90 == 0) p.sim.incoming_call("5550100123");
            if (std::rand() % 90 == 0) p.sim.incoming_sms("+15550100142", "again");
            if (p.w == 360 && i == 1499) p.store.set("pin_hash", "");      // the later rounds get past the lock
        }
        if (w == 360) CHECK(p.sh.locked() || !p.sh.app());
    }
    std::error_code ec;
    std::filesystem::remove_all(home, ec);
    return report("shell");
}
