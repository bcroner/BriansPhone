// SPDX-License-Identifier: AGPL-3.0-or-later
// Runs the shell straight on the phone: the display through the kernel's DRM
// interface, touch and buttons through evdev. No X, no Wayland, no libraries.
#include "run.hpp"
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace bphone {
namespace {

volatile std::sig_atomic_t g_stop = 0;
template <class T> int ctl(int fd, unsigned long rq, T* a) { int r; do r = ::ioctl(fd, rq, a); while (r < 0 && errno == EINTR); return r; }

struct Buffer { uint32_t handle = 0, fb = 0, pitch = 0; uint64_t size = 0; uint8_t* map = nullptr; };

struct Display {
    int fd = -1, w = 0, h = 0;
    uint32_t crtc = 0, conn = 0;
    drm_mode_modeinfo mode{};
    Buffer buf[2];
    int back = 0;

    bool open_card(const std::string& path, int want_w, int want_h) {
        fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) return false;
        drm_mode_card_res res{};
        if (ctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0 || !res.count_connectors || !res.count_crtcs) return fail();
        std::vector<uint32_t> cr(res.count_crtcs), co(res.count_connectors), en(res.count_encoders), fb(res.count_fbs);
        res.crtc_id_ptr = uintptr_t(cr.data()); res.connector_id_ptr = uintptr_t(co.data()); res.encoder_id_ptr = uintptr_t(en.data()); res.fb_id_ptr = uintptr_t(fb.data());
        if (ctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) return fail();
        for (uint32_t id : co) {
            drm_mode_get_connector c{};
            c.connector_id = id;
            if (ctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0 || c.connection != 1 || !c.count_modes) continue;
            std::vector<drm_mode_modeinfo> modes(c.count_modes);
            std::vector<uint32_t> encs(c.count_encoders), props(c.count_props); std::vector<uint64_t> vals(c.count_props);
            c.modes_ptr = uintptr_t(modes.data()); c.encoders_ptr = uintptr_t(encs.data()); c.props_ptr = uintptr_t(props.data()); c.prop_values_ptr = uintptr_t(vals.data());
            if (ctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0) continue;
            mode = modes[0];
            for (auto& m : modes) if (m.type & DRM_MODE_TYPE_PREFERRED) { mode = m; break; }
            for (auto& m : modes) if (m.hdisplay == want_w && m.vdisplay == want_h) { mode = m; break; }
            for (uint32_t e : encs) {
                drm_mode_get_encoder g{};
                g.encoder_id = e;
                if (ctl(fd, DRM_IOCTL_MODE_GETENCODER, &g) < 0) continue;
                for (size_t i = 0; i < cr.size() && !crtc; i++) if (g.possible_crtcs >> i & 1) crtc = cr[i];
                if (crtc) break;
            }
            if (!crtc) continue;
            conn = id; w = mode.hdisplay; h = mode.vdisplay;
            return make(buf[0]) && make(buf[1]) ? true : fail();
        }
        return fail();
    }
    bool make(Buffer& b) {
        drm_mode_create_dumb d{};
        d.width = uint32_t(w); d.height = uint32_t(h); d.bpp = 32;
        if (ctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &d) < 0) return false;
        b.handle = d.handle; b.pitch = d.pitch; b.size = d.size;
        drm_mode_fb_cmd f{};
        f.width = d.width; f.height = d.height; f.pitch = d.pitch; f.bpp = 32; f.depth = 24; f.handle = d.handle;
        if (ctl(fd, DRM_IOCTL_MODE_ADDFB, &f) < 0) return false;
        b.fb = f.fb_id;
        drm_mode_map_dumb m{};
        m.handle = d.handle;
        if (ctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &m) < 0) return false;
        void* p = ::mmap(nullptr, b.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, off_t(m.offset));
        if (p == MAP_FAILED) return false;
        b.map = static_cast<uint8_t*>(p);
        return true;
    }
    bool fail() { if (fd >= 0) ::close(fd); fd = -1; crtc = 0; return false; }
    bool show(const std::vector<uint32_t>& px) {
        Buffer& b = buf[back];
        for (int y = 0; y < h; y++) std::memcpy(b.map + size_t(y) * b.pitch, px.data() + y * w, size_t(w) * 4);
        drm_mode_crtc c{};
        c.crtc_id = crtc; c.fb_id = b.fb; c.set_connectors_ptr = uintptr_t(&conn); c.count_connectors = 1; c.mode = mode; c.mode_valid = 1;
        back ^= 1;
        return ctl(fd, DRM_IOCTL_MODE_SETCRTC, &c) == 0;
    }
};

