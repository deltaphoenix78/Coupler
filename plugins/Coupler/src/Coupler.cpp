// Coupler - a sequencer and a sound source on one MPC track, by deltaphoenix78
//
// WHAT IT DOES
//   Coupler is one instrument that loads two other MPC plugins: a Sequencer and a Sound Source. The sequencer always
//   plays the sound source. The MPC throws away MIDI that a plugin sends, but here Coupler is the sequencer's host,
//   so it catches the notes (from VST MIDI out, or from the sequencer's own ALSA port, alsa_bridge.h) and hands them
//   to the sound source. Both play out of this one track, so the result records into clips like any instrument.
//
// SIGNAL FLOW (per audio block)
//   track MIDI (pads) --> Sequencer --(its notes)--> Sound Source --> level / mute --+--> master --> out 1/2
//                         Sequencer audio (some make their own sound) --> level / mute --+
//   With "Pads to Sound" on, or no sequencer loaded, the track's MIDI goes to the sound source instead.
//
// PANELS
//   Each slot's tabs (SEQ 1-15 on F2 + F3, SOUND 1-15 on F4 + F5) show the loaded plugin's own touch panel when it is one of the
//   slot's favorites, or 16 knobs per page that follow its parameters otherwise. The MPC reads a skin once per run,
//   and loading every installed panel froze it, so Coupler builds its skin (TUI.json) from the favorites only, up to
//   8 per slot and an artwork budget, and a new favorite's panel appears after the next MPC restart. Every hosted
//   parameter has a stand-in ("proxy") parameter here, 1024 per slot, which the panels are wired to.
//
// THREADS (see docs/host-contract.md)
//   * The audio thread never loads, frees or locks anything. Plugins are loaded on a worker thread (or the UI thread
//     during a project load) and handed over through atomics: pending -> active -> retired.
//   * Parameter writes can arrive on any thread, so proxy changes only set a bit; the audio thread forwards them.
//   * UI-thread queries go through uiMutex_; an instance is only freed under it, after the audio thread let go.
//   * Value and display changes are told to the MPC only from process(), at most every 50 ms (sent from another
//     thread, the MPC lost the plugin screen in Lanes 1.0.0).

#include "mpc_plugin.h"
#include "alsa_bridge.h"
#include "plugin_scan.h"
#include "skin_merge.h"
#include "xpl_preset.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
  #include <dirent.h>
  #include <dlfcn.h>
  #include <sys/stat.h>
#endif

namespace {

using namespace lanes;

constexpr const char* kVersionText = "2.2.0";   // keep in step with plugin.json
constexpr int kSlots         = 2;       // 0 = Sequencer, 1 = Sound Source
constexpr int kProxies       = 1024;    // stand-ins per slot (Euclid's panel uses parameters up to 983)
constexpr int kMaxEvents     = 512;     // MIDI events per slot per block
constexpr int kChunkFrames   = 1024;    // hosted plugins never see bigger blocks than this
constexpr int kMaxChannels   = 32;      // hosted outputs we give buffers to (we mix the first 2; Sixteen04 has 24)
constexpr int kMaxFavorites  = 8;       // per slot
constexpr int kPanelSteps    = kMaxFavorites + 1;   // Panel parameter: 0 = generic knobs, 1..8 = favorite position
constexpr int kGenericPages  = 15;      // 16 knobs each
constexpr int kSubTabs       = 8;       // sub-tabs per function key (the MPC's limit)
constexpr int kMaxPages      = 15;      // pages per slot, on two function keys (RACK + 2 x 15 = 31 of the 32 tabs allowed)
constexpr int kPickerSettleMs = 350;     // load a plugin only once the picker has rested this long (turning stays smooth)
constexpr double kArtBudgetMB = 400.0;  // decoded pictures of all favorite panels together

// ----- parameter layout (never reorder once projects exist) -------------------
enum SlotParam : int { spPlugin = 0, spLevel, spMute, spFavorite, spPanel, kParamsPerSlot };
enum : int
{
    kMaster = 0,                        // parameter 0 is nudged by the MPC on load: keep it harmless
    kSlotBase = 1,
    kPadsToSound = kSlotBase + kSlots * kParamsPerSlot,
    kProxyBase,
    kPresetBase = kProxyBase + kSlots * kProxies,   // 2.2: "Seq Preset", "Sound Preset" (the hosted plugin's programs)
    kNumParams = kPresetBase + kSlots
};
inline int slotParam(int slot, int which) { return kSlotBase + slot * kParamsPerSlot + which; }
inline int proxyParam(int slot, int k) { return kProxyBase + slot * kProxies + k; }

const char* const kSlotName[kSlots] = {"Sequencer", "Sound Source"};
const char* const kSlotShort[kSlots] = {"Seq", "Sound"};
const char* const kSlotId[kSlots] = {"seq", "snd"};
const char* const kSlotTab[kSlots] = {"SEQ", "SOUND"};

float dbToGain(float dB) { return dB <= -59.9f ? 0.0f : std::pow(10.0f, dB / 20.0f); }

// Favorites as positions 1..8 per slot ("" = free). The panel at position p is shown while Panel == p.
struct Favorites
{
    std::string at[kSlots][kMaxFavorites + 1];
    int find(int s, const std::string& folder) const
    {
        for (int p = 1; p <= kMaxFavorites; ++p) if (!folder.empty() && at[s][p] == folder) return p;
        return 0;
    }
    bool operator==(const Favorites& o) const
    {
        for (int s = 0; s < kSlots; ++s) for (int p = 0; p <= kMaxFavorites; ++p) if (at[s][p] != o.at[s][p]) return false;
        return true;
    }
};

// The favorites the skin in the MPC's memory was built from: the file as the first Coupler of this MPC run found it
// (the MPC keeps the first skin it reads until it restarts). Shared by every Coupler instance in the process.
std::mutex gSessionMutex;
bool gSessionKnown = false;
Favorites gSessionFavorites;

} // namespace

class Coupler;

// ---------------------------------------------------------------------------
// One loaded plugin instance, owned by a slot.
// ---------------------------------------------------------------------------
struct Hosted
{
    Coupler* owner = nullptr;
    int slot = 0;
    int pluginIndex = 0;          // 1-based index into the scanned list
    void* lib = nullptr;
    AEffect* fx = nullptr;
    int numOutputs = 0;
    int numInputs = 0;

    std::vector<float> storage;   // kMaxChannels outputs + kMaxChannels silent inputs
    float* outs[kMaxChannels] = {};
    float* ins[kMaxChannels] = {};

    VstMidiEvent inEvents[kMaxEvents];
    alignas(VstEvents) char inStorage[sizeof(VstEvents) + sizeof(VstEvent*) * kMaxEvents];

    mpc::MidiEvent captured[kMaxEvents];   // MIDI the plugin sent in its last process call (audio thread)
    int numCaptured = 0;
};

