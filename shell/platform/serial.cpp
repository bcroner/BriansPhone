// SPDX-License-Identifier: AGPL-3.0-or-later
#include "run.hpp"
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <termios.h>
#include <unistd.h>

namespace bphone {
namespace {
struct Serial : Link {
    int fd;
    explicit Serial(int f) : fd(f) {}
    ~Serial() override { ::close(fd); }
    void write(std::string_view s) override {
        for (int tries = 0; !s.empty() && tries < 200;) {
            ssize_t n = ::write(fd, s.data(), s.size());
            if (n > 0) s.remove_prefix(size_t(n));
            else if (errno == EAGAIN) { ::usleep(1000); tries++; }
            else if (errno != EINTR) return;
        }
    }
    std::string read() override {
        std::string s;
        char b[1024];
        for (ssize_t n; s.size() < 65536 && (n = ::read(fd, b, sizeof b)) > 0;) s.append(b, size_t(n));
        return s;
    }
};
} // namespace

std::unique_ptr<Link> open_serial(const std::string& dev) {
    int fd = ::open(dev.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return nullptr;
    termios t{};
    if (::tcgetattr(fd, &t) == 0) {
        ::cfmakeraw(&t);
        ::cfsetspeed(&t, B115200);
        t.c_cflag |= CLOCAL | CREAD;
        ::tcsetattr(fd, TCSANOW, &t);
    }
    return std::make_unique<Serial>(fd);
}

void read_battery(Shell& s) {
    std::error_code ec;
    for (std::filesystem::directory_iterator it("/sys/class/power_supply", ec), end; !ec && it != end; it.increment(ec)) {
        auto get = [&](const char* f) { std::ifstream in(it->path() / f); std::string v; std::getline(in, v); return v; };
        if (get("type") != "Battery" || get("scope") == "Device") continue;
        std::string c = get("capacity");
        if (!c.empty()) { s.set_battery(std::clamp(std::atoi(c.c_str()), 0, 100), get("status") == "Charging"); return; }
    }
}

} // namespace bphone
