// Port Seq - a test sequencer that, like STROBE or Euclid, sends its notes on its OWN ALSA sequencer port
// (client "Port Seq", port "MIDI Out") instead of VST MIDI out. Plays a 4-note arpeggio in 16ths. Silent.
#include "mpc_plugin.h"
#include <alsa/asoundlib.h>
#include <dlfcn.h>

class PortSeq : public mpc::Plugin
{
public:
    PortSeq() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::intParam("root", "Root", 36, 84, 48));
        lib_ = dlopen("libasound.so.2", RTLD_NOW);
        if (!lib_) return;
        f_open = (int (*)(snd_seq_t**, const char*, int, int))dlsym(lib_, "snd_seq_open");
        f_name = (int (*)(snd_seq_t*, const char*))dlsym(lib_, "snd_seq_set_client_name");
        f_port = (int (*)(snd_seq_t*, const char*, unsigned, unsigned))dlsym(lib_, "snd_seq_create_simple_port");
        f_out = (int (*)(snd_seq_t*, snd_seq_event_t*))dlsym(lib_, "snd_seq_event_output_direct");
        f_close = (int (*)(snd_seq_t*))dlsym(lib_, "snd_seq_close");
        if (!f_open || f_open(&seq_, "default", SND_SEQ_OPEN_OUTPUT, 0) < 0) { seq_ = nullptr; return; }
        f_name(seq_, "Port Seq");
        port_ = f_port(seq_, "MIDI Out", SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ, SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
    }
    ~PortSeq() override { if (seq_) f_close(seq_); }
    void process(mpc::ProcessContext& ctx) override
    {
        const double sps = ctx.sampleRate * 60.0 / (ctx.transport.tempoValid ? ctx.transport.bpm : 120.0) / 4.0;
        static const int offs[4] = {0, 4, 7, 12};
        for (int i = 0; i < ctx.numFrames; ++i)
        {
            if (pos_ <= 0.0)
            {
                if (held_ >= 0) send(held_, 0);
                held_ = getInt(0) + offs[step_++ & 3];
                send(held_, 100);
                pos_ += sps;
            }
            pos_ -= 1.0;
        }
    }
private:
    void send(int note, int vel)
    {
        if (!seq_) return;
        snd_seq_event_t e;
        snd_seq_ev_clear(&e);
        snd_seq_ev_set_source(&e, port_);
        snd_seq_ev_set_subs(&e);
        snd_seq_ev_set_direct(&e);
        if (vel > 0) snd_seq_ev_set_noteon(&e, 0, note, vel); else snd_seq_ev_set_noteoff(&e, 0, note, 0);
        f_out(seq_, &e);
    }
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = "Port Seq"; i.vendor = "deltaphoenix78"; i.uniqueId = MPC_FOURCC('D','p','P','s');
        i.isInstrument = true; i.numInputs = 0; i.numOutputs = 2;
        return i;
    }
    void* lib_ = nullptr; snd_seq_t* seq_ = nullptr; int port_ = -1;
    int (*f_open)(snd_seq_t**, const char*, int, int) = nullptr;
    int (*f_name)(snd_seq_t*, const char*) = nullptr;
    int (*f_port)(snd_seq_t*, const char*, unsigned, unsigned) = nullptr;
    int (*f_out)(snd_seq_t*, snd_seq_event_t*) = nullptr;
    int (*f_close)(snd_seq_t*) = nullptr;
    double pos_ = 0.0; int step_ = 0, held_ = -1;
};
MPC_PLUGIN_ENTRY(PortSeq)
