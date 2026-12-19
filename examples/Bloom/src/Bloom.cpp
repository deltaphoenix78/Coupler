// Bloom - a granular cloud and freeze effect for the MPC (MPC SDK Examples)
//
// Signal flow
// -----------
//
//   in L/R ──┬─────────────────────────────────────────────────────────────┐ dry
//            │                                                             │
//            └─(+)──► capture buffer (~11 s, stereo) ◄── Freeze stops writing│
//              ▲         │                                                 │
//              │         ▼  up to 32 grains read the buffer at once:       │
//              │      each grain = start (Position + Spray + Drift behind  │
//              │      the write head), length (Size), pitch (Pitch +       │
//              │      a Harmony interval + Detune), direction (Reverse),   │
//              │      envelope (Shape), stereo place (Width)               │
//              │         │                                                 │
//              │         ▼  sum, scaled by the expected overlap            │
//              │      diffuser (4 allpasses per side: Diffuse)             │
//              │         │                                                 │
//              │         ▼                                                 │
//              │      Tone (lowpass below 0, highpass above 0)             │
//              │         │                                                 │
//              └─Feedback┤                                                 │
//                        ▼                                                 │
//                     Duck (the wet dips while the input is loud)          │
//                        │                                                 │
//                        └──────────── Mix (equal power) ◄─────────────────┘──► Output
//
// Grains are triggered at Density grains per second (with a little random
// jitter so the cloud never sounds mechanical), or on a tempo grid when Sync
// is not Free (locked to the MPC's transport while it plays).
//
// Realtime notes: the capture buffer is allocated in prepare(); process()
// only reads and writes it. Grains are computed in chunks of 32 samples:
// grain outer loop, sample inner loop, so each grain's state lives in
// registers. The buffer's length is a power of two so wrapping is a mask.
// Feedback is written after each chunk is rendered, which is why every grain
// starts at least one chunk behind the write head (see minDelay()).
// pow() and cos() run once per grain (at most 100 per second), never per
// sample. CPU on an MPC: roughly 1 % of a core per 8 overlapping grains.

#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/smoother.h"
#include "dsp/noise.h"
#include "dsp/onepole.h"
#include "dsp/biquad.h"
#include "dsp/tempo.h"

#include <cmath>
#include <vector>

using namespace mpc::dsp;

