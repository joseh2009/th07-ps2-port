#include "Supervisor.hpp"

#include <SDL2/SDL.h>
#include <SDL2/SDL_gamecontroller.h>
#include <SDL2/SDL_timer.h>
#include <chrono>
#include <cstdio>

#include "AnmIdx.hpp"
#include "AnmManager.hpp"
#include "AsciiManager.hpp"
#include "Chain.hpp"
#include "Controller.hpp"
#include "Ending.hpp"
#include "FileSystem.hpp"
#include "GameErrorContext.hpp"
#include "GameManager.hpp"
#include "MainMenu.hpp"
#include "MidiOutput.hpp"
#include "MusicRoom.hpp"
#include "ResultScreen.hpp"
#include "Rng.hpp"
#include "SoundPlayer.hpp"
#include "TextHelper.hpp"
#include "ZunResult.hpp"
#include "dxutil.hpp"
#include "graphics/ZunGraphics.hpp"
#include "pbg4/Pbg4Archive.hpp"
#ifdef __PS2__
#include "Ps2PadMap.hpp"
#endif

#if defined(__PS2__) && !defined(TH07_PS2_FIXED_PAD)
// PS2 defaults, in the pad input indices of Ps2PadMap.hpp: Cross shoots, Circle bombs, L1 focus, Select menu, R1 skip
ControllerMapping g_ControllerMapping = {0, 1, 16, 21, -1, -1, -1, -1, 19};
#else
ControllerMapping g_ControllerMapping = {0, 1, 2, 4, -1, -1, -1, -1, 3};
#endif

u16 g_CurFrameRawInput;
u16 g_CurFrameGameInput;
u16 g_LastFrameRawInput;
u16 g_LastFrameGameInput;
u16 g_IsEighthFrameOfHeldInput;
u16 g_NumOfFramesInputsWereHeld;
Supervisor g_Supervisor;
u32 g_FpsUpdateCounter;
char g_ReplayFpsBuffer[256];
#ifdef __PS2__
#include <malloc.h>
#include <stdint.h>
#include "Ps2Timing.hpp"

#ifdef TH07_PS2_TECHDEMO
#include <cstring>
extern const char *g_DemoReplayPaths[3];
// Demo build: starts the next built-in demo replay the same way the title menu does (same file, same settings).
// Returns false if the file cannot be read, and the caller then starts Stage 1 directly.
static bool Ps2StartDemoReplay()
{
    g_GameManager.demoIdx++;
    g_GameManager.demoIdx %= 3;
    strcpy(g_GameManager.replayFilename, g_DemoReplayPaths[g_GameManager.demoIdx]);
    ReplayFile *replay = (ReplayFile *)FileSystem::OpenFile(g_GameManager.replayFilename, 0);
    replay = ReplayManager::ValidateReplayData(replay, g_LastFileSize);
    if (!replay)
    {
        return false;
    }
    g_GameManager.SetIsReplay(TRUE);
    g_GameManager.demo = 1;
    g_GameManager.demoFrames = 0;
    g_GameManager.difficulty = replay->data.difficulty;
    g_GameManager.character = replay->data.shotType / 2;
    g_GameManager.shotType = replay->data.shotType % 2;
    g_GameManager.shotTypeAndCharacter = replay->data.shotType;
    i32 i = 0;
    while (!replay->stageReplayData[i])
    {
        i++;
    }
    g_GameManager.currentStage = i;
    ReplayManager::FreeReplay(replay);
    g_GameManager.replayStage = 0;
    return true;
}
#endif
extern u64 g_Ps2GsMsTotal;
extern u32 g_Ps2GsFrames;
extern size_t g_Ps2TexBytes;   // PS2GS.cpp
extern unsigned g_Ps2TexCount; // PS2GS.cpp
extern u32 g_Ps2BindsLastFrame, g_Ps2UploadLastFrame; // PS2GS.cpp: texture binds and texel bytes written last frame
extern size_t g_Ps2AudioBytes; // ps2audio.cpp
// Diagnostic panel, toggled with R3 (right stick press). Values are refreshed at each fps update.
#ifdef TH07_PS2_TECHDEMO
static bool g_Ps2DiagOn = true; // demo build: panel on from the start
#else
static bool g_Ps2DiagOn = false;
#endif
static int g_Ps2DiagPage = 0; // 0 = panel off; R3 steps through the pages and back to off
#ifdef TH07_PS2_TECHDEMO
static int g_Ps2DiagPageInit = (g_Ps2DiagPage = 1);
#endif
#ifdef TH07_PS2_AUDIO_PROFILE
#define PS2_DIAG_PAGES 3
#else
#define PS2_DIAG_PAGES 1
#endif
static char s_StatusBuffer[96]; // start-up status line, shown inside the panel (and alone when something failed)
static f32 g_Ps2DiagFps = 0.0f;
static u32 g_Ps2DiagStamp = 0; // bumped at each fps update: tells the panel that its values changed
static f64 g_Ps2DiagGsMs = 0.0;
static f64 g_Ps2DiagMs[PS2_T_COUNT]; // average ms per frame for each timer slot (Ps2Timing.hpp)
u64 g_Ps2TimerTicks[PS2_T_COUNT];
#ifdef TH07_PS2_AUDIO_PROFILE
static f64 g_Ps2DiagAud[PS2_AUD_COUNT]; // ms per frame
extern u32 g_Ps2AudUnder, g_Ps2AudGapMaxMs, g_Ps2AudBgmMaxUs; // ps2audio.cpp
extern int g_Ps2AudMainPrio, g_Ps2AudPrio;
extern int g_Ps2AudQMin;
void Ps2AudioStatsReset();
void Ps2BgmStats(u32 *reads, u32 *maxUs, u32 *totalUs, u32 *waits);
extern uint32_t g_Ps2FontHits, g_Ps2FontMisses, g_Ps2FontMissUs, g_Ps2FontMaxUs;
void Ps2BgmStatsReset();
u32 Ps2BgmFirstMs();
void Ps2BgmDiag(int *prio, int *state, u32 *loops);
u32 Ps2BgmQueuedKB();
#endif
// The most expensive chain callbacks of the last interval, in ms per frame, for the panel.
struct Ps2DiagTop
{
    void *fn;
    f64 ms;
};
Ps2Stall g_Ps2Stall[2];
#ifdef TH07_PS2_AUDIO_PROFILE
u64 g_Ps2LoadTicks[PS2_LOAD_COUNT];
Ps2SpanStat g_Ps2Spans[8];
#endif
static Ps2DiagTop g_Ps2DiagCalcTop[6];
static Ps2DiagTop g_Ps2DiagDrawTop[6];

// Copies the n most expensive callbacks of table into out (ms per frame, scale = ms per tick / frames), then clears table.
static void Ps2TakeTopCallbacks(Ps2CbStat *table, f64 scale, Ps2DiagTop *out, int n)
{
    for (int k = 0; k < n; k++)
    {
        int best = -1;
        for (int i = 0; i < PS2_CB_SLOTS; i++)
        {
            if (table[i].fn && table[i].ticks && (best < 0 || table[i].ticks > table[best].ticks))
            {
                best = i;
            }
        }
        if (best < 0)
        {
            out[k].fn = nullptr;
            out[k].ms = 0.0;
        }
        else
        {
            out[k].fn = table[best].fn;
            out[k].ms = (f64)table[best].ticks * scale;
            table[best].ticks = 0;
        }
    }
    for (int i = 0; i < PS2_CB_SLOTS; i++)
    {
        table[i].fn = nullptr;
        table[i].ticks = 0;
    }
}
extern u32 g_Ps2PadHeld;
#ifdef TH07_PS2_DEVMENU
// Developer menu, opened with L3 (left stick press). Only for test builds: it jumps between stages, ends the run and
// gives lives/bombs/power, so it must not be used for scores or replays. While it is open the game gets no pad input
// (Ps2Pad.cpp). Everything is off until an item is chosen. Risk: stage jumps skip the replay recording of the skipped
// stages (SaveReplay already ignores missing stages) and the "ending" item counts a clear in the play statistics.
bool g_Ps2DevMenuOpen = false;
bool g_Ps2DevGod = false; // read by Player.cpp: bullets, enemies and lasers do not hit the player
static void Ps2DevMenu()
{
    static u32 s_prev = 0xffffffff;
    static int s_cursor = 0;
    static int s_stageSel = 0; // 0..7 -> STAGE1..STAGE6, EXTRASTAGE, PHANTASMSTAGE
    enum { kStage, kGoStage, kGoEnding, kGod, kSkip, kLives, kBombs, kPower, kClose, kCount };
    const u32 h = g_Ps2PadHeld;
    if ((h & 0x30000) != 0) // no pad data this frame: do not count it as a release/press
        return;
    const u32 pressed = (s_prev == 0xffffffff) ? 0 : (h & ~s_prev);
    s_prev = h;
    if (pressed & 0x0002) // L3
        g_Ps2DevMenuOpen = !g_Ps2DevMenuOpen;
    if (!g_Ps2DevMenuOpen)
        return;
    const bool inGame = g_Supervisor.curState == SUPERVISOR_STATE_GAMEMANAGER && g_GameManager.globals != nullptr;
    if (pressed & 0x0010)
        s_cursor = (s_cursor + kCount - 1) % kCount;
    if (pressed & 0x0040)
        s_cursor = (s_cursor + 1) % kCount;
    const int dir = ((pressed & 0x0020) ? 1 : 0) - ((pressed & 0x0080) ? 1 : 0);
    const bool act = (pressed & 0x4000) != 0; // cross
    if (pressed & 0x2000) // circle
        g_Ps2DevMenuOpen = false;
    if (s_cursor == kStage && dir != 0)
        s_stageSel = (s_stageSel + 8 + dir) % 8;
    if (s_cursor == kGod && (dir != 0 || act))
        g_Ps2DevGod = !g_Ps2DevGod;
    if (s_cursor == kSkip && (dir != 0 || act))
        g_Supervisor.cfg.frameskipConfig = (u8)((g_Supervisor.cfg.frameskipConfig + (dir < 0 ? 2 : 1)) % 3);
    if (inGame && act)
    {
        switch (s_cursor)
        {
        case kGoStage:
            // Same path as the retry item of the pause menu: the stage chain is cut and registered again, and
            // GameManager::AddedCallback does currentStage++.
            g_GameManager.currentStage = STAGE1 + s_stageSel - 1;
            g_Supervisor.curState = SUPERVISOR_STATE_NEXT_STAGE;
            g_Ps2DevMenuOpen = false;
            break;
        case kGoEnding:
            // Same assignments as Gui.cpp when the last stage is cleared.
            g_GameManager.finished = 1;
            g_GameManager.globals->guiScore = g_GameManager.globals->score;
            g_Supervisor.curState = SUPERVISOR_STATE_ENDING;
            g_Ps2DevMenuOpen = false;
            break;
        case kLives:
            g_GameManager.SetLivesRemaining(8);
            g_GameManager.RegenerateGameIntegrityCsum();
            break;
        case kBombs:
            g_GameManager.SetBombsRemainingAndComputeCsum(8);
            break;
        case kPower:
            g_GameManager.SetCurrentPower(128);
            g_GameManager.RegenerateGameIntegrityCsum();
            break;
        case kClose:
            g_Ps2DevMenuOpen = false;
            break;
        }
    }
    else if (act && s_cursor == kClose)
        g_Ps2DevMenuOpen = false;
    if (!g_Ps2DevMenuOpen)
        return;

    static const char *const kStageName[8] = {"1", "2", "3", "4", "5", "6", "EXTRA", "PHANTASM"};
    static char s_line[kCount][40];
    snprintf(s_line[kStage], sizeof(s_line[0]), "STAGE      < %s >", kStageName[s_stageSel]);
    snprintf(s_line[kGoStage], sizeof(s_line[0]), "GO TO STAGE");
    snprintf(s_line[kGoEnding], sizeof(s_line[0]), "GO TO ENDING");
    snprintf(s_line[kGod], sizeof(s_line[0]), "GOD MODE   %s", g_Ps2DevGod ? "ON" : "OFF");
    snprintf(s_line[kSkip], sizeof(s_line[0]), "FRAMESKIP  %d (1 = 30 fps)", (int)g_Supervisor.cfg.frameskipConfig);
    snprintf(s_line[kLives], sizeof(s_line[0]), "LIVES 8");
    snprintf(s_line[kBombs], sizeof(s_line[0]), "BOMBS 8");
    snprintf(s_line[kPower], sizeof(s_line[0]), "POWER MAX");
    snprintf(s_line[kClose], sizeof(s_line[0]), "CLOSE (O)");
    const u32 savedColor = g_AsciiManager.color;
    ZunVec3 pos;
    pos.x = 120.0f;
    pos.y = 96.0f;
    pos.z = 0.0f;
    g_AsciiManager.color = 0xffffff00;
    g_AsciiManager.AddString(&pos, inGame ? "DEV MENU  (L3 closes)" : "DEV MENU  (start a game first)");
    for (int i = 0; i < kCount; i++)
    {
        pos.y = 120.0f + 18.0f * i;
        g_AsciiManager.color = (i == s_cursor) ? 0xffff6060 : 0xffffffff;
        g_AsciiManager.AddString(&pos, s_line[i]);
    }
    g_AsciiManager.color = savedColor;
}
#endif
extern u32 g_Ps2PadHeld;
extern u32 g_Ps2PadMode;
extern int g_Ps2PadInit;  // Ps2Pad.cpp
extern int g_Ps2FilesOk;  // ps2boot.cpp
extern u32 g_Ps2PadRaw;   // Ps2Pad.cpp
extern u32 g_Ps2PadReads; // Ps2Pad.cpp
#endif
char g_FpsCounterBuffer[256];
u32 g_NumFramesSinceLastTime;
u64 g_PerformanceCounter;

