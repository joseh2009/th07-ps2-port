#include "PS2GS.hpp"

#include "AnmManager.hpp"
#include "GameErrorContext.hpp"
#include "GameWindow.hpp"
#include "Ps2LoadScreen.hpp"
#include "Supervisor.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <SDL2/SDL_timer.h>
#include <dmaKit.h>
#include <gsInline.h>
#include <gsToolkit.h>
#include <kernel.h>
#include <malloc.h>

#ifndef TH07_PS2_NO_LOAD_SCREEN
static PS2GS *g_LoadSelf = nullptr; // for Ps2LoadScreen, defined further down
#endif

// Framebuffer depth. 16 bit (with dithering) leaves ~1.2 MB more VRAM for textures than 32 bit.
// Build with -DTH07_PS2_CT32 to get a 32 bit framebuffer instead.
#ifdef TH07_PS2_CT32
#define TH07_FB_PSM GS_PSM_CT32
#else
#define TH07_FB_PSM GS_PSM_CT16
#endif

// Texture filter. Bilinear costs the GS extra time on every textured pixel; TH07_PS2_NEAREST_FILTER uses point sampling
// (test build: sprites drawn scaled or rotated look blockier, 1:1 sprites look the same).
#ifdef TH07_PS2_NEAREST_FILTER
#define TH07_PS2_TEX_FILTER GS_FILTER_NEAREST
#else
#define TH07_PS2_TEX_FILTER GS_FILTER_LINEAR
#endif

// Everything is uploaded as RGBA32 (alpha scaled to the GS range 0..128)
#define TH07_TEX_PSM GS_PSM_CT32

// With TH07_PS2_GS_PIPELINE the GS can still be reading last frame's packets, which point at texture memory in EE RAM.
// Wait for it before changing or freeing a texture. Without the pipeline every frame already ends with a finish.
// Render state cache (ApplyRenderState only pushes registers whose value changed). On by default; define
// TH07_PS2_NO_STATE_CACHE to push every register each time, as the port did before.
#ifdef TH07_PS2_NO_STATE_CACHE
#define PS2_STATE_CACHE 0
#else
#define PS2_STATE_CACHE 1
#endif

#ifdef TH07_PS2_GS_PIPELINE
#define PS2_WAIT_FOR_GS() gsKit_finish()
#else
#define PS2_WAIT_FOR_GS() ((void)0)
#endif

size_t g_Ps2TexBytes = 0; // EE RAM held by GS texture copies (read by Ps2HeapLog)
unsigned g_Ps2TexCount = 0;
// Texture work, measured for the R3 panel (item F). "This frame" counts up until SwapBuffers copies it to "last frame".
// Binds: texture binds in batches. Upload: bytes of texel data written into EE RAM (CT16 = 2 bytes, CT32 = 4).
u32 g_Ps2BindsThisFrame = 0, g_Ps2BindsLastFrame = 0;
u32 g_Ps2UploadThisFrame = 0, g_Ps2UploadLastFrame = 0;
// Bumped every time the draw queue is sent to the GS. A texture drawn in the current epoch is still read by queued
// upload packets, so its memory must not be freed or rewritten until the queue has run.
static u32 g_QueueEpoch = 1;
static void Ps2RunQueue(GSGLOBAL *g)
{
    gsKit_queue_exec(g);
    gsKit_finish();
    g_QueueEpoch++;
}
bool g_Ps2TexAllocFailed = false; // set when a texture could not be allocated; AnmManager turns it into a load error
static bool g_Ps2NextTexture16 = false; // one-shot: the next SetTextureImage stores A1B5G5R5 (CT16), half the RAM

void Ps2SetNextTexture16(bool on)
{
    g_Ps2NextTexture16 = on;
}

namespace
{
constexpr int kMaxBatchVerts = 3 * 256;
constexpr f32 kNearW = 0.001f;   // w below this is treated as behind the camera
constexpr f32 kGuardBand = 4.0f; // clip |x|,|y| to 4*w so coordinates stay inside the GS primitive range
constexpr int kMinTexSize = 8;   // the GS upload path needs at least 8x8 texels


// 0..255 (D3D) -> 0..128 (GS, where 128 == 1.0)
inline u8 ToGS(f32 v255)
{
    int v = (int)(v255 * 0.5f + 0.5f);
    return (u8)(v < 0 ? 0 : (v > 128 ? 128 : v));
}

inline u32 PackGS(u32 r, u32 g, u32 b, u32 a8)
{
    u32 a = (a8 + 1) >> 1; // 0..255 -> 0..128
    return r | (g << 8) | (b << 16) | (a << 24);
}

// Expand a `bits` wide channel to 8 bits, replicating the high bits so the maximum maps to 255
inline u32 Expand(u32 v, u32 bits)
{
    switch (bits)
    {
    case 1:
        return v ? 255 : 0;
    case 4:
        return (v << 4) | v;
    case 5:
        return (v << 3) | (v >> 2);
    default: // 6
        return (v << 2) | (v >> 4);
    }
}

inline bool IsIdentity(const ZunMatrix &m)
{
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            if (m.m[i][j] != (i == j ? 1.0f : 0.0f))
                return false;
    return true;
}

// Signed distance to each of the 5 clip planes (>= 0 means inside)
inline f32 PlaneDist(int plane, f32 x, f32 y, f32 w)
{
    switch (plane)
    {
    case 0:
        return w - kNearW;
    case 1:
        return kGuardBand * w - x;
    case 2:
        return kGuardBand * w + x;
    case 3:
        return kGuardBand * w - y;
    default:
        return kGuardBand * w + y;
    }
}

// Same result as std::floor for |v| < 2^30 (screen coordinates after clipping are far smaller). It is a
// truncation plus one compare, so no libm call per vertex on the EE. w >= kNearW keeps v finite here.
inline f32 FloorFast(f32 v)
{
    const int i = (int)v; // truncates toward zero
    return (f32)(i - (v < (f32)i ? 1 : 0));
}

inline u32 OutCode(f32 x, f32 y, f32 w)
{
    u32 code = 0;
    for (int p = 0; p < 5; p++)
        if (PlaneDist(p, x, y, w) < 0.0f)
            code |= 1u << p;
    return code;
}
} // namespace

// ------------------------------------------------------------------------------------------------
// Init / Exit
// ------------------------------------------------------------------------------------------------

ZunGraphics *PS2GS::Init()
{
    PS2GS *self = new PS2GS;

    self->model.Identity();
    self->view.Identity();
    self->projection.Identity();
    self->textureMatrix.Identity();
    self->mvp.Identity();
    self->textures.emplace_back(); // reserve handle 0

    GSGLOBAL *gs = gsKit_init_global_custom(512 * 1024, 128 * 1024);
    if (gs == nullptr)
    {
        delete self;
        return nullptr;
    }
    self->gs = gs;

    gs->Mode = gsKit_check_rom();
    gs->Interlace = GS_INTERLACED;
    gs->Field = GS_FIELD;
    gs->Width = 640;
    gs->Height = (gs->Mode == GS_MODE_PAL) ? 512 : 448;
    gs->PSM = TH07_FB_PSM;
    gs->PSMZ = GS_PSMZ_16S;
    gs->ZBuffering = GS_SETTING_ON;
    gs->DoubleBuffering = GS_SETTING_ON;
    gs->PrimAlphaEnable = GS_SETTING_ON;
    gs->Dithering = GS_SETTING_ON;

    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC, D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);

    gsKit_set_clamp(gs, GS_CMODE_REPEAT);
    gsKit_vram_clear(gs);
    gsKit_init_screen(gs);
    gsKit_TexManager_init(gs);
    gsKit_mode_switch(gs, GS_ONESHOT);

    self->scaleX = (f32)gs->Width / GAME_WINDOW_WIDTH;
    self->scaleY = (f32)gs->Height / GAME_WINDOW_HEIGHT;

    // Boot diagnostic: show dark blue for ~1.5 s. If the screen turns blue and then black, the GS backend works and
    // the problem is further up (e.g. missing data files, see the EE console log).
    // Build with -DTH07_PS2_NO_BOOT_FLASH to disable.
#ifndef TH07_PS2_NO_BOOT_FLASH
    const u64 bootColor = GS_SETREG_RGBAQ(0, 0, 0x50, 0x80, 0);
