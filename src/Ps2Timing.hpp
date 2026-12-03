#pragma once

// Diagnostic timers for the PS2 build (shown on the R3 panel in Supervisor.cpp).
// They only measure: they never change what the game does. On other platforms the macros expand to nothing.

#ifdef __PS2__
#include <SDL2/SDL_timer.h>

#include "inttypes.hpp"

enum Ps2TimerSlot
{
    PS2_T_RENDER,       // GameWindow::Render, the whole frame body
    PS2_T_AUDIO,        // ps2audio_pump (audio mixing)
    PS2_T_SNDQUEUE,     // SoundPlayer::ProcessQueues
    PS2_T_ANM_FLUSH,    // AnmManager::Flush (both calls)
    PS2_T_PRESENT,      // Present(), which includes the GS swap
    PS2_T_PAD,          // Ps2Pad::GetButtons (pad read over SIF RPC)
    PS2_T_CALC_CHAIN,   // all update callbacks (Chain::RunCalcChain)
    PS2_T_DRAW_CHAIN,   // all draw callbacks (Chain::RunDrawChain)
    PS2_T_BULLET_UPD,   // BulletManager::OnUpdate
    PS2_T_BULLET_DRAW,  // BulletManager::OnDraw
    PS2_T_ENEMY_UPD,    // EnemyManager::OnUpdate
    PS2_T_ENEMY_DRAW,   // EnemyManager::OnDraw1 and OnDraw2
    PS2_T_EFFECT_UPD,   // EffectManager::OnUpdate
    PS2_T_EFFECT_DRAW,  // EffectManager::OnDraw
    PS2_T_COUNT
};

// Summed ticks since the last panel refresh (Supervisor.cpp resets them).
extern u64 g_Ps2TimerTicks[PS2_T_COUNT];

struct Ps2ScopeTimer
{
    Ps2TimerSlot slot;
    u64 start;
    explicit Ps2ScopeTimer(Ps2TimerSlot s) : slot(s), start(SDL_GetPerformanceCounter()) {}
    ~Ps2ScopeTimer() { g_Ps2TimerTicks[slot] += SDL_GetPerformanceCounter() - start; }
};

#define PS2_TIME(slot) Ps2ScopeTimer ps2ScopeTimer_(slot)

// TH07_PS2_AUDIO_PROFILE (measurement builds): the parts of ps2audio_pump, in bus clock ticks. The SDL counter used
// above counts whole milliseconds, too coarse for the parts of one audio chunk.
#ifdef TH07_PS2_AUDIO_PROFILE
#include <timer.h>
enum Ps2AudPart
{
    PS2_AUD_ASK,  // audsrv_available (RPC to the IOP)
    PS2_AUD_SEND, // audsrv_play_audio (copy to the IOP)
    PS2_AUD_BGM,  // reading the streamed music
    PS2_AUD_SFX,  // reading and upsampling the effects
    PS2_AUD_MIX,  // MixFrames as a whole (includes the two reads)
    PS2_AUD_COUNT
};
extern u64 g_Ps2AudTicks[PS2_AUD_COUNT];
struct Ps2AudTimer
{
    Ps2AudPart part;
    u64 start;
    explicit Ps2AudTimer(Ps2AudPart p) : part(p), start(GetTimerSystemTime()) {}
    ~Ps2AudTimer() { g_Ps2AudTicks[part] += GetTimerSystemTime() - start; }
};
#define PS2_AUD_TIME(part) Ps2AudTimer ps2AudTimer_(part)

// Where a scene change spends its time (measured on console: one Supervisor::OnUpdate call of 3.6 s). Totals since the
// panel was switched on, in bus clock ticks.
enum Ps2LoadPart
{
    PS2_LOAD_FILE, // opening, seeking and reading the compressed entry from th07.dat
    PS2_LOAD_LZSS, // LZSS decompression
    PS2_LOAD_JPG,  // IMG_Load_RW (JPG decode)
    PS2_LOAD_CONV, // SDL_ConvertSurfaceFormat of the decoded JPG
    PS2_LOAD_ANM,  // AnmManager::LoadAnm (sprites, texture creation and upload)
    PS2_LOAD_COUNT
};
extern u64 g_Ps2LoadTicks[PS2_LOAD_COUNT];
struct Ps2LoadTimer
{
    Ps2LoadPart part;
    u64 start;
    explicit Ps2LoadTimer(Ps2LoadPart p) : part(p), start(GetTimerSystemTime()) {}
    ~Ps2LoadTimer() { g_Ps2LoadTicks[part] += GetTimerSystemTime() - start; }
};
#define PS2_LOAD_TIME(part) Ps2LoadTimer ps2LoadTimer_##part(part)