#ifdef __PS2__
void Ps2LogAppend(const char *text);
#endif

void Supervisor::DebugPrint(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
#ifdef __PS2__
    {
        char tmp[512];
        va_list args2;
        va_copy(args2, args);
        vsnprintf(tmp, sizeof(tmp), fmt, args2);
        va_end(args2);
        Ps2LogAppend(tmp);
    }
#endif
#if !defined(__PS2__) || defined(TH07_PS2_VERBOSE)
    vprintf(fmt, args);
#endif
    va_end(args);
#if !defined(__PS2__) || defined(TH07_PS2_VERBOSE)
    fflush(stdout);
#endif
}

void Supervisor::CheckTiming()
{
    f64 timeDiff;
    f64 perfDiff;

    if (!this->checkTiming)
    {
        return;
    }

    this->curPerfCounter = SDL_GetPerformanceCounter();

    this->curTime = std::chrono::system_clock::now();

    timeDiff = std::chrono::duration<f64>(this->curTime - this->prevTime).count();
    perfDiff = (f64)(this->curPerfCounter - this->prevPerfCounter) / (f64)this->perfFrequency;

    if (perfDiff >= 1.0)
    {
        if (timeDiff / perfDiff > 2.5)
        {
            this->timingErrorCount++;
            if (this->maxTimingError < this->timingErrorCount)
            {
                this->maxTimingError = this->timingErrorCount;
            }
            if (this->timingSpikeAccumulator < this->timingErrorCount)
            {
                this->timingSpikeAccumulator = this->timingErrorCount;
            }
            if (this->timingSpikeAccumulator >= 10)
            {
                this->timingBadCount++;
                this->timingSpikeAccumulator = 0;
            }
            Supervisor::DebugPrint("alq チェック %f / %f = %f\n", timeDiff, perfDiff,
                                   timeDiff / perfDiff);
        }
        else if (this->timingErrorCount != 0)
        {
            this->timingErrorCount--;
        }
        this->checkTiming = FALSE;
    }

    if (this->maxTimingError >= 40 || this->timingBadCount >= 16)
    {
        this->timingBad = 1;
    }
    else
    {
        this->timingBad = 0;
    }
}

void AnmManager::ReleaseVertexBuffer()
{
}

#include "Ps2LoadScreen.hpp"
#ifdef __PS2__
void Ps2BootMark(int idx);
extern unsigned g_Ps2BootMs[16];
#define PS2_BOOT_MARK(i) Ps2BootMark(i)
#else
#define PS2_BOOT_MARK(i) ((void)0)
#endif

