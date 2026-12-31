// SPDX-License-Identifier: AGPL-3.0-or-later
#include "check.hpp"
#include "../core/power.hpp"
#include "../core/sim_modem.hpp"
#include "../core/store.hpp"
#include "../core/term.hpp"
#include "../core/utf8.hpp"
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>
using namespace bphone;

static void crypto() {
    auto sha = [](std::string s) { Sha256 h; h.update(reinterpret_cast<const uint8_t*>(s.data()), s.size()); return to_hex(h.finish()); };
    // FIPS 180-4 examples
    CHECK_EQ(sha("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK_EQ(sha(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK_EQ(sha("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"), "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    // RFC 7914 section 11
    auto d = pbkdf2("passwd", {'s', 'a', 'l', 't'}, 1);
    CHECK_EQ(to_hex(d), "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc");
    CHECK_EQ(to_hex(pbkdf2("Password", {'N', 'a', 'C', 'l'}, 80000)), "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56");
}

static void sms() {
    CHECK_EQ(clean_number("+1 (555) 010-0123"), "+15550100123");
    CHECK_EQ(clean_number("555;AT+CFUN=0"), "");              // nothing can sneak into an AT command
    CHECK_EQ(clean_number("12\r\nATZ"), "");
    CHECK_EQ(clean_number("*#06#"), "*#06#");

    // Widely published example of a received text
    auto m = decode_deliver("07911326040000F0040B911346610089F60000208062917314080CC8F71D14969741F977FD07");
    CHECK(m.has_value());
    if (m) { CHECK_EQ(m->number, "+31641600986"); CHECK_EQ(m->text, "How are you?"); CHECK_EQ(m->hour, 19); CHECK_EQ(m->minute, 37); }

    auto p = encode_sms("+46708251358", "hellohello", 1);
    CHECK_EQ(p.size(), size_t(1));
    CHECK_EQ(p[0].pdu, "0001000b916407281553f800000ae8329bfd4697d9ec37");
    CHECK_EQ(p[0].tpdu_octets, 22);

    for (std::string t : {std::string("Hi {there} [x] ~ 5€ \\ ^|"), std::string("Grüße, señor! Ω"), std::string("日本語 and 🎉🎉"), std::string(160, 'a'),
                          std::string(161, 'b'), std::string(159, 'c') + "€", std::string(152, 'd') + "€" + std::string(200, 'e')}) {
        std::string back;
        int n = 0;
        auto parts = encode_sms("5550100", t, 7);
        CHECK_EQ(int(parts.size()), sms_parts(t));
        for (auto& q : parts) {
            CHECK_EQ(size_t(q.tpdu_octets * 2 + 2), q.pdu.size());
            CHECK(q.tpdu_octets <= 164);
            auto d = decode_submit(q.pdu);
            CHECK(d.has_value());
            if (!d) continue;
            back += d->text; n++;
            CHECK_EQ(d->seq, parts.size() > 1 ? n : 1);
        }
        CHECK_EQ(back, t);
    }
    std::string emoji;
    for (int i = 0; i < 50; i++) emoji += "🎉";
    CHECK_EQ(sms_parts(emoji), 2);
    CHECK_EQ(sms_parts(std::string(160, 'a')), 1);
    CHECK_EQ(sms_parts(std::string(161, 'a')), 2);

    // Damaged input must never crash or read past the end.
    std::string good = "07911326040000F0440B911346610089F6000820806291731408140500030102010048006500";
    for (size_t n = 0; n <= good.size(); n++) decode_deliver(good.substr(0, n));
    uint32_t r = 1;
    for (int i = 0; i < 200000; i++) {
        std::string s = good;
        for (int k = 0; k < 4; k++) { r = r * 1664525 + 1013904223; s[(r >> 8) % s.size()] = "0123456789ABCDEF"[r >> 28]; }
        decode_deliver(s); decode_submit(s);
    }
    CHECK(true);
}

struct Rig {
    SimModem sim;
    Modem m{sim};
    int64_t t = 0;
    std::vector<CallState> states;
    std::vector<SmsIn> got;
    std::vector<CallRecord> done;
    std::map<int, bool> sent;
    Rig() {
        m.on.call_changed = [this](CallState s) { states.push_back(s); };
        m.on.call_ended = [this](const std::string& n, bool in, bool a, int s) { done.push_back({0, n, in, a, s}); };
        m.on.sms = [this](const SmsIn& s) { got.push_back(s); };
        m.on.sms_sent = [this](int id, bool ok) { sent[id] = ok; };
        run(1000);
    }
    void run(int ms) { for (int i = 0; i < ms; i += 20) { t += 20; sim.now = t; m.tick(t); } }
};

static void modem() {
    Rig r;
    CHECK(r.m.ready()); CHECK(r.m.registered()); CHECK_EQ(r.m.bars(), 4); CHECK_EQ(r.m.carrier(), "Simulated");

    CHECK(!r.m.dial("hello"));
    CHECK(r.m.dial("555-0100"));
    CHECK(!r.m.dial("5550101"));                               // one call at a time
    r.run(8000);
    CHECK((r.states == std::vector<CallState>{CallState::Dialing, CallState::Ringing, CallState::Active}));
    CHECK(r.m.call_seconds() >= 2);
    r.m.dtmf('5'); r.m.dtmf('x');
    r.m.hang_up(); r.m.hang_up();
    r.run(200);
    CHECK(r.m.call() == CallState::None);
    CHECK_EQ(r.done.size(), size_t(1));
    CHECK(r.done[0].answered && !r.done[0].incoming && r.done[0].number == "5550100");
    CHECK_EQ(std::count(r.sim.log.begin(), r.sim.log.end(), "AT+VTS=5"), 1);
    CHECK_EQ(std::count(r.sim.log.begin(), r.sim.log.end(), "AT+CHUP"), 1);

    r.sim.incoming_call("+15550100199"); r.run(500);
    CHECK(r.m.call() == CallState::Incoming); CHECK_EQ(r.m.peer(), "+15550100199");
    r.m.answer(); r.run(3000);
    CHECK(r.m.call() == CallState::Active);
    r.sim.remote_hang_up(); r.run(2000);
    CHECK(r.m.call() == CallState::None); CHECK(r.done.back().answered && r.done.back().incoming);

    r.sim.incoming_call("+15550100198"); r.run(500); r.sim.remote_hang_up(); r.run(2000);
    CHECK(!r.done.back().answered);                            // a missed call

    std::string big;
    for (int i = 0; i < 60; i++) big += "Part of a long text. ";
    int id = r.m.send_sms("+15550100123", big);
    CHECK(id > 0); CHECK_EQ(r.m.send_sms("nobody", "x"), -1); CHECK_EQ(r.m.send_sms("5550100", ""), -1);
    r.run(2000);
    CHECK(r.sent.count(id) && r.sent[id]);
    std::string back; for (auto& s : r.sim.sent) back += s.text;
    CHECK_EQ(back, big);

    r.sim.auto_reply = false; r.run(5000); r.got.clear();
    r.sim.incoming_sms("+15550100177", big + " 日本"); r.run(1000);
    CHECK_EQ(r.got.size(), size_t(1));
    if (r.got.size()) { CHECK_EQ(r.got[0].text, big + " 日本"); CHECK_EQ(r.got[0].number, "+15550100177"); }

    // A modem that never answers, then sends rubbish.
    struct Dead : Link { std::string next; void write(std::string_view) override {} std::string read() override { return std::exchange(next, {}); } } dead;
    Modem q(dead);
    for (int i = 0; i < 4000; i++) { if (i % 50 == 0) dead.next = "\xff\x00+CLIP:\r\n+CMTI:\r\n,,\"\r\n> \r\nOK\r\n"; q.tick(i * 100); }
    CHECK(!q.dial("911\n"));
}

static void power(const char* design) {
    // The defaults in power.hpp have to match the design file.
    PowerConfig c;
    std::ifstream f(design);
    std::string js((std::istreambuf_iterator<char>(f)), {});
    CHECK(!js.empty());
    const char* keys[] = {"\"cpu\"", "\"arch\"", "\"agi\"", "\"super\""};
    size_t from = js.find("\"dies\"");
    for (int i = 0; i < DIES; i++) {
        size_t k = js.find(keys[i], from);
        auto val = [&](const char* n) { size_t p = js.find(n, k); return p == std::string::npos ? -1 : std::atoi(js.c_str() + js.find(':', p) + 1); };
        CHECK_EQ(c.idle_mw[i], val("\"idle_mw\"")); CHECK_EQ(c.max_mw[i], val("\"run_max_mw\""));
    }

    // Everything at full demand for two hours, in cool, warm and hot air.
    for (int air : {5000, 25000, 35000}) {
        Governor g; BodyModel b; b.air_mc = air; b.skin_mc = air + 2000;
        int32_t worst = 0; int64_t last = 0, first = 0; int n = 0;
        for (int64_t t = 0; t < 7200000; t += 500, n++) {
            g.tick(500, {8000, 9000, 9000, 10000}, g.dim() ? 700 : 1500, b.skin_mc, 80);
            b.tick(500, g.total_mw());
            worst = std::max(worst, b.skin_mc);
            if (n < 20) first += g.total_mw();
            if (t >= 6000000) last += g.total_mw();
        }
        int32_t steady = int32_t(last / 2400), burst = int32_t(first / 20), can = int32_t(int64_t(287) * (43000 - air) / 1000);
        CHECK(worst <= 43100);
        CHECK(steady <= can + 50 && steady > can * 8 / 10);     // and then uses most of what the body can shed
        CHECK(burst > steady * 2);
        CHECK(g.held_back());
    }
    // A body that is worse at shedding and storing heat than the design says.
    for (int air : {25000, 35000}) {
        Governor g; BodyModel b; b.air_mc = air; b.skin_mc = air + 2000; b.body_mw_per_k = 287 * 7 / 10; b.body_j_per_k = 180;
        int32_t worst = 0;
        for (int64_t t = 0; t < 7200000; t += 500) { g.tick(500, {8000, 9000, 9000, 10000}, g.dim() ? 700 : 1500, b.skin_mc, 80); b.tick(500, g.total_mw()); worst = std::max(worst, b.skin_mc); }
        CHECK(worst <= 43100);
    }
    // Sleep, save, wake.
    Governor g;
    std::array<int32_t, DIES> none{0, 0, 0, 0}, agi{0, 0, 4000, 0};
    auto run = [&](int64_t ms, auto& w, int batt = 80) { for (int64_t t = 0; t < ms; t += 500) g.tick(500, w, 30, 27000, batt); };
    run(1000, agi); CHECK(g.die(DIE_AGI).state == DieState::Run); CHECK(g.die_mw(DIE_AGI) > 3900);
    run(5000, none); CHECK(g.die(DIE_AGI).state == DieState::Idle);
    run(20000, none); CHECK(g.die(DIE_AGI).state == DieState::Sleep); CHECK_EQ(g.die_mw(DIE_AGI), 32);
    run(3600000, none); run(60000, none);
    for (int i : {DIE_ARCH, DIE_AGI, DIE_SUPER}) { CHECK(g.die(i).state == DieState::Saved); CHECK_EQ(g.die_mw(i), 0); }
    CHECK(g.die(DIE_CPU).state == DieState::Sleep);            // the CPU die keeps its memory so the phone wakes at once
    CHECK_EQ(g.total_mw(), 62);
    run(2000, agi); CHECK(g.die(DIE_AGI).state == DieState::Loading); CHECK_EQ(g.die(DIE_AGI).grant_mw, 0);
    run(12000, agi); CHECK(g.die(DIE_AGI).state == DieState::Run);
    // Low battery.
    std::array<int32_t, DIES> all{3000, 3000, 3000, 3000};
    run(20000, all, 14); CHECK(g.die(DIE_SUPER).grant_mw == 0); CHECK(g.die(DIE_AGI).grant_mw > 0);
    run(20000, all, 4); CHECK(g.die(DIE_AGI).grant_mw == 0); CHECK(g.die(DIE_CPU).grant_mw > 0);
    // Far too hot: everything stops except a trickle for the CPU die.
    for (int i = 0; i < 10; i++) g.tick(500, all, 1000, 55000, 80);
    CHECK_EQ(g.die(DIE_ARCH).grant_mw, 0); CHECK(g.dim() && g.parked(DIE_AGI) && g.parked(DIE_SUPER)); CHECK_EQ(g.die(DIE_CPU).grant_mw, 300);
}

static void store() {
    char tmp[] = "/tmp/bphone-test-XXXXXX";
    std::filesystem::path d = std::filesystem::path(::mkdtemp(tmp)) / "data";
    {
        Store s(d);
        s.add_contact({"Zoë\tTab", "+1 555 010 0123"}); s.add_contact({"Ada", "5550100"});
        s.add_message({1000, "+15550100123", "two\nlines \\ and\ttab", MsgState::Unread});
        s.add_message({2000, "+15550100123", "going out", MsgState::Sending});
        s.add_call({3000, "5550100", true, false, 0});
        s.set("dark", "1");
        CHECK(s.ok());
        CHECK_EQ(s.contacts[0].name, "Ada");
    }
    Store s(d);
    CHECK_EQ(s.contacts.size(), size_t(2)); CHECK_EQ(s.name_for("5550100123"), "Zoë\tTab"); CHECK_EQ(s.name_for("999"), "999");
    CHECK_EQ(s.messages[0].text, "two\nlines \\ and\ttab"); CHECK(s.messages[1].state == MsgState::Failed);
    CHECK_EQ(s.unread(), 1); s.mark_read("5550100123"); CHECK_EQ(s.unread(), 0);
    CHECK_EQ(s.calls.size(), size_t(1)); CHECK_EQ(s.get("dark"), "1");
    struct stat st{};
    ::stat((d / "messages").c_str(), &st); CHECK_EQ(int(st.st_mode & 0777), 0600);
    ::stat(d.c_str(), &st); CHECK_EQ(int(st.st_mode & 0777), 0700);

    PinLock p(s, 1000);
    int64_t t = 1000000;
    CHECK(!p.enabled()); CHECK(!p.set("123")); CHECK(!p.set("12a4")); CHECK(p.set("4821")); CHECK(p.enabled());
    std::ifstream f(d / "settings"); std::string all((std::istreambuf_iterator<char>(f)), {});
    CHECK(all.find("\t4821\n") == std::string::npos);
    CHECK(p.check("4821", t));
    for (int i = 0; i < 4; i++) { CHECK(!p.check("0000", t)); CHECK_EQ(p.wait_s(t), 0); }
    CHECK(!p.check("0000", t)); CHECK_EQ(p.wait_s(t), 30);
    CHECK(!p.check("4821", t + 1000));                         // right PIN, still waiting
    { Store s2(d); PinLock p2(s2, 1000); CHECK_EQ(p2.wait_s(t + 1000), 29); }   // a restart does not help
    CHECK_EQ(p.wait_s(t - 900000), 30); CHECK_EQ(p.wait_s(t - 900000 + 30000), 0);   // nor does the clock, either way
    CHECK(!p.check("0000", t)); CHECK_EQ(p.wait_s(t), 60);
    CHECK(p.check("4821", t + 60000)); CHECK_EQ(p.wait_s(t + 60000), 0);
    p.clear(); CHECK(!p.enabled());

    Store bad("/proc/nope"); bad.set("a", "b"); CHECK(!bad.ok());
    std::filesystem::remove_all(d.parent_path());
}

static void term() {
    Screen s(20, 5);
    s.feed("hello\r\n\x1b[31mred\x1b[0m\x1b[3;5Hx\x1b[1;1HJ");
    CHECK_EQ(s.text_row(0), "Jello"); CHECK_EQ(s.text_row(1), "red"); CHECK_EQ(s.text_row(2), "    x");
    CHECK_EQ(s.at(0, 1).fg, 0xE5695Eu); CHECK_EQ(s.at(0, 0).fg, 0u);
    s.feed("\x1b[2J\x1b[H" "a\r\nb\r\nc\r\nd\r\ne\r\nf"); CHECK_EQ(s.text_row(0), "b"); CHECK_EQ(s.text_row(4), "f"); CHECK_EQ(s.history().size(), size_t(1));
    s.feed("\x1b[2;4r\x1b[4;1H\n"); CHECK_EQ(s.text_row(0), "b"); CHECK_EQ(s.text_row(1), "d"); CHECK_EQ(s.text_row(3), ""); CHECK_EQ(s.text_row(4), "f");
    s.feed("\x1b[r\x1b[?1049hfull"); CHECK_EQ(s.text_row(1), ""); s.feed("\x1b[?1049l"); CHECK_EQ(s.text_row(0), "b");
    s.feed("\x1b[2J\x1b[H01234567890123456789ab"); CHECK_EQ(s.text_row(1), "ab");       // wraps
    s.feed("\x1b[H\x1b[3P"); CHECK_EQ(s.text_row(0), "34567890123456789"); s.feed("\x1b[2@"); CHECK_EQ(s.text_row(0), "  34567890123456789");
    s.feed("\x1b[H\xe6\x97"); s.feed("\xa5"); CHECK_EQ(s.at(0, 0).ch, 0x65E5u);           // split across reads
    s.feed("\x1b[3;7H\x1b[6n"); CHECK_EQ(s.take_reply(), "\x1b[3;7R");
    s.feed("\x1b]0;title\x07ok"); CHECK_EQ(s.text_row(2), "      ok");
    uint32_t r = 7;
    for (int i = 0; i < 400000; i++) {                                                      // rubbish must not crash it
        r = r * 1664525 + 1013904223;
        char c = char(r >> 24);
        if (r % 5 == 0) s.feed("\x1b[");
        if (r % 7 == 0) c = "0123456789;?HJKLMPSTXrhlm@ABCD"[(r >> 9) % 30];
        s.feed(std::string_view(&c, 1));
        if (i % 9973 == 0) s.resize(2 + int(r >> 20) % 90, 2 + int(r >> 12) % 40);
    }
    CHECK(s.cx() < s.cols() && s.cy() < s.rows());

    Pty p;
    CHECK(p.start(40, 10, "/"));
    Screen q(40, 10);
    p.write("echo $((6*7))-ok; pwd; exit\n");
    for (int i = 0; i < 300 && p.running(); i++) { q.feed(p.read()); ::usleep(10000); }
    std::string all; for (int y = 0; y < q.rows(); y++) all += q.text_row(y) + "\n";
    CHECK(all.find("42-ok") != std::string::npos); CHECK(!p.running());
}

int main(int argc, char** argv) {
    crypto(); sms(); modem(); power(argc > 1 ? argv[1] : "design/phone.json"); store(); term();
    return report("core");
}
