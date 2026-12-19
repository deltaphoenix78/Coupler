// dsp/mpe.h - MpeInput: per-note expression from MPE MIDI (pitch bend, pressure and slide per channel).
//
// SPDX-License-Identifier: MIT
//
// In MPE every sounding note gets a MIDI channel of its own, so pitch bend, channel pressure and CC74 on that
// channel belong to that one note. The MPC sends:
//   * per note, on its note channel: pitch bend (bent by the per-note bend range, MpeSettings::bendRange),
//     channel pressure ("Press") and CC74 ("Slide"), each sent just BEFORE the note-on and then while it plays;
//   * zone-wide, on the zone's master channel (channel 0 for the Lower Zone, 15 for the Upper Zone): pitch bend
//     (your plugin's normal bend range), pressure and controllers such as the mod wheel and sustain pedal.
// It never sends the MPE Configuration Message: the zone and bend range come from the plugin's MPE parameters,
// which the MPC sets (see docs/mpe.md). So do not wait for RPN 6 before playing.
//
// MpeInput keeps the latest values per channel. It does nothing while MPE is off (handle() returns false), so a
// plugin can feed it every event and fall back to its normal MIDI handling.
//
// Usage inside process():
//   const mpc::MpeSettings m = mpe();            // the plugin's MIDI Settings (Plugin::mpe())
//   mpeIn.setSettings(m);
//   for each MidiEvent e:
//       if (mpeIn.handle(e)) continue;            // per-note or zone-wide bend / pressure / slide: stored
//       if (e.isNoteOn())  { int v = alloc.noteOn(e.note(), e.velocity(), nullptr, e.channel()); ... }
//       if (e.isNoteOff()) { int v = alloc.noteOff(e.note(), m.enabled ? e.channel() : -1); ... }
//       ... (other controllers as before)
//   per voice, with ch = alloc.slot(v).channel:
//       float semis = mpeIn.bendSemitones(ch) + mpeIn.masterBend() * myBendRange;   // per-note + zone bend
//       float press = mpeIn.pressure(ch);         // 0..1  (use when MpePerformance::pressOn)
//       float slide = mpeIn.slide(ch);            // 0..1  (use when MpePerformance::slideOn)
// Smooth these per voice (dsp/smoother.h): they arrive as steps, a few hundred times a second at most.

#ifndef MPC_DSP_MPE_H
#define MPC_DSP_MPE_H

#include "../mpc_mpe.h"

namespace mpc {
namespace dsp {

class MpeInput
{
public:
    MpeInput() { reset(); }

    void setSettings(const MpeSettings& s) { settings_ = s; }
    const MpeSettings& settings() const { return settings_; }
    bool enabled() const { return settings_.enabled; }

    void reset()
    {
        // Slide starts at CC74's neutral value, 64, so a controller that sends no CC74 leaves a centred Slide where
        // it is (most synths use it around the centre: slide * 2 - 1).
        for (int c = 0; c < 16; ++c) { bend_[c] = 0.0f; pressure_[c] = 0.0f; slide_[c] = kSlideNeutral; }
    }

    // Stores pitch bend, channel pressure and CC74 while MPE is on; returns true for those (the caller skips them).
    // Takes any type with status(), channel(), pitchBend(), data[] like mpc::MidiEvent. Returns false for every
    // other event, and for everything while MPE is off.
    template <typename Event>
    bool handle(const Event& e)
    {
        if (!settings_.enabled) return false;
        const int ch = e.channel();
        switch (e.status())
        {
            case 0xE0: bend_[ch] = clampUnit((float)e.pitchBend() / 8192.0f, -1.0f); return true;
            case 0xD0: pressure_[ch] = (float)e.data[1] / 127.0f; return true;
            case 0xB0: if (e.data[1] == 74) { slide_[ch] = (float)e.data[2] / 127.0f; return true; } return false;
            default:   return false;
        }
    }

    // Per-note values for a note playing on channel ch (0 for every channel while MPE is off).
    float bendSemitones(int ch) const { return valid(ch) && settings_.isNoteChannel(ch) ? bend_[ch] * (float)settings_.bendRange : 0.0f; }
    float bend(int ch) const          { return valid(ch) ? bend_[ch] : 0.0f; }      // -1..1
    float pressure(int ch) const      { return valid(ch) ? pressure_[ch] : 0.0f; }  // 0..1
    float slide(int ch) const         { return valid(ch) ? slide_[ch] : kSlideNeutral; }   // 0..1, 64/127 until CC74 arrives
    static constexpr float kSlideNeutral = 64.0f / 127.0f;
    // Zone-wide values from the master channel: multiply masterBend() by the plugin's normal bend range.
    float masterBend() const     { return bend_[settings_.masterChannel()]; }      // -1..1
    float masterPressure() const { return pressure_[settings_.masterChannel()]; }  // 0..1

private:
    static float clampUnit(float v, float lo) { return v < lo ? lo : (v > 1.0f ? 1.0f : v); }
    static bool valid(int ch) { return ch >= 0 && ch < 16; }

    MpeSettings settings_;
    float bend_[16], pressure_[16], slide_[16];
};

} // namespace dsp
} // namespace mpc

#endif // MPC_DSP_MPE_H
