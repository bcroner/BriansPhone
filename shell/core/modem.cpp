// SPDX-License-Identifier: AGPL-3.0-or-later
#include "modem.hpp"
#include <algorithm>
#include <cstdlib>
#include <memory>

namespace bphone {
namespace {
bool starts(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }

// Fields of "+XYZ: a,"b,c",d"
std::vector<std::string> fields(const std::string& s) {
    std::vector<std::string> f(1);
    bool q = false;
    size_t i = s.find(':');
    for (i = i == std::string::npos ? 0 : i + 1; i < s.size(); i++) {
        char c = s[i];
        if (c == '"') q = !q;
        else if (c == ',' && !q) f.emplace_back();
        else if (c != ' ' || q) f.back() += c;
    }
    return f;
}
int num(const std::vector<std::string>& f, size_t i, int d = 0) {
    return i < f.size() && !f[i].empty() ? std::atoi(f[i].c_str()) : d;
}
} // namespace

void Modem::send(std::string t, std::function<void(bool, const std::vector<std::string>&)> done, std::string payload, int64_t limit, bool front) {
    Cmd c{std::move(t), std::move(payload), std::move(done), limit};
    if (front) queue_.insert(queue_.begin() + (busy_ ? 1 : 0), std::move(c));
    else queue_.push_back(std::move(c));
    pump();
}

void Modem::pump() {
    if (busy_ || queue_.empty()) return;
    busy_ = true; sent_at_ = now_; reply_.clear();
    link_.write(queue_.front().text + "\r");
}

void Modem::finish(bool ok) {
    if (!busy_) return;
    Cmd c = std::move(queue_.front());
    queue_.pop_front();
    busy_ = false;
    auto r = std::move(reply_);
    reply_.clear();
    if (c.done) c.done(ok, r);
    pump();
}

void Modem::start() {
    next_start_ = now_ + 5000;
    send("ATE0");
    send("AT+CMEE=1");
    send("AT+CLIP=1");
    send("AT+CMGF=0");
    send("AT+CNMI=2,1,0,0,0");
    send("AT+CREG=1");
    send("AT+QPCMV=1,2");                       // Quectel: call audio over USB. Other modems refuse it, which is fine.
    send("AT+COPS=3,0");
    send("AT+CMGL=4", [this](bool ok, const auto& r) {   // texts that came while the phone was off
        ready_ = ok;
        for (size_t i = 0; ok && i + 1 < r.size(); i++)
            if (starts(r[i], "+CMGL:")) {
                int idx = num(fields(r[i]), 0, -1);
                if (auto m = decode_deliver(r[i + 1])) {
                    incoming_sms(*m);
                    send("AT+CMGD=" + std::to_string(idx));
                }
            }
    });
}

void Modem::fetch(int i) {
    send("AT+CMGR=" + std::to_string(i), [this, i](bool ok, const auto& r) {
        for (size_t k = 0; ok && k + 1 < r.size(); k++)
            if (starts(r[k], "+CMGR:"))
                if (auto m = decode_deliver(r[k + 1])) {
                    incoming_sms(*m);
                    send("AT+CMGD=" + std::to_string(i));   // only after it was read whole
                }
    });
}

void Modem::incoming_sms(const SmsIn& m) {
    if (m.total <= 1) { if (on.sms) on.sms(m); return; }
    auto key = std::make_pair(m.number, m.ref * 256 + m.total);
    auto& p = parts_[key];
    p[m.seq] = m;
    if (int(p.size()) < m.total) return;
    SmsIn all = p.begin()->second;
    all.text.clear();
    for (auto& [k, v] : p) all.text += v.text;
    all.seq = all.total = 1;
    parts_.erase(key);
    if (on.sms) on.sms(all);
}

void Modem::set_call(CallState s) {
    if (s == call_) return;
    call_ = s;
    if (s == CallState::Active) { answered_ = true; active_since_ = now_; }
    if (on.call_changed) on.call_changed(s);
}

void Modem::end_call() {
    if (call_ == CallState::None) return;
    int secs = call_seconds();
    std::string who = peer_;
    bool in = incoming_, ans = answered_;
    call_ = CallState::None;
    active_since_ = 0; answered_ = false; incoming_ = false; hung_up_ = false; peer_.clear();
    if (on.call_ended) on.call_ended(who, in, ans, secs);
    if (on.call_changed) on.call_changed(call_);
}

bool Modem::dial(std::string_view n) {
    std::string c = clean_number(n);
    if (c.empty() || call_ != CallState::None) return false;
    peer_ = c; incoming_ = false; answered_ = false; hung_up_ = false; started_ = now_;
    set_call(CallState::Dialing);
    send("ATD" + c + ";", [this](bool ok, const auto&) { if (!ok) end_call(); }, {}, 30000, true);
    return true;
}
void Modem::answer() {
    if (call_ == CallState::Incoming) send("ATA", [this](bool ok, const auto&) {
        if (ok && call_ == CallState::Incoming) set_call(CallState::Active);
    }, {}, 30000, true);
}
void Modem::hang_up() {
    if (call_ == CallState::None || hung_up_) return;
    hung_up_ = true;
    send("AT+CHUP", [this](bool ok, const auto&) {
        if (ok) end_call();
        else hung_up_ = false;                  // still connected: let the person try again
    }, {}, 10000, true);
}
void Modem::dtmf(char c) {
    if (call_ == CallState::Active && ((c >= '0' && c <= '9') || c == '*' || c == '#'))
        send(std::string("AT+VTS=") + c, {}, {}, 10000, true);
}

int Modem::send_sms(std::string_view n, std::string_view text) {
    auto p = encode_sms(n, text, ref_++);
    if (p.empty() || text.empty()) return -1;
    int id = next_id_++;
    auto left = std::make_shared<int>(int(p.size()));
    auto good = std::make_shared<bool>(true);
    for (auto& part : p)
        send("AT+CMGS=" + std::to_string(part.tpdu_octets), [this, id, left, good](bool ok, const auto&) {
            *good = *good && ok;
            if (--*left == 0 && on.sms_sent) on.sms_sent(id, *good);
        }, part.pdu, 60000);
    return id;
}

void Modem::poll_calls() {
    polling_ = true;
    send("AT+CLCC", [this](bool ok, const auto& r) {
        polling_ = false;
        if (!ok || call_ == CallState::None) return;
        bool found = false;
        for (auto& l : r) {
            if (!starts(l, "+CLCC:")) continue;
            auto f = fields(l);                 // id, direction, state, mode, multiparty, number
            if (num(f, 3) != 0) continue;       // data sessions are listed too
            found = true;
            if (f.size() > 5 && !f[5].empty() && peer_.empty()) peer_ = f[5];
            switch (num(f, 2)) {
                case 0: set_call(CallState::Active); break;
                case 2: set_call(CallState::Dialing); break;
                case 3: set_call(CallState::Ringing); break;
                case 4: set_call(CallState::Incoming); break;
                default: break;
            }
            break;
        }
        if (!found && now_ - started_ > 3000) end_call();   // the other side hung up
    }, {}, 10000, true);
}

void Modem::unsolicited(const std::string& l) {
    if (l == "RING" || starts(l, "+CRING")) {
        if (call_ == CallState::None) { incoming_ = true; started_ = now_; set_call(CallState::Incoming); }
    } else if (starts(l, "+CLIP:")) {
        auto n = fields(l)[0];
        if (call_ == CallState::None) { incoming_ = true; started_ = now_; peer_ = n; set_call(CallState::Incoming); }
        else if (call_ == CallState::Incoming && peer_.empty()) { peer_ = n; if (on.call_changed) on.call_changed(call_); }
    } else if (starts(l, "+CMTI:")) fetch(num(fields(l), 1, -1));
    else if (l == "NO CARRIER" || l == "BUSY" || l == "NO ANSWER" || l == "NO DIALTONE") end_call();
}

void Modem::line(const std::string& l) {
    if (l.empty()) return;
    const std::string cmd = busy_ ? queue_.front().text : "";
    if (l == cmd) return;                                       // echo, before ATE0 took hold
    bool in_list = busy_ && !reply_.empty() && (starts(reply_.back(), "+CMGL:") || starts(reply_.back(), "+CMGR:"));
    if (!in_list && (l == "RING" || starts(l, "+CRING") || starts(l, "+CLIP:") || starts(l, "+CMTI:") ||
                     l == "NO CARRIER" || l == "BUSY" || l == "NO ANSWER" || l == "NO DIALTONE")) {
        unsolicited(l);
        if (l[0] != '+' && l != "RING" && (starts(cmd, "ATD") || cmd == "ATA")) finish(false);
        return;
    }
    if (starts(l, "+CREG:")) {
        auto f = fields(l);                                     // "n,stat" when asked, "stat" when volunteered
        reg_ = cmd == "AT+CREG?" && f.size() > 1 ? num(f, 1) : num(f, 0);
        return;
    }
    if (!busy_) return;
    if (l == "OK") finish(true);
    else if (l == "ERROR" || starts(l, "+CME ERROR") || starts(l, "+CMS ERROR")) finish(false);
    else reply_.push_back(l);
}

void Modem::tick(int64_t now) {
    now_ = now;
    rx_ += link_.read();
    for (;;) {
        if (busy_ && !queue_.front().payload.empty()) {         // the "> " prompt has no line end
            size_t k = rx_.find_first_not_of("\r\n");
            if (k != std::string::npos && rx_[k] == '>') {
                rx_.erase(0, k + 1);
                link_.write(queue_.front().payload + "\x1a");
                queue_.front().payload.clear();
                continue;
            }
        }
        size_t e = rx_.find('\n');
        if (e == std::string::npos) break;
        std::string l = rx_.substr(0, e);
        rx_.erase(0, e + 1);
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        while (!l.empty() && (l[0] == '\r' || l[0] == ' ')) l.erase(0, 1);
        line(l);
    }
    if (rx_.size() > 65536) rx_.clear();
    if (busy_ && now_ - sent_at_ > queue_.front().limit_ms) {
        if (queue_.front().payload.size()) link_.write("\x1b");  // leave a prompt we never saw
        finish(false);
    }
    if (!ready_) { if (queue_.empty() && now_ >= next_start_) start(); return; }
    if (call_ != CallState::None && !polling_ && now_ >= next_poll_) { next_poll_ = now_ + 1000; poll_calls(); }
    if (now_ >= next_status_) {
        next_status_ = now_ + 15000;
        send("AT+CREG?");
        send("AT+CSQ", [this](bool ok, const auto& r) { if (ok && !r.empty()) csq_ = num(fields(r[0]), 0, 99); });
        send("AT+COPS?", [this](bool ok, const auto& r) {
            if (!ok || r.empty()) return;
            auto f = fields(r[0]);
            carrier_ = f.size() > 2 ? f[2] : "";
        });
    }
}

} // namespace bphone
