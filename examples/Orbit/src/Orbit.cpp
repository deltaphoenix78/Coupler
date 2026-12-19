// Orbit - a generative Euclidean polyrhythm instrument for the MPC (MPC SDK Examples)
//
// Four rings, each a Euclidean rhythm: Hits spread as evenly as possible over
// Steps, turned by Rotate. Rings of different lengths drift against each other
// and realign every few bars - polyrhythm. Every hit strikes a small modal
// instrument (bell, wood, glass, kalimba, drum or gong) tuned to a degree of the
// chosen Scale. Mutate lets hits wander to other notes of the scale, Chance
// thins them out, Humanize loosens the timing: the music keeps evolving.
//
//   transport position ──► step clock (Rate, Swing) ──► 4 rings ──► note events
//                                                                    │  (Chance, Mutate,
//                                                                    │   Accent, Humanize)
//                                                                    ▼
//         12 voices (3 per ring): exciter (mallet pulse) ──► 6 tuned modes ──► pan, Level
//                                                                    │
//                                    ┌───────────────────────────────┤
//                                    ▼                               ▼
//                          ping-pong Echo (3/16, synced)      Space (4-line room)
//                                    └──────────────► (+) ◄──────────┘
//                                                      ▼
//                                              limiter, Volume ──► out L/R
//
// Playing it: with Play = Transport the rings run while the MPC plays, locked to
// the song position (step n of the song is always step n, so every loop and
// locate lands on the same pattern); while the MPC is stopped, holding a pad runs
// them from the top. Play = Hold Key runs only while you hold a key; Always also
// free-runs at the MPC's tempo while stopped. In every mode the last key you
// played transposes the scale (C3 = no transposition).
//
// Realtime notes: all buffers are allocated in prepare(); the sequencer is a few
// integer operations per step; coefficients (sin/exp) are computed per strike and
// every 32 samples during a drum's pitch drop, never per sample.

#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/smoother.h"
#include "dsp/noise.h"
#include "dsp/onepole.h"
#include "dsp/delay_line.h"

#include <cmath>
#include <vector>

using namespace mpc::dsp;

