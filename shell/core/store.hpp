// SPDX-License-Identifier: AGPL-3.0-or-later
// Contacts, texts, call history, settings and the PIN, as plain text files that
// only the owner can read. Each file is replaced whole, so a crash or a flat
// battery leaves either the old one or the new one.
#pragma once
#include "crypto.hpp"
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace bphone {

struct Contact { std::string name, number; };
struct CallRecord { int64_t when = 0; std::string number; bool incoming = false, answered = false; int secs = 0; };
enum class MsgState : uint8_t { Received, Unread, Sending, Sent, Failed };
struct Message { int64_t when = 0; std::string number, text; MsgState state = MsgState::Received; bool mine() const { return state >= MsgState::Sending; } };

bool same_number(const std::string&, const std::string&);

class Store {
public:
    explicit Store(std::filesystem::path dir);          // an empty path keeps everything in memory
    std::vector<Contact> contacts;                      // sorted by name
    std::vector<CallRecord> calls;                      // oldest first
    std::vector<Message> messages;                      // oldest first
    std::map<std::string, std::string> settings;

    std::string name_for(const std::string& number) const;   // the name, or the number itself
    void add_contact(Contact);
    void remove_contact(size_t);
    void add_call(CallRecord);
    size_t add_message(Message);
    void set_message(size_t, MsgState);
    void mark_read(const std::string& number);
    int unread() const;
    void set(const std::string& key, const std::string& value);
    std::string get(const std::string& key, const std::string& fallback = "") const;
    bool ok() const { return ok_; }                     // false once a write has failed

private:
    void save(const char* file, const std::vector<std::vector<std::string>>& rows);
    std::vector<std::vector<std::string>> load(const char* file) const;
    void save_contacts(); void save_calls(); void save_messages(); void save_settings();
    std::filesystem::path dir_;
    bool ok_ = true;
};

// The lock-screen PIN. Wrong tries make you wait: none for the first four, then
// 30 s, and double each time up to an hour. The count survives a restart.
class PinLock {
public:
    explicit PinLock(Store& s, int rounds = 100000) : s_(s), rounds_(rounds) {}
    bool enabled() const { return !s_.get("pin_hash").empty(); }
    bool set(const std::string& pin);                   // 4 to 12 digits
    void clear();
    bool check(const std::string& pin, int64_t now_ms); // wall-clock time
    int wait_s(int64_t now_ms);
private:
    Store& s_;
    int rounds_;
};

} // namespace bphone
