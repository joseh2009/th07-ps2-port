// Host test: Ps2TextBlit must give the same bytes as SDL_BlitSurface (SDL 2.32.10, the version used by the PS2 build)
#include <SDL2/SDL.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "Ps2TextBlit.hpp"
static uint32_t rs = 12345;
static uint32_t rnd() { rs = rs * 1664525u + 1013904223u; return rs >> 8; }
int main(int argc, char **argv)
{
    int neg = argc > 1; // negative control: break the arithmetic and the test has to fail
    long cases = 0, bad = 0, fallbacks = 0;
    for (int it = 0; it < 6000; it++)
    {
        int sw = 1 + rnd() % 70, sh = 1 + rnd() % 40, dw = 1 + rnd() % 90, dh = 1 + rnd() % 60;
        SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, sw, sh, 32, SDL_PIXELFORMAT_ARGB8888);
        SDL_Surface *d1 = SDL_CreateRGBSurfaceWithFormat(0, dw, dh, 32, SDL_PIXELFORMAT_RGBA32);
        SDL_Surface *d2 = SDL_CreateRGBSurfaceWithFormat(0, dw, dh, 32, SDL_PIXELFORMAT_RGBA32);
        int mode = rnd() % 4; // 0 mostly transparent (text), 1 random alpha, 2 opaque-heavy, 3 all alpha values
        for (int i = 0; i < sw * sh; i++)
        {
            uint32_t a;
            switch (mode) { case 0: a = (rnd() % 5 == 0) ? (rnd() & 255) : 0; break; case 1: a = rnd() & 255; break;
                            case 2: a = (rnd() % 3) ? 255 : (rnd() & 255); break; default: a = i & 255; }
            ((uint32_t *)s->pixels)[i] = (a << 24) | (rnd() & 0xFFFFFF);
        }
        for (int i = 0; i < dw * dh; i++) ((uint32_t *)d1->pixels)[i] = ((uint32_t *)d2->pixels)[i] = (rnd() << 8) ^ rnd();
        int dx = (int)(rnd() % (dw + 60)) - 40, dy = (int)(rnd() % (dh + 40)) - 30;
        uint8_t r, g, b;
        switch (rnd() % 4) { case 0: r = g = b = 0; break; case 1: r = g = b = 255; break; default: r = rnd(); g = rnd(); b = rnd(); }
        SDL_SetSurfaceBlendMode(s, SDL_BLENDMODE_BLEND);
        SDL_SetSurfaceColorMod(s, r, g, b);
        SDL_Rect rc = {dx, dy, s->w, s->h};
        SDL_BlitSurface(s, NULL, d1, &rc);
        bool ok = Ps2TextBlit(s, d2, dx, dy, r, g, b);
        if (neg && ok && (it % 7 == 0)) ((uint8_t *)d2->pixels)[0] ^= 1; // sabotage
        if (!ok) fallbacks++;
        cases++;
        if (ok && memcmp(d1->pixels, d2->pixels, (size_t)dw * dh * 4) != 0) bad++;
        SDL_FreeSurface(s); SDL_FreeSurface(d1); SDL_FreeSurface(d2);
    }
    printf("%s: %ld cases, %ld differ, %ld fell back to SDL\n", neg ? "NEGATIVE CONTROL" : "test", cases, bad, fallbacks);
    return bad ? 1 : 0;
}
