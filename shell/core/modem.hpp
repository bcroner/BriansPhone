// SPDX-License-Identifier: AGPL-3.0-or-later
// Calls, texts and signal through any modem that speaks standard AT commands
// (3GPP TS 27.007 / 27.005), such as the Quectel RG520N the design uses.
#pragma once
#include "sms.hpp"
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace bphone {

struct Link {                                   // bytes to and from the modem
    virtual ~Link() = default;
    virtual void write(std::string_view) = 0;
    virtual std::string read() = 0;             // whatever has arrived; never blocks
    virtual bool simulated() const { return false; }
};

enum class CallState : uint8_t { None, Dialing, Ringing, Incoming, Active };

class Modem {
public:
    struct Events {
        std::function<void(CallState)> call_changed;
        // the call is over: who, whether they called us, whether anybody answered, how long
        std::function<void(const std::string&, bool incoming, bool answered, int secs)> call_ended;
        std::function<void(const SmsIn&)> sms;
        std::function<void(int id, bool ok)> sms_sent;
    };

    explicit Modem(Link& l) : link_(l) {}
    Events on;

    void start();
    void tick(int64_t now_ms);

    bool dial(std::string_view number);         // false if a call is up or the number is no good
    void answer();
    void hang_up();
    void dtmf(char);
    int send_sms(std::string_view number, std::string_view text);   // an id for sms_sent, or -1

    CallState call() const { return call_; }
    const std::string& peer() const { return peer_; }
    int call_seconds() const { return active_since_ ? int((now_ - active_since_) / 1000) : 0; }
    bool ready() const { return ready_; }
    bool registered() const { return reg_ == 1 || reg_ == 5; }
    int bars() const { return !registered() || csq_ > 31 ? 0 : csq_ >= 20 ? 4 : csq_ >= 15 ? 3 : csq_ >= 10 ? 2 : 1; }
    const std::string& carrier() const { return carrier_; }
    bool simulated() const { return link_.simulated(); }

private:
    struct Cmd {
        std::string text, payload;
        std::function<void(bool, const std::vector<std::string>&)> done;
        int64_t limit_ms = 10000;
    };
    void send(std::string text, std::function<void(bool, const std::vector<std::string>&)> done = {},
              std::string payload = {}, int64_t limit_ms = 10000, bool front = false);
    void pump();
    void finish(bool ok);
    void line(const std::string&);
    void unsolicited(const std::string&);
    void set_call(CallState);
    void end_call();
    void poll_calls();
    void fetch(int index);
    void incoming_sms(const SmsIn&);

    Link& link_;
    std::deque<Cmd> queue_;
    bool busy_ = false, ready_ = false, polling_ = false, incoming_ = false, answered_ = false, hung_up_ = false;
    std::vector<std::string> reply_;
    std::string rx_;
    int64_t now_ = 0, sent_at_ = 0, next_status_ = 0, next_poll_ = 0, next_start_ = 0, active_since_ = 0, started_ = 0;
    CallState call_ = CallState::None;
    std::string peer_, carrier_;
    int reg_ = 0, csq_ = 99, next_id_ = 1;
    uint8_t ref_ = 1;
    std::map<std::pair<std::string, int>, std::map<int, SmsIn>> parts_;
};

} // namespace bphone