// ---------------------------------------------------------------------------
// The plugin
// ---------------------------------------------------------------------------
class Coupler : public mpc::Plugin
{
public:
    Coupler() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::floatParam("master", "Master", -40.0f, 6.0f, 0.0f, "dB", 1));
        for (int s = 0; s < kSlots; ++s)
        {
            const std::string id = std::string(kSlotId[s]) + "_", sh = kSlotShort[s];
            // The picker spreads 0..1 over "None" + the plugins found, so every position of the knob is a real choice
            // whatever is installed (a fixed choice list baked into the skin cannot know the plugins).
            addParam(mpc::floatParam((id + "plugin").c_str(), kSlotName[s], 0.0f, 1.0f, 0.0f, "", 3));
            addParam(mpc::floatParam((id + "level").c_str(), (sh + " Level").c_str(), -60.0f, 6.0f, 0.0f, "dB", 1));
            addParam(mpc::boolParam((id + "mute").c_str(), (sh + " Mute").c_str(), false));
            addParam(mpc::boolParam((id + "fav").c_str(), (sh + " Favorite").c_str(), false));
            addParam(mpc::floatParam((id + "panel").c_str(), (sh + " Panel").c_str(), 0.0f, 1.0f, 0.0f, "", 3));   // set by Coupler
        }
        addParam(mpc::boolParam("pads_snd", "Pads to Sound", false));
        for (int s = 0; s < kSlots; ++s)
            for (int k = 0; k < kProxies; ++k)
            {
                const std::string id = std::string(kSlotId[s]) + "_p" + std::to_string(k + 1);
                const std::string nm = std::string(kSlotShort[s]) + " P" + std::to_string(k + 1);
                addParam(mpc::floatParam(id.c_str(), nm.c_str(), 0.0f, 1.0f, 0.0f, "", 3));
            }
        // 2.2, appended: step through the hosted plugin's own presets (VST programs) by name
        for (int s = 0; s < kSlots; ++s)
            addParam(mpc::floatParam((std::string(kSlotId[s]) + "_preset").c_str(), (std::string(kSlotShort[s]) + " Preset").c_str(),
                                     0.0f, 1.0f, 0.0f, "", 3));

        own_ = mpc::pluginFolder();
        plugins_ = scanPlugins(own_);
        loadFavorites(favorites_);
        {
            std::lock_guard<std::mutex> lk(gSessionMutex);
            if (!gSessionKnown) { gSessionFavorites = favorites_; gSessionKnown = true; }
        }
        writeSkin();             // brings the skin on disk in line with the favorites (and this version)
        alsa_.start("Coupler");  // catches sequencers that send on their own ALSA MIDI port
        running_.store(true);
        worker_ = std::thread([this] { workerLoop(); });
    }

    ~Coupler() override
    {
        running_.store(false);
        if (worker_.joinable()) worker_.join();
        alsa_.stop();
        std::lock_guard<std::mutex> lk(uiMutex_);
        for (Slot& sl : slots_)
        {
            Hosted* active = sl.active.exchange(nullptr);
            Hosted* pending = sl.pending.exchange(nullptr);
            Hosted* retired = sl.retired.exchange(nullptr);
            unload(active);
            if (pending != active) unload(pending);
            if (retired != active && retired != pending) unload(retired);
            sl.ui = nullptr;
        }
    }

    // ----- lifecycle ------------------------------------------------------------
    void prepare(double sampleRate, int maxBlockSize) override
    {
        sr_.store((float)sampleRate);
        block_.store(maxBlockSize < 1 ? 128 : (maxBlockSize > kChunkFrames ? kChunkFrames : maxBlockSize));
        std::lock_guard<std::mutex> lk(uiMutex_);
        for (Slot& sl : slots_)
            if (sl.ui) configure(sl.ui, true);
    }

    void reset() override
    {
        for (Slot& sl : slots_)
        {
            sl.curCount = 0;
            sl.gainL = sl.gainR = -1.0f;
            sl.notesOffPending = true;   // release anything held across a state load / resume
        }
        masterGain_ = -1.0f;
    }

    // ----- audio --------------------------------------------------------------------
    void process(mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : nullptr;

        // 1. Take over newly loaded plugins, or drop one the user removed.
        for (int s = 0; s < kSlots; ++s)
        {
            Slot& sl = slots_[s];
            if (sl.retired.load(std::memory_order_acquire) != nullptr) continue;   // the worker has not freed the last one
            if (sl.pending.load(std::memory_order_acquire) != nullptr)
            {
                Hosted* incoming = sl.pending.exchange(nullptr, std::memory_order_acq_rel);
                Hosted* old = sl.active.exchange(incoming, std::memory_order_acq_rel);
                sl.retired.store(old, std::memory_order_release);
                sl.held.clear();
                sl.curCount = 0;
                for (mpc::MidiEvent stale; alsa_.pop(s, stale);) {}
                slots_[1 - s].notesOffPending = true;   // the other slot may hold notes from / for the old one
            }
            else if (sl.clearRequested.exchange(false, std::memory_order_acq_rel))
            {
                Hosted* old = sl.active.exchange(nullptr, std::memory_order_acq_rel);
                sl.retired.store(old, std::memory_order_release);
                sl.held.clear();
                sl.curCount = 0;
                slots_[1 - s].notesOffPending = true;
            }
        }

        // 2. Forward proxy knob moves to the hosted plugins.
        for (int s = 0; s < kSlots; ++s)
        {
            Slot& sl = slots_[s];
            Hosted* h = sl.active.load(std::memory_order_acquire);
            if (!h || sl.proxySyncing.load(std::memory_order_acquire)) continue;
            const int np = h->fx->numParams < kProxies ? h->fx->numParams : kProxies;
            for (int w = 0; w < kProxies / 32; ++w)
            {
                uint32_t m = sl.proxyDirty[w].exchange(0, std::memory_order_acq_rel);
                while (m)
                {
                    const int b = __builtin_ctz(m);
                    m &= m - 1;
                    const int k = w * 32 + b;
                    if (k < np) h->fx->setParameter(h->fx, k, getNormalised(proxyParam(s, k)));
                }
            }
        }

        // 3. Route: pads go to the sequencer, unless "Pads to Sound" is on or there is no sequencer.
        const bool hasSeq = slots_[0].active.load(std::memory_order_acquire) != nullptr;
        const bool padsToSound = getBool(kPadsToSound) || !hasSeq;
        if (padsToSound != lastPadsToSound_)
        {
            slots_[0].notesOffPending = slots_[1].notesOffPending = true;
            lastPadsToSound_ = padsToSound;
        }
        slots_[0].curCount = slots_[1].curCount = 0;
        runSlot(0, padsToSound ? nullptr : ctx.midi, padsToSound ? 0 : ctx.numMidiEvents, nullptr, 0, outL, outR, n);
        runSlot(1, padsToSound ? ctx.midi : nullptr, padsToSound ? ctx.numMidiEvents : 0,
                slots_[0].curOut, slots_[0].curCount, outL, outR, n);

        const float master = dbToGain(get(kMaster));
        if (masterGain_ < 0.0f) masterGain_ = master;
        for (int i = 0; i < n; ++i)
        {
            masterGain_ += 0.002f * (master - masterGain_);
            outL[i] *= masterGain_;
            if (outR) outR[i] *= masterGain_;
        }

        // 4. Tell the MPC about values and names that changed, from here only and at most every 50 ms.
        framesSinceDisplayUpdate_ += n;
        if (framesSinceDisplayUpdate_ >= 2205)
        {
            for (int w = 0; w < kAutomateWords; ++w)
            {
                uint32_t m = automatePending_[w].exchange(0, std::memory_order_acq_rel);
                while (m)
                {
                    const int b = __builtin_ctz(m);
                    m &= m - 1;
                    notifyHostParameterChanged(w * 32 + b);
                }
            }
            if (displayUpdatePending_.exchange(false, std::memory_order_acq_rel)) requestDisplayUpdate();
            framesSinceDisplayUpdate_ = 0;
        }
    }

    // ----- parameters -----------------------------------------------------------------
    void parameterChanged(int index, float plainValue) override
    {
        if (tlQuiet_) return;   // Coupler itself is writing the value (it came from the hosted plugin)
        if (index >= kPresetBase && index < kNumParams)
        {
            const int s = index - kPresetBase;
            if (!restoring_.load() && nowMs() - bornAt_ > 3000) slots_[s].presetWanted.store(true, std::memory_order_release);
        }
        else if (index >= kProxyBase && index < kPresetBase)
        {
            const int s = (index - kProxyBase) / kProxies, k = (index - kProxyBase) % kProxies;
            slots_[s].proxyDirty[k / 32].fetch_or(1u << (k % 32), std::memory_order_acq_rel);
        }
        else if (index >= kSlotBase && index < kPadsToSound)
        {
            const int s = (index - kSlotBase) / kParamsPerSlot, w = (index - kSlotBase) % kParamsPerSlot;
            if (w == spPlugin)
            {
                slots_[s].pickerMovedAt.store(nowMs(), std::memory_order_release);
                slots_[s].configDirty.store(true, std::memory_order_release);
            }
            else if (w == spPanel) slots_[s].panelTouched.store(true, std::memory_order_release);   // Coupler sets it: put it back
            else if (w == spFavorite && !restoring_.load() && nowMs() - bornAt_ > 3000)
            {
                slots_[s].favoriteWanted.store(plainValue >= 0.5f ? 1 : 0, std::memory_order_release);
            }
        }
    }

    bool formatName(int index, std::string& out) override
    {
        if (index < kProxyBase || index >= kPresetBase) return false;
        const int s = (index - kProxyBase) / kProxies, k = (index - kProxyBase) % kProxies;
        std::lock_guard<std::mutex> lk(uiMutex_);
        if (!slots_[s].ui) return false;   // empty slot: the static name ("Seq P1"); its knobs are hidden anyway
        out = slots_[s].proxyName[(size_t)k];
        return true;
    }

    bool formatLabel(int index, std::string& out) override
    {
        if (index < kProxyBase || index >= kPresetBase) return false;
        out = innerText(index, effGetParamLabel);
        return true;
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        if (index >= kProxyBase && index < kPresetBase) { out = innerText(index, effGetParamDisplay); return true; }
        if (index >= kPresetBase && index < kNumParams) { out = presetText(index - kPresetBase, plainValue); return true; }
        if (index >= kSlotBase && index < kPadsToSound)
        {
            const int s = (index - kSlotBase) / kParamsPerSlot, w = (index - kSlotBase) % kParamsPerSlot;
            if (w == spPlugin)
            {
                const int i = pluginIndexOf(plainValue);
                out = i <= 0 ? "None (" + std::to_string(plugins_.size()) + ") v" + kVersionText : plugins_[(size_t)i - 1].name;
                return true;
            }
            if (w == spLevel && plainValue <= -59.9f) { out = "-inf"; return true; }
            if (w == spPanel) { std::lock_guard<std::mutex> lk(uiMutex_); out = slots_[s].favoriteText; return true; }   // the status line
        }
        return false;
    }

    // ----- state: which plugin is in each slot, and that plugin's own state ----------------
    // "CPL1" | u32 slots | per slot: u32 len, folder | u8 kind (0 none, 1 chunk, 2 params) | u32 len | data
    void saveExtraState(std::vector<uint8_t>& out) override
    {
        std::lock_guard<std::mutex> lk(uiMutex_);
        auto putU32 = [&out](uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back((uint8_t)(v >> (8 * i))); };
        auto putStr = [&](const std::string& s) { putU32((uint32_t)s.size()); out.insert(out.end(), s.begin(), s.end()); };
        out.push_back('C'); out.push_back('P'); out.push_back('L'); out.push_back('1');
        putU32(kSlots);
        for (int s = 0; s < kSlots; ++s)
        {
            Slot& sl = slots_[s];
            Hosted* h = sl.ui;
            if (!h)
            {
                putStr(sl.missingFolder);   // a plugin that is missing here is kept, so saving again does not lose it
                out.push_back(sl.missingState.empty() ? 0 : sl.missingKind);
                putU32((uint32_t)sl.missingState.size());
                out.insert(out.end(), sl.missingState.begin(), sl.missingState.end());
                continue;
            }
            putStr(plugins_[(size_t)h->pluginIndex - 1].folder);
            if (h->fx->flags & effFlagsProgramChunks)
            {
                void* data = nullptr;
                const VstIntPtr len = h->fx->dispatcher(h->fx, effGetChunk, 0, 0, &data, 0.0f);
                if (data && len > 0 && len < 64 * 1024 * 1024)
                {
                    out.push_back(1);
                    putU32((uint32_t)len);
                    const uint8_t* b = static_cast<const uint8_t*>(data);
                    out.insert(out.end(), b, b + len);
                    continue;
                }
            }
            out.push_back(2);
            putU32((uint32_t)(h->fx->numParams * 4));
            for (int i = 0; i < h->fx->numParams; ++i)
            {
                const float v = h->fx->getParameter(h->fx, i);
                uint32_t bits; std::memcpy(&bits, &v, 4); putU32(bits);
            }
        }
    }

    void loadExtraState(const uint8_t* data, size_t size) override
    {
        if (size < 8 || std::memcmp(data, "CPL1", 4) != 0) return;
        restoring_.store(true);
        size_t pos = 4;
        auto getU32 = [&](uint32_t& v) { if (pos + 4 > size) return false; v = 0; for (int i = 0; i < 4; ++i) v |= (uint32_t)data[pos + (size_t)i] << (8 * i); pos += 4; return true; };
        uint32_t n = 0;
        if (getU32(n))
        {
            std::lock_guard<std::mutex> loadLock(loaderMutex_);
            for (uint32_t s = 0; s < n && s < (uint32_t)kSlots; ++s)
            {
                uint32_t len = 0;
                if (!getU32(len) || pos + len > size) break;
                const std::string folder(reinterpret_cast<const char*>(data + pos), len); pos += len;
                if (pos >= size) break;
                const uint8_t kind = data[pos++];
                uint32_t slen = 0;
                if (!getU32(slen) || pos + slen > size) break;
                const std::vector<uint8_t> st(data + pos, data + pos + slen); pos += slen;

                Slot& sl = slots_[s];
                if (folder.empty())
                {
                    std::lock_guard<std::mutex> lk(uiMutex_);   // nothing saved here: the restored picker value rules
                    sl.missingFolder.clear();
                    sl.missingState.clear();
                    continue;
                }
                int index = 0;
                for (size_t i = 0; i < plugins_.size(); ++i) if (plugins_[i].folder == folder) { index = (int)i + 1; break; }
                {
                    std::lock_guard<std::mutex> lk(uiMutex_);
                    sl.missingFolder = (index == 0) ? folder : std::string();
                    sl.missingKind = kind;
                    sl.missingState = (index == 0) ? st : std::vector<uint8_t>();
                }
                setNormalised(slotParam((int)s, spPlugin), pickerValueOf(index));
                if (index > 0) alsa_.beforeLoad((int)s);
                Hosted* h = index > 0 ? load((int)s, index) : nullptr;
                if (h && kind == 1 && !st.empty())
                    h->fx->dispatcher(h->fx, effSetChunk, 0, (VstIntPtr)st.size(), const_cast<uint8_t*>(st.data()), 0.0f);
                else if (h && kind == 2)
                    for (int i = 0; i < h->fx->numParams && (size_t)(i * 4 + 4) <= st.size(); ++i)
                    {
                        float v; std::memcpy(&v, st.data() + i * 4, 4);
                        h->fx->setParameter(h->fx, i, v);
                    }
                install((int)s, h, index);
                alsa_.setSlot((int)s, h ? plugins_[(size_t)index - 1].name : std::string());
                sl.configDirty.store(false, std::memory_order_release);
            }
        }
        for (int s = 0; s < kSlots; ++s) { scanPresets(s, true); refreshProxies(s); syncPreset(s); syncPanel(s); }
        displayUpdatePending_.store(true, std::memory_order_release);
        restoring_.store(false);
    }

    // ----- called by the hosted plugins (see hostCallback) ---------------------------------
    VstIntPtr fromHosted(Hosted* h, VstInt32 opcode, VstInt32 index, VstIntPtr value, void* ptr, float opt)
    {
        switch (opcode)
        {
            case audioMasterGetTime:
                // Hosted plugins follow the MPC's tempo and transport.
                if (host_ && effect_) return host_(effect_, audioMasterGetTime, 0, value, nullptr, 0.0f);
                return 0;
            case audioMasterProcessEvents:
            {
                if (!h || !ptr) return 0;
                const VstEvents* evs = static_cast<const VstEvents*>(ptr);
                for (int i = 0; i < evs->numEvents && h->numCaptured < kMaxEvents; ++i)
                {
                    const VstEvent* ev = evs->events[i];
                    if (!ev || ev->type != kVstMidiType) continue;
                    const VstMidiEvent* me = reinterpret_cast<const VstMidiEvent*>(ev);
                    mpc::MidiEvent& e = h->captured[h->numCaptured++];
                    e.sampleOffset = me->deltaFrames < 0 ? 0 : me->deltaFrames;
                    e.data[0] = (uint8_t)me->midiData[0]; e.data[1] = (uint8_t)me->midiData[1]; e.data[2] = (uint8_t)me->midiData[2];
                    const uint8_t hi = e.data[0] & 0xF0;
                    e.size = (hi == 0xC0 || hi == 0xD0) ? 2 : 3;
                }
                return 1;
            }
            case audioMasterAutomate:
                // The plugin moved one of its own values (a preset load, a lit tile, a readout): mirror it on the
                // proxy and tell the MPC from process(), so the panel follows.
                if (h && index >= 0 && index < kProxies && h == slots_[h->slot].ui)
                {
                    const int pi = proxyParam(h->slot, index);
                    tlQuiet_ = true;
                    setNormalised(pi, opt);
                    tlQuiet_ = false;
                    markAutomate(pi);
                }
                return 0;
            case audioMasterUpdateDisplay:
                // Names or texts changed: re-read everything on the worker, then ask the MPC to redraw.
                if (h) slots_[h->slot].configDirty.store(true, std::memory_order_release);
                return 1;
            case audioMasterGetSampleRate: return (VstIntPtr)sr_.load();
            case audioMasterGetBlockSize: return block_.load();
            default: return 0;
        }
    }

