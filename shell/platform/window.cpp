// SPDX-License-Identifier: AGPL-3.0-or-later
// The phone in a window. The mouse is a finger; the keyboard types.
// F1 Home, F2 Back, F3 recent apps, F4 Power.
#include "run.hpp"
#include <SDL.h>
#include <cstdio>

namespace bphone {

int run_window(Shell& sh, Fonts& fonts, const Options& o) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { std::fprintf(stderr, "Can't open a window: %s\n", SDL_GetError()); return 1; }
    int w = o.w ? o.w : 396, h = o.h ? o.h : w * 780 / 360;
    SDL_Window* win = SDL_CreateWindow("BriansPhone", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h, SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_RESIZABLE);
    SDL_Renderer* r = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC) : nullptr;
    if (win && !r) r = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!r) { std::fprintf(stderr, "Can't open a window: %s\n", SDL_GetError()); SDL_Quit(); return 1; }
    SDL_SetWindowMinimumSize(win, 240, 480);
    SDL_StartTextInput();
    SDL_Texture* tex = nullptr;
    int tw = 0, th = 0;
    std::vector<uint32_t> px;
    int64_t next_batt = 0;
    bool quit = false, first = true;
    while (!quit) {
        SDL_Event e;
        int ww, wh;
        SDL_GetWindowSize(win, &ww, &wh);
        // A phone-shaped picture in the middle of whatever shape the window is.
        float s = std::min(float(ww) / 360, float(wh) / 640), ph = std::min(float(wh) / s, 860.f);
        float ox = (float(ww) - 360 * s) / 2, oy = (float(wh) - ph * s) / 2;
        auto X = [&](int x) { return (float(x) - ox) / s; };
        auto Y = [&](int y) { return (float(y) - oy) / s; };
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) quit = true;
            else if (e.type == SDL_WINDOWEVENT) first = true;
            else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) sh.touch_down(X(e.button.x), Y(e.button.y));
            else if (e.type == SDL_MOUSEMOTION) sh.touch_move(X(e.motion.x), Y(e.motion.y));
            else if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT) sh.touch_up(X(e.button.x), Y(e.button.y));
            else if (e.type == SDL_TEXTINPUT) sh.type(e.text.text);
            else if (e.type == SDL_KEYDOWN) {
                switch (e.key.keysym.sym) {
                    case SDLK_RETURN: case SDLK_KP_ENTER: sh.key(Key::Enter); break;
                    case SDLK_BACKSPACE: sh.key(Key::Backspace); break;
                    case SDLK_ESCAPE: sh.key(Key::Escape); break;
                    case SDLK_TAB: sh.key(Key::Tab); break;
                    case SDLK_UP: sh.key(Key::Up); break;
                    case SDLK_DOWN: sh.key(Key::Down); break;
                    case SDLK_LEFT: sh.key(Key::Left); break;
                    case SDLK_RIGHT: sh.key(Key::Right); break;
                    case SDLK_F1: sh.key(Key::Home); break;
                    case SDLK_F2: sh.key(Key::Back); break;
                    case SDLK_F3: sh.key(Key::Recents); break;
                    case SDLK_F4: sh.key(Key::Power); break;
                    default:
                        if ((e.key.keysym.mod & KMOD_CTRL) && e.key.keysym.sym >= 'a' && e.key.keysym.sym <= 'z') { char c = char(e.key.keysym.sym); sh.type({&c, 1}, true); }
                }
            }
        }
        int64_t now = steady_ms();
        if (now >= next_batt) { next_batt = now + 30000; read_battery(sh); }
        sh.tick(now, wall_ms());
        if (sh.dirty() || first) {
            int rw, rh;
            SDL_GetRendererOutputSize(r, &rw, &rh);
            float hd = float(rw) / float(ww);
            int cw = std::max(1, int(360 * s * hd)), ch = std::max(1, int(ph * s * hd));
            if (cw != tw || ch != th) {
                if (tex) SDL_DestroyTexture(tex);
                tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, cw, ch);
                tw = cw; th = ch; px.assign(size_t(cw) * size_t(ch), 0);
            }
            Canvas c(px.data(), tw, th, fonts);
            sh.draw(c);
            SDL_UpdateTexture(tex, nullptr, px.data(), tw * 4);
            first = false;
        }
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        SDL_RenderClear(r);
        SDL_Rect dst{(int(ox * float(tw) / (360 * s))), int(oy * float(tw) / (360 * s)), tw, th};
        SDL_RenderCopy(r, tex, nullptr, &dst);
        SDL_RenderPresent(r);
        SDL_Delay(sh.screen_on() ? 8 : 60);
    }
    SDL_Quit();
    return 0;
}

} // namespace bphone
