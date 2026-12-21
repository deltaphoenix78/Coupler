// Pulse Seq - a tiny MIDI-out-only sequencer used to test Lanes.
// Plays a 4-note arpeggio in 16ths (follows the MPC tempo; free-runs at the
// host tempo when stopped) and sends the notes as MIDI. It makes no sound.
#include "mpc_plugin.h"

class PulseSeq : public mpc::Plugin
{
public:
    PulseSeq() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::floatParam("gate", "Gate", 10.0f, 100.0f, 50.0f, "%", 0));
        addParam(mpc::intParam("root", "Root", 36, 84, 60));
        addParam(mpc::intParam("vel", "Velocity", 1, 127, 100));
    }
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
        if (++blocks_ % 8 == 0) requestDisplayUpdate();   // like Sixteen04 and πClideaN: the display changes all the time
    }
private:
    unsigned blocks_ = 0;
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
