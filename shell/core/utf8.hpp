// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace bphone {

inline void put_utf8(std::string& s, uint32_t c) {
    if (c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) c = 0xFFFD;
    if (c < 0x80) s += char(c);
    else if (c < 0x800) { s += char(0xC0 | c >> 6); s += char(0x80 | (c & 63)); }
    else if (c < 0x10000) { s += char(0xE0 | c >> 12); s += char(0x80 | (c >> 6 & 63)); s += char(0x80 | (c & 63)); }
    else { s += char(0xF0 | c >> 18); s += char(0x80 | (c >> 12 & 63)); s += char(0x80 | (c >> 6 & 63)); s += char(0x80 | (c & 63)); }
}

// Reads one code point and advances i. Bad bytes come back as U+FFFD, one at a time.
inline uint32_t next_utf8(std::string_view s, size_t& i) {
    uint8_t b = uint8_t(s[i++]);
    if (b < 0x80) return b;
    int n = b >= 0xF0 && b < 0xF5 ? 3 : b >= 0xE0 && b < 0xF0 ? 2 : b >= 0xC2 && b < 0xE0 ? 1 : 0;
    if (!n || i + size_t(n) > s.size()) return 0xFFFD;
    uint32_t c = b & (0x3F >> n);
    for (int k = 0; k < n; k++) {
        uint8_t d = uint8_t(s[i + size_t(k)]);
        if ((d & 0xC0) != 0x80) return 0xFFFD;
        c = c << 6 | (d & 63);
    }
    static constexpr uint32_t least[4] = {0, 0x80, 0x800, 0x10000};
    if (c < least[n] || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) return 0xFFFD;
    i += size_t(n);
    return c;
}

inline void pop_utf8(std::string& s) {
    while (!s.empty() && (uint8_t(s.back()) & 0xC0) == 0x80) s.pop_back();
    if (!s.empty()) s.pop_back();
}

} // namespace bphone