#else
    const u64 bootColor = GS_SETREG_RGBAQ(0, 0, 0, 0x80, 0);
#endif
    for (int i = 0; i < 2; i++)
    {
        gsKit_clear(gs, bootColor);
        gsKit_queue_exec(gs);
        gsKit_finish();
        gsKit_sync_flip(gs);
    }
#if !defined(TH07_PS2_NO_BOOT_FLASH) && defined(TH07_PS2_NO_LOAD_SCREEN)
    for (int i = 0; i < 90; i++)
        gsKit_vsync_wait();
#endif

#ifndef TH07_PS2_NO_LOAD_SCREEN
    g_LoadSelf = self;
    Ps2LoadScreen(2, "VIDEO");
    Ps2LoadScreen(2, "VIDEO"); // both frame buffers
#endif
    self->clipVerts.reserve(1024);
    self->texBatch.reserve(kMaxBatchVerts);
    self->uvBatch.reserve(kMaxBatchVerts);
    self->flatBatch.reserve(kMaxBatchVerts);

    printf("PS2 GS backend: %dx%d %s, %s framebuffer + 16 bit Z\n", (int)gs->Width, (int)gs->Height,
           gs->Mode == GS_MODE_PAL ? "PAL" : "NTSC", TH07_FB_PSM == GS_PSM_CT32 ? "32 bit" : "16 bit");
    return self;
}

void PS2GS::Exit()
{
    FlushPending();
    PS2_WAIT_FOR_GS();
    for (Tex &t : textures)
        ReleaseTextureMemory(&t);
    textures.clear();
    if (gs)
    {
        gsKit_vram_clear(gs);
        gsKit_deinit_global(gs);
        gs = nullptr;
    }
}

// ------------------------------------------------------------------------------------------------
// Simple state setters
// ------------------------------------------------------------------------------------------------

void PS2GS::SetFogRange(f32 nearPlane, f32 farPlane)
{
    fogNear = nearPlane;
    fogFar = farPlane;
}

void PS2GS::SetFogColor(ZunColor color)
{
    fogColor = color; // fog is not implemented on the GS backend yet (see README-PS2.md)
}

void PS2GS::SetColorOp(TextureOpComponent component, ColorOp op)
{
    FlushPending();
    if (component == COMPONENT_RGB)
        colorOpRgb = op;
    else
        colorOpAlpha = op;
}

void PS2GS::SetTextureFactor(ZunColor factor)
{
    FlushPending();
    textureFactor = factor;
}

void PS2GS::SetTextureArg(TextureArg arg)
{
    FlushPending();
    texArg = arg;
}

void PS2GS::SetTransformMatrix(TransformMatrix type, const ZunMatrix &matrix)
{
    switch (type)
    {
    case MATRIX_MODEL:
        model = matrix;
        mvpDirty = true;
        break;
    case MATRIX_VIEW:
        view = matrix;
        mvpDirty = true;
        break;
    case MATRIX_PROJECTION:
        projection = matrix;
        mvpDirty = true;
        break;
    case MATRIX_TEXTURE:
        textureMatrix = matrix;
        textureMatrixIsIdentity = IsIdentity(matrix);
        break;
    }
}

void PS2GS::SetTextureFilter()
{
    // bilinear filtering with repeat wrapping is always used
}

void PS2GS::GetViewport(ZunViewport &out)
{
    out = viewport;
}

void PS2GS::SetViewport(const ZunViewport &vp)
{
    /* Batched triangles derive their scissor from the viewport at flush time,
       so flush them under the viewport they were submitted with. */
    FlushPending();
    viewport = vp;
}

// The setters below submit the pending batch only when the value really changes. The batch is drawn with the state
// it sees at submit time, so an unchanged value needs no submit. Calls that repeat every frame (DrawPopups) were
// splitting the batch each time.
void PS2GS::Enable(Capabilities cap)
{
    switch (cap)
    {
    case CAPS_BLEND:
        if (blendEnabled)
            return;
        break;
    case CAPS_DEPTH_TEST:
        if (depthTest)
            return;
        break;
    case CAPS_ALPHA_TEST:
        if (alphaTest)
            return;
        break;
    case CAPS_FOG:
        return; // fog is not a GS state here
    }
    FlushPending();
    switch (cap)
    {
    case CAPS_BLEND:
        blendEnabled = true;
        break;
    case CAPS_DEPTH_TEST:
        depthTest = true;
        break;
    case CAPS_ALPHA_TEST:
        alphaTest = true;
        break;
    case CAPS_FOG:
        break;
    }
}

void PS2GS::Disable(Capabilities cap)
{
    switch (cap)
    {
    case CAPS_BLEND:
        if (!blendEnabled)
            return;
        break;
    case CAPS_DEPTH_TEST:
        if (!depthTest)
            return;
        break;
    case CAPS_ALPHA_TEST:
        if (!alphaTest)
            return;
        break;
    case CAPS_FOG:
        return; // fog is not a GS state here
    }
    FlushPending();
    switch (cap)
    {
    case CAPS_BLEND:
        blendEnabled = false;
        break;
    case CAPS_DEPTH_TEST:
        depthTest = false;
        break;
    case CAPS_ALPHA_TEST:
        alphaTest = false;
        break;
    case CAPS_FOG:
        break;
    }
}

// Sprites still waiting in AnmManager's vertex buffer have not reached this backend yet, so FlushPending does not cover
// them: without this they are drawn later with the NEW state. The GLES backend submits them first in these three
// setters, and AnmManager relies on that when a sprite changes blend mode or depth write. Opt-in until it is checked
// on console: define TH07_PS2_BLEND_FLUSH. Risk: more, smaller batches where blend modes alternate (EE and GS time).
static inline void Ps2FlushSprites()
{
#ifdef TH07_PS2_BLEND_FLUSH
    if (g_AnmManager && g_AnmManager->spritesToDraw != 0)
        g_AnmManager->Flush();
#endif
}

void PS2GS::SetBlendMode(BlendMode srcMode, BlendMode dstMode)
{
    if (blendSrc == srcMode && blendDst == dstMode)
        return;
    Ps2FlushSprites();
    FlushPending();
    blendSrc = srcMode;
    blendDst = dstMode;
}

void PS2GS::SetDepthMask(bool enable)
{
    if (depthMask == enable)
        return;
    Ps2FlushSprites();
    FlushPending();
    depthMask = enable;
}

void PS2GS::SetDepthFunc(DepthFunc func)
{
    if (depthFunc == func)
        return;
    Ps2FlushSprites();
    FlushPending();
    depthFunc = func;
}

void PS2GS::SetClearDepth(f32 depth)
{
    clearDepth = depth;
}

void PS2GS::SetClearColor(ZunColor color)
{
    clearRGB[0] = color.bytes.r;
    clearRGB[1] = color.bytes.g;
    clearRGB[2] = color.bytes.b;
}

void PS2GS::SetAlphaTestRef(u8 ref)
{
    if (alphaRef == ref)
        return;
    FlushPending();
    alphaRef = ref;
}

// ------------------------------------------------------------------------------------------------
// GS register helpers
// ------------------------------------------------------------------------------------------------

void PS2GS::PushRegister(u64 data, u64 address)
{
    u64 *p = (u64 *)gsKit_heap_alloc(gs, 1, 16, GIF_AD);
    *p++ = GIF_TAG_AD(1);
    *p++ = GIF_AD;
    *p++ = data;
    *p++ = address;
}