struct Input { int fd; bool touch = false; int x0 = 0, x1 = 1, y0 = 0, y1 = 1; bool mt = false; int x = 0, y = 0, slot = 0; bool down = false, was = false, shift = false, ctrl = false; };

bool has(const uint8_t* bits, int n) { return bits[n / 8] >> (n % 8) & 1; }

std::vector<Input> open_inputs() {
    std::vector<Input> out;
    DIR* d = ::opendir("/dev/input");
    if (!d) return out;
    while (dirent* e = ::readdir(d)) {
        if (std::strncmp(e->d_name, "event", 5)) continue;
        int fd = ::open((std::string("/dev/input/") + e->d_name).c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        Input in{fd};
        uint8_t abs[(ABS_MAX + 8) / 8]{}, keys[(KEY_MAX + 8) / 8]{};
        ::ioctl(fd, EVIOCGBIT(EV_ABS, sizeof abs), abs);
        ::ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys);
        in.mt = has(abs, ABS_MT_POSITION_X);
        in.touch = in.mt || (has(abs, ABS_X) && (has(keys, BTN_TOUCH) || has(keys, BTN_LEFT)));
        if (in.touch) {
            input_absinfo a{};
            ::ioctl(fd, EVIOCGABS(in.mt ? ABS_MT_POSITION_X : ABS_X), &a); in.x0 = a.minimum; in.x1 = std::max(a.maximum, a.minimum + 1);
            ::ioctl(fd, EVIOCGABS(in.mt ? ABS_MT_POSITION_Y : ABS_Y), &a); in.y0 = a.minimum; in.y1 = std::max(a.maximum, a.minimum + 1);
        }
        out.push_back(in);
    }
    ::closedir(d);
    return out;
}

void key_event(Shell& s, Input& in, int code, int value) {
    if (code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT) { in.shift = value; return; }
    if (code == KEY_LEFTCTRL || code == KEY_RIGHTCTRL) { in.ctrl = value; return; }
    if (!value) return;
    switch (code) {
        case KEY_POWER: if (value == 1) s.key(Key::Power); return;
        case KEY_HOMEPAGE: case KEY_F1: s.key(Key::Home); return;
        case KEY_BACK: case KEY_F2: s.key(Key::Back); return;
        case KEY_F3: s.key(Key::Recents); return;
        case KEY_F4: s.key(Key::Power); return;
        case KEY_ENTER: case KEY_KPENTER: s.key(Key::Enter); return;
        case KEY_BACKSPACE: s.key(Key::Backspace); return;
        case KEY_ESC: s.key(Key::Escape); return;
        case KEY_TAB: s.key(Key::Tab); return;
        case KEY_UP: s.key(Key::Up); return;
        case KEY_DOWN: s.key(Key::Down); return;
        case KEY_LEFT: s.key(Key::Left); return;
        case KEY_RIGHT: s.key(Key::Right); return;
        default: break;
    }
    struct { int first; const char *plain, *shifted; } rows[] = {     // US layout
        {KEY_1, "1234567890-=", "!@#$%^&*()_+"}, {KEY_Q, "qwertyuiop[]", "QWERTYUIOP{}"},
        {KEY_A, "asdfghjkl;'`", "ASDFGHJKL:\"~"}, {KEY_BACKSLASH, "\\zxcvbnm,./", "|ZXCVBNM<>?"}, {KEY_SPACE, " ", " "}};
    for (auto& r : rows) if (code >= r.first && code < r.first + int(std::strlen(r.plain))) { s.type({(in.shift ? r.shifted : r.plain) + code - r.first, 1}, in.ctrl); return; }
}

} // namespace

