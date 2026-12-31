// SPDX-License-Identifier: AGPL-3.0-or-later
// SHA-256, HMAC and PBKDF2: used to store the lock-screen PIN.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace bphone {

using Digest = std::array<uint8_t, 32>;

class Sha256 {
public:
    void update(const uint8_t* p, size_t n) {
        total_ += n;
        while (n) {
            size_t k = std::min(n, sizeof(buf_) - fill_);
            std::memcpy(buf_ + fill_, p, k);
            fill_ += k; p += k; n -= k;
            if (fill_ == 64) { block(buf_); fill_ = 0; }
        }
    }
    Digest finish() {
        uint64_t bits = total_ * 8;
        uint8_t pad = 0x80, zero = 0;
        update(&pad, 1);
        while (fill_ != 56) update(&zero, 1);
        uint8_t len[8];
        for (int i = 0; i < 8; i++) len[i] = uint8_t(bits >> (56 - 8 * i));
        update(len, 8);
        Digest d;
        for (int i = 0; i < 32; i++) d[size_t(i)] = uint8_t(h_[i / 4] >> (24 - 8 * (i % 4)));
        return d;
    }

private:
    static uint32_t rr(uint32_t x, int n) { return x >> n | x << (32 - n); }
    void block(const uint8_t* p) {
        static constexpr uint32_t K[64] = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
            0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
            0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
            0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
            w[i] = uint32_t(p[4*i]) << 24 | uint32_t(p[4*i+1]) << 16 | uint32_t(p[4*i+2]) << 8 | p[4*i+3];
        for (int i = 16; i < 64; i++) {
            uint32_t a = rr(w[i-15],7) ^ rr(w[i-15],18) ^ w[i-15] >> 3;
            uint32_t b = rr(w[i-2],17) ^ rr(w[i-2],19) ^ w[i-2] >> 10;
            w[i] = w[i-16] + a + w[i-7] + b;
        }
        uint32_t s[8];
        std::memcpy(s, h_, sizeof s);
        for (int i = 0; i < 64; i++) {
            uint32_t t1 = s[7] + (rr(s[4],6) ^ rr(s[4],11) ^ rr(s[4],25)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) + K[i] + w[i];
            uint32_t t2 = (rr(s[0],2) ^ rr(s[0],13) ^ rr(s[0],22)) + ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
            for (int j = 7; j > 0; j--) s[j] = s[j-1];
            s[4] += t1; s[0] = t1 + t2;
        }
        for (int i = 0; i < 8; i++) h_[i] += s[i];
    }
    uint32_t h_[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    uint8_t buf_[64]{};
    size_t fill_ = 0;
    uint64_t total_ = 0;
};

inline Digest hmac(std::string_view key, const uint8_t* msg, size_t n) {
    uint8_t k[64]{};
    if (key.size() > 64) {
        Sha256 h; h.update(reinterpret_cast<const uint8_t*>(key.data()), key.size());
        auto d = h.finish(); std::memcpy(k, d.data(), 32);
    } else std::memcpy(k, key.data(), key.size());
    uint8_t ip[64], op[64];
    for (int i = 0; i < 64; i++) { ip[i] = k[i] ^ 0x36; op[i] = k[i] ^ 0x5c; }
    Sha256 a; a.update(ip, 64); a.update(msg, n); auto in = a.finish();
    Sha256 b; b.update(op, 64); b.update(in.data(), 32);
    return b.finish();
}

// One 32-byte block of PBKDF2-HMAC-SHA256.
inline Digest pbkdf2(std::string_view pass, const std::vector<uint8_t>& salt, int rounds) {
    auto m = salt;
    for (uint8_t b : {0, 0, 0, 1}) m.push_back(b);
    Digest u = hmac(pass, m.data(), m.size()), t = u;
    for (int i = 1; i < rounds; i++) {
        u = hmac(pass, u.data(), 32);
        for (size_t j = 0; j < 32; j++) t[j] ^= u[j];
    }
    return t;
}

inline bool same(const Digest& a, const Digest& b) {   // constant time
    uint8_t d = 0;
    for (size_t i = 0; i < 32; i++) d |= a[i] ^ b[i];
    return d == 0;
}

template <class C> std::string to_hex(const C& c) {
    std::string s;
    for (uint8_t b : c) { s += "0123456789abcdef"[b >> 4]; s += "0123456789abcdef"[b & 15]; }
    return s;
}
inline bool from_hex(std::string_view s, std::vector<uint8_t>& out) {
    auto v = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    out.clear();
    if (s.size() % 2) return false;
    for (size_t i = 0; i < s.size(); i += 2) {
        int a = v(s[i]), b = v(s[i + 1]);
        if (a < 0 || b < 0) return false;
        out.push_back(uint8_t(a << 4 | b));
    }
    return true;
}

} // namespace bphone
