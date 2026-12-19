// Modal.cpp - a modal-synthesis instrument for the MPC: mallets, glass, bells, plates, strings and drums.
//
// SPDX-License-Identifier: MIT
//
// Every note strikes (or bows) a virtual object. The object is a bank of up to 24 resonators ("modes"), one per
// natural frequency of the object; each rings at its own pitch, with its own loudness and decay. That is how real
// struck and bowed things sound, and why this instrument sounds acoustic rather than synthetic.
//
// Signal flow, per voice (8 voices):
//
//   EXCITER  mallet  (a smooth pulse: soft = wide and dark, hard = narrow and bright)
//            pluck   (a very short pulse plus a click of noise)
//            bow     (filtered noise that keeps feeding the object while the key is held)
//            brush   (a burst of filtered noise that dies away over "Exc Time")
//            + Noise (a short "thwack" of noise on top of any exciter)
//      |
//      v
//   RESONATOR  24 modes tuned by the Model's frequency ratios (bent by Inharmonic), each with
//              loudness  from Position (where it is struck), Brightness, velocity and the mod wheel
//              decay     from Decay and Material (wood loses its high modes quickly, metal rings evenly)
//              pan       from Spread (alternate modes left and right, like a wide instrument)
//              On key release the decays shorten according to Damping (a hand on the bar).
//      |
//      v  sum of voices
//   ROOM     a small 4-line feedback delay network (Space = mix, Room Size)
//      |
//   VOLUME -> soft limiter (transparent below -2 dBFS) -> out L/R
//
// The resonators are "magic circle" oscillators with damping:  x = r (x - e y) + input;  y = r y + e x
// with e = 2 sin(w/2). Unlike a biquad in single precision this stays exactly in tune at low notes, and changing e
// (pitch bend, Pitch Drop) does not change the amplitude. Three multiplies and two adds per mode per sample,
// plus two for the stereo pan. CPU on a Cortex-A17: roughly 1 % per sounding voice with 24 modes.
//
// Coefficients that need exp/pow/sin are computed when a note starts, when a sound parameter changes, or every 32
// samples while the pitch moves (bend, Pitch Drop): never per sample.

#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/smoother.h"
#include "dsp/voice.h"
#include "dsp/noise.h"
#include "dsp/onepole.h"
#include "dsp/biquad.h"
#include "dsp/delay_line.h"
#include "dsp/midi_cc.h"

#include <cmath>
#include <cstring>

using namespace mpc::dsp;