private:
    struct HeldNotes
    {
        uint8_t ch[256], note[256];
        int count = 0;
        void clear() { count = 0; }
        void add(int c, int nn) { if (count < 256) { ch[count] = (uint8_t)c; note[count] = (uint8_t)nn; ++count; } }
        void release(int c, int nn)
        {
            for (int i = 0; i < count; ++i)
                if (ch[i] == c && note[i] == nn) { --count; ch[i] = ch[count]; note[i] = note[count]; return; }
        }
    };

    struct Slot
    {
        std::atomic<Hosted*> active{nullptr};    // owned by the audio thread
        std::atomic<Hosted*> pending{nullptr};   // loaded, waiting for the audio thread
        std::atomic<Hosted*> retired{nullptr};   // dropped by the audio thread, waiting to be freed
        std::atomic<bool> clearRequested{false}; // the user picked "None"
        Hosted* ui = nullptr;                    // newest instance, for UI-thread queries (uiMutex_)
        int loadedIndex = 0;                     // plugin index of `ui` (loaderMutex_)
        std::atomic<bool> configDirty{false};
        std::atomic<long long> pickerMovedAt{0}; // last turn of the picker (any thread)
        std::atomic<bool> presetWanted{false};   // the user turned the Preset knob
        std::vector<xpl::Entry> presetFiles;     // the loaded plugin's .xpl presets, if it has no programs (uiMutex_)
        int presetFileIndex = 0;                 // the .xpl last loaded (uiMutex_)
        std::atomic<uint32_t> proxyDirty[kProxies / 32] = {};
        std::atomic<bool> proxySyncing{false};
        std::atomic<int> favoriteWanted{-1};     // the user tapped Favorite: 1 add, 0 remove
        std::atomic<bool> panelTouched{false};   // the user turned the (read-only) Panel status
        std::vector<std::string> proxyName = std::vector<std::string>(kProxies);   // uiMutex_
        std::string favoriteText = "-";          // uiMutex_
        std::string favoriteNote;                // why the last tap did nothing (uiMutex_)

        std::string missingFolder;               // a plugin saved in the project but not installed (uiMutex_)
        uint8_t missingKind = 0;
        std::vector<uint8_t> missingState;

        // audio thread only
        mpc::MidiEvent curOut[kMaxEvents];
        mpc::MidiEvent in[kMaxEvents];
        int curCount = 0;
        HeldNotes held;
        bool notesOffPending = false;
        float gainL = -1.0f, gainR = -1.0f;
    };

    static constexpr int kAutomateWords = (kNumParams + 31) / 32;
    static thread_local bool tlQuiet_;

    static long long nowMs()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    void markAutomate(int i) { automatePending_[i / 32].fetch_or(1u << (i % 32), std::memory_order_acq_rel); }

    // Run one slot: feed it `a` (pads) and `b` (the sequencer's notes), mix its audio, capture its MIDI out.
    void runSlot(int s, const mpc::MidiEvent* a, int na, const mpc::MidiEvent* b, int nb, float* outL, float* outR, int n)
    {
        Slot& sl = slots_[s];
        Hosted* h = sl.active.load(std::memory_order_acquire);
        if (!h)
        {
            sl.held.clear(); sl.notesOffPending = false;
            for (mpc::MidiEvent stale; alsa_.pop(s, stale);) {}
            return;
        }

        for (mpc::MidiEvent e; sl.curCount < kMaxEvents && alsa_.pop(s, e);) sl.curOut[sl.curCount++] = e;   // its ALSA port

        int numIn = 0;
        if (sl.notesOffPending)
        {
            for (int i = 0; i < sl.held.count && numIn < kMaxEvents; ++i)
                sl.in[numIn++] = mpc::MidiEvent::noteOff(sl.held.ch[i], sl.held.note[i], 0);
            sl.held.clear();
            sl.notesOffPending = false;
        }
        // merge the two sources in time order
        int ia = 0, ib = 0;
        while ((ia < na || ib < nb) && numIn < kMaxEvents)
        {
            const bool takeA = ib >= nb || (ia < na && a[ia].sampleOffset <= b[ib].sampleOffset);
            mpc::MidiEvent e = takeA ? a[ia++] : b[ib++];
            if (e.sampleOffset >= n) e.sampleOffset = n - 1;
            if (e.sampleOffset < 0) e.sampleOffset = 0;
            if (e.isNoteOn()) sl.held.add(e.channel(), e.note());
            else if (e.isNoteOff()) sl.held.release(e.channel(), e.note());
            sl.in[numIn++] = e;
        }

        const float lvl = getBool(slotParam(s, spMute)) ? 0.0f : dbToGain(get(slotParam(s, spLevel)));
        if (sl.gainL < 0.0f) { sl.gainL = lvl; sl.gainR = lvl; }

        int evIndex = 0;
        for (int start = 0; start < n; start += kChunkFrames)
        {
            const int len = (n - start) < kChunkFrames ? (n - start) : kChunkFrames;
            VstEvents* evs = reinterpret_cast<VstEvents*>(h->inStorage);
            VstEvent** evPtrs = reinterpret_cast<VstEvent**>(evs->events);
            int count = 0;
            while (evIndex < numIn && sl.in[evIndex].sampleOffset < start + len && count < kMaxEvents)
            {
                const mpc::MidiEvent& e = sl.in[evIndex++];
                VstMidiEvent& me = h->inEvents[count];
                std::memset(&me, 0, sizeof(me));
                me.type = kVstMidiType;
                me.byteSize = sizeof(VstMidiEvent);
                me.deltaFrames = e.sampleOffset - start < 0 ? 0 : e.sampleOffset - start;
                me.midiData[0] = (char)e.data[0]; me.midiData[1] = (char)e.data[1]; me.midiData[2] = (char)e.data[2];
                evPtrs[count++] = reinterpret_cast<VstEvent*>(&me);
            }
            evs->numEvents = count;
            evs->reserved = 0;
            h->fx->dispatcher(h->fx, effProcessEvents, 0, 0, evs, 0.0f);

            for (int c = 0; c < h->numOutputs && c < kMaxChannels; ++c) std::memset(h->outs[c], 0, sizeof(float) * (size_t)len);
            h->numCaptured = 0;
            h->fx->processReplacing(h->fx, h->ins, h->outs, len);

            for (int i = 0; i < h->numCaptured && sl.curCount < kMaxEvents; ++i)
            {
                mpc::MidiEvent e = h->captured[i];
                e.sampleOffset = mpc::clamp(e.sampleOffset + start, 0, n - 1);
                sl.curOut[sl.curCount++] = e;
            }

            if (h->numOutputs > 0)   // mono plugins go to both sides
            {
                const float* l = h->outs[0];
                const float* r = h->numOutputs > 1 ? h->outs[1] : h->outs[0];
                for (int i = 0; i < len; ++i)
                {
                    sl.gainL += 0.002f * (lvl - sl.gainL);
                    outL[start + i] += l[i] * sl.gainL;
                    if (outR) outR[start + i] += r[i] * sl.gainL;
                }
            }
        }
        for (int i = 1; i < sl.curCount; ++i)   // keep the captured MIDI in time order
        {
            const mpc::MidiEvent key = sl.curOut[i]; int j = i - 1;
            while (j >= 0 && sl.curOut[j].sampleOffset > key.sampleOffset) { sl.curOut[j + 1] = sl.curOut[j]; --j; }
            sl.curOut[j + 1] = key;
        }
    }

    // Picker value (0..1) <-> 1-based index into plugins_ (0 = None).
    int pluginIndexOf(float v) const
    {
        const int n = (int)plugins_.size();
        return n == 0 ? 0 : mpc::clamp((int)std::lround(mpc::clamp(v, 0.0f, 1.0f) * (float)n), 0, n);
    }
    float pickerValueOf(int index) const
    {
        const int n = (int)plugins_.size();
        return n == 0 ? 0.0f : mpc::clamp((float)index / (float)n, 0.0f, 1.0f);
    }
    static int panelOf(float v) { return mpc::clamp((int)std::lround(mpc::clamp(v, 0.0f, 1.0f) * (kPanelSteps - 1)), 0, kPanelSteps - 1); }
    static float panelValueOf(int p) { return (float)p / (float)(kPanelSteps - 1); }

    std::string innerText(int index, int opcode)
    {
        const int s = (index - kProxyBase) / kProxies, k = (index - kProxyBase) % kProxies;
        std::lock_guard<std::mutex> lk(uiMutex_);
        Hosted* h = slots_[s].ui;
        if (!h || k >= h->fx->numParams) return std::string();
        char buf[256] = {0};
        h->fx->dispatcher(h->fx, opcode, k, 0, buf, 0.0f);
        buf[63] = 0;
        return std::string(buf);
    }

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "Coupler";
        info.vendor       = "deltaphoenix78";   // must match plugin.json "manufacturer"
        info.uniqueId     = MPC_FOURCC('D', 'p', 'C', 'p');
        info.version      = 2200;
        info.isInstrument = true;
        info.numInputs    = 0;
        info.numOutputs   = 2;
        info.tailSamples  = 0;
        return info;
    }

    static VstIntPtr hostCallback(AEffect* effect, VstInt32 opcode, VstInt32 index, VstIntPtr value, void* ptr, float opt);

    // ----- loading ----------------------------------------------------------------------
    Hosted* load(int slot, int pluginIndex)
    {
#if defined(_WIN32)
        (void)slot; (void)pluginIndex;
        return nullptr;
#else
        if (pluginIndex <= 0 || pluginIndex > (int)plugins_.size()) return nullptr;
        const PluginEntry& pe = plugins_[(size_t)pluginIndex - 1];
        void* lib = dlopen(pe.binary.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!lib) { mpc::log("Coupler: cannot load %s: %s", pe.binary.c_str(), dlerror()); return nullptr; }
        typedef AEffect* (*MainProc)(audioMasterCallback);
        MainProc mainProc = reinterpret_cast<MainProc>(dlsym(lib, "VSTPluginMain"));
        if (!mainProc) { dlclose(lib); return nullptr; }
        Hosted* h = new Hosted();
        h->owner = this; h->slot = slot; h->pluginIndex = pluginIndex; h->lib = lib;
        constructing_ = h;                       // lets the callback find us before fx->user is set
        AEffect* fx = mainProc(&Coupler::hostCallback);
        constructing_ = nullptr;
        if (!fx || fx->magic != kEffectMagic || !fx->processReplacing || !fx->dispatcher)
        {
            mpc::log("Coupler: %s is not a usable plugin", pe.binary.c_str());
            delete h; dlclose(lib); return nullptr;
        }
        fx->user = h;
        h->fx = fx;
        h->numInputs = fx->numInputs < 0 ? 0 : fx->numInputs;
        h->numOutputs = fx->numOutputs < 0 ? 0 : fx->numOutputs;
        if (h->numOutputs > kMaxChannels || h->numInputs > kMaxChannels)   // it would write past our buffers
        {
            mpc::log("Coupler: %s has too many channels (%d in, %d out)", pe.binary.c_str(), h->numInputs, h->numOutputs);
            fx->dispatcher(fx, effClose, 0, 0, nullptr, 0.0f);
            delete h; dlclose(lib); return nullptr;
        }
        h->storage.assign((size_t)kMaxChannels * 2 * kChunkFrames, 0.0f);
        for (int c = 0; c < kMaxChannels; ++c)
        {
            h->outs[c] = h->storage.data() + (size_t)c * kChunkFrames;
            h->ins[c] = h->storage.data() + (size_t)(kMaxChannels + c) * kChunkFrames;   // always silent
        }
        fx->dispatcher(fx, effOpen, 0, 0, nullptr, 0.0f);
        configure(h, false);
        return h;
#endif
    }

    void configure(Hosted* h, bool again)
    {
        AEffect* fx = h->fx;
        if (again)
        {
            fx->dispatcher(fx, effStopProcess, 0, 0, nullptr, 0.0f);
            fx->dispatcher(fx, effMainsChanged, 0, 0, nullptr, 0.0f);
        }
        fx->dispatcher(fx, effSetSampleRate, 0, 0, nullptr, sr_.load());
        fx->dispatcher(fx, effSetBlockSize, 0, block_.load(), nullptr, 0.0f);
        fx->dispatcher(fx, effMainsChanged, 0, 1, nullptr, 0.0f);
        fx->dispatcher(fx, effStartProcess, 0, 0, nullptr, 0.0f);
    }

    void unload(Hosted* h)
    {
        if (!h) return;
#if !defined(_WIN32)
        if (h->fx)
        {
            h->fx->dispatcher(h->fx, effStopProcess, 0, 0, nullptr, 0.0f);
            h->fx->dispatcher(h->fx, effMainsChanged, 0, 0, nullptr, 0.0f);
            h->fx->dispatcher(h->fx, effClose, 0, 0, nullptr, 0.0f);   // the plugin deletes itself here
        }
        if (h->lib) dlclose(h->lib);
#endif
        delete h;
    }

    void install(int s, Hosted* h, int index)
    {
        Slot& sl = slots_[s];
        std::lock_guard<std::mutex> lk(uiMutex_);
        sl.ui = h;
        sl.loadedIndex = index;
        sl.clearRequested.store(h == nullptr, std::memory_order_release);
        Hosted* stale = sl.pending.exchange(h, std::memory_order_acq_rel);   // never reached the audio thread
        if (stale) unload(stale);
    }

    // Copy the hosted plugin's names and values into the slot's proxies (not the audio thread).
    void refreshProxies(int s)
    {
        Slot& sl = slots_[s];
        std::lock_guard<std::mutex> lk(uiMutex_);
        Hosted* h = sl.ui;
        sl.proxySyncing.store(true, std::memory_order_release);
        const int np = h ? (h->fx->numParams < kProxies ? h->fx->numParams : kProxies) : 0;
        for (int k = 0; k < kProxies; ++k)
        {
            std::string name;    // empty: the generic knob for it hides (HideOnInvalidName)
            float v = 0.0f;
            if (k < np)
            {
                char buf[256] = {0};
                h->fx->dispatcher(h->fx, effGetParamName, k, 0, buf, 0.0f);
                buf[63] = 0;
                name = buf[0] ? buf : ("P" + std::to_string(k + 1));
                v = h->fx->getParameter(h->fx, k);
            }
            sl.proxyName[(size_t)k] = name;
            const int pi = proxyParam(s, k);
            if (std::fabs(getNormalised(pi) - v) > 1e-6f)
            {
                tlQuiet_ = true;
                setNormalised(pi, v);
                tlQuiet_ = false;
                markAutomate(pi);
            }
        }
        for (auto& w : sl.proxyDirty) w.store(0, std::memory_order_release);   // the values just came from the plugin
        sl.proxySyncing.store(false, std::memory_order_release);
    }

    std::string loadedFolder(int s)
    {
        std::lock_guard<std::mutex> lk(uiMutex_);
        const Hosted* h = slots_[s].ui;
        return h ? plugins_[(size_t)h->pluginIndex - 1].folder : std::string();
    }

    // Which panel shows for the loaded plugin, and what the Favorite switch says about it.
    void syncPanel(int s)
    {
        const std::string folder = loadedFolder(s);
        Favorites now, session;
        { std::lock_guard<std::mutex> lk(favMutex_); now = favorites_; }
        { std::lock_guard<std::mutex> lk(gSessionMutex); session = gSessionFavorites; }
        const int shown = session.find(s, folder);           // in the skin the MPC is showing
        const int wanted = now.find(s, folder);
        const int p = (shown && shown == wanted) ? shown : 0;
        std::string text = wanted ? (p ? "Own panel" : "Own panel after restart") : (shown ? "Knobs after restart" : "Knobs");
        if (folder.empty()) text = "-";
        {
            std::lock_guard<std::mutex> lk(uiMutex_);
            if (!slots_[s].favoriteNote.empty() && !folder.empty() && !wanted) text = slots_[s].favoriteNote;
            slots_[s].favoriteNote.clear();
            slots_[s].favoriteText = text;
        }
        tlQuiet_ = true;
        setNormalised(slotParam(s, spPanel), panelValueOf(p));
        setNormalised(slotParam(s, spFavorite), wanted ? 1.0f : 0.0f);
        tlQuiet_ = false;
        markAutomate(slotParam(s, spPanel));
        markAutomate(slotParam(s, spFavorite));
        displayUpdatePending_.store(true, std::memory_order_release);
    }

    // ----- presets: the hosted plugin's programs, or its .xpl files ------------------------------
    // A plugin with VST programs steps through those; one without (most SDK plugins ship .xpl files instead) steps
    // through the files in its Presets/ folder, loaded with effSetChunk the way the MPC loads them.
    static int programCount(Hosted* h) { return (h && h->fx && h->fx->numPrograms > 1) ? h->fx->numPrograms : 0; }
    int presetCount(int s, Hosted* h) const   // uiMutex_
    {
        const int n = programCount(h);
        return n > 1 ? n : (h ? (int)slots_[s].presetFiles.size() : 0);
    }
    static int presetIndexOf(float v, int n) { return n <= 1 ? 0 : mpc::clamp((int)std::lround(mpc::clamp(v, 0.0f, 1.0f) * (float)(n - 1)), 0, n - 1); }
    static float presetValueOf(int i, int n) { return n <= 1 ? 0.0f : mpc::clamp((float)i / (float)(n - 1), 0.0f, 1.0f); }

    std::string presetText(int s, float v)
    {
        std::lock_guard<std::mutex> lk(uiMutex_);
        Hosted* h = slots_[s].ui;
        if (!h) return "-";
        const int n = presetCount(s, h);
        if (n < 1 || (n == 1 && programCount(h) > 1)) return "No presets";
        const int i = presetIndexOf(v, n);
        char buf[256] = {0};
        if (programCount(h) > 1)
        {
            if (!h->fx->dispatcher(h->fx, effGetProgramNameIndexed, i, -1, buf, 0.0f) || !buf[0])
                std::snprintf(buf, sizeof(buf), "Preset %d", i + 1);
            buf[63] = 0;
            return std::to_string(i + 1) + " " + buf;
        }
        return std::to_string(i + 1) + " " + slots_[s].presetFiles[(size_t)i].name;
    }

    // A new plugin in slot s (worker / project load): read its preset files.
    // keep: a project load, where the saved Preset knob says which file the restored state came from.
    void scanPresets(int s, bool keep = false)
    {
        std::vector<xpl::Entry> files;
        int idx = -1;
        {
            std::lock_guard<std::mutex> lk(uiMutex_);
            Hosted* h = slots_[s].ui;
            if (h && programCount(h) <= 1) idx = h->pluginIndex;
        }
        if (idx > 0) files = xpl::list(plugins_[(size_t)idx - 1].dir);
        std::lock_guard<std::mutex> lk(uiMutex_);
        slots_[s].presetFiles.swap(files);
        slots_[s].presetFileIndex = keep ? presetIndexOf(getNormalised(kPresetBase + s), (int)slots_[s].presetFiles.size()) : 0;
    }

    // The Preset knob moved (worker): switch the hosted plugin's program or load the chosen file.
    void applyPreset(int s)
    {
        bool changed = false;
        {
            std::lock_guard<std::mutex> lk(uiMutex_);
            Slot& sl = slots_[s];
            Hosted* h = sl.ui;
            const int n = presetCount(s, h);
            if (h && n >= 1)
            {
                const int want = presetIndexOf(getNormalised(kPresetBase + s), n);
                if (programCount(h) > 1)
                {
                    if ((int)h->fx->dispatcher(h->fx, effGetProgram, 0, 0, nullptr, 0.0f) != want)
                    {
                        h->fx->dispatcher(h->fx, effBeginSetProgram, 0, 0, nullptr, 0.0f);
                        h->fx->dispatcher(h->fx, effSetProgram, 0, want, nullptr, 0.0f);
                        h->fx->dispatcher(h->fx, effEndSetProgram, 0, 0, nullptr, 0.0f);
                        changed = true;
                    }
                }
                else if (want != sl.presetFileIndex)
                {
                    xpl::State st = xpl::read(sl.presetFiles[(size_t)want].path);
                    if ((st.kind == xpl::State::BankChunk || st.kind == xpl::State::ProgramChunk) && (h->fx->flags & effFlagsProgramChunks))
                        h->fx->dispatcher(h->fx, effSetChunk, st.kind == xpl::State::ProgramChunk ? 1 : 0, (VstIntPtr)st.chunk.size(),
                                          st.chunk.data(), 0.0f);
                    else if (st.kind == xpl::State::Values)
                        for (size_t k = 0; k < st.values.size() && (int)k < h->fx->numParams; ++k) h->fx->setParameter(h->fx, (int)k, st.values[k]);
                    else
                        mpc::log("Coupler: cannot load preset %s", sl.presetFiles[(size_t)want].path.c_str());
                    sl.presetFileIndex = want;
                    changed = true;
                }
            }
        }
        if (changed) refreshProxies(s);
        displayUpdatePending_.store(true, std::memory_order_release);
    }

    // Put the Preset knob where the hosted plugin is (after a load, or a program change it made itself).
    void syncPreset(int s)
    {
        float v = 0.0f;
        {
            std::lock_guard<std::mutex> lk(uiMutex_);
            Hosted* h = slots_[s].ui;
            const int n = presetCount(s, h);
            if (programCount(h) > 1) v = presetValueOf((int)h->fx->dispatcher(h->fx, effGetProgram, 0, 0, nullptr, 0.0f), n);
            else v = presetValueOf(slots_[s].presetFileIndex, n);
        }
        const int pi = kPresetBase + s;
        if (std::fabs(getNormalised(pi) - v) > 1e-6f)
        {
            tlQuiet_ = true;
            setNormalised(pi, v);
            tlQuiet_ = false;
            markAutomate(pi);
        }
    }

    // ----- favorites and the skin ------------------------------------------------------------
    std::string favoritesPath() const { return own_ + "/favorites.txt"; }

    void loadFavorites(Favorites& f) const
    {
        f = Favorites();
        std::string text;
        if (own_.empty() || !skin::readText(favoritesPath(), text)) return;
        size_t pos = 0;
        while (pos < text.size())
        {
            size_t eol = text.find('\n', pos);
            if (eol == std::string::npos) eol = text.size();
            const std::string line = text.substr(pos, eol - pos);
            pos = eol + 1;
            // "seq 3 <folder>"
            const size_t a = line.find(' '), b = a == std::string::npos ? a : line.find(' ', a + 1);
            if (b == std::string::npos) continue;
            const std::string kind = line.substr(0, a);
            const int p = std::atoi(line.substr(a + 1, b - a - 1).c_str());
            const int s = kind == "seq" ? 0 : kind == "snd" ? 1 : -1;
            if (s < 0 || p < 1 || p > kMaxFavorites) continue;
            f.at[s][p] = line.substr(b + 1);
        }
    }

    bool saveFavorites(const Favorites& f) const
    {
        std::string text = "# Coupler favorites: slot, panel position, plugin folder. Changes show after an MPC restart.\n";
        for (int s = 0; s < kSlots; ++s)
            for (int p = 1; p <= kMaxFavorites; ++p)
                if (!f.at[s][p].empty()) text += std::string(kSlotId[s]) + " " + std::to_string(p) + " " + f.at[s][p] + "\n";
        return writeAtomically(favoritesPath(), text);
    }

    static bool writeAtomically(const std::string& path, const std::string& text)
    {
        const std::string tmp = path + ".tmp";
        FILE* f = std::fopen(tmp.c_str(), "wb");
        if (!f) return false;
        const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
        std::fclose(f);
        if (!ok || std::rename(tmp.c_str(), path.c_str()) != 0) { std::remove(tmp.c_str()); return false; }
        return true;
    }

    const PluginEntry* entryFor(const std::string& folder) const
    {
        for (const PluginEntry& e : plugins_) if (e.folder == folder) return &e;
        return nullptr;
    }

    // Decoded size (width x height x 4) of every picture in a skin folder, in MB: what the MPC keeps in memory.
    static double artMB(const std::string& dir, int depth = 0)
    {
        double total = 0.0;
#if !defined(_WIN32)
        DIR* d = opendir(dir.c_str());
        if (!d) return 0.0;
        while (dirent* e = readdir(d))
        {
            const std::string name = e->d_name;
            if (name.empty() || name[0] == '.' || name == "browser_images") continue;
            const std::string path = dir + "/" + name;
            struct stat st;
            if (stat(path.c_str(), &st) != 0) continue;
            if (S_ISDIR(st.st_mode)) { if (depth < 3) total += artMB(path, depth + 1); continue; }
            if (!skin::endsWithImageExt(name)) continue;
            FILE* f = std::fopen(path.c_str(), "rb");
            if (!f) continue;
            unsigned char h[64 * 1024];
            const size_t n = std::fread(h, 1, sizeof h, f);
            std::fclose(f);
            unsigned w = 0, ht = 0;
            if (n >= 24 && h[0] == 0x89 && h[1] == 'P') { w = (h[16] << 24) | (h[17] << 16) | (h[18] << 8) | h[19]; ht = (h[20] << 24) | (h[21] << 16) | (h[22] << 8) | h[23]; }
            else if (n >= 4 && h[0] == 0xFF && h[1] == 0xD8)   // JPEG: find a start-of-frame marker
                for (size_t i = 2; i + 9 < n;)
                {
                    if (h[i] != 0xFF) { ++i; continue; }
                    const unsigned m = h[i + 1], len = (h[i + 2] << 8) | h[i + 3];
                    if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) { ht = (h[i + 5] << 8) | h[i + 6]; w = (h[i + 7] << 8) | h[i + 8]; break; }
                    i += 2 + len;
                }
            else { total += (double)st.st_size * 4.0 / 1e6; continue; }   // unknown: guess generously
            total += (double)w * (double)ht * 4.0 / 1e6;
        }
        closedir(d);
