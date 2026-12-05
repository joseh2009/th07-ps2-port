#include "TextHelper.hpp"

#include <SDL2/SDL_surface.h>
#include <SDL2/SDL_ttf.h>
#ifdef __PS2__
#if defined(__PS2__) && !defined(TH07_PS2_NO_FAST_TEXT_BLIT)
#include "Ps2TextBlit.hpp"
#define PS2_FAST_TEXT_BLIT 1
#endif
#if defined(__PS2__) && !defined(TH07_PS2_NO_LOAD_PUMP)
#include "ps2audio.hpp"
// Every line of text is a long call (the font renderer alone takes ~70 ms, a menu draws a dozen of them) and the
// audsrv queue holds only about 90 ms of sound. The audio is topped up before the line and again after the glyphs are
// rendered; the mixed sound is the same, only produced earlier. TH07_PS2_NO_LOAD_PUMP removes it.
#define PS2_TEXT_PUMP() ps2audio_pump()
#else
#define PS2_TEXT_PUMP() ((void)0)
#endif
#ifdef __PS2__
#include "Ps2Timing.hpp"
#else
#define PS2_SPAN(n)
#endif
#include "Ps2ShiftJis.hpp"
#if defined(__PS2__) && !defined(TH07_PS2_NO_FONT_CACHE)
#include <kernel.h>
#include <timer.h>
#define PS2_RW_NOW_US() ((uint32_t)(GetTimerSystemTime() / (kBUSCLK / 1000000)))
#include "Ps2CachedRW.hpp"
#define PS2_FONT_CACHE 1
#endif
uint32_t g_Ps2FontHits, g_Ps2FontMisses, g_Ps2FontMissUs, g_Ps2FontMaxUs;
#ifdef PS2_FONT_CACHE
// msgothic.ttc through a block cache: 8 KB x 32 = 256 KB
static TTF_Font *Ps2OpenFont(int size)
{
    SDL_RWops *rw = Ps2CachedRWFromFile("msgothic.ttc", 8192, 32);
    if (rw)
    {
        TTF_Font *f = TTF_OpenFontRW(rw, 1, size); // closes rw with the font
        if (f)
            return f;
    }
    return TTF_OpenFont("msgothic.ttc", size);
}
#else
#define Ps2OpenFont(size) TTF_OpenFont("msgothic.ttc", size)
#endif
#endif

#include "GameErrorContext.hpp"
#include "Supervisor.hpp"
#include "graphics/ZunGraphics.hpp"
#include "inttypes.hpp"

static TTF_Font *g_Font = nullptr;

// stolen from
// https://stackoverflow.com/questions/3404199/how-to-find-out-the-encoding-of-a-file-c-sharp/3404317#3404317
bool IsUtf8(const char *string)
{
    i32 charByteCounter = 1;
    unsigned char curByte;

    size_t len = strlen(string);
    for (size_t i = 0; i < len; i++)
    {
        curByte = string[i];
        if (charByteCounter == 1)
        {
            if (curByte >= 0x80)
            {
                while (((curByte <<= 1) & 0x80) != 0)
                {
                    charByteCounter++;
                }
                if (charByteCounter == 1 || charByteCounter > 6)
                {
                    return false;
                }
            }
        }
        else
        {
            if ((curByte & 0xC0) != 0x80)
            {
                return false;
            }
            charByteCounter--;
        }
    }
    if (charByteCounter > 1)
    {
        return false;
    }

    return true;
}

TextHelper::TextHelper()
{
    this->buffer = NULL;
    this->width = 0;
    this->height = 0;
}

TextHelper::~TextHelper()
{
    ReleaseBuffer();
}

bool TextHelper::ReleaseBuffer()
{
    if (this->buffer)
    {
        SDL_FreeSurface(this->buffer);
        this->buffer = NULL;
        this->width = 0;
        this->height = 0;
        return true;
    }
    return false;
}

bool TextHelper::AllocateBuffer(i32 width, i32 height)
{
    ReleaseBuffer();
    this->buffer = SDL_CreateRGBSurfaceWithFormat(0, width, height, 32, SDL_PIXELFORMAT_RGBA32);
    if (!this->buffer)
    {
        return false;
    }
    SDL_FillRect(this->buffer, NULL, 0);
    this->width = width;
    this->height = height;
    return true;
}