namespace {

// ---------------------------------------------------------------------------
// Parameters. Indices, ids and order are permanent once projects exist.
// ---------------------------------------------------------------------------
enum ParamIndex
{
    kVolume = 0,   // dB (parameter 0: harmless when the MPC nudges it)
    kRate,         // step length: 1/8, 1/16, 1/16T, 1/32
    kSwing,        // %, delays every other step
    kRoot,         // C .. B: the scale's root
    kScale,        // which notes the rings play
    kMutate,       // %, chance a hit plays another note of the scale
    kPlay,         // Transport, Hold Key, Always
    kHumanize,     // %, timing and velocity looseness
    kAccent,       // %, how much softer the hits after each ring's first are
    kDecay,        // %, ring time of every voice (100 = natural)
    kBright,       // %, mallet hardness and overtones
    kEcho,         // %, send to the ping-pong echo
    kSpace,        // %, send to the room
    kRingBase      // then 8 parameters per ring, rings A..D
};
enum RingParam { rSteps = 0, rHits, rRotate, rPitch, rVoice, rLevel, rChance, rPan, kRingParams };
constexpr int kRings = 4;
constexpr int kNumParams = kRingBase + kRings * kRingParams;
static_assert(kNumParams == 45, "parameter count is permanent");
inline int rp(int ring, int p) { return kRingBase + ring * kRingParams + p; }

constexpr int kVoicesPerRing = 3;
constexpr int kVoices = kRings * kVoicesPerRing;
constexpr int kModes = 6;
constexpr int kChunk = 32;

const char* const kRateNames[] = { "1/8", "1/16", "1/16T", "1/32" };
const float kRateBeats[] = { 0.5f, 0.25f, 1.0f / 6.0f, 0.125f };
const char* const kRootNames[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
const char* const kPlayNames[] = { "Transport", "Hold Key", "Always" };

struct ScaleDef { const char* name; int n; int st[7]; };
const ScaleDef kScales[] = {
    { "Major",      7, { 0, 2, 4, 5, 7, 9, 11 } },
    { "Minor",      7, { 0, 2, 3, 5, 7, 8, 10 } },
    { "Dorian",     7, { 0, 2, 3, 5, 7, 9, 10 } },
    { "Lydian",     7, { 0, 2, 4, 6, 7, 9, 11 } },
    { "Penta",      5, { 0, 2, 4, 7, 9 } },
    { "Min Penta",  5, { 0, 3, 5, 7, 10 } },
    { "Hirajoshi",  5, { 0, 2, 3, 7, 8 } },
    { "Pelog",      5, { 0, 1, 3, 7, 8 } },
    { "Whole Tone", 6, { 0, 2, 4, 6, 8, 10 } },
};
constexpr int kNumScales = 9;

// The voices: six modes each (ratio 0 = unused), their weights, a natural ring time,
// and a pitch drop (semitones) for the drum.
struct VoiceDef { const char* name; float ratio[kModes]; float weight[kModes]; float decay; float drop; };
const VoiceDef kVoiceDefs[] = {
    { "Bell",    { 0.5f, 1.0f, 1.183f, 1.506f, 2.0f, 2.514f }, { 0.45f, 1.0f, 0.6f, 0.45f, 0.5f, 0.3f },  3.0f, 0.0f },
    { "Wood",    { 1.0f, 3.98f, 9.92f, 0, 0, 0 },              { 1.0f, 0.45f, 0.22f, 0, 0, 0 },          0.7f, 0.0f },
    { "Glass",   { 1.0f, 2.32f, 4.25f, 6.63f, 9.38f, 12.6f },  { 1.0f, 0.6f, 0.4f, 0.28f, 0.18f, 0.1f },  2.2f, 0.0f },
    { "Kalimba", { 1.0f, 5.6f, 14.2f, 2.01f, 0, 0 },           { 1.0f, 0.32f, 0.12f, 0.08f, 0, 0 },      1.5f, 0.0f },
    { "Drum",    { 1.0f, 1.593f, 2.136f, 2.296f, 2.653f, 2.918f }, { 1.0f, 0.6f, 0.45f, 0.35f, 0.3f, 0.25f }, 0.45f, 7.0f },
    { "Gong",    { 1.0f, 1.52f, 2.03f, 2.31f, 2.89f, 3.71f },  { 0.9f, 1.0f, 0.8f, 0.6f, 0.5f, 0.4f },   5.0f, 0.0f },
};
constexpr int kNumVoiceDefs = 6;

// A strike waiting for its (humanized) time.
struct Event { long long time; int ring; float note; float vel; };

// A compact 4-line room (the same design as examples/Modal's): allpass diffusion into a
// feedback delay network with a Householder-style mix and damping.
class Room
{
public:
    void prepare(double sr)
    {
        sr_ = (float)sr;
        const float s = sr_ / 44100.0f;
        for (int i = 0; i < 4; ++i) { line_[i].prepare((int)(kBase[i] * s) + 64); damp_[i].setCutoff(5500.0f, sr); }
        const int ap[3] = { 142, 379, 277 };
        for (int k = 0; k < 3; ++k) { apLen_[k] = (int)(ap[k] * s); ap_[k].prepare(apLen_[k] + 4); }
        for (int i = 0; i < 4; ++i) fb_[i] = std::pow(10.0f, -3.0f * kBase[i] / (2.4f * 44100.0f));   // ~2.4 s
        modInc_ = 0.29f / sr_;
    }
    void reset() { for (auto& l : line_) l.reset(); for (auto& a : ap_) a.reset(); for (auto& d : damp_) d.reset(); modPhase_ = 0.0f; }
    void process(float in, float& outL, float& outR)
    {
        const float s = sr_ / 44100.0f;
        float x = in;
        for (int k = 0; k < 3; ++k)
        {
            const float d = ap_[k].readInt(apLen_[k]);
            const float w = x + 0.62f * d;
            ap_[k].write(w);
            x = d - 0.62f * w;
        }
        modPhase_ += modInc_; if (modPhase_ >= 1.0f) modPhase_ -= 1.0f;
        const float m = fastSin01(modPhase_) * 5.0f;
        float v[4];
        v[0] = line_[0].readLinear(kBase[0] * s + m);
        v[1] = line_[1].readLinear(kBase[1] * s - m);
        v[2] = line_[2].readInt((int)(kBase[2] * s));
        v[3] = line_[3].readInt((int)(kBase[3] * s));
        const float half = 0.5f * (v[0] + v[1] + v[2] + v[3]);
        line_[0].write( x + damp_[0].process(v[0] - half) * fb_[0]);
        line_[1].write(-x + damp_[1].process(v[1] - half) * fb_[1]);
        line_[2].write( x + damp_[2].process(v[2] - half) * fb_[2]);
        line_[3].write(-x + damp_[3].process(v[3] - half) * fb_[3]);
        outL = (v[0] + v[2]) * 0.6f;
        outR = (v[1] + v[3]) * 0.6f;
    }
private:
    static constexpr float kBase[4] = { 1447.0f, 1867.0f, 2293.0f, 2741.0f };
    DelayLine line_[4], ap_[3];
    int apLen_[3] = { 142, 379, 277 };
    OnePoleLP damp_[4];
    float fb_[4] = {};
    float sr_ = 44100.0f, modPhase_ = 0.0f, modInc_ = 0.0f;
};
constexpr float Room::kBase[4];

struct Voice
{
    bool  active = false;
    int   n = 0;                              // modes in use
    float x[kModes] = {}, y[kModes] = {};     // resonator state
    float e[kModes] = {}, r[kModes] = {};     // tuning (2 sin(w/2)) and decay per sample
    float g[kModes] = {};                     // input gain per mode
    float ratio[kModes] = {};
    float f0 = 220.0f, drop = 0.0f, dropEnv = 0.0f, dropMul = 1.0f;
    float pulseC = 1.0f, pulseS = 0.0f, pr = 1.0f, pi = 0.0f;   // half-sine mallet pulse by rotation
    int   pulseLeft = 0;
    float pulseNorm = 1.0f;
    float clickNoise = 0.0f, clickDecay = 0.0f;
    float panL = 0.7f, panR = 0.7f;
    float fade = 1.0f, fadeStep = 0.0f;       // stolen: fades out, then the pending strike starts
    bool  pending = false;
    Event next{};
    float energy = 0.0f;
};

} // namespace

class Orbit : public mpc::Plugin
{
public:
    Orbit() : mpc::Plugin(makeInfo())
    {
        std::vector<std::string> scales, voices;
        for (const ScaleDef& s : kScales) scales.push_back(s.name);
        for (const VoiceDef& v : kVoiceDefs) voices.push_back(v.name);

        addParam(mpc::floatParam ("volume",   "Volume",    -48.0f, 6.0f,  -6.0f, "dB", 1));
        addParam(mpc::choiceParam("rate",     "Rate",      std::vector<std::string>(kRateNames, kRateNames + 4), 1));
        addParam(mpc::floatParam ("swing",    "Swing",       0.0f, 75.0f,  0.0f, "%", 0));
        addParam(mpc::choiceParam("root",     "Root",      std::vector<std::string>(kRootNames, kRootNames + 12), 0));
        addParam(mpc::choiceParam("scale",    "Scale",     scales, 4));
        addParam(mpc::floatParam ("mutate",   "Mutate",      0.0f, 100.0f, 15.0f, "%", 0));
        addParam(mpc::choiceParam("play",     "Play",      std::vector<std::string>(kPlayNames, kPlayNames + 3), 0));
        addParam(mpc::floatParam ("humanize", "Humanize",    0.0f, 100.0f, 10.0f, "%", 0));
        addParam(mpc::floatParam ("accent",   "Accent",      0.0f, 100.0f, 40.0f, "%", 0));
        addParam(mpc::floatParam ("decay",    "Decay",      25.0f, 300.0f, 100.0f, "%", 0));
        addParam(mpc::floatParam ("bright",   "Brightness",  0.0f, 100.0f, 55.0f, "%", 0));
        addParam(mpc::floatParam ("echo",     "Echo",        0.0f, 100.0f, 25.0f, "%", 0));
        addParam(mpc::floatParam ("space",    "Space",       0.0f, 100.0f, 30.0f, "%", 0));

        const char* letters[kRings] = { "a", "b", "c", "d" };
        const char* Letters[kRings] = { "A", "B", "C", "D" };
        // Defaults: four rings of different lengths (16, 12, 7, 9) so they drift against each other.
        const int   defSteps[kRings] = { 16, 12, 7, 9 }, defHits[kRings] = { 5, 5, 3, 4 }, defRot[kRings] = { 0, 2, 0, 1 };
        const int   defPitch[kRings] = { -5, 2, 7, 4 }, defVoice[kRings] = { 1, 3, 2, 0 };
        const float defPan[kRings]   = { 0.0f, -35.0f, 40.0f, 15.0f };
        for (int r = 0; r < kRings; ++r)
        {
            auto id = [&](const char* s) { return std::string(letters[r]) + "_" + s; };
            auto nm = [&](const char* s) { return std::string(Letters[r]) + " " + s; };
            addParam(mpc::intParam(id("steps").c_str(), nm("Steps").c_str(),  1, 16, defSteps[r]));
            addParam(mpc::intParam(id("hits").c_str(), nm("Hits").c_str(),   0, 16, defHits[r]));
            addParam(mpc::intParam(id("rotate").c_str(), nm("Rotate").c_str(), 0, 15, defRot[r]));
            addParam(mpc::intParam(id("pitch").c_str(), nm("Pitch").c_str(),  -7, 14, defPitch[r]));
            addParam(mpc::choiceParam(id("voice").c_str(), nm("Voice").c_str(),  voices, defVoice[r]));
            addParam(mpc::floatParam(id("level").c_str(), nm("Level").c_str(),  0.0f, 100.0f, 75.0f, "%", 0));
            addParam(mpc::floatParam(id("chance").c_str(), nm("Chance").c_str(), 0.0f, 100.0f, 100.0f, "%", 0));
            addParam(mpc::floatParam(id("pan").c_str(), nm("Pan").c_str(),  -100.0f, 100.0f, defPan[r], "", 0));
        }

        // Programs. Globals: Volume, Rate, Swing, Root, Scale, Mutate, Play, Humanize, Accent, Decay, Bright, Echo, Space.
        // Rings: Steps, Hits, Rotate, Pitch (scale degree), Voice (0 Bell, 1 Wood, 2 Glass, 3 Kalimba, 4 Drum, 5 Gong),
        //        Level, Chance, Pan.
        program("Orbit",           { -6, 1,  0, 0, 4, 15, 0, 10, 40, 100, 55, 25, 30 },
                {{ {16,5,0,-5,1,75,100,0}, {12,5,2,2,3,70,100,-35}, {7,3,0,7,2,65,100,40}, {9,4,1,4,0,55,90,15} }});
        program("Gamelan",         { -11, 1,  0, 2, 7, 20, 0, 10, 45, 120, 60, 20, 40 },
                {{ {16,3,0,-7,5,70,100,0}, {8,5,0,0,0,70,100,-40}, {12,7,3,4,0,60,100,40}, {5,2,0,9,2,55,85,10} }});
        program("Tresillo Drums",  { -6, 1, 15, 9, 5, 10, 0, 15, 50, 100, 50, 15, 15 },
                {{ {8,3,0,-7,4,85,100,0}, {16,5,2,-3,4,70,100,-25}, {12,4,1,5,1,60,100,30}, {16,9,0,9,1,45,70,-10} }});
        program("Glass Rain",      { -8, 3,  0, 4, 4, 40, 0, 20, 30, 120, 65, 40, 45 },
                {{ {16,7,0,7,2,60,90,-30}, {13,5,0,9,2,60,90,30}, {11,4,3,11,2,55,85,-10}, {7,3,0,14,2,50,80,10} }});
        program("Kalimba Lullaby", { -6, 0, 20, 7, 0, 15, 0, 15, 35, 110, 45, 30, 30 },
                {{ {8,3,0,0,3,75,100,-15}, {6,4,1,4,3,65,100,25}, {5,2,0,7,3,60,95,-35}, {7,3,2,9,3,55,90,35} }});
        program("Polymeter 5:7",   { -6, 1,  0, 2, 5, 10, 0, 10, 45, 100, 55, 20, 25 },
                {{ {5,2,0,0,1,75,100,-20}, {7,3,0,4,0,60,100,20}, {9,4,0,7,3,60,100,-40}, {11,5,0,9,2,55,100,40} }});
        program("Deep Gongs",      { -8, 0,  0, 9, 1, 10, 0, 10, 30, 140, 40, 15, 60 },
                {{ {16,2,0,-7,5,75,100,0}, {12,3,0,-3,5,60,100,-30}, {10,3,1,0,0,55,100,30}, {7,2,0,4,0,45,90,0} }});
        program("Clockwork",       { -6, 1,  0, 0, 2,  5, 0,  0, 70, 80, 60, 10, 15 },
                {{ {16,6,0,0,1,70,100,-20}, {15,7,0,2,3,60,100,20}, {14,5,0,4,1,60,100,-40}, {16,11,3,7,3,45,100,40} }});
    }