void PS2GS::ApplyRenderState()
{
    // Never let the draw queue overflow: if it is nearly full, kick what we have so far to the GS.
    {
        GSQUEUE *q = gs->CurQueue;
        if ((u8 *)q->pool_max[q->dbuf] - (u8 *)q->pool_cur < 64 * 1024)
        {
            gsKit_queue_exec(gs);
            g_QueueEpoch++;
        }
    }

    // With the state cache a register is pushed only when its key differs from the last push. Without a valid
    // cache (start, after Clear) everything is pushed, as before.
    const bool fresh = !PS2_STATE_CACHE || !stateCacheValid;

    // Blending. GS: Cd' = (A - B) * C + D with A/B/D in {Cs, Cd, 0} and C in {As, Ad, FIX}
    bool blend = blendEnabled;
    int blendSel = 3; // default: Cs * As + Cd * (1 - As)
    if (blendSrc == BLEND_ONE && blendDst == BLEND_NONE)
    {
        blend = false; // replace: the ALPHA register is not used
        blendSel = -1;
    }
    else if (blendSrc == BLEND_ONE && blendDst == BLEND_ONE)
        blendSel = 0; // Cs + Cd
    else if (blendSrc == BLEND_ALPHA && blendDst == BLEND_ONE)
        blendSel = 1; // Cs * As + Cd
    else if (blendSrc == BLEND_ALPHA && blendDst == BLEND_NONE)
        blendSel = 2; // Cs * As
    gs->PrimAlphaEnable = blend ? GS_SETTING_ON : GS_SETTING_OFF;
    if (blendSel >= 0 && (fresh || blendSel != sentBlendSel))
    {
        switch (blendSel)
        {
        case 0:
            gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 2, 2, 1, 0x80), 0);
            break;
        case 1:
            gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 2, 0, 1, 0), 0);
            break;
        case 2:
            gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 2, 0, 2, 0), 0);
            break;
        default:
            gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
            break;
        }
        sentBlendSel = blendSel;
    }

    // Alpha test (alpha is in the 0..128 GS range) + depth test. The GS test state is written as one register.
    const int zTest = (depthTest && depthFunc == DEPTH_FUNC_LEQUAL) ? 2 /*GEQUAL*/ : 1 /*ALWAYS*/;
    gs->Test->ATE = alphaTest ? 1 : 0;
    gs->Test->ATST = 5; // GEQUAL
    gs->Test->AREF = (alphaRef + 1) >> 1;
    gs->Test->AFAIL = 0; // KEEP
    gs->Test->ZTE = 1;
    gs->Test->ZTST = zTest;
    const u32 testKey = (u32)gs->Test->ATE | ((u32)gs->Test->AREF << 1) | ((u32)zTest << 9);
    if (fresh)
        PushRegister(GS_SETREG_TEXA(0, 0, 128), GS_TEXA); // constant, so it is only sent after a reset
    if (fresh || testKey != sentTestKey)
    {
        gsKit_set_test(gs, 0);
        sentTestKey = testKey;
    }

    // The GS Z buffer is inverted (0 = far), written only when depth test is on and the depth mask is set
    const bool zwrite = depthTest && depthMask;
    const u64 zKey = ((u64)(gs->ZBuffer / 8192) << 8) | ((u64)(zwrite ? 1 : 0) << 4) | ((u64)gs->PrimContext & 0xF);
    if (fresh || zKey != sentZKey)
    {
        PushRegister(GS_SETREG_ZBUF(gs->ZBuffer / 8192, gs->PSMZ, zwrite ? 0 : 1), GS_ZBUF_1 + gs->PrimContext);
        sentZKey = zKey;
    }

    // The viewport becomes a scissor rectangle
    int x0 = (int)(viewport.x * scaleX);
    int y0 = (int)(viewport.y * scaleY);
    int x1 = (int)((viewport.x + viewport.width) * scaleX) - 1;
    int y1 = (int)((viewport.y + viewport.height) * scaleY) - 1;
    x0 = std::clamp(x0, 0, (int)gs->Width - 1);
    x1 = std::clamp(x1, x0, (int)gs->Width - 1);
    y0 = std::clamp(y0, 0, (int)gs->Height - 1);
    y1 = std::clamp(y1, y0, (int)gs->Height - 1);
    const u64 scissorKey = (u64)x0 | ((u64)x1 << 12) | ((u64)y0 << 24) | ((u64)y1 << 36);
    if (fresh || scissorKey != sentScissorKey)
    {
        gsKit_set_scissor(gs, GS_SETREG_SCISSOR(x0, x1, y0, y1));
        sentScissorKey = scissorKey;
    }

    stateCacheValid = PS2_STATE_CACHE != 0;
}


// ------------------------------------------------------------------------------------------------
// Start-up loading screen (BIOS style). Drawn straight into the GS with a built-in 5x7 font, so it works before the
// game has any texture or text loaded. TH07_PS2_NO_LOAD_SCREEN removes it.
// ------------------------------------------------------------------------------------------------
#ifndef TH07_PS2_NO_LOAD_SCREEN
static bool g_LoadScreenDone = false;
static bool g_LoadOverlay = false; // true: draw the bar over the game's own loading image instead of a black screen

// 5x7 glyphs, one byte per column (bit 0 = top row), ASCII 0x20..0x5A
static const unsigned char kGlyph[59][5] = {
    {0, 0, 0, 0, 0}, {0, 0, 0x5F, 0, 0}, {0, 7, 0, 7, 0}, {0x14, 0x7F, 0x14, 0x7F, 0x14}, {0x24, 0x2A, 0x7F, 0x2A, 0x12},
    {0x23, 0x13, 8, 0x64, 0x62}, {0x36, 0x49, 0x56, 0x20, 0x50}, {0, 8, 7, 3, 0}, {0, 0x1C, 0x22, 0x41, 0},
    {0, 0x41, 0x22, 0x1C, 0}, {0x2A, 0x1C, 0x7F, 0x1C, 0x2A}, {8, 8, 0x3E, 8, 8}, {0, 0x80, 0x70, 0x30, 0},
    {8, 8, 8, 8, 8}, {0, 0, 0x60, 0x60, 0}, {0x20, 0x10, 8, 4, 2}, {0x3E, 0x51, 0x49, 0x45, 0x3E},
    {0, 0x42, 0x7F, 0x40, 0}, {0x72, 0x49, 0x49, 0x49, 0x46}, {0x21, 0x41, 0x49, 0x4D, 0x33},
    {0x18, 0x14, 0x12, 0x7F, 0x10}, {0x27, 0x45, 0x45, 0x45, 0x39}, {0x3C, 0x4A, 0x49, 0x49, 0x31},
    {0x41, 0x21, 0x11, 9, 7}, {0x36, 0x49, 0x49, 0x49, 0x36}, {0x46, 0x49, 0x49, 0x29, 0x1E}, {0, 0, 0x14, 0, 0},
    {0, 0x40, 0x34, 0, 0}, {0, 8, 0x14, 0x22, 0x41}, {0x14, 0x14, 0x14, 0x14, 0x14}, {0, 0x41, 0x22, 0x14, 8},
    {2, 1, 0x59, 9, 6}, {0x3E, 0x41, 0x5D, 0x59, 0x4E}, {0x7C, 0x12, 0x11, 0x12, 0x7C}, {0x7F, 0x49, 0x49, 0x49, 0x36},
    {0x3E, 0x41, 0x41, 0x41, 0x22}, {0x7F, 0x41, 0x41, 0x41, 0x3E}, {0x7F, 0x49, 0x49, 0x49, 0x41},
    {0x7F, 9, 9, 9, 1}, {0x3E, 0x41, 0x41, 0x51, 0x73}, {0x7F, 8, 8, 8, 0x7F}, {0, 0x41, 0x7F, 0x41, 0},
    {0x20, 0x40, 0x41, 0x3F, 1}, {0x7F, 8, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40},
    {0x7F, 2, 0x1C, 2, 0x7F}, {0x7F, 4, 8, 0x10, 0x7F}, {0x3E, 0x41, 0x41, 0x41, 0x3E}, {0x7F, 9, 9, 9, 6},
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 9, 0x19, 0x29, 0x46}, {0x26, 0x49, 0x49, 0x49, 0x32}, {3, 1, 0x7F, 1, 3},
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, {0x1F, 0x20, 0x40, 0x20, 0x1F}, {0x3F, 0x40, 0x38, 0x40, 0x3F},
    {0x63, 0x14, 8, 0x14, 0x63}, {3, 4, 0x78, 4, 3}, {0x61, 0x59, 0x49, 0x4D, 0x43}};

static u64 LsColor(int r, int g, int b)
{
    return GS_SETREG_RGBAQ(r, g, b, 0x80, 0);
}

static void LsRect(GSGLOBAL *gs, float x1, float y1, float x2, float y2, u64 c)
{
    const float sx = (float)gs->Width / 640.0f, sy = (float)gs->Height / 448.0f;
    gsKit_prim_sprite(gs, x1 * sx, y1 * sy, x2 * sx, y2 * sy, 0, c);
}

