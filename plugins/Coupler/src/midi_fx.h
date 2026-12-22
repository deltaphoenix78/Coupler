// Coupler 2.7 MIDI effects: what happens to the sequencer's notes on the way to the sound source (and Seq Out).
//
// Chain, in this order, for every note the sequencer plays:
//   Chance      drop the note (keep = Chance %)
//   Chord       one note -> a chord (fixed shapes, or stacked in the scale), Voicing, Strum (ms between notes)
//   Octave      now and then jump the note (or chord) an octave or two
//   Scale       move every note to the nearest note of the scale (Root + Scale)
//   Arp         notes held go to the arpeggiator, which plays them one by one at Arp Rate (tempo synced)
//   Ratchet     now and then turn a note into a burst (Count hits at Rate, velocity Fade)
//   Humanize    a random late start (0..Hum Time ms, never early) and velocity (+/- Hum Vel %)
//   Delay       every note-on and note-off again after Delay, Repeats times, quieter (Decay) and transposed (Pitch)
// Output: a note on the same key can overlap itself (echoes, chords that meet in the scale). The key is then ended and
// started again, and only the last of the overlapping note-offs goes out: the synth always sees on, off, on, off.
//
// Realtime: fixed arrays only, no allocation or locks. Times are in samples since the effect started.
#pragma once
#include "mpc_plugin.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace lanes {

// Note lengths in quarter notes (Delay, Arp Rate).
inline constexpr int kFxDivCount = 9;
inline const char* const kFxDivNames[kFxDivCount] = {"1/32", "1/16T", "1/16", "1/8T", "1/8", "1/8D", "1/4", "1/4D", "1/2"};
inline constexpr double kFxDivQn[kFxDivCount] = {0.125, 1.0 / 6.0, 0.25, 1.0 / 3.0, 0.5, 0.75, 1.0, 1.5, 2.0};
// Ratchet rates
inline constexpr int kFxRatRateCount = 4;
inline const char* const kFxRatRateNames[kFxRatRateCount] = {"1/64", "1/32", "1/16T", "1/16"};
inline constexpr double kFxRatRateQn[kFxRatRateCount] = {0.0625, 0.125, 1.0 / 6.0, 0.25};
inline constexpr int kFxRatCountCount = 5;
inline const char* const kFxRatCountNames[kFxRatCountCount] = {"2", "3", "4", "6", "8"};
inline constexpr int kFxRatCounts[kFxRatCountCount] = {2, 3, 4, 6, 8};

inline constexpr int kFxScaleCount = 13;
inline const char* const kFxScaleNames[kFxScaleCount] = {"Off", "Major", "Minor", "Dorian", "Phrygian", "Lydian", "Mixolydian",
                                                       "Locrian", "Harm Minor", "Mel Minor", "Maj Penta", "Min Penta", "Blues"};
inline constexpr uint16_t kFxScaleMask[kFxScaleCount] = {   // bit k = semitone k above the root
    0xFFF, 0xAB5, 0x5AD, 0x6AD, 0x5AB, 0xAD5, 0x6B5, 0x56B, 0x9AD, 0xAAD, 0x295, 0x4A9, 0x4E9};
inline const char* const kFxRootNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

inline constexpr int kFxChordCount = 14;
inline const char* const kFxChordNames[kFxChordCount] = {"Off", "Octave", "Fifth", "Major", "Minor", "Sus2", "Sus4",
                                                       "Maj7", "Min7", "Dom7", "Dim", "Aug", "In Scale", "In Scale 7"};
inline constexpr int kFxVoicingCount = 5;
inline const char* const kFxVoicingNames[kFxVoicingCount] = {"Close", "Inv 1", "Inv 2", "Open", "Bass Oct"};
inline constexpr int kFxOctRangeCount = 4;
inline const char* const kFxOctRangeNames[kFxOctRangeCount] = {"+1 Oct", "-1 Oct", "+/-1 Oct", "+/-2 Oct"};
inline constexpr int kFxDlyPitchCount = 6;
inline const char* const kFxDlyPitchNames[kFxDlyPitchCount] = {"0", "+12", "-12", "+7", "+5", "-5"};
inline constexpr int kFxDlyPitchSemis[kFxDlyPitchCount] = {0, 12, -12, 7, 5, -5};
inline constexpr int kFxArpCount = 6;
inline const char* const kFxArpNames[kFxArpCount] = {"Off", "Up", "Down", "Up/Down", "Random", "As Played"};

