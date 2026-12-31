// SPDX-License-Identifier: AGPL-3.0-or-later
#include "sms.hpp"
#include "crypto.hpp"
#include "utf8.hpp"

namespace bphone {
namespace {

// The GSM 7-bit default alphabet; 0x1B is the escape to the second table.
constexpr char16_t GSM[128] = {
    u'@',u'£',u'$',u'¥',u'è',u'é',u'ù',u'ì',u'ò',u'Ç',u'\n',u'Ø',u'ø',u'\r',u'Å',u'å',
    u'Δ',u'_',u'Φ',u'Γ',u'Λ',u'Ω',u'Π',u'Ψ',u'Σ',u'Θ',u'Ξ',0xFFFF,u'Æ',u'æ',u'ß',u'É',
    u' ',u'!',u'"',u'#',u'¤',u'%',u'&',u'\'',u'(',u')',u'*',u'+',u',',u'-',u'.',u'/',
    u'0',u'1',u'2',u'3',u'4',u'5',u'6',u'7',u'8',u'9',u':',u';',u'<',u'=',u'>',u'?',
    u'¡',u'A',u'B',u'C',u'D',u'E',u'F',u'G',u'H',u'I',u'J',u'K',u'L',u'M',u'N',u'O',
    u'P',u'Q',u'R',u'S',u'T',u'U',u'V',u'W',u'X',u'Y',u'Z',u'Ä',u'Ö',u'Ñ',u'Ü',u'§',
    u'¿',u'a',u'b',u'c',u'd',u'e',u'f',u'g',u'h',u'i',u'j',u'k',u'l',u'm',u'n',u'o',
    u'p',u'q',u'r',u's',u't',u'u',u'v',u'w',u'x',u'y',u'z',u'ä',u'ö',u'ñ',u'ü',u'à'};
constexpr struct { uint8_t code; char16_t ch; } EXT[] = {
    {0x0A,u'\f'},{0x14,u'^'},{0x28,u'{'},{0x29,u'}'},{0x2F,u'\\'},{0x3C,u'['},{0x3D,u'~'},{0x3E,u']'},{0x40,u'|'},{0x65,u'€'}};

using Units = std::vector<std::vector<uint16_t>>;   // one entry per character: 1 or 2 septets / UTF-16 units

bool to_gsm(std::string_view s, Units& out) {
    out.clear();
    for (size_t i = 0; i < s.size();) {
        uint32_t c = next_utf8(s, i);
        bool ok = false;
        for (int k = 0; k < 128 && !ok; k++)
            if (k != 0x1B && GSM[k] == c) { out.push_back({uint16_t(k)}); ok = true; }
        for (auto& e : EXT)
            if (!ok && e.ch == c) { out.push_back({0x1B, e.code}); ok = true; }
        if (!ok) return false;
    }
    return true;
}

Units to_ucs2(std::string_view s) {
    Units out;
    for (size_t i = 0; i < s.size();) {
        uint32_t c = next_utf8(s, i);
        if (c < 0x10000) out.push_back({uint16_t(c)});
        else { c -= 0x10000; out.push_back({uint16_t(0xD800 | c >> 10), uint16_t(0xDC00 | (c & 0x3FF))}); }
    }
    return out;
}

std::vector<std::vector<uint16_t>> split(const Units& u, size_t whole, size_t part) {
    size_t n = 0;
    for (auto& c : u) n += c.size();
    size_t room = n <= whole ? whole : part;
    std::vector<std::vector<uint16_t>> r(1);
    for (auto& c : u) {
        if (r.back().size() + c.size() > room) r.emplace_back();     // never cuts a character in two
        r.back().insert(r.back().end(), c.begin(), c.end());
    }
    return r;
}

std::vector<uint8_t> pack7(const std::vector<uint16_t>& s, int fill) {
    std::vector<uint8_t> o((s.size() * 7 + size_t(fill) + 7) / 8);
    size_t bit = size_t(fill);
    for (uint16_t c : s) for (int b = 0; b < 7; b++, bit++) if (c >> b & 1) o[bit / 8] |= uint8_t(1 << bit % 8);
    return o;
}

std::string unpack7(const uint8_t* p, size_t bytes, size_t first, size_t count) {
    std::string s;
    bool esc = false;
    for (size_t i = first; i < first + count; i++) {
        int c = 0;
        for (size_t b = 0; b < 7; b++) {
            size_t bit = i * 7 + b;
            if (bit / 8 < bytes && p[bit / 8] >> bit % 8 & 1) c |= 1 << b;
        }
        if (esc) {
            esc = false;
            char16_t ch = u' ';
            for (auto& e : EXT) if (e.code == c) ch = e.ch;
            put_utf8(s, ch);
        } else if (c == 0x1B) esc = true;
        else put_utf8(s, GSM[c]);
    }
    return s;
}

// Address digits are packed two to a byte, low half first.
constexpr char DIG[] = "0123456789*#abc";

void put_addr(std::vector<uint8_t>& o, std::string_view num) {
    bool intl = !num.empty() && num[0] == '+';
    if (intl) num.remove_prefix(1);
    o.push_back(uint8_t(num.size()));
    o.push_back(intl ? 0x91 : 0x81);
    for (size_t i = 0; i < num.size(); i += 2) {
        auto v = [&](size_t k) { return k < num.size() ? uint8_t(std::string_view(DIG).find(num[k])) : uint8_t(15); };
        o.push_back(uint8_t(v(i) | v(i + 1) << 4));
    }
}

struct Reader {
    const std::vector<uint8_t>& b; size_t i = 0; bool ok = true;
    uint8_t u8() { if (i >= b.size()) { ok = false; return 0; } return b[i++]; }
    const uint8_t* take(size_t n) { if (n > b.size() - i) { ok = false; return nullptr; } auto p = b.data() + i; i += n; return p; }
};

std::string get_addr(Reader& r) {
    size_t digits = r.u8(); uint8_t type = r.u8();
    const uint8_t* p = r.take((digits + 1) / 2);
    if (!p) return {};
    if ((type & 0x70) == 0x50) return unpack7(p, (digits + 1) / 2, 0, digits * 4 / 7);   // a name, not a number
    std::string s = (type & 0x70) == 0x10 ? "+" : "";
    for (size_t k = 0; k < digits; k++) {
        int d = p[k / 2] >> (k % 2 * 4) & 15;
        if (d < 15) s += DIG[d];
    }
    return s;
}

bool get_text(Reader& r, uint8_t dcs, bool udhi, SmsIn& m) {
    size_t udl = r.u8();
    bool ucs2 = (dcs & 0xCC) == 0x08 || (dcs & 0xF0) == 0xE0;
    bool eight = (dcs & 0xCC) == 0x04 || (dcs & 0xF4) == 0xF4;
    size_t bytes = ucs2 || eight ? udl : (udl * 7 + 7) / 8;
    const uint8_t* p = r.take(bytes);
    if (!r.ok) return false;
    size_t head = 0;
    if (udhi) {
        if (!bytes) return false;
        head = size_t(p[0]) + 1;
        if (head > bytes) return false;
        for (size_t i = 1; i + 1 < head;) {
            size_t id = p[i], len = p[i + 1];
            if (i + 2 + len > head) return false;
            const uint8_t* d = p + i + 2;
            if (id == 0 && len == 3) { m.ref = d[0]; m.total = d[1]; m.seq = d[2]; }
            if (id == 8 && len == 4) { m.ref = 0x10000 | d[0] << 8 | d[1]; m.total = d[2]; m.seq = d[3]; }
            i += 2 + len;
        }
        if (m.total < 1 || m.seq < 1 || m.seq > m.total) { m.total = m.seq = 1; m.ref = 0; }
    }
    if (ucs2) {
        for (size_t i = head; i + 1 < bytes; i += 2) {
            uint32_t c = uint32_t(p[i]) << 8 | p[i + 1];
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < bytes) {
                uint32_t d = uint32_t(p[i + 2]) << 8 | p[i + 3];
                if (d >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c & 0x3FF) << 10 | (d & 0x3FF)); i += 2; }
            }
            put_utf8(m.text, c);
        }
    } else if (eight) m.text = "(" + std::to_string(bytes - head) + " bytes of data)";
    else {
        size_t skip = (head * 8 + 6) / 7;
        if (skip > udl) return false;
        m.text = unpack7(p, bytes, skip, udl - skip);
    }
    return true;
}

} // namespace