u32 Supervisor::OnUpdate(Supervisor *arg)
{
    g_AnmManager->SetVertexShader(255);
    g_AnmManager->SetSprite(NULL);
    g_AnmManager->SetTexture(0);
    g_AnmManager->SetColorOp(255);
    g_AnmManager->SetBlendMode(255);
    g_AnmManager->SetZWriteDisable(255);
    g_AnmManager->ClearFrameState();
    g_AnmManager->SetCameraMode(255);
    g_AnmManager->SetColor(0x80808080);
    g_AnmManager->offset.y = 0.0f;
    g_AnmManager->offset.x = 0.0f;
    g_Supervisor.fogEnabled = 255;
    if (!g_GameManager.slowModeSlowActive)
    {
        g_LastFrameRawInput = g_CurFrameRawInput;
        g_CurFrameRawInput = Controller::GetInput();
        g_IsEighthFrameOfHeldInput = 0;
        if (g_LastFrameRawInput == g_CurFrameRawInput)
        {
            if (g_NumOfFramesInputsWereHeld >= 30)
            {
                if (g_NumOfFramesInputsWereHeld % 8 == 0)
                {
                    g_IsEighthFrameOfHeldInput = 1;
                }
                if (g_NumOfFramesInputsWereHeld >= 38)
                {
                    g_NumOfFramesInputsWereHeld = 30;
                }
            }
            g_NumOfFramesInputsWereHeld++;
        }
        else
        {
            g_NumOfFramesInputsWereHeld = 0;
        }
    }
    else
    {
        g_CurFrameRawInput |= Controller::GetInput();
    }
    if (arg->wantedState != arg->curState)
    {
        arg->prevState = arg->wantedState;
        {
            PS2_SPAN("DebugPrint scene");
            Supervisor::DebugPrint("scene %d -> %d\n", arg->wantedState, arg->curState);
        }
        switch (arg->wantedState)
        {
        case SUPERVISOR_STATE_INIT:
        CASE_SUPERVISOR_STATE_INIT:
#ifdef TH07_PS2_TECHDEMO
            // Demo build: skip the title menu. Play the built-in demo replays in turn (as the title does); if none
            // can be read, start Stage 1 directly (Reimu A, Normal, no practice)
            if (Ps2StartDemoReplay())
            {
                arg->curState = SUPERVISOR_STATE_GAMEMANAGER;
                if (({ PS2_SPAN("reg GameManager"); GameManager::RegisterChain(); }) != ZUN_SUCCESS)
                {
                    return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
                }
                break;
            }
            g_GameManager.practice = 0;
            g_GameManager.difficulty = 1;
            g_GameManager.character = 0;
            g_GameManager.shotType = 0;
            g_GameManager.currentStage = 0;
            arg->curState = SUPERVISOR_STATE_GAMEMANAGER;
            if (({ PS2_SPAN("reg GameManager"); GameManager::RegisterChain(); }) != ZUN_SUCCESS)
            {
                return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
            }
            break;
#else
            arg->curState = SUPERVISOR_STATE_MAINMENU;
            if (({ PS2_SPAN("reg MainMenu"); MainMenu::RegisterChain(); }) != ZUN_SUCCESS)
            {
                return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
            }
            break;
#endif
        case SUPERVISOR_STATE_MAINMENU:
            switch (arg->curState)
            {
            case SUPERVISOR_STATE_EXIT:
                return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
            case SUPERVISOR_STATE_GAMEMANAGER:
                if (({ PS2_SPAN("reg GameManager"); GameManager::RegisterChain(); }) != ZUN_SUCCESS)
                {
                    return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
                }
                break;
            case SUPERVISOR_STATE_EXIT_ERROR:
                return CHAIN_CALLBACK_RESULT_EXIT_GAME_ERROR;
            case SUPERVISOR_STATE_RESULTSCREEN:
                if (({ PS2_SPAN("reg ResultScreen"); ResultScreen::RegisterChain(0); }) != ZUN_SUCCESS)
                {
                    return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
                }
                break;
            case SUPERVISOR_STATE_MUSICROOM:
                if (({ PS2_SPAN("reg MusicRoom"); MusicRoom::RegisterChain(); }) != ZUN_SUCCESS)
                {
                    return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
                }
                break;
            case SUPERVISOR_STATE_ENDING:
                { PS2_SPAN("CutChain"); GameManager::CutChain(); }
                if (({ PS2_SPAN("reg Ending"); Ending::RegisterChain(); }) != ZUN_SUCCESS)
                {
                    return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
                }
                break;
            }
            break;
        case SUPERVISOR_STATE_RESULTSCREEN:
            switch (arg->curState)
            {
            case SUPERVISOR_STATE_EXIT:
                return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
            case SUPERVISOR_STATE_MAINMENU:
                arg->curState = 0;
                goto CASE_SUPERVISOR_STATE_INIT;
            }
            break;
        case SUPERVISOR_STATE_GAMEMANAGER:
            switch (arg->curState)
            {
            case SUPERVISOR_STATE_EXIT:
                return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
            case SUPERVISOR_STATE_MAINMENU:
                { PS2_SPAN("CutChain"); GameManager::CutChain(); }
                arg->curState = SUPERVISOR_STATE_INIT;
                { PS2_SPAN("SaveReplay"); ReplayManager::SaveReplay(NULL, NULL); }
                goto CASE_SUPERVISOR_STATE_INIT;
                break;
            case SUPERVISOR_STATE_RESULTSCREEN_FROM_GAME:
                { PS2_SPAN("CutChain"); GameManager::CutChain(); }
                if (({ PS2_SPAN("reg ResultScreen"); ResultScreen::RegisterChain(1); }) != ZUN_SUCCESS)
                {
                    return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
                }
                break;
            case SUPERVISOR_STATE_RESTART_FROM_BEGINNING:
                { PS2_SPAN("CutChain"); GameManager::CutChain(); }
                if (!g_GameManager.practice && g_GameManager.difficulty < 4)
                {
                    g_GameManager.currentStage = DUMMYSTAGE;
                }
                else
                {
                    g_GameManager.currentStage--;
                }
                { PS2_SPAN("SaveReplay"); ReplayManager::SaveReplay(NULL, NULL); }
                if (({ PS2_SPAN("reg GameManager"); GameManager::RegisterChain(); }) != ZUN_SUCCESS)
                {
                    return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
                }
                arg->curState = SUPERVISOR_STATE_GAMEMANAGER;
                break;
            case SUPERVISOR_STATE_RESTART_STAGE:
                g_Supervisor.curState = SUPERVISOR_STATE_NEXT_STAGE;
                { PS2_SPAN("CutChain"); GameManager::CutChain(); }
                g_GameManager.currentStage--;
                if (({ PS2_SPAN("reg GameManager"); GameManager::RegisterChain(); }) != ZUN_SUCCESS)
                {
                    return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
                }
                arg->curState = SUPERVISOR_STATE_GAMEMANAGER;
                break;
            case SUPERVISOR_STATE_NEXT_STAGE_USELESS:
                // ZUN bloat: The idea was likely to start the next stage
                // with all stats reset to initial values, but the curState
                // assignment literally right after makes it the exact same as
                // SUPERVISOR_STATE_NEXT_STAGE for all intents and purposes.
                g_Supervisor.curState = SUPERVISOR_STATE_NEXT_STAGE;
                { PS2_SPAN("CutChain"); GameManager::CutChain(); }
                if (({ PS2_SPAN("reg GameManager"); GameManager::RegisterChain(); }) != ZUN_SUCCESS)
                {
                    return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
                }
                arg->curState = SUPERVISOR_STATE_GAMEMANAGER;
                break;
            case SUPERVISOR_STATE_NEXT_STAGE:
                { PS2_SPAN("CutChain"); GameManager::CutChain(); }
                if (({ PS2_SPAN("reg GameManager"); GameManager::RegisterChain(); }) != ZUN_SUCCESS)
                {
                    return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
                }
                arg->curState = SUPERVISOR_STATE_GAMEMANAGER;
                break;
            case SUPERVISOR_STATE_REPLAY_END:
                { PS2_SPAN("CutChain"); GameManager::CutChain(); }
                arg->curState = SUPERVISOR_STATE_INIT;
                { PS2_SPAN("SaveReplay"); ReplayManager::SaveReplay(NULL, NULL); }
                arg->curState = SUPERVISOR_STATE_MAINMENU;
                if (({ PS2_SPAN("reg MainMenu"); MainMenu::RegisterChain(); }) != ZUN_SUCCESS)
                {
                    return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
                }
                break;
            case SUPERVISOR_STATE_ENDING:
                g_GameManager.plst.playDataByDifficulty[g_GameManager.difficulty]
                    .noContinueClearCount =
                    g_GameManager.plst.playDataByDifficulty[g_GameManager.difficulty]
                        .noContinueClearCount +
                    1;
                { PS2_SPAN("CutChain"); GameManager::CutChain(); }
                if (({ PS2_SPAN("reg Ending"); Ending::RegisterChain(); }) != ZUN_SUCCESS)
                {
                    return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
                }
                break;
            }
            break;
        case SUPERVISOR_STATE_RESULTSCREEN_FROM_GAME:
            switch (arg->curState)
            {
            case SUPERVISOR_STATE_EXIT:
                { PS2_SPAN("SaveReplay"); ReplayManager::SaveReplay(NULL, NULL); }
                return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
            case SUPERVISOR_STATE_MAINMENU:
                arg->curState = SUPERVISOR_STATE_INIT;
                { PS2_SPAN("SaveReplay"); ReplayManager::SaveReplay(NULL, NULL); }
                goto CASE_SUPERVISOR_STATE_INIT;
            }
            break;
        case SUPERVISOR_STATE_MUSICROOM:
            switch (arg->curState)
            {
            case SUPERVISOR_STATE_EXIT:
                return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
            case SUPERVISOR_STATE_MAINMENU:
                arg->curState = SUPERVISOR_STATE_INIT;
                goto CASE_SUPERVISOR_STATE_INIT;
            }
            break;
        case SUPERVISOR_STATE_ENDING:
            switch (arg->curState)
            {
            case SUPERVISOR_STATE_EXIT:
                return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
            case SUPERVISOR_STATE_MAINMENU:
                arg->curState = SUPERVISOR_STATE_INIT;
                goto CASE_SUPERVISOR_STATE_INIT;
            case SUPERVISOR_STATE_RESULTSCREEN_FROM_GAME:
                if (({ PS2_SPAN("reg ResultScreen"); ResultScreen::RegisterChain(1); }) != ZUN_SUCCESS)
                {
                    return CHAIN_CALLBACK_RESULT_EXIT_GAME_SUCCESS;
                }
                break;
            }
            break;
        }
        g_CurFrameRawInput = g_LastFrameRawInput = g_IsEighthFrameOfHeldInput = 0;
    }
    arg->wantedState = arg->curState;
    arg->calcCount = arg->calcCount + 1;

    return CHAIN_CALLBACK_RESULT_CONTINUE;
}

u32 Supervisor::OnDraw(Supervisor *arg)
{
    (void)arg;

    DrawFpsCounter(1);
    return CHAIN_CALLBACK_RESULT_CONTINUE;
}

ZunResult Supervisor::SetupInput()
{
    if (this->cfg.disableDinput)
    {
        return ZUN_ERROR;
    }

#ifdef __PS2__
    return ZUN_SUCCESS; // the pad is read through libpad (Ps2Pad), see main()
#endif
    if (SDL_Init(SDL_INIT_GAMECONTROLLER) == 0)
    {
        g_Supervisor.controller = SDL_GameControllerOpen(0);
        if (g_Supervisor.controller)
        {
            g_GameErrorContext.Log("有効なパッドを発見しました\n");
        }
    }

    return ZUN_SUCCESS;
}

ZunResult Supervisor::LoadGameData()
{
    char verFile[128];
    if (g_Pbg4Archive.Load("th07.dat"))
    {
        sprintf(verFile, "th07_%.4x%c.ver", 256, 98);
        g_Supervisor.versionData = (char *)FileSystem::OpenFile(verFile, 0);
        g_Supervisor.versionDataSize = g_LastFileSize;
        if (!g_Supervisor.versionData)
        {
            g_GameErrorContext.Fatal("error : データのバージョンが違います\n");
            return ZUN_ERROR;
        }
    }
    else
    {
        g_GameErrorContext.Fatal("error : データファイルが存在しません\n");
        return ZUN_ERROR;
    }
    return ZUN_SUCCESS;
}

i32 Supervisor::CheckVSync()
{
    f32 fpsSum;
    i32 j;
    f32 fps;
    i32 timeDiff;
    u64 timeEnd;
    i32 fpsCount;
    f32 fpsArray[29];
    u64 timeStart;
    i32 frameCount;
    i32 i;

    i = 0;
    frameCount = 0;
    fpsCount = 0;
    timeStart = 0;

    timeStart = SDL_GetTicks64();

    while (i < 1800 && fpsCount < 8)
    {
        g_AnmManager->CopySurfaceToBackBuffer(0, 0, 0, 0, 0);
        g_Supervisor.gfxDevice->SwapBuffers();
        i++;
        timeEnd = SDL_GetTicks64();
        frameCount++;
        timeDiff = timeEnd - timeStart;

        if (timeDiff >= 700)
        {
            timeStart = timeEnd;
            frameCount = 0;
        }
        else if (timeDiff >= 500)
        {
            fps = frameCount * 1000.0f / (f32)timeDiff;
            if (fps >= 57.0f)
            {
                fpsArray[fpsCount] = fps;
                fpsCount++;
            }
            timeStart = timeEnd;
            frameCount = 0;
        }
    }

    if (!g_Supervisor.cfg.disableVsync)
    {
        fpsSum = 0.0f;
        if (fpsCount >= 2)
        {
            for (j = 0; j < fpsCount; j++)
            {
                fpsSum += fpsArray[j];
            }
            fpsSum /= (f32)j;
        }
        else
        {
            fpsSum = 1000.0f;
        }

        if (fpsSum > 160.0f)
        {
            g_GameErrorContext.Log("垂直同期が取れてないか、リフレッシュレートが高すぎます\n");
            g_GameErrorContext.Log("強制６０フレームモードで動作します\n");
            g_Supervisor.vsyncDisabled = TRUE;
        }
        else if (fpsSum >= 65.0f)
        {
            g_GameErrorContext.Log("垂直同期が取れてないか、リフレッシュレートが高すぎます。\n");
            g_GameErrorContext.Log("強制６０フレームモードで動作します\n");
            g_Supervisor.vsyncDisabled = TRUE;
            return -2;
        }
    }
    return 0;
}