#else
        (void)dir; (void)depth;
#endif
        return total;
    }

    double artFor(const std::string& folder)
    {
        auto it = artCache_.find(folder);
        if (it != artCache_.end()) return it->second;
        const PluginEntry* e = entryFor(folder);
        const double mb = e ? artMB(e->dir + "/Plugin Skins") : 0.0;
        artCache_[folder] = mb;
        return mb;
    }

    // Build TUI.json (and Q-Links.json) from the shipped skin plus the favorites' panels. Returns false on failure.
    bool writeSkin()
    {
        if (own_.empty()) return false;
        const std::string skins = own_ + "/Plugin Skins";
        std::string current, baseText, qText;
        skin::readText(skins + "/TUI.json", current);
        // A skin with the GEN tab is the one the build made (a fresh install or update): keep it as the base.
        if (current.find("\"tabName\":\"GEN\"") != std::string::npos || current.find("\"tabName\": \"GEN\"") != std::string::npos)
        {
            writeAtomically(skins + "/TUI.base.json", current);
            if (skin::readText(skins + "/Q-Links.json", qText)) writeAtomically(skins + "/Q-Links.base.json", qText);
        }
        if (!skin::readText(skins + "/TUI.base.json", baseText)) return false;
        skin::readText(skins + "/Q-Links.base.json", qText);

        json::Value base, qBase;
        if (!json::parse(baseText, base)) return false;
        json::Value* pd = base.get("pageData");
        json::Value* tabs = pd ? pd->get("tabs") : nullptr;
        if (!tabs) return false;
        json::Value genericTemplate, genericBounds;   // the GEN page and its Q-Link rectangles
        bool haveTemplate = false;
        int genericTab = -1;
        for (size_t i = 0; i < tabs->items.size(); ++i)
        {
            json::Value& t = tabs->items[i];
            const json::Value* nm = t.get("tabName");
            if (nm && nm->text == "GEN" && t.get("componentDefinition"))
            {
                genericTemplate = *t.get("componentDefinition");
                if (const json::Value* qb = t.get("qlinkBoundsData")) genericBounds = *qb;
                haveTemplate = true;
                genericTab = (int)i;
            }
        }
        if (genericTab >= 0) tabs->items.erase(tabs->items.begin() + genericTab);

        Favorites fav;
        { std::lock_guard<std::mutex> lk(favMutex_); fav = favorites_; }

        // sources: every favorite of both slots (index = s * kMaxFavorites + p - 1)
        std::vector<skin::Source> sources;
        const std::string ownRoot = mpc::detail::parentOf(own_);
        for (int s = 0; s < kSlots; ++s)
            for (int p = 1; p <= kMaxFavorites; ++p)
            {
                skin::Source src;
                const PluginEntry* e = fav.at[s][p].empty() ? nullptr : entryFor(fav.at[s][p]);
                if (e)
                {
                    src.name = e->name;
                    src.skinDir = e->dir + "/Plugin Skins";
                    // relative paths are checked on the device; another drive needs the absolute path
                    src.imagePrefix = mpc::detail::parentOf(e->dir) == ownRoot ? "../../" + e->folder + "/Plugin Skins/" : src.skinDir + "/";
                }
                sources.push_back(src);
            }
        skin::Merger m;
        m.keepReplacements = false;   // proxies serve many plugins: always show the loaded plugin's own value text
        skin::Stats st;
        if (!m.begin(base)) return false;
        m.load(sources, st);

        std::string qlinks;
        json::Value qOut;
        const bool haveQ = !qText.empty() && json::parse(qText, qBase);
        json::Value genericQ;   // the GEN tab's knob map, if any
        if (haveQ) qOut = qBase;
        json::Value* qMap = nullptr;
        if (haveQ)
            if (json::Value* sm = qOut.get("Screen Mode Q-Links"))
                if ((qMap = sm->get("map")))
                {
                    // the GEN tab was function key 2 (Tab 2) in the built skin: keep its map as the template, drop it
                    for (size_t i = 0; i < qMap->items.size(); ++i)
                        if (const json::Value* t = qMap->items[i].get("Tab"))
                            if (t->asInt() == 2) { genericQ = qMap->items[i]; qMap->items.erase(qMap->items.begin() + (long)i); break; }
                }

        for (int s = 0; s < kSlots; ++s)
        {
            skin::Slot sl;
            sl.letter = kSlotTab[s];
            sl.pickerParam = slotParam(s, spPanel);
            sl.pickerSteps = kPanelSteps;
            sl.stepOf.assign(sources.size(), 0);
            int pages = kGenericPages;
            for (int p = 1; p <= kMaxFavorites; ++p)
            {
                const size_t i = (size_t)(s * kMaxFavorites + p - 1);
                if (m.usable(i)) { sl.stepOf[i] = p; pages = std::max(pages, (int)m.pageCount(i)); }
            }
            pages = std::min(pages, kMaxPages);
            sl.paramBase = proxyParam(s, 0);
            sl.paramCount = kProxies;
            sl.fnKey = 1 + 2 * s;   // Sequencer F2 + F3, Sound Source F4 + F5
            if (haveTemplate)
            {
                sl.genericTemplate = &genericTemplate;
                sl.qlinkBounds = genericBounds.isArray() ? &genericBounds : nullptr;   // every page gets Q-Link groups
                sl.genericTemplateBase = proxyParam(0, 0);
                sl.genericStride = 16;
                sl.genericPages = kGenericPages;
                sl.genericEnable = "IndexedEnabling/0/" + std::to_string(kPanelSteps) + "/Parameter " + std::to_string(slotParam(s, spPanel)) +
                                   "|NonZero/Parameter " + std::to_string(slotParam(s, spPlugin));   // nothing while the slot is empty
            }
            m.addSlot(sl, s, pages, st);
            // Q-Links: each page's knobs follow the generic page's 16 proxies (a favorite's own knob map would
            // need per-plugin mapping, which a static Q-Links.json cannot do)
            if (qMap && genericQ.isObject())
                for (int k = 0; k < pages; ++k)
                {
                    json::Value e = genericQ;
                    if (json::Value* t = e.get("Tab")) t->text = std::to_string(2 + 2 * s + k / kSubTabs);
                    if (json::Value* t = e.get("SubTab")) t->text = std::to_string(k % kSubTabs + 1);
                    if (json::Value* ql = e.get("Q-Links"))
                        for (auto& kv : ql->members)
                        {
                            const long long v = kv.second.asInt(-1);
                            if (v >= 0) kv.second.text = std::to_string(v - proxyParam(0, 0) + proxyParam(s, 0) + (k < kGenericPages ? k * 16 : 0));
                        }
                    qMap->push(std::move(e));
                }
        }
        const std::string text = m.result();
        bool ok = true;
        if (text != current) ok = writeAtomically(skins + "/TUI.json", text);
        if (haveQ)
        {
            const std::string q = json::write(qOut);
            std::string qCurrent;
            skin::readText(skins + "/Q-Links.json", qCurrent);
            if (q != qCurrent) ok = writeAtomically(skins + "/Q-Links.json", q) && ok;
        }
        std::string report = std::string("Coupler ") + kVersionText + " skin: " + std::to_string(st.panels) + " panels, " +
                             std::to_string(st.pages) + " pages, " + std::to_string(text.size() / 1024) + " KB\n";
        for (const std::string& p : st.problems) report += "problem: " + p + "\n";
        writeAtomically(own_ + "/coupler-skin.txt", report);
        return ok;
    }

    // The user tapped Favorite on slot s (worker thread).
    void toggleFavorite(int s, bool add)
    {
        const std::string folder = loadedFolder(s);
        if (folder.empty()) { syncPanel(s); return; }
        Favorites fav, session;
        { std::lock_guard<std::mutex> lk(favMutex_); fav = favorites_; }
        { std::lock_guard<std::mutex> lk(gSessionMutex); session = gSessionFavorites; }
        std::string note;
        const int at = fav.find(s, folder);
        if (add && !at)
        {
            const PluginEntry* e = entryFor(folder);
            if (!e || !mpc::detail::fileExists(e->dir + "/Plugin Skins/TUI.json")) note = "No panel to show";
            else
            {
                // a free position that the skin in memory does not use for another plugin either
                int p = 0;
                for (int q = 1; q <= kMaxFavorites && !p; ++q)
                    if (fav.at[s][q].empty() && (session.at[s][q].empty() || session.at[s][q] == folder)) p = q;
                const int was = session.find(s, folder);
                if (was && fav.at[s][was].empty()) p = was;   // it is back where the MPC already shows it
                double mb = artFor(folder);
                std::set<std::string> counted = {folder};
                for (int t = 0; t < kSlots; ++t)
                    for (int q = 1; q <= kMaxFavorites; ++q)
                        if (!fav.at[t][q].empty() && counted.insert(fav.at[t][q]).second) mb += artFor(fav.at[t][q]);
                if (!p) note = "Full (8 favorites)";
                else if (mb > kArtBudgetMB) note = "Too much artwork";
                else fav.at[s][p] = folder;
            }
        }
        else if (!add && at) fav.at[s][at].clear();
        if (!(fav == favorites_))
        {
            { std::lock_guard<std::mutex> lk(favMutex_); favorites_ = fav; }
            saveFavorites(fav);
            writeSkin();
        }
        { std::lock_guard<std::mutex> lk(uiMutex_); slots_[s].favoriteNote = note; }
        syncPanel(s);
    }

    void workerLoop()
    {
        while (running_.load())
        {
            bool any = false;
            for (int s = 0; s < kSlots; ++s)
            {
                Slot& sl = slots_[s];
                if (Hosted* r = sl.retired.exchange(nullptr, std::memory_order_acq_rel))   // free what the audio thread let go
                {
                    std::lock_guard<std::mutex> lk(uiMutex_);
                    if (r != sl.ui) unload(r);
                }
                const int fw = sl.favoriteWanted.exchange(-1, std::memory_order_acq_rel);
                if (fw >= 0) toggleFavorite(s, fw == 1);
                if (sl.panelTouched.exchange(false, std::memory_order_acq_rel)) syncPanel(s);
                if (sl.presetWanted.exchange(false, std::memory_order_acq_rel))
                {
                    std::lock_guard<std::mutex> loadLock(loaderMutex_);
                    applyPreset(s);
                }
                if (!sl.configDirty.exchange(false, std::memory_order_acq_rel)) continue;
                std::lock_guard<std::mutex> loadLock(loaderMutex_);
                const int want = pluginIndexOf(getNormalised(slotParam(s, spPlugin)));
                const bool changed = want != sl.loadedIndex;
                if (changed && !restoring_.load() && nowMs() - sl.pickerMovedAt.load(std::memory_order_acquire) < kPickerSettleMs)
                {
                    // still turning: loading every plugin passed on the way made the knob choppy, so wait
                    sl.configDirty.store(true, std::memory_order_release);
                    continue;
                }
                if (changed)
                {
                    if (want > 0) alsa_.beforeLoad(s);
                    Hosted* h = want > 0 ? load(s, want) : nullptr;
                    {
                        std::lock_guard<std::mutex> lk(uiMutex_);
                        sl.missingFolder.clear();
                        sl.missingState.clear();
                    }
                    install(s, h, want);
                    alsa_.setSlot(s, h ? plugins_[(size_t)want - 1].name : std::string());
                }
                if (changed) scanPresets(s);
                refreshProxies(s);
                syncPreset(s);
                if (changed) syncPanel(s);
                any = true;
            }
            if (any) displayUpdatePending_.store(true, std::memory_order_release);
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
    }

    std::string own_;
    std::vector<PluginEntry> plugins_;
    std::mutex favMutex_;
    Favorites favorites_;                       // favMutex_
    std::map<std::string, double> artCache_;    // worker thread
    lanes::AlsaBridge alsa_;
    Slot slots_[kSlots];
    std::mutex uiMutex_;       // guards Slot::ui, proxy names, texts, freeing instances
    std::mutex loaderMutex_;   // one loader at a time (worker or project load)
    std::thread worker_;
    std::atomic<bool> running_{false}, restoring_{false};
    const long long bornAt_ = nowMs();
    std::atomic<float> sr_{44100.0f};
    std::atomic<int> block_{512};
    float masterGain_ = -1.0f;
    bool lastPadsToSound_ = false;
    std::atomic<bool> displayUpdatePending_{false};
    std::atomic<uint32_t> automatePending_[kAutomateWords] = {};
    int framesSinceDisplayUpdate_ = 1 << 20;
    static thread_local Hosted* constructing_;
};