    void prepare(double sampleRate, int maxBlockSize) override
    {
        (void)maxBlockSize;
        sr_ = (float)sampleRate;
        echoL_.prepare((int)(2.1f * sr_)); echoR_.prepare((int)(2.1f * sr_));
        echoLp_[0].setCutoff(4200.0f, sampleRate); echoLp_[1].setCutoff(4200.0f, sampleRate);
        echoHp_[0].setCutoff(150.0f, sampleRate); echoHp_[1].setCutoff(150.0f, sampleRate);
        echoTime_.setTime(80.0f, sampleRate);
        room_.prepare(sampleRate);
        vol_.setTime(30.0f, sampleRate);
        reset();
    }

    void reset() override
    {
        for (Voice& v : voices_) { v = Voice(); }
        echoL_.reset(); echoR_.reset(); room_.reset();
        for (int c = 0; c < 2; ++c) { echoLp_[c].reset(); echoHp_[c].reset(); }
        numEvents_ = 0;
        clock_ = 0;
        running_ = false;
        internalPos_ = 0.0;
        nextStep_ = 0;
        keysHeld_ = 0;
        vol_.snap(dbToGain(get(kVolume)));
        echoTime_.snap(echoSamples(120.0f));
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : nullptr;
        if (echoL_.maxDelay() == 0) { for (int i = 0; i < n; ++i) { outL[i] = 0.0f; if (outR) outR[i] = 0.0f; } return; }

        // ---- MIDI: keys transpose the scale; Hold Key runs the rings while a key is down -------
        for (int k = 0; k < ctx.numMidiEvents; ++k)
        {
            const mpc::MidiEvent& e = ctx.midi[k];
            if (e.isNoteOn())
            {
                transpose_ = (int)e.data[1] - 60;
                if (keysHeld_++ == 0 && getInt(kPlay) != 2) { internalPos_ = 0.0; restart_ = true; }
            }
            else if (e.isNoteOff()) keysHeld_ = std::max(0, keysHeld_ - 1);
            else if (e.isController() && e.data[1] == 123) keysHeld_ = 0;   // all notes off
        }

        // ---- the step clock ---------------------------------------------------------------------
        const float bpm = (ctx.transport.tempoValid && ctx.transport.bpm > 1.0) ? (float)ctx.transport.bpm : 120.0f;
        const int   rate = mpc::clamp(getInt(kRate), 0, 3);
        const double stepsPerSample = (double)bpm / 60.0 / (double)sr_ / (double)kRateBeats[rate];
        const int   play = mpc::clamp(getInt(kPlay), 0, 2);
        const bool  hostRunning = ctx.transport.playing && ctx.transport.ppqValid;
        // Transport and Always follow the song position while the MPC plays. While it is stopped,
        // Always free-runs and Transport runs while a key or pad is held (so pads audition it);
        // Hold Key always runs from the first key, for as long as a key is held.
        const bool followHost = play != 1 && hostRunning;
        bool run = false;
        double pos = 0.0;
        if (followHost)
        {
            run = true;
            pos = ctx.transport.ppqPos / (double)kRateBeats[rate];
        }
        else
        {
            run = play == 2 || keysHeld_ > 0;
            pos = internalPos_;
        }
        if (run && (!running_ || restart_ || std::fabs(pos - lastPos_) > 1.0))
            nextStep_ = (long long)std::ceil(pos - 1e-7);   // (re)start: the next step boundary, step 0 at 0
        restart_ = false;
        running_ = run;

        const float swing = get(kSwing) * 0.01f * 0.5f;   // odd steps are late by up to half a step
        if (run)
        {
            for (int i = 0; i < n; ++i)
            {
                const double t = (double)nextStep_ + ((nextStep_ & 1) ? swing : 0.0);
                if (pos >= t) { triggerStep(nextStep_, clock_ + i, bpm); ++nextStep_; }
                pos += stepsPerSample;
            }
            lastPos_ = pos;
            if (!followHost) internalPos_ = pos;
        }

        // ---- render, splitting the block at strike times ----------------------------------------
        const float bright = get(kBright) * 0.01f;
        const float decayMul = get(kDecay) * 0.01f;
        const float echoSend = get(kEcho) * 0.01f, spaceSend = get(kSpace) * 0.01f;
        echoTime_.setTarget(echoSamples(bpm));
        vol_.setTarget(dbToGain(get(kVolume)));

        float mixL[512], mixR[512];
        for (int base = 0; base < n; base += 512)
        {
            const int len = std::min(512, n - base);
            for (int i = 0; i < len; ++i) mixL[i] = mixR[i] = 0.0f;
            int at = 0;
            while (at < len)
            {
                // start every event due by now
                while (numEvents_ > 0 && events_[0].time <= clock_ + base + at)
                {
                    const Event ev = events_[0];
                    for (int k = 1; k < numEvents_; ++k) events_[k - 1] = events_[k];
                    --numEvents_;
                    strike(ev, bright, decayMul);
                }
                int end = len;
                if (numEvents_ > 0) end = (int)std::min<long long>(len, std::max<long long>(at + 1, events_[0].time - clock_ - base));
                end = std::min(end, at + kChunk);
                for (Voice& v : voices_) if (v.active) renderVoice(v, mixL + at, mixR + at, end - at, bright, decayMul);
                at = end;
            }

            // ---- effects and output -------------------------------------------------------------
            for (int i = 0; i < len; ++i)
            {
                const float dl = mixL[i], dr = mixR[i];
                const float mono = 0.5f * (dl + dr);
                // ping-pong echo: the send enters the left line, each line feeds the other
                const float d = echoTime_.process();
                const float el = echoL_.readLinear(d), er = echoR_.readLinear(d);
                echoL_.write(mono * echoSend + echoLp_[0].process(echoHp_[0].process(er)) * 0.42f);
                echoR_.write(echoLp_[1].process(echoHp_[1].process(el)) * 0.42f);
                float rl, rr;
                room_.process((mono + 0.3f * (el + er)) * spaceSend * 0.5f, rl, rr);
                const float g = vol_.process();
                const float yl = limit((dl + el * 0.8f + rl) * g);
                const float yr = limit((dr + er * 0.8f + rr) * g);
                outL[base + i] = yl;
                if (outR) outR[base + i] = yr;
            }
        }
        clock_ += n;
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "Orbit";
        info.vendor       = "MPC SDK Examples";
        info.uniqueId     = MPC_FOURCC(kUid[0], kUid[1], kUid[2], kUid[3]);
        info.version      = 1000;
        info.isInstrument = true;
        info.numInputs    = 0;
        info.numOutputs   = 2;
        info.tailSamples  = 44100 * 8;
        return info;
    }
    static constexpr char kUid[5] = "MxOb";