ZunResult Supervisor::AddedCallback(Supervisor *arg)
{
    ScoreDat *scoreDat;
    i32 i;

    arg->perfFrequency = SDL_GetPerformanceFrequency();
    g_Supervisor.gfxDevice->SetClearColor({0xff000000});
    g_Supervisor.gfxDevice->Clear(CLEAR_COLOR_BUFFER);
    g_Supervisor.gfxDevice->SwapBuffers();
    g_Supervisor.gfxDevice->Clear(CLEAR_COLOR_BUFFER);
    g_Supervisor.gfxDevice->SwapBuffers();
    PS2_BOOT_MARK(7);
    PS2_LOAD(12, "DATA");
    if (LoadGameData() != ZUN_SUCCESS)
    {
        return ZUN_ERROR;
    }
#if defined(__PS2__) && !defined(TH07_PS2_CHECK_VSYNC)
    // The PC refresh-rate probe (CheckVSync) swaps up to 1800 frames of the logo waiting for 8 samples of >= 57 fps. On the
    // PS2 the refresh rate is fixed by the video mode and the probe never succeeds at the 30 fps present rate, so it ran
    // all 1800 frames: 88 s of the 100 s boot in the R3 BOOT timeline (dat@ 2465 ms -> sfx 91147 ms). Skipped, together
    // with the logo it was drawing.
    // What the probe decided still matters: at the 30 fps present rate it never found 8 samples of >= 57 fps, so it ended
    // with vsyncDisabled = TRUE ("forced 60 frame mode"), and GameWindow::Render paces the game with its own 60 Hz timer
    // in that mode. v29 to v31 left the flag FALSE (the other pacing path), which is the most likely cause of the garbled
    // picture. Set it here to get exactly what the probe used to leave behind.
    g_Supervisor.vsyncDisabled = TRUE;
    g_Supervisor.isInEnding = TRUE;
#ifndef TH07_PS2_NO_LOGO
    // The start-up logo of the original game (the "Curtain Fire Shooting Game" picture) is shown again, without the
    // probe: drawn into both buffers (so double buffering cannot flash an old picture), held for a short time, and then
    // left on screen by the front buffer while the rest of the boot (sound effects, fonts) keeps loading.
    // TH07_PS2_NO_LOGO goes back to the plain skip, TH07_PS2_LOGO_MS sets the hold time (default 1200).
    if (g_AnmManager->LoadSurface(0, "data/title/th07logo.jpg") == ZUN_SUCCESS)
    {
#ifndef TH07_PS2_LOGO_MS
#define TH07_PS2_LOGO_MS 1200
#endif
        const u64 logoStart = SDL_GetTicks64();
        i = 0;
        while (i < 4 || SDL_GetTicks64() - logoStart < TH07_PS2_LOGO_MS)
        {
            g_AnmManager->CopySurfaceToBackBuffer(0, 0, 0, 0, 0);
            g_Supervisor.gfxDevice->SwapBuffers();
            i++;
        }
        g_AnmManager->ReleaseSurface(0);
    }
#endif
#else
    g_AnmManager->LoadSurface(0, "data/title/th07logo.jpg");
    g_Supervisor.isInEnding = TRUE;
    if (!g_Supervisor.vsyncDisabled)
    {
        if (CheckVSync())
        {
            g_AnmManager->ReleaseSurface(0);
            return (ZunResult)-2;
        }
    }
    else
    {
        i = 0;
        while (i < 4)
        {
            g_AnmManager->CopySurfaceToBackBuffer(0, 0, 0, 0, 0);
            g_Supervisor.gfxDevice->SwapBuffers();
            i++;
        }
    }
    g_AnmManager->ReleaseSurface(0);
#endif
    arg->isInEnding = FALSE;
    arg->renderSkipFrames = 0;
    arg->lastTotalPlayTimeUpdate = SDL_GetTicks64();
    g_Rng.SetSeed(arg->lastTotalPlayTimeUpdate);
    arg->SetupInput();
    if (!arg->midiOutput)
    {
        arg->midiOutput = new MidiOutput;
    }
    if (arg->midiOutput)
    {
        arg->midiOutput->ReadFileData(30, "bgm/init.mid");
    }
    PS2_BOOT_MARK(8);
    PS2_LOAD(18, "SOUND FX");
    if (g_SoundPlayer.InitSoundBuffers() != ZUN_SUCCESS)
    {
        g_GameErrorContext.Log("sound: InitSoundBuffers failed, some effects may be missing\n");
    }
    PS2_BOOT_MARK(9);
    PS2_LOAD(62, "TEXT");
    if (g_AnmManager->LoadAnms(ANM_FILE_TEXT, "data/text.anm", ANM_OFFSET_TEXT) != ZUN_SUCCESS)
    {
        return ZUN_ERROR;
    }
    PS2_BOOT_MARK(10);
    PS2_LOAD(68, "MUSIC");

    if (AsciiManager::RegisterChain() != ZUN_SUCCESS)
    {
        g_GameErrorContext.Log("error : 文字の初期化に失敗しました\n");
        return ZUN_ERROR;
    }

    g_AnmManager->SetupVertexBuffer();
    if (TextHelper::CreateTextBuffer() != ZUN_SUCCESS)
    {
        return ZUN_ERROR;
    }
    if (g_SoundPlayer.LoadFmt("bgm/thbgm.fmt"))
    {
        g_GameErrorContext.Log("error : BGM の初期化に失敗しました\n");
        return ZUN_ERROR;
    }

    if (g_SoundPlayer.bgmSeekOffset == 0)
    {
        if (!g_Supervisor.cfg.preloadBgm)
        {
            g_SoundPlayer.StartBGM("thbgm.dat");
        }
        else
        {
            memcpy(g_SoundPlayer.bgmArchivePath, "thbgm.dat", 10);
        }
    }
    else if (!g_Supervisor.cfg.preloadBgm)
    {
        g_SoundPlayer.StartBGM("th07.dat");
    }
    else
    {
        memcpy(g_SoundPlayer.bgmArchivePath, "th07.dat", 9);
    }
    scoreDat = ResultScreen::OpenScore("score.dat");
    memset(&g_GameManager.plst, 0, sizeof(g_GameManager.plst));
    g_GameManager.plst.base.th7kLen2 = g_GameManager.plst.base.th7kLen = sizeof(Plst);
    g_GameManager.plst.base.magic = PLST_MAGIC;
    g_GameManager.plst.base.version = 1;
    ResultScreen::ParsePlst(scoreDat, &g_GameManager.plst);
    ResultScreen::ReleaseScoreDat(scoreDat);
    g_Supervisor.midiTimer = new DummyMidiTimer;
    if (g_Supervisor.midiTimer)
    {
        g_Supervisor.midiTimer->StartTimerDefault();
    }
    return ZUN_SUCCESS;
}

ZunResult Supervisor::DeletedCallback(Supervisor *arg)
{
    SAFE_FREE(g_Supervisor.versionData);
    g_AnmManager->ReleaseVertexBuffer();
    g_AnmManager->ReleaseAnm(ANM_FILE_TEXT);
    AsciiManager::CutChain();
    g_SoundPlayer.PushCommand(AUDIO_SHUTDOWN, 0, "dummy");
    if (arg->midiOutput)
    {
        arg->midiOutput->StopPlayback();
        delete arg->midiOutput;
        arg->midiOutput = NULL;
    }
    { PS2_SPAN("SaveReplay"); ReplayManager::SaveReplay(NULL, NULL); }
    TextHelper::ReleaseTextBuffer();
    if (arg->controller)
    {
        SDL_GameControllerClose(arg->controller);
    }
    SAFE_DELETE(g_GameManager.globals);
    SAFE_DELETE(g_GameManager.defaultCfg);
    g_Pbg4Archive.Release();
    if (g_Supervisor.midiTimer)
    {
        StopMidiTimer(g_Supervisor.midiTimer);
        delete g_Supervisor.midiTimer;
        g_Supervisor.midiTimer = NULL;
    }
    return ZUN_SUCCESS;
}

ZunResult Supervisor::RegisterChain()
{
    ZunResult res;

    Supervisor *mgr = &g_Supervisor;
    mgr->wantedState = SUPERVISOR_STATE_INIT;
    mgr->curState = SUPERVISOR_STATE_EXIT;
    mgr->calcCount = 0;
    ChainElem *chain = g_Chain.CreateElem((ChainCallback)OnUpdate);
    chain->arg = mgr;
    chain->addedCallback = (ChainLifecycleCallback)AddedCallback;
    chain->deletedCallback = (ChainLifecycleCallback)DeletedCallback;
    res = g_Chain.AddToCalcChain(chain, CHAIN_PRIO_CALC_SUPERVISOR);
    if (res)
    {
        return res;
    }

    chain = g_Chain.CreateElem((ChainCallback)OnDraw);
    chain->arg = mgr;
    g_Chain.AddToDrawChain(chain, CHAIN_PRIO_DRAW_SUPERVISOR);
    return ZUN_SUCCESS;
}


#ifdef TH07_PS2_HYBRID_FPS
// Test build of the "hybrid FPS" request. Presentation is capped at 30 FPS (the game's own frame skip: the logic keeps
// running 60 times a second, every 2nd frame is drawn) and the cap can only go down, never up. When the console cannot
// keep the logic at 60 ticks a second at the 30 FPS setting, the draw rate is lowered (draw every 3rd frame = 20 FPS)
// so the game speed stays right; it retries the 30 FPS setting after a pause that doubles every time it fails, so it
// does not flip back and forth. "Interpolation" is only a mode flag with hysteresis (on at >= 52 logic FPS, off at
// < 48): drawing a state between two logic ticks cannot make a 30 FPS output smoother than the two ticks it
// already skips, so no interpolated picture is produced (see README-PS2.md). Nothing here touches the logic.
extern i32 g_FrameCount;
struct Ps2FpsGov
{
    int level = 1;          // frameskipConfig in use: 1 = 30 FPS, 2 = 20 FPS
    bool interp = false;    // mode flag with hysteresis
    u32 switches = 0;       // interp mode changes
    u32 levelChanges = 0;   // frame skip changes
    f64 present = 0.0;      // presented frames per second over the last window
    f64 presentMax = 0.0;   // highest value of the above
    f64 logic = 0.0;        // logic ticks per second over the last window
    int lowWindows = 0;     // consecutive windows below 55 at level 1
    int probeWindows = 0;   // windows left to confirm a retry of level 1
    int settle = 0;         // windows to ignore after a change (they straddle it)
    int interpDwell = 0;    // windows in a row on the other side of the interp threshold
    f64 retrySec = 30.0;    // pause before the next retry of level 1 (doubles on a miss, up to 240 s)
    f64 retryAt = 0.0;      // time of the next retry (seconds)
    u64 lastCounter = 0;
    i32 lastFrames = 0;
    f64 accTime = 0.0;      // the maximum is taken over 2 s: one 0.5 s window is only 15 frames, +-1 frame = +-2 FPS
    i32 accFrames = 0;
    int accWindows = 0;
};
static Ps2FpsGov g_Ps2Gov;