namespace {

// ---------------------------------------------------------------------------
// Parameters. Indices, ids and order are permanent once projects exist.
// plugin.json's Knob FX mapping ("knobs", "shiftKnobs") refers to these indices.
// ---------------------------------------------------------------------------
enum ParamIndex
{
    kOutput = 0,   // dB, output level (parameter 0: harmless when the MPC nudges it)
    kMix,          // %, dry/wet (equal power)
    kFreeze,       // stop recording: the cloud keeps playing what is in the buffer
    kPosition,     // ms, how far behind "now" grains start
    kSize,         // ms, grain length
    kDensity,      // grains per second (Sync = Free)
    kSpray,        // ms, random extra distance behind Position
    kPitch,        // semitones, every grain
    kHarmony,      // which intervals Pitch Rand may choose from
    kPitchRand,    // semitones, range of the random interval
    kDetune,       // cents, random detune per grain
    kReverse,      // %, chance that a grain plays backwards
    kShape,        // %, where the grain envelope peaks: 0 = percussive, 50 = smooth, 100 = swell
    kWidth,        // %, random stereo placement of grains
    kDrift,        // %, slow wandering of Position
    kDiffuse,      // %, allpass smearing of the cloud
    kFeedback,     // %, cloud back into the buffer (cascading pitch with Pitch / Harmony)
    kTone,         // -100 = dark (lowpass) .. 0 = flat .. +100 = thin (highpass)
    kDuck,         // %, the cloud dips while the input is loud
    kSync,         // Free, or a note length: grains on the tempo grid
    kNumParams
};

constexpr int   kMaxGrains = 32;
constexpr int   kChunk     = 32;
constexpr int   kEnvTable  = 1024;

// Harmony sets: the intervals (semitones, within one octave) a grain may pick.
const char* const kHarmonyNames[] = { "Free", "Octaves", "Oct Up", "Fifths", "Major", "Minor", "Sus4", "Penta" };
constexpr int kNumHarmony = 8;
// Bit n set = n semitones (mod 12) allowed. "Free" (index 0) is continuous and has no mask.
const unsigned kHarmonyMask[kNumHarmony] = {
    0,
    1u << 0,
    1u << 0,
    (1u << 0) | (1u << 7),
    (1u << 0) | (1u << 4) | (1u << 7),
    (1u << 0) | (1u << 3) | (1u << 7),
    (1u << 0) | (1u << 5) | (1u << 7),
    (1u << 0) | (1u << 2) | (1u << 4) | (1u << 7) | (1u << 9),
};

// Sync choices and their length in quarter notes (0 = Free).
const char* const kSyncNames[] = { "Free", "1/32", "1/16T", "1/16", "1/8T", "1/8", "1/4T", "1/4", "1/2", "1/1" };
const float kSyncBeats[]       = { 0.0f, 0.125f, 0.16667f, 0.25f, 0.33333f, 0.5f, 0.66667f, 1.0f, 2.0f, 4.0f };
constexpr int kNumSync = 10;

// Diffuser allpass lengths in ms (mutually prime in samples at 44.1/48 kHz).
const float kDiffuseMsL[4] = { 5.3f, 11.9f, 19.1f, 31.7f };
const float kDiffuseMsR[4] = { 6.7f, 13.1f, 23.3f, 29.3f };

// A Schroeder allpass with a fixed integer delay.
struct Allpass
{
    std::vector<float> buf;
    int pos = 0, len = 1;
    void init(int n) { len = n < 1 ? 1 : n; buf.assign((size_t)len, 0.0f); pos = 0; }
    void clear() { std::fill(buf.begin(), buf.end(), 0.0f); }
    float process(float x, float g)
    {
        const float d = buf[(size_t)pos];
        const float v = x + g * d;
        buf[(size_t)pos] = v;
        if (++pos >= len) pos = 0;
        return d - g * v;
    }
};

struct Grain
{
    bool  active = false;
    int   wait = 0;                    // samples to skip in the chunk it was born in
    int   idx = 0;                     // read position (integer part, unmasked)
    float frac = 0.0f, inc = 1.0f;     // fractional part and speed (negative = reverse)
    float phase = 0.0f, phaseInc = 0;  // envelope position 0..1
    float invA = 2.0f, invD = 2.0f, peak = 0.5f;
    float aLL = 1, aLR = 0, aRL = 0, aRR = 1;   // stereo placement matrix
    float fade = 1.0f, fadeStep = 0.0f;         // quick fade-out (Freeze engaged under it)
};

// Per-block settings in samples, computed once from the parameters.
struct Settings
{
    float posSamples, lenSamples, spraySamples;
    float pitch, pitchRand, detune, reverse, peak, width, drift;
    int   harmony;
    bool  frozen;
};

} // namespace