// width of a string in 640x448 units
static int LsTextWidth(const char *t, int scale)
{
    return (int)strlen(t) * 6 * scale - scale;
}

static void LsText(GSGLOBAL *gs, int x, int y, int scale, u64 c, const char *t)
{
    for (; *t; t++, x += 6 * scale)
    {
        int ch = (unsigned char)*t;
        if (ch >= 'a' && ch <= 'z')
            ch -= 32;
        if (ch < 0x20 || ch > 0x5A)
            ch = '?';
        const unsigned char *g = kGlyph[ch - 0x20];
        for (int row = 0; row < 7; row++)
        {
            int col = 0;
            while (col < 5)
            {
                if (!(g[col] & (1 << row)))
                {
                    col++;
                    continue;
                }
                int e = col;
                while (e < 5 && (g[e] & (1 << row)))
                    e++;
                LsRect(gs, (float)(x + col * scale), (float)(y + row * scale), (float)(x + e * scale),
                       (float)(y + (row + 1) * scale), c);
                col = e;
            }
        }
    }
}

void Ps2LoadScreen(int percent, const char *label)
{
    PS2GS *self = g_LoadSelf;
    if (!self || g_LoadScreenDone || !self->gs)
        return;
    if (percent >= 100)
    {
        g_LoadScreenDone = true; // after this the game draws its own frames (and the bar is gone)
        g_LoadOverlay = false;
        percent = 100;
    }
    if (percent < 0)
        percent = 0;
    GSGLOBAL *gs = self->gs;

    gsKit_set_scissor(gs, GS_SCISSOR_RESET);
    gs->Test->ATE = 0;
    gs->Test->ZTST = 1; // ALWAYS
    gsKit_set_test(gs, 0);
    if (!g_LoadOverlay)
        gsKit_clear(gs, LsColor(0, 0, 0));

    // Compact bar in the lower left corner (BIOS style): step name on the left, percentage on the right. The filled part
    // is a blue gradient that changes colour as the load advances (blue -> cyan -> green).
    const int bx = 12, by = 412, bw = 240, bh = 26;
    LsRect(gs, (float)bx, (float)by, (float)(bx + bw), (float)(by + bh), LsColor(0xC0, 0xC0, 0xC0)); // frame
    LsRect(gs, (float)(bx + 2), (float)(by + 2), (float)(bx + bw - 2), (float)(by + bh - 2), LsColor(0, 0, 0x18));
    const int fw = (bw - 4) * percent / 100;
    const int cols = 59; // vertical slices (4 px each), so the fill fades from dark on the left to bright on the right
    const int sw = (bw - 4) / cols;
    for (int i = 0; i < cols; i++)
    {
        const int x0 = i * sw;
        if (x0 >= fw)
            break;
        const int x1 = (x0 + sw > fw) ? fw : x0 + sw;
        const int t = percent * 255 / 100;              // overall progress decides the hue
        const int k = 64 + i * 191 / (cols - 1);        // brightness rises along the bar
        const int r = 0;
        const int g = (t < 128 ? t * 2 : 255) * k / 255; // blue -> cyan
        const int bl = (t < 128 ? 255 : 255 - (t - 128) * 2) * k / 255; // cyan -> green
        LsRect(gs, (float)(bx + 2 + x0), (float)(by + 2), (float)(bx + 2 + x1), (float)(by + bh - 2),
               LsColor(r, g, bl < 40 ? 40 : bl));
        // glossy top half
        LsRect(gs, (float)(bx + 2 + x0), (float)(by + 2), (float)(bx + 2 + x1), (float)(by + bh / 2),
               LsColor(r + 0x18, g + 0x18 > 255 ? 255 : g + 0x18, (bl < 40 ? 40 : bl) + 0x18 > 255 ? 255 : (bl < 40 ? 40 : bl) + 0x18));
    }
    char pct[16];
    snprintf(pct, sizeof(pct), "%d%%", percent);
    // text with a 1 px dark shadow so it reads over both the dark and the filled part
    const int ty = by + (bh - 14) / 2;
    const char *lb = label ? label : "LOADING";
    LsText(gs, bx + 11, ty + 1, 2, LsColor(0, 0, 0), lb);
    LsText(gs, bx + 10, ty, 2, LsColor(0xFF, 0xFF, 0xFF), lb);
    LsText(gs, bx + bw - 10 - LsTextWidth(pct, 2) + 1, ty + 1, 2, LsColor(0, 0, 0), pct);
    LsText(gs, bx + bw - 10 - LsTextWidth(pct, 2), ty, 2, LsColor(0xFF, 0xFF, 0xFF), pct);

    gsKit_queue_exec(gs);
    gsKit_finish();
    gsKit_sync_flip(gs);
    self->stateCacheValid = false; // the draws above wrote TEST/ZBUF/SCISSOR behind the render state cache
}

void Ps2LoadScreenOverlay()
{
    g_LoadScreenDone = false; // re-arm for stage / menu loads
    g_LoadOverlay = true;
}
#else
void Ps2LoadScreen(int, const char *) {}
void Ps2LoadScreenOverlay() {}
#endif

void PS2GS::Clear(u32 clearBits)
{
    FlushPending();
    if (clearBits & CLEAR_COLOR_BUFFER)
    {
        // gsKit_clear() fills colour and writes Z = 0 (the far plane); make sure Z writes are enabled
        gsKit_set_scissor(gs, GS_SCISSOR_RESET);
        PushRegister(GS_SETREG_ZBUF(gs->ZBuffer / 8192, gs->PSMZ, 0), GS_ZBUF_1 + gs->PrimContext);
        gs->Test->ATE = 0;
        gsKit_clear(gs, GS_SETREG_RGBAQ(clearRGB[0] >> 1, clearRGB[1] >> 1, clearRGB[2] >> 1, 0x80, 0));
    }
    else if (clearBits & CLEAR_DEPTH_BUFFER)
    {
        // Depth only: draw a full screen sprite at Z = 0 with every colour channel masked out
        const u64 fbp = gs->ScreenBuffer[gs->ActiveBuffer & 1] / 8192;
        gsKit_set_scissor(gs, GS_SCISSOR_RESET);
        PushRegister(GS_SETREG_FRAME(fbp, gs->Width / 64, gs->PSM, 0xFFFFFFFF), GS_FRAME_1 + gs->PrimContext);
        PushRegister(GS_SETREG_ZBUF(gs->ZBuffer / 8192, gs->PSMZ, 0), GS_ZBUF_1 + gs->PrimContext);
        gs->Test->ATE = 0;
        gs->Test->ZTST = 1; // ALWAYS
        gsKit_set_test(gs, 0);
        gsKit_prim_sprite(gs, 0, 0, gs->Width, gs->Height, 0, GS_SETREG_RGBAQ(0, 0, 0, 0x80, 0));
        PushRegister(GS_SETREG_FRAME(fbp, gs->Width / 64, gs->PSM, 0), GS_FRAME_1 + gs->PrimContext);
    }
    // Clear writes TEST, ZBUF and SCISSOR behind the cache's back: push them again on the next draw
    stateCacheValid = false;
}

// ------------------------------------------------------------------------------------------------
// Textures
// ------------------------------------------------------------------------------------------------

void PS2GS::ReleaseTextureMemory(Tex *tex)
{
    FlushPending();
    PS2_WAIT_FOR_GS();
    // The queued texture upload points at Mem and is read only when the queue runs. A texture made and freed within
    // one frame (ending background, title/result images) would be read after free(): grey noise. Run the queue first.
    // TH07_PS2_NO_QUEUE_BEFORE_FREE restores the old behaviour. Risk: one extra GS wait per such texture per frame.
#ifndef TH07_PS2_NO_QUEUE_BEFORE_FREE
    if (tex->queuedEpoch == g_QueueEpoch && gs)
        Ps2RunQueue(gs);
#endif
    tex->queuedEpoch = 0;
    if (tex->alive && gs)
        gsKit_TexManager_free(gs, &tex->gs);
    if (tex->gs.Mem)
    {
        g_Ps2TexBytes -= gsKit_texture_size_ee(tex->gs.Width, tex->gs.Height, tex->gs.PSM);
        g_Ps2TexCount--;
        free(tex->gs.Mem);
        tex->gs.Mem = nullptr;
    }
    tex->alive = false;
}