static void Ps2FpsGovern(f32 logicFps)
{
    Ps2FpsGov &g = g_Ps2Gov;
    const u64 now = SDL_GetPerformanceCounter();
    const f64 nowSec = (f64)now / (f64)SDL_GetPerformanceFrequency();
    if (g.lastCounter != 0 && now > g.lastCounter)
    {
        const f64 dt = (f64)(now - g.lastCounter) / (f64)SDL_GetPerformanceFrequency();
        g.present = (f64)(g_FrameCount - g.lastFrames) / dt;
        g.accTime += dt;
        g.accFrames += g_FrameCount - g.lastFrames;
        if (++g.accWindows >= 4)
        {
            const f64 rate = (f64)g.accFrames / g.accTime;
            if (rate > g.presentMax)
                g.presentMax = rate;
            g.accTime = 0.0;
            g.accFrames = 0;
            g.accWindows = 0;
        }
    }
    g.lastCounter = now;
    g.lastFrames = g_FrameCount;
    g.logic = (f64)logicFps;

    // 30 FPS is the ceiling: never allow a frame skip below 1 (the dev menu can still lower it, this puts it back)
    if ((int)g_Supervisor.cfg.frameskipConfig < 1)
        g_Supervisor.cfg.frameskipConfig = 1;
    if (g.level != (int)g_Supervisor.cfg.frameskipConfig && g.settle == 0)
        g.level = (int)g_Supervisor.cfg.frameskipConfig; // changed from the dev menu: follow it

    // Windows of a scene load (a few logic ticks) are not a measure of the speed of play: ignore them
    const bool measuring = g.settle == 0 && g.logic >= 10.0;

    // Interpolation mode: on at >= 52 logic FPS, off at < 48, and only after 6 windows (3 s) on the other side of the
    // threshold. Measured on console: the logic rate at 30 FPS wanders between 48 and 58 in play, so a threshold alone
    // flipped the mode 13 times in a few minutes. Only judged at level 1: at level 2 the rate is higher because less
    // is drawn, which says nothing about the 30 FPS setting.
    if (g.level != 1)
    {
        if (g.interp)
        {
            g.interp = false;
            g.switches++;
        }
        g.interpDwell = 0;
    }
    else if (measuring && g.probeWindows == 0)
    {
        const bool wantOn = g.interp ? g.logic >= 48.0 : g.logic >= 52.0;
        g.interpDwell = (wantOn != g.interp) ? g.interpDwell + 1 : 0;
        if (g.interpDwell >= 6)
        {
            g.interp = wantOn;
            g.interpDwell = 0;
            g.switches++;
        }
    }

    if (g.settle > 0)
    {
        g.settle--;
        return;
    }
    if (g.logic < 10.0)
        return;
    // Measured on console: at the 30 FPS setting the logic reaches 54-58 ticks a second (28-29 FPS shown), which is
    // 90-97% of the game speed and a steady picture. Drawing less to get the last few percent costs 10 FPS, so the
    // level only drops when the game is clearly slow (below 45 ticks a second, under 75% speed) for 4 s.
    if (g.level == 1)
    {
        if (g.probeWindows > 0)
        {
            // a retry of 30 FPS: it has to hold above 50 for 3 s, a miss sends it back at once and doubles the pause
            if (g.logic < 50.0)
            {
                g.level = 2;
                g.retrySec = g.retrySec < 240.0 ? g.retrySec * 2.0 : 240.0;
                g.retryAt = nowSec + g.retrySec;
                g.probeWindows = 0;
                g.levelChanges++;
                g.settle = 2;
                g_Supervisor.cfg.frameskipConfig = 2;
                return;
            }
            if (--g.probeWindows == 0)
                g.retrySec = 30.0;
            return;
        }
        g.lowWindows = g.logic < 45.0 ? g.lowWindows + 1 : 0;
        if (g.lowWindows >= 8) // 4 s below 45 ticks a second
        {
            g.level = 2;
            g.lowWindows = 0;
            g.retryAt = nowSec + g.retrySec;
            g.levelChanges++;
            g.settle = 2;
            g_Supervisor.cfg.frameskipConfig = 2;
        }
    }
    else if (g.level == 2 && nowSec >= g.retryAt)
    {
        g.level = 1;
        g.probeWindows = 6;
        g.levelChanges++;
        g.settle = 2;
        g_Supervisor.cfg.frameskipConfig = 1;
    }
}
#endif