namespace {

constexpr int kModes = 24;       // resonators per voice
constexpr int kVoices = 8;
constexpr int kChunk = 32;       // control-rate interval (samples)
constexpr int kNumModels = 7;
// Exciter levels, measured: a mallet note at velocity 100 peaks near -12 dBFS at the default volume, a bowed note
// sits near -22 dBFS RMS. The modes all start in phase on a strike, so the peak is far above the sum's RMS.
constexpr float kStrikeGain = 0.9f;
constexpr float kBowGain = 0.016f;

// Four modes are processed at once as one 4-wide vector (NEON on the MPC, SSE on a computer). The four lanes are
// independent resonators, so this also hides the latency of each resonator's feedback (x needs y, y needs x).
typedef float f4 __attribute__((vector_size(16)));
constexpr int kQuads = kModes / 4;
inline void setLane(f4* a, int k, float v) { a[k >> 2][k & 3] = v; }
inline float sum4(f4 v) { return (v[0] + v[1]) + (v[2] + v[3]); }

enum Model { kBar, kMarimba, kGlass, kBell, kPlate, kString, kDrum };
enum Exciter { kMallet, kPluck, kBow, kBrush };

// Sine for 0 <= x <= ~1.6 (Taylor series to x^9: relative error < 4e-6), used to retune modes at control rate.
inline float sinSmall(float x)
{
    const float x2 = x * x;
    return x * (1.0f - x2 * (1.0f / 6.0f - x2 * (1.0f / 120.0f - x2 * (1.0f / 5040.0f - x2 * (1.0f / 362880.0f)))));
}

// A cheap, repeatable hash in [0,1) for per-mode pan patterns.
inline float hash01(int i)
{
    uint32_t h = (uint32_t)i * 2654435761u;
    h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
    return (float)(h & 0xFFFFFF) / 16777216.0f;
}

// ---------------------------------------------------------------------------------------------------------------
// Physical models: frequency ratios of the first 24 modes (relative to the played note) and their weights.
// ---------------------------------------------------------------------------------------------------------------
struct ModelTable
{
    float ratio[kModes];
    float weight[kModes];
    bool  oneDimensional;   // strings and bars: Position follows the mode shapes sin(pi * n * p)
};

void buildModels(ModelTable* t)
{
    // Free-free beam (a xylophone bar without tuning): f ~ beta^2.
    double beta[kModes] = {4.7300, 7.8532, 10.9956, 14.1372};
    for (int n = 4; n < kModes; ++n) beta[n] = (2.0 * n + 3.0) * 3.14159265358979 / 2.0;

    for (int n = 0; n < kModes; ++n)
    {
        ModelTable& bar = t[kBar];
        bar.ratio[n] = (float)((beta[n] / beta[0]) * (beta[n] / beta[0]));
        bar.weight[n] = 1.0f;

        // Marimba: the bar is undercut so its first three modes sit at 1 : 4 : 10; the rest follow the beam.
        ModelTable& mar = t[kMarimba];
        const float tuned[3] = {1.0f, 3.98f, 9.92f};
        mar.ratio[n] = n < 3 ? tuned[n] : (float)(9.92 * (beta[n] / beta[2]) * (beta[n] / beta[2]));
        mar.weight[n] = n == 0 ? 1.0f : (n == 1 ? 0.7f : (n == 2 ? 0.6f : 0.35f));

        // String: harmonics.
        ModelTable& str = t[kString];
        str.ratio[n] = (float)(n + 1);
        str.weight[n] = 1.0f;
    }
    t[kBar].oneDimensional = t[kMarimba].oneDimensional = t[kString].oneDimensional = true;

    // Glass / singing bowl: bending modes of a ring, f ~ k (k^2 - 1) / sqrt(k^2 + 1), k = 2, 3, ...
    // Each comes as a slightly split pair (real glasses are never perfectly round), which makes them shimmer.
    {
        ModelTable& g = t[kGlass];
        const double f2 = 2.0 * 3.0 / std::sqrt(5.0);
        for (int i = 0; i < kModes / 2; ++i)
        {
            const double k = i + 2.0;
            const float r = (float)((k * (k * k - 1.0) / std::sqrt(k * k + 1.0)) / f2);
            g.ratio[2 * i] = r;
            g.ratio[2 * i + 1] = r * 1.0011f;
            g.weight[2 * i] = g.weight[2 * i + 1] = 0.75f / std::sqrt((float)(i + 1));
        }
        g.oneDimensional = false;
    }

    // Church bell (minor-third bell), relative to the "prime": hum, prime, tierce, quint, nominal, then the upper
    // partials. The eight lowest come as slightly split pairs, which gives a bell its slow beating; 8 + 8 + 8 = 24.
    {
        ModelTable& b = t[kBell];
        const float partial[16] = {0.5f, 1.0f, 1.183f, 1.506f, 2.0f, 2.514f, 2.662f, 3.011f,
                                   4.166f, 5.433f, 6.796f, 8.215f, 9.81f, 11.52f, 13.37f, 15.38f};
        const float w[16] = {0.8f, 1.0f, 0.85f, 0.45f, 0.9f, 0.55f, 0.5f, 0.45f, 0.55f, 0.45f, 0.4f, 0.34f, 0.28f, 0.22f, 0.18f, 0.14f};
        int k = 0;
        for (int i = 0; i < 16; ++i)
        {
            const int copies = i < 8 ? 2 : 1;
            for (int c = 0; c < copies; ++c, ++k)
            {
                b.ratio[k] = partial[i] * (c ? 1.0017f : 1.0f);
                b.weight[k] = w[i] * (copies == 2 ? 0.7f : 1.0f);
            }
        }
        b.oneDimensional = false;
    }

    // Rectangular plate, simply supported, aspect ratio 1 : 1.41: f ~ m^2 + (1.41 n)^2. The 24 lowest, sorted.
    {
        ModelTable& p = t[kPlate];
        float vals[64]; int nv = 0;
        for (int m = 1; m <= 8; ++m)
            for (int n = 1; n <= 8; ++n) vals[nv++] = (float)(m * m) + 1.988f * (float)(n * n);
        for (int i = 1; i < nv; ++i) { float v = vals[i]; int j = i - 1; while (j >= 0 && vals[j] > v) { vals[j + 1] = vals[j]; --j; } vals[j + 1] = v; }
        for (int i = 0; i < kModes; ++i) { p.ratio[i] = vals[i] / vals[0]; p.weight[i] = 0.8f; }
        p.oneDimensional = false;
    }

    // Circular membrane (drum head): zeros of the Bessel functions, relative to the lowest.
    {
        ModelTable& d = t[kDrum];
        const float r[kModes] = {1.000f, 1.593f, 2.136f, 2.296f, 2.653f, 2.918f, 3.156f, 3.501f, 3.600f, 3.652f, 4.060f, 4.154f,
                                 4.480f, 4.601f, 4.832f, 4.903f, 5.131f, 5.412f, 5.494f, 5.540f, 5.556f, 5.976f, 6.040f, 6.153f};
        for (int i = 0; i < kModes; ++i) { d.ratio[i] = r[i]; d.weight[i] = 1.0f / std::sqrt(1.0f + 0.6f * (float)i); }
        d.oneDimensional = false;
    }
}

// ---------------------------------------------------------------------------------------------------------------
// The room: Schroeder allpass diffusion into a 4-line feedback delay network with a Householder matrix,
// damping in the loop and slow modulation of two lines (so long tails do not ring metallically).
// ---------------------------------------------------------------------------------------------------------------
class Room
{
public:
    void prepare(double sr)
    {
        sr_ = (float)sr;
        const float s = sr_ / 44100.0f;
        for (int i = 0; i < 4; ++i) { line_[i].prepare((int)(kBase[i] * 1.7f * s) + 64); damp_[i].setCutoff(6500.0f, sr); }
        ap_[0].prepare((int)(142 * s) + 4);  apLen_[0] = (int)(142 * s);
        ap_[1].prepare((int)(379 * s) + 4);  apLen_[1] = (int)(379 * s);
        ap_[2].prepare((int)(277 * s) + 4);  apLen_[2] = (int)(277 * s);
        size_.setTime(200.0f, sr);
        size_.snap(1.0f);
        setSize(0.5f, true);
        modInc_ = 0.31f / sr_;
    }
    void reset()
    {
        for (auto& l : line_) l.reset();
        for (auto& a : ap_) a.reset();
        for (auto& d : damp_) d.reset();
        modPhase_ = 0.0f;
    }
    // size 0..1: delay lengths x0.45..x1.6 and decay time 0.5..5 s.
    void setSize(float size, bool snap = false)
    {
        if (!snap && std::fabs(size - lastSize_) < 1e-4f) return;
        lastSize_ = size;
        const float scale = 0.45f + 1.15f * size;
        if (snap) size_.snap(scale); else size_.setTarget(scale);
        const float t60 = 0.5f + 4.5f * size * size;
        for (int i = 0; i < 4; ++i)
        {
            const float len = kBase[i] * scale * (sr_ / 44100.0f);
            fb_[i] = std::pow(10.0f, -3.0f * len / (t60 * sr_));
        }
    }
    void process(float in, float& outL, float& outR)
    {
        const float scale = size_.process() * (sr_ / 44100.0f);
        float x = in;
        for (int k = 0; k < 3; ++k)
        {
            const float d = ap_[k].readInt(apLen_[k]);
            const float w = x + 0.62f * d;
            ap_[k].write(w);
            x = d - 0.62f * w;
        }
        modPhase_ += modInc_; if (modPhase_ >= 1.0f) modPhase_ -= 1.0f;
        const float m = fastSin01(modPhase_) * 6.0f;
        float s[4];
        s[0] = line_[0].readLinear(kBase[0] * scale + m);
        s[1] = line_[1].readLinear(kBase[1] * scale - m);
        s[2] = line_[2].readInt((int)(kBase[2] * scale));
        s[3] = line_[3].readInt((int)(kBase[3] * scale));
        const float half = 0.5f * (s[0] + s[1] + s[2] + s[3]);
        line_[0].write(x + damp_[0].process(s[0] - half) * fb_[0]);
        line_[1].write(-x + damp_[1].process(s[1] - half) * fb_[1]);
        line_[2].write(x + damp_[2].process(s[2] - half) * fb_[2]);
        line_[3].write(-x + damp_[3].process(s[3] - half) * fb_[3]);
        outL = (s[0] + s[2]) * 0.6f;
        outR = (s[1] + s[3]) * 0.6f;
    }

private:
    static constexpr float kBase[4] = {1447.0f, 1867.0f, 2293.0f, 2741.0f};
    DelayLine line_[4], ap_[3];
    int apLen_[3] = {142, 379, 277};
    OnePoleLP damp_[4];
    Smoother size_;
    float fb_[4] = {0, 0, 0, 0};
    float sr_ = 44100.0f, lastSize_ = -1.0f, modPhase_ = 0.0f, modInc_ = 0.0f;
};
constexpr float Room::kBase[4];

// ---------------------------------------------------------------------------------------------------------------
// The plugin
// ---------------------------------------------------------------------------------------------------------------
class Modal : public mpc::Plugin
{
public:
    // Parameter order is permanent once released (saved projects store ids, the MPC's Q-Links store indices).
    enum Params
    {
        kVolume,      // master level (parameter 0: the MPC nudges it on load, so it must be harmless)
        kModel,       // which object: frequency ratios of its modes
        kMaterial,    // wood (high modes die fast) .. metal (everything rings)
        kDecay,       // ring time of the lowest mode
        kInharm,      // stretch (+) or squeeze (-) the mode ratios
        kBright,      // tilt of the mode loudness: dark .. bright
        kPosition,    // where the object is struck: edge .. centre
        kDamping,     // how quickly notes stop after key release
        kExciter,     // mallet / pluck / bow / brush
        kHardness,    // mallet hardness, pluck sharpness, bow and brush noise colour
        kNoise,       // extra noise "thwack" at the strike
        kExcTime,     // bow swell time / brush length
        kVelBright,   // velocity -> harder, brighter strike
        kVelLevel,    // velocity -> level
        kCoarse,      // transpose (semitones)
        kFine,        // fine tune (cents)
        kDrop,        // pitch starts this many semitones high and falls (drums, toms)
        kDropTime,    // how fast it falls
        kBendRange,   // pitch bend range (semitones)
        kWheelBright, // mod wheel -> brightness of new strikes and bowed notes
        kSpread,      // stereo width of the modes
        kSpace,       // room level
        kRoomSize,    // room size and decay
        kPartials,    // number of modes (fewer = purer and cheaper)
        kNumParams
    };

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = "Modal";
        i.vendor = "MPC SDK Examples";
        i.uniqueId = MPC_FOURCC(kUid[0], kUid[1], kUid[2], kUid[3]);   // must match "uid" in plugin.json
        i.version = 1000;
        i.isInstrument = true;
        i.numInputs = 0;
        i.numOutputs = 2;
        return i;
    }

