#pragma once

// Read-ahead of the streamed BGM on its own thread (PS2).
//
// Measured on console (not in the emulator): the music costs 19 ms per frame ("bgm" on the R3 panel) while mixing and
// sending cost 1.5 ms each, because every refill of the stdio buffer is a synchronous read from the disk or USB drive
// of about 50 ms for 32 KB, and the main thread waits for it. Here a thread reads the file ahead into a ring buffer
// while the main thread keeps running; the main thread only copies from the ring. The reader produces exactly the
// byte stream the old code read: the intro and the loop segment, then the loop segment again and again, and a seek
// (the game seeks a source) flushes the ring and restarts the stream at the new place. If the ring runs dry, the
// reader is too slow: the main thread waits for data (so the music is never cut short), which is what the old code
// did on every read.
//
// One reader and one consumer: head is written only by the reader and tail only by the consumer (except a seek,
// which is requested by the consumer and carried out by the reader while the consumer waits). TH07_PS2_NO_BGM_THREAD
// removes it. Host test: tools/bgmstream_test.cpp.

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef PS2_BGM_READER_INIT
#define PS2_BGM_READER_INIT() ((void)0)
#endif
#ifndef PS2_BGM_THREAD_PRIO
#define PS2_BGM_THREAD_PRIO() 0
#endif
#ifndef PS2_BGM_NOW_US
#define PS2_BGM_NOW_US() 0u
#endif

struct Ps2BgmStream
{
    FILE *file;
    uint8_t *ring;
    uint32_t ringSize; // a multiple of block
    uint32_t block;    // bytes per file read
    volatile uint32_t head;  // bytes produced (reader)
    volatile uint32_t tail;  // bytes consumed (consumer)
    volatile int quit;
    volatile int rdState;      // diagnostics: 1 init, 2 idle/sleeping, 3 in fread, 4 seeking
    volatile uint32_t rdLoops; // loops of the reader thread
    int rdPrio;                // priority the reader really has
    uint32_t startUs, firstUs; // diagnostics: when the stream was started / how long until the first block arrived
    volatile int eof;        // the file ended or failed: no more data will come
    volatile int seekReq;
    uint32_t seekAbs;        // file offset for the seek request
    uint32_t seekSegRem;     // bytes left in that segment
    uint32_t loopAbs;        // file offset of the loop segment
    uint32_t loopLen;        // its length
    uint32_t segRem;         // reader: bytes left in the current segment
    pthread_t thread;
    bool started;
    // statistics for the R3 panel (reader: reads, maxUs; consumer: waits)
    volatile uint32_t reads, maxUs, totalUs, waits;
};

inline void Ps2BgmBarrier() { __sync_synchronize(); }

inline void *Ps2BgmReaderMain(void *arg)
{
    Ps2BgmStream *s = (Ps2BgmStream *)arg;
    s->rdState = 1;
    PS2_BGM_READER_INIT();
    s->rdPrio = PS2_BGM_THREAD_PRIO();
    while (!s->quit)
    {
        s->rdLoops++;
        if (s->seekReq)
        {
            fseek(s->file, (long)s->seekAbs, SEEK_SET);
            s->segRem = s->seekSegRem;
            s->eof = 0;
            s->head = s->tail; // nothing buffered any more
            Ps2BgmBarrier();
            s->seekReq = 0;
            continue;
        }
        if (s->eof || s->ringSize - (s->head - s->tail) < s->block)
        {
            s->rdState = 2;
            usleep(2000);
            continue;
        }
        s->rdState = 3;
        if (s->segRem == 0)
        {
            fseek(s->file, (long)s->loopAbs, SEEK_SET);
            s->segRem = s->loopLen;
        }
        uint32_t n = s->block;
        if (n > s->segRem)
            n = s->segRem;
        const uint32_t pos = s->head % s->ringSize;
        if (n > s->ringSize - pos)
            n = s->ringSize - pos;
        const uint32_t t0 = PS2_BGM_NOW_US();
        const size_t got = fread(s->ring + pos, 1, n, s->file);
        const uint32_t us = PS2_BGM_NOW_US() - t0;
        s->rdState = 2;
        s->reads++;
        s->totalUs += us;
        if (us > s->maxUs)
            s->maxUs = us;
        if (got == 0)
        {
            s->eof = 1; // the old code ended the sound here too
            continue;
        }
        if (s->firstUs == 0)
            s->firstUs = PS2_BGM_NOW_US() - s->startUs + 1;
        Ps2BgmBarrier(); // the bytes are in the ring before head moves
        s->head += (uint32_t)got;
        s->segRem -= (uint32_t)got;
    }
    return NULL;
}

