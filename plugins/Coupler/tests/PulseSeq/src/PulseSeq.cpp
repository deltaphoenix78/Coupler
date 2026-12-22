// Pulse Seq - a tiny MIDI-out-only sequencer used to test Lanes.
// Plays a 4-note arpeggio in 16ths (follows the MPC tempo; free-runs at the
// host tempo when stopped) and sends the notes as MIDI. It makes no sound.
#include "mpc_plugin.h"
#include <string>

class PulseSeq : public mpc::Plugin
{
public:
    PulseSeq() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::floatParam("gate", "Gate", 10.0f, 100.0f, 50.0f, "%", 0));
        addParam(mpc::intParam("root", "Root", 36, 84, 60));
        addParam(mpc::intParam("vel", "Velocity", 1, 127, 100));
        // "Shown 1..600": display values the plugin sets itself and reports, like Sixteen04's lit fader caps. They
        // follow Root and span many of Coupler's 32-parameter notify words (2.6.4 test)
        for (int i = 0; i < kShown; ++i)
            addParam(mpc::floatParam(("shown" + std::to_string(i + 1)).c_str(), ("Shown " + std::to_string(i + 1)).c_str(), 0.0f, 1.0f, 0.0f, "", 3));
    }
    static constexpr int kShown = 600;
    void reset() override { pos_ = 0.0; step_ = 0; held_ = -1; }
    void process(mpc::ProcessContext& ctx) override
    {
        const double bpm = ctx.transport.tempoValid ? ctx.transport.bpm : 120.0;
        const double samplesPerStep = ctx.sampleRate * 60.0 / bpm / 4.0;
        const double gate = samplesPerStep * get(0) * 0.01;
        static const int offs[4] = {0, 4, 7, 12};
        for (int i = 0; i < ctx.numFrames; ++i)
        {
            if (held_ >= 0 && pos_ >= gate) { sendMidi(mpc::MidiEvent::noteOff(0, held_, i)); held_ = -1; }
            if (pos_ >= samplesPerStep) pos_ -= samplesPerStep;
            if (pos_ == 0.0 || (pos_ < 1.0 && held_ < 0 && lastStart_ != step_))
            {
                held_ = getInt(1) + offs[step_ & 3];
                sendMidi(mpc::MidiEvent::noteOn(0, held_, getInt(2), i));
                lastStart_ = step_;
                ++step_;
            }
            pos_ += 1.0;
        }
        if (getInt(1) != shownRoot_)   // one lit value per Root, like a Sixteen04 cap: Shown (Root-36)*12+1 = 1, the last one 0
        {
            if (shownRoot_ >= 0) { setNormalised(3 + (shownRoot_ - 36) * 12, 0.0f); notifyHostParameterChanged(3 + (shownRoot_ - 36) * 12); }
            shownRoot_ = getInt(1);
            setNormalised(3 + (shownRoot_ - 36) * 12, 1.0f); notifyHostParameterChanged(3 + (shownRoot_ - 36) * 12);
        }
        if (++blocks_ % 8 == 0) requestDisplayUpdate();   // like Sixteen04 and πClideaN: the display changes all the time
    }
private:
    unsigned blocks_ = 0;
    int shownRoot_ = -1;
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = "Pulse Seq"; i.vendor = "deltaphoenix78"; i.uniqueId = MPC_FOURCC('D','C','P','q');
        i.isInstrument = true; i.numInputs = 0; i.numOutputs = 2; i.sendsMidi = true;
        return i;
    }
    double pos_ = 0.0;
    int step_ = 0, held_ = -1, lastStart_ = -1;
};
MPC_PLUGIN_ENTRY(PulseSeq)
