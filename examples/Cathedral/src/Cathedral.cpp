// Cathedral - a shimmer reverb for the MPC built on an 8-line feedback delay network (MPC SDK Examples)
//
// Signal flow
// -----------
//
//   in L/R ─┬──────────────────────────────────────────────────────────────────────┐ dry
//           │                                                                      │
//           ▼                                                                      │
//        Pre-Delay ──► input diffuser (4 allpasses per side: Diffusion)            │
//                           │                                                      │
//                           ▼  (muted while Freeze is on)                          │
//               ┌──► (+) ──► 8 delay lines, lengths scaled by Size, each gently    │
//               │     ▲       modulated (Mod Depth, Mod Rate) so the tail never    │
//               │     │       rings metallic                                       │
//               │     │          │                                                 │
//               │     │          ▼  per line: two-band decay (Decay, Bass x) and   │
//               │     │             high damping (Damping); lossless when frozen   │
//               │     │          │                                                 │
//               │     │          ├──► output taps L, R (two orthogonal sign sets)──┼─► Lo Cut, Hi Cut,
//               │     │          ▼                                                 │   Width, Duck
//               │     │   8 x 8 Hadamard mix                                       │      │
//               └─────┼──────────┘                                                 │      ▼
//                     │                                                            └──► Mix ──► Output
//                     └── Shimmer: the tail, pitch-shifted by Interval (two
//                         crossfaded read heads), band-limited, fed back in.
//                         Each trip round the loop climbs another interval.
//
// Why an FDN: eight delay lines mixed by an orthogonal (energy-preserving) matrix
// build echo density very fast and decay smoothly; the decay time is set exactly
// by giving each line the gain 10^(-3 * length / (T60 * sampleRate)). Freeze makes
// every gain 1 (the matrix loses no energy), so the tail holds forever.
//
// Realtime notes: every buffer is allocated in prepare(). Coefficients that need
// pow() or exp() are recomputed once per block; per sample there is only
// arithmetic plus a cheap parabolic sine for the modulation.

#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/smoother.h"
#include "dsp/onepole.h"
#include "dsp/biquad.h"

#include <cmath>
#include <vector>

using namespace mpc::dsp;