thread_local Hosted* Coupler::constructing_ = nullptr;
thread_local bool Coupler::tlQuiet_ = false;

VstIntPtr Coupler::hostCallback(AEffect* effect, VstInt32 opcode, VstInt32 index, VstIntPtr value, void* ptr, float opt)
{
    Hosted* h = (effect && effect->user) ? static_cast<Hosted*>(effect->user) : constructing_;
    switch (opcode)
    {
        case audioMasterVersion: return 2400;
        case audioMasterCurrentId: return 0;
        case audioMasterIdle: return 0;
        case audioMasterGetVendorString: if (ptr) mpc::copyString(static_cast<char*>(ptr), 64, "deltaphoenix78"); return 1;
        case audioMasterGetProductString: if (ptr) mpc::copyString(static_cast<char*>(ptr), 64, "Coupler"); return 1;
        case audioMasterGetVendorVersion: return 2000;
        case audioMasterCanDo:
        {
            const char* s = static_cast<const char*>(ptr);
            if (!s) return 0;
            if (!std::strcmp(s, "sendVstEvents") || !std::strcmp(s, "sendVstMidiEvent") || !std::strcmp(s, "receiveVstEvents")
                || !std::strcmp(s, "receiveVstMidiEvent") || !std::strcmp(s, "sendVstTimeInfo"))
                return 1;
            return 0;
        }
        default: break;
    }
    if (!h || !h->owner) return 0;
    return h->owner->fromHosted(h, opcode, index, value, ptr, opt);
}

MPC_PLUGIN_ENTRY(Coupler)
