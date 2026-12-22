// Unit test for Coupler's MIDI effects (src/midi_fx.h): every effect on a known input, at 120 bpm, 44.1 kHz.
#include "../src/midi_fx.h"
#include <cstdio>
#include <map>
#include <vector>

static int gFails = 0;
#define CHECK(cond, ...) do { if (cond) std::printf("PASS  "); else { std::printf("FAIL  "); ++gFails; } std::printf(__VA_ARGS__); std::printf("\n"); } while (0)

struct Ev { long long t; bool on; int note, vel; };
struct In { long long t; bool on; int note, vel; };

// Run `in` (absolute sample times) through a fresh MidiFx for `total` samples in blocks of 128, song playing from 0.
static std::vector<Ev> run(const lanes::FxSettings& s, std::vector<In> in, long long total, lanes::MidiFx* keep = nullptr)
{
    static lanes::MidiFx fresh;
    lanes::MidiFx& fx = keep ? *keep : fresh;
    if (!keep) fx.reset();
    std::vector<Ev> out;
    mpc::MidiEvent ib[64], ob[1024];
    size_t next = 0;
    for (long long b = 0; b < total; b += 128)
    {
        int ni = 0;
        while (next < in.size() && in[next].t < b + 128)
        {
            const In& e = in[next++];
            ib[ni++] = e.on ? mpc::MidiEvent::noteOn(0, e.note, e.vel, (int)(e.t - b)) : mpc::MidiEvent::noteOff(0, e.note, (int)(e.t - b));
        }
        mpc::Transport tr; tr.valid = tr.playing = tr.tempoValid = tr.ppqValid = true; tr.bpm = 120.0; tr.ppqPos = b / 22050.0;
        const int no = fx.process(ib, ni, 128, 44100.0, tr, s, ob, 1024);
        for (int i = 0; i < no; ++i) out.push_back({b + ob[i].sampleOffset, ob[i].isNoteOn(), ob[i].note(), ob[i].velocity()});
    }
    return out;
}
static int ons(const std::vector<Ev>& v) { int n = 0; for (auto& e : v) n += e.on; return n; }
// every pitch ends released, and never released more often than it was played
static bool balanced(const std::vector<Ev>& v)
{
    std::map<int, int> c;
    for (auto& e : v) { c[e.note] += e.on ? 1 : -1; if (c[e.note] < 0) return false; }
    for (auto& kv : c) if (kv.second != 0) return false;
    return true;
}
static std::vector<int> onNotes(const std::vector<Ev>& v) { std::vector<int> r; for (auto& e : v) if (e.on) r.push_back(e.note); return r; }

