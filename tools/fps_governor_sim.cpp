
#include <cstdio>
#include <cstdint>
typedef uint64_t u64; typedef uint32_t u32; typedef int32_t i32; typedef double f64; typedef float f32;
static u64 g_now=0; static i32 g_FrameCount=0;
static u64 SDL_GetPerformanceCounter(){return g_now;}
static u64 SDL_GetPerformanceFrequency(){return 1000000;}
struct Cfg{unsigned char frameskipConfig;}; struct Sup{Cfg cfg;} g_Supervisor;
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

static uint32_t rs=7; static double rnd01(){rs=rs*1664525u+1013904223u; return (rs>>8)/16777216.0;}
// the console reaches lo..hi logic ticks/s at level 1 (noise per 0.5 s window) and 60 at level 2
static void run(const char*name,double lo,double hi,int secs,int gapFrom=-1,int gapTo=-1){
  g_Ps2Gov=Ps2FpsGov(); g_Supervisor.cfg.frameskipConfig=1; g_now=0; g_FrameCount=0; double minP=1e9;
  for(int w=0;w<secs*2;w++){
    int lvl=g_Supervisor.cfg.frameskipConfig;
    double logic= lvl==1 ? lo+(hi-lo)*rnd01() : 60.0; if(logic>60)logic=60;
    if(w>=gapFrom && w<gapTo) logic=2;
    double present=logic/(1+lvl);
    g_now+=500000; g_FrameCount+=(int)(present*0.5+0.5);
    Ps2FpsGovern((float)logic);
  }
  printf("%-34s final fs=%d level changes=%u interp switches=%u presentMax=%.1f\n",name,g_Supervisor.cfg.frameskipConfig,g_Ps2Gov.levelChanges,g_Ps2Gov.switches,g_Ps2Gov.presentMax);
}
int main(){
  run("title (console: 54-56)",54,56,300);
  run("gameplay (console: 48-60)",48,60,300);
  run("gameplay 58-60",58,60,300);
  run("slow 38-42 (clearly slow)",38,42,300);
  run("very slow 25-30",25,30,300);
  run("good 60 with 2 s load gap",59,60,300,40,44);
  run("borderline 44-50",44,50,300);
  run("flaps around 45 (40-50)",40,50,300);
  // negative control: the old rule (switch when a single window is under 55) on the same console data
  int flips=0, lvl=1; rs=7; for(int w=0;w<600;w++){ double l=48+12*rnd01(); int want = l<55?2:1; if(want!=lvl){lvl=want;flips++;} }
  printf("negative control (old single-window 55 rule, gameplay 48-60): %d level flips in 300 s\n",flips);
}