    void program(const char* name, std::vector<float> globals, const std::vector<std::vector<float>>& rings)
    {
        for (const auto& r : rings) globals.insert(globals.end(), r.begin(), r.end());
        addProgram(name, globals);
    }

    // Hits reads "5 of 16" (the ring's Steps), Pitch names the note it plays.
    bool formatValue(int index, float plain, std::string& out) override
    {
        if (index < kRingBase) return false;
        const int ring = (index - kRingBase) / kRingParams, p = (index - kRingBase) % kRingParams;
        if (p == rHits)
        {
            const int steps = mpc::clamp(getInt(rp(ring, rSteps)), 1, 16);
            out = std::to_string(std::min((int)std::lround(plain), steps)) + " of " + std::to_string(steps);
            return true;
        }
        if (p == rPitch)
        {
            const ScaleDef& sc = kScales[mpc::clamp(getInt(kScale), 0, kNumScales - 1)];
            const int degree = (int)std::lround(plain);
            const int oct = (int)std::floor((float)degree / (float)sc.n);
            const int note = 60 + mpc::clamp(getInt(kRoot), 0, 11) + sc.st[degree - oct * sc.n] + 12 * oct;
            out = std::string(kRootNames[note % 12]) + std::to_string(note / 12 - 2);
            return true;
        }
        return false;
    }

