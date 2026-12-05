// Host test of src/Ps2CachedRW.hpp: any sequence of seeks and reads must return the bytes a plain file would.
// g++ -O1 -fsanitize=address,undefined -I src -I <SDL2 include> tools/cachedrw_test.cpp libSDL2.a -lm -ldl -lpthread
#include <SDL2/SDL.h>
#include <vector>
#include "Ps2CachedRW.hpp"
uint32_t g_Ps2FontHits, g_Ps2FontMisses, g_Ps2FontMissUs, g_Ps2FontMaxUs;
static uint32_t rs = 5;
static uint32_t rnd() { rs = rs * 1664525u + 1013904223u; return rs >> 8; }
int main(int argc, char **argv)
{
    const bool neg = argc > 1;
    const size_t fsz = 300000 + 77; // not a multiple of the block size
    std::vector<uint8_t> ref(fsz);
    for (auto &b : ref) b = rnd();
    FILE *tf = fopen("/tmp/cachedrw_test.bin", "wb"); fwrite(ref.data(), 1, fsz, tf); fclose(tf);
    SDL_RWops *rw = Ps2CachedRWFromFile("/tmp/cachedrw_test.bin", 4096, 6); // few slots: forces evictions
    if (!rw) { printf("open failed\n"); return 2; }
    long bad = 0, ops = 0; int64_t pos = 0;
    if (SDL_RWsize(rw) != (Sint64)fsz) bad++;
    std::vector<uint8_t> buf(20000);
    for (int i = 0; i < 20000; i++)
    {
        int k = rnd() % 4;
        if (k == 0) { int64_t o = rnd() % (fsz + 100); if (SDL_RWseek(rw, o, RW_SEEK_SET) != o) bad++; pos = o; }
        else if (k == 1) { int64_t o = (int64_t)(rnd() % 2000) - 1000; int64_t np = pos + o; if (np >= 0) { if (SDL_RWseek(rw, o, RW_SEEK_CUR) != np) bad++; pos = np; } }
        else if (k == 2) { int64_t o = -(int64_t)(rnd() % 5000); if ((int64_t)fsz + o >= 0) { if (SDL_RWseek(rw, o, RW_SEEK_END) != (int64_t)fsz + o) bad++; pos = fsz + o; } }
        else
        {
            size_t sz = 1 + rnd() % 8, num = 1 + rnd() % 2500 / sz;
            size_t got = SDL_RWread(rw, buf.data(), sz, num);
            int64_t avail = pos >= (int64_t)fsz ? 0 : (int64_t)fsz - pos;
            size_t expect = (size_t)(std::min<int64_t>(avail, (int64_t)(sz * num)) / (int64_t)sz);
            if (got != expect) bad++;
            else if (got && memcmp(buf.data(), ref.data() + pos, got * sz) != 0) bad++;
            if (neg && i == 5000 && got) buf[0] ^= 1, bad += memcmp(buf.data(), ref.data() + pos, got * sz) != 0;
            pos += got * sz;
        }
        ops++;
    }
    SDL_RWclose(rw);
    printf("%s: %ld ops, %ld mismatches, hits %u misses %u\n", neg ? "NEGATIVE CONTROL" : "test", ops, bad, g_Ps2FontHits, g_Ps2FontMisses);
    return bad ? 1 : 0;
}