GfxTextureHandle PS2GS::CreateTexture()
{
    u32 id;
    if (!freeTextures.empty())
    {
        id = freeTextures.back();
        freeTextures.pop_back();
        textures[id] = Tex();
    }
    else
    {
        id = (u32)textures.size();
        textures.emplace_back();
    }
    std::memset(&textures[id].gs, 0, sizeof(GSTEXTURE));
    return {id};
}

void PS2GS::BindTexture(GfxTextureHandle handle)
{
    FlushPending();
    if (handle.id >= textures.size())
        return;
    boundTexture = &textures[handle.id];
}

void PS2GS::DeleteTexture(GfxTextureHandle handle)
{
    FlushPending();
    if (handle.id == 0 || handle.id >= textures.size())
        return;
    Tex *t = &textures[handle.id];
    if (boundTexture == t)
        boundTexture = nullptr;
    ReleaseTextureMemory(t);
    freeTextures.push_back(handle.id);
}

void PS2GS::ConvertAndStore(Tex *tex, i32 x, i32 y, i32 w, i32 h, PixelFormat fmt, PixelDataType type, const void *data)
{
    const i32 stride = (i32)tex->gs.Width;
    const bool ct16 = (tex->gs.PSM == GS_PSM_CT16);
    const u8 *src = (const u8 *)data;
    g_Ps2UploadThisFrame += (u32)w * (u32)h * (ct16 ? 2u : 4u);

#ifndef TH07_PS2_NO_FAST_CONVERT
    // The common case (RGBA bytes into a 32-bit texture: all JPG backgrounds and the ANM textures) one word per pixel,
    // without the per-pixel branches below. Same result as PackGS: the colour bytes stay, alpha becomes (a + 1) >> 1.
    // The general loop took ~33 ms for a 640x480 background on console. TH07_PS2_NO_FAST_CONVERT removes this.
    if (type == PIXEL_UNSIGNED_BYTE && fmt != PIXEL_RGB && !ct16 && (((uintptr_t)src) & 3) == 0)
    {
        for (i32 row = 0; row < h; row++)
        {
            const u32 *s = (const u32 *)(src + (size_t)row * w * 4);
            u32 *d = tex->gs.Mem + (size_t)(y + row) * stride + x;
            for (i32 i = 0; i < w; i++)
            {
                const u32 v = s[i];
                d[i] = (v & 0x00FFFFFFu) | ((((v >> 24) + 1u) >> 1) << 24);
            }
        }
        return;
    }
#endif

    for (i32 row = 0; row < h; row++)
    {
        u32 *dst32 = tex->gs.Mem + (size_t)(y + row) * stride + x;
        u16 *dst16 = (u16 *)tex->gs.Mem + (size_t)(y + row) * stride + x;
        for (i32 i = 0; i < w; i++)
        {
            u32 r, g, b, a8;
            if (type == PIXEL_UNSIGNED_BYTE)
            {
                if (fmt == PIXEL_RGB)
                {
                    const u8 *s = src + ((size_t)row * w + i) * 3;
                    r = s[0];
                    g = s[1];
                    b = s[2];
                    a8 = 255;
                }
                else
                {
                    const u8 *s = src + ((size_t)row * w + i) * 4;
                    r = s[0];
                    g = s[1];
                    b = s[2];
                    a8 = s[3];
                }
            }
            else
            {
                const u32 p = ((const u16 *)src)[(size_t)row * w + i];
                switch (type)
                {
                case PIXEL_UNSIGNED_SHORT_4_4_4_4:
                    r = Expand(p >> 12, 4);
                    g = Expand((p >> 8) & 15, 4);
                    b = Expand((p >> 4) & 15, 4);
                    a8 = Expand(p & 15, 4);
                    break;
                case PIXEL_UNSIGNED_SHORT_5_5_5_1:
                    r = Expand(p >> 11, 5);
                    g = Expand((p >> 6) & 31, 5);
                    b = Expand((p >> 1) & 31, 5);
                    a8 = Expand(p & 1, 1);
                    break;
                default: // 5_6_5
                    r = Expand(p >> 11, 5);
                    g = Expand((p >> 5) & 63, 6);
                    b = Expand(p & 31, 5);
                    a8 = 255;
                    break;
                }
            }

            if (ct16)
            {
                // A1 B5 G5 R5. Alpha is binary here: anything at or above one half is opaque.
                dst16[i] = (u16)((a8 >= 128 ? 0x8000u : 0u) | ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3));
            }
            else
            {
                dst32[i] = PackGS(r, g, b, a8);
            }
        }
    }
}

void PS2GS::FillBlack(Tex *tex, i32 x, i32 y, i32 w, i32 h)
{
    const bool ct16 = (tex->gs.PSM == GS_PSM_CT16);
    g_Ps2UploadThisFrame += (u32)w * (u32)h * (ct16 ? 2u : 4u);
    for (i32 row = 0; row < h; row++)
    {
        const size_t at = (size_t)(y + row) * tex->gs.Width + x;
        if (ct16)
            std::fill_n((u16 *)tex->gs.Mem + at, w, (u16)0x8000u); // opaque, as in ConvertAndStore
        else
            std::fill_n(tex->gs.Mem + at, w, PackGS(0, 0, 0, 255));
    }
}

void PS2GS::SetTextureImage(u32 width, u32 height, PixelFormat fmt, PixelDataType type, const void *data)
{
    FlushPending();
    PS2_WAIT_FOR_GS();
    const u32 psm = g_Ps2NextTexture16 ? GS_PSM_CT16 : TH07_TEX_PSM;
    g_Ps2NextTexture16 = false; // one-shot, even when the call below is ignored

    Tex *tex = boundTexture;
    if (tex == nullptr)
        return;

    ReleaseTextureMemory(tex);

    // The GS wraps/addresses textures in powers of two: pad the allocation and scale the UVs to match
    u32 w = kMinTexSize, h = kMinTexSize;
    while (w < width)
        w <<= 1;
    while (h < height)
        h <<= 1;
    tex->scaleU = (f32)width / (f32)w;
    tex->scaleV = (f32)height / (f32)h;
    const u32 bytes = gsKit_texture_size_ee(w, h, psm);

    std::memset(&tex->gs, 0, sizeof(GSTEXTURE));
    tex->gs.Mem = (u32 *)memalign(128, bytes);
    if (tex->gs.Mem == nullptr)
    {
        g_Ps2TexAllocFailed = true;
        g_GameErrorContext.Fatal("error : out of EE memory for a %ux%u texture (%u bytes)\n", width, height, bytes);
        return;
    }
    std::memset(tex->gs.Mem, 0, bytes);
    g_Ps2TexBytes += bytes;
    g_Ps2TexCount++;
    tex->gs.Width = w;
    tex->gs.Height = h;
    tex->gs.PSM = psm;
    tex->gs.Filter = TH07_PS2_TEX_FILTER;
    tex->alive = true;

    if (data)
        ConvertAndStore(tex, 0, 0, (i32)width, (i32)height, fmt, type, data);

    SyncDCache(tex->gs.Mem, (u8 *)tex->gs.Mem + bytes);
    gsKit_TexManager_invalidate(gs, &tex->gs);
}

void PS2GS::SetTextureSubImage(i32 xoffset, i32 yoffset, i32 width, i32 height, const void *data)
{
    FlushPending();
    PS2_WAIT_FOR_GS();
    Tex *tex = boundTexture;
    if (tex == nullptr || !tex->alive)
        return;
#ifndef TH07_PS2_NO_QUEUE_BEFORE_FREE
    // Same hazard as in ReleaseTextureMemory: text lines are rewritten into a texture that earlier draws of this frame
    // still point at, which shows as new text over old text ("ghosting").
    if (tex->queuedEpoch == g_QueueEpoch)
        Ps2RunQueue(gs);
#endif

    if (data)
        ConvertAndStore(tex, xoffset, yoffset, width, height, PIXEL_RGBA, PIXEL_UNSIGNED_BYTE, data);
    else
        FillBlack(tex, xoffset, yoffset, width, height); // used by the PS2 screen capture

    SyncDCache(tex->gs.Mem, (u8 *)tex->gs.Mem + gsKit_texture_size_ee(tex->gs.Width, tex->gs.Height, tex->gs.PSM));
    gsKit_TexManager_invalidate(gs, &tex->gs);
}