    float echoSamples(float bpm) const { return std::min(2.0f * sr_, 0.75f * 60.0f / std::max(30.0f, bpm) * sr_); }

    static float limit(float x)
    {
        const float a = std::fabs(x);
        if (a <= 0.8f) return x;
        const float y = 0.8f + 0.15f * fastTanh((a - 0.8f) * 6.6667f);   // ceiling 0.95 (-0.45 dB)
        return x < 0.0f ? -y : y;
    }

    // ---- sequencer ---------------------------------------------------------------------------------
    static bool euclidHit(int step, int steps, int hits, int rotate)
    {
        if (steps < 1 || hits < 1) return false;
        hits = std::min(hits, steps);
        const int idx = (int)(((long long)step % steps + steps) % steps);
        const int i = (idx + rotate) % steps;
        return (i * hits) % steps < hits;   // Bresenham: hits spread as evenly as possible
    }

    void triggerStep(long long step, long long time, float bpm)
    {
        const ScaleDef& sc = kScales[mpc::clamp(getInt(kScale), 0, kNumScales - 1)];
        const int root = mpc::clamp(getInt(kRoot), 0, 11);
        const float mutate = get(kMutate) * 0.01f;
        const float human = get(kHumanize) * 0.01f;
        const float accent = get(kAccent) * 0.01f;
        const float stepSamples = 60.0f / bpm * sr_ * 0.25f;
        for (int r = 0; r < kRings; ++r)
        {
            const int steps = mpc::clamp(getInt(rp(r, rSteps)), 1, 16);
            const int hits  = getInt(rp(r, rHits));
            const int rot   = mpc::clamp(getInt(rp(r, rRotate)), 0, 15) % steps;
            if (!euclidHit((int)(step % 65536), steps, hits, rot)) continue;
            if (rng_.nextFloat() * 100.0f >= get(rp(r, rChance))) continue;
            int degree = getInt(rp(r, rPitch));
            if (rng_.nextFloat() < mutate)
            {
                static const int kMoves[] = { -3, -2, -1, 1, 2, 3, 4, 5 };
                degree += kMoves[(int)(rng_.nextFloat() * 8.0f) & 7];
            }
            const int oct = (int)std::floor((float)degree / (float)sc.n);
            const int idx = degree - oct * sc.n;
            const int note = mpc::clamp(60 + root + transpose_ + sc.st[idx] + 12 * oct, 24, 108);
            // the ring's first step is its downbeat: full velocity, the rest Accent softer
            const bool downbeat = ((step % steps) + steps) % steps == 0;
            float vel = downbeat ? 1.0f : 1.0f - 0.55f * accent;
            vel *= 1.0f - 0.35f * human * rng_.nextFloat();
            const long long delay = (long long)(human * rng_.nextFloat() * std::min(0.012f * sr_, 0.2f * stepSamples));
            queue({ time + delay, r, (float)note, vel });
        }
    }