struct FxSettings
{
    bool on = true;
    float keep = 1.0f;           // Chance, 0..1
    float humMs = 0.0f;          // 0..30
    float humVel = 0.0f;         // 0..0.5
    float octChance = 0.0f;      // 0..1
    int octRange = 0;            // kFxOctRangeNames
    int scale = 0, root = 0;
    int chord = 0, voicing = 0;
    float strumMs = 0.0f;        // 0..50 per chord note
    float ratChance = 0.0f;      // 0..1
    int ratCount = 0, ratRate = 1;
    float ratFade = 0.0f;        // 0..1: the last hit's velocity drop
    int delay = 0;               // 0 = off, else kFxDivQn[delay - 1]
    int dlyRepeats = 3;
    float dlyDecay = 0.3f;       // velocity drop per repeat, 0..1
    int dlyPitch = 0;
    int arp = 0, arpRate = 2, arpOct = 1;
    float arpGate = 0.5f;        // 0.1..1
};

class MidiFx
{
public:
    // Forget everything without sending anything (the sound source was just told to let go of all notes).
    void reset()
    {
        numQ_ = 0;
        numHeld_ = 0;
        arpIdx_ = 0;
        for (auto& c : count_) for (auto& k : c) k = 0;
        for (auto& c : map_) for (auto& m : c) m = Entry{};
    }

    // in: this block's notes (sampleOffset order). out: what goes on (capacity maxOut). n frames at sr.
    // Off: notes pass straight through (after letting go of what the effects still hold).
    int process(const mpc::MidiEvent* in, int numIn, int n, double sr, const mpc::Transport& tr, const FxSettings& s,
                mpc::MidiEvent* out, int maxOut)
    {
        numOut_ = 0; out_ = out; maxOut_ = maxOut;
        const bool arpOn = s.on && s.arp > 0;
        if (s.on != lastOn_ || arpOn != lastArp_)   // switched on/off, or the arpeggiator: start clean
        {
            flushAt(0);
            lastOn_ = s.on; lastArp_ = arpOn;
        }
        const double bpm = tr.tempoValid && tr.bpm > 1.0 ? tr.bpm : 120.0;
        spq_ = sr * 60.0 / bpm;   // samples per quarter note
        sr_ = sr;
        if (!s.on)
        {
            emitDue(n);           // what the effects still had scheduled (note-offs) goes out first
            for (int i = 0; i < numIn; ++i) put(in[i]);
            now_ += n;
            return numOut_;
        }
        s_ = &s;
        // the arpeggiator's clock: song position while playing, its own otherwise
        const double qn0 = tr.playing && tr.ppqValid ? tr.ppqPos : freeQn_;
        const double qnPerSample = 1.0 / spq_;
        freeQn_ = qn0 + n * qnPerSample;
        int nextIn = 0;
        if (arpOn)
        {
            const double L = kFxDivQn[std::clamp(s.arpRate, 0, kFxDivCount - 1)];
            double b = std::ceil(qn0 / L - 1e-9) * L;
            for (; b < qn0 + n * qnPerSample; b += L)
            {
                const int off = std::clamp((int)std::lround((b - qn0) * spq_), 0, n - 1);
                while (nextIn < numIn && in[nextIn].sampleOffset <= off) handle(in[nextIn++]);   // notes on the beat first
                arpStep(now_ + off, L * spq_);
            }
        }
        while (nextIn < numIn) handle(in[nextIn++]);
        emitDue(n);
        now_ += n;
        return numOut_;
    }

private:
    struct Entry                 // what one incoming key turned into
    {
        uint8_t kind = 0;        // 0 none, 1 notes (offs follow the key's note-off), 2 self-timed (dropped/ratchet), 3 arp
        uint8_t num = 0;
        uint8_t notes[8] = {};
        int64_t delay[8] = {};   // humanize + strum, per note
    };
    struct Pending { int64_t t; mpc::MidiEvent e; };
    struct Held { uint8_t note, vel, ch; uint16_t key; uint32_t order; };