void PS2GS::ReadPixels(i32 x, i32 y, i32 width, i32 height, void *pixels)
{
    FlushPending();
    // Reading the frame buffer back from the GS is not supported yet: return opaque black.
    u8 *dst = (u8 *)pixels;
    for (i32 i = 0; i < width * height; i++, dst += 4)
    {
        dst[0] = dst[1] = dst[2] = 0;
        dst[3] = 255;
    }
}


// ------------------------------------------------------------------------------------------------
// Drawing
// ------------------------------------------------------------------------------------------------

// Clip-space position of one vertex. Screen-space vertices (xyzrhw) map from game pixels to the viewport; 3D vertices
// go through the model-view-projection matrix (D3D convention: row vector * matrix).
void PS2GS::SetPosition(ClipVert &o, const InVert &in, bool screenSpace) const
{
    if (screenSpace)
    {
        // The vertex position is already in game pixels: map it to clip space of the current viewport
        o.x = (in.x - (f32)viewport.x) / (f32)viewport.width * 2.0f - 1.0f;
        o.y = 1.0f - (in.y - (f32)viewport.y) / (f32)viewport.height * 2.0f;
        o.z = in.z;
        o.w = 1.0f;
    }
    else
    {
        // D3D convention: row vector * matrix
        const f32 p[4] = {in.x, in.y, in.z, 1.0f};
        f32 c[4];
        for (int j = 0; j < 4; j++)
            c[j] = p[0] * mvp.m[0][j] + p[1] * mvp.m[1][j] + p[2] * mvp.m[2][j] + p[3] * mvp.m[3][j];
        o.x = c[0];
        o.y = c[1];
        o.z = c[2];
        o.w = c[3];
    }
}

// Texture coordinates and colour of one vertex. Called only for vertices that reach a triangle that is not rejected.
void PS2GS::SetAttributes(ClipVert &o, const InVert &in, bool textured, bool screenSpace) const
{
    if (screenSpace || textureMatrixIsIdentity)
    {
        o.u = in.u;
        o.v = in.v;
    }
    else
    {
        const ZunMatrix &t = textureMatrix;
        o.u = in.u * t.m[0][0] + in.v * t.m[1][0] + t.m[2][0];
        o.v = in.u * t.m[0][1] + in.v * t.m[1][1] + t.m[2][1];
    }

    if (textured && boundTexture)
    {
        o.u *= boundTexture->scaleU;
        o.v *= boundTexture->scaleV;
    }

    // Texture stage "argument 2": diffuse colour, texture factor, or nothing
    f32 arg[4];
    switch (texArg)
    {
    case TEX_ARG_TEXTURE:
        arg[0] = arg[1] = arg[2] = arg[3] = 255.0f;
        break;
    case TEX_ARG_TFACTOR:
        arg[0] = textureFactor.bytes.r;
        arg[1] = textureFactor.bytes.g;
        arg[2] = textureFactor.bytes.b;
        arg[3] = textureFactor.bytes.a;
        break;
    default:
        arg[0] = in.r;
        arg[1] = in.g;
        arg[2] = in.b;
        arg[3] = in.a;
        break;
    }

    if (textured)
    {
        // The GS multiplies texel * vertex colour. REPLACE/ADD are approximated by "texel only".
        const bool rgbTex = (colorOpRgb == COLOR_OP_REPLACE || colorOpRgb == COLOR_OP_ADD);
        const bool aTex = (colorOpAlpha == COLOR_OP_REPLACE || colorOpAlpha == COLOR_OP_ADD);
        o.r = rgbTex ? 255.0f : arg[0];
        o.g = rgbTex ? 255.0f : arg[1];
        o.b = rgbTex ? 255.0f : arg[2];
        o.a = aTex ? 255.0f : arg[3];
    }
    else
    {
        o.r = arg[0];
        o.g = arg[1];
        o.b = arg[2];
        o.a = arg[3];
    }
}

void PS2GS::EmitTriangle(const ClipVert &a, const ClipVert &b, const ClipVert &c, bool textured, const ClipVert *d)
{
    const ClipVert *tri[4] = {&a, &b, &c, d};
    // Texel size for the UV form: padded texture size * 16 (the UV register holds 4 fraction bits)
    const bool uvForm = textured && batchUV;
    const f32 uvScaleU = uvForm ? (f32)boundTexture->gs.Width * 16.0f : 0.0f;
    const f32 uvScaleV = uvForm ? (f32)boundTexture->gs.Height * 16.0f : 0.0f;
    // Read once per triangle: the byte stores into the batch may alias these members, so the compiler would reload
    // and reconvert them to float for every vertex.
    const f32 vpX = (f32)viewport.x, vpY = (f32)viewport.y;
    const f32 vpW = (f32)viewport.width, vpH = (f32)viewport.height;
    const f32 zMin = viewport.minZ, zRange = viewport.maxZ - viewport.minZ;

    const auto flushIfFull = [&] {
        const size_t pending = !textured ? flatBatch.size() : (batchUV ? uvBatch.size() : texBatch.size());
        if (pending >= (size_t)kMaxBatchVerts)
            FlushBatch(textured);
    };
    // The second triangle of a quad starts with the second and third vertex of the first one: append copies of their
    // finished packets. The copies are taken before the flush check, which may empty the batch.
    const auto repeatLastTwo = [&](auto &batch) {
        const auto second = batch[batch.size() - 2];
        const auto third = batch.back();
        flushIfFull();
        batch.push_back(second);
        batch.push_back(third);
    };

    const int vertices = d ? 4 : 3;
    for (int i = 0; i < vertices; i++)
    {
        if (i == 3)
        {
            if (uvForm)
                repeatLastTwo(uvBatch);
            else if (textured)
                repeatLastTwo(texBatch);
            else
                repeatLastTwo(flatBatch);
        }
        const ClipVert &v = *tri[i];
        // Screen-space vertices have w == 1 (SetPosition, and clipping keeps it at 1), so the divide is skipped.
        const f32 invW = drawScreen ? 1.0f : 1.0f / v.w;
        const f32 ndcX = v.x * invW;
        const f32 ndcY = v.y * invW;
        const f32 ndcZ = v.z * invW;

        // Snap to the framebuffer pixel grid. The game is 640x480 but the NTSC framebuffer is 448 rows, so
        // scaleY is not an integer and sprite edges would land on fractional rows. Neighbouring quads then
        // leave a gap or overlap on a shared edge, which shows as light horizontal lines. Snapping gives
        // shared vertices identical coordinates.
        const f32 sx = FloorFast((((ndcX + 1.0f) * 0.5f * vpW) + vpX) * scaleX + 0.5f) - 0.5f;
        const f32 sy = FloorFast((((1.0f - (ndcY + 1.0f) * 0.5f) * vpH) + vpY) * scaleY + 0.5f) - 0.5f;

        // PerspectiveFovLH (ZunMath.hpp) and the 2D projections already produce ndcZ in [0,1] (D3D convention)
        f32 depth = ndcZ * zRange + zMin;
        depth = std::clamp(depth, 0.0f, 1.0f);
        const int iz = (int)((1.0f - depth) * 65535.0f); // inverted: the GS test is GEQUAL

        const u8 r = ToGS(v.r), g = ToGS(v.g), bl = ToGS(v.b), al = ToGS(v.a);

        if (textured && batchUV)
        {
            // UV register: texel coordinate * 16 in an unsigned 14 bit field. The caller only uses this form when
            // the texture is narrower than 1024 and all UVs are in [0,1], so the value fits and no wrap happens.
            GSPRIMUVPOINT p;
            p.rgbaq = color_to_RGBAQ(r, g, bl, al, 0.0f);
            p.uv.coord.u = (u16)(std::clamp(v.u * uvScaleU, 0.0f, 16383.0f) + 0.5f);
            p.uv.coord.v = (u16)(std::clamp(v.v * uvScaleV, 0.0f, 16383.0f) + 0.5f);
            p.uv.tag = GS_UV;
            p.xyz2 = vertex_to_XYZ2(gs, sx, sy, iz);
            uvBatch.push_back(p);
        }
        else if (textured)
        {
            GSPRIMSTQPOINT p;
            p.rgbaq = color_to_RGBAQ(r, g, bl, al, invW);
            p.stq.st.s = v.u * invW;
            p.stq.st.t = v.v * invW;
            p.stq.tag = GS_ST;
            p.xyz2 = vertex_to_XYZ2(gs, sx, sy, iz);
            texBatch.push_back(p);
        }
        else
        {
            GSPRIMPOINT p;
            p.rgbaq = color_to_RGBAQ(r, g, bl, al, 0.0f);
            p.xyz2 = vertex_to_XYZ2(gs, sx, sy, iz);
            flatBatch.push_back(p);
        }
    }

    flushIfFull();
}

