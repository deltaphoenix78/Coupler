// Coupler 2.7.5: tell the MPC's count-in apart from the recording, so the hosted sequencer starts with the recording.
//
// What the MPC reports (Live III, MPC OS 3.x, logged 2026-12-22): during a count-in the transport already says
// "playing, recording", and the song position runs inside the loop from an odd place (6.41, 7, 0, 1, 2 with a 2-bar
// loop and the recording starting at beat 4), while the bar start stays on the bar where recording begins (4.0).
// When the count-in ends, the position jumps straight to that bar start (4.0 = bar 4.0) and recording begins.
// Without a count-in, recording starts on the bar start itself (position == bar start in the first block).
//
// So: the transport starts playing AND recording somewhere other than its bar start -> count-in: hold (the hosted
// plugins are told the transport is still stopped) until the position jumps onto the bar start. A position below
// zero (other hosts' count-in) is held too. Safety: never hold longer than 9 beats.
#pragma once
#include <cmath>

namespace lanes {

class CountInDetector
{
public:
    // Call once per block before the hosted plugins run. Returns true while they should see a stopped transport.
    bool update(bool playing, bool recording, bool ppqValid, double ppq, double barStart, double qnPerBlock)
    {
        if (!playing || !ppqValid) { holding_ = false; wasPlaying_ = playing; havePrev_ = false; return false; }
        const double tol = std::fmax(0.02, qnPerBlock * 1.5);
        if (!wasPlaying_)   // Play (or Rec) was just pressed
        {
            holding_ = recording && std::fabs(ppq - barStart) > tol;
            heldQn_ = 0.0;
        }
        else if (holding_)
        {
            heldQn_ += qnPerBlock;
            const bool jumped = havePrev_ && std::fabs(ppq - (prev_ + qnPerBlock)) > tol;
            if ((jumped && std::fabs(ppq - barStart) <= tol) || heldQn_ > 9.0) holding_ = false;
        }
        wasPlaying_ = true;
        prev_ = ppq; havePrev_ = true;
        return holding_ || ppq < -1e-6;
    }
    bool holding() const { return holding_; }

private:
    bool wasPlaying_ = false, holding_ = false, havePrev_ = false;
    double prev_ = 0.0, heldQn_ = 0.0;
};

}   // namespace lanes