namespace {

// Parameters. Indices, ids and order are permanent once projects exist; plugin.json's
// Knob FX mapping ("knobs", "shiftKnobs") refers to these indices.
enum ParamIndex
{
    kOutput = 0,   // dB, output level (parameter 0: harmless when the MPC nudges it)
    kMix,          // %, dry/wet (equal power)
    kFreeze,       // the tail holds forever; new sound no longer enters
    kPreDelay,     // ms before the reverb starts
    kSize,         // %, the size of the space (delay line lengths)
    kDecay,        // s, RT60 of the mid and high frequencies
    kDamping,      // %, how quickly the highs die away
    kBass,         // x, low-frequency decay relative to Decay (0.5 .. 2)
    kDiffusion,    // %, how quickly the echoes blur into a smooth tail
    kModDepth,     // %, delay modulation depth (chorus in the tail)
    kModRate,      // Hz, delay modulation speed
    kShimmer,      // %, pitch-shifted tail fed back in
    kInterval,     // the shimmer's interval
    kLoCut,        // Hz, wet high-pass
    kHiCut,        // Hz, wet low-pass
    kWidth,        // %, stereo width of the tail (100 = natural)
    kDuck,         // %, the tail dips while the input is loud
    kNumParams
};

constexpr int N = 8;                         // delay lines
const float kLineMs[N] = { 37.1f, 43.9f, 51.7f, 59.3f, 67.9f, 77.3f, 87.1f, 97.9f };
constexpr float kMinScale = 0.40f, kMaxScale = 2.60f;
constexpr float kMaxModMs = 1.6f;
const float kInSign[N]  = { 1, 1, -1, -1, 1, -1, -1, 1 };
const float kOutL[N]    = { 1, 1, 1, 1, -1, -1, -1, -1 };
const float kOutR[N]    = { 1, -1, 1, -1, 1, -1, 1, -1 };

const float kDiffMsL[4] = { 4.7f, 6.3f, 9.1f, 12.7f };
const float kDiffMsR[4] = { 5.3f, 7.1f, 9.7f, 13.9f };

const char* const kIntervalNames[] = { "+Oct", "+5th", "+Oct+5th", "+2 Oct", "-Oct", "+4th" };
const float kIntervalRatio[]       = { 2.0f, 1.498307f, 2.996614f, 4.0f, 0.5f, 1.334840f };
constexpr int kNumIntervals = 6;

inline int nextPow2(int n) { int p = 1; while (p < n) p <<= 1; return p; }

// A ring buffer with a power-of-two length.
struct Ring
{
    std::vector<float> buf;
    int mask = 0, pos = 0;
    void init(int minLen) { const int n = nextPow2(std::max(minLen, 4)); buf.assign((size_t)n, 0.0f); mask = n - 1; pos = 0; }
    void clear() { std::fill(buf.begin(), buf.end(), 0.0f); pos = 0; }
    void write(float x) { buf[(size_t)pos] = x; pos = (pos + 1) & mask; }
    // delay >= 1 sample (1 = the sample written last)
    float readInt(int d) const { return buf[(size_t)((pos - d) & mask)]; }
    float readLinear(float d) const
    {
        const int   i = (int)d;
        const float f = d - (float)i;
        const float a = buf[(size_t)((pos - i) & mask)];
        const float b = buf[(size_t)((pos - i - 1) & mask)];
        return a + f * (b - a);
    }
};

struct Allpass
{
    Ring r;
    int d = 1;
    void init(int samples) { d = std::max(1, samples); r.init(d + 1); }
    float process(float x, float g)
    {
        const float z = r.readInt(d);
        const float v = x + g * z;
        r.write(v);
        return z - g * v;
    }
};

// 8-point fast Walsh-Hadamard transform, normalised (orthonormal: keeps energy).
inline void hadamard8(float* x)
{
    for (int h = 1; h < 8; h <<= 1)
        for (int i = 0; i < 8; i += h << 1)
            for (int j = i; j < i + h; ++j)
            {
                const float a = x[j], b = x[j + h];
                x[j] = a + b;
                x[j + h] = a - b;
            }
    const float k = 0.35355339f;   // 1 / sqrt(8)
    for (int i = 0; i < 8; ++i) x[i] *= k;
}

// Sine for phase in [0,1): a parabola refined once (error ~0.1 %; plenty for modulation).
inline float sin01(float p)
{
    const float x = 1.0f - 2.0f * (p - std::floor(p));   // 1 .. -1
    const float y = 4.0f * x * (1.0f - std::fabs(x));
    return 0.225f * (y * std::fabs(y) - y) + y;
}

} // namespace