class Bloom : public mpc::Plugin
{
public:
    Bloom() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::floatParam("output",    "Output",     -24.0f, 12.0f,   0.0f,  "dB", 1));
        addParam(mpc::floatParam("mix",       "Mix",          0.0f, 100.0f, 50.0f,  "%",  0));
        addParam(mpc::boolParam ("freeze",    "Freeze",     false));
        addParam(mpc::floatParam("position",  "Position",     0.0f, 4000.0f, 250.0f, "ms", 0, 0.35f));
        addParam(mpc::logParam  ("size",      "Size",        10.0f, 1000.0f, 150.0f, "ms", 0));
        addParam(mpc::logParam  ("density",   "Density",      1.0f, 100.0f,  20.0f, "/s", 1));
        addParam(mpc::floatParam("spray",     "Spray",        0.0f, 2000.0f, 200.0f, "ms", 0, 0.35f));
        addParam(mpc::intParam  ("pitch",     "Pitch",       -24, 24, 0, "st"));
        addParam(mpc::choiceParam("harmony",  "Harmony",
                                  std::vector<std::string>(kHarmonyNames, kHarmonyNames + kNumHarmony), 0));
        addParam(mpc::floatParam("pitchrand", "Pitch Rand",   0.0f, 24.0f,   0.0f,  "st", 1));
        addParam(mpc::floatParam("detune",    "Detune",       0.0f, 50.0f,   8.0f,  "ct", 0));
        addParam(mpc::floatParam("reverse",   "Reverse",      0.0f, 100.0f,  0.0f,  "%",  0));
        addParam(mpc::floatParam("shape",     "Shape",        0.0f, 100.0f, 50.0f,  "%",  0));
        addParam(mpc::floatParam("width",     "Width",        0.0f, 100.0f, 70.0f,  "%",  0));
        addParam(mpc::floatParam("drift",     "Drift",        0.0f, 100.0f, 20.0f,  "%",  0));
        addParam(mpc::floatParam("diffuse",   "Diffuse",      0.0f, 100.0f, 35.0f,  "%",  0));
        addParam(mpc::floatParam("feedback",  "Feedback",     0.0f, 95.0f,   0.0f,  "%",  0));
        addParam(mpc::floatParam("tone",      "Tone",      -100.0f, 100.0f,  0.0f,  "",   0));
        addParam(mpc::floatParam("duck",      "Duck",         0.0f, 100.0f,  0.0f,  "%",  0));
        addParam(mpc::choiceParam("sync",     "Sync",
                                  std::vector<std::string>(kSyncNames, kSyncNames + kNumSync), 0));

        // Programs (plain values in parameter order). Program 0 is what an MPC Sample
        // uses for every parameter that is not on a knob, so it is a rounded, general cloud.
        //                     Out  Mix Frz  Pos   Size Dens Spray Pit Har Rand Det  Rev Shape Wid Drift Dif   Fb  Tone Duck Sync
        addProgram("Cloud",          {0,  45, 0,  250, 180, 24,  300,  0, 0,  0,  10,  0,  50,  80, 25,  40,  20,   0,  0, 0});
        addProgram("Shimmer Bloom",  {-1, 50, 0,  300, 260, 30,  400,  0, 2, 12,   6,  0,  55,  90, 30,  60,  45, -10,  0, 0});
        addProgram("Frozen Fields",  {0,  70, 0,  800, 600, 40,  900,  0, 3,  7,  12, 10,  60, 100, 40,  70,  25, -25,  0, 0});
        addProgram("Glitch Grid",    {0,  60, 0,  120,  60, 20,  500,  0, 1, 12,   0, 40,  12, 100,  0,   0,  15,  10,  0, 3});
        addProgram("Reverse Swell",  {0,  50, 0,  600, 420, 16,  300,  0, 0,  0,   8,100,  85,  80, 20,  45,  30, -15, 30, 0});
        addProgram("Dust Octave",    {0,  55, 0,  150,  40, 60,  120,-12, 0,  0,  15, 20,  30,  90, 30,  25,  10, -40,  0, 0});
        addProgram("Grain Chorus",   {0,  45, 0,   20,  90, 45,   15,  0, 0,  0,  22,  0,  50, 100, 30,  15,   0,   0,  0, 0});
        addProgram("Major Halo",     {-1, 55, 0,  400, 320, 28,  500,  0, 4, 12,   5,  0,  55,  90, 35,  55,  35,   5, 40, 0});
    }

    void prepare(double sampleRate, int maxBlockSize) override
    {
        (void)maxBlockSize;
        sr_ = (float)sampleRate;

        // Capture buffer: the next power of two above 10 seconds.
        size_t want = (size_t)(10.0 * sampleRate);
        size_t n = 1;
        while (n < want) n <<= 1;
        bufLen_ = (int)n;
        mask_ = bufLen_ - 1;
        buf_.assign(n * 2, 0.0f);   // interleaved L/R

        for (int i = 0; i < 4; ++i)
        {
            apL_[i].init((int)(kDiffuseMsL[i] * 0.001f * sr_));
            apR_[i].init((int)(kDiffuseMsR[i] * 0.001f * sr_));
        }
        for (int i = 0; i <= kEnvTable; ++i)   // half a raised cosine, 0 -> 1
            envTable_[i] = 0.5f - 0.5f * std::cos(kPi * (float)i / (float)kEnvTable);

        out_.setTime(30.0f, sampleRate);
        norm_.setTime(80.0f, sampleRate);
        duckAtk_ = 1.0f - std::exp(-1.0f / (0.002f * sr_));
        duckRel_ = 1.0f - std::exp(-1.0f / (0.250f * sr_));
        fbHp_[0].setCutoff(90.0f, sampleRate);
        fbHp_[1].setCutoff(90.0f, sampleRate);
        wetHp_[0].setCutoff(25.0f, sampleRate);
        wetHp_[1].setCutoff(25.0f, sampleRate);
        lastTone_ = 1.0e9f;
        reset();
    }

    void reset() override
    {
        std::fill(buf_.begin(), buf_.end(), 0.0f);
        for (int i = 0; i < 4; ++i) { apL_[i].clear(); apR_[i].clear(); }
        for (Grain& g : grains_) g.active = false;
        tone_[0].reset(); tone_[1].reset();
        fbHp_[0].reset(); fbHp_[1].reset();
        wetHp_[0].reset(); wetHp_[1].reset();
        head_ = 0;
        fbL_ = fbR_ = 0.0f;
        duckEnv_ = 0.0f;
        spawnCountdown_ = 0.0f;
        gridPos_ = 0.0; lastStep_ = -1;
        driftValue_ = driftTarget_ = 0.0f; driftCounter_ = 0;
        out_.snap(dbToGain(get(kOutput)));
        mixNow_ = get(kMix) * 0.01f;
        norm_.snap(1.0f);
        wasFrozen_ = getBool(kFreeze);
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int numFrames = ctx.numFrames;
        if (buf_.empty()) { clearOutputs(ctx); return; }

        // ---- per-block settings -------------------------------------------------
        Settings s;
        s.frozen       = getBool(kFreeze);
        s.posSamples   = get(kPosition) * 0.001f * sr_;
        s.lenSamples   = mpc::clamp(get(kSize), 10.0f, 1000.0f) * 0.001f * sr_;
        s.spraySamples = get(kSpray) * 0.001f * sr_;
        s.pitch        = (float)getInt(kPitch);
        s.harmony      = mpc::clamp(getInt(kHarmony), 0, kNumHarmony - 1);
        s.pitchRand    = get(kPitchRand);
        s.detune       = get(kDetune) * 0.01f;            // semitones
        s.reverse      = get(kReverse) * 0.01f;
        s.peak         = mpc::clamp(get(kShape) * 0.01f, 0.02f, 0.98f);
        s.width        = get(kWidth) * 0.01f;
        s.drift        = get(kDrift) * 0.01f;
        buildIntervals(s.harmony, s.pitchRand);

        // Freeze just switched on: grains heading for the (now stopped) write head
        // would run into old audio. Fade those out before they get there.
        if (s.frozen && !wasFrozen_) fadeGrainsNearHead();
        wasFrozen_ = s.frozen;

        // Trigger rate: free (Density) or on the tempo grid (Sync).
        const int   sync      = mpc::clamp(getInt(kSync), 0, kNumSync - 1);
        const float bpm       = safeBpm(ctx.transport.tempoValid ? ctx.transport.bpm : 120.0);
        const float density   = mpc::clamp(get(kDensity), 1.0f, 100.0f);
        double stepsPerSample = 0.0;
        float rate = density;
        if (sync > 0)
        {
            const float beats = kSyncBeats[sync];
            stepsPerSample = (double)bpm / (60.0 * (double)beats * (double)sr_);
            rate = bpm / (60.0f * beats);
            if (ctx.transport.playing && ctx.transport.ppqValid)
            {
                const double pos = ctx.transport.ppqPos / (double)beats;
                // Follow the transport; on a jump (loop, locate) re-align without a burst.
                if (std::fabs(pos - gridPos_) > 0.5) { gridPos_ = pos; lastStep_ = (long long)std::floor(pos - 1e-9); }
            }
        }

        // Level: grains add up roughly in power, so scale by the expected overlap.
        const float overlap = rate * s.lenSamples / sr_;
        norm_.setTarget(1.0f / std::sqrt(std::max(0.4f, 0.28f * overlap)));

        // Diffuse, Feedback, Tone, Duck.
        const float diffuse = get(kDiffuse) * 0.01f;
        const float apGain  = 0.72f * diffuse;
        const float fbGain  = get(kFeedback) * 0.01f;
        const float duck    = get(kDuck) * 0.01f;
        updateTone(get(kTone));
        out_.setTarget(dbToGain(get(kOutput)));
        const float mixTarget = get(kMix) * 0.01f;

        const float* inL = (ctx.inputs && ctx.numInputs > 0) ? ctx.inputs[0] : nullptr;
        const float* inR = (ctx.inputs && ctx.numInputs > 1) ? ctx.inputs[1] : inL;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : nullptr;

        for (int start = 0; start < numFrames; start += kChunk)
        {
            const int n = std::min(kChunk, numFrames - start);

            // ---- drift: a slow random walk added to Position --------------------
            driftCounter_ -= n;
            if (driftCounter_ <= 0) { driftTarget_ = rng_.nextBipolar(); driftCounter_ = (int)(0.7f * sr_); }
            driftValue_ += (driftTarget_ - driftValue_) * mpc::clamp((float)n / (0.6f * sr_), 0.0f, 1.0f);

            // ---- trigger grains in this chunk ------------------------------------
            for (int i = 0; i < n; ++i)
            {
                if (sync > 0)
                {
                    gridPos_ += stepsPerSample;
                    const long long step = (long long)std::floor(gridPos_);
                    if (step != lastStep_) { lastStep_ = step; spawn(s, i); }
                }
                else
                {
                    spawnCountdown_ -= 1.0f;
                    if (spawnCountdown_ <= 0.0f)
                    {
                        spawn(s, i);
                        // jitter the interval (0.5x .. 1.5x) so the cloud never ticks
                        spawnCountdown_ += (sr_ / density) * (0.5f + rng_.nextFloat());
                    }
                }
            }

            // ---- render grains ----------------------------------------------------
            float accL[kChunk] = {}, accR[kChunk] = {};
            for (Grain& g : grains_)
                if (g.active) renderGrain(g, accL, accR, n);

            // ---- post: diffuse, tone, feedback, duck, mix ---------------------------
            const float mixStart = mixNow_;
            mixNow_ += (mixTarget - mixNow_) * 0.15f;   // per chunk: ~5 ms
            if (std::fabs(mixTarget - mixNow_) < 1e-4f) mixNow_ = mixTarget;
            float dry0, wet0, dry1, wet1;
            mixGains(mixStart, dry0, wet0);
            mixGains(mixNow_, dry1, wet1);
            const float dStep = (dry1 - dry0) / (float)n, wStep = (wet1 - wet0) / (float)n;

            for (int i = 0; i < n; ++i)
            {
                const int f = start + i;
                const float xl = inL ? inL[f] : 0.0f;
                const float xr = inR ? inR[f] : 0.0f;

                const float g = norm_.process();
                float wl = accL[i] * g, wr = accR[i] * g;
                for (int k = 0; k < 4; ++k) { wl = apL_[k].process(wl, apGain); wr = apR_[k].process(wr, apGain); }
                wl = wetHp_[0].process(tone_[0].process(wl));   // + 25 Hz rumble filter
                wr = wetHp_[1].process(tone_[1].process(wr));
                // keep the cloud from running away (transparent below ~-3 dBFS)
                wl = limit(wl); wr = limit(wr);

                // feedback into the buffer, cleaned of rumble and softly limited
                fbL_ = fastTanh(fbHp_[0].process(wl) * fbGain);
                fbR_ = fastTanh(fbHp_[1].process(wr) * fbGain);

                // ducking follows the louder input channel
                const float lvl = std::max(std::fabs(xl), std::fabs(xr));
                duckEnv_ += (lvl - duckEnv_) * (lvl > duckEnv_ ? duckAtk_ : duckRel_);
                const float dg = 1.0f - duck * std::min(1.0f, duckEnv_ * 3.0f);

                const float dryG = dry0 + dStep * (float)i, wetG = (wet0 + wStep * (float)i) * dg;
                const float og = out_.process();
                const float yl = (xl * dryG + wl * wetG) * og;
                const float yr = (xr * dryG + wr * wetG) * og;

                // record (after reading this sample's input; outputs may alias inputs)
                if (!s.frozen)
                {
                    const int w = (head_ & mask_) * 2;
                    buf_[(size_t)w]     = xl + fbL_;
                    buf_[(size_t)w + 1] = xr + fbR_;
                    ++head_;
                }

                outL[f] = yl;
                if (outR) outR[f] = yr;
            }
            head_ &= mask_;
        }
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "Bloom";
        info.vendor       = "MPC SDK Examples";
        info.uniqueId     = MPC_FOURCC(kUid[0], kUid[1], kUid[2], kUid[3]);
        info.version      = 1000;
        info.isInstrument = false;
        info.numInputs    = 2;
        info.numOutputs   = 2;
        info.tailSamples  = 0;   // unknown: with Freeze on, the cloud never ends
        return info;
    }
    static constexpr char kUid[5] = "MxBl";

    static void clearOutputs(mpc::ProcessContext& ctx)
    {
        for (int c = 0; c < ctx.numOutputs; ++c)
            for (int i = 0; i < ctx.numFrames; ++i) ctx.outputs[c][i] = 0.0f;
    }

    static float limit(float x)
    {
        const float a = std::fabs(x);
        if (a <= 0.7f) return x;
        const float y = 0.7f + 0.3f * fastTanh((a - 0.7f) / 0.3f);
        return x < 0.0f ? -y : y;
    }

    static void mixGains(float m, float& dry, float& wet)
    {
        dry = std::cos(m * 0.5f * kPi);
        wet = std::sin(m * 0.5f * kPi);
    }

    void updateTone(float tone)
    {
        if (tone == lastTone_) return;
        lastTone_ = tone;
        BiquadCoeffs c;
        if (tone < -0.5f)      c = BiquadCoeffs::lowpass(sr_, 20000.0f * std::pow(0.02f, -tone * 0.01f), 0.6f);
        else if (tone > 0.5f)  c = BiquadCoeffs::highpass(sr_, 20.0f * std::pow(75.0f, tone * 0.01f), 0.6f);
        else                   c = BiquadCoeffs::identity();
        tone_[0].setCoeffs(c);
        tone_[1].setCoeffs(c);
    }

    // The intervals Pitch Rand may choose (semitones), for the chosen Harmony.
    void buildIntervals(int harmony, float range)
    {
        const int r = (int)(range + 0.5f);
        numIntervals_ = 0;
        if (harmony == 0) return;   // Free: continuous, no table
        const int lo = (harmony == 2) ? 0 : -r;   // Oct Up only goes up
        for (int st = lo; st <= r && numIntervals_ < 49; ++st)
        {
            const int m = ((st % 12) + 12) % 12;
            if (kHarmonyMask[harmony] & (1u << m)) intervals_[numIntervals_++] = st;
        }
        if (numIntervals_ == 0) intervals_[numIntervals_++] = 0;
    }

    // How far behind the write head a grain must start so it never reads audio that
    // has not been written yet (or, when frozen, runs past the end of the recording).
    float minDelay(float len, float ratio, bool reverse, bool frozen) const
    {
        const float span = len * ratio;
        float d = 8.0f + (float)kChunk;   // Hermite neighbours + the chunk written after reading
        if (!reverse) d += frozen ? span : std::max(0.0f, span - len);
        return d;
    }

    void spawn(const Settings& s, int offset)
    {
        Grain* g = nullptr;
        for (Grain& c : grains_) if (!c.active) { g = &c; break; }
        if (!g) return;   // all 32 busy: skip this one (the cloud is dense enough)

        const float len = std::max(16.0f, s.lenSamples * (0.9f + 0.2f * rng_.nextFloat()));

        float semis = s.pitch + s.detune * rng_.nextBipolar();
        if (s.harmony == 0) semis += s.pitchRand * rng_.nextBipolar();
        else                semis += (float)intervals_[(int)(rng_.nextFloat() * (float)numIntervals_) % numIntervals_];
        const float ratio = std::exp2(semis * (1.0f / 12.0f));
        const bool reverse = rng_.nextFloat() < s.reverse;

        float delay = s.posSamples + rng_.nextFloat() * s.spraySamples
                    + s.drift * driftValue_ * (0.5f * s.posSamples + 0.25f * sr_);
        const float lo = minDelay(len, ratio, reverse, s.frozen);
        const float hi = (float)bufLen_ - len * ratio - len - 64.0f;
        delay = mpc::clamp(delay, lo, std::max(lo, hi));

        const float startPos = (float)(head_ + offset) - delay;
        const float fl = std::floor(startPos);
        g->idx  = (int)fl;
        g->frac = startPos - fl;
        g->inc  = reverse ? -ratio : ratio;
        g->phase = 0.0f;
        g->phaseInc = 1.0f / len;
        // Envelope peak (Shape). It is applied in playback time, so a reversed grain keeps its attack/decay.
        g->peak = s.peak;
        g->invA = 1.0f / g->peak;
        g->invD = 1.0f / (1.0f - g->peak);
        g->wait = offset;
        g->fade = 1.0f; g->fadeStep = 0.0f;

        // Stereo: keep (1 - Width) of the original image, and pan the rest at random.
        const float p = s.width * rng_.nextBipolar();
        const float t = (p + 1.0f) * 0.25f * kPi;
        const float pl = std::cos(t) * 1.41421356f, pr = std::sin(t) * 1.41421356f;
        const float k = 1.0f - s.width;
        const float amp = 0.85f + 0.15f * rng_.nextFloat();
        g->aLL = amp * (k + (1.0f - k) * 0.5f * pl);
        g->aLR = amp * ((1.0f - k) * 0.5f * pl);
        g->aRR = amp * (k + (1.0f - k) * 0.5f * pr);
        g->aRL = amp * ((1.0f - k) * 0.5f * pr);
        g->active = true;
    }

    void fadeGrainsNearHead()
    {
        for (Grain& g : grains_)
        {
            if (!g.active || g.inc <= 0.0f) continue;
            const float remaining = (1.0f - g.phase) / g.phaseInc * g.inc;
            const float distance  = (float)((head_ - g.idx) & mask_) - 4.0f;
            if (remaining < distance) continue;
            const float samplesLeft = std::max(1.0f, distance / g.inc);
            const float fadeLen = std::min(256.0f, samplesLeft);
            g.fadeStep = std::max(g.fadeStep, 1.0f / fadeLen);
        }
    }

    float env(float phase, float invA, float invD, float peak) const
    {
        const float u = phase < peak ? phase * invA : (1.0f - phase) * invD;
        const float x = mpc::clamp(u, 0.0f, 1.0f) * (float)kEnvTable;
        const int   i = std::min((int)x, kEnvTable - 1);
        const float fr = x - (float)i;
        return envTable_[i] + fr * (envTable_[i + 1] - envTable_[i]);
    }

    void renderGrain(Grain& g, float* accL, float* accR, int n)
    {
        const float* b = buf_.data();
        const int m = mask_;
        int   idx = g.idx;
        float frac = g.frac, phase = g.phase, fade = g.fade;
        const float inc = g.inc, pInc = g.phaseInc, fStep = g.fadeStep;
        for (int i = g.wait; i < n; ++i)
        {
            // 4-point Hermite interpolation on both channels
            const int i0 = ((idx - 1) & m) * 2, i1 = (idx & m) * 2, i2 = ((idx + 1) & m) * 2, i3 = ((idx + 2) & m) * 2;
            const float l = hermite(b[i0], b[i1], b[i2], b[i3], frac);
            const float r = hermite(b[i0 + 1], b[i1 + 1], b[i2 + 1], b[i3 + 1], frac);
            const float e = env(phase, g.invA, g.invD, g.peak) * fade;
            accL[i] += e * (g.aLL * l + g.aLR * r);
            accR[i] += e * (g.aRL * l + g.aRR * r);

            frac += inc;
            const float fl = std::floor(frac);
            idx += (int)fl;
            frac -= fl;
            phase += pInc;
            fade -= fStep;
            if (phase >= 1.0f || fade <= 0.0f) { g.active = false; break; }
        }
        g.wait = 0;
        g.idx = idx; g.frac = frac; g.phase = phase; g.fade = fade;
    }

    static float hermite(float xm1, float x0, float x1, float x2, float t)
    {
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * t + c2) * t + c1) * t + x0;
    }

    // State --------------------------------------------------------------------
    std::vector<float> buf_;
    int   bufLen_ = 0, mask_ = 0, head_ = 0;
    float sr_ = 44100.0f;

    Grain grains_[kMaxGrains];
    float envTable_[kEnvTable + 1] = {};
    int   intervals_[49] = {};
    int   numIntervals_ = 0;

    Allpass apL_[4], apR_[4];
    Biquad  tone_[2];
    OnePoleHP fbHp_[2], wetHp_[2];
    float lastTone_ = 1.0e9f;
    float fbL_ = 0.0f, fbR_ = 0.0f;

    Smoother out_, norm_;
    float mixNow_ = 0.5f;
    float duckEnv_ = 0.0f, duckAtk_ = 0.01f, duckRel_ = 0.001f;

    Xorshift32 rng_{0x1234567u};
    float spawnCountdown_ = 0.0f;
    double gridPos_ = 0.0;
    long long lastStep_ = -1;
    float driftValue_ = 0.0f, driftTarget_ = 0.0f;
    int   driftCounter_ = 0;
    bool  wasFrozen_ = false;
};

MPC_PLUGIN_ENTRY(Bloom)
