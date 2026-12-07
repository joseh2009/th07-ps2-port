// Host test for src/Ps2PadMap.hpp:  g++ -std=c++17 -Isrc tools/padmap_test.cpp -o /tmp/padmap_test && /tmp/padmap_test
#include <cstdio>
#include <cstdint>
typedef int16_t i16;
enum { TH_BUTTON_SHOOT = 1, TH_BUTTON_BOMB = 2, TH_BUTTON_FOCUS = 4, TH_BUTTON_MENU = 8, TH_BUTTON_UP = 16,
       TH_BUTTON_DOWN = 32, TH_BUTTON_LEFT = 64, TH_BUTTON_RIGHT = 128, TH_BUTTON_SKIP = 256 };
struct ControllerMapping { i16 shootButton, bombButton, focusButton, menuButton, upButton, downButton, leftButton, rightButton, skipButton; };
#include "Ps2PadMap.hpp"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
int main()
{
    ControllerMapping d = {0, 1, 16, 21, -1, -1, -1, -1, 19};
    CHECK(Ps2PadApplyMapping(1u << 0, d) == TH_BUTTON_SHOOT);
    CHECK(Ps2PadApplyMapping(1u << 1, d) == TH_BUTTON_BOMB);
    CHECK(Ps2PadApplyMapping(1u << 16, d) == TH_BUTTON_FOCUS);
    CHECK(Ps2PadApplyMapping(1u << 21, d) == TH_BUTTON_MENU);
    CHECK(Ps2PadApplyMapping(1u << 19, d) == TH_BUTTON_SKIP);
    CHECK(Ps2PadApplyMapping(1u << 2, d) == 0); // Square unassigned by default
    CHECK(Ps2PadApplyMapping(1u << 7, d) == TH_BUTTON_UP && Ps2PadApplyMapping(1u << 15, d) == TH_BUTTON_UP);
    CHECK(Ps2PadApplyMapping(1u << 4, d) == TH_BUTTON_DOWN && Ps2PadApplyMapping(1u << 12, d) == TH_BUTTON_DOWN);
    CHECK(Ps2PadApplyMapping(1u << 6, d) == TH_BUTTON_LEFT && Ps2PadApplyMapping(1u << 14, d) == TH_BUTTON_LEFT);
    CHECK(Ps2PadApplyMapping(1u << 5, d) == TH_BUTTON_RIGHT && Ps2PadApplyMapping(1u << 13, d) == TH_BUTTON_RIGHT);
    ControllerMapping c = d; c.shootButton = 2; c.bombButton = 20; // Square shoots, R2 bombs
    CHECK(Ps2PadApplyMapping(1u << 2, c) == TH_BUTTON_SHOOT && Ps2PadApplyMapping(1u << 0, c) == 0);
    CHECK(Ps2PadApplyMapping(1u << 20, c) == TH_BUTTON_BOMB);
    c.upButton = 9; // right stick right also moves up
    CHECK(Ps2PadApplyMapping(1u << 9, c) == TH_BUTTON_UP);
    CHECK(Ps2PadApplyMapping((1u << 0) | (1u << 7), d) == (TH_BUTTON_SHOOT | TH_BUTTON_UP));
    CHECK(!Ps2PadIndexAssignable(4) && !Ps2PadIndexAssignable(15) && !Ps2PadIndexAssignable(22) && !Ps2PadIndexAssignable(-1));
    CHECK(Ps2PadIndexAssignable(0) && Ps2PadIndexAssignable(8) && Ps2PadIndexAssignable(11) && Ps2PadIndexAssignable(21));
    ControllerMapping pc = {0, 1, 2, 4, -1, -1, -1, -1, 3}; // old PC defaults: 4 is the d-pad -> reset
    Ps2PadSanitizeMapping(pc);
    CHECK(pc.focusButton == 16 && pc.menuButton == 21 && pc.skipButton == 19);
    ControllerMapping ok = c; Ps2PadSanitizeMapping(ok);
    CHECK(ok.shootButton == 2 && ok.bombButton == 20 && ok.upButton == 9); // valid custom mapping is kept
    printf(fails ? "%d FAILED\n" : "padmap_test: all passed\n", fails);
    return fails != 0;
}