bool TextHelper::InvertAlpha(i32 x, i32 y, i32 spriteWidth, i32 fontHeight, i32 param5)
{
    i32 doubleArea = spriteWidth * fontHeight * 2;
    if (doubleArea == 0 || !this->buffer)
    {
        return false;
    }

    SDL_LockSurface(this->buffer);
    u8 *pixels = (u8 *)this->buffer->pixels;
    i32 pitch = this->buffer->pitch;

    for (i32 py = 0; py < fontHeight; py++)
    {
        for (i32 px = 0; px < spriteWidth; px++)
        {
            u8 *p = &pixels[(py + y) * pitch + (px + x) * 4];
            u8 r = p[0];
            u8 g = p[1];
            u8 b = p[2];
            u8 a = p[3];

            if (a > 0)
            {
                i32 i = (py * spriteWidth + px) * 2;

                if (!param5)
                {
                    if (r >= b)
                    {
                        r = r - (r * i * 2) / doubleArea / 3;
                        g = g - (g * i * 2) / doubleArea / 3;
                    }
                    else
                    {
                        b = b - (b * i) / doubleArea / 2;
                        g = g - (g * i) / doubleArea / 2;
                    }
                }
                else
                {
                    if (r >= b)
                    {
                        r = r - (r * i) / doubleArea / 4;
                        g = g - (g * i) / doubleArea / 4;
                    }
                    else
                    {
                        b = b - (b * i) / doubleArea / 4;
                        g = g - (g * i) / doubleArea / 4;
                    }
                }

                p[0] = r;
                p[1] = g;
                p[2] = b;
                p[3] = a;
            }
            else
            {
                p[0] = 0;
                p[1] = 0;
                p[2] = 0;
                p[3] = 0;
            }
        }
    }

    SDL_UnlockSurface(this->buffer);
    return true;
}

bool TextHelper::CopyTextToTexture(i32 yPos, i32 spriteWidth, i32 spriteHeight, i32 fontHeight,
                                   i32 fontWidth, GfxTextureHandle outTexture)
{
    SDL_Surface *outSurface =
        SDL_CreateRGBSurfaceWithFormat(0, spriteWidth, spriteHeight, 32, SDL_PIXELFORMAT_RGBA32);
    if (!outSurface)
    {
        return false;
    }
    SDL_FillRect(outSurface, NULL, 0);

    SDL_Rect srcRect;
    srcRect.x = 0;
    srcRect.y = 0;
    srcRect.w = spriteWidth * 2;
    srcRect.h = fontHeight * 2;
    if (srcRect.w > this->width)
    {
        srcRect.w = this->width;
    }
    if (srcRect.h > this->height)
    {
        srcRect.h = this->height;
    }

    SDL_Rect dstRect;
    dstRect.x = 0;
    dstRect.y = 0;
    dstRect.w = spriteWidth;
    dstRect.h = fontWidth;

    {
        PS2_SPAN("text stretch");
        SDL_SoftStretchLinear(this->buffer, &srcRect, outSurface, &dstRect);
    }

    {
        PS2_SPAN("text subimage");
        g_Supervisor.gfxDevice->BindTexture(outTexture);
        g_Supervisor.gfxDevice->SetTextureSubImage(0, yPos, outSurface->w, fontWidth,
                                                   outSurface->pixels);
    }
    SDL_FreeSurface(outSurface);
    return true;
}

ZunResult TextHelper::CreateTextBuffer()
{
    if (TTF_Init() < 0)
    {
        g_GameErrorContext.Log("TTF_Init fail : %s\n", TTF_GetError());
        return ZUN_ERROR;
    }

    g_Font = Ps2OpenFont(10);
    if (!g_Font)
    {
        g_GameErrorContext.Log("TTF_OpenFont fail : %s\n", TTF_GetError());
        return ZUN_ERROR;
    }
    TTF_SetFontStyle(g_Font, TTF_STYLE_BOLD);
    return ZUN_SUCCESS;
}

void TextHelper::ReleaseTextBuffer()
{
    TTF_CloseFont(g_Font);
    g_Font = nullptr;
    TTF_Quit();
}