void PS2GS::ClipAndEmit(const ClipVert &a, const ClipVert &b, const ClipVert &c, bool textured)
{
    ClipEmit(a, b, c, OutCode(a.x, a.y, a.w), OutCode(b.x, b.y, b.w), OutCode(c.x, c.y, c.w), textured);
}

// ClipAndEmit with the outcodes already known (DrawVertices computes each vertex's code once).
void PS2GS::ClipEmit(const ClipVert &a, const ClipVert &b, const ClipVert &c, u32 oa, u32 ob, u32 oc, bool textured)
{

    if ((oa & ob & oc) != 0)
        return; // entirely outside one plane
    if ((oa | ob | oc) == 0)
    {
        EmitTriangle(a, b, c, textured);
        return;
    }

    // Sutherland-Hodgman against the near plane and the 4 guard band planes
    ClipVert bufA[12], bufB[12];
    ClipVert *in = bufA, *out = bufB;
    int inCount = 3;
    in[0] = a;
    in[1] = b;
    in[2] = c;

    for (int plane = 0; plane < 5 && inCount >= 3; plane++)
    {
        int outCount = 0;
        for (int i = 0; i < inCount; i++)
        {
            const ClipVert &cur = in[i];
            const ClipVert &nxt = in[(i + 1) % inCount];
            const f32 dc = PlaneDist(plane, cur.x, cur.y, cur.w);
            const f32 dn = PlaneDist(plane, nxt.x, nxt.y, nxt.w);

            if (dc >= 0.0f)
                out[outCount++] = cur;
            if ((dc >= 0.0f) != (dn >= 0.0f))
            {
                const f32 t = dc / (dc - dn);
                ClipVert &o = out[outCount++];
                o.x = cur.x + (nxt.x - cur.x) * t;
                o.y = cur.y + (nxt.y - cur.y) * t;
                o.z = cur.z + (nxt.z - cur.z) * t;
                o.w = cur.w + (nxt.w - cur.w) * t;
                o.u = cur.u + (nxt.u - cur.u) * t;
                o.v = cur.v + (nxt.v - cur.v) * t;
                o.r = cur.r + (nxt.r - cur.r) * t;
                o.g = cur.g + (nxt.g - cur.g) * t;
                o.b = cur.b + (nxt.b - cur.b) * t;
                o.a = cur.a + (nxt.a - cur.a) * t;
            }
        }
        std::swap(in, out);
        inCount = outCount;
    }

    for (int i = 1; i + 1 < inCount; i++)
        EmitTriangle(in[0], in[i], in[i + 1], textured);
}

void PS2GS::FlushBatch(bool textured)
{
    if (textured && batchUV)
    {
        if (uvBatch.empty())
            return;
        ApplyRenderState();
        boundTexture->gs.Filter = TH07_PS2_TEX_FILTER;
        g_Ps2BindsThisFrame++;
        boundTexture->queuedEpoch = g_QueueEpoch;
        gsKit_TexManager_bind(gs, &boundTexture->gs);
        gsKit_prim_list_triangle_goraud_texture_uv_3d(gs, &boundTexture->gs, (int)uvBatch.size(), uvBatch.data());
        uvBatch.clear();
        return;
    }

    const size_t count = textured ? texBatch.size() : flatBatch.size();
    if (count == 0)
        return;

    ApplyRenderState();

    if (textured)
    {
        boundTexture->gs.Filter = TH07_PS2_TEX_FILTER;
        g_Ps2BindsThisFrame++;
        boundTexture->queuedEpoch = g_QueueEpoch;
        gsKit_TexManager_bind(gs, &boundTexture->gs);
        gsKit_prim_list_triangle_goraud_texture_stq_3d(gs, &boundTexture->gs, (int)count, texBatch.data());
        texBatch.clear();
    }
    else
    {
        gsKit_prim_list_triangle_gouraud_3d(gs, (int)count, flatBatch.data());
        flatBatch.clear();
    }
}

void PS2GS::DrawVertices(PrimitiveType type, const InVert *verts, i32 count, bool hasTex, bool screenSpace)
{
    constexpr u8 kQuadMark = 2; // in vertNeeded: this vertex starts the repeated half of a sprite quad
    if (count < 3)
        return;

    const bool textured = hasTex && boundTexture && boundTexture->alive;
    if (hasTex && !textured)
        return; // nothing sensible to draw without a texture

    if (mvpDirty)
    {
        mvp = model * view * projection; // row vector convention: v * M * V * P
        mvpDirty = false;
    }

    // Screen-space sprites use the UV batch form (no Q, no perspective divide on the GS). The UV register cannot
    // hold negative or wrapped coordinates and only 10 integer bits of texel, so anything else stays on STQ.
    bool uvForm = textured && screenSpace && boundTexture->gs.Width < 1024 && boundTexture->gs.Height < 1024;
    for (i32 i = 0; uvForm && i < count; i++)
        uvForm = verts[i].u >= 0.0f && verts[i].u <= 1.0f && verts[i].v >= 0.0f && verts[i].v <= 1.0f;

    // Consecutive draws with the same kind and texture share one batch (one ApplyRenderState and one bind for
    // all of them). Order is kept because triangles are appended in submission order.
    if ((!texBatch.empty() || !uvBatch.empty() || !flatBatch.empty()) &&
        (textured != batchTextured || (textured && (boundTexture != batchTex || uvForm != batchUV))))
        FlushPending(); // uses the old batchUV, so it must run before batchUV changes
    batchTextured = textured;
    batchTex = textured ? boundTexture : nullptr;
    batchUV = uvForm;
    drawScreen = screenSpace;

#ifndef TH07_PS2_NO_QUAD_REUSE
    // Equal bytes mean equal input to SetPosition and SetAttributes (InVert has no padding)
    const auto sameBytes = [](const InVert &p, const InVert &q) {
        static_assert(sizeof(InVert) == 6 * sizeof(u32), "InVert must stay free of padding");
        u32 x[6], y[6], diff = 0;
        std::memcpy(x, &p, sizeof(x));
        std::memcpy(y, &q, sizeof(y));
        for (int k = 0; k < 6; k++)
            diff |= x[k] ^ y[k];
        return diff == 0;
    };
#endif

    // Pass 1: clip-space position and outcode of every vertex. One matrix product each; no colour or UV work yet.
    clipVerts.resize(count);
    vertCode.resize(count);
    for (i32 i = 0; i < count; i++)
    {
        SetPosition(clipVerts[i], verts[i], screenSpace);
        vertCode[i] = OutCode(clipVerts[i].x, clipVerts[i].y, clipVerts[i].w);
    }

    // Pass 2: a vertex needs its colour and UV only if a triangle that uses it is not trivially rejected (all three
    // outside the same plane). The test is the one ClipEmit uses, so every emitted triangle has its attributes.
#ifdef TH07_PS2_NO_TRIVIAL_REJECT
    // A/B only: colour and UV are built for every vertex, as before the trivial reject. Same triangles, more EE work.
    vertNeeded.assign(count, 1);
#else
    vertNeeded.assign(count, 0);
#endif
    auto mark = [&](i32 a, i32 b, i32 c) {
        if ((vertCode[a] & vertCode[b] & vertCode[c]) != 0)
            return;
        vertNeeded[a] = vertNeeded[b] = vertNeeded[c] = 1;
    };
    if (type == PRIM_TRIANGLE_STRIP)
    {
        for (i32 i = 0; i + 2 < count; i++)
            mark(i, i + 1, i + 2);
    }
    else if (type == PRIM_TRIANGLE_FAN)
    {
        for (i32 i = 1; i + 1 < count; i++)
            mark(0, i, i + 1);
    }
    else
    {
        for (i32 i = 0; i + 2 < count; i += 3)
        {
#ifndef TH07_PS2_NO_QUAD_REUSE
            // Sprite quads arrive as 0,1,2 and 1,2,3 (AnmManager::PushSprite). When the repeated vertices are byte for
            // byte equal and nothing needs clipping, only vertices 0,1,2,5 are built (pass 4 reuses 1 and 2).
            if (i % 6 == 0 && i + 5 < count &&
                (vertCode[i] | vertCode[i + 1] | vertCode[i + 2] | vertCode[i + 5]) == 0 &&
                sameBytes(verts[i + 3], verts[i + 1]) && sameBytes(verts[i + 4], verts[i + 2]))
            {
                vertNeeded[i] = vertNeeded[i + 1] = vertNeeded[i + 2] = vertNeeded[i + 5] = 1;
                vertNeeded[i + 3] = kQuadMark;
                i += 3;
                continue;
            }
#endif
            mark(i, i + 1, i + 2);
        }
    }

    // Pass 3: colour and UV, only for the vertices that will be used.
    for (i32 i = 0; i < count; i++)
        if (vertNeeded[i] == 1)
            SetAttributes(clipVerts[i], verts[i], textured, screenSpace);

    // Pass 4: clip and emit, with the outcodes from pass 1.
    if (type == PRIM_TRIANGLE_STRIP)
    {
        for (i32 i = 0; i + 2 < count; i++)
            ClipEmit(clipVerts[i], clipVerts[i + 1], clipVerts[i + 2], vertCode[i], vertCode[i + 1], vertCode[i + 2], textured);
    }
    else if (type == PRIM_TRIANGLE_FAN)
    {
        for (i32 i = 1; i + 1 < count; i++)
            ClipEmit(clipVerts[0], clipVerts[i], clipVerts[i + 1], vertCode[0], vertCode[i], vertCode[i + 1], textured);
    }
    else
    {
        for (i32 i = 0; i + 2 < count; i += 3)
        {
            if (i + 3 < count && vertNeeded[i + 3] == kQuadMark)
            {
                EmitTriangle(clipVerts[i], clipVerts[i + 1], clipVerts[i + 2], textured, &clipVerts[i + 5]);
                i += 3;
                continue;
            }
            ClipEmit(clipVerts[i], clipVerts[i + 1], clipVerts[i + 2], vertCode[i], vertCode[i + 1], vertCode[i + 2], textured);
        }
    }
}

