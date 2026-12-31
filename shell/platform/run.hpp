// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "../ui/shell.hpp"
#include <chrono>
#include <string>

namespace bphone {

struct Options { std::string data, modem, fonts; int w = 0, h = 0; };

inline int64_t steady_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() + 1; }
inline int64_t wall_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

int run_window(Shell&, Fonts&, const Options&);     // a window on a desktop computer (SDL2)
int run_panel(Shell&, Fonts&, const Options&);      // the phone's own display and touch panel (Linux DRM and evdev)

std::unique_ptr<Link> open_serial(const std::string& device);   // null if it cannot be opened
void read_battery(Shell&);                                      // from /sys/class/power_supply, if there is one

} // namespace bphone
