#pragma once

// SDL_RWops over a file with a block cache (PS2).
//
// Measured on console: one string of the font renderer took up to 1257 ms (72 ms in the emulator) and opening the music
// room 13.7 s. FreeType reads the font file (msgothic.ttc, several MB) with many small reads spread over the file (the
// character map, the glyph index, the glyph outlines), and every one that is not in the 1 KB stdio buffer is a
// synchronous access to the disk or USB drive. Here the file is read in blocks and the last blocks are kept, so the
// tables FreeType goes back to for every glyph stay in memory. Reads return the same bytes as the file.
// TH07_PS2_NO_FONT_CACHE removes it. Host test: tools/cachedrw_test.cpp.

#include <SDL2/SDL_rwops.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef PS2_RW_NOW_US
#define PS2_RW_NOW_US() 0u
#endif

extern uint32_t g_Ps2FontHits, g_Ps2FontMisses, g_Ps2FontMissUs, g_Ps2FontMaxUs;

struct Ps2CachedRWCtx
{
    FILE *f;
    int64_t pos, fsize;
    uint32_t bs;
    int nb;
    uint8_t *mem;
    int64_t *tag;     // block number held by each slot, -1 = empty
    uint32_t *len;    // valid bytes in each slot (the last block of the file is short)
    uint32_t *stamp;  // last use, for the least recently used slot
    uint32_t clock;
};

static inline Sint64 Ps2CachedRWSize(SDL_RWops *rw) { return ((Ps2CachedRWCtx *)rw->hidden.unknown.data1)->fsize; }

static inline Sint64 Ps2CachedRWSeek(SDL_RWops *rw, Sint64 off, int whence)
{
    Ps2CachedRWCtx *c = (Ps2CachedRWCtx *)rw->hidden.unknown.data1;
    int64_t np = whence == RW_SEEK_SET ? off : whence == RW_SEEK_CUR ? c->pos + off : c->fsize + off;
    if (np < 0)
        return -1;
    c->pos = np;
    return np;
}

static inline size_t Ps2CachedRWRead(SDL_RWops *rw, void *ptr, size_t size, size_t maxnum)
{
    Ps2CachedRWCtx *c = (Ps2CachedRWCtx *)rw->hidden.unknown.data1;
    if (size == 0 || maxnum == 0)
        return 0;
    int64_t want = (int64_t)(size * maxnum);
    if (c->pos >= c->fsize)
        return 0;
    if (want > c->fsize - c->pos)
        want = c->fsize - c->pos;
    want -= want % (int64_t)size; // whole items only, like fread
    uint8_t *out = (uint8_t *)ptr;
    int64_t done = 0;
    while (done < want)
    {
        const int64_t blk = c->pos / c->bs;
        int slot = -1;
        for (int i = 0; i < c->nb; i++)
            if (c->tag[i] == blk)
            {
                slot = i;
                break;
            }
        if (slot < 0)
        {
            slot = 0;
            for (int i = 1; i < c->nb; i++)
                if (c->tag[i] < 0 || (c->tag[slot] >= 0 && c->stamp[i] < c->stamp[slot]))
                    slot = i;
            const uint32_t t0 = PS2_RW_NOW_US();
            fseek(c->f, (long)(blk * c->bs), SEEK_SET);
            const size_t n = fread(c->mem + (size_t)slot * c->bs, 1, c->bs, c->f);
            const uint32_t us = PS2_RW_NOW_US() - t0;
            g_Ps2FontMisses++;
            g_Ps2FontMissUs += us;
            if (us > g_Ps2FontMaxUs)
                g_Ps2FontMaxUs = us;
            c->tag[slot] = n ? blk : -1;
            c->len[slot] = (uint32_t)n;
            if (n == 0)
                break;
        }
        else
            g_Ps2FontHits++;
        c->stamp[slot] = ++c->clock;
        const uint32_t inBlk = (uint32_t)(c->pos - blk * c->bs);
        if (inBlk >= c->len[slot])
            break;
        int64_t take = c->len[slot] - inBlk;
        if (take > want - done)
            take = want - done;
        memcpy(out + done, c->mem + (size_t)slot * c->bs + inBlk, (size_t)take);
        done += take;
        c->pos += take;
    }
    return (size_t)(done / (int64_t)size);
}

static inline size_t Ps2CachedRWWrite(SDL_RWops *, const void *, size_t, size_t) { return 0; }

static inline int Ps2CachedRWClose(SDL_RWops *rw)
{
    if (rw)
    {
        Ps2CachedRWCtx *c = (Ps2CachedRWCtx *)rw->hidden.unknown.data1;
        if (c)
        {
            if (c->f)
                fclose(c->f);
            free(c->mem);
            free(c->tag);
            free(c->len);
            free(c->stamp);
            free(c);
        }
        SDL_FreeRW(rw);
    }
    return 0;
}

// NULL if the file cannot be opened or memory is short: the caller then opens the file the usual way
static inline SDL_RWops *Ps2CachedRWFromFile(const char *path, uint32_t blockSize, int blocks)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    Ps2CachedRWCtx *c = (Ps2CachedRWCtx *)calloc(1, sizeof(*c));
    SDL_RWops *rw = SDL_AllocRW();
    if (!c || !rw)
    {
        free(c);
        if (rw)
            SDL_FreeRW(rw);
        fclose(f);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    c->fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    c->f = f;
    c->bs = blockSize;
    c->nb = blocks;
    c->mem = (uint8_t *)malloc((size_t)blockSize * blocks);
    c->tag = (int64_t *)malloc(sizeof(int64_t) * blocks);
    c->len = (uint32_t *)calloc(blocks, sizeof(uint32_t));
    c->stamp = (uint32_t *)calloc(blocks, sizeof(uint32_t));
    if (!c->mem || !c->tag || !c->len || !c->stamp || c->fsize <= 0)
    {
        rw->hidden.unknown.data1 = c;
        Ps2CachedRWClose(rw); // frees everything, closes the file
        return NULL;
    }
    for (int i = 0; i < blocks; i++)
        c->tag[i] = -1;
    rw->size = Ps2CachedRWSize;
    rw->seek = Ps2CachedRWSeek;
    rw->read = Ps2CachedRWRead;
    rw->write = Ps2CachedRWWrite;
    rw->close = Ps2CachedRWClose;
    rw->type = SDL_RWOPS_UNKNOWN;
    rw->hidden.unknown.data1 = c;
    return rw;
}
