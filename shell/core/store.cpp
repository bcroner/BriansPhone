// SPDX-License-Identifier: AGPL-3.0-or-later
#include "store.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <sys/stat.h>
#include <unistd.h>

namespace bphone {
namespace {
std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) { if (c == '\\') o += "\\\\"; else if (c == '\t') o += "\\t"; else if (c == '\n') o += "\\n"; else o += c; }
    return o;
}
int64_t i64(const std::string& s) { return std::strtoll(s.c_str(), nullptr, 10); }
std::string digits(const std::string& s) { std::string o; for (char c : s) if (c >= '0' && c <= '9') o += c; return o; }
} // namespace

// "+1 555 010 0123" and "555 010 0123" are the same person.
bool same_number(const std::string& a, const std::string& b) {
    auto x = digits(a), y = digits(b);
    if (x.size() >= 10 && y.size() >= 10) return x.substr(x.size() - 10) == y.substr(y.size() - 10);
    return x.empty() ? a == b : x == y;
}

Store::Store(std::filesystem::path dir) : dir_(std::move(dir)) {
    if (dir_.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec);
    ::chmod(dir_.c_str(), 0700);
    for (auto& r : load("contacts")) if (r.size() >= 2) contacts.push_back({r[0], r[1]});
    for (auto& r : load("calls")) if (r.size() >= 5) calls.push_back({i64(r[0]), r[1], r[2] == "in", r[3] == "1", int(i64(r[4]))});
    for (auto& r : load("messages")) if (r.size() >= 4) {
        auto st = MsgState(std::clamp<int64_t>(i64(r[2]), 0, 4));
        if (st == MsgState::Sending) st = MsgState::Failed;      // the phone went off before the network took it
        messages.push_back({i64(r[0]), r[1], r[3], st});
    }
    for (auto& r : load("settings")) if (r.size() >= 2) settings[r[0]] = r[1];
}

std::vector<std::vector<std::string>> Store::load(const char* f) const {
    std::vector<std::vector<std::string>> rows;
    std::ifstream in(dir_ / f, std::ios::binary);
    for (std::string l; std::getline(in, l);) {
        std::vector<std::string> r(1);
        for (size_t i = 0; i < l.size(); i++) {
            if (l[i] == '\t') r.emplace_back();
            else if (l[i] == '\\' && i + 1 < l.size()) { char c = l[++i]; r.back() += c == 't' ? '\t' : c == 'n' ? '\n' : c; }
            else r.back() += l[i];
        }
        rows.push_back(std::move(r));
    }
    return rows;
}

void Store::save(const char* f, const std::vector<std::vector<std::string>>& rows) {
    if (dir_.empty()) return;
    std::string s;
    for (auto& r : rows) for (size_t i = 0; i < r.size(); i++) s += esc(r[i]) + (i + 1 < r.size() ? '\t' : '\n');
    auto path = dir_ / f, tmp = dir_ / (std::string(f) + ".new");
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    bool good = fd >= 0;
    for (size_t i = 0; good && i < s.size();) {
        ssize_t n = ::write(fd, s.data() + i, s.size() - i);
        if (n <= 0) good = false; else i += size_t(n);
    }
    if (fd >= 0) { good = ::fsync(fd) == 0 && good; good = ::close(fd) == 0 && good; }
    good = good && ::rename(tmp.c_str(), path.c_str()) == 0;
    ok_ = ok_ && good;
}

void Store::save_contacts() { std::vector<std::vector<std::string>> r; for (auto& c : contacts) r.push_back({c.name, c.number}); save("contacts", r); }
void Store::save_calls() {
    std::vector<std::vector<std::string>> r;
    for (auto& c : calls) r.push_back({std::to_string(c.when), c.number, c.incoming ? "in" : "out", c.answered ? "1" : "0", std::to_string(c.secs)});
    save("calls", r);
}
void Store::save_messages() {
    std::vector<std::vector<std::string>> r;
    for (auto& m : messages) r.push_back({std::to_string(m.when), m.number, std::to_string(int(m.state)), m.text});
    save("messages", r);
}
void Store::save_settings() { std::vector<std::vector<std::string>> r; for (auto& [k, v] : settings) r.push_back({k, v}); save("settings", r); }