int run_panel(Shell& sh, Fonts& fonts, const Options& o) {
    Display d;
    for (int i = 0; i < 4 && d.fd < 0; i++) d.open_card("/dev/dri/card" + std::to_string(i), o.w, o.h);
    if (d.fd < 0) { std::fprintf(stderr, "No display found in /dev/dri\n"); return 1; }
    auto ins = open_inputs();
    int tty = ::open("/dev/tty0", O_RDWR | O_CLOEXEC);
    if (tty >= 0) ::ioctl(tty, KDSETMODE, KD_GRAPHICS);              // keep the text console off the picture
    std::signal(SIGTERM, [](int) { g_stop = 1; });
    std::signal(SIGINT, [](int) { g_stop = 1; });
    std::fprintf(stderr, "BriansPhone shell: %dx%d, %zu input devices\n", d.w, d.h, ins.size());
    std::vector<uint32_t> px(size_t(d.w) * size_t(d.h));
    int64_t next_batt = 0;
    bool first = true;
    while (!g_stop) {
        std::vector<pollfd> p;
        for (auto& i : ins) p.push_back({i.fd, POLLIN, 0});
        ::poll(p.data(), nfds_t(p.size()), sh.screen_on() ? 16 : 100);
        for (auto& in : ins) {
            input_event e[64];
            ssize_t n;
            while ((n = ::read(in.fd, e, sizeof e)) > 0) for (size_t k = 0; k < size_t(n) / sizeof(input_event); k++) {
                auto& v = e[k];
                if (v.type == EV_KEY && (v.code == BTN_TOUCH || v.code == BTN_LEFT)) { if (!in.mt) in.down = v.value; }
                else if (v.type == EV_KEY) key_event(sh, in, v.code, v.value);
                else if (v.type == EV_ABS) {
                    if (v.code == ABS_MT_SLOT) in.slot = v.value;
                    else if (in.mt && in.slot == 0 && v.code == ABS_MT_TRACKING_ID) in.down = v.value >= 0;
                    else if (in.mt ? in.slot == 0 && v.code == ABS_MT_POSITION_X : v.code == ABS_X) in.x = v.value;
                    else if (in.mt ? in.slot == 0 && v.code == ABS_MT_POSITION_Y : v.code == ABS_Y) in.y = v.value;
                } else if (v.type == EV_SYN && in.touch) {
                    float x = float(in.x - in.x0) / float(in.x1 - in.x0) * 360, y = float(in.y - in.y0) / float(in.y1 - in.y0) * 360 * float(d.h) / float(d.w);
                    if (in.down && !in.was) sh.touch_down(x, y); else if (in.down) sh.touch_move(x, y); else if (in.was) sh.touch_up(x, y);
                    in.was = in.down;
                }
            }
        }
        int64_t now = steady_ms();
        if (now >= next_batt) { next_batt = now + 30000; read_battery(sh); }
        sh.tick(now, wall_ms());
        if (sh.dirty() || first) {
            Canvas c(px.data(), d.w, d.h, fonts);
            sh.draw(c);
            if (!d.show(px) && first) { std::fprintf(stderr, "Can't show a picture: %s\n", std::strerror(errno)); g_stop = 1; }
            first = false;
        }
    }
    if (tty >= 0) { ::ioctl(tty, KDSETMODE, KD_TEXT); ::close(tty); }
    return 0;
}

} // namespace bphone
