// coupler_test.cpp - end-to-end test for Coupler on a computer.
//
// Loads Coupler from a fake "VST2 Plugins" folder that also holds Pulse Seq (a MIDI-out sequencer), Simple Synth and,
// with ALSA headers, Port Seq (a sequencer on its own ALSA port), and checks the chain, the proxies, favorites and the
// skin they build, project save/restore, the pads routing and plugin swaps under audio.
//
// Build: c++ -std=c++17 -O1 -I<sdk>/framework coupler_test.cpp -ldl -lpthread -o coupler_test
// Run:   ./coupler_test "<drive>/VST2 Plugins/deltaphoenix78 - VST - Coupler/VST/native/coupler.so"
#include "mpc_vst2_abi.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <thread>
#include <vector>

static VstTimeInfo gTime;
static int gFails = 0;
#define CHECK(cond, ...) do { if (cond) { std::printf("PASS  "); } else { std::printf("FAIL  "); ++gFails; } std::printf(__VA_ARGS__); std::printf("\n"); } while (0)

static std::atomic<float> gNotified[4096];   // the last value Coupler reported per parameter (audioMasterAutomate)
static VstIntPtr host(AEffect*, VstInt32 op, VstInt32 index, VstIntPtr, void* ptr, float opt)
{
    switch (op)
    {
        case audioMasterAutomate: if (index >= 0 && index < 4096) gNotified[index].store(opt); return 0;
        case audioMasterVersion: return 2400;
        case audioMasterGetTime: return (VstIntPtr)&gTime;
        case audioMasterGetSampleRate: return 44100;
        case audioMasterGetBlockSize: return 128;
        case audioMasterGetVendorString: if (ptr) std::strcpy((char*)ptr, "MPC 3"); return 1;
        case audioMasterGetProductString: if (ptr) std::strcpy((char*)ptr, "MPC 3"); return 1;
        case audioMasterCanDo: return 1;
        default: return 0;
    }
}

struct Rack
{
    AEffect* fx = nullptr;
    int numParams = 0;
    std::vector<std::string> names;

    explicit Rack(void* lib)
    {
        auto mainProc = (AEffect* (*)(audioMasterCallback))dlsym(lib, "VSTPluginMain");
        fx = mainProc(host);
        fx->dispatcher(fx, effSetSampleRate, 0, 0, nullptr, 44100.0f);
        fx->dispatcher(fx, effSetBlockSize, 0, 128, nullptr, 0.0f);
        fx->dispatcher(fx, effOpen, 0, 0, nullptr, 0.0f);
        fx->setParameter(fx, 3861, 1.0f);   // Seq List: All Plugins (the tests pick Pulse Seq; one test checks the list)
        fx->dispatcher(fx, effMainsChanged, 0, 1, nullptr, 0.0f);
        fx->dispatcher(fx, effStartProcess, 0, 0, nullptr, 0.0f);
        numParams = fx->numParams;
        names.resize((size_t)numParams);
        refreshNames();
    }
    ~Rack()
    {
        fx->dispatcher(fx, effStopProcess, 0, 0, nullptr, 0.0f);
        fx->dispatcher(fx, effMainsChanged, 0, 0, nullptr, 0.0f);
        fx->dispatcher(fx, effClose, 0, 0, nullptr, 0.0f);
    }
    void refreshNames()
    {
        for (int i = 0; i < numParams; ++i)
        {
            char b[256] = {0};
            fx->dispatcher(fx, effGetParamName, i, 0, b, 0.0f);
            names[(size_t)i] = b;
        }
    }
    int index(const char* name) const
    {
        for (int i = 0; i < numParams; ++i) if (names[(size_t)i] == name) return i;
        std::printf("no parameter %s\n", name);
        return -1;
    }
    std::string display(int i)
    {
        char b[256] = {0};
        fx->dispatcher(fx, effGetParamDisplay, i, 0, b, 0.0f);
        return b;
    }
    // Pick a choice by its display text by scanning steps.
    bool choose(const char* name, const char* text, int steps)
    {
        const int i = index(name);
        for (int k = 0; k <= steps; ++k)
        {
            fx->setParameter(fx, i, (float)k / (float)steps);
            if (display(i) == text) return true;
        }
        return false;
    }
    double render(double seconds, bool realtime = false, bool pads = false)
    {
        std::vector<float> l(128), r(128);
        float* outs[2] = {l.data(), r.data()};
        alignas(VstEvents) char evStorage[sizeof(VstEvents) + 8 * sizeof(VstEvent*)];
        VstEvents* evs = (VstEvents*)evStorage;
        VstMidiEvent note;
        std::memset(&note, 0, sizeof note);
        note.type = kVstMidiType; note.byteSize = sizeof note;
        double sum = 0.0; long count = 0;
        const int blocks = (int)(seconds * 44100.0 / 128.0);
        for (int b = 0; b < blocks; ++b)
        {
            evs->numEvents = 0;
            if (pads && b % 100 == 0) { note.midiData[0] = (char)0x90; note.midiData[1] = 60; note.midiData[2] = 100; evs->events[0] = (VstEvent*)&note; evs->numEvents = 1; }
            if (pads && b % 100 == 60) { note.midiData[0] = (char)0x80; note.midiData[1] = 60; note.midiData[2] = 0; evs->events[0] = (VstEvent*)&note; evs->numEvents = 1; }
            fx->dispatcher(fx, effProcessEvents, 0, 0, evs, 0.0f);
            fx->processReplacing(fx, nullptr, outs, 128);
            gTime.samplePos += 128; gTime.ppqPos += 128.0 / 44100.0 * 2.0;
            for (int i = 0; i < 128; ++i) { sum += l[i] * l[i] + r[i] * r[i]; count += 2; }
            if (realtime) std::this_thread::sleep_for(std::chrono::microseconds(2900));
        }
        return std::sqrt(sum / (double)count);
    }
};