    static constexpr int kQueue = 4096;

    uint32_t rnd() { rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5; return rng_; }
    float rand01() { return (float)(rnd() >> 8) * (1.0f / 16777216.0f); }

    void put(const mpc::MidiEvent& e) { if (numOut_ < maxOut_) out_[numOut_++] = e; }

    // Note-off for everything still sounding, at block offset `off`; drop what was scheduled.
    void flushAt(int off)
    {
        for (int ch = 0; ch < 16; ++ch)
            for (int k = 0; k < 128; ++k)
                if (count_[ch][k]) { put(mpc::MidiEvent::noteOff(ch, k, off)); count_[ch][k] = 0; }
        numQ_ = 0; numHeld_ = 0; arpIdx_ = 0;
        for (auto& c : map_) for (auto& m : c) m = Entry{};
    }

    void schedule(int64_t t, const mpc::MidiEvent& e)
    {
        const bool on = e.isNoteOn();
        if (numQ_ < kQueue - (on ? 256 : 0)) { q_[numQ_++] = Pending{t, e}; return; }
        if (on) return;   // too busy: new notes are dropped (their note-offs then end nothing)
        // No room for a note-off (a huge burst of echoes): if its note is still waiting, cancel that note instead;
        // if it is already playing, end it now. Either way nothing is left hanging.
        for (int i = numQ_ - 1; i >= 0; --i)
            if (q_[i].e.isNoteOn() && q_[i].e.channel() == e.channel() && q_[i].e.note() == e.note())
            {
                for (int j = i; j + 1 < numQ_; ++j) q_[j] = q_[j + 1];
                --numQ_;
                return;
            }
        uint8_t& c = count_[e.channel()][e.note() & 127];
        if (c == 0 || --c > 0) return;
        mpc::MidiEvent off = e;
        off.sampleOffset = 0;
        put(off);
    }

    // A note-on or note-off leaving the chain at time t: here, and again for each Delay repeat.
    void emit(int64_t t, int ch, int note, int vel, bool on)
    {
        if (note < 0 || note > 127) return;
        schedule(t, on ? mpc::MidiEvent::noteOn(ch, note, std::clamp(vel, 1, 127)) : mpc::MidiEvent::noteOff(ch, note));
        const FxSettings& s = *s_;
        if (s.delay <= 0) return;
        const double dt = kFxDivQn[std::clamp(s.delay - 1, 0, kFxDivCount - 1)] * spq_;
        const int step = kFxDlyPitchSemis[std::clamp(s.dlyPitch, 0, kFxDlyPitchCount - 1)];
        float v = (float)vel;
        for (int k = 1; k <= std::clamp(s.dlyRepeats, 1, 8); ++k)
        {
            v *= 1.0f - s.dlyDecay;
            const int p = note + k * step;
            if (p < 0 || p > 127) break;
            const int64_t tk = t + (int64_t)std::llround(k * dt);
            schedule(tk, on ? mpc::MidiEvent::noteOn(ch, p, std::clamp((int)std::lround(v), 1, 127)) : mpc::MidiEvent::noteOff(ch, p));
        }
    }

