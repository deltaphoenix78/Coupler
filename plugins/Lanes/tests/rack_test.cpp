// rack_test.cpp - end-to-end test for Lanes on a computer.
//
// Loads Lanes from a fake "VST2 Plugins" folder that also holds Pulse Seq
// (a MIDI-out sequencer) and Simple Synth, then checks that:
//   1. both plugins are listed in the slot plugin menu,
//   2. sequencer in A -> synth in B makes sound with no track MIDI at all,
//   3. the synth's own parameter names show on slot B's controls,
//   4. a saved state restores the same chain in a fresh instance,
//   5. with the synth listening to the (silent) track instead, it is quiet,
//   6. swapping plugins while audio runs does not crash.
//
// Build: c++ -std=c++17 -O1 -I<sdk>/framework rack_test.cpp -ldl -lpthread -o rack_test
// Run:   ./rack_test "<drive>/VST2 Plugins/deltaphoenix78 - VST - Lanes/VST/native/lanes.so"
#include "mpc_vst2_abi.h"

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

static VstIntPtr host(AEffect*, VstInt32 op, VstInt32, VstIntPtr, void* ptr, float)
{
    switch (op)
    {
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
    double render(double seconds, bool realtime = false)
    {
        std::vector<float> l(128), r(128);
        float* outs[2] = {l.data(), r.data()};
        alignas(VstEvents) char evStorage[sizeof(VstEvents) + 8 * sizeof(VstEvent*)];
        VstEvents* evs = (VstEvents*)evStorage;
        evs->numEvents = 0;
        double sum = 0.0; long count = 0;
        const int blocks = (int)(seconds * 44100.0 / 128.0);
        for (int b = 0; b < blocks; ++b)
        {
            fx->dispatcher(fx, effProcessEvents, 0, 0, evs, 0.0f);
            fx->processReplacing(fx, nullptr, outs, 128);
            gTime.samplePos += 128; gTime.ppqPos += 128.0 / 44100.0 * 2.0;
            for (int i = 0; i < 128; ++i) { sum += l[i] * l[i] + r[i] * r[i]; count += 2; }
            if (realtime) std::this_thread::sleep_for(std::chrono::microseconds(2900));
        }
        return std::sqrt(sum / (double)count);
    }
};

static void settle() { std::this_thread::sleep_for(std::chrono::milliseconds(150)); }

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("usage: rack_test <lanes.so>\n"); return 1; }
    std::memset(&gTime, 0, sizeof(gTime));
    gTime.sampleRate = 44100; gTime.tempo = 120; gTime.timeSigNumerator = 4; gTime.timeSigDenominator = 4;
    gTime.flags = kVstTransportPlaying | kVstTempoValid | kVstPpqPosValid | kVstTimeSigValid;

    void* lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!lib) { std::printf("cannot load: %s\n", dlerror()); return 1; }

    std::vector<uint8_t> saved;
    bool hasPortSeq = false;
    {
        Rack rack(lib);
        // 1. the plugin menu
        std::vector<std::string> menu;
        const int ap = rack.index("A Plugin");
        std::string all;
        for (int k = 0; k <= 64; ++k)
        {
            rack.fx->setParameter(rack.fx, ap, k / 64.0f);
            const std::string d = rack.display(ap);
            if (menu.empty() || menu.back() != d) { menu.push_back(d); all += d + " | "; }
        }
        std::printf("INFO  plugin menu: %s\n", all.c_str());
        auto has = [&](const char* n) { for (auto& m : menu) if (m == n) return true; return false; };
        hasPortSeq = has("Port Seq");
        CHECK(menu[0].rfind("None (", 0) == 0 && has("Pulse Seq") && has("Simple Synth") && !has("Lanes") && !has("(none here)"),
              "every position of the plugin knob is None or a real plugin (and never Lanes itself)");
        CHECK(has("aardvark Synth"), "plugins on another drive's VST2 Plugins folder are listed");
        CHECK(!has("Plugin Manager"), "utilities such as the Plugin Manager are left out");
        {
            auto lower = [](std::string t) { for (char& c : t) c = (char)std::tolower((unsigned char)c); return t; };
            bool sorted = true;
            for (size_t i = 2; i < menu.size(); ++i) if (lower(menu[i]) < lower(menu[i - 1])) sorted = false;
            CHECK(sorted && menu.size() > 1 && menu[1] == "aardvark Synth", "the list is A to Z, ignoring case");
        }

        // 2. sequencer -> synth
        CHECK(rack.choose("A Plugin", "Pulse Seq", 63), "load Pulse Seq into slot A");
        CHECK(rack.choose("B Plugin", "Simple Synth", 63), "load Simple Synth into slot B");
        CHECK(rack.choose("A MIDI From", "Off", 5), "slot A MIDI from Off");
        CHECK(rack.choose("B MIDI From", "Slot A", 5), "slot B MIDI from Slot A");
        settle();
        rack.render(0.05);   // let the audio thread take the plugins over
        const double rms = rack.render(2.0);
        std::printf("INFO  output RMS with sequencer -> synth: %.4f\n", rms);
        CHECK(rms > 0.01, "synth plays the sequencer's notes with no track MIDI");

        // 3. proxy names follow the synth
        settle();
        rack.refreshNames();
        std::printf("INFO  slot B controls: %s, %s, %s, %s ... value of 1st: %s\n",
                    rack.names[(size_t)rack.index("B Plugin") + 0].c_str(),
                    rack.names[(size_t)(33 + 16)].c_str(), rack.names[(size_t)(33 + 17)].c_str(),
                    rack.names[(size_t)(33 + 18)].c_str(), rack.display(33 + 16).c_str());
        CHECK(rack.names[(size_t)(33 + 16)] != "B Ctl 1", "slot B's first control shows the synth's parameter name");

        // proxy -> plugin: turn the synth's first control (volume) to minimum
        // (just checks it is forwarded without crashing; value read back from display)
        const std::string before = rack.display(33 + 16);
        rack.fx->setParameter(rack.fx, 33 + 16, 0.0f);
        rack.render(0.05);
        std::printf("INFO  B control 1: %s -> %s\n", before.c_str(), rack.display(33 + 16).c_str());
        CHECK(before != rack.display(33 + 16), "moving a slot control changes the hosted plugin's value");
        rack.fx->setParameter(rack.fx, 33 + 16, 0.8f);
        rack.render(0.05);

        // 4. save
        void* data = nullptr;
        const VstIntPtr len = rack.fx->dispatcher(rack.fx, effGetChunk, 0, 0, &data, 0.0f);
        saved.assign((uint8_t*)data, (uint8_t*)data + len);
        std::printf("INFO  saved state: %ld bytes\n", (long)len);
    }
    {
        Rack rack(lib);
        rack.fx->dispatcher(rack.fx, effSetChunk, 0, (VstIntPtr)saved.size(), saved.data(), 0.0f);
        settle();
        rack.render(0.05);
        const double rms = rack.render(2.0);
        std::printf("INFO  output RMS after restoring the project: %.4f\n", rms);
        CHECK(rack.display(rack.index("A Plugin")) == "Pulse Seq" && rack.display(rack.index("B Plugin")) == "Simple Synth",
              "restored project has the same plugins in the same slots");
        CHECK(rms > 0.01, "restored chain plays");

        // 5. synth listens to the silent track instead
        rack.choose("B MIDI From", "Track", 5);
        rack.render(1.0);   // let held notes release
        const double quiet = rack.render(0.5);
        std::printf("INFO  output RMS with synth on the (silent) track: %.5f\n", quiet);
        CHECK(quiet < 0.001, "no sequencer route, no sound");
        rack.choose("B MIDI From", "Slot A", 5);

        // 6. swap plugins while audio runs
        std::atomic<bool> run{true};
        std::thread audio([&] { while (run.load()) rack.render(0.01); });
        const int bp = rack.index("B Plugin"), ap = rack.index("A Plugin");
        for (int k = 0; k < 40; ++k)
        {
            rack.fx->setParameter(rack.fx, bp, (float)(k % 3) * 0.5f);
            rack.fx->setParameter(rack.fx, ap, (float)((k + 1) % 3) * 0.5f);
            rack.display(33 + 16); rack.display(33);   // UI-thread queries while swapping
            std::this_thread::sleep_for(std::chrono::milliseconds(k % 2 ? 3 : 25));
        }
        run.store(false);
        audio.join();
        CHECK(true, "40 plugin swaps while audio was running, no crash");
    }
    if (hasPortSeq)
    {
        // 7. a sequencer that sends on its own ALSA port (like STROBE / Euclid) drives the synth
        Rack rack(lib);
        CHECK(rack.choose("A Plugin", "Port Seq", 63), "load Port Seq (ALSA-port sequencer) into slot A");
        CHECK(rack.choose("B Plugin", "Simple Synth", 63), "load Simple Synth into slot B");
        rack.choose("A MIDI From", "Off", 5);
        rack.choose("B MIDI From", "Slot A", 5);
        settle();
        rack.render(1.0, true);   // real time: the bridge thread links the new ALSA client (scans every 200 ms)
        const double rms = rack.render(1.5, true);
        std::printf("INFO  output RMS with ALSA-port sequencer -> synth: %.4f\n", rms);
        CHECK(rms > 0.01, "synth plays notes the sequencer sent on its own ALSA port");
        rack.choose("B MIDI From", "Off", 5);
        rack.render(1.0, true);
        const double quiet = rack.render(0.5, true);
        CHECK(quiet < 0.001, "and stops when the route is removed (RMS %.5f)", quiet);
    }
    else
        std::printf("SKIP  ALSA-port sequencer test (Port Seq not installed)\n");
    if (const char* extra = std::getenv("LANES_EXTRA_SEQ"))
    {
        // 8. a real community sequencer built for this computer (e.g. LANES_EXTRA_SEQ=Acid), same chain as test 7
        Rack rack(lib);
        CHECK(rack.choose("A Plugin", extra, 63), "load %s into slot A", extra);
        const char* synth = std::getenv("LANES_EXTRA_SYNTH") ? std::getenv("LANES_EXTRA_SYNTH") : "Simple Synth";
        CHECK(rack.choose("B Plugin", synth, 63), "load %s into slot B", synth);
        rack.choose("A MIDI From", "Off", 5);
        rack.choose("B MIDI From", "Slot A", 5);
        settle();
        rack.render(1.0, true);
        const double rms = rack.render(3.0, true);
        std::printf("INFO  output RMS with %s -> %s: %.4f\n", extra, synth, rms);
        CHECK(rms > 0.01, "synth plays the notes %s sends", extra);
    }
    std::printf("\n%s (%d failure%s)\n", gFails ? "FAILED" : "ALL PASSED", gFails, gFails == 1 ? "" : "s");
    return gFails ? 1 : 0;
}