std::string clean_number(std::string_view in) {
    std::string s;
    for (char c : in) {
        if ((c >= '0' && c <= '9') || c == '*' || c == '#') s += c;
        else if (c == '+' && s.empty()) s += c;
        else if (c != ' ' && c != '-' && c != '(' && c != ')' && c != '.') return {};
    }
    return s == "+" || s.size() > 21 ? std::string{} : s;
}

int sms_parts(std::string_view t) {
    Units u;
    return int(to_gsm(t, u) ? split(u, 160, 153).size() : split(to_ucs2(t), 70, 67).size());
}

std::vector<SmsPart> encode_sms(std::string_view number, std::string_view text, uint8_t ref) {
    std::string num = clean_number(number);
    if (num.empty()) return {};
    Units u;
    bool gsm = to_gsm(text, u);
    auto parts = gsm ? split(u, 160, 153) : split(to_ucs2(text), 70, 67);
    if (parts.size() > 255) return {};
    bool multi = parts.size() > 1;
    std::vector<SmsPart> out;
    for (size_t k = 0; k < parts.size(); k++) {
        std::vector<uint8_t> o{0x00, uint8_t(multi ? 0x41 : 0x01), 0x00};   // SIM's message centre, SUBMIT, reference
        put_addr(o, num);
        o.push_back(0x00);
        o.push_back(gsm ? 0x00 : 0x08);
        std::vector<uint8_t> udh;
        if (multi) udh = {5, 0, 3, ref, uint8_t(parts.size()), uint8_t(k + 1)};
        std::vector<uint8_t> body;
        if (gsm) {
            body = pack7(parts[k], multi ? 1 : 0);
            o.push_back(uint8_t(parts[k].size() + (multi ? 7 : 0)));
        } else {
            for (uint16_t c : parts[k]) { body.push_back(uint8_t(c >> 8)); body.push_back(uint8_t(c)); }
            o.push_back(uint8_t(body.size() + udh.size()));
        }
        o.insert(o.end(), udh.begin(), udh.end());
        o.insert(o.end(), body.begin(), body.end());
        out.push_back({to_hex(o), int(o.size()) - 1});
    }
    return out;
}