    // Everything scheduled before the block's end, in time order (note-offs first at the same time).
    void emitDue(int n)
    {
        const int64_t end = now_ + n;
        int* due = due_; int nd = 0;
        for (int i = 0; i < numQ_; ++i) if (q_[i].t < end) due[nd++] = i;
        if (!nd) return;
        std::sort(due, due + nd, [&](int a, int b) {
            if (q_[a].t != q_[b].t) return q_[a].t < q_[b].t;
            const bool oa = q_[a].e.isNoteOn(), ob = q_[b].e.isNoteOn();
            return oa != ob ? !oa : a < b;
        });
        for (int j = 0; j < nd; ++j)
        {
            mpc::MidiEvent e = q_[due[j]].e;
            e.sampleOffset = (int)std::clamp<int64_t>(q_[due[j]].t - now_, 0, n - 1);
            const int ch = e.channel(), k = e.note() & 127;
            if (e.isNoteOn())
            {
                // the key is still sounding (an echo or a chord met it): end it and start again, so the synth always
                // gets on, off, on, off for a key; the last of the overlapping note-offs ends it
                if (count_[ch][k]) put(mpc::MidiEvent::noteOff(ch, k, e.sampleOffset));
                if (count_[ch][k] < 255) ++count_[ch][k];
                put(e);
            }
            else if (e.isNoteOff()) { if (count_[ch][k] == 0 || --count_[ch][k] > 0) continue; put(e); }   // only the last one ends it
            else put(e);
        }
        int keep = 0;   // the rest stay, in order
        for (int i = 0; i < numQ_; ++i) if (q_[i].t >= end) q_[keep++] = q_[i];
        numQ_ = keep;
    }

    int quantize(int note) const
    {
        const FxSettings& s = *s_;
        if (s.scale <= 0) return note;
        const uint16_t mask = kFxScaleMask[std::clamp(s.scale, 0, kFxScaleCount - 1)];
        for (int d = 0; d < 12; ++d)   // nearest scale note, down first on a tie
        {
            const int lo = note - d, hi = note + d;
            if (lo >= 0 && (mask >> (((lo - s.root) % 12 + 12) % 12) & 1)) return lo;
            if (hi <= 127 && (mask >> (((hi - s.root) % 12 + 12) % 12) & 1)) return hi;
        }
        return note;
    }

    // The k-th scale note above `note` (k scale steps), for the In Scale chords.
    int scaleStep(int note, int k) const
    {
        const FxSettings& s = *s_;
        const uint16_t mask = kFxScaleMask[s.scale > 0 ? std::clamp(s.scale, 0, kFxScaleCount - 1) : 1];   // Major if Scale is Off
        const int root = s.scale > 0 ? s.root : 0;
        int p = note;
        while (k > 0 && p < 140) { ++p; if (mask >> (((p - root) % 12 + 12) % 12) & 1) --k; }
        return p;
    }

    int chordNotes(int note, int* out) const
    {
        const FxSettings& s = *s_;
        static const int shapes[12][4] = {
            {0}, {0, 12}, {0, 7}, {0, 4, 7}, {0, 3, 7}, {0, 2, 7}, {0, 5, 7}, {0, 4, 7, 11}, {0, 3, 7, 10}, {0, 4, 7, 10}, {0, 3, 6}, {0, 4, 8}};
        static const int sizes[12] = {1, 2, 2, 3, 3, 3, 3, 4, 4, 4, 3, 3};
        int num = 0;
        const int c = std::clamp(s.chord, 0, kFxChordCount - 1);
        if (c >= 12)   // In Scale (7): stack thirds of the scale on the (quantized) note
        {
            const int base = quantize(note);
            out[num++] = base;
            out[num++] = scaleStep(base, 2);
            out[num++] = scaleStep(base, 4);
            if (c == 13) out[num++] = scaleStep(base, 6);
        }
        else
            for (int i = 0; i < sizes[c]; ++i) out[num++] = note + shapes[c][i];
        if (num >= 3)
            switch (s.voicing)
            {
                case 1: out[0] += 12; break;                                   // first inversion
                case 2: out[0] += 12; out[1] += 12; break;                     // second inversion
                case 3: out[1] += 12; if (num > 3) out[3] += 12; break;        // open: spread the middle up
                default: break;
            }
        if (s.voicing == 4 && num < 7) out[num++] = note - 12;                 // bass octave
        std::sort(out, out + num);
        return num;
    }