static void settle() { std::this_thread::sleep_for(std::chrono::milliseconds(2300)); }   // the picker waits 2 s before loading


static std::string readFile(const std::string& p) { std::string s; FILE* f = std::fopen(p.c_str(), "rb"); if (!f) return s; char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) s.append(b, n); std::fclose(f); return s; }

constexpr int kSeqPlugin = 1, kSeqFav = 4, kSeqPanel = 5, kSndPlugin = 6, kSndFav = 9, kSndPanel = 10, kPads = 11, kProxy = 12;
constexpr int kQl = kProxy + 2048 + 2;   // Q-Link parameters: 128 per slot, 16 per page
constexpr int kClip = kQl + 256;         // Clip Mode: Live 0, Record 0.5, Play 1
constexpr int kSeqFavOnly = kClip + 1, kSndFavOnly = kClip + 2, kSendSeq = kClip + 3, kSeqOutStatus = kClip + 4;
constexpr bool kSeqFilterTest = true;    // 2.6: the Sequencers list is back (decided once at insert)
constexpr int kSeqLock = kClip + 5 + 1536, kSndLock = kSeqLock + 1, kSeqList = kSeqLock + 2, kSndList = kSeqLock + 3;   // 2.5, 2.6.1
constexpr int kFxOn = kSeqLock + 4, kFxChance = kFxOn + 1;   // 2.7