    Modal() : mpc::Plugin(makeInfo())
    {
        using mpc::floatParam; using mpc::logParam; using mpc::intParam; using mpc::choiceParam;
        addParam(floatParam("volume",   "Volume",      -48.0f, 6.0f, -8.0f, "dB", 1));
        addParam(choiceParam("model",   "Model",       {"Bar", "Marimba", "Glass", "Bell", "Plate", "String", "Drum"}, kMarimba));
        addParam(floatParam("material", "Material",    0.0f, 100.0f, 30.0f, "%", 0));
        addParam(logParam  ("decay",    "Decay",       0.05f, 20.0f, 1.6f, "s", 2));
        addParam(floatParam("inharm",   "Inharmonic",  -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam("bright",   "Brightness",  0.0f, 100.0f, 60.0f, "%", 0));
        addParam(floatParam("position", "Position",    0.0f, 100.0f, 24.0f, "%", 0));
        addParam(floatParam("damping",  "Damping",     0.0f, 100.0f, 35.0f, "%", 0));
        addParam(choiceParam("exciter", "Exciter",     {"Mallet", "Pluck", "Bow", "Brush"}, kMallet));
        addParam(floatParam("hardness", "Hardness",    0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("noise",    "Noise",       0.0f, 100.0f, 12.0f, "%", 0));
        addParam(logParam  ("exctime",  "Exc Time",    2.0f, 3000.0f, 180.0f, "ms", 0));
        addParam(floatParam("velbright","Vel>Bright",  0.0f, 100.0f, 60.0f, "%", 0));
        addParam(floatParam("vellevel", "Vel>Level",   0.0f, 100.0f, 70.0f, "%", 0));
        addParam(intParam  ("coarse",   "Coarse",      -24, 24, 0, "st"));
        addParam(floatParam("fine",     "Fine",        -50.0f, 50.0f, 0.0f, "ct", 0));
        addParam(floatParam("drop",     "Pitch Drop",  0.0f, 24.0f, 0.0f, "st", 1, 0.5f));
        addParam(logParam  ("droptime", "Drop Time",   5.0f, 1000.0f, 60.0f, "ms", 0));
        addParam(intParam  ("bend",     "Bend Range",  0, 12, 2, "st"));
        addParam(floatParam("wheel",    "Wheel>Bright",0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("spread",   "Spread",      0.0f, 100.0f, 60.0f, "%", 0));
        addParam(floatParam("space",    "Space",       0.0f, 100.0f, 22.0f, "%", 0));
        addParam(floatParam("roomsize", "Room Size",   0.0f, 100.0f, 50.0f, "%", 0));
        addParam(intParam  ("partials", "Partials",    4, kModes, kModes, ""));
        if (numParams() != kNumParams) mpc::log("Modal: parameter count mismatch (%d vs %d)", numParams(), (int)kNumParams);

        buildModels(models_);
        addPrograms();
        for (int v = 0; v < kVoices; ++v) voices_[v].rng.reseed(0x9E3779B9u + 7919u * (uint32_t)v);
    }

    // ----- lifecycle --------------------------------------------------------------------------------------------
    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sr_ = (float)sampleRate;
        room_.prepare(sampleRate);
        volume_.setTime(20.0f, sampleRate);
        volume_.snap(dbToGain(get(kVolume)));
        space_.setTime(30.0f, sampleRate);
        space_.snap(get(kSpace) * 0.01f);
        controllers_.prepare(sampleRate, 15.0f);
    }

    void reset() override
    {
        for (auto& v : voices_) killVoice(v);
        alloc_.reset();
        room_.reset();
        controllers_.reset();
        lastDecayKey_ = -1.0f;
        volume_.snap(dbToGain(get(kVolume)));   // after a project or program load, start at its level
        space_.snap(get(kSpace) * 0.01f);
    }

    void process(mpc::ProcessContext& ctx) override
    {
        readSettings();
        room_.setSize(s_.roomSize);
        volume_.setTarget(dbToGain(s_.volumeDb));
        space_.setTarget(s_.space);
        alloc_.setBendRange((float)s_.bendRange);

        // Decay, Material or Damping changed: retune the decay of every sounding note.
        const float decayKey = s_.decay * 7.0f + s_.material * 13.0f + s_.damping * 17.0f + (float)s_.model * 19.0f + s_.inharm * 23.0f;
        if (decayKey != lastDecayKey_)
        {
            lastDecayKey_ = decayKey;
            for (auto& v : voices_) if (v.active) computeDecays(v);
        }

        int pos = 0;
        for (int e = 0; e < ctx.numMidiEvents; ++e)
        {
            const mpc::MidiEvent& ev = ctx.midi[e];
            if (ev.sampleOffset > pos) { render(ctx, pos, ev.sampleOffset); pos = ev.sampleOffset; }
            handleMidi(ev);
        }
        render(ctx, pos, ctx.numFrames);
    }

private:
    static constexpr char kUid[5] = "MxMd";

    struct Settings
    {
        float volumeDb, material, decay, inharm, bright, position, damping, hardness, noise, excTime;
        float velBright, velLevel, fine, drop, dropTime, wheelBright, spread, space, roomSize;
        int model, exciter, coarse, bendRange, partials;
    };

    struct Voice
    {
        // Modes, four per vector: state x, y; coefficients e (pitch), r (decay), g (strike loudness), pl/pr (pan).
        // Unused lanes are all zero, so they stay silent. w = frequency in radians/sample at the note's pitch.
        f4 x[kQuads], y[kQuads], e[kQuads], r[kQuads], g[kQuads], pl[kQuads], pr[kQuads];
        float w[kModes], ratio[kModes];
        int n = 0, nq = 0;           // modes in use (those below Nyquist), and vectors in use
        int note = -1;
        float vel = 0.0f;
        bool active = false, held = false;

        // Exciter
        int exciter = kMallet;
        int pulsePos = 0, pulseLen = 0;
        float pulseC = 1.0f, pulseS = 0.0f, pulseRc = 1.0f, pulseRs = 0.0f, pulseAmp = 0.0f;   // half-sine by rotation
        float burst = 0.0f, burstDecay = 0.0f, burstLevel = 0.0f;                             // noise burst
        float bowEnv = 0.0f, bowTarget = 0.0f, bowUp = 0.0f, bowDown = 0.0f, bowLevel = 0.0f;  // bow / brush
        float click = 0.0f;          // how much of the noise burst is heard directly
        float level = 1.0f;          // velocity gain
        OnePoleLP noiseLp;
        Biquad noiseHp1, noiseHp2;
        Xorshift32 rng;

        // Pitch
        float drop = 0.0f, dropCoef = 1.0f, lastPitch = -1.0f;

        // Housekeeping: a stolen voice fades out over 64 samples, then starts the pending note.
        float fade = 1.0f;
        bool fadingOut = false;
        int pendingNote = -1, pendingVel = 0;
    };

    void readSettings()
    {
        s_.volumeDb = get(kVolume);
        s_.model = mpc::clamp(getInt(kModel), 0, kNumModels - 1);
        s_.material = get(kMaterial) * 0.01f;
        s_.decay = get(kDecay);
        s_.inharm = get(kInharm) * 0.01f;
        s_.bright = get(kBright) * 0.01f;
        s_.position = get(kPosition) * 0.01f;
        s_.damping = get(kDamping) * 0.01f;
        s_.exciter = mpc::clamp(getInt(kExciter), 0, 3);
        s_.hardness = get(kHardness) * 0.01f;
        s_.noise = get(kNoise) * 0.01f;
        s_.excTime = get(kExcTime);
        s_.velBright = get(kVelBright) * 0.01f;
        s_.velLevel = get(kVelLevel) * 0.01f;
        s_.coarse = getInt(kCoarse);
        s_.fine = get(kFine);
        s_.drop = get(kDrop);
        s_.dropTime = get(kDropTime);
        s_.bendRange = getInt(kBendRange);
        s_.wheelBright = get(kWheelBright) * 0.01f;
        s_.spread = get(kSpread) * 0.01f;
        s_.space = get(kSpace) * 0.01f;
        s_.roomSize = get(kRoomSize) * 0.01f;
        s_.partials = mpc::clamp(getInt(kPartials), 4, kModes);
    }

    // ----- MIDI ---------------------------------------------------------------------------------------------------
    void handleMidi(const mpc::MidiEvent& ev)
    {
        if (ev.isNoteOn())
        {
            bool stolen = false;
            const int vi = alloc_.noteOn(ev.note(), ev.velocity(), &stolen);
            Voice& v = voices_[vi];
            if (v.active && stolen)
            {
                v.fadingOut = true; v.pendingNote = ev.note(); v.pendingVel = ev.velocity();
            }
            else startNote(v, ev.note(), ev.velocity());
            return;
        }
        if (ev.isNoteOff())
        {
            const int vi = alloc_.noteOff(ev.note());
            if (vi >= 0) releaseNote(voices_[vi]);
            return;
        }
        if (ev.isController() && ev.controller() == cc::Sustain)
        {
            alloc_.setSustain(ev.controllerValue() >= 64, [this](int vi) { releaseNote(voices_[vi]); });
            return;
        }
        if (ev.isController() && ev.controller() == cc::AllSoundOff)
        {
            for (int i = 0; i < kVoices; ++i) { killVoice(voices_[i]); alloc_.voiceFinished(i); }
            return;
        }
        if (ev.isAllNotesOff())
        {
            alloc_.allNotesOff([this](int vi) { releaseNote(voices_[vi]); });
            return;
        }
        if (ev.isPitchBend()) { alloc_.setPitchBend(ev.pitchBend()); return; }
        controllers_.handle(ev);   // mod wheel, aftertouch
    }

    void killVoice(Voice& v)
    {
        std::memset(v.x, 0, sizeof(v.x)); std::memset(v.y, 0, sizeof(v.y));
        std::memset(v.e, 0, sizeof(v.e)); std::memset(v.r, 0, sizeof(v.r)); std::memset(v.g, 0, sizeof(v.g));
        std::memset(v.pl, 0, sizeof(v.pl)); std::memset(v.pr, 0, sizeof(v.pr));
        v.active = v.held = v.fadingOut = false;
        v.n = v.nq = 0; v.note = -1; v.pendingNote = -1;
        v.pulsePos = v.pulseLen = 0; v.burst = 0.0f; v.bowEnv = v.bowTarget = 0.0f; v.drop = 0.0f;
        v.fade = 1.0f;
        v.noiseLp.reset();
        v.noiseHp1.reset();
        v.noiseHp2.reset();
    }

    // Which frequency each mode rings at, its loudness and pan: fixed for the life of a strike.
    void startNote(Voice& v, int note, int velocity)
    {
        killVoice(v);
        const Settings& s = s_;
        const ModelTable& m = models_[s.model];
        v.active = v.held = true;
        v.note = note;
        v.vel = (float)velocity / 127.0f;

        const float wheel = controllers_.modWheel();
        const float strike = clamp(s.bright + s.velBright * 0.8f * (v.vel - 0.6f) + s.wheelBright * wheel, 0.0f, 1.0f);
        const float hard = clamp(s.hardness + s.velBright * 0.6f * (v.vel - 0.6f), 0.0f, 1.0f);
        const float tilt = 2.4f * (1.0f - strike);                     // dB-ish slope of mode loudness per octave of ratio
        const float f0 = 440.0f * std::pow(2.0f, ((float)(note + s.coarse) + s.fine * 0.01f - 69.0f) / 12.0f);
        const float stretch = 1.0f + 0.3f * s.inharm;
        const float p = 0.02f + 0.48f * s.position;                  // strike point along the object, 0..0.5
        const float nyq = 0.45f * sr_;
        const float keyPan = s.spread * 0.3f * clamp(((float)note - 60.0f) / 36.0f, -1.0f, 1.0f);

        float sumsq = 0.0f;
        int n = 0;
        for (int k = 0; k < s.partials; ++k)
        {
            float ratio = m.ratio[k];
            if (s.inharm != 0.0f) ratio = std::pow(ratio, stretch);
            const float f = f0 * ratio;
            if (f >= nyq || f < 10.0f) { if (f >= nyq) break; else continue; }
            v.ratio[n] = ratio;
            v.w[n] = kTwoPi * f / sr_;
            setLane(v.e, n, 2.0f * std::sin(0.5f * v.w[n]));
            float posGain = m.oneDimensional ? std::fabs(std::sin(kPi * (float)(k + 1) * p))
                                             : 0.35f + 0.65f * std::fabs(std::sin(kPi * (float)(k + 1) * p * 0.73f + 0.9f * (float)k));
            posGain = 0.12f + 0.88f * posGain;                           // never silence a mode completely
            float amp = m.weight[k] * posGain * std::pow(std::max(ratio, 0.25f), -tilt * 0.5f);
            if (s.exciter == kPluck) amp /= std::pow(std::max(ratio, 1.0f), 1.1f);   // a pluck displaces (~1/n^2), a strike pushes
            setLane(v.g, n, amp);
            sumsq += amp * amp;
            // Pan: low modes near the centre, higher ones alternate left and right.
            const float side = (k & 1) ? 1.0f : -1.0f;
            const float width = s.spread * std::min(1.0f, 0.25f + 0.2f * (float)k) * (0.55f + 0.45f * hash01(k + 17 * s.model));
            float gl, gr;
            equalPowerPan(clamp(side * width + keyPan, -1.0f, 1.0f), gl, gr);
            setLane(v.pl, n, gl); setLane(v.pr, n, gr);
            ++n;
        }
        v.n = n;
        v.nq = (n + 3) / 4;
        const float norm = sumsq > 0.0f ? 0.9f / std::sqrt(sumsq) : 0.0f;
        for (int q = 0; q < v.nq; ++q) v.g[q] *= norm;
        computeDecays(v);

        // Velocity -> level.
        v.level = 1.0f - s.velLevel * (1.0f - std::pow(v.vel, 1.6f));

        // Exciter.
        v.exciter = s.exciter;
        v.noiseLp.setCutoff(300.0f * std::pow(40.0f, hard), sr_);   // 300 Hz .. 12 kHz
        // Below the lowest mode the resonators pass noise almost unfiltered (their low-frequency gain is 1/e), so
        // the bow and brush noise is high-passed at 24 dB/octave just under the note.
        {
            const float hpHz = clamp(0.75f * f0 * (v.n > 0 ? std::min(1.0f, v.ratio[0]) : 1.0f), 20.0f, 0.4f * sr_);
            const BiquadCoeffs hp = BiquadCoeffs::highpass(sr_, hpHz, 0.7071f);
            v.noiseHp1.setCoeffs(hp);
            v.noiseHp2.setCoeffs(hp);
        }
        float pulseSec = 0.0f;
        if (s.exciter == kMallet) pulseSec = 0.004f * std::pow(0.02f, hard);        // 4 ms (felt) .. 0.08 ms (metal)
        else if (s.exciter == kPluck) pulseSec = 0.0012f * std::pow(0.1f, hard);    // 1.2 ms .. 0.12 ms
        if (pulseSec > 0.0f)
        {
            v.pulseLen = std::max(2, (int)(pulseSec * sr_));
            const float a = kPi / (float)v.pulseLen;
            v.pulseRc = std::cos(a); v.pulseRs = std::sin(a);
            v.pulseC = 1.0f; v.pulseS = 0.0f;
            v.pulseAmp = kStrikeGain * (kPi * 0.5f) / (float)v.pulseLen;   // unit area, scaled
        }
        // Noise burst: the Noise "thwack" on every exciter; a pluck always gets a little; a brush is all noise.
        const float thwack = s.noise * s.noise;
        v.burstLevel = kStrikeGain * (0.5f * thwack + (s.exciter == kPluck ? 0.08f : 0.0f));
        v.burst = 1.0f;
        v.burstDecay = std::exp(-1.0f / (0.012f * sr_));
        v.click = 0.055f * thwack;
        if (s.exciter == kBrush)
        {
            v.burstLevel += kStrikeGain * 0.35f;
            v.burstDecay = std::exp(-1.0f / (0.25f * s.excTime * 0.001f * sr_ + 1.0f));
        }
        // Bow: noise that swells over Exc Time and keeps feeding the object while held. Its level is scaled by
        // the object's ring time, because a resonator fed with noise grows with the square root of its decay.
        if (s.exciter == kBow)
        {
            const float t60 = std::max(0.05f, s.decay);
            v.bowLevel = kBowGain / std::sqrt(t60);
            v.bowTarget = 1.0f;
            v.bowUp = 1.0f - std::exp(-1.0f / (s.excTime * 0.001f * sr_ * 0.4f + 1.0f));
            v.bowDown = 1.0f - std::exp(-1.0f / (s.excTime * 0.001f * sr_ * 0.6f + 1.0f));
        }

        // Pitch drop.
        v.drop = s.drop;
        v.dropCoef = std::exp(-(float)kChunk / (s.dropTime * 0.001f * sr_));
        v.lastPitch = -1.0f;
    }

    // Decay per mode: Decay sets the lowest mode; Material sets how much faster the higher ones die, and air
    // damping shortens very high frequencies. On release, Damping shortens everything.
    void computeDecays(Voice& v)
    {
        const Settings& s = s_;
        const float slope = 1.35f - 1.2f * s.material;                 // wood 1.35 .. metal 0.15
        const float airHz = 2500.0f + 14000.0f * s.material;
        const float relT = 0.025f + 2.5f * (1.0f - s.damping) * (1.0f - s.damping);
        const float f0 = v.n > 0 ? v.w[0] / v.ratio[0] * sr_ / kTwoPi : 100.0f;
        for (int k = 0; k < v.n; ++k)
        {
            const float f = f0 * v.ratio[k];
            float t60 = s.decay * std::pow(std::max(v.ratio[k], 0.25f), -slope) / (1.0f + f / airHz);
            if (!v.held) t60 = std::min(t60, relT * std::pow(std::max(v.ratio[k], 0.25f), -0.35f));
            t60 = std::max(t60, 0.006f);
            setLane(v.r, k, std::exp(-6.9078f / (t60 * sr_)));
        }
    }

    void releaseNote(Voice& v)
    {
        if (!v.active || !v.held) return;
        v.held = false;
        v.bowTarget = 0.0f;
        computeDecays(v);
    }

    // ----- audio --------------------------------------------------------------------------------------------------
    void render(mpc::ProcessContext& ctx, int from, int to)
    {
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];
        while (from < to)
        {
            const int len = std::min(kChunk, to - from);
            float mixL[kChunk], mixR[kChunk];
            std::memset(mixL, 0, sizeof(float) * (size_t)len);
            std::memset(mixR, 0, sizeof(float) * (size_t)len);

            for (int c = 0; c < len; ++c) controllers_.tick();
            const float pressure = controllers_.aftertouch();

            for (int vi = 0; vi < kVoices; ++vi)
            {
                Voice& v = voices_[vi];
                if (!v.active) continue;
                renderVoice(v, mixL, mixR, len, pressure);
                if (v.fadingOut && v.fade <= 0.0f)
                {
                    const int note = v.pendingNote, vel = v.pendingVel;
                    startNote(v, note, vel);
                }
                else if (!v.held && !excitationActive(v) && energy(v) < 1.0e-10f)
                {
                    killVoice(v);
                    alloc_.voiceFinished(vi);
                }
            }

            for (int i = 0; i < len; ++i)
            {
                const float dl = mixL[i], dr = mixR[i];
                float wl, wr;
                room_.process((dl + dr) * 0.5f, wl, wr);
                const float sp = space_.process();
                const float g = volume_.process();
                outL[from + i] += limit((dl * (1.0f - 0.25f * sp) + wl * sp) * g);
                outR[from + i] += limit((dr * (1.0f - 0.25f * sp) + wr * sp) * g);
            }
            from += len;
        }
    }

    static bool excitationActive(const Voice& v)
    {
        return v.pulsePos < v.pulseLen || v.burst * v.burstLevel > 1.0e-5f || v.bowEnv > 1.0e-5f || v.bowTarget > 0.0f;
    }
    static float energy(const Voice& v)
    {
        float e = 0.0f;
        for (int q = 0; q < v.nq; ++q) e += sum4(v.x[q] * v.x[q] + v.y[q] * v.y[q]);
        return e;
    }

    void renderVoice(Voice& v, float* mixL, float* mixR, int len, float pressure)
    {
        // Pitch: bend and Pitch Drop move every mode together; retune at control rate.
        float pitch = alloc_.bendRatio();
        if (v.drop > 0.001f) { pitch *= std::pow(2.0f, v.drop / 12.0f); v.drop *= v.dropCoef; }
        else v.drop = 0.0f;
        if (std::fabs(pitch - v.lastPitch) > 1.0e-6f)
        {
            v.lastPitch = pitch;
            for (int k = 0; k < v.n; ++k) setLane(v.e, k, 2.0f * sinSmall(std::min(0.5f * v.w[k] * pitch, 1.55f)));
        }

        // Exciter signal for this chunk.
        float exc[kChunk], click[kChunk];
        const bool exciting = excitationActive(v);
        if (exciting)
        {
            const float bowGain = v.bowLevel * (1.0f + 1.5f * pressure);
            for (int i = 0; i < len; ++i)
            {
                float sgl = 0.0f;
                if (v.pulsePos < v.pulseLen)
                {
                    sgl += v.pulseAmp * v.pulseS;
                    const float c = v.pulseC * v.pulseRc - v.pulseS * v.pulseRs;
                    v.pulseS = v.pulseC * v.pulseRs + v.pulseS * v.pulseRc;
                    v.pulseC = c;
                    ++v.pulsePos;
                }
                const float nz = v.noiseHp2.process(v.noiseHp1.process(v.noiseLp.process(v.rng.nextBipolar())));
                const float b = v.burst * v.burstLevel * nz;
                v.burst *= v.burstDecay;
                v.bowEnv += (v.bowTarget - v.bowEnv) * (v.bowTarget > v.bowEnv ? v.bowUp : v.bowDown);
                sgl += b + v.bowEnv * bowGain * nz;
                exc[i] = sgl * v.level;
                click[i] = b * v.click * v.level;
            }
        }

        // Fade (only while a stolen voice makes way for its next note).
        float fadeStep = 0.0f;
        if (v.fadingOut) fadeStep = -1.0f / 64.0f;

        f4 accL[kChunk], accR[kChunk];
        const f4 zero = {0.0f, 0.0f, 0.0f, 0.0f};
        for (int i = 0; i < len; ++i) accL[i] = accR[i] = zero;
        for (int q = 0; q < v.nq; ++q)
        {
            f4 x = v.x[q], y = v.y[q];
            const f4 e = v.e[q], r = v.r[q], pl = v.pl[q], pr = v.pr[q];
            if (exciting)
            {
                const f4 g = v.g[q];
                for (int i = 0; i < len; ++i)
                {
                    x = r * (x - e * y) + g * exc[i];
                    y = r * y + e * x;
                    accL[i] += y * pl; accR[i] += y * pr;
                }
            }
            else
            {
                for (int i = 0; i < len; ++i)
                {
                    x = r * (x - e * y);
                    y = r * y + e * x;
                    accL[i] += y * pl; accR[i] += y * pr;
                }
            }
            v.x[q] = x; v.y[q] = y;
        }
        float vl[kChunk], vr[kChunk];
        for (int i = 0; i < len; ++i) { vl[i] = sum4(accL[i]); vr[i] = sum4(accR[i]); }
        float fade = v.fade;
        for (int i = 0; i < len; ++i)
        {
            const float c = exciting ? click[i] : 0.0f;
            mixL[i] += (vl[i] + c) * fade;
            mixR[i] += (vr[i] + c) * fade;
            fade = std::max(0.0f, fade + fadeStep);
        }
        v.fade = fade;
    }

    // Transparent below 0.8, then a smooth knee up to 1.0.
    static float limit(float x)
    {
        const float a = std::fabs(x);
        if (a <= 0.8f) return x;
        const float y = 0.8f + 0.2f * fastTanh((a - 0.8f) * 5.0f);
        return x < 0.0f ? -y : y;
    }

    // ----- programs -----------------------------------------------------------------------------------------------
    void addPrograms()
    {
        struct P { const char* name; std::initializer_list<std::pair<int, float>> v; };
        const P programs[] = {
            {"Marimba",         {}},
            {"Glass Harmonica", {{kVolume, -9}, {kModel, kGlass}, {kMaterial, 85}, {kDecay, 6}, {kBright, 45}, {kExciter, kBow},
                                 {kHardness, 30}, {kExcTime, 420}, {kNoise, 0}, {kDamping, 55}, {kSpace, 35}, {kRoomSize, 65}}},
            {"Church Bell",     {{kVolume, -16}, {kModel, kBell}, {kMaterial, 95}, {kDecay, 9}, {kBright, 55}, {kHardness, 70}, {kNoise, 8},
                                 {kDamping, 5}, {kCoarse, -12}, {kSpread, 75}, {kSpace, 40}, {kRoomSize, 85}}},
            {"Kalimba",         {{kVolume, -12}, {kModel, kBar}, {kMaterial, 55}, {kDecay, 1.2f}, {kInharm, -35}, {kBright, 55}, {kPosition, 12},
                                 {kExciter, kPluck}, {kHardness, 60}, {kNoise, 18}, {kDamping, 60}, {kSpace, 18}}},
            {"Steel Pan",       {{kVolume, -11}, {kModel, kPlate}, {kMaterial, 80}, {kDecay, 2.2f}, {kInharm, -60}, {kBright, 50}, {kPosition, 40},
                                 {kHardness, 45}, {kNoise, 6}, {kDamping, 45}, {kPartials, 10}, {kSpace, 25}}},
            {"Tabla Tom",       {{kVolume, -11}, {kModel, kDrum}, {kMaterial, 20}, {kDecay, 0.7f}, {kBright, 40}, {kPosition, 18},
                                 {kHardness, 55}, {kNoise, 30}, {kDrop, 5}, {kDropTime, 90}, {kDamping, 70}, {kSpace, 15}}},
            {"Bowed Plate",     {{kModel, kPlate}, {kMaterial, 100}, {kDecay, 12}, {kBright, 70}, {kExciter, kBow}, {kHardness, 70},
                                 {kExcTime, 900}, {kDamping, 25}, {kSpread, 90}, {kSpace, 45}, {kRoomSize, 80}}},
            {"Koto",            {{kVolume, -13}, {kModel, kString}, {kMaterial, 60}, {kDecay, 2.6f}, {kInharm, 6}, {kBright, 70}, {kPosition, 9},
                                 {kExciter, kPluck}, {kHardness, 75}, {kNoise, 10}, {kDamping, 50}, {kSpace, 20}}},
        };
        for (const P& pr : programs)
        {
            std::vector<float> vals((size_t)numParams());
            for (int i = 0; i < numParams(); ++i) vals[(size_t)i] = param(i).def;
            for (const auto& o : pr.v) vals[(size_t)o.first] = o.second;
            addProgram(pr.name, std::move(vals));
        }
    }

    ModelTable models_[kNumModels];
    Voice voices_[kVoices];
    VoiceAllocator<kVoices> alloc_;
    MidiControllers controllers_;
    Room room_;
    Smoother volume_, space_;
    Settings s_{};
    float sr_ = 44100.0f;
    float lastDecayKey_ = -1.0f;
};

constexpr char Modal::kUid[5];

} // namespace

MPC_PLUGIN_ENTRY(Modal)
