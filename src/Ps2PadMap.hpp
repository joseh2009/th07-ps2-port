#pragma once
// Pure mapping from pad input indices to game buttons (no hardware access, so a host test can include it).
// Needs ControllerMapping (Supervisor.hpp) and the TH_BUTTON_* bits (Controller.hpp) declared before it.
//
// Indices: 0-3 Cross/Circle/Square/Triangle, 4-7 d-pad Down/Right/Left/Up, 8-11 right stick Down/Right/Left/Up,
// 12-15 left stick Down/Right/Left/Up, 16 L1, 17 L2, 18 Start, 19 R1, 20 R2, 21 Select.
#define PS2_PAD_INPUTS 22

// The d-pad (4-7) and left stick (12-15) always move the ship and the menu cursor, so they cannot be assigned.
static inline bool Ps2PadIndexAssignable(int i)
{
    return i >= 0 && i < PS2_PAD_INPUTS && !(i >= 4 && i <= 7) && !(i >= 12 && i <= 15);
}

static inline unsigned short Ps2PadApplyMapping(unsigned int mask, const ControllerMapping &m)
{
    unsigned short out = 0;
    // the fixed movement inputs: d-pad Down/Right/Left/Up and left stick Down/Right/Left/Up
    if (mask & ((1u << 7) | (1u << 15))) out |= TH_BUTTON_UP;
    if (mask & ((1u << 4) | (1u << 12))) out |= TH_BUTTON_DOWN;
    if (mask & ((1u << 6) | (1u << 14))) out |= TH_BUTTON_LEFT;
    if (mask & ((1u << 5) | (1u << 13))) out |= TH_BUTTON_RIGHT;
    struct { short idx; unsigned short btn; } const map[] = {
        {m.shootButton, TH_BUTTON_SHOOT}, {m.bombButton, TH_BUTTON_BOMB}, {m.focusButton, TH_BUTTON_FOCUS},
        {m.menuButton, TH_BUTTON_MENU},   {m.skipButton, TH_BUTTON_SKIP},  {m.upButton, TH_BUTTON_UP},
        {m.downButton, TH_BUTTON_DOWN},   {m.leftButton, TH_BUTTON_LEFT},  {m.rightButton, TH_BUTTON_RIGHT}};
    for (const auto &e : map)
        if (e.idx >= 0 && e.idx < PS2_PAD_INPUTS && (mask & (1u << e.idx)))
            out |= e.btn;
    return out;
}

// Replaces an invalid mapping (for example the PC defaults of an old config) with the PS2 defaults.
static inline void Ps2PadSanitizeMapping(ControllerMapping &m)
{
    short *f[9] = {&m.shootButton, &m.bombButton, &m.focusButton, &m.menuButton, &m.upButton,
                   &m.downButton,  &m.leftButton, &m.rightButton, &m.skipButton};
    bool bad = false;
    for (int i = 0; i < 9; i++)
        if (*f[i] != -1 && !Ps2PadIndexAssignable(*f[i]))
            bad = true;
    if (bad)
        m = ControllerMapping{0, 1, 16, 21, -1, -1, -1, -1, 19};
}