// The three longest named spans (one per name, the longest call of each) since the panel was switched on. Used to
// find which step of a scene change blocks the main thread. Bus clock ticks. Spans nest, so a span can contain others.
struct Ps2SpanStat
{
    const char *name;
    u64 ticks;
};
extern Ps2SpanStat g_Ps2Spans[3];
inline void Ps2SpanRecord(const char *name, u64 ticks)
{
    int weakest = 0;
    for (int i = 0; i < 3; i++)
    {
        if (g_Ps2Spans[i].name == name)
        {
            if (ticks > g_Ps2Spans[i].ticks)
                g_Ps2Spans[i].ticks = ticks;
            return;
        }
        if (g_Ps2Spans[i].ticks < g_Ps2Spans[weakest].ticks)
            weakest = i;
    }
    if (ticks > g_Ps2Spans[weakest].ticks)
    {
        g_Ps2Spans[weakest].name = name;
        g_Ps2Spans[weakest].ticks = ticks;
    }
}
struct Ps2SpanTimer
{
    const char *name;
    u64 start;
    explicit Ps2SpanTimer(const char *n) : name(n), start(GetTimerSystemTime()) {}
    ~Ps2SpanTimer() { Ps2SpanRecord(name, GetTimerSystemTime() - start); }
};
#define PS2_SPAN_CAT2(a, b) a##b
#define PS2_SPAN_CAT(a, b) PS2_SPAN_CAT2(a, b)
#define PS2_SPAN(n) Ps2SpanTimer PS2_SPAN_CAT(ps2SpanTimer_, __LINE__)(n)
#else
#define PS2_AUD_TIME(part)
#define PS2_LOAD_TIME(part)
#define PS2_SPAN(n)
#endif

// Per-callback table for the chains: which callback function took how much time, summed since the last refresh.
#define PS2_CB_SLOTS 48
struct Ps2CbStat
{
    void *fn;
    u64 ticks;
};
extern Ps2CbStat g_Ps2CalcStats[PS2_CB_SLOTS];
extern Ps2CbStat g_Ps2DrawStats[PS2_CB_SLOTS];

inline void Ps2CbRecord(Ps2CbStat *table, void *fn, u64 ticks)
{
    for (int i = 0; i < PS2_CB_SLOTS; i++)
    {
        if (table[i].fn == fn || table[i].fn == nullptr)
        {
            table[i].fn = fn;
            table[i].ticks += ticks;
            return;
        }
    }
}

// The longest single call of a chain callback since the panel was switched on ([0] calc, [1] draw). The per-frame
// averages above hide one-off stalls such as a scene change that loads files; this shows which callback it was.
struct Ps2Stall
{
    void *fn;
    u64 ticks;
};
extern Ps2Stall g_Ps2Stall[2];

typedef u32 (*Ps2ChainFn)(void *);
inline u32 Ps2TimedChainCall(Ps2ChainFn cb, void *arg, Ps2CbStat *table)
{
    const u64 start = SDL_GetPerformanceCounter();
    const u32 result = cb(arg);
    const u64 ticks = SDL_GetPerformanceCounter() - start;
    Ps2CbRecord(table, (void *)cb, ticks);
    Ps2Stall &st = g_Ps2Stall[table == g_Ps2DrawStats ? 1 : 0];
    if (ticks > st.ticks)
    {
        st.fn = (void *)cb;
        st.ticks = ticks;
    }
    return result;
}
// The chain runners set which table their callbacks are recorded in, then call every callback through CHAIN_CALL.
extern Ps2CbStat *g_Ps2ActiveCbTable;
// Restores the previous table when the runner returns. Chains can run inside other chains, so this must nest.
struct Ps2CbTableScope
{
    Ps2CbStat *saved;
    explicit Ps2CbTableScope(Ps2CbStat *t) : saved(g_Ps2ActiveCbTable) { g_Ps2ActiveCbTable = t; }
    ~Ps2CbTableScope() { g_Ps2ActiveCbTable = saved; }
};
#define PS2_CB_TABLE_SCOPE(t) Ps2CbTableScope ps2CbTableScope_(t)
#define CHAIN_CALL(cb, arg) Ps2TimedChainCall((Ps2ChainFn)(cb), (arg), g_Ps2ActiveCbTable)
#else
#define PS2_TIME(slot)
#define PS2_AUD_TIME(part)
#define PS2_LOAD_TIME(part)
#define PS2_SPAN(n)
#define PS2_CB_TABLE_SCOPE(t)
#define CHAIN_CALL(cb, arg) (cb)(arg)
#endif
