// Sympathy - a chord resonator for the MPC: the track rings a bank of tuned strings (MPC SDK Examples)
//
// Signal flow
// -----------
//
//   in L/R ─┬─────────────────────────────────────────────────────────────────┐ dry
//           │                                                                 │
//           ▼                                                                 │
//      Low Cut ──► Excite (gain) ──► up to 12 chord notes x 2 strings each    │
//                                     (the second string Detune cents away)   │
//                                       │                                     │
//                    one string:  ┌──► delay (1 period) ──► loop lowpass ──┐   │
//                                 │      (Brightness)       [Metal: + a    │   │
//                                 │                          dispersion    │   │
//                                 │                          allpass]      │   │
//                                 └──────── x gain (Decay) ◄───────────────┘   │
//                                 Hollow: the loop is inverted (odd harmonics) │
//                                       │                                     │
//                                       ▼  panned across Width, summed         │
//                                     DC block, level match, soft limit, Duck        │
//                                       │                                     │
//                                       └──────────── Mix ◄────────────────────┘──► Output
//
// The chord: Root, Octave (where the lowest string sits), Chord (the intervals),
// Voicing (close, open or wide) and Notes (how many strings: the intervals repeat
// up the octaves). Progression replaces Root and the chord's quality with a
// sequence of chords in the key of Root, one every Change, following the MPC's
// transport (it holds the current chord while stopped). When the chord changes,
// every string glides to its new pitch over Glide ms, like a pedal steel.
//
// Tuning: a string's loop delay is one period minus the phase delay of the loop
// filters at that pitch (computed exactly, per block), so every note is in tune
// to a fraction of a cent whatever Brightness or Type.
//
// Level: each string's input is scaled by sqrt(1 - g^2) (g = loop gain), which
// makes its output level for broadband input about the same at any Decay; a
// string tuned to a note that is in the input rings much louder, which is the point.
//
// Realtime notes: delay lines are allocated in prepare(); pow/atan2 run per block
// for the strings' coefficients, never per sample. Silent strings stop computing.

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
    kRoot,         // C .. B: the chord's root (the key, with a Progression)
    kOctave,       // octave of the lowest string (3 = C3 .. B3)
    kChord,        // chord type: the intervals the strings are tuned to
    kVoicing,      // Close, Open (every other chord tone), Wide (every third)
    kNotes,        // number of chord notes (each has two strings)
    kType,         // String, Hollow (odd harmonics), Metal (inharmonic)
    kDecay,        // s, RT60 of the strings
    kBright,       // %, loop lowpass, relative to each string's pitch: dull .. bright
    kDetune,       // cents between each note's two strings
    kExcite,       // dB, how hard the input drives the strings
    kWidth,        // %, strings spread across the stereo field
    kGlide,        // ms, how long strings take to retune when the chord changes
    kProgression,  // Off, or a chord progression in the key of Root
    kChange,       // how often the progression moves on
    kDuck,         // %, the strings dip while the input is loud
    kLowCut,       // Hz, high-pass on the input before the strings (keeps kicks from booming)
    kNumParams
};

constexpr int kMaxNotes   = 12;
constexpr int kMaxStrings = kMaxNotes * 2;