// "Q-Link <q>" of the Screen Mode map entry for Tab/SubTab in a Q-Links.json text, or -1.
static int qlinkOf(const std::string& text, int tab, int sub, int q)
{
    std::string j;
    for (char c : text) if (c != ' ' && c != '\n' && c != '\r' && c != '\t') j.push_back(c);
    const std::string head = "\"Tab\":" + std::to_string(tab) + ",";
    for (size_t p = j.find(head); p != std::string::npos; p = j.find(head, p + 1))
    {
        const size_t sp = j.find("\"SubTab\":", p);
        if (sp == std::string::npos || std::atoi(j.c_str() + sp + 9) != sub) continue;
        const std::string key = "\"Q-Link" + std::to_string(q) + "\":";
        const size_t kp = j.find(key, sp);
        return kp == std::string::npos ? -1 : std::atoi(j.c_str() + kp + key.size());
    }
    return -1;
}

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("usage: coupler_test <coupler.so>\n"); return 1; }
    const std::string so = argv[1];
    const std::string folder = so.substr(0, so.rfind("/VST/"));
    const bool restart = argc > 2 && std::string(argv[2]) == "--restart";   // a new MPC run after the first test
    const std::string favFile = folder.substr(0, folder.rfind('/')) + "/Coupler favorites.txt";   // beside the plugin folder
    if (!restart) { std::remove(favFile.c_str()); std::remove((folder + "/favorites.txt").c_str()); }
    std::memset(&gTime, 0, sizeof(gTime));
    gTime.sampleRate = 44100; gTime.tempo = 120; gTime.timeSigNumerator = 4; gTime.timeSigDenominator = 4;
    gTime.flags = kVstTransportPlaying | kVstTempoValid | kVstPpqPosValid | kVstTimeSigValid;
    void* lib = dlopen(so.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!lib) { std::printf("cannot load: %s\n", dlerror()); return 1; }

    if (restart)
    {
        // 10. after a restart the favorite shows its own panel, and the Q-Links drive it (and the knob pages)
        Rack rack(lib);
        CHECK(rack.choose("Sequencer", "Pulse Seq", 64) && rack.choose("Sound Source", "Simple Synth", 64), "load Pulse Seq and Simple Synth");
        settle(); settle();
        rack.render(0.05);
        std::printf("INFO  Sound Panel says: %s\n", rack.display(kSndPanel).c_str());
        CHECK(rack.display(kSndPanel) == "Own panel", "the favorite's own panel shows after the restart");
        const std::string q = readFile(folder + "/Plugin Skins/Q-Links.json");
        const std::string tui = readFile(folder + "/Plugin Skins/TUI.json");
        const int sndQ13 = qlinkOf(q, 3, 1, 13), seqQ13 = qlinkOf(q, 2, 1, 13);
        std::printf("INFO  Q-Link 13 on SOUND 1 -> parameter %d, on SEQ 1 -> %d\n", sndQ13, seqQ13);
        CHECK(sndQ13 == kQl + 128 + 12 && seqQ13 == kQl + 12, "each page's Q-Links drive that page's Q-Link parameters");
        CHECK(tui.find("\"Parameter " + std::to_string(sndQ13) + "\"") != std::string::npos,
              "the favorite panel's control on that Q-Link is bound to it (so the MPC highlights it)");
        CHECK(tui.find("\"SEQ 8\"") != std::string::npos && tui.find("\"SEQ 9\"") == std::string::npos && tui.find("\"SOUND 1\",\"fnKeyIndex\":2") != std::string::npos,
              "each slot has 8 pages on one function key");
        rack.refreshNames();
        for (int which = 0; which < 2; ++which)
        {
            const int ql = which ? sndQ13 : seqQ13;
            if (ql < 0) { CHECK(false, "no Q-Link parameter"); continue; }
            rack.fx->setParameter(rack.fx, ql, 0.0f);
            rack.render(0.05);
            const std::string a = rack.display(ql);
            rack.fx->setParameter(rack.fx, ql, 1.0f);
            rack.render(0.05);
            const std::string b = rack.display(ql);
            std::printf("INFO  %s Q-Link 13 '%s': %s -> %s\n", which ? "SOUND 1 (own panel)" : "SEQ 1 (knobs)", rack.names[(size_t)ql].c_str(), a.c_str(), b.c_str());
            CHECK(!rack.names[(size_t)ql].empty() && a != b, "turning Q-Link 13 on %s changes the hosted plugin's control", which ? "the favorite's panel" : "a knob page");
        }
        std::printf("\n%s (%d failure%s)\n", gFails ? "FAILED" : "ALL PASSED", gFails, gFails == 1 ? "" : "s");
        return gFails ? 1 : 0;
    }

    std::vector<uint8_t> saved;
    bool hasPortSeq = false;
    {
        Rack rack(lib);
        CHECK(rack.numParams == 12 + 2048 + 2 + 256 + 1 + 4 + 1536 + 4 + 24, "parameter count %d", rack.numParams);
        // 2.5: the Sequencer picker lists only plugins that can send MIDI by default; the tests below use them all
        {
            rack.fx->setParameter(rack.fx, kSeqList, 0.0f);   // Sequencers (the default)
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            std::vector<std::string> seqMenu;
            for (int k = 0; k <= 64; ++k)
            {
                rack.fx->setParameter(rack.fx, kSeqPlugin, k / 64.0f);
                const std::string d = rack.display(kSeqPlugin);
                if (seqMenu.empty() || seqMenu.back() != d) seqMenu.push_back(d);
            }
            std::string txt;
            for (const std::string& m : seqMenu) txt += m + " | ";
            std::printf("INFO  Sequencer menu (Seq List: Sequencers): %s\n", txt.c_str());
            const bool synths = txt.find("Simple Synth") != std::string::npos || txt.find("aardvark") != std::string::npos;
            CHECK(!kSeqFilterTest || !synths && txt.find("Port Seq") != std::string::npos && rack.display(kSeqList) == "Sequencers",
                  "Seq List 'Sequencers' lists the plugins that open an ALSA MIDI port, not the synths");
            CHECK(rack.display(kSndPlugin).rfind("None", 0) == 0, "(the Sound Source list is not filtered)");
            rack.fx->setParameter(rack.fx, kSndList, 1.0f);   // Hide Sequencers
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            std::string snd;
            for (int k = 0; k <= 64; ++k)
            {
                rack.fx->setParameter(rack.fx, kSndPlugin, k / 64.0f);
                const std::string d = rack.display(kSndPlugin);
                if (snd.find(d + " | ") == std::string::npos) snd += d + " | ";
            }
            std::printf("INFO  Sound Source menu (Hide Sequencers): %s\n", snd.c_str());
            CHECK(snd.find("Port Seq") == std::string::npos && snd.find("Simple Synth") != std::string::npos,
                  "Sound List 'Hide Sequencers' leaves out the plugins that send MIDI");
            rack.fx->setParameter(rack.fx, kSndPlugin, 0.0f);
            rack.fx->setParameter(rack.fx, kSndList, 0.0f);
            rack.fx->setParameter(rack.fx, kSeqPlugin, 0.0f);
            rack.fx->setParameter(rack.fx, kSeqList, 1.0f);
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        // 1. the plugin menu
        std::vector<std::string> menu;
        std::string all;
        for (int k = 0; k <= 64; ++k)
        {
            rack.fx->setParameter(rack.fx, kSeqPlugin, k / 64.0f);
            const std::string d = rack.display(kSeqPlugin);
            if (menu.empty() || menu.back() != d) { menu.push_back(d); all += d + " | "; }
        }
        std::printf("INFO  plugin menu: %s\n", all.c_str());
        auto has = [&](const char* n) { for (auto& m : menu) if (m == n) return true; return false; };
        hasPortSeq = has("Port Seq");
        CHECK(menu[0].rfind("None (", 0) == 0 && has("Pulse Seq") && has("Simple Synth") && !has("Coupler") && !has("Lanes"),
              "the menu lists the sequencers and synths, never Coupler or Lanes");

        {
            VstParameterProperties pp;
            std::memset(&pp, 0, sizeof pp);
            rack.fx->dispatcher(rack.fx, effGetParameterProperties, kSndPlugin, 0, &pp, 0.0f);
            std::printf("INFO  Sound Source picker steps: %d..%d (flags %d)\n", pp.minInteger, pp.maxInteger, pp.flags);
            const int n = (int)menu.size() - 1;
            CHECK((pp.flags & kVstParameterUsesIntStep) && pp.minInteger == 0 && pp.maxInteger == n * std::max(1, 32 / n),
                  "the pickers report even steps, at least about 32 (one or more Q-Link detents per plugin)");
        }
        // 2. sequencer -> sound source, no track MIDI
        CHECK(rack.choose("Sequencer", "Pulse Seq", 64), "load Pulse Seq as the sequencer");
        CHECK(rack.choose("Sound Source", "Simple Synth", 64), "load Simple Synth as the sound source");
        settle();
        rack.render(0.05);
        const double rms = rack.render(2.0);
        std::printf("INFO  output RMS sequencer -> sound source: %.4f\n", rms);
        CHECK(rms > 0.01, "the sound source plays the sequencer's notes");

        // 2a. 2.6.2: a slow drag on a stepped control of a plugin that keeps asking for display updates (Pulse Seq's
        // Root, like Sixteen04's sliders) moves it: each step goes from the control's current value, as on the MPC
        {
            const int root = kProxy + 1;
            rack.fx->setParameter(rack.fx, root, 0.2f);
            rack.render(0.5);
            const std::string start = rack.display(root);
            for (int i = 0; i < 60; ++i)
            {
                rack.fx->setParameter(rack.fx, root, rack.fx->getParameter(rack.fx, root) + 0.004f);
                rack.render(0.02);
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
            }
            rack.render(1.0);
            std::printf("INFO  slow drag on Root: %s -> %s (value %.3f)\n", start.c_str(), rack.display(root).c_str(), rack.fx->getParameter(rack.fx, root));
            CHECK(rack.fx->getParameter(rack.fx, root) > 0.35f, "a slow drag on a stepped control moves it while the plugin keeps refreshing its display");
        }
        // 2a2. 2.6.4: values the hosted plugin sets itself, one at a time and far apart (Pulse Seq lights one of 600
        // "Shown" values per Root, like Sixteen04's fader caps), are all reported to the MPC. The notify loop skipped
        // words before, so most of Sixteen04's caps froze on screen while the steps underneath changed.
        {
            const int root = kProxy + 1;
            int ok = 0, n = 0, firstBad = -1;
            for (int r = 36; r <= 84; r += 3)
            {
                for (auto& v : gNotified) v.store(-1.0f);
                rack.fx->setParameter(rack.fx, root, (float)(r - 36) / 48.0f);
                rack.render(0.3);
                const int pi = kProxy + 3 + (r - 36) * 12;
                ++n;
                if (gNotified[pi].load() == 1.0f && rack.fx->getParameter(rack.fx, pi) == 1.0f) ++ok;
                else if (firstBad < 0) firstBad = r;
            }
            std::printf("INFO  lit Shown values reported to the MPC: %d of %d (first missing at Root %d)\n", ok, n, firstBad);
            CHECK(ok == n, "every value the hosted plugin changes itself is reported to the MPC (no frozen controls)");
        }
        // 2a4. 2.7.6: the program name the MPC shows names the pairing, not "Default"
        {
            char b[256] = {0};
            rack.fx->dispatcher(rack.fx, effGetProgramName, 0, 0, b, 0.0f);
            std::printf("INFO  program name: \"%s\"\n", b);
            CHECK(std::string(b) != "Default" && std::string(b).find(" + ") != std::string::npos, "the program name names the loaded sequencer and sound source");
        }
        // 2a3. 2.7: the MIDI effects sit between the sequencer and the sound source: Chance 0 % plays nothing,
        // FX On off plays again, Chance 100 % plays again
        {
            rack.fx->setParameter(rack.fx, kFxChance, 0.0f);
            rack.render(0.3);
            const double none = rack.render(1.0);
            rack.fx->setParameter(rack.fx, kFxOn, 0.0f);
            rack.render(0.3);
            const double bypass = rack.render(1.0);
            rack.fx->setParameter(rack.fx, kFxOn, 1.0f);
            rack.fx->setParameter(rack.fx, kFxChance, 1.0f);
            rack.render(0.3);
            const double back = rack.render(1.0);
            std::printf("INFO  MIDI effects: Chance 0 %% RMS %.4f, FX On off %.4f, Chance 100 %% %.4f\n", none, bypass, back);
            CHECK(none < 0.002 && bypass > 0.01 && back > 0.01, "MIDI effects: Chance drops the sequencer's notes, FX On off bypasses them");
        }
        // 2b. Seq Lock: the picker springs back and nothing else loads
        {
            rack.fx->setParameter(rack.fx, kSeqLock, 1.0f);
            const bool moved = rack.choose("Sequencer", "Simple Synth", 64);
            settle();
            rack.render(0.05);
            std::printf("INFO  locked Sequencer after turning to Simple Synth: %s\n", rack.display(kSeqPlugin).c_str());
            CHECK(moved && rack.display(kSeqPlugin) == "Pulse Seq" && rack.render(1.0) > 0.01, "Seq Lock keeps the sequencer loaded and the picker on it");
            rack.fx->setParameter(rack.fx, kSeqLock, 0.0f);
        }
        // 2c. Seq Mute pauses the sequencer's notes (2.5.6)
        {
            rack.fx->setParameter(rack.fx, 3, 1.0f);   // Seq Mute
            rack.render(1.0);
            const double muted = rack.render(1.5);
            rack.fx->setParameter(rack.fx, 3, 0.0f);
            rack.render(0.5);
            const double back = rack.render(1.5);
            std::printf("INFO  Seq Mute: %.5f, unmuted %.4f\n", muted, back);
            CHECK(muted < 0.001 && back > 0.01, "Seq Mute stops the sequencer playing the sound source, and unmuting brings it back");
        }

        // 3. proxies follow the synth
        rack.refreshNames();
        std::printf("INFO  sound source controls: %s, %s, %s; Sound P200 name '%s'\n", rack.names[kProxy + 1024].c_str(),
                    rack.names[kProxy + 1025].c_str(), rack.names[kProxy + 1026].c_str(), rack.names[kProxy + 1024 + 199].c_str());
        CHECK(rack.names[kProxy + 1024] != "Sound P1" && !rack.names[kProxy + 1024].empty(), "the sound source's first control shows its parameter name");
        CHECK(rack.names[kProxy + 1024 + 199].empty(), "controls past the plugin's parameters have no name (their knobs hide)");
        const std::string before = rack.display(kProxy + 1024);
        rack.fx->setParameter(rack.fx, kProxy + 1024, 0.0f);
        rack.render(0.05);
        std::printf("INFO  Sound control 1: %s -> %s\n", before.c_str(), rack.display(kProxy + 1024).c_str());
        CHECK(before != rack.display(kProxy + 1024), "moving a control changes the hosted plugin's value");

        // 3b. turning the picker through the list loads nothing until it rests (a load per step made it choppy)
        {
            rack.refreshNames();
            const std::string seqFirst = rack.names[kProxy];
            const float home = rack.fx->getParameter(rack.fx, kSeqPlugin);
            for (int k = 0; k <= 64; ++k)
            {
                rack.fx->setParameter(rack.fx, kSeqPlugin, k / 64.0f);
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            rack.refreshNames();
            const bool unchanged = rack.names[kProxy] == seqFirst;
            rack.fx->setParameter(rack.fx, kSeqPlugin, home);
            settle();
            rack.refreshNames();
            std::printf("INFO  sequencer control 1 while turning: '%s' (before '%s'), after '%s'\n",
                        unchanged ? seqFirst.c_str() : "changed", seqFirst.c_str(), rack.names[kProxy].c_str());
            CHECK(unchanged, "turning the picker quickly does not load each plugin on the way");
            CHECK(rack.names[kProxy] == seqFirst, "back on the first choice, the same sequencer is loaded");
            const std::string tui0 = readFile(folder + "/Plugin Skins/TUI.json");
            CHECK(tui0.find("\"SEQ 8\"") != std::string::npos && tui0.find("\"SOUND 8\"") != std::string::npos,
                  "each slot has 8 pages");
            CHECK(tui0.find("\"qlinkBoundsData\":[]") == std::string::npos, "every page has Q-Link groups");
        }

        // 4. favorites (the 3 s guard against project loads: wait it out)
        std::this_thread::sleep_for(std::chrono::milliseconds(3100));
        rack.fx->setParameter(rack.fx, kSndFav, 1.0f);
        settle(); settle();
        const std::string favs = readFile(favFile);
        const std::string tui = readFile(folder + "/Plugin Skins/TUI.json");
        std::printf("INFO  favorites.txt: %s", favs.c_str());
        std::printf("INFO  Sound Panel says: %s\n", rack.display(kSndPanel).c_str());
        CHECK(favs.find("snd 1 MPC SDK Examples - VST - Simple Synth") != std::string::npos, "Favorite adds the synth to favorites.txt");
        CHECK(tui.find("\"s1p12:") != std::string::npos && tui.find("IndexedEnabling/1/13/Parameter 10") != std::string::npos,
              "its panel is built into Coupler's skin, shown at Sound Panel position 1");
        CHECK(rack.display(kSndPanel) == "Own panel after restart", "and the status says it shows after a restart");
        // 4b. the Sound Preset knob steps through the synth's own presets
        {
            const int kSndPreset = kProxy + 2048 + 1;
            const std::string p0 = rack.display(kSndPreset);
            rack.refreshNames();
            const std::string v0 = rack.display(kProxy + 1024);
            rack.fx->setParameter(rack.fx, kSndPreset, 1.0f);
            settle();
            rack.render(0.05);
            const std::string p1 = rack.display(kSndPreset);
            std::printf("INFO  Sound Preset: '%s' -> '%s'; Sound control 1: %s -> %s\n", p0.c_str(), p1.c_str(), v0.c_str(),
                        rack.display(kProxy + 1024).c_str());
            CHECK(p0 != "-" && p0 != "No presets" && p1 != p0, "the Sound Preset knob names the synth's presets and moves through them");
            const int kSeqPreset = kProxy + 2048;
            std::printf("INFO  Seq Preset: '%s'\n", rack.display(kSeqPreset).c_str());
        }

        // 4c. Sound Favorites Only: the picker steps through None + the slot's favorites (+ what is loaded)
        {
            rack.fx->setParameter(rack.fx, kSndFavOnly, 1.0f);
            settle();
            std::vector<std::string> favMenu;
            const float home = rack.fx->getParameter(rack.fx, kSndPlugin);
            for (int k = 0; k <= 32; ++k)
            {
                rack.fx->setParameter(rack.fx, kSndPlugin, k / 32.0f);
                const std::string d = rack.display(kSndPlugin);
                if (favMenu.empty() || favMenu.back() != d) favMenu.push_back(d);
            }
            rack.fx->setParameter(rack.fx, kSndPlugin, home);
            std::string all; for (auto& m : favMenu) all += m + " | ";
            std::printf("INFO  Sound Source with Favorites Only: %s (picker at %.2f)\n", all.c_str(), home);
            CHECK(favMenu.size() == 2 && favMenu[1] == "Simple Synth" && home > 0.99f, "Favorites Only lists only the favorites, and the loaded one stays chosen");
            {
                VstParameterProperties pp;
                std::memset(&pp, 0, sizeof pp);
                rack.fx->dispatcher(rack.fx, effGetParameterProperties, kSndPlugin, 0, &pp, 0.0f);
                const int c = (int)favMenu.size() - 1;
                CHECK((pp.flags & kVstParameterUsesIntStep) && c > 0 && pp.maxInteger == c * std::max(1, 32 / c),
                      "with Favorites Only the picker has a few even steps per favorite (%d..%d)", pp.minInteger, pp.maxInteger);
                // every step lands on a choice, and they come in order, evenly
                int changes = 0; std::string last;
                for (int i = 0; i <= pp.maxInteger; ++i)
                {
                    rack.fx->setParameter(rack.fx, kSndPlugin, (float)i / (float)pp.maxInteger);
                    const std::string d = rack.display(kSndPlugin);
                    if (d != last) { ++changes; last = d; }
                }
                rack.fx->setParameter(rack.fx, kSndPlugin, home);
                CHECK(changes == (int)favMenu.size(), "turning it step by step passes each choice once (%d)", changes);
            }
            settle();
            CHECK(rack.display(kSndPlugin) == "Simple Synth", "and turning it on loaded nothing else");
            rack.fx->setParameter(rack.fx, kSndFavOnly, 0.0f);
            settle();
            CHECK(rack.display(kSndPlugin) == "Simple Synth", "turning it off keeps the same plugin");
        }
        rack.fx->setParameter(rack.fx, kSeqFav, 1.0f);
        settle(); settle();
        std::printf("INFO  Seq Panel says: %s\n", rack.display(kSeqPanel).c_str());
        CHECK(rack.display(kSeqPanel) == "No panel to show" && rack.display(kSeqFav) == "Off", "a plugin without a panel can't be a favorite");

        std::vector<uint8_t>& out = saved;
        void* data = nullptr;
        const VstIntPtr len = rack.fx->dispatcher(rack.fx, effGetChunk, 0, 0, &data, 0.0f);
        out.assign((uint8_t*)data, (uint8_t*)data + len);
        std::printf("INFO  saved state: %d bytes\n", (int)len);
    }
    {
        // 5. a project load restores the chain
        Rack rack(lib);
        rack.fx->dispatcher(rack.fx, effSetChunk, 0, (VstIntPtr)saved.size(), saved.data(), 0.0f);
        settle();
        rack.render(0.05);
        const double rms = rack.render(2.0);
        std::printf("INFO  restored: %s + %s, RMS %.4f, Sound Panel '%s'\n", rack.display(kSeqPlugin).c_str(), rack.display(kSndPlugin).c_str(),
                    rms, rack.display(kSndPanel).c_str());
        CHECK(rack.display(kSeqPlugin) == "Pulse Seq" && rack.display(kSndPlugin) == "Simple Synth", "the restored project has the same plugins");
        CHECK(rms > 0.01, "and plays");
        CHECK(rack.display(kSndFav) == "On", "Favorite shows On for a favorite");
        // a favorite added this run still waits for a restart (the MPC keeps the skin it read first)
        CHECK(rack.display(kSndPanel) == "Own panel after restart", "the panel still waits for a restart in the same run");

        // 6. no sequencer: the pads play the sound source; with one, "Pads to Sound" sends them there
        for (int k = 0; k <= 64 && rack.display(kSeqPlugin).rfind("None", 0) != 0; ++k) rack.fx->setParameter(rack.fx, kSeqPlugin, 0.0f);
        settle();
        rack.render(0.2);
        const double quiet = rack.render(0.5);
        const double padRms = rack.render(2.0, false, true);
        std::printf("INFO  no sequencer: silent %.5f, with pads %.4f\n", quiet, padRms);
        CHECK(quiet < 0.001, "no sequencer, no pads: silence");
        CHECK(padRms > 0.01, "no sequencer: the pads play the sound source");
    }
    {
        // 6b. Clip Mode: Play rests the sequencer and lets the track (the clip) play the sound source; Record ignores it
        Rack rack(lib);
        CHECK(rack.choose("Sequencer", "Pulse Seq", 64) && rack.choose("Sound Source", "Simple Synth", 64), "load Pulse Seq and Simple Synth");
        settle();
        rack.render(0.2);
        rack.fx->setParameter(rack.fx, kClip, 1.0f);
        std::printf("INFO  Clip Mode: %s\n", rack.display(kClip).c_str());
        rack.render(0.3);
        const double playQuiet = rack.render(1.0);
        const double playPads = rack.render(2.0, false, true);
        CHECK(rack.display(kClip) == "Play", "Clip Mode shows Play");
        rack.fx->setParameter(rack.fx, kClip, 0.5f);
        std::printf("INFO  Clip Mode: %s\n", rack.display(kClip).c_str());
        CHECK(rack.display(kClip) == "Record", "Clip Mode shows Record");
        rack.render(0.3);
        const double rec = rack.render(2.0);
        std::printf("INFO  Play: no clip %.5f, clip notes %.4f; Record: sequencer %.4f\n", playQuiet, playPads, rec);
        CHECK(playQuiet < 0.001, "Clip Mode Play: the sequencer rests");
        CHECK(playPads > 0.01, "Clip Mode Play: the track's notes (the recorded clip) play the sound source");
        CHECK(rec > 0.01, "Clip Mode Record: the sequencer keeps playing the sound source");
        rack.fx->setParameter(rack.fx, kClip, 0.0f);
    }
    {
        // 7. swapping plugins while audio runs
        Rack rack(lib);
        std::atomic<bool> run{true};
        std::thread audio([&] { while (run.load()) rack.render(0.01); });
        for (int k = 0; k < 40; ++k)
        {
            rack.fx->setParameter(rack.fx, kSndPlugin, (float)(k % 3) * 0.5f);
            rack.fx->setParameter(rack.fx, kSeqPlugin, (float)((k + 1) % 3) * 0.5f);
            std::this_thread::sleep_for(std::chrono::milliseconds(k % 2 ? 3 : 25));
        }
        run.store(false);
        audio.join();
        CHECK(true, "40 plugin swaps while audio was running, no crash");
    }
    if (hasPortSeq)
    {
        // 8. a sequencer that sends on its own ALSA port (STROBE, Euclid, Acid) drives the sound source
        Rack rack(lib);
        CHECK(rack.choose("Sequencer", "Port Seq", 64), "load Port Seq (ALSA-port sequencer)");
        CHECK(rack.choose("Sound Source", "Simple Synth", 64), "load Simple Synth");
        settle();
        rack.render(1.0, true);
        const double rms = rack.render(1.5, true);
        std::printf("INFO  output RMS ALSA-port sequencer -> sound source: %.4f\n", rms);
        CHECK(rms > 0.01, "the sound source plays notes the sequencer sent on its own ALSA port");
    }
    else
        std::printf("SKIP  ALSA-port sequencer test (Port Seq not installed)\n");
    if (hasPortSeq)
    {
        // 8b. "Coupler Seq Out": the sequencer's notes leave on Coupler's own ALSA port, where the MPC can record them
        struct Ev { uint8_t type, flags, tag, queue; uint32_t time[2]; uint8_t sc, sp, dc, dp; uint8_t ch, note, vel, off; uint32_t dur; uint32_t pad; };
        void* asound = dlopen("libasound.so.2", RTLD_NOW);   // the test stand-in, already loaded by Coupler
        auto f_open = (int (*)(void**, const char*, int, int))dlsym(asound, "snd_seq_open");
        auto f_port = (int (*)(void*, const char*, unsigned, unsigned))dlsym(asound, "snd_seq_create_simple_port");
        auto f_connect = (int (*)(void*, int, int, int))dlsym(asound, "snd_seq_connect_from");
        auto f_input = (int (*)(void*, Ev**))dlsym(asound, "snd_seq_event_input");
        auto f_ciMalloc = (int (*)(void**))dlsym(asound, "snd_seq_client_info_malloc");
        auto f_ciSet = (void (*)(void*, int))dlsym(asound, "snd_seq_client_info_set_client");
        auto f_ciGet = (int (*)(void*))dlsym(asound, "snd_seq_client_info_get_client");
        auto f_ciName = (const char* (*)(void*))dlsym(asound, "snd_seq_client_info_get_name");
        auto f_next = (int (*)(void*, void*))dlsym(asound, "snd_seq_query_next_client");
        Rack rack(lib);
        CHECK(rack.choose("Sequencer", "Pulse Seq", 64) && rack.choose("Sound Source", "Simple Synth", 64), "load Pulse Seq (VST MIDI out) and Simple Synth");
        settle();
        void* mpc = nullptr;
        f_open(&mpc, "default", 3, 0);
        const int myPort = f_port(mpc, "In", 2 | 64, 2);
        int coupler = -1;
        void* ci = nullptr; f_ciMalloc(&ci); f_ciSet(ci, -1);
        while (f_next(mpc, ci) >= 0) if (std::string(f_ciName(ci)) == "Coupler") coupler = f_ciGet(ci);
        CHECK(coupler >= 0 && f_connect(mpc, myPort, coupler, 1) == 0, "Coupler has a Seq Out port to subscribe to");
        auto count = [&](double secs, bool pads) {
            rack.render(secs, true, pads);
            int n = 0;
            for (Ev* ev = nullptr; f_input(mpc, &ev) >= 0 && ev;) if (ev->type == 6 && ev->vel > 0) ++n;
            return n;
        };
        const int live = count(1.0, false);
        rack.fx->setParameter(rack.fx, kClip, 0.5f);   // Record
        const int ons = count(1.5, false);
        rack.fx->setParameter(rack.fx, kClip, 0.0f);
        rack.fx->setParameter(rack.fx, kSendSeq, 1.0f);
        const int sent = count(1.0, false);
        rack.fx->setParameter(rack.fx, kSendSeq, 0.0f);
        std::printf("INFO  note-ons out of Coupler Seq Out: Live %d, Record %d, Live with Send Seq to MPC %d\n", live, ons, sent);
        CHECK(live == 0, "by default the sequencer only plays the sound source (nothing leaves Coupler)");
        CHECK(ons > 0, "Clip Mode Record: the sequencer's notes come out of Coupler Seq Out (the MPC can record them)");
        CHECK(sent > 0, "Send Seq to MPC: the notes come out in Live mode too");
        rack.fx->setParameter(rack.fx, kClip, 1.0f);
        rack.render(0.3, true);
        for (Ev* ev = nullptr; f_input(mpc, &ev) >= 0 && ev;) {}
        rack.render(1.0, true, true);
        int playOns = 0;
        for (Ev* ev = nullptr; f_input(mpc, &ev) >= 0 && ev;) if (ev->type == 6 && ev->vel > 0) ++playOns;
        CHECK(playOns == 0, "in Clip Mode Play nothing goes out (the clip plays the sound source instead)");
    }
    if (hasPortSeq)
    {
        // 8c. 2.6: with Seq List on Sequencers (the default), an ALSA-port sequencer plays the sound source, and again
        // after the project is saved and opened (the 2.5 Sequencers list went silent here on the MPC)
        std::vector<uint8_t> state;
        {
            Rack rack(lib);
            rack.fx->setParameter(rack.fx, kSeqList, 0.0f);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            CHECK(rack.choose("Sequencer", "Port Seq", 64) && rack.choose("Sound Source", "Simple Synth", 64), "Sequencers list: load Port Seq and Simple Synth");
            settle();
            rack.render(1.0, true);
            const double rms = rack.render(1.5, true);
            std::printf("INFO  Sequencers list, Port Seq -> Simple Synth: %.4f\n", rms);
            CHECK(rms > 0.01, "with the Sequencers list the ALSA-port sequencer plays the sound source");
            void* data = nullptr;
            const VstIntPtr len = rack.fx->dispatcher(rack.fx, effGetChunk, 0, 0, &data, 0.0f);
            state.assign((uint8_t*)data, (uint8_t*)data + len);
        }
        {
            Rack rack(lib);
            rack.fx->dispatcher(rack.fx, effSetChunk, 0, (VstIntPtr)state.size(), state.data(), 0.0f);
            settle();
            rack.render(1.0, true);
            const double rms = rack.render(1.5, true);
            std::printf("INFO  reopened: %s + %s (list %s), %.4f\n", rack.display(kSeqPlugin).c_str(), rack.display(kSndPlugin).c_str(),
                        rack.display(kSeqList).c_str(), rms);
            CHECK(rack.display(kSeqPlugin) == "Port Seq" && rms > 0.01, "reopened with the Sequencers list, it still plays");
        }
    }
    if (const char* extra = std::getenv("COUPLER_EXTRA_SEQ"))
    {
        // 9. a real community sequencer and synth built for this computer
        Rack rack(lib);
        const char* synth = std::getenv("COUPLER_EXTRA_SYNTH") ? std::getenv("COUPLER_EXTRA_SYNTH") : "Simple Synth";
        CHECK(rack.choose("Sequencer", extra, 64), "load %s", extra);
        CHECK(rack.choose("Sound Source", synth, 64), "load %s", synth);
        settle();
        rack.render(1.0, true);
        const double rms = rack.render(3.0, true);
        std::printf("INFO  output RMS %s -> %s: %.4f\n", extra, synth, rms);
        CHECK(rms > 0.01, "%s plays the notes %s sends", synth, extra);
        rack.fx->setParameter(rack.fx, kSndFav, 1.0f);   // more than 3 s after it was created
        settle(); settle(); settle();
        std::printf("INFO  favorite %s: Sound Panel says '%s'\n", synth, rack.display(kSndPanel).c_str());
        CHECK(rack.display(kSndFav) == "On", "%s becomes a favorite", synth);
    }
    {
        // 2.6: the log and the remembered MIDI check
        const std::string log = readFile(folder + "/coupler-log.txt");
        const std::string cache = readFile(folder.substr(0, folder.rfind('/')) + "/Coupler plugin check.txt");
        std::printf("INFO  log %d bytes, plugin check file %d bytes\n", (int)log.size(), (int)cache.size());
        CHECK(log.find("can send MIDI") != std::string::npos && log.find("load Pulse Seq") != std::string::npos,
              "coupler-log.txt says what was found and loaded");
        CHECK(log.find("(0 checked now") != std::string::npos, "later instances use the remembered MIDI check");
        CHECK(cache.find("Port Seq") != std::string::npos || cache.find("PortSeq") != std::string::npos || cache.find("port") != std::string::npos,
              "the plugin check file lists the plugins");
    }
    std::printf("\n%s (%d failure%s)\n", gFails ? "FAILED" : "ALL PASSED", gFails, gFails == 1 ? "" : "s");
    return gFails ? 1 : 0;
}