    int64_t humanDelay()
    {
        const FxSettings& s = *s_;
        return s.humMs > 0.0f ? (int64_t)(rand01() * s.humMs * 0.001 * sr_) : 0;
    }
    int humanVel(int v)
    {
        const FxSettings& s = *s_;
        if (s.humVel <= 0.0f) return v;
        return std::clamp((int)std::lround(v * (1.0f + (rand01() * 2.0f - 1.0f) * s.humVel)), 1, 127);
    }
    int octaveJump()
    {
        const FxSettings& s = *s_;
        if (s.octChance <= 0.0f || rand01() >= s.octChance) return 0;
        switch (s.octRange)
        {
            case 0: return 12;
            case 1: return -12;
            case 2: return (rnd() & 1) ? 12 : -12;
            default: { const int r = (int)(rnd() % 4); return r == 0 ? -24 : r == 1 ? -12 : r == 2 ? 12 : 24; }
        }
    }

    // One note after Chord/Octave/Scale, at time t: ratchet it, or play it until its key lets go.
    void playNote(int64_t t, int ch, int note, int vel, Entry& e, int64_t extraDelay)
    {
        const FxSettings& s = *s_;
        const int64_t d = humanDelay() + extraDelay;
        vel = humanVel(vel);
        if (s.ratChance > 0.0f && rand01() < s.ratChance)
        {
            const int count = kFxRatCounts[std::clamp(s.ratCount, 0, kFxRatCountCount - 1)];
            const double iv = kFxRatRateQn[std::clamp(s.ratRate, 0, kFxRatRateCount - 1)] * spq_;
            for (int i = 0; i < count; ++i)
            {
                const int64_t ti = t + d + (int64_t)std::llround(i * iv);
                const float fade = count > 1 ? s.ratFade * (float)i / (float)(count - 1) : 0.0f;
                emit(ti, ch, note, (int)std::lround(vel * (1.0f - fade)), true);
                emit(ti + std::max<int64_t>(1, (int64_t)(iv * 0.5)), ch, note, 0, false);
            }
            return;   // self-timed: the key's note-off has nothing to end
        }
        emit(t + d, ch, note, vel, true);
        if (e.num < 8) { e.notes[e.num] = (uint8_t)note; e.delay[e.num] = d; ++e.num; }
    }

    void handle(const mpc::MidiEvent& ev)
    {
        const FxSettings& s = *s_;
        const int64_t t = now_ + ev.sampleOffset;
        if (!ev.isNoteOn() && !ev.isNoteOff()) { schedule(t, ev); return; }   // controllers, bends: as they are
        const int ch = ev.channel(), key = ev.note() & 127;
        Entry& e = map_[ch][key];
        if (ev.isNoteOff() || e.kind) release(t, ch, key, e);   // a key played again ends its last notes first
        if (ev.isNoteOff()) return;
        e = Entry{};
        if (s.keep < 1.0f && rand01() >= s.keep) { e.kind = 2; return; }   // Chance: dropped
        int notes[8];
        int num = chordNotes(key, notes);
        const int jump = octaveJump();
        int uniq[8], nu = 0;
        for (int i = 0; i < num; ++i)
        {
            const int p = quantize(notes[i] + jump);
            if (p < 0 || p > 127) continue;
            bool dup = false;
            for (int j = 0; j < nu; ++j) dup = dup || uniq[j] == p;
            if (!dup) uniq[nu++] = p;
        }
        if (s.arp > 0)
        {
            e.kind = 3;
            for (int i = 0; i < nu && numHeld_ < 32; ++i)
                held_[numHeld_++] = Held{(uint8_t)uniq[i], (uint8_t)ev.velocity(), (uint8_t)ch, (uint16_t)(ch * 128 + key), order_++};
            return;
        }
        e.kind = 1;
        const int64_t strum = (int64_t)(s.strumMs * 0.001 * sr_);
        bool anyRatchet = false;
        for (int i = 0; i < nu; ++i)
        {
            const uint8_t before = e.num;
            playNote(t, ch, uniq[i], ev.velocity(), e, strum * i);
            anyRatchet = anyRatchet || e.num == before;
        }
        if (anyRatchet && e.num == 0) e.kind = 2;
    }

