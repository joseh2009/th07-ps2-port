// Host test of src/Ps2BgmStream.hpp: the stream a consumer reads must equal the bytes the old synchronous code read
// (intro + loop segment repeated), also across seeks, with a slow reader, a slow consumer and odd read sizes.
// g++ -O1 -fsanitize=address,undefined -I src tools/bgmstream_test.cpp -lpthread
#include <cstdio>
#include <vector>
#include "Ps2BgmStream.hpp"
static uint32_t rs = 99;
static uint32_t rnd() { rs = rs * 1664525u + 1013904223u; return rs >> 8; }

// the reference: what ThBgmDataSource_read did, on an in-memory copy of the file
struct Ref
{
    const std::vector<uint8_t> &f;
    uint32_t base, total, intro, off, segRem;
    Ref(const std::vector<uint8_t> &file, uint32_t b, uint32_t t, uint32_t i) : f(file), base(b), total(t), intro(i), off(0), segRem(t) {}
    void seek(uint32_t o, uint32_t sr) { off = o; segRem = sr; }
    uint32_t read(uint8_t *dst, uint32_t n)
    {
        uint32_t got = 0;
        while (got < n)
        {
            if (segRem == 0) { off = intro; segRem = total - intro; }
            uint32_t k = n - got; if (k > segRem) k = segRem;
            for (uint32_t i = 0; i < k; i++) dst[got + i] = f[base + off + i];
            off += k; got += k; segRem -= k;
        }
        return got;
    }
};
int main(int argc, char **argv)
{
    const bool neg = argc > 1;
    const uint32_t base = 1000, total = 150000, intro = 40000;
    std::vector<uint8_t> file(base + total + 5000);
    for (auto &b : file) b = rnd();
    FILE *tf = tmpfile(); fwrite(file.data(), 1, file.size(), tf); fflush(tf);
    Ps2BgmStream st; Ref ref(file, base, total, intro);
    Ps2BgmStreamStart(&st, tf, base, total, base + intro, total - intro, 4096, 4);
    long bad = 0, bytes = 0, ops = 0;
    std::vector<uint8_t> a(20000), b(20000);
    for (int i = 0; i < 4000; i++)
    {
        if (rnd() % 50 == 0)
        {   // seek like ThBgmDataSource_seek: inside the first pass, or into the loop
            uint32_t t = rnd() % (total + 100000);
            uint32_t off, sr;
            if (t < total) { off = t; sr = total - t; }
            else { uint32_t loopLen = total - intro; off = intro + ((t - total) % loopLen); sr = total - off; }
            Ps2BgmStreamSeek(&st, base + off, sr); ref.seek(off, sr);
        }
        uint32_t n = 1 + rnd() % ((rnd() % 4 == 0) ? 20000 : 2048);
        if (rnd() % 20 == 0) usleep(3000); // slow consumer: the reader fills the ring and waits
        // the read no longer waits: poll like the audio thread does on its next callback (silence is not consumed)
        uint32_t g = 0;
        for (int tries = 0; g < n && tries < 20000; tries++)
        {
            g += Ps2BgmStreamRead(&st, (uint8_t *)a.data() + g, n - g);
            if (g < n) { if (st.eof) break; usleep(200); }
        }
        ref.read(b.data(), n);
        if (neg && i == 1000) a[0] ^= 1;
        if (g != n || memcmp(a.data(), b.data(), n) != 0) bad++;
        bytes += n; ops++;
    }
    Ps2BgmStreamStop(&st);
    printf("%s: %ld reads, %ld bytes, %ld mismatches, reader reads %u, consumer waits %u\n", neg ? "NEGATIVE CONTROL" : "test", ops, bytes, bad, st.reads, st.waits);
    return bad ? 1 : 0;
}
