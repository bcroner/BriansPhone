// SPDX-License-Identifier: AGPL-3.0-or-later
// Decides which of the four dies are awake and how much power each may use.
//
// The body can shed about 5 W for as long as you like; the four dies could draw
// a hundred times that. So every tick the controller works out one total budget
//
//     budget = G * (limit - air) + K * (limit - skin)
//
// and hands it out in priority order. With that rule the skin temperature can
// approach the limit but not cross it: the distance to the limit shrinks at most
// in proportion to itself. A cool phone gets a burst, a warm one settles to what
// the body can shed. Whole numbers only (milliwatts, thousandths of a degree),
// so it also runs on cores without floating point.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>

namespace bphone {

enum Die : int { DIE_CPU, DIE_ARCH, DIE_AGI, DIE_SUPER, DIES };

// Run: working. Idle: on, waiting. Sleep: only its memory is kept alive.
// Saved: memory written to the die's own drive, everything off.
enum class DieState : uint8_t { Run, Idle, Sleep, Saving, Saved, Loading };

inline const char* die_name(int d) {
    constexpr const char* n[] = {"BriansRISCV-256", "BriansArch", "BriansAGIOptimizer", "BriansSupercompute"};
    return n[d];
}
inline const char* state_name(DieState s) {
    constexpr const char* n[] = {"Running", "Idle", "Asleep", "Saving memory", "Off, memory saved", "Waking"};
    return n[int(s)];
}

struct PowerConfig {                    // defaults come from design/phone.json; tests check that they match
    int32_t idle_mw[DIES] = {180, 150, 200, 250};
    int32_t max_mw[DIES] = {8000, 9000, 9000, 10000};
    int32_t sleep_mw = 32;              // 64 GB of LPDDR5X in self-refresh
    int32_t transfer_mw = 5000;         // drive and memory while saving or loading
    int32_t save_ms = 12800, load_ms = 10667;
    int32_t body_mw_per_k = 287;
    int32_t burst_mw_per_k = 1600;
    int32_t limit_mc = 43000;
    int32_t body_j_per_k = 260;
    int32_t battery_max_mw = 41000;
    int64_t sleep_after_ms = 10000;
    int64_t save_after_ms = 3600000;    // about where saving costs less than keeping it alive
};

struct DieStatus { DieState state = DieState::Sleep; int32_t want_mw = 0, grant_mw = 0; int64_t since = 0, last_used = 0; int32_t left_ms = 0; };

class Governor {
public:
    explicit Governor(PowerConfig c = {}) : cfg(c) {
        d_[DIE_CPU].state = d_[DIE_ARCH].state = DieState::Idle;
    }
    PowerConfig cfg;

    // want: power each die would like to use for work, 0 = nothing to do.
    // other_mw: display, radios, sound. skin_mc: temperature sensor. battery: percent.
    void tick(int32_t dt_ms, const std::array<int32_t, DIES>& want, int32_t other_mw, int32_t skin_mc, int battery, bool charging = false) {
        now_ += dt_ms;
        track_air(dt_ms, skin_mc);
        int64_t b = int64_t(cfg.body_mw_per_k) * (cfg.limit_mc - air_mc_) / 1000
                  + int64_t(cfg.burst_mw_per_k) * (cfg.limit_mc - skin_mc) / 1000;
        budget_ = int32_t(std::clamp<int64_t>(b, 0, cfg.battery_max_mw));
        park(other_mw, skin_mc);
        int32_t left = std::max(0, budget_ - other_mw);

        for (int i = 0; i < DIES; i++) {
            auto& s = d_[size_t(i)];
            s.want_mw = allowed(i, battery, charging) && !parked_[size_t(i)] ? std::clamp(want[size_t(i)], 0, cfg.max_mw[i]) : 0;
            if (s.want_mw) s.last_used = now_;
            step(i, s, dt_ms, other_mw);
            left -= floor_mw(i, s);
        }
        // CPU first (it runs the screen), then graphics, the assistant, the solver.
        for (int i = 0; i < DIES; i++) {
            auto& s = d_[size_t(i)];
            s.grant_mw = 0;
            if (s.state != DieState::Run) continue;
            int32_t extra = std::max(0, s.want_mw - cfg.idle_mw[i]);
            int32_t least = i == DIE_CPU ? 300 : 0;             // calls and the off switch always work
            s.grant_mw = std::clamp(left, std::min(least, extra), std::max(least, extra));
            s.grant_mw = std::min(s.grant_mw, extra);
            left -= s.grant_mw;
        }
        total_ = other_mw;
        for (int i = 0; i < DIES; i++) total_ += floor_mw(i, d_[size_t(i)]) + d_[size_t(i)].grant_mw;
    }

