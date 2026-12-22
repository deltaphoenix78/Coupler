// Unit test for src/count_in.h, fed the song positions the MPC Live III reported (coupler-log 2026-12-22).
#include "../src/count_in.h"
#include <cmath>
#include <cstdio>
static int gFails = 0;
#define CHECK(c, ...) do { if (c) std::printf("PASS  "); else { std::printf("FAIL  "); ++gFails; } std::printf(__VA_ARGS__); std::printf("\n"); } while (0)
static const double kQn = 128.0 / 44100.0 * 128.0 / 60.0;   // one 128-frame block at 128 bpm, in quarter notes
static double wrap(double p) { return std::fmod(p, 8.0); }  // a 2-bar loop
static double barOf(double p) { return std::floor(p / 4.0) * 4.0; }
int main()
{
    {   // count-in: starts at 6.408, bar stays 4.0, wraps 8 -> 0, after 4 beats jumps to 4.0 and records
        lanes::CountInDetector d; d.update(false, false, true, 0, 4, kQn);
        bool heldAll = true, releasedOnStart = false, heldAfter = false;
        double p = 6.408; int blocks = (int)(4.0 / kQn);
        for (int i = 0; i < blocks; ++i, p += kQn) heldAll = heldAll && d.update(true, true, true, wrap(p), 4.0, kQn);
        p = 4.0;
        releasedOnStart = !d.update(true, true, true, p, 4.0, kQn);
        for (int i = 0; i < 2000; ++i) { p += kQn; heldAfter = heldAfter || d.update(true, true, true, wrap(p), barOf(wrap(p)), kQn); }
        CHECK(heldAll && releasedOnStart && !heldAfter, "count-in from 6.408 (loop wraps, bar stays 4): held all 4 beats, released at the jump to 4.0, never again");
    }
    {   // the first log: starts at 5.331
        lanes::CountInDetector d;
        bool heldAll = true; double p = 5.331;
        for (int i = 0; i < (int)(4.0 / kQn); ++i, p += kQn) heldAll = heldAll && d.update(true, true, true, wrap(p), 4.0, kQn);
        CHECK(heldAll && !d.update(true, true, true, 4.0, 4.0, kQn), "count-in from 5.331: held, then released at 4.0");
    }
    {   // recording without a count-in, from the bar start
        lanes::CountInDetector d;
        bool any = false; double p = 4.0;
        for (int i = 0; i < 3000; ++i, p += kQn) any = any || d.update(true, true, true, wrap(p), barOf(wrap(p)), kQn);
        CHECK(!any, "recording without a count-in (starts on the bar) is never held");
    }
    {   // plain play from 0, and play from the middle of a bar
        lanes::CountInDetector d;
        bool any = false; double p = 0.0;
        for (int i = 0; i < 3000; ++i, p += kQn) any = any || d.update(true, false, true, wrap(p), barOf(wrap(p)), kQn);
        lanes::CountInDetector d2; double q = 5.5;
        for (int i = 0; i < 3000; ++i, q += kQn) any = any || d2.update(true, false, true, wrap(q), barOf(wrap(q)), kQn);
        CHECK(!any, "playing (not recording), from the start or mid-bar, is never held");
    }
    {   // recording from mid-bar without a count-in: released at the latest at the next bar line (loop wrap 8 -> 0)
        lanes::CountInDetector d; double p = 5.5; int held = 0;
        for (int i = 0; i < 3000; ++i, p += kQn) held += d.update(true, true, true, wrap(p), barOf(wrap(p)), kQn);
        CHECK(held * kQn < 2.6, "recording from mid-bar without count-in is held at most to the next bar (%.2f beats)", held * kQn);
    }
    {   // another host's count-in: position below zero
        lanes::CountInDetector d; double p = -4.0; bool all = true;
        for (; p < -0.01; p += kQn) all = all && d.update(true, true, true, p, -4.0, kQn);
        CHECK(all && !d.update(true, true, true, 0.0, 0.0, kQn), "a count-in below zero is held until 0");
    }
    std::printf(gFails ? "\nFAILED (%d failures)\n" : "\nALL PASSED (%d failures)\n", gFails);
    return gFails ? 1 : 0;
}