void Supervisor::DrawFpsCounter(i32 param_1)
{
    ZunVec3 replayFpsCounterPos;
    ZunVec3 fpsCounterPos;
    u64 curPerfCounter;
    f32 targetFps;
    u64 curTime;
    f32 elapsedTimeInSecs;
    f32 fps;

    if (!g_GameManager.slowModeSlowActive)
    {
        g_NumFramesSinceLastTime += 1 + (u32)g_Supervisor.cfg.frameskipConfig;

        if (g_Supervisor.perfFrequency == 0)
        {
            static u64 g_LastTime = SDL_GetTicks64();

            curTime = SDL_GetTicks64();
            if (curTime < g_LastTime)
            {
                g_LastTime = curTime;
                g_NumFramesSinceLastTime = 0;
            }
            if (curTime - g_LastTime >= 500)
            {
                elapsedTimeInSecs = (f32)(curTime - g_LastTime) / 1000.0f;
                g_LastTime = curTime;

            MERGE:
                fps = (f32)g_NumFramesSinceLastTime / elapsedTimeInSecs;
                g_NumFramesSinceLastTime = 0;
#ifdef __PS2__
                // Diagnostic: fps, then the average ms per frame spent in SwapBuffers (GS) since the last update
                // Short on purpose: the counter is drawn at the right edge of the screen, so longer text is cut off.
                // Fields: fps, pad buttons (hex), pad mode (hex). GS ms is left out for now to fit.
                sprintf(g_FpsCounterBuffer, "%.0f %X m%02X", (f64)fps, g_Ps2PadHeld, g_Ps2PadMode);
                g_Ps2DiagFps = fps;
#ifdef TH07_PS2_HYBRID_FPS
                Ps2FpsGovern(fps);
#endif
                g_Ps2DiagGsMs = g_Ps2GsFrames ? (f64)g_Ps2GsMsTotal / (f64)g_Ps2GsFrames : 0.0;
                {
                    const f64 msPerTick = 1000.0 / (f64)SDL_GetPerformanceFrequency();
                    for (int i = 0; i < PS2_T_COUNT; i++)
                    {
                        g_Ps2DiagMs[i] = g_Ps2GsFrames ? (f64)g_Ps2TimerTicks[i] * msPerTick / g_Ps2GsFrames : 0.0;
                        g_Ps2TimerTicks[i] = 0;
                    }
                    const f64 scale = g_Ps2GsFrames ? msPerTick / (f64)g_Ps2GsFrames : 0.0;
#ifdef TH07_PS2_AUDIO_PROFILE
                    for (int i = 0; i < PS2_AUD_COUNT; i++)
                    {
                        g_Ps2DiagAud[i] =
                            g_Ps2GsFrames ? (f64)g_Ps2AudTicks[i] * 1000.0 / (f64)kBUSCLK / g_Ps2GsFrames : 0.0;
                        g_Ps2AudTicks[i] = 0;
                    }
#endif
                    Ps2TakeTopCallbacks(g_Ps2CalcStats, scale, g_Ps2DiagCalcTop, 6);
                    Ps2TakeTopCallbacks(g_Ps2DrawStats, scale, g_Ps2DiagDrawTop, 6);
                }
                g_Ps2GsMsTotal = 0;
                g_Ps2GsFrames = 0;
                g_Ps2DiagStamp++;
#else
                sprintf(g_FpsCounterBuffer, "%.02ffps", (f64)fps);
#endif
                if (g_GameManager.notInMenu && param_1 != 0)
                {
                    targetFps = 60.0f;
                    g_Supervisor.fpsAccumulator = g_Supervisor.fpsAccumulator + targetFps;
                    if (targetFps * 0.9f < fps)
                    {
                        g_Supervisor.framerateMultiplier =
                            g_Supervisor.framerateMultiplier + targetFps;
                    }
                    else if (targetFps * 0.7f < fps)
                    {
                        g_Supervisor.framerateMultiplier =
                            g_Supervisor.framerateMultiplier + targetFps * 0.8f;
                    }
                    else if (targetFps * 0.5f < fps)
                    {
                        g_Supervisor.framerateMultiplier =
                            g_Supervisor.framerateMultiplier + targetFps * 0.6f;
                    }
                    else
                    {
                        g_Supervisor.framerateMultiplier =
                            g_Supervisor.framerateMultiplier + targetFps * 0.5f;
                    }

                    if (!g_GameManager.replay)
                    {
                        g_Supervisor.curFps = fps + 0.5f;
                    }
                    else
                    {
                        sprintf(g_ReplayFpsBuffer, "%2d", (i32)g_Supervisor.curFps);
                    }
                }
            }
            goto LAB_00439350;
        }

        if (g_PerformanceCounter == 0)
        {
            g_PerformanceCounter = SDL_GetPerformanceCounter();
        }
        curPerfCounter = SDL_GetPerformanceCounter();
        if (curPerfCounter < g_PerformanceCounter)
        {
            g_PerformanceCounter = curPerfCounter;
            g_NumFramesSinceLastTime = 0;
        }
        if (curPerfCounter - g_PerformanceCounter >= g_Supervisor.perfFrequency / 2)
        {
            elapsedTimeInSecs =
                (f32)(curPerfCounter - g_PerformanceCounter) / (f32)g_Supervisor.perfFrequency;
            g_PerformanceCounter = curPerfCounter;
            g_FpsUpdateCounter++;
            if (g_FpsUpdateCounter % 8 == 0)
            {
                g_Supervisor.CheckTiming();
            }
            goto MERGE;
        }
    }

LAB_00439350:
#if defined(__PS2__) && defined(TH07_PS2_AUDIO_PROFILE)
    // diagnostic builds: the panel (and the R3 toggle) also work in the ending and credits
    if (param_1 != 0)
#else
    if (!g_Supervisor.isInEnding && param_1 != 0)
#endif
    {
        fpsCounterPos.x = 512.0f;
        fpsCounterPos.y = 464.0f;
        fpsCounterPos.z = 0.0f;
#ifndef __PS2__
        g_AsciiManager.AddString(&fpsCounterPos, g_FpsCounterBuffer); // on PS2 this text is a line of the R3 panel
#endif
#ifdef __PS2__
        PS2_BOOT_MARK(11);
#endif
#ifdef __PS2__
        // Start-up status, top left. Shown whatever the controller does, so it tells whether the files and the pad
        // were set up even when no buttons work.
        {
            const char *padText = "NOT TRIED";
            if (g_Ps2PadInit == 1)
                padText = "NO MODULES";
            else if (g_Ps2PadInit == 2)
                padText = "PORT FAILED";
            else if (g_Ps2PadInit == 3)
                padText = "OK";
            else if (g_Ps2PadInit == 4)
                padText = "OK EMB";
            sprintf(s_StatusBuffer, "FILES %s  PAD %s  RAW %02X %02X %04X #%u", g_Ps2FilesOk ? "OK" : "?", padText,
                    (g_Ps2PadRaw >> 24) & 0xff, (g_Ps2PadRaw >> 16) & 0xff, g_Ps2PadRaw & 0xffff, g_Ps2PadReads);
            ZunVec3 statusPos;
            statusPos.x = 8.0f;
            statusPos.y = 8.0f;
            statusPos.z = 0.0f;
            u32 savedColor = g_AsciiManager.color;
            g_AsciiManager.color = 0xffffffff;
            // The panel shows this line itself. With the panel off it only appears when the files or the pad failed,
            // so a controller that does not work still tells why.
            const bool statusProblem = !g_Ps2FilesOk || (g_Ps2PadInit != 3 && g_Ps2PadInit != 4);
            if (!g_Ps2DiagOn && statusProblem)
                g_AsciiManager.AddString(&statusPos, s_StatusBuffer);
#ifdef TH07_PS2_TECHDEMO
            // Demo build: the stage frame, to compare two builds at the same point of a replay. Inside the play area
            // and below the panel: at the end of the status line it was off screen, and the demo build does not redraw
            // the border outside the play area, where a changing number would smear.
            char frameText[16];
            snprintf(frameText, sizeof(frameText), "F%d", (int)g_GameManager.framesThisStage);
            ZunVec3 framePos;
            framePos.x = 40.0f;
            framePos.y = 362.0f; // below the last panel line (24 + 14 * 23)
            framePos.z = 0.0f;
            g_AsciiManager.AddString(&framePos, frameText);
#endif
            g_AsciiManager.color = savedColor;
        }
        // R3 toggles the panel on the rising edge. Bits 0x30000 mark "no pad data this frame", so they must not count.
        {
            static u32 s_prevHeld = 0;
            const bool padValid = (g_Ps2PadHeld & 0x30000) == 0;
            if (padValid && (g_Ps2PadHeld & 0x0004) && !(s_prevHeld & 0x0004) && (s_prevHeld & 0x30000) == 0)
            {
                g_Ps2DiagPage = (g_Ps2DiagPage + 1) % (PS2_DIAG_PAGES + 1);
                g_Ps2DiagOn = g_Ps2DiagPage != 0;
#ifdef TH07_PS2_AUDIO_PROFILE
                g_Ps2Stall[0] = g_Ps2Stall[1] = Ps2Stall{nullptr, 0};
#ifdef TH07_PS2_AUDIO_PROFILE
                for (u64 &t : g_Ps2LoadTicks)
                    t = 0;
                for (Ps2SpanStat &sp : g_Ps2Spans)
                    sp = Ps2SpanStat{nullptr, 0};
#endif
#ifndef TH07_PS2_NO_BGM_THREAD
                Ps2BgmStatsReset(); g_Ps2FontHits = g_Ps2FontMisses = g_Ps2FontMissUs = g_Ps2FontMaxUs = 0;
#endif
                Ps2AudioStatsReset(); // the audio numbers count from the moment the panel is switched on (or off)
#endif
            }
            s_prevHeld = g_Ps2PadHeld;
        }
#ifdef TH07_PS2_DEVMENU
        Ps2DevMenu();
#endif
        if (g_Ps2DiagOn)
        {
            static char s_Diag[40][100];
#ifdef TH07_PS2_AUDIO_PROFILE
            const int baseLines = 32;
#else
            const int baseLines = 21;
#endif
#ifdef TH07_PS2_HYBRID_FPS
            const int diagLines = baseLines + 2;
#else
            const int diagLines = baseLines;
#endif
            // Up to 24 soft-double "%f" conversions plus mallinfo(): formatted only when the values were refreshed
            // (twice a second), not every frame. The text is still drawn every frame. For an A/B measurement:
            // TH07_PS2_PANEL_EVERY_FRAME formats every frame, as before.
            static u32 s_formatted = ~0u;
#ifdef TH07_PS2_PANEL_EVERY_FRAME
            s_formatted = ~0u;
#endif
            if (s_formatted != g_Ps2DiagStamp)
            {
                s_formatted = g_Ps2DiagStamp;
                struct mallinfo mi = mallinfo();
                const f64 *t = g_Ps2DiagMs;
                // EE estimate: the frame time (1000 / fps) minus the GS time. An estimate, not a measurement.
                const f64 frameMs = g_Ps2DiagFps > 0.0f ? 1000.0 / (f64)g_Ps2DiagFps : 0.0;
                // Parts of the frame that are timed on their own. The rest is what none of the timers cover.
                const f64 untimed = t[PS2_T_RENDER] - t[PS2_T_AUDIO] - t[PS2_T_SNDQUEUE] - t[PS2_T_ANM_FLUSH] -
                                    t[PS2_T_PRESENT] - t[PS2_T_CALC_CHAIN] - t[PS2_T_DRAW_CHAIN];
#ifdef TH07_PS2_HYBRID_FPS
                sprintf(s_Diag[baseLines], "PRES %.1f max %.1f LOGIC %.0f fs %d", g_Ps2Gov.present, g_Ps2Gov.presentMax,
                        g_Ps2Gov.logic, g_Ps2Gov.level);
                sprintf(s_Diag[baseLines + 1], "INTERP %s sw %u fsChg %u CAP30 %s", g_Ps2Gov.interp ? "ON" : "off",
                        g_Ps2Gov.switches, g_Ps2Gov.levelChanges, g_Ps2Gov.presentMax <= 31.5 ? "ok" : "BROKEN");
#endif
                sprintf(s_Diag[0], "FPS %.0f  GS %.2f  EE~ %.1f ms/frame", (f64)g_Ps2DiagFps, g_Ps2DiagGsMs,
                        frameMs - g_Ps2DiagGsMs);
                sprintf(s_Diag[1], "RAM heap used %dK  free %dK", (int)(mi.uordblks / 1024), (int)(mi.fordblks / 1024));
                sprintf(s_Diag[2], "TEX %dK in %u textures   SFX %dK", (int)(g_Ps2TexBytes / 1024), g_Ps2TexCount,
                        (int)(g_Ps2AudioBytes / 1024));
                sprintf(s_Diag[3], "PAD %04X mode %02X reads %u read %.2f ms", g_Ps2PadHeld & 0xffff, g_Ps2PadMode,
                        g_Ps2PadReads, t[PS2_T_PAD]);
                sprintf(s_Diag[20], "TEX binds %u  upload %dK per frame", g_Ps2BindsLastFrame,
                        (int)(g_Ps2UploadLastFrame / 1024));
                // Keep every line under 60 characters: AsciiManager drops longer strings silently.
                sprintf(s_Diag[4], "RENDER %.2f aud %.2f snd %.2f anm %.2f GS %.2f", t[PS2_T_RENDER], t[PS2_T_AUDIO],
                        t[PS2_T_SNDQUEUE], t[PS2_T_ANM_FLUSH], t[PS2_T_PRESENT]);
                sprintf(s_Diag[5], "CALC %.2f  DRAW %.2f  untimed %.2f", t[PS2_T_CALC_CHAIN], t[PS2_T_DRAW_CHAIN],
                        untimed);
                sprintf(s_Diag[6], "CALC callbacks (address, ms/frame):");
                for (int k = 0; k < 6; k++)
                {
                    if (g_Ps2DiagCalcTop[k].fn)
                        sprintf(s_Diag[7 + k], "  %08lX  %.2f", (unsigned long)(uintptr_t)g_Ps2DiagCalcTop[k].fn,
                                g_Ps2DiagCalcTop[k].ms);
                    else
                        sprintf(s_Diag[7 + k], "  -");
                }
#ifdef TH07_PS2_AUDIO_PROFILE
                // Short lines: text right of the play area is not redrawn in the demo build and smears
                const f64 *a = g_Ps2DiagAud;
                sprintf(s_Diag[21], "AUD ask %.2f send %.2f", a[PS2_AUD_ASK], a[PS2_AUD_SEND]);
                sprintf(s_Diag[22], "bgm %.2f sfx %.2f mix %.2f", a[PS2_AUD_BGM], a[PS2_AUD_SFX],
                        a[PS2_AUD_MIX] - a[PS2_AUD_BGM] - a[PS2_AUD_SFX]);
                sprintf(s_Diag[23], "anm %.2f GS %.2f", t[PS2_T_ANM_FLUSH], t[PS2_T_PRESENT]);
                sprintf(s_Diag[24], "Q min %d EMPTY %u gap %u ms P%d/%d", g_Ps2AudQMin == 0x7fffffff ? -1 : g_Ps2AudQMin,
                        g_Ps2AudUnder, g_Ps2AudGapMaxMs, g_Ps2AudMainPrio, g_Ps2AudPrio);
                {
                    const f64 msTick = 1000.0 / (f64)SDL_GetPerformanceFrequency();
                    sprintf(s_Diag[25], "LONGEST calc %08lX %.0f ms", (unsigned long)(uintptr_t)g_Ps2Stall[0].fn,
                            (f64)g_Ps2Stall[0].ticks * msTick);
                    sprintf(s_Diag[26], "LONGEST draw %08lX %.0f ms", (unsigned long)(uintptr_t)g_Ps2Stall[1].fn,
                            (f64)g_Ps2Stall[1].ticks * msTick);
                    const f64 ld = 1000.0 / (f64)kBUSCLK;
#ifndef TH07_PS2_NO_BGM_THREAD
                    {
                        u32 rd, mx, tot, wt;
                        int dp, ds; u32 dl;
                        Ps2BgmDiag(&dp, &ds, &dl);
                        Ps2BgmStats(&rd, &mx, &tot, &wt);
                        sprintf(s_Diag[27], "BGM n %u w %u 1st %u q %uK rp %d st %d lp %u", rd, wt, Ps2BgmFirstMs(), Ps2BgmQueuedKB(), dp, ds, dl);
                    }
#else
                    sprintf(s_Diag[27], "bgm read max %u us", g_Ps2AudBgmMaxUs);
#endif
                    for (int k = 0; k < 4; k++)
                        sprintf(s_Diag[28 + k], "%.13s %.0f  %.13s %.0f",
                                g_Ps2Spans[2 * k].name ? g_Ps2Spans[2 * k].name : "-", (f64)g_Ps2Spans[2 * k].ticks * ld,
                                g_Ps2Spans[2 * k + 1].name ? g_Ps2Spans[2 * k + 1].name : "-",
                                (f64)g_Ps2Spans[2 * k + 1].ticks * ld);
                }
#endif
                snprintf(s_Diag[34], sizeof(s_Diag[34]), "%s", s_StatusBuffer);
                snprintf(s_Diag[35], sizeof(s_Diag[35]), "COUNTER %s", g_FpsCounterBuffer);
#ifdef TH07_PS2_AUDIO_PROFILE
                {
                    const unsigned *b = g_Ps2BootMs;
                    snprintf(s_Diag[36], sizeof(s_Diag[36]), "scr %u pad %u cfg %u gfx %u snd %u", b[1], b[2], b[3], b[4],
                             b[5]);
                    snprintf(s_Diag[37], sizeof(s_Diag[37]), "reg %u dat@%u sfx %u-%u txt %u rdy %u", b[6], b[7], b[8],
                             b[9], b[10], b[11]);
                    snprintf(s_Diag[38], sizeof(s_Diag[38]), "FONT cache miss %u slowest %u ms", g_Ps2FontMisses,
                             g_Ps2FontMaxUs / 1000);
                }
#endif
                sprintf(s_Diag[13], "DRAW callbacks (address, ms/frame):");
                for (int k = 0; k < 6; k++)
                {
                    if (g_Ps2DiagDrawTop[k].fn)
                        sprintf(s_Diag[14 + k], "  %08lX  %.2f", (unsigned long)(uintptr_t)g_Ps2DiagDrawTop[k].fn,
                                g_Ps2DiagDrawTop[k].ms);
                    else
                        sprintf(s_Diag[14 + k], "  -");
                }
            }
            // Pages, so nothing runs off the bottom of the screen. R3 steps 1 -> 2 -> 3 -> off.
            static const short kPageVideo[] = {34, 35, 0, 1, 2, 3, 20, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, -1};
#ifdef TH07_PS2_AUDIO_PROFILE
#ifdef TH07_PS2_HYBRID_FPS
            static const short kPageAudio[] = {21, 22, 24, 27, 25, 26, 32, 33, -1};
#else
            static const short kPageAudio[] = {21, 22, 24, 27, 25, 26, -1};
#endif
            static const short kPageLoad[] = {28, 29, 30, 31, 38, 36, 37, -1};
            static const short *const kPages[PS2_DIAG_PAGES] = {kPageVideo, kPageAudio, kPageLoad};
            static const char *const kTitles[PS2_DIAG_PAGES] = {"R3 1/3 VIDEO AND SYSTEM", "R3 2/3 AUDIO AND MUSIC",
                                                                "R3 3/3 LOADING AND BOOT"};
#else
            static const short *const kPages[PS2_DIAG_PAGES] = {kPageVideo};
            static const char *const kTitles[PS2_DIAG_PAGES] = {"R3 VIDEO AND SYSTEM"};
#endif
            (void)diagLines;
            int page = g_Ps2DiagPage - 1;
            if (page < 0)
                page = 0;
            if (page >= PS2_DIAG_PAGES)
                page = PS2_DIAG_PAGES - 1;
            ZunVec3 diagPos;
            diagPos.z = 0.0f;
            diagPos.x = 8.0f;
            diagPos.y = 8.0f;
            const u32 savedDiagColor = g_AsciiManager.color;
            g_AsciiManager.color = 0xffffff55; // page title in yellow
            g_AsciiManager.AddString(&diagPos, kTitles[page]);
            g_AsciiManager.color = savedDiagColor;
            int row = 0;
            for (const short *ix = kPages[page]; *ix >= 0; ix++, row++)
            {
                diagPos.x = 8.0f;
                diagPos.y = 24.0f + 14.0f * row;
                g_AsciiManager.AddString(&diagPos, s_Diag[*ix]);
            }
        }
#endif
        if (g_GameManager.replay && g_GameManager.notInMenu)
        {
            replayFpsCounterPos.x = 384.0f;
            replayFpsCounterPos.y = 448.0f;
            replayFpsCounterPos.z = 0.0f;
            if (g_Supervisor.isFpsBad)
            {
                g_AsciiManager.color = 0xffff4040;
            }
            else
            {
                g_AsciiManager.color = 0xffffffd0;
            }
            g_AsciiManager.AddString(&replayFpsCounterPos, g_ReplayFpsBuffer);
            g_AsciiManager.color = 0xffffffff;
        }
    }
}