void TextHelper::RenderTextToTextureBold(i32 xPos, i32 yPos, i32 spriteWidth, i32 spriteHeight,
                                         i32 fontHeight, i32 fontWidth, u32 textColor,
                                         u32 outlineType, char *string, GfxTextureHandle outTexture)
{
    i32 fontSize = fontHeight * 2 - 2;
    if (fontSize <= 0)
    {
        return;
    }
    PS2_TEXT_PUMP();

    if (!g_Font)
    {
        g_Font = Ps2OpenFont(10);
        if (!g_Font)
        {
            g_GameErrorContext.Fatal("TTF_OpenFont fail : %s\n", TTF_GetError());
            return;
        }
        TTF_SetFontStyle(g_Font, TTF_STYLE_BOLD);
    }

    {
        PS2_SPAN("ttf setsize");
        TTF_SetFontSize(g_Font, fontSize);
    }

    char *convStr = string;
    bool needsFree = false;
    {
        PS2_SPAN("text sjis");
    if (!IsUtf8(string))
    {
#ifdef __PS2__
        // The PS2 SDL2 build cannot convert SHIFT_JIS (see Ps2ShiftJis.hpp)
        char *tmp = Ps2SjisToUtf8(string);
#else
        char *tmp = SDL_iconv_string("UTF-8", "SHIFT_JIS", string, SDL_strlen(string) + 1);
#endif
        if (tmp)
        {
            convStr = tmp;
            needsFree = true;
        }
    }

    }

    SDL_Color white = {255, 255, 255, 255};
    SDL_Surface *textSurf;
    {
        PS2_SPAN("ttf render");
        textSurf = TTF_RenderUTF8_Blended(g_Font, convStr, white);
    }
    if (needsFree)
    {
        SDL_free(convStr);
    }
    PS2_TEXT_PUMP();
    if (!textSurf)
    {
        return;
    }

    i32 dWidth = spriteWidth * 2;
    i32 dHeight = fontHeight * 2 + 6;
    if (dWidth > 1024)
    {
        dWidth = 1024;
    }
    if (dHeight > 64)
    {
        dHeight = 64;
    }
    if (dWidth <= 0 || dHeight <= 0)
    {
        SDL_FreeSurface(textSurf);
        return;
    }

    TextHelper textHelper;
    {
        PS2_SPAN("text alloc");
        textHelper.AllocateBuffer(dWidth, dHeight);
    }

    SDL_SetSurfaceBlendMode(textSurf, SDL_BLENDMODE_BLEND);

    SDL_SetSurfaceColorMod(textSurf, 0, 0, 0);
    SDL_Rect dstRect;
    {
        PS2_SPAN("text blits");
        // textSurf has the colour modulation set before each blit (SDL_SetSurfaceColorMod); the fast path takes the
        // same modulation as arguments and falls back to SDL_BlitSurface for anything it does not handle exactly
        auto blit = [&](i32 x, i32 y, u8 mr, u8 mg, u8 mb) {
#ifdef PS2_FAST_TEXT_BLIT
            if (Ps2TextBlit(textSurf, textHelper.buffer, x, y, mr, mg, mb))
                return;
#endif
            SDL_SetSurfaceColorMod(textSurf, mr, mg, mb);
            dstRect = {x, y, textSurf->w, textSurf->h};
            SDL_BlitSurface(textSurf, NULL, textHelper.buffer, &dstRect);
        };
        if (outlineType != 0xffffffff)
        {
            i32 dx[4] = {4, 0, 2, 2};
            i32 dy[4] = {2, 2, 0, 4};
            for (i32 i = 0; i < 4; i++)
            {
                blit(xPos * 2 + dx[i], dy[i], 0, 0, 0);
            }
        }
        else
        {
            i32 dx[4] = {3, 1, 2, 2};
            i32 dy[4] = {2, 2, 1, 3};
            for (i32 i = 0; i < 4; i++)
            {
                blit(xPos * 2 + dx[i], dy[i], 0, 0, 0);
            }
        }

        blit(xPos * 2 + 2, 2, (textColor >> 16) & 0xFF, (textColor >> 8) & 0xFF, textColor & 0xFF);
    }

    SDL_FreeSurface(textSurf);

    {
        PS2_SPAN("text invert");
        textHelper.InvertAlpha(0, 0, spriteWidth << 1, fontHeight * 2 + 6,
                               (u32)(outlineType == 0xffffffff));
    }
    {
        PS2_SPAN("text upload");
        textHelper.CopyTextToTexture(yPos, spriteWidth, spriteHeight, fontHeight, fontWidth,
                                     outTexture);
    }
}

i32 TextHelper::GetLogicalStringWidth(const char *str)
{
    if (!IsUtf8(str))
    {
        return strlen(str);
    }

    i32 width = 0;
    while (*str)
    {
        if ((*str & 0x80) == 0)
        {
            width += 1;
            str += 1;
        }
        else if ((*str & 0xE0) == 0xC0)
        {
            width += 2;
            str += 2;
        }
        else if ((*str & 0xF0) == 0xE0)
        {
            width += 2;
            str += 3;
        }
        else if ((*str & 0xF8) == 0xF0)
        {
            width += 2;
            str += 4;
        }
        else
        {
            str++;
        }
    }
    return width;
}