    void queue(const Event& ev)
    {
        if (numEvents_ >= kMaxEvents) return;
        int k = numEvents_++;
        while (k > 0 && events_[k - 1].time > ev.time) { events_[k] = events_[k - 1]; --k; }
        events_[k] = ev;
    }

    // ---- voices --------------------------------------------------------------------------------------
    void strike(const Event& ev, float bright, float decayMul)
    {
        // each ring has three voices: take a free one, else the quietest, which fades out first
        Voice* best = nullptr;
        for (int k = 0; k < kVoicesPerRing; ++k)
        {
            Voice& v = voices_[ev.ring * kVoicesPerRing + k];
            if (!v.active) { best = &v; break; }
            if (!best || v.energy < best->energy) best = &v;
        }
        if (best->active)
        {
            best->pending = true;
            best->next = ev;
            best->fadeStep = 1.0f / 48.0f;
            return;
        }
        start(*best, ev, bright, decayMul);
    }

    void start(Voice& v, const Event& ev, float bright, float decayMul)
    {
        const VoiceDef& def = kVoiceDefs[mpc::clamp(getInt(rp(ev.ring, rVoice)), 0, kNumVoiceDefs - 1)];
        const float level = get(rp(ev.ring, rLevel)) * 0.01f;
        const float pan = get(rp(ev.ring, rPan)) * 0.01f;
        const float th = (pan + 1.0f) * 0.25f * kPi;
        v = Voice();
        v.active = true;
        v.panL = std::cos(th) * 1.41421356f;
        v.panR = std::sin(th) * 1.41421356f;
        v.f0 = 440.0f * std::pow(2.0f, (ev.note - 69.0f) / 12.0f);
        v.drop = def.drop;
        v.dropEnv = def.drop > 0.0f ? 1.0f : 0.0f;
        v.dropMul = std::exp(-(float)kChunk / (0.045f * sr_));
        const float amp = ev.vel * ev.vel * level * level;
        // velocity and Brightness open up the overtones and shorten the mallet
        const float tilt = (1.0f - bright) * 1.3f + (1.0f - ev.vel) * 0.6f;
        float sumsq = 0.0f;
        for (int m = 0; m < kModes; ++m)
        {
            if (def.ratio[m] <= 0.0f) continue;
            const float f = v.f0 * def.ratio[m];
            if (f > 0.45f * sr_) continue;
            const int k = v.n++;
            v.ratio[k] = def.ratio[m];
            v.g[k] = def.weight[m] * std::pow(def.ratio[m], -tilt);
            sumsq += v.g[k] * v.g[k];
            const float t60 = def.decay * decayMul / (1.0f + 0.35f * (def.ratio[m] - 1.0f));
            v.r[k] = std::exp(-6.9078f / (std::max(0.02f, t60) * sr_));
        }
        const float norm = sumsq > 0.0f ? amp * 0.75f / std::sqrt(sumsq) : 0.0f;
        for (int k = 0; k < v.n; ++k) v.g[k] *= norm;
        retune(v);
        // the mallet: a half-sine pulse, 0.15 .. 2 ms (shorter = brighter)
        // (never longer than half the fundamental's period, or the pulse would cancel the note itself)
        const float pulseMs = std::min(0.15f + 1.6f * (1.0f - bright) * (1.0f - bright) * (1.2f - 0.4f * ev.vel), 500.0f / v.f0);
        v.pulseLeft = std::max(2, (int)(pulseMs * 0.001f * sr_));
        v.pulseC = std::cos(kPi / (float)v.pulseLeft);
        v.pulseS = std::sin(kPi / (float)v.pulseLeft);
        v.pr = 1.0f; v.pi = 0.0f;
        v.pulseNorm = kPi / (2.0f * (float)v.pulseLeft);   // 1 / area of the pulse
        v.clickNoise = amp * 0.08f * (0.3f + bright);
        v.clickDecay = std::exp(-1.0f / (0.0015f * sr_));
        v.energy = amp;
    }

