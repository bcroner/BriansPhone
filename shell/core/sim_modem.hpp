// SPDX-License-Identifier: AGPL-3.0-or-later
// A pretend modem that answers AT commands. The shell uses it when no real
// modem is given, so nothing it does can reach a phone network.
#pragma once
#include "crypto.hpp"
#include "modem.hpp"
#include <utility>

namespace bphone {

class SimModem : public Link {
public:
    bool simulated() const override { return true; }
    int64_t now = 0;                            // set by the owner
    bool auto_reply = true;
    std::vector<SmsIn> sent;                    // what "went out"
    std::vector<std::string> log;

    void write(std::string_view s) override {
        for (char c : s) {
            if (prompt_) {
                if (c == 0x1a) { prompt_ = false; submit(in_); in_.clear(); }
                else if (c == 0x1b) { prompt_ = false; in_.clear(); out_ += "\r\nOK\r\n"; }
                else in_ += c;
            } else if (c == '\r') { command(in_); in_.clear(); }
            else if (c != '\n') in_ += c;
        }
    }
    std::string read() override {
        step();
        return std::exchange(out_, {});
    }

    void incoming_call(const std::string& n) { if (!state_) { num_ = n; dir_ = 1; state_ = 5; ring_at_ = now; } }
    void remote_hang_up() { if (state_) { state_ = 0; out_ += "\r\nNO CARRIER\r\n"; } }
    void incoming_sms(const std::string& from, const std::string& text) {
        // Turn a SUBMIT into the DELIVER the other end would get.
        for (auto& p : encode_sms(from, text, ++ref_)) {
            std::vector<uint8_t> b;
            from_hex(p.pdu, b);
            size_t a = 3, alen = 2 + size_t(b[a] + 1) / 2;
            std::vector<uint8_t> d{0, uint8_t(b[1] & 0x40 ? 0x44 : 0x04)};
            d.insert(d.end(), b.begin() + long(a), b.begin() + long(a + alen + 2));
            for (uint8_t t : {0x62, 0x21, 0x13, 0x21, 0x00, 0x00, 0x00}) d.push_back(t);
            d.insert(d.end(), b.begin() + long(a + alen + 2), b.end());
            box_[++slot_] = to_hex(d);
            out_ += "\r\n+CMTI: \"ME\"," + std::to_string(slot_) + "\r\n";
        }
    }

private:
    static bool pre(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }
    void ok() { out_ += "\r\nOK\r\n"; }
    void command(const std::string& c) {
        log.push_back(c);
        if (pre(c, "ATD")) { num_ = c.substr(3, c.size() - 4); dir_ = 0; state_ = 3; at_ = now; ok(); }
        else if (c == "ATA") { if (state_ == 5) { state_ = 1; ok(); } else out_ += "\r\nERROR\r\n"; }
        else if (c == "AT+CHUP") { state_ = 0; ok(); }
        else if (c == "AT+CLCC") {
            // our states 1..5 are the standard's 0..4
            if (state_) out_ += "\r\n+CLCC: 1," + std::to_string(dir_) + "," + std::to_string(state_ - 1) + ",0,0,\"" + num_ + "\",145\r\n";
            ok();
        }
        else if (c == "AT+CREG?") { out_ += "\r\n+CREG: 1,1\r\n"; ok(); }
        else if (c == "AT+CSQ") { out_ += "\r\n+CSQ: 22,99\r\n"; ok(); }
        else if (c == "AT+COPS?") { out_ += "\r\n+COPS: 0,0,\"Simulated\",13\r\n"; ok(); }
        else if (pre(c, "AT+CMGS=")) { prompt_ = true; out_ += "\r\n> "; }
        else if (pre(c, "AT+CMGR=")) {
            int i = std::atoi(c.c_str() + 8);
            if (box_.count(i)) { out_ += "\r\n+CMGR: 0,,30\r\n" + box_[i] + "\r\n"; ok(); } else out_ += "\r\n+CMS ERROR: 321\r\n";
        }
        else if (pre(c, "AT+CMGD=")) { box_.erase(std::atoi(c.c_str() + 8)); ok(); }
        else if (pre(c, "AT+QPCMV")) out_ += "\r\nERROR\r\n";
        else ok();
    }
    void submit(const std::string& pdu) {
        auto m = decode_submit(pdu);
        if (!m) { out_ += "\r\n+CMS ERROR: 304\r\n"; return; }
        sent.push_back(*m);
        out_ += "\r\n+CMGS: 1\r\n"; ok();
        if (auto_reply && m->seq == m->total) { reply_to_ = m->number; reply_at_ = now + 2500; }
    }
    void step() {
        if (state_ == 3 && dir_ == 0 && now - at_ > 1200) { state_ = 4; at_ = now; }
        else if (state_ == 4 && dir_ == 0 && now - at_ > 2500) state_ = 1;
        if (state_ == 5 && now >= ring_at_) { ring_at_ = now + 3000; out_ += "\r\nRING\r\n\r\n+CLIP: \"" + num_ + "\",145\r\n"; }
        if (reply_at_ && now >= reply_at_) { reply_at_ = 0; incoming_sms(reply_to_, "This is the simulated network. Your text arrived."); }
    }
    std::string in_, out_, num_, reply_to_;
    bool prompt_ = false;
    int state_ = 0, dir_ = 0, slot_ = 0;
    uint8_t ref_ = 0;
    int64_t at_ = 0, ring_at_ = 0, reply_at_ = 0;
    std::map<int, std::string> box_;
};

} // namespace bphone