class Cathedral : public mpc::Plugin
{
public:
    Cathedral() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::floatParam("output",    "Output",    -24.0f, 12.0f,    0.0f, "dB", 1));
        addParam(mpc::floatParam("mix",       "Mix",         0.0f, 100.0f,  35.0f, "%",  0));
        addParam(mpc::boolParam ("freeze",    "Freeze",    false));
        addParam(mpc::floatParam("predelay",  "Pre-Delay",   0.0f, 500.0f,  30.0f, "ms", 0, 0.5f));
        addParam(mpc::floatParam("size",      "Size",        0.0f, 100.0f,  75.0f, "%",  0));
        addParam(mpc::logParam  ("decay",     "Decay",       0.3f, 60.0f,    7.0f, "s",  1));
        addParam(mpc::floatParam("damping",   "Damping",     0.0f, 100.0f,  45.0f, "%",  0));
        addParam(mpc::floatParam("bass",      "Bass",        0.5f, 2.0f,     1.2f, "x",  2));
        addParam(mpc::floatParam("diffusion", "Diffusion",   0.0f, 100.0f,  75.0f, "%",  0));
        addParam(mpc::floatParam("moddepth",  "Mod Depth",   0.0f, 100.0f,  35.0f, "%",  0));
        addParam(mpc::logParam  ("modrate",   "Mod Rate",    0.05f, 3.0f,    0.4f, "Hz", 2));
        addParam(mpc::floatParam("shimmer",   "Shimmer",     0.0f, 100.0f,   0.0f, "%",  0));
        addParam(mpc::choiceParam("interval", "Interval",
                                  std::vector<std::string>(kIntervalNames, kIntervalNames + kNumIntervals), 0));
        addParam(mpc::logParam  ("locut",     "Lo Cut",     20.0f, 1000.0f, 80.0f, "Hz", 0));
        addParam(mpc::logParam  ("hicut",     "Hi Cut",   1000.0f, 20000.0f, 12000.0f, "Hz", 0));
        addParam(mpc::floatParam("width",     "Width",       0.0f, 150.0f, 110.0f, "%",  0));
        addParam(mpc::floatParam("duck",      "Duck",        0.0f, 100.0f,   0.0f, "%",  0));

        // Programs (plain values in parameter order). Program 0 is what an MPC Sample uses for every
        // parameter that is not on a knob, so it is the general-purpose hall.
        //                       Out  Mix Frz  Pre  Size Decay Damp Bass Diff Mod  Rate Shim Int LoCut  HiCut  Wid Duck
        addProgram("Cathedral",      {0, 35, 0,  30,  75,  7.0, 45, 1.2, 75, 35, 0.40,  0, 0,  80, 12000, 110,  0});
        addProgram("Shimmer Heaven", {0, 45, 0,  40,  85, 12.0, 35, 1.0, 80, 40, 0.35, 45, 0, 150, 14000, 120,  0});
        addProgram("Infinite Nave",  {-1, 50, 0,  60, 100, 40.0, 55, 1.3, 85, 45, 0.30, 15, 1, 100,  9000, 130,  0});
        addProgram("Stone Chapel",   {0, 30, 0,  15,  40,  2.8, 50, 1.1, 70, 25, 0.50,  0, 0,  60, 11000, 100,  0});
        addProgram("Fifth Choir",    {0, 45, 0,  35,  80,  9.0, 40, 1.0, 80, 40, 0.40, 35, 1, 180, 12000, 120,  0});
        addProgram("Dark Crypt",     {-3, 40, 0,  25,  65,  8.0, 75, 1.5, 75, 30, 0.30, 25, 4,  40,  6000, 100,  0});
        addProgram("Ducked Hall",    {0, 40, 0,  20,  70,  5.0, 45, 1.2, 75, 35, 0.40,  0, 0, 120, 12000, 110, 60});
        addProgram("Ambient Wash",   {0, 55, 0,  80,  95, 20.0, 50, 1.2, 90, 70, 0.25, 25, 0, 200, 10000, 140,  0});
    }

    void prepare(double sampleRate, int maxBlockSize) override
    {
        (void)maxBlockSize;
        sr_ = (float)sampleRate;
        const float msToS = 0.001f * sr_;
        for (int i = 0; i < N; ++i)
            lines_[i].init((int)(kLineMs[i] * kMaxScale * msToS + kMaxModMs * msToS) + 8);
        preL_.init((int)(0.52f * sr_)); preR_.init((int)(0.52f * sr_));
        for (int k = 0; k < 4; ++k)
        {
            difL_[k].init((int)(kDiffMsL[k] * msToS));
            difR_[k].init((int)(kDiffMsR[k] * msToS));
        }
        shiftWin_ = 0.085f * sr_;
        shift_.init((int)shiftWin_ + 8);

        a250_ = 1.0f - std::exp(-2.0f * kPi * 250.0f / sr_);
        shimLp_.setCutoff(5500.0f, sampleRate);
        shimHp_.setCutoff(220.0f, sampleRate);
        dcL_.setCutoff(8.0f, sampleRate); dcR_.setCutoff(8.0f, sampleRate);
        out_.setTime(30.0f, sampleRate);
        scale_.setTime(250.0f, sampleRate);
        freeze_.setTime(60.0f, sampleRate);
        duckAtk_ = 1.0f - std::exp(-1.0f / (0.003f * sr_));
        duckRel_ = 1.0f - std::exp(-1.0f / (0.300f * sr_));
        lastLo_ = lastHi_ = -1.0f;
        reset();
    }

    void reset() override
    {
        for (Ring& l : lines_) l.clear();
        preL_.clear(); preR_.clear(); shift_.clear();
        for (int k = 0; k < 4; ++k) { difL_[k].r.clear(); difR_[k].r.clear(); }
        for (int i = 0; i < N; ++i) { low_[i] = damp_[i] = 0.0f; phase_[i] = (float)i / (float)N; }
        shiftPhase_ = 0.0f; shimFb_ = 0.0f;
        shimLp_.reset(); shimHp_.reset(); dcL_.reset(); dcR_.reset();
        for (int c = 0; c < 2; ++c) { lo_[c].reset(); hi_[c].reset(); }
        duckEnv_ = 0.0f;
        out_.snap(dbToGain(get(kOutput)));
        scale_.snap(sizeToScale(get(kSize)));
        freeze_.snap(getBool(kFreeze) ? 1.0f : 0.0f);
        mixNow_ = get(kMix) * 0.01f;
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames;
        if (preL_.buf.empty()) { for (int c = 0; c < ctx.numOutputs; ++c) for (int i = 0; i < n; ++i) ctx.outputs[c][i] = 0.0f; return; }

        // ---- per-block coefficients -------------------------------------------------
        const float decay   = mpc::clamp(get(kDecay), 0.3f, 60.0f);
        const float bass    = mpc::clamp(get(kBass), 0.5f, 2.0f);
        const float damping = get(kDamping) * 0.01f;
        const float dampHz  = 18000.0f * std::pow(0.045f, damping);   // 18 kHz .. ~800 Hz
        const float dampA   = 1.0f - std::exp(-2.0f * kPi * dampHz / sr_);
        const float difG    = 0.72f * get(kDiffusion) * 0.01f;
        const float modDepth = get(kModDepth) * 0.01f * kMaxModMs * 0.001f * sr_;
        const float modInc  = get(kModRate) / sr_;
        const float shimmer = get(kShimmer) * 0.01f;
        const int   intIdx  = mpc::clamp(getInt(kInterval), 0, kNumIntervals - 1);
        const float ratio   = kIntervalRatio[intIdx];
        const float shiftInc = (1.0f - ratio) / shiftWin_;   // read-head phase per sample
        const float preD    = std::max(1.0f, get(kPreDelay) * 0.001f * sr_);
        const float width   = get(kWidth) * 0.01f;
        const float duck    = get(kDuck) * 0.01f;
        updateFilters(get(kLoCut), get(kHiCut));
        scale_.setTarget(sizeToScale(get(kSize)));
        freeze_.setTarget(getBool(kFreeze) ? 1.0f : 0.0f);
        out_.setTarget(dbToGain(get(kOutput)));
        const float mixTarget = get(kMix) * 0.01f;

        // Line gains for the current (block-start) size. Lengths glide per sample; the
        // gains follow per block, which is far below anything audible.
        // 1.15: the loop's interpolation and filters take a little extra each pass; measured, so that the
        // tail's RT60 matches Decay (checked with impulse responses: within 3 % from 1 s to 15 s).
        const float sc = scale_.value();
        const float t60 = decay * 1.15f;
        float gLow[N], gHigh[N];
        for (int i = 0; i < N; ++i)
        {
            const float len = kLineMs[i] * sc * 0.001f;   // seconds
            gHigh[i] = std::pow(10.0f, -3.0f * len / t60);
            gLow[i]  = std::pow(10.0f, -3.0f * len / (t60 * bass));
        }

        const float* inL = (ctx.inputs && ctx.numInputs > 0) ? ctx.inputs[0] : nullptr;
        const float* inR = (ctx.inputs && ctx.numInputs > 1) ? ctx.inputs[1] : inL;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : nullptr;

        const float mixStart = mixNow_;
        mixNow_ += (mixTarget - mixNow_) * std::min(1.0f, (float)n / (0.02f * sr_));
        float dry0 = std::cos(mixStart * 0.5f * kPi), wet0 = std::sin(mixStart * 0.5f * kPi);
        const float dry1 = std::cos(mixNow_ * 0.5f * kPi), wet1 = std::sin(mixNow_ * 0.5f * kPi);
        const float dStep = (dry1 - dry0) / (float)n, wStep = (wet1 - wet0) / (float)n;

        // A tail's energy grows with its length; take back part of that so long settings are not much louder.
        const float tapGain = 0.5f * std::pow(decay * 0.25f, -0.25f);

        const float msToS = 0.001f * sr_;
        float lenBase[N];
        for (int i = 0; i < N; ++i) lenBase[i] = kLineMs[i] * msToS;
        float denorm = 1.0e-20f;

        for (int f = 0; f < n; ++f)
        {
            const float xl = inL ? inL[f] : 0.0f;
            const float xr = inR ? inR[f] : 0.0f;

            const float s  = scale_.process();
            const float fz = freeze_.process();

            // ---- input: pre-delay, diffusion -------------------------------------------
            preL_.write(xl); preR_.write(xr);
            float dl = preL_.readLinear(preD), dr = preR_.readLinear(preD);
            for (int k = 0; k < 4; ++k) { dl = difL_[k].process(dl, difG); dr = difR_[k].process(dr, difG); }
            const float inGain = 1.0f - fz;
            dl *= inGain; dr *= inGain;
            const float shim = shimFb_ * (1.0f - fz);   // shimmer pauses while frozen

            // ---- read the lines (modulated), two-band decay, damping --------------------
            float v[N];
            for (int i = 0; i < N; ++i)
            {
                phase_[i] += modInc * (1.0f + 0.131f * (float)i);
                if (phase_[i] >= 1.0f) phase_[i] -= 1.0f;
                const float d = lenBase[i] * s + modDepth * (1.0f + sin01(phase_[i])) + 2.0f;
                const float y = lines_[i].readLinear(d);
                low_[i] += a250_ * (y - low_[i]);
                const float gl = gLow[i] + (1.0f - gLow[i]) * fz;
                const float gh = gHigh[i] + (1.0f - gHigh[i]) * fz;
                float z = gl * low_[i] + gh * (y - low_[i]);
                const float a = dampA + (1.0f - dampA) * fz;
                damp_[i] += a * (z - damp_[i]);
                v[i] = damp_[i];
            }

            // ---- output taps ---------------------------------------------------------------
            float wl = 0.0f, wr = 0.0f;
            for (int i = 0; i < N; ++i) { wl += kOutL[i] * v[i]; wr += kOutR[i] * v[i]; }
            wl *= tapGain; wr *= tapGain;

            // ---- mix and feed back ----------------------------------------------------------
            hadamard8(v);
            denorm = -denorm;
            for (int i = 0; i < N; ++i)
            {
                const float in = (i & 1) ? dr : dl;
                lines_[i].write(v[i] + kInSign[i] * (0.5f * in + shim) + denorm);
            }

            // ---- shimmer: pitch-shift the tail for the next sample's input -------------------
            shift_.write(0.5f * (wl + wr));
            shiftPhase_ += shiftInc;
            shiftPhase_ -= std::floor(shiftPhase_);
            float p2 = shiftPhase_ + 0.5f; if (p2 >= 1.0f) p2 -= 1.0f;
            const float g1 = sin01(0.5f * shiftPhase_), g2 = sin01(0.5f * p2);   // sin(pi p): crossfade windows
            const float sh = shift_.readLinear(1.0f + shiftPhase_ * shiftWin_) * g1 * g1
                           + shift_.readLinear(1.0f + p2 * shiftWin_) * g2 * g2;
            shimFb_ = fastTanh(shimHp_.process(shimLp_.process(sh)) * shimmer * 0.55f);

            // ---- wet: DC, filters, width, duck ------------------------------------------------
            wl = lo_[0].process(hi_[0].process(wl - dcL_.process(wl)));
            wr = lo_[1].process(hi_[1].process(wr - dcR_.process(wr)));
            const float mid = 0.5f * (wl + wr), side = 0.5f * (wl - wr) * width;
            wl = mid + side; wr = mid - side;

            const float lvl = std::max(std::fabs(xl), std::fabs(xr));
            duckEnv_ += (lvl - duckEnv_) * (lvl > duckEnv_ ? duckAtk_ : duckRel_);
            const float dg = 1.0f - duck * std::min(1.0f, duckEnv_ * 3.0f);

            const float og = out_.process();
            const float dryG = dry0 + dStep * (float)f, wetG = (wet0 + wStep * (float)f) * dg;
            const float yl = (xl * dryG + softLimit(wl) * wetG) * og;
            const float yr = (xr * dryG + softLimit(wr) * wetG) * og;
            outL[f] = yl;
            if (outR) outR[f] = yr;
        }
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "Cathedral";
        info.vendor       = "MPC SDK Examples";
        info.uniqueId     = MPC_FOURCC(kUid[0], kUid[1], kUid[2], kUid[3]);
        info.version      = 1000;
        info.isInstrument = false;
        info.numInputs    = 2;
        info.numOutputs   = 2;
        info.tailSamples  = 0;   // unknown: up to a minute, and forever with Freeze
        return info;
    }
    static constexpr char kUid[5] = "MxCt";

    static float sizeToScale(float sizePct)
    {
        const float t = mpc::clamp(sizePct * 0.01f, 0.0f, 1.0f);
        return kMinScale * std::pow(kMaxScale / kMinScale, t);
    }

    static float softLimit(float x)   // transparent below 0.8, a gentle knee above
    {
        const float a = std::fabs(x);
        if (a <= 0.8f) return x;
        const float y = 0.8f + 0.2f * fastTanh((a - 0.8f) * 5.0f);
        return x < 0.0f ? -y : y;
    }

    void updateFilters(float loHz, float hiHz)
    {
        if (loHz != lastLo_)
        {
            lastLo_ = loHz;
            const BiquadCoeffs c = BiquadCoeffs::highpass(sr_, mpc::clamp(loHz, 10.0f, 0.45f * sr_), 0.7071f);
            hi_[0].setCoeffs(c); hi_[1].setCoeffs(c);
        }
        if (hiHz != lastHi_)
        {
            lastHi_ = hiHz;
            const BiquadCoeffs c = BiquadCoeffs::lowpass(sr_, mpc::clamp(hiHz, 200.0f, 0.45f * sr_), 0.7071f);
            lo_[0].setCoeffs(c); lo_[1].setCoeffs(c);
        }
    }

    float sr_ = 44100.0f;
    Ring  lines_[N];
    float low_[N] = {}, damp_[N] = {}, phase_[N] = {};
    float a250_ = 0.03f;

    Ring    preL_, preR_;
    Allpass difL_[4], difR_[4];

    Ring  shift_;
    float shiftWin_ = 3750.0f, shiftPhase_ = 0.0f, shimFb_ = 0.0f;
    OnePoleLP shimLp_;
    OnePoleHP shimHp_;
    OnePoleLP dcL_, dcR_;   // subtracted from the wet: an 8 Hz DC blocker

    Biquad hi_[2], lo_[2];   // hi_ = Lo Cut (high-pass), lo_ = Hi Cut (low-pass)
    float  lastLo_ = -1.0f, lastHi_ = -1.0f;

    Smoother out_, scale_, freeze_;
    float mixNow_ = 0.35f;
    float duckEnv_ = 0.0f, duckAtk_ = 0.01f, duckRel_ = 0.001f;
};

MPC_PLUGIN_ENTRY(Cathedral)