const char* const kRootNames[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

// Chord types: up to 5 intervals (semitones from the root), -1 terminated.
struct ChordDef { const char* name; int iv[6]; };
const ChordDef kChords[] = {
    { "Major",   { 0, 4, 7, -1 } },
    { "Minor",   { 0, 3, 7, -1 } },
    { "Sus2",    { 0, 2, 7, -1 } },
    { "Sus4",    { 0, 5, 7, -1 } },
    { "Maj7",    { 0, 4, 7, 11, -1 } },
    { "Min7",    { 0, 3, 7, 10, -1 } },
    { "Dom7",    { 0, 4, 7, 10, -1 } },
    { "Maj9",    { 0, 4, 7, 11, 14, -1 } },
    { "Min9",    { 0, 3, 7, 10, 14, -1 } },
    { "Add9",    { 0, 4, 7, 14, -1 } },
    { "Power",   { 0, 7, -1 } },
    { "Octaves", { 0, -1 } },
};
constexpr int kNumChords = 12;
enum { cMajor, cMinor, cSus2, cSus4, cMaj7, cMin7, cDom7, cMaj9, cMin9, cAdd9, cPower, cOctaves };

const char* const kVoicingNames[] = { "Close", "Open", "Wide" };
const char* const kTypeNames[]    = { "String", "Hollow", "Metal" };

// Progressions: (semitones above the key, quality) per step. Quality: 0 major, 1 minor, 2 dominant.
struct Step { int offset, quality; };
struct ProgDef { const char* name; int len; Step steps[4]; };
const ProgDef kProgs[] = {
    { "Off",          1, { {0, 0} } },
    { "I-V-vi-IV",    4, { {0, 0}, {7, 0}, {9, 1}, {5, 0} } },
    { "vi-IV-I-V",    4, { {9, 1}, {5, 0}, {0, 0}, {7, 0} } },
    { "I-vi-IV-V",    4, { {0, 0}, {9, 1}, {5, 0}, {7, 2} } },
    { "ii-V-I",       4, { {2, 1}, {7, 2}, {0, 0}, {0, 0} } },
    { "i-VI-III-VII", 4, { {0, 1}, {8, 0}, {3, 0}, {10, 0} } },
    { "i-iv-v-i",     4, { {0, 1}, {5, 1}, {7, 1}, {0, 1} } },
    { "I-IV",         2, { {0, 0}, {5, 0} } },
};
constexpr int kNumProgs = 8;
const char* const kChangeNames[] = { "1/2 Bar", "1 Bar", "2 Bars", "4 Bars" };
const float kChangeBars[] = { 0.5f, 1.0f, 2.0f, 4.0f };

// The chord a progression step plays, keeping the flavour of the chosen Chord: sevenths and ninths
// stay sevenths and ninths (dominant where the step says so), sus/power/octaves stay as they are.
int chordForStep(int userChord, int quality)
{
    switch (userChord)
    {
        case cSus2: case cSus4: case cPower: case cOctaves: return userChord;
        case cMaj7: case cMin7: case cDom7:  return quality == 1 ? cMin7 : quality == 2 ? cDom7 : cMaj7;
        case cMaj9: case cMin9:              return quality == 1 ? cMin9 : quality == 2 ? cDom7 : cMaj9;
        case cAdd9:                          return quality == 1 ? cMin9 : cAdd9;
        default:                             return quality == 1 ? cMinor : cMajor;
    }
}

inline int nextPow2(int n) { int p = 1; while (p < n) p <<= 1; return p; }

// Phase delay (samples) at angular frequency w of y += a (x - y).
inline float onePoleDelay(float a, float w)
{
    const float b = 1.0f - a;
    return std::atan2(b * std::sin(w), 1.0f - b * std::cos(w)) / w;
}
// The read position for linear interpolation whose phase delay at w is exactly P samples. Linear
// interpolation's delay is only its fraction at low frequencies; for high strings this matters (cents).
// (1 - d) + d e^-jw has phase -phi with tan(phi) = d sin w / (1 - d (1 - cos w)); solve for d.
inline float tuneLinear(float P, float w)
{
    const float I = std::floor(P);
    const float t = std::tan(w * (P - I));
    const float d = t / (std::sin(w) + t * (1.0f - std::cos(w)));
    return I + mpc::clamp(d, 0.0f, 1.0f);
}

// Phase delay of the first-order allpass y = c x + x1 - c y1.
inline float allpassDelay(float c, float w)
{
    // H = (c + e^-jw) / (1 + c e^-jw)
    const float nr = c + std::cos(w), ni = -std::sin(w);
    const float dr = 1.0f + c * std::cos(w), di = -c * std::sin(w);
    const float ph = std::atan2(ni, nr) - std::atan2(di, dr);
    return -ph / w;
}

struct String
{
    std::vector<float> buf;
    int   mask = 0, pos = 0;
    float delay = 100.0f, target = 100.0f;   // samples (glides to target)
    float lp = 0.0f, apX = 0.0f, apY = 0.0f, lpA = 0.5f;
    float gain = 0.0f, sign = 1.0f;          // loop gain, -1 = Hollow
    float exc = 0.0f;                        // input scale (0 = not part of the chord)
    float panL = 0.7f, panR = 0.7f;
    float level = 0.0f;                      // peak tracker to stop computing silent strings
    bool  running = false;

    void init(int len) { const int n = nextPow2(len); buf.assign((size_t)n, 0.0f); mask = n - 1; clear(); }
    void clear() { std::fill(buf.begin(), buf.end(), 0.0f); pos = 0; lp = apX = apY = 0.0f; level = 0.0f; running = false; }
};

} // namespace