// `file` is positioned by the caller; the reader owns it from here on. firstAbs/firstLen: where the stream starts and
// how many bytes are left in that segment; loopAbs/loopLen: the segment repeated after it.
inline bool Ps2BgmStreamStart(Ps2BgmStream *s, FILE *file, uint32_t firstAbs, uint32_t firstLen, uint32_t loopAbs,
                              uint32_t loopLen, uint32_t block, uint32_t blocks)
{
    memset(s, 0, sizeof(*s));
    s->file = file;
    s->block = block;
    s->ringSize = block * blocks;
    s->ring = (uint8_t *)malloc(s->ringSize);
    if (!s->ring)
        return false;
    s->loopAbs = loopAbs;
    s->loopLen = loopLen;
    s->segRem = firstLen;
    s->startUs = PS2_BGM_NOW_US();
    fseek(file, (long)firstAbs, SEEK_SET);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 32 * 1024);
    if (pthread_create(&s->thread, &attr, Ps2BgmReaderMain, s) != 0)
    {
        pthread_attr_destroy(&attr);
        free(s->ring);
        s->ring = NULL;
        return false;
    }
    pthread_attr_destroy(&attr);
    // A new thread starts at the default (low) priority and only gets the CPU when the main thread waits for something; on
    // console that was up to 22 s into a stage (R3 panel: rp 0 st 0 lp 0, then 1st 22399 ms). Sleep here until the thread has
    // run and raised its own priority (PS2_BGM_READER_INIT), so it is above the main thread from the start.
    for (int i = 0; i < 200 && s->rdState == 0; i++)
        usleep(1000);
    s->started = true;
    return true;
}

// Copies up to n bytes of the stream and NEVER waits: the audio thread must not block on the disk. Returns fewer than n when the
// ring is empty; s->eof tells whether that is the real end of the data or only the reader being late (the caller then fills
// silence without advancing the stream).
inline uint32_t Ps2BgmStreamRead(Ps2BgmStream *s, void *dst, uint32_t n)
{
    uint8_t *out = (uint8_t *)dst;
    uint32_t total = 0;
    while (total < n)
    {
        const uint32_t avail = s->head - s->tail;
        if (avail == 0)
            break;
        Ps2BgmBarrier();
        const uint32_t pos = s->tail % s->ringSize;
        uint32_t take = n - total;
        if (take > avail)
            take = avail;
        if (take > s->ringSize - pos)
            take = s->ringSize - pos;
        memcpy(out + total, s->ring + pos, take);
        Ps2BgmBarrier();
        s->tail += take;
        total += take;
    }
    if (total < n && !s->eof)
        s->waits++;
    return total;
}

// Restart the stream at file offset abs with segRem bytes left in that segment. Returns when the reader has done it.
inline void Ps2BgmStreamSeek(Ps2BgmStream *s, uint32_t abs, uint32_t segRem)
{
    s->seekAbs = abs;
    s->seekSegRem = segRem;
    Ps2BgmBarrier();
    s->seekReq = 1;
    for (int i = 0; s->seekReq && i < 4000; i++)
        usleep(1000);
}

inline void Ps2BgmStreamStop(Ps2BgmStream *s)
{
    if (s->started)
    {
        s->quit = 1;
        pthread_join(s->thread, NULL);
        s->started = false;
    }
    free(s->ring);
    s->ring = NULL;
}