void ZunTimer::Increment(i32 value)
{
    if (g_Supervisor.forceIntegerTimer)
    {
        this->current++;
        this->subFrame = 0.0f;
        this->previous = -999;
    }
    if (g_Supervisor.effectiveFramerateMultiplier > 0.99f)
    {
        this->current = this->current + value;
    }
    else
    {
        if (value < 0)
        {
            Decrement(-value);
        }
        else
        {
            this->previous = this->current;
            this->subFrame =
                (f32)value * g_Supervisor.effectiveFramerateMultiplier + this->subFrame;
            while (this->subFrame >= 1.0f)
            {
                this->current = this->current + 1;
                this->subFrame = this->subFrame - 1.0f;
            }
        }
    }
}

void ZunTimer::Decrement(i32 value)
{
    if (g_Supervisor.forceIntegerTimer)
    {
        this->current--;
        this->subFrame = 0.0f;
        this->previous = -999;
    }
    if (g_Supervisor.effectiveFramerateMultiplier > 0.99f)
    {
        this->current = this->current - value;
    }
    else
    {
        if (value < 0)
        {
            Increment(-value);
        }
        else
        {
            this->previous = this->current;
            this->subFrame =
                this->subFrame - (f32)value * g_Supervisor.effectiveFramerateMultiplier;
            while (this->subFrame < 0.0f)
            {
                this->current--;
                this->subFrame = this->subFrame + 1.0f;
            }
        }
    }
}

void Supervisor::TickTimer(i32 *frames, f32 *subframes)
{
    if (this->effectiveFramerateMultiplier <= 0.99f)
    {
        *subframes = *subframes + this->effectiveFramerateMultiplier;
        if (*subframes >= 1.0f)
        {
            *frames = *frames + 1;
            *subframes = *subframes - 1.0f;
        }
    }
    else
    {
        *frames = *frames + 1;
    }
}

i32 Supervisor::TakeSnapshot(const char *filename)
{
    u8 *pixels = new u8[640 * 480 * 4];
    this->gfxDevice->ReadPixels(0, 0, 640, 480, pixels);

    SDL_Surface *surf =
        SDL_CreateRGBSurfaceWithFormatFrom(pixels, 640, 480, 32, 640 * 4, SDL_PIXELFORMAT_RGBA32);

    SDL_SaveBMP(surf, filename);
    SDL_FreeSurface(surf);
    delete[] pixels;
    return 0;
}

ZunResult Supervisor::LoadConfig(const char *configFilename)
{
    i32 bgmData[4];
    FILE *bgm;
    i32 bgm2Data[4];
    FILE *bgm2;
    u32 *configFile;

    memset(&g_Supervisor.cfg, 0, sizeof(GameConfiguration));
    configFile = (u32 *)FileSystem::OpenFile((char *)configFilename, 1);
    if (!configFile)
    {
        g_GameErrorContext.Log("コンフィグデータが見つからないので初期化しました\n");
    init:
        g_Supervisor.cfg.lifeCount = 2;
        g_Supervisor.cfg.bombCount = 3;
        g_Supervisor.cfg.colorMode16bit = 255;
        g_Supervisor.cfg.version = 0x70002;
        g_Supervisor.cfg.padAxisX = 600;
        g_Supervisor.cfg.padAxisY = 600;
        bgm2 = fopen("./thbgm.dat", "rb");
        if (bgm2)
        {
            fread(bgm2Data, 16, 1, bgm2);
            fclose(bgm2);
            if (bgm2Data[0] != 0x5641575a || bgm2Data[1] != 1 || bgm2Data[2] != 0x700)
            {
                g_GameErrorContext.Fatal("BGM データのバージョンが違います\n");
                return ZUN_ERROR;
            }
            g_Supervisor.cfg.musicMode = MUSIC_WAV;
        }
        else
        {
            g_Supervisor.cfg.musicMode = MUSIC_MIDI;
            Supervisor::DebugPrint("wave データが無いので、midi にします\n");
        }
        g_Supervisor.cfg.playSounds = 1;
        g_Supervisor.cfg.defaultDifficulty = (u8)DIFF_NORMAL;
        g_Supervisor.cfg.windowed = 0;
        g_Supervisor.cfg.frameskipConfig = 0;
        g_Supervisor.cfg.controllerMapping = g_ControllerMapping;
        g_Supervisor.cfg.effectQuality = QUALITY_BEAUTIFUL;
        g_Supervisor.cfg.slowMode = 0;
        g_Supervisor.cfg.shotSlow = 1;
    }
    else
    {
        g_Supervisor.cfg = *(GameConfiguration *)configFile;
        free(configFile);

        bgm = fopen("./thbgm.dat", "rb");
        if (bgm)
        {
            fread(bgmData, 16, 1, bgm);
            fclose(bgm);
            if (bgmData[0] != 0x5641575a || bgmData[1] != 1 || bgmData[2] != 0x700)
            {
                g_GameErrorContext.Fatal("BGM データのバージョンが違います\n");
                return ZUN_ERROR;
            }
        }
        if (!(g_Supervisor.cfg.lifeCount < 5 && g_Supervisor.cfg.bombCount < 4 &&
              g_Supervisor.cfg.colorMode16bit < 2 && g_Supervisor.cfg.musicMode < 3 &&
              g_Supervisor.cfg.defaultDifficulty < 6 && g_Supervisor.cfg.playSounds < 2 &&
              g_Supervisor.cfg.windowed < 2 && g_Supervisor.cfg.frameskipConfig < 3 &&
              g_Supervisor.cfg.effectQuality < 3 && g_Supervisor.cfg.slowMode < 2 &&
              g_Supervisor.cfg.shotSlow < 2 && g_Supervisor.cfg.version == 0x70002 &&
              g_LastFileSize == sizeof(GameConfiguration)))
        {
            g_GameErrorContext.Log("コンフィグデータが異常でしたので再初期化しました\n");
            goto init;
        }
#if defined(__PS2__) && !defined(TH07_PS2_FIXED_PAD)
        Ps2PadSanitizeMapping(g_Supervisor.cfg.controllerMapping); // an old config holds PC button numbers
#endif
        g_ControllerMapping = g_Supervisor.cfg.controllerMapping;
    }
    g_Supervisor.cfg.colorAddEmulation = 1;
#ifdef TH07_PS2_FRAMESKIP
    // The game's own frame skip (0, 1 or 2): 1 draws every 2nd frame while the logic still runs 60 times a second,
    // so the speed is unchanged and the picture is a steady 30. Not set by default. The value is part of cfg, so a
    // replay recorded with another value is not written (ReplayManager compares cfg).
    g_Supervisor.cfg.frameskipConfig = TH07_PS2_FRAMESKIP;
#endif
    if (this->cfg.noVertexBuffers)
    {
        g_GameErrorContext.Log("頂点バッファの使用を抑制します\n");
    }
    if (this->cfg.disableFog)
    {
        g_GameErrorContext.Log("フォグの使用を抑制します\n");
    }
    if (this->cfg.use16BitTextures)
    {
        g_GameErrorContext.Log("16Bit のテクスチャの使用を強制します\n");
    }
    if (this->IsClearingBackbuffer())
    {
        g_GameErrorContext.Log("バックバッファの消去を強制します\n");
    }
    if (this->cfg.disableItemDrawAroundPlayfield)
    {
        g_GameErrorContext.Log("ゲーム周りのアイテムの描画を抑制します\n");
    }
    if (this->cfg.disableGouraud)
    {
        g_GameErrorContext.Log("グーローシェーディングを抑制します\n");
    }
    if (this->cfg.disableZBuffer)
    {
        g_GameErrorContext.Log("デプステストを抑制します\n");
    }
    this->vsyncDisabled = FALSE;
    this->cfg.unused = 0;
    if (this->cfg.disableTextureBlend)
    {
        g_GameErrorContext.Log("テクスチャの色合成を抑制しますn");
    }
    if (this->cfg.windowed)
    {
        g_GameErrorContext.Log("ウィンドウモードで起動します\n");
    }
    if (this->cfg.forceReferenceRender)
    {
        g_GameErrorContext.Log("リファレンスラスタライザを強制します\n");
    }
    if (this->cfg.disableDinput)
    {
        g_GameErrorContext.Log("パッド、キーボードの入力に DirectInput を使用しません\n");
    }

    this->cfg.redrawEveryFrame = 1;
    if (this->cfg.redrawEveryFrame)
    {
        g_GameErrorContext.Log("画面周りを毎回描画します\n");
    }
#ifdef __PS2__
    this->cfg.preloadBgm = 0; // BGM is streamed from the archive: preloading a whole track would eat the 11 MB heap
#endif
    if (this->cfg.preloadBgm)
    {
        g_GameErrorContext.Log("ＢＧＭをメモリに読み込みます\n");
    }
    if (this->cfg.disableVsync)
    {
        g_GameErrorContext.Log("垂直同期を取りません\n");
        g_Supervisor.vsyncDisabled = TRUE;
    }
    if (FileSystem::WriteDataToFile(configFilename, &g_Supervisor.cfg, sizeof(GameConfiguration)))
    {
        g_GameErrorContext.Fatal("ファイルが書き出せません %s\n", configFilename);
        g_GameErrorContext.Fatal("フォルダが書込み禁止属性になっているか、ディスクがいっぱいいっぱ"
                                 "いになってませんか？\n");
        return ZUN_ERROR;
    }

    return ZUN_SUCCESS;
}