class Sympathy : public mpc::Plugin
{
public:
    Sympathy() : mpc::Plugin(makeInfo())
    {
        std::vector<std::string> chords, progs;
        for (const ChordDef& c : kChords) chords.push_back(c.name);
        for (const ProgDef& p : kProgs) progs.push_back(p.name);

        addParam(mpc::floatParam ("output",   "Output",  -24.0f, 12.0f,    0.0f, "dB", 1));
        addParam(mpc::floatParam ("mix",      "Mix",       0.0f, 100.0f,  40.0f, "%",  0));
        addParam(mpc::choiceParam("root",     "Root",    std::vector<std::string>(kRootNames, kRootNames + 12), 0));
        addParam(mpc::intParam   ("octave",   "Octave",   1, 5, 3));
        addParam(mpc::choiceParam("chord",    "Chord",   chords, 0));
        addParam(mpc::choiceParam("voicing",  "Voicing", std::vector<std::string>(kVoicingNames, kVoicingNames + 3), 1));
        addParam(mpc::intParam   ("notes",    "Notes",    3, kMaxNotes, 6));
        addParam(mpc::choiceParam("type",     "Type",    std::vector<std::string>(kTypeNames, kTypeNames + 3), 0));
        addParam(mpc::logParam   ("decay",    "Decay",     0.1f, 20.0f,    3.0f, "s",  2));
        addParam(mpc::floatParam ("bright",   "Brightness", 0.0f, 100.0f, 60.0f, "%",  0));
        addParam(mpc::floatParam ("detune",   "Detune",    0.0f, 30.0f,    6.0f, "ct", 1));
        addParam(mpc::floatParam ("excite",   "Excite",  -24.0f, 12.0f,    0.0f, "dB", 1));
        addParam(mpc::floatParam ("width",    "Width",     0.0f, 100.0f,  70.0f, "%",  0));
        addParam(mpc::logParam   ("glide",    "Glide",     5.0f, 2000.0f, 80.0f, "ms", 0));
        addParam(mpc::choiceParam("progression", "Progression", progs, 0));
        addParam(mpc::choiceParam("change",   "Change",  std::vector<std::string>(kChangeNames, kChangeNames + 4), 1));
        addParam(mpc::floatParam ("duck",     "Duck",      0.0f, 100.0f,   0.0f, "%",  0));
        addParam(mpc::logParam   ("lowcut",   "Low Cut",  20.0f, 1000.0f, 100.0f, "Hz", 0));

        // Programs (plain values in parameter order). Program 0 is what an MPC Sample uses for every
        // parameter that is not on a knob (its knobs: Decay, Brightness, Mix; SHIFT: Root, Chord, Type).
        //                         Out Mix Root Oct Chord Voi Notes Type Decay Brt  Det  Exc  Wid Glide Prog Chg Duck LoCut
        addProgram("Sympathetic",   {0, 40,  0,  3,  0,    1,  6,   0,  3.0,  60,  6,   0,   70,  80,  0,  1,  0, 100});
        addProgram("Sitar Drone",   {0, 45,  2,  2, 10,    0,  6,   2,  5.0,  75,  4,   0,   80,  80,  0,  1,  0, 120});
        addProgram("Minor Hall",    {0, 45,  9,  2,  5,    2,  9,   0,  6.0,  50, 10,  -3,   90, 150,  0,  1,  0, 100});
        addProgram("Glass Pipes",   {0, 40,  5,  3,  7,    1,  8,   1,  4.0,  70,  5,   0,   80,  80,  0,  1,  0, 150});
        addProgram("Pop Changes",   {0, 45,  0,  3,  0,    1,  8,   0,  2.5,  60,  7,   0,   75, 120,  1,  1,  0, 100});
        addProgram("Dark Pedal",    {0, 50,  4,  2,  1,    2, 10,   0,  4.0,  40,  9,  -3,   85, 250,  5,  2,  0,  80});
        addProgram("Metal Bells",   {0, 35,  7,  3,  3,    2,  7,   2,  8.0,  80,  3,  -3,   90,  80,  0,  1,  0, 200});
        addProgram("Jazz Changes",  {0, 40, 10,  3,  4,    0,  8,   0,  2.0,  55,  5,   0,   70,  60,  4,  1, 30, 120});
    }