int main()
{
    const std::vector<In> one = {{1000, true, 60, 100}, {6000, false, 60, 0}};
    {
        auto o = run(lanes::FxSettings{}, one, 20000);
        CHECK(o.size() == 2 && o[0].on && o[0].t == 1000 && o[0].note == 60 && o[0].vel == 100 && !o[1].on && o[1].t == 6000,
              "defaults change nothing (note at 1000, off at 6000)");
    }
    {
        lanes::FxSettings s; s.keep = 0.0f;
        CHECK(ons(run(s, one, 20000)) == 0, "Chance 0 %% drops the note");
        s.keep = 0.5f;
        std::vector<In> many;
        for (int i = 0; i < 1000; ++i) { many.push_back({i * 1000LL, true, 60, 100}); many.push_back({i * 1000LL + 500, false, 60, 0}); }
        auto o = run(s, many, 1000 * 1000 + 1000);
        std::printf("INFO  Chance 50 %%: %d of 1000 kept\n", ons(o));
        CHECK(ons(o) > 400 && ons(o) < 600 && balanced(o), "Chance 50 %% keeps about half, every kept note ends");
    }
    {
        lanes::FxSettings s; s.chord = 3;
        auto o = run(s, one, 20000);
        CHECK(onNotes(o) == std::vector<int>({60, 64, 67}) && balanced(o) && o.back().t == 6000, "Chord Major: C E G, all end with the key");
        s.voicing = 1;
        CHECK(onNotes(run(s, one, 20000)) == std::vector<int>({64, 67, 72}), "Voicing Inv 1: E G C");
        s.voicing = 0; s.strumMs = 10.0f;
        auto st = run(s, one, 20000);
        CHECK(st.size() == 6 && st[1].t - st[0].t == 441 && st[2].t - st[1].t == 441 && balanced(st), "Strum 10 ms spaces the chord notes 441 samples");
    }
    {
        lanes::FxSettings s; s.scale = 1;   // C major
        auto o = run(s, {{1000, true, 61, 100}, {6000, false, 61, 0}}, 20000);
        CHECK(onNotes(o) == std::vector<int>({60}) && balanced(o), "Scale C Major moves C# to C, and its note-off follows");
        s.root = 2; s.scale = 2;            // D minor: D E F G A Bb C
        CHECK(onNotes(run(s, {{1000, true, 66, 100}, {6000, false, 66, 0}}, 20000)) == std::vector<int>({65}), "Scale D Minor moves F# to F");
        s.root = 0; s.scale = 1; s.chord = 12;
        CHECK(onNotes(run(s, {{1000, true, 62, 100}, {6000, false, 62, 0}}, 20000)) == std::vector<int>({62, 65, 69}), "In Scale chord on D in C Major: D F A");
    }
    {
        lanes::FxSettings s; s.octChance = 1.0f; s.octRange = 0;
        auto o = run(s, one, 20000);
        CHECK(onNotes(o) == std::vector<int>({72}) && balanced(o), "Octave 100 %% +1 plays C5 for C4 and ends it");
    }
    {
        lanes::FxSettings s; s.ratChance = 1.0f; s.ratCount = 2; s.ratRate = 1; s.ratFade = 0.5f;   // 4 x 1/32, fade 50 %
        auto o = run(s, one, 30000);
        std::vector<long long> t; std::vector<int> v;
        for (auto& e : o) if (e.on) { t.push_back(e.t); v.push_back(e.vel); }
        CHECK(t.size() == 4 && t[1] - t[0] == 2756 && t[3] - t[0] == 8269 && v[0] == 100 && v[3] == 50 && balanced(o),
              "Ratchet: 4 hits of 1/32 (2756 samples apart), fading 100 -> 50, all ended");
    }
    {
        lanes::FxSettings s; s.delay = 5; s.dlyRepeats = 3; s.dlyDecay = 0.5f;   // 1/8 = 11025 samples
        auto o = run(s, one, 60000);
        std::vector<long long> t; std::vector<int> v;
        for (auto& e : o) if (e.on) { t.push_back(e.t); v.push_back(e.vel); }
        CHECK(t.size() == 4 && t[1] - t[0] == 11025 && t[3] - t[0] == 33075 && v[1] == 50 && v[2] == 25 && v[3] == 13 && balanced(o),
              "Delay 1/8 x3, decay 50 %%: echoes at +11025 samples, velocity 100 50 25 13");
        s.dlyPitch = 1;
        CHECK(onNotes(run(s, one, 60000)) == std::vector<int>({60, 72, 84, 96}), "Delay Pitch +12 climbs an octave per echo");
    }
    {
        lanes::FxSettings s; s.humMs = 10.0f; s.humVel = 0.2f;
        bool ok = true;
        std::vector<In> many;
        for (int i = 0; i < 200; ++i) { many.push_back({i * 2000LL, true, 60, 100}); many.push_back({i * 2000LL + 1000, false, 60, 0}); }
        auto o = run(s, many, 200 * 2000 + 2000);
        int moved = 0;
        for (size_t i = 0; i + 1 < o.size(); i += 2)
        {
            const long long base = (long long)(i / 2) * 2000, d = o[i].t - base;
            ok = ok && o[i].on && !o[i + 1].on && d >= 0 && d <= 441 && o[i + 1].t - o[i].t == 1000 && o[i].vel >= 80 && o[i].vel <= 120;
            moved += d > 0;
        }
        CHECK(ok && moved > 150 && balanced(o), "Humanize 10 ms / 20 %%: late by 0..441 samples, lengths kept, velocity 80..120");
    }
    {
        lanes::FxSettings s; s.arp = 1; s.arpRate = 2; s.chord = 3;   // Up, 1/16 (5512.5 samples), major chord held 1 beat
        auto o = run(s, {{0, true, 60, 100}, {22050, false, 60, 0}}, 40000);
        CHECK(onNotes(o) == std::vector<int>({60, 64, 67, 60}) && balanced(o), "Arp Up 1/16 on a held C chord: C E G C in one beat");
        s.arp = 2; s.arpOct = 2;
        CHECK(onNotes(run(s, {{0, true, 60, 100}, {22050, false, 60, 0}}, 40000)) == std::vector<int>({79, 76, 72, 67}), "Arp Down over 2 octaves starts at the top");
        s.arp = 3; s.arpOct = 1;
        CHECK(onNotes(run(s, {{0, true, 60, 100}, {44100, false, 60, 0}}, 60000)) == std::vector<int>({60, 64, 67, 64, 60, 64, 67, 64}), "Arp Up/Down: C E G E C E G E");
    }
    {
        lanes::MidiFx fx; fx.reset();
        lanes::FxSettings s; s.chord = 3;
        auto a = run(s, {{1000, true, 60, 100}}, 5000, &fx);
        s.on = false;
        auto b = run(s, {}, 1000, &fx);
        std::vector<Ev> all = a; all.insert(all.end(), b.begin(), b.end());
        CHECK(ons(a) == 3 && b.size() == 3 && balanced(all), "turning FX off lets go of the notes the effects held");
    }
    {
        lanes::FxSettings s; s.delay = 3; s.dlyRepeats = 8; s.dlyDecay = 0.0f; s.chord = 9; s.ratChance = 1.0f; s.ratCount = 4;
        std::vector<In> burst;
        for (int i = 0; i < 64; ++i) { burst.push_back({i * 100LL, true, 40 + i % 40, 100}); burst.push_back({i * 100LL + 50, false, 40 + i % 40, 0}); }
        auto o = run(s, burst, 400000);
        std::printf("INFO  stress: %d notes out, %zu events\n", ons(o), o.size());
        { std::map<int,int> c; for (auto& e : o) { c[e.note] += e.on ? 1 : -1; if (c[e.note] < 0) { std::printf("NEG %d at %lld\n", e.note, e.t); break; } } for (auto& kv : c) if (kv.second) std::printf("HANG %d %d\n", kv.first, kv.second); }
        CHECK(balanced(o), "a dense burst with chords, ratchets and 8 echoes leaves nothing hanging");
    }
    std::printf(gFails ? "\nFAILED (%d failures)\n" : "\nALL PASSED (%d failures)\n", gFails);
    return gFails ? 1 : 0;
}