    const DieStatus& die(int i) const { return d_[size_t(i)]; }
    int32_t die_mw(int i) const { return floor_mw(i, d_[size_t(i)]) + d_[size_t(i)].grant_mw; }
    int32_t budget_mw() const { return budget_; }
    int32_t total_mw() const { return total_; }
    int32_t air_mc() const { return air_mc_; }
    bool held_back() const { for (int i = 0; i < DIES; i++) if (parked_[size_t(i)] || (d_[size_t(i)].state == DieState::Run && d_[size_t(i)].grant_mw + cfg.idle_mw[i] < d_[size_t(i)].want_mw)) return true; return false; }
    bool parked(int i) const { return parked_[size_t(i)]; }   // asleep because it is too hot
    bool dim() const { return dim_; }                         // the screen should go darker
    static bool allowed(int die, int battery, bool charging) {
        if (charging) return true;
        if (die == DIE_SUPER) return battery >= 15;
        if (die == DIE_AGI) return battery >= 5;
        return true;
    }

private:
    int32_t floor_mw(int i, const DieStatus& s) const {
        switch (s.state) {
            case DieState::Run: case DieState::Idle: return cfg.idle_mw[i];
            case DieState::Sleep: return cfg.sleep_mw;
            case DieState::Saving: case DieState::Loading: return cfg.transfer_mw;
            case DieState::Saved: return 0;
        }
        return 0;
    }
    // A die that is on but gets no power to work with still costs its idle power.
    // When the budget cannot even cover that, put the solver, then the assistant,
    // to sleep. The other two run the screen and calls, so after that dim the screen.
    void park(int32_t other, int32_t skin) {
        bool cooled = skin < cfg.limit_mc - 1500;             // otherwise it would flip on and off at the limit
        int32_t need = other + 300 + cfg.idle_mw[DIE_CPU] + cfg.idle_mw[DIE_ARCH] + 2 * cfg.sleep_mw;
        dim_ = budget_ < need || (dim_ && !cooled);
        for (int i : {DIE_AGI, DIE_SUPER}) {
            bool& p = parked_[size_t(i)];
            need += cfg.idle_mw[i] + 100;
            p = budget_ < need || (p && !cooled);
        }
    }
    void go(DieStatus& s, DieState n) { if (s.state != n) { s.state = n; s.since = now_; } }
    void step(int i, DieStatus& s, int32_t dt, int32_t other) {
        bool work = s.want_mw > 0;
        switch (s.state) {
            case DieState::Run: if (!work) go(s, DieState::Idle); break;
            case DieState::Idle:
                if (work) go(s, DieState::Run);
                else if (parked_[size_t(i)] || now_ - s.last_used >= cfg.sleep_after_ms) go(s, DieState::Sleep);
                break;
            case DieState::Sleep:
                if (work) go(s, DieState::Run);
                else if (i != DIE_CPU && now_ - s.last_used >= cfg.save_after_ms && may_move(other)) { go(s, DieState::Saving); s.left_ms = cfg.save_ms; }
                break;
            case DieState::Saving:                              // memory is still good until this ends
                if (work) { go(s, DieState::Run); break; }
                if ((s.left_ms -= dt) <= 0) go(s, DieState::Saved);
                break;
            case DieState::Saved: if (work && may_move(other)) { go(s, DieState::Loading); s.left_ms = cfg.load_ms; } break;
            case DieState::Loading: if ((s.left_ms -= dt) <= 0) go(s, work ? DieState::Run : DieState::Idle); break;
        }
    }
    // Moving 64 GB takes about 5 W for some seconds: one die at a time, and only with heat to spare.
    bool may_move(int32_t other) const {
        return !moving() && budget_ >= other + cfg.transfer_mw + 300 + cfg.idle_mw[DIE_CPU] + cfg.idle_mw[DIE_ARCH] + 2 * cfg.sleep_mw;
    }
    bool moving() const { for (auto& s : d_) if (s.state == DieState::Saving || s.state == DieState::Loading) return true; return false; }

    // Works out the air temperature from how fast the skin warms for the power used.
    void track_air(int32_t dt, int32_t skin) {
        acc_mj_ += int64_t(total_) * dt / 1000; acc_ms_ += dt;
        if (!last_skin_) {                  // the air is never warmer than an idle phone, so start from there
            last_skin_ = air_mc_ = skin; acc_mj_ = acc_ms_ = 0; return;
        }
        if (acc_ms_ < 20000) return;
        int64_t p = acc_mj_ * 1000 / acc_ms_;                                             // mean mW
        int64_t stored = int64_t(cfg.body_j_per_k) * (skin - last_skin_) * 1000 / acc_ms_; // mW going into heating
        int64_t mean = (int64_t(skin) + last_skin_) / 2;
        int64_t air = mean - (p - stored) * 1000 / cfg.body_mw_per_k;
        air_mc_ += int32_t((std::clamp<int64_t>(air, 0, 45000) - air_mc_) / 3);
        last_skin_ = skin; acc_mj_ = acc_ms_ = 0;
    }

    std::array<DieStatus, DIES> d_{};
    std::array<bool, DIES> parked_{};
    bool dim_ = false;
    int64_t now_ = 0, acc_mj_ = 0, acc_ms_ = 0;
    int32_t budget_ = 0, total_ = 0, air_mc_ = 0, last_skin_ = 0;
};

// The phone's body as one lump of heat, for running without the hardware.
struct BodyModel {
    int32_t skin_mc = 27000, air_mc = 25000, body_j_per_k = 260, body_mw_per_k = 287;
    int64_t carry = 0;
    void tick(int32_t dt_ms, int32_t mw) {
        int64_t net = mw - int64_t(body_mw_per_k) * (skin_mc - air_mc) / 1000;   // mW
        carry += net * dt_ms;                                                    // microjoules
        int64_t step = carry / (int64_t(body_j_per_k) * 1000);                   // thousandths of a degree
        skin_mc += int32_t(step);
        carry -= step * body_j_per_k * 1000;
    }
};

} // namespace bphone