    void release(int64_t t, int ch, int key, Entry& e)
    {
        if (e.kind == 1)
            for (int i = 0; i < e.num; ++i) emit(t + e.delay[i], ch, e.notes[i], 0, false);
        else if (e.kind == 3)
        {
            int keep = 0;
            for (int i = 0; i < numHeld_; ++i) if (held_[i].key != (uint16_t)(ch * 128 + key)) held_[keep++] = held_[i];
            numHeld_ = keep;
            if (!numHeld_) arpIdx_ = 0;
        }
        e = Entry{};
    }

    // One arpeggiator step at time t (a beat of Arp Rate, L samples long).
    void arpStep(int64_t t, double L)
    {
        const FxSettings& s = *s_;
        if (numHeld_ <= 0) { arpIdx_ = 0; return; }
        Held sorted[32];
        std::copy(held_, held_ + numHeld_, sorted);
        const int mode = std::clamp(s.arp, 1, kFxArpCount - 1);
        if (mode == 5) std::sort(sorted, sorted + numHeld_, [](const Held& a, const Held& b) { return a.order < b.order; });
        else std::sort(sorted, sorted + numHeld_, [](const Held& a, const Held& b) { return a.note < b.note; });
        const int oct = std::clamp(s.arpOct, 1, 4);
        const int len = numHeld_ * oct;
        int pos;
        switch (mode)
        {
            case 2: pos = len - 1 - arpIdx_ % len; break;                                        // down
            case 3: { const int cyc = len > 1 ? 2 * len - 2 : 1; const int k = arpIdx_ % cyc; pos = k < len ? k : cyc - k; break; }   // up/down
            case 4: pos = (int)(rnd() % (uint32_t)len); break;                                    // random
            default: pos = arpIdx_ % len; break;                                                  // up, as played
        }
        ++arpIdx_;
        const Held& h = sorted[pos % numHeld_];
        const int note = h.note + 12 * (pos / numHeld_) + octaveJump();
        const int64_t d = humanDelay();
        const int vel = humanVel(h.vel);
        const int64_t gate = std::max<int64_t>((int64_t)(0.002 * sr_), (int64_t)(L * std::clamp(s.arpGate, 0.1f, 1.0f) * 0.98));
        if (s.ratChance > 0.0f && rand01() < s.ratChance)
        {
            const int count = kFxRatCounts[std::clamp(s.ratCount, 0, kFxRatCountCount - 1)];
            const double iv = kFxRatRateQn[std::clamp(s.ratRate, 0, kFxRatRateCount - 1)] * spq_;
            for (int i = 0; i < count && i * iv < L; ++i)
            {
                const float fade = count > 1 ? s.ratFade * (float)i / (float)(count - 1) : 0.0f;
                const int64_t ti = t + d + (int64_t)std::llround(i * iv);
                emit(ti, h.ch, note, (int)std::lround(vel * (1.0f - fade)), true);
                emit(ti + std::max<int64_t>(1, (int64_t)(iv * 0.5)), h.ch, note, 0, false);
            }
            return;
        }
        emit(t + d, h.ch, note, vel, true);
        emit(t + d + gate, h.ch, note, 0, false);
    }

    const FxSettings* s_ = nullptr;
    mpc::MidiEvent* out_ = nullptr;
    int numOut_ = 0, maxOut_ = 0;
    int64_t now_ = 0;
    double spq_ = 22050.0, sr_ = 44100.0, freeQn_ = 0.0;
    bool lastOn_ = true, lastArp_ = false;
    uint32_t rng_ = 0x9E3779B9u;
    Pending q_[kQueue];
    int due_[kQueue];
    int numQ_ = 0;
    uint8_t count_[16][128] = {};
    Entry map_[16][128];
    Held held_[32];
    int numHeld_ = 0, arpIdx_ = 0;
    uint32_t order_ = 0;
};

}   // namespace lanes
