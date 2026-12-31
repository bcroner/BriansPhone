// SPDX-License-Identifier: AGPL-3.0-or-later
#include "platform/run.hpp"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
using namespace bphone;

static const char* HELP =
    "briansphone: the BriansPhone shell\n\n"
    "  --modem DEVICE   use a real modem on this serial port, such as /dev/ttyUSB2.\n"
    "                   Calls and texts are then real and may cost money.\n"
    "                   Without this the network is simulated.\n"
    "  --data DIR       where contacts, texts and settings are kept\n"
    "                   (default: ~/.local/share/briansphone)\n"
    "  --size WxH       window or display size in pixels\n"
#ifdef BPHONE_SDL
    "  --window         run in a window (default)\n"
#endif
#ifdef __linux__
    "  --panel          run on the phone's own display, without a desktop\n"
#endif
    "  --help           this text\n\n"
    "In a window: the mouse is a finger. F1 Home, F2 Back, F3 recent apps, F4 Power.\n";

int main(int argc, char** argv) {
    Options o;
    [[maybe_unused]] bool panel = false;
#ifndef BPHONE_SDL
    panel = true;
#endif
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto val = [&]() -> std::string { if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", a.c_str()); std::exit(2); } return argv[++i]; };
        if (a == "--modem") o.modem = val();
        else if (a == "--data") o.data = val();
        else if (a == "--size") { std::string v = val(); if (std::sscanf(v.c_str(), "%dx%d", &o.w, &o.h) != 2 || o.w < 180 || o.h < 320 || o.w > 8000 || o.h > 8000) { std::fprintf(stderr, "--size looks like 1440x3120\n"); return 2; } }
#ifdef BPHONE_SDL
        else if (a == "--window") panel = false;
#endif
#ifdef __linux__
        else if (a == "--panel") panel = true;
#endif
        else if (a == "--help" || a == "-h") { std::fputs(HELP, stdout); return 0; }
        else { std::fprintf(stderr, "Unknown option %s\n\n%s", a.c_str(), HELP); return 2; }
    }
    const char* home = std::getenv("HOME");
    if (o.data.empty()) o.data = std::string(home && *home ? home : "/var/lib") + "/.local/share/briansphone";

    Fonts fonts;
    const char* fe = std::getenv("BPHONE_FONTS");
    bool ok = false;
    for (std::string d : {std::string(fe ? fe : ""), std::string("/usr/share/briansphone/fonts"), std::string(BPHONE_FONT_DIR)})
        if (!d.empty() && (ok = fonts.load(d))) break;
    if (!ok) { std::fprintf(stderr, "Can't find the fonts. Set BPHONE_FONTS to the shell/fonts folder.\n"); return 1; }

    std::unique_ptr<Link> link;
    SimModem* sim = nullptr;
    if (!o.modem.empty()) {
        link = open_serial(o.modem);
        if (!link) { std::fprintf(stderr, "Can't open %s: %s\n", o.modem.c_str(), std::strerror(errno)); return 1; }
    } else {
        auto s = std::make_unique<SimModem>();
        sim = s.get();
        link = std::move(s);
    }
    Store store(o.data);
    Modem modem(*link);
    Shell shell(store, modem, sim);
#ifdef BPHONE_SDL
    if (!panel) return run_window(shell, fonts, o);
#endif
#ifdef __linux__
    return run_panel(shell, fonts, o);
#else
    (void)panel;
    return 1;
#endif
}