void PS2GS::FlushPending()
{
    if (!texBatch.empty() || !uvBatch.empty()) // only one textured form is ever pending; FlushBatch picks it
        FlushBatch(true);
    if (!flatBatch.empty())
        FlushBatch(false);
}

static i32 VertexCount(PrimitiveType type, i32 primitiveCount)
{
    return type == PRIM_TRIANGLES ? primitiveCount * 3 : primitiveCount + 2;
}

void PS2GS::DrawPrimitive(PrimitiveType type, i32 startVertex, i32 primitiveCount)
{
    // The only indexed draw the game uses is the 256x256 unit quad centred on the origin
    static const InVert quad[4] = {{-128.0f, -128.0f, 0.0f, 0.0f, 0.0f, 255, 255, 255, 255},
                                   {128.0f, -128.0f, 0.0f, 1.0f, 0.0f, 255, 255, 255, 255},
                                   {-128.0f, 128.0f, 0.0f, 0.0f, 1.0f, 255, 255, 255, 255},
                                   {128.0f, 128.0f, 0.0f, 1.0f, 1.0f, 255, 255, 255, 255}};
    const i32 count = VertexCount(type, primitiveCount);
    if (startVertex < 0 || startVertex + count > 4)
        return;
    DrawVertices(type, quad + startVertex, count, true, false);
}

void PS2GS::DrawPrimitiveUP(PrimitiveType type, i32 primitiveCount, const void *vertexData, i32 vertexStride)
{
    const i32 count = VertexCount(type, primitiveCount);
    if (count < 3 || vertexData == nullptr)
        return;

    bool screenSpace = false;
    bool hasTex = false;
    switch (vertexStride)
    {
    case sizeof(VertexTex1DiffuseXyzrhw):
        screenSpace = true;
        hasTex = true;
        break;
    case sizeof(VertexTex1DiffuseXyz):
        hasTex = true;
        break;
    case sizeof(VertexDiffuseXyzrhw):
        screenSpace = true;
        break;
    default:
        return;
    }

    upVerts.resize(count);
    InVert *in = upVerts.data();
    const u8 *base = (const u8 *)vertexData;
    for (i32 i = 0; i < count; i++)
    {
        InVert &o = in[i];
        const u8 *p = base + (size_t)i * vertexStride;
        if (vertexStride == (i32)sizeof(VertexTex1DiffuseXyzrhw))
        {
            const VertexTex1DiffuseXyzrhw *v = (const VertexTex1DiffuseXyzrhw *)p;
            o = {v->pos.x, v->pos.y, v->pos.z, v->textureUV.x, v->textureUV.y,
                 v->diffuse.bytes.r, v->diffuse.bytes.g, v->diffuse.bytes.b, v->diffuse.bytes.a};
        }
        else if (vertexStride == (i32)sizeof(VertexTex1DiffuseXyz))
        {
            const VertexTex1DiffuseXyz *v = (const VertexTex1DiffuseXyz *)p;
            o = {v->pos.x, v->pos.y, v->pos.z, v->textureUV.x, v->textureUV.y,
                 v->diffuse.bytes.r, v->diffuse.bytes.g, v->diffuse.bytes.b, v->diffuse.bytes.a};
        }
        else
        {
            const VertexDiffuseXyzrhw *v = (const VertexDiffuseXyzrhw *)p;
            o = {v->pos.x, v->pos.y, v->pos.z, 0.0f, 0.0f,
                 v->diffuse.bytes.r, v->diffuse.bytes.g, v->diffuse.bytes.b, v->diffuse.bytes.a};
        }
    }
    DrawVertices(type, in, count, hasTex, screenSpace);
}

// Diagnostic for the on-screen fps counter: time spent in SwapBuffers, in ms.
// Default build: GS work of this frame plus waiting for it. With TH07_PS2_GS_PIPELINE: waiting for the previous
// frame, the flip and the kick of this one (the GS work of this frame is not waited for, so it is not counted).
u64 g_Ps2GsMsTotal;
u32 g_Ps2GsFrames;

void PS2GS::SwapBuffers()
{
    FlushPending();
    static int frame = 0;
#ifdef TH07_PS2_VERBOSE
    if (frame < 5)
        printf("PS2GS: SwapBuffers frame %d (queue used: %d bytes)\n", frame,
               (int)((u8 *)gs->CurQueue->pool_cur - (u8 *)gs->CurQueue->pool[gs->CurQueue->dbuf]));
#endif
    frame++;

    const u64 gsStart = SDL_GetTicks64();
#ifdef TH07_PS2_GS_PIPELINE
    // Overlap EE and GS: wait for the frame kicked by the previous call, show it, then kick this frame and return
    // without waiting, so the EE can build the next frame while the GS draws this one. Costs one frame of latency.
    // Unverified on hardware (gsKit source not available here): see the risk notes in the commit message.
    gsKit_finish();
    // The GS is idle here, so texture VRAM that nextFrame frees cannot still be read by a packet in flight.
    gsKit_TexManager_nextFrame(gs);
    gsKit_sync_flip(gs);
    gsKit_queue_exec(gs);
    g_QueueEpoch++;
#else
    gsKit_queue_exec(gs);
    g_QueueEpoch++;
    gsKit_finish();
    gsKit_sync_flip(gs);
    gsKit_TexManager_nextFrame(gs);
#endif
    g_Ps2GsMsTotal += SDL_GetTicks64() - gsStart;
    g_Ps2GsFrames++;
    g_Ps2BindsLastFrame = g_Ps2BindsThisFrame;
    g_Ps2UploadLastFrame = g_Ps2UploadThisFrame;
    g_Ps2BindsThisFrame = 0;
    g_Ps2UploadThisFrame = 0;
}