i32 Supervisor::LoadAudio(i32 idx, const char *path)
{
    char pathbuf[256];
    char *pathext;

    if (g_Supervisor.cfg.musicMode == MUSIC_MIDI)
    {
        if (g_Supervisor.midiOutput)
        {
            g_Supervisor.midiOutput->ReadFileData(idx, path);
        }
        return 0;
    }
    else
    {
        if (g_Supervisor.cfg.musicMode == MUSIC_WAV)
        {
            strcpy(pathbuf, path);

            pathext = strrchr(pathbuf, '.');
            if (!pathext)
            {
                return 1;
            }

            pathext[1] = 'w';
            pathext[2] = 'a';
            pathext[3] = 'v';
            g_SoundPlayer.PushCommand(AUDIO_PRELOAD, idx, pathbuf);
        }
        return 1;
    }
}

ZunResult Supervisor::PlayLoadedAudio(i32 idx)
{
    if (g_Supervisor.cfg.musicMode == MUSIC_MIDI)
    {
        if (g_Supervisor.midiOutput)
        {
            g_Supervisor.midiOutput->PlayLoaded(idx);
        }
        return ZUN_SUCCESS;
    }
    if (g_Supervisor.cfg.musicMode == MUSIC_WAV)
    {
        if (g_Supervisor.cfg.preloadBgm)
        {
            g_SoundPlayer.PushCommand(AUDIO_SHUTDOWN, 0, "dummy");
        }
        g_SoundPlayer.PushCommand(AUDIO_START, idx, "dummy");
    }
    return ZUN_SUCCESS;
}

ZunResult Supervisor::PlayAudio(const char *path)
{
    char pathBuf[256];
    char *pathExt;

    if (g_Supervisor.cfg.musicMode == MUSIC_MIDI)
    {
        if (g_Supervisor.midiOutput)
        {
            g_Supervisor.midiOutput->Play(path);
        }
    }
    else
    {
        if (g_Supervisor.cfg.musicMode == MUSIC_WAV)
        {
            strcpy(pathBuf, path);
            pathExt = strrchr(pathBuf, '.');
            if (!pathExt)
            {
                return ZUN_ERROR;
            }

            pathExt[1] = 'w';
            pathExt[2] = 'a';
            pathExt[3] = 'v';
            g_SoundPlayer.PushCommand(AUDIO_START, -1, pathBuf);
        }
        else
        {
            return ZUN_ERROR;
        }
    }
    return ZUN_SUCCESS;
}

ZunResult Supervisor::StopAudio()
{
    if (g_Supervisor.cfg.musicMode == MUSIC_MIDI)
    {
        if (g_Supervisor.midiOutput)
        {
            g_Supervisor.midiOutput->StopPlayback();
        }
    }
    else
    {
        if (g_Supervisor.cfg.musicMode == MUSIC_WAV)
        {
            if (g_Supervisor.cfg.preloadBgm)
            {
                g_SoundPlayer.PushCommand(AUDIO_SHUTDOWN, 0, "dummy");
            }
            else
            {
                g_SoundPlayer.PushCommand(AUDIO_STOP, 0, "dummy");
            }
        }
        else
        {
            return ZUN_ERROR;
        }
    }
    return ZUN_SUCCESS;
}

i32 Supervisor::FadeOutMusic(f32 musicFadeFrames)
{
    f32 effectiveFadeFrames;

    if (g_Supervisor.cfg.musicMode == MUSIC_MIDI)
    {
        if (g_Supervisor.midiOutput)
        {
            g_Supervisor.midiOutput->SetFadeOut(1000.0f * musicFadeFrames);
        }
    }
    else
    {
        if (g_Supervisor.cfg.musicMode == MUSIC_WAV)
        {
            if (this->effectiveFramerateMultiplier == 0.0f)
            {
                effectiveFadeFrames = musicFadeFrames;
            }
            else if (this->effectiveFramerateMultiplier > 1.0f)
            {
                effectiveFadeFrames = musicFadeFrames;
            }
            else
            {
                effectiveFadeFrames = musicFadeFrames / this->effectiveFramerateMultiplier;
            }
            g_SoundPlayer.PushCommand(AUDIO_FADEOUT, effectiveFadeFrames, "");
        }
        else
        {
            return -1;
        }
    }
    return 0;
}

i32 Supervisor::IsSlowMode()
{
    return g_GameManager.defaultCfg != NULL && g_GameManager.defaultCfg->slowMode;
}

i32 Supervisor::EnableFog()
{
    g_AnmManager->Flush();
    if (this->fogEnabled != TRUE)
    {
        this->fogEnabled = TRUE;
        g_Supervisor.gfxDevice->Enable(CAPS_FOG);
        return 1;
    }

    return 0;
}

i32 Supervisor::DisableFog()
{
#ifdef __PS2__
    if (!this->fogEnabled)
    {
        // Fog already off: nothing changes, so the anm batch need not be submitted here (DrawPopups calls this every frame)
        return 0;
    }
#endif
    g_AnmManager->Flush();
    if (this->fogEnabled)
    {
        this->fogEnabled = FALSE;
        g_Supervisor.gfxDevice->Disable(CAPS_FOG);
        return 1;
    }

    return 0;
}

void Supervisor::UpdateStartupTime()
{
    u32 timeSinceStartup;
    u64 time;

    time = SDL_GetTicks64();
    if (time < this->lastTotalPlayTimeUpdate)
    {
        this->lastTotalPlayTimeUpdate = 0;
    }
    timeSinceStartup = time - this->lastTotalPlayTimeUpdate;
    g_GameManager.plst.totalHours += timeSinceStartup / 3600000;
    timeSinceStartup %= 3600000;
    g_GameManager.plst.totalMinutes += timeSinceStartup / 60000;
    timeSinceStartup %= 60000;
    g_GameManager.plst.totalSeconds += timeSinceStartup / 1000;
    timeSinceStartup %= 1000;
    g_GameManager.plst.totalMilliseconds += timeSinceStartup;
    if (g_GameManager.plst.totalMilliseconds >= 1000)
    {
        g_GameManager.plst.totalSeconds += g_GameManager.plst.totalMilliseconds / 1000;
        g_GameManager.plst.totalMilliseconds %= 1000;
    }
    if (g_GameManager.plst.totalSeconds >= 60)
    {
        g_GameManager.plst.totalMinutes += g_GameManager.plst.totalSeconds / 60;
        g_GameManager.plst.totalSeconds %= 60;
    }
    if (g_GameManager.plst.totalMinutes >= 60)
    {
        g_GameManager.plst.totalHours += g_GameManager.plst.totalMinutes / 60;
        g_GameManager.plst.totalMinutes %= 60;
    }
    this->lastTotalPlayTimeUpdate = time;
}

void Supervisor::UpdateTime()
{
    u32 timeSinceLastTime;
    u64 time;

    time = SDL_GetTicks64();
    if (time < this->currentTime)
    {
        this->currentTime = 0;
    }
    timeSinceLastTime = time - this->currentTime;
    g_GameManager.plst.gameHours += timeSinceLastTime / 3600000;
    timeSinceLastTime %= 3600000;
    g_GameManager.plst.gameMinutes += timeSinceLastTime / 60000;
    timeSinceLastTime %= 60000;
    g_GameManager.plst.gameSeconds += timeSinceLastTime / 1000;
    timeSinceLastTime %= 1000;
    g_GameManager.plst.gameMilliseconds += timeSinceLastTime;
    if (g_GameManager.plst.gameMilliseconds >= 1000)
    {
        g_GameManager.plst.gameSeconds += g_GameManager.plst.gameMilliseconds / 1000;
        g_GameManager.plst.gameMilliseconds %= 1000;
    }
    if (g_GameManager.plst.gameSeconds >= 60)
    {
        g_GameManager.plst.gameMinutes += g_GameManager.plst.gameSeconds / 60;
        g_GameManager.plst.gameSeconds %= 60;
    }
    if (g_GameManager.plst.gameMinutes >= 60)
    {
        g_GameManager.plst.gameHours += g_GameManager.plst.gameMinutes / 60;
        g_GameManager.plst.gameMinutes %= 60;
    }
    this->currentTime = time;
}
