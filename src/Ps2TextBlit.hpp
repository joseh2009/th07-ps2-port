#pragma once

// Fast replacement for the 5 SDL_BlitSurface calls that compose a line of text (TextHelper.cpp), PS2 only.
//
// Measured on console: composing one line took 172 ms of the 177 ms the whole line costs, because a blit with a colour
// modulation and alpha blending goes through SDL's generic per-pixel path (SDL_Blit_Slow) for every pixel of the glyph
// surface, most of which are fully transparent. The arithmetic below is the same as that path (SDL 2.32.10,
// SDL_blit_slow.c, SDL_COPY_BLEND [+ SDL_COPY_MODULATE_COLOR]) and gives the same bytes: it is checked pixel for pixel
// against SDL_BlitSurface on the host (out/verificacao/textblit_test.cpp). The speed comes from two exact shortcuts:
// a source pixel with alpha 0 leaves the destination as it is (0 + 255*d/255 == d), and the loop has no per-pixel
// format decoding. Only the one pair of formats TextHelper uses is handled (SDL_ttf blended text: ARGB8888 source,
// RGBA32 destination); anything else returns false and the caller uses SDL_BlitSurface as before.

#include <SDL2/SDL_surface.h>
#include <stdint.h>

inline bool Ps2TextBlit(SDL_Surface *src, SDL_Surface *dst, int dx, int dy, uint8_t modR, uint8_t modG, uint8_t modB)
{
    if (!src || !dst || !src->pixels || !dst->pixels)
        return false;
    // A pure white modulation sets no flag in SDL, which then picks an optimized blitter that rounds differently
    // (found by the host test: off by one in the colour bytes). Leave that case to SDL so the result is identical.
    if (modR == 255 && modG == 255 && modB == 255)
        return false;
    if (src->format->format != SDL_PIXELFORMAT_ARGB8888 || dst->format->format != SDL_PIXELFORMAT_RGBA32)
        return false;
    SDL_BlendMode sbm = SDL_BLENDMODE_NONE;
    SDL_GetSurfaceBlendMode(src, &sbm);
    if (sbm != SDL_BLENDMODE_BLEND)
        return false;
    // The slow path ignores the colour key and RLE; if either is on, let SDL decide
    if (SDL_HasColorKey(src) || SDL_MUSTLOCK(src))
        return false;
    Uint8 ar = 255;
    SDL_GetSurfaceAlphaMod(src, &ar);
    if (ar != 255)
        return false;

    // the same clipping as SDL_BlitSurface: whole source at (dx, dy), clipped to the destination
    int sx0 = 0, sy0 = 0, w = src->w, h = src->h;
    if (dx < 0)
    {
        sx0 = -dx;
        w -= sx0;
        dx = 0;
    }
    if (dy < 0)
    {
        sy0 = -dy;
        h -= sy0;
        dy = 0;
    }
    if (dx + w > dst->w)
        w = dst->w - dx;
    if (dy + h > dst->h)
        h = dst->h - dy;
    if (w <= 0 || h <= 0)
        return true; // nothing to draw: SDL also draws nothing

    for (int y = 0; y < h; y++)
    {
        const uint32_t *s = (const uint32_t *)((const uint8_t *)src->pixels + (size_t)(sy0 + y) * src->pitch) + sx0;
        uint8_t *d = (uint8_t *)dst->pixels + (size_t)(dy + y) * dst->pitch + (size_t)dx * 4;
        for (int x = 0; x < w; x++, d += 4)
        {
            const uint32_t v = s[x];
            const unsigned a = v >> 24;
            if (a == 0)
                continue; // leaves the destination exactly as it is
            unsigned r = ((v >> 16) & 255u) * modR / 255u;
            unsigned g = ((v >> 8) & 255u) * modG / 255u;
            unsigned b = (v & 255u) * modB / 255u;
            if (a < 255)
            {
                r = r * a / 255u;
                g = g * a / 255u;
                b = b * a / 255u;
                const unsigned ia = 255u - a;
                d[0] = (uint8_t)(r + ia * d[0] / 255u);
                d[1] = (uint8_t)(g + ia * d[1] / 255u);
                d[2] = (uint8_t)(b + ia * d[2] / 255u);
                d[3] = (uint8_t)(a + ia * d[3] / 255u);
            }
            else
            {
                d[0] = (uint8_t)r;
                d[1] = (uint8_t)g;
                d[2] = (uint8_t)b;
                d[3] = 255;
            }
        }
    }
    return true;
}