    void retune(Voice& v)
    {
        const float f = v.f0 * std::exp2(v.drop * v.dropEnv / 12.0f);
        for (int k = 0; k < v.n; ++k)
        {
            const float w = 2.0f * kPi * std::min(f * v.ratio[k], 0.45f * sr_) / sr_;
            v.e[k] = 2.0f * std::sin(0.5f * w);
        }
    }

    void renderVoice(Voice& v, float* outL, float* outR, int len, float bright, float decayMul)
    {
        const int nm = v.n;
        float peak = 0.0f;
        for (int i = 0; i < len; ++i)
        {
            float in = 0.0f;
            if (v.pulseLeft > 0)
            {
                const float nr = v.pr * v.pulseC - v.pi * v.pulseS;
                v.pi = v.pr * v.pulseS + v.pi * v.pulseC;
                v.pr = nr;
                in = std::max(0.0f, v.pi) * v.pulseNorm;
                --v.pulseLeft;
            }
            float s = 0.0f;
            for (int k = 0; k < nm; ++k)
            {
                v.x[k] = v.r[k] * (v.x[k] - v.e[k] * v.y[k]) + in * v.g[k];
                v.y[k] = v.r[k] * v.y[k] + v.e[k] * v.x[k];
                s += v.y[k];
            }
            if (v.clickNoise > 1.0e-5f) { s += v.clickNoise * rng_.nextBipolar(); v.clickNoise *= v.clickDecay; }
            s *= v.fade;
            outL[i] += s * v.panL;
            outR[i] += s * v.panR;
            peak = std::max(peak, std::fabs(s));
            if (v.fadeStep > 0.0f) v.fade -= v.fadeStep;
            if (v.fade <= 0.0f) break;
        }
        v.energy = peak;
        if (v.dropEnv > 1.0e-3f) { v.dropEnv *= v.dropMul; retune(v); }
        if (v.fade <= 0.0f)
        {
            const bool pend = v.pending;
            const Event ev = v.next;
            v.active = false;
            if (pend) start(v, ev, bright, decayMul);
            return;
        }
        if (v.pulseLeft == 0 && peak < 1.0e-5f) v.active = false;
    }

    static constexpr int kMaxEvents = 64;

    float sr_ = 44100.0f;
    Voice voices_[kVoices];
    Event events_[kMaxEvents];
    int   numEvents_ = 0;
    long long clock_ = 0, nextStep_ = 0;
    double internalPos_ = 0.0, lastPos_ = 0.0;
    bool  running_ = false, restart_ = false;
    int   keysHeld_ = 0, transpose_ = 0;
    Xorshift32 rng_{0xC0FFEEu};

    DelayLine echoL_, echoR_;
    OnePoleLP echoLp_[2];
    OnePoleHP echoHp_[2];
    Smoother  echoTime_, vol_;
    Room room_;
};

MPC_PLUGIN_ENTRY(Orbit)