std::optional<SmsIn> decode_deliver(std::string_view hex) {
    std::vector<uint8_t> b;
    if (!from_hex(hex, b)) return {};
    Reader r{b};
    r.take(r.u8());
    uint8_t first = r.u8();
    if (!r.ok || (first & 3) != 0) return {};
    SmsIn m;
    m.number = get_addr(r);
    r.u8();
    uint8_t dcs = r.u8();
    const uint8_t* t = r.take(7);
    if (!r.ok) return {};
    auto bcd = [](uint8_t v) { return (v & 15) * 10 + (v >> 4); };
    m.year = 2000 + bcd(t[0]); m.month = bcd(t[1]); m.day = bcd(t[2]);
    m.hour = bcd(t[3]); m.minute = bcd(t[4]); m.second = bcd(t[5]);
    m.tz_quarters = bcd(t[6] & 0xF7) * (t[6] & 8 ? -1 : 1);
    if (!get_text(r, dcs, first & 0x40, m)) return {};
    return m;
}

std::optional<SmsIn> decode_submit(std::string_view hex) {
    std::vector<uint8_t> b;
    if (!from_hex(hex, b)) return {};
    Reader r{b};
    r.take(r.u8());
    uint8_t first = r.u8();
    if (!r.ok || (first & 3) != 1) return {};
    r.u8();
    SmsIn m;
    m.number = get_addr(r);
    r.u8();
    uint8_t dcs = r.u8();
    int vp = first >> 3 & 3;
    r.take(vp == 0 ? 0 : vp == 2 ? 1 : 7);
    if (!r.ok || !get_text(r, dcs, first & 0x40, m)) return {};
    return m;
}

} // namespace bphone