std::string Store::name_for(const std::string& n) const {
    if (n.empty()) return "Unknown";
    for (auto& c : contacts) if (same_number(c.number, n)) return c.name;
    return n;
}
void Store::add_contact(Contact c) {
    contacts.push_back(std::move(c));
    std::stable_sort(contacts.begin(), contacts.end(), [](auto& a, auto& b) { return a.name < b.name; });
    save_contacts();
}
void Store::remove_contact(size_t i) { if (i < contacts.size()) { contacts.erase(contacts.begin() + long(i)); save_contacts(); } }
void Store::add_call(CallRecord c) { calls.push_back(std::move(c)); if (calls.size() > 500) calls.erase(calls.begin()); save_calls(); }
size_t Store::add_message(Message m) { messages.push_back(std::move(m)); save_messages(); return messages.size() - 1; }
void Store::set_message(size_t i, MsgState s) { if (i < messages.size()) { messages[i].state = s; save_messages(); } }
void Store::mark_read(const std::string& n) {
    bool any = false;
    for (auto& m : messages) if (m.state == MsgState::Unread && same_number(m.number, n)) { m.state = MsgState::Received; any = true; }
    if (any) save_messages();
}
int Store::unread() const { return int(std::count_if(messages.begin(), messages.end(), [](auto& m) { return m.state == MsgState::Unread; })); }
void Store::set(const std::string& k, const std::string& v) { settings[k] = v; save_settings(); }
std::string Store::get(const std::string& k, const std::string& d) const { auto i = settings.find(k); return i == settings.end() ? d : i->second; }

bool PinLock::set(const std::string& pin) {
    if (pin.size() < 4 || pin.size() > 12 || digits(pin) != pin) return false;
    std::vector<uint8_t> salt(16);
    std::ifstream r("/dev/urandom", std::ios::binary);
    if (!r.read(reinterpret_cast<char*>(salt.data()), 16)) return false;
    s_.settings["pin_salt"] = to_hex(salt);
    s_.settings["pin_rounds"] = std::to_string(rounds_);
    s_.settings["pin_tries"] = "0";
    s_.set("pin_hash", to_hex(pbkdf2(pin, salt, rounds_)));
    return true;
}
void PinLock::clear() {
    for (auto k : {"pin_salt", "pin_rounds", "pin_tries", "pin_until", "pin_wait"}) s_.settings.erase(k);
    s_.set("pin_hash", "");
}
int PinLock::wait_s(int64_t now) {
    int64_t left = i64(s_.get("pin_until", "0")) - now, longest = i64(s_.get("pin_wait", "0")) * 1000;
    if (left > longest) {                                   // the clock was set back: start this wait again
        left = longest;
        s_.set("pin_until", std::to_string(now + left));
    }
    return int(std::max<int64_t>(0, (left + 999) / 1000));
}
bool PinLock::check(const std::string& pin, int64_t now) {
    if (!enabled()) return true;
    if (wait_s(now)) return false;
    std::vector<uint8_t> salt, want;
    Digest w{};
    int64_t tries = i64(s_.get("pin_tries", "0")) + 1;
    int64_t wait = tries < 5 ? 0 : std::min<int64_t>(3600, 30LL << std::min<int64_t>(tries - 5, 10));
    s_.settings["pin_wait"] = std::to_string(wait);
    s_.settings["pin_until"] = std::to_string(now + wait * 1000);
    s_.set("pin_tries", std::to_string(tries));             // counted before the answer is known
    if (!from_hex(s_.get("pin_salt"), salt) || !from_hex(s_.get("pin_hash"), want) || want.size() != 32) return false;
    std::copy(want.begin(), want.end(), w.begin());
    if (!same(pbkdf2(pin, salt, int(std::max<int64_t>(1, i64(s_.get("pin_rounds"))))), w)) return false;
    s_.settings["pin_until"] = "0";
    s_.set("pin_tries", "0");
    return true;
}

} // namespace bphone