    void prepare(double sampleRate, int maxBlockSize) override
    {
        (void)maxBlockSize;
        sr_ = (float)sampleRate;
        // the longest period: C1 (32.7 Hz) as Hollow is half a period, String a whole one, plus glide room
        const int len = (int)(sr_ / 30.0f) + 16;
        for (String& s : strings_) s.init(len);
        maxDelay_ = (float)(len - 8);
        dcL_.setCutoff(10.0f, sampleRate); dcR_.setCutoff(10.0f, sampleRate);
        out_.setTime(30.0f, sampleRate);
        norm_.setTime(60.0f, sampleRate);
        duckAtk_ = 1.0f - std::exp(-1.0f / (0.003f * sr_));
        duckRel_ = 1.0f - std::exp(-1.0f / (0.300f * sr_));
        powK_    = 1.0f - std::exp(-1.0f / (0.400f * sr_));
        matchK_  = 1.0f - std::exp(-1.0f / (0.250f * sr_));
        lastLowCut_ = -1.0f;
        reset();
    }

    void reset() override
    {
        for (String& s : strings_) s.clear();
        dcL_.reset(); dcR_.reset(); lowCut_.reset();
        duckEnv_ = 0.0f;
        pin_ = pwet_ = 0.0f;
        match_ = matchTarget_ = 1.0f;
        step_ = 0;
        first_ = true;
        out_.snap(dbToGain(get(kOutput)));
        norm_.snap(1.0f);
        mixNow_ = get(kMix) * 0.01f;
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames;
        if (strings_[0].buf.empty()) { for (int c = 0; c < ctx.numOutputs; ++c) for (int i = 0; i < n; ++i) ctx.outputs[c][i] = 0.0f; return; }

        // ---- which chord: the progression step follows the transport -----------------------
        const int prog = mpc::clamp(getInt(kProgression), 0, kNumProgs - 1);
        if (prog > 0 && ctx.transport.playing && ctx.transport.ppqValid)
        {
            const int num = ctx.transport.timeSigNumerator > 0 ? ctx.transport.timeSigNumerator : 4;
            const int den = ctx.transport.timeSigDenominator > 0 ? ctx.transport.timeSigDenominator : 4;
            const double beatsPerBar = (double)num * 4.0 / (double)den;
            const double change = beatsPerBar * (double)kChangeBars[mpc::clamp(getInt(kChange), 0, 3)];
            const long long k = (long long)std::floor(ctx.transport.ppqPos / change + 1e-6);
            step_ = (int)(((k % kProgs[prog].len) + kProgs[prog].len) % kProgs[prog].len);
        }
        if (prog == 0) step_ = 0;
        const Step st = kProgs[prog].steps[step_ % kProgs[prog].len];
        const int userChord = mpc::clamp(getInt(kChord), 0, kNumChords - 1);
        const int chord = prog > 0 ? chordForStep(userChord, st.quality) : userChord;
        const int root = mpc::clamp(getInt(kRoot), 0, 11) + (prog > 0 ? st.offset : 0);

        // ---- string coefficients (per block) -----------------------------------------------
        const int   notes   = mpc::clamp(getInt(kNotes), 3, kMaxNotes);
        const int   type    = mpc::clamp(getInt(kType), 0, 2);
        const float decay   = mpc::clamp(get(kDecay), 0.1f, 20.0f);
        const float bright  = get(kBright) * 0.01f;
        const float harm    = 3.0f * std::pow(15.0f, bright);       // loop cutoff: 3 .. 45 x the note's pitch
        const float apC     = type == 2 ? -0.62f : 0.0f;            // Metal: dispersion
        const float detune  = get(kDetune);
        const float width   = get(kWidth) * 0.01f;
        const float glideMs = get(kGlide);
        const float glideK  = 1.0f - std::exp(-1.0f / std::max(1.0f, glideMs * 0.001f * sr_ * 0.25f));
        const int   voicing = mpc::clamp(getInt(kVoicing), 0, 2);
        const int   baseNote = 12 * (mpc::clamp(getInt(kOctave), 1, 5) + 1) + root;   // C3 = 48

        int ivs[6], m = 0;
        while (m < 6 && kChords[chord].iv[m] >= 0) { ivs[m] = kChords[chord].iv[m]; ++m; }

        for (int k = 0; k < kMaxNotes; ++k)
        {
            float midi = 0.0f;
            const bool on = k < notes;
            if (on)
            {
                // The chord's tones run up the octaves; Close takes each in turn, Open every
                // other one, Wide every third (so no two strings share a note).
                const int c = k * (voicing + 1);
                int note = baseNote + ivs[c % m] + 12 * (c / m);
                while (note > 100) note -= 12;                     // keep the strings in a musical range
                midi = (float)note;
            }
            for (int t = 0; t < 2; ++t)
            {
                String& s = strings_[k * 2 + t];
                if (!on) { s.exc = 0.0f; continue; }
                const float cents = (t == 0 ? -0.5f : 0.5f) * detune;
                const float f = 440.0f * std::pow(2.0f, (midi - 69.0f + cents * 0.01f) / 12.0f);
                const float loopHz = type == 1 ? 2.0f * f : f;   // Hollow: half a period, inverted
                const float w = kTwoPi * f / sr_;
                // each string's loop lowpass sits Brightness harmonics above its own pitch, so every
                // chord tone rings with the same character whatever its register
                s.lpA = 1.0f - std::exp(-kTwoPi * std::min(f * harm, 0.45f * sr_) / sr_);
                float period = sr_ / loopHz;
                // subtract what the loop filters delay at this pitch, so the string is in tune
                period -= onePoleDelay(s.lpA, w);
                if (type == 2) period -= allpassDelay(apC, w);
                s.target = tuneLinear(mpc::clamp(period, 2.0f, maxDelay_), w);
                if (first_ || !s.running) s.delay = s.target;   // a silent string can jump
                s.sign = type == 1 ? -1.0f : 1.0f;
                s.gain = std::pow(10.0f, -3.0f / (decay * loopHz));
                s.exc  = std::sqrt(std::max(1.0e-6f, 1.0f - s.gain * s.gain));
                // stereo: a note's two strings sit either side of the note's place (notes alternate a
                // little left and right); as the detuned pair drifts in and out of phase the sound moves
                // across the field, which is what makes it wide
                const float place = width * 0.3f * ((k & 1) ? 1.0f : -1.0f);
                const float pan = mpc::clamp(place + width * 0.7f * (t == 0 ? -1.0f : 1.0f), -1.0f, 1.0f);
                const float th = (pan + 1.0f) * 0.25f * kPi;
                s.panL = std::cos(th); s.panR = std::sin(th);
            }
        }
        first_ = false;

        const float excite = dbToGain(get(kExcite));
        const float duck   = get(kDuck) * 0.01f;
        updateLowCut(get(kLowCut));
        norm_.setTarget(2.2f / std::sqrt((float)(2 * notes)));
        out_.setTarget(dbToGain(get(kOutput)));
        const float mixTarget = get(kMix) * 0.01f;
        const float mixStart = mixNow_;
        mixNow_ += (mixTarget - mixNow_) * std::min(1.0f, (float)n / (0.02f * sr_));
        const float dry0 = std::cos(mixStart * 0.5f * kPi), wet0 = std::sin(mixStart * 0.5f * kPi);
        const float dry1 = std::cos(mixNow_ * 0.5f * kPi), wet1 = std::sin(mixNow_ * 0.5f * kPi);
        const float dStep = (dry1 - dry0) / (float)n, wStep = (wet1 - wet0) / (float)n;

        const float* inL = (ctx.inputs && ctx.numInputs > 0) ? ctx.inputs[0] : nullptr;
        const float* inR = (ctx.inputs && ctx.numInputs > 1) ? ctx.inputs[1] : inL;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : nullptr;

        // ---- excitation for the whole block (inputs may alias outputs: read them first) ----------
        float exc[512], dryL[512], dryR[512], accL[512], accR[512];
        for (int base = 0; base < n; base += 512)
        {
            const int len = std::min(512, n - base);
            float blockPeak = 0.0f;
            for (int i = 0; i < len; ++i)
            {
                const float xl = inL ? inL[base + i] : 0.0f, xr = inR ? inR[base + i] : 0.0f;
                dryL[i] = xl; dryR[i] = xr;
                exc[i] = lowCut_.process(0.5f * (xl + xr)) * excite;
                blockPeak = std::max(blockPeak, std::fabs(exc[i]));
                accL[i] = accR[i] = 0.0f;
            }

            // ---- strings: outer loop per string, its state in registers ---------------------------
            for (String& s : strings_)
            {
                const bool fed = s.exc > 0.0f && blockPeak > 1.0e-7f;
                if (!fed && !s.running) continue;
                renderString(s, exc, accL, accR, len, fed ? s.exc : 0.0f, glideK, apC);
            }

            // ---- level match: how loud the strings are against the input, measured slowly ------------
            // (power followers over ~0.4 s, independent of Excite). The wet moves 60 % of the way (in dB)
            // towards the input's level, within -12 .. +15 dB, and only while there is input, so tails ring out
            // naturally. Drums and pads in any key then give a usable balance at the same Mix.
            const float invExc = 1.0f / std::max(1.0e-4f, excite);
            for (int i = 0; i < len; ++i)
            {
                const float e = exc[i] * invExc, w = 0.5f * (accL[i] + accR[i]) * invExc;
                pin_ += (e * e - pin_) * powK_;
                pwet_ += (w * w - pwet_) * powK_;
            }
            if (pin_ > 1.0e-7f) matchTarget_ = mpc::clamp(std::pow(pin_ / (pwet_ * 0.4f + 1.0e-12f), 0.3f), 0.25f, 6.0f);

            // ---- output ----------------------------------------------------------------------------
            for (int i = 0; i < len; ++i)
            {
                const int f = base + i;
                match_ += (matchTarget_ - match_) * matchK_;
                const float g = norm_.process() * match_;
                float wl = accL[i] * g, wr = accR[i] * g;
                wl -= dcL_.process(wl);
                wr -= dcR_.process(wr);
                const float lvl = std::max(std::fabs(dryL[i]), std::fabs(dryR[i]));
                duckEnv_ += (lvl - duckEnv_) * (lvl > duckEnv_ ? duckAtk_ : duckRel_);
                const float dg = 1.0f - duck * std::min(1.0f, duckEnv_ * 3.0f);
                const float og = out_.process();
                const float dryG = dry0 + dStep * (float)f, wetG = (wet0 + wStep * (float)f) * dg;
                outL[f] = (dryL[i] * dryG + softLimit(wl) * wetG) * og;
                if (outR) outR[f] = (dryR[i] * dryG + softLimit(wr) * wetG) * og;
            }
        }
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "Sympathy";
        info.vendor       = "MPC SDK Examples";
        info.uniqueId     = MPC_FOURCC(kUid[0], kUid[1], kUid[2], kUid[3]);
        info.version      = 1000;
        info.isInstrument = false;
        info.numInputs    = 2;
        info.numOutputs   = 2;
        info.tailSamples  = 44100 * 20;   // strings ring for up to 20 s
        return info;
    }
    static constexpr char kUid[5] = "MxSp";

    static float softLimit(float x)
    {
        const float a = std::fabs(x);
        if (a <= 0.8f) return x;
        const float y = 0.8f + 0.2f * fastTanh((a - 0.8f) * 5.0f);
        return x < 0.0f ? -y : y;
    }

    void updateLowCut(float hz)
    {
        if (hz == lastLowCut_) return;
        lastLowCut_ = hz;
        lowCut_.setCoeffs(BiquadCoeffs::highpass(sr_, mpc::clamp(hz, 10.0f, 0.45f * sr_), 0.7071f));
    }

    void renderString(String& s, const float* exc, float* accL, float* accR, int n,
                      float excScale, float glideK, float apC)
    {
        float* b = s.buf.data();
        const int mask = s.mask;
        int pos = s.pos;
        float d = s.delay, lp = s.lp, apX = s.apX, apY = s.apY, peak = 0.0f;
        const float tgt = s.target, g = s.gain * s.sign, pl = s.panL, pr = s.panR, lpA = s.lpA;
        for (int i = 0; i < n; ++i)
        {
            d += (tgt - d) * glideK;
            // read one period back (linear interpolation)
            const float rd = (float)pos - d;
            const float fl = std::floor(rd);
            const int   i0 = (int)fl;
            const float fr = rd - fl;
            const float a = b[i0 & mask], c = b[(i0 + 1) & mask];
            float y = a + fr * (c - a);
            lp += lpA * (y - lp);
            y = lp;
            if (apC != 0.0f) { const float o = apC * y + apX - apC * apY; apX = y; apY = o; y = o; }
            b[pos] = exc[i] * excScale + g * y;
            pos = (pos + 1) & mask;
            accL[i] += pl * y;
            accR[i] += pr * y;
            peak = std::max(peak, std::fabs(y));
        }
        s.pos = pos; s.delay = d; s.lp = lp; s.apX = apX; s.apY = apY;
        // keep computing while it still sounds (or while it is fed); stop once it is ~-120 dB
        s.level = peak;
        s.running = excScale > 0.0f || peak > 1.0e-6f;
        if (!s.running) { std::fill(s.buf.begin(), s.buf.end(), 0.0f); s.lp = s.apX = s.apY = 0.0f; }
    }

    float sr_ = 44100.0f, maxDelay_ = 1000.0f;
    String strings_[kMaxStrings];
    OnePoleLP dcL_, dcR_;
    Biquad lowCut_;
    float lastLowCut_ = -1.0f;
    Smoother out_, norm_;
    float mixNow_ = 0.4f;
    float duckEnv_ = 0.0f, duckAtk_ = 0.01f, duckRel_ = 0.001f;
    float pin_ = 0.0f, pwet_ = 0.0f, powK_ = 1e-4f, match_ = 1.0f, matchTarget_ = 1.0f, matchK_ = 1e-4f;
    int  step_ = 0;
    bool first_ = true;
};

MPC_PLUGIN_ENTRY(Sympathy)
