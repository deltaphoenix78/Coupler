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
//   Each slot's tabs (SEQ 1-8 on F2, SOUND 1-8 on F3) show the loaded plugin's own touch panel when it is one of the
//   slot's favorites, or 16 knobs per page that follow its parameters otherwise. The MPC reads a skin once per run,
//   and loading every installed panel froze it, so Coupler builds its skin (TUI.json) from the favorites only, up to
//   12 per slot and an artwork budget, and a new favorite's panel appears after the next MPC restart. Every hosted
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
#include "log_file.h"
#include "midi_fx.h"
#include "count_in.h"
#include "plugin_scan.h"
#include "skin_merge.h"
#include "xpl_preset.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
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

constexpr const char* kVersionText = "2.7.7";   // keep in step with plugin.json
constexpr int kSlots         = 2;       // 0 = Sequencer, 1 = Sound Source
constexpr int kProxies       = 1024;    // stand-ins per slot (Euclid's panel uses parameters up to 983)
// 2.4.1, appended: more proxies for the Sequencer (big sequencer panels: πClideaN 1126 of its 4096 parameters,
// Cadenza 1378, MPC CHORD TRACK 2 2554). None for the Sound Source yet: the MPC wants < 4096 parameters in all.
constexpr int kSeqExtra      = 1536;
constexpr int kProxyTotal    = kProxies + kSeqExtra;   // the most proxy numbers a slot has (array sizes)
inline int proxyTotal(int s) { return s == 0 ? kProxies + kSeqExtra : kProxies; }
constexpr int kMaxEvents     = 512;     // MIDI events per slot per block
constexpr int kChunkFrames   = 1024;    // hosted plugins never see bigger blocks than this
constexpr int kMaxChannels   = 32;      // hosted outputs we give buffers to (we mix the first 2; Sixteen04 has 24)
constexpr int kMaxFavorites  = 12;      // per slot (8 until 2.2.2; the 1200 MB artwork budget still caps them)
constexpr int kMaxChoices    = lanes::kMaxPlugins + 1;   // a picker's short list (favorites, or MIDI senders) + the loaded plugin
constexpr int kPanelSteps    = kMaxFavorites + 1;   // Panel parameter: 0 = generic knobs, 1..12 = favorite position
constexpr int kGenericPages  = 8;       // 16 knobs each
constexpr int kMaxPages      = 8;       // pages per slot on its own function key (these have Q-Link parameters)
constexpr int kMaxAllPages   = 16;      // 2.4.1: a favorite's pages 9-16 go on F5 (Sequencer) / F6 (Sound Source)
constexpr int kMaxTabs       = 32;      // the MPC's limit for one skin
constexpr int kPickerDetents = 32;      // a picker knob has at least about this many detents (short lists get several per choice)
constexpr int kPickerSettleMs = 2000;     // load a plugin only once the picker has rested this long (turning stays smooth)
constexpr double kArtBudgetMB = 1200.0;   // 400 until 2.5.2, 800 until 2.7.1 (his choice)

// ----- parameter layout (never reorder once projects exist) -------------------
enum SlotParam : int { spPlugin = 0, spLevel, spMute, spFavorite, spPanel, kParamsPerSlot };
enum : int
{
    kMaster = 0,                        // parameter 0 is nudged by the MPC on load: keep it harmless
    kSlotBase = 1,
    kPadsToSound = kSlotBase + kSlots * kParamsPerSlot,
    kProxyBase,
    kPresetBase = kProxyBase + kSlots * kProxies,   // 2.2: "Seq Preset", "Sound Preset" (the hosted plugin's programs)
    kQlBase = kPresetBase + kSlots,                 // 2.2.1: 16 Q-Link parameters per slot page (see QL below)
    kQlPerSlot = kMaxPages * 16,
    kClipMode = kQlBase + kSlots * kQlPerSlot,      // 2.3: Live / Record / Play (recording the sequencer as a clip)
    kFavOnlyBase,                                   // 2.4: "Seq Favorites Only", "Sound Favorites Only"
    kSendSeq = kFavOnlyBase + kSlots,               // 2.4: "Send Seq to MPC" (Coupler Seq Out; Record sends anyway)
    kSeqOutStatus,                                  // 2.4: set by Coupler: is the MPC listening to Coupler Seq Out?
    kExtraBase,                                     // 2.4.1: proxies 1024..1791 of each slot
    kLockBase = kExtraBase + kSeqExtra,             // 2.5: "Seq Lock", "Sound Lock" (the picker can't change the plugin)
    kSeqList = kLockBase + kSlots,                  // 2.5: Sequencer picker lists "Sequencers" (MIDI senders) or "All"
    kSndList,                                       // 2.6.1: Sound Source picker lists "All Plugins" or hides MIDI senders
    kFxBase,                                        // 2.7: MIDI effects on the sequencer's notes (see midi_fx.h)
    kFxOn = kFxBase, kFxChance, kFxHumTime, kFxHumVel, kFxScale, kFxRoot, kFxOctChance, kFxOctRange,
    kFxChord, kFxVoicing, kFxStrum, kFxInput, kFxRatchet, kFxRatCount, kFxRatRate, kFxRatFade,
    kFxDelay, kFxDlyRepeats, kFxDlyDecay, kFxDlyPitch, kFxArp, kFxArpRate, kFxArpOct, kFxArpGate,
    kNumParams
};
enum ClipMode : int { cmLive = 0, cmRecord, cmPlay };
inline int slotParam(int slot, int which) { return kSlotBase + slot * kParamsPerSlot + which; }
inline int proxyParam(int slot, int k)
{
    if (k < 0 || k >= proxyTotal(slot)) return -1;
    return k < kProxies ? kProxyBase + slot * kProxies + k : kExtraBase + (k - kProxies);
}
// host parameter -> slot and proxy number; false if it is not a proxy
inline bool proxyAt(int index, int& s, int& k)
{
    if (index >= kProxyBase && index < kProxyBase + kSlots * kProxies)
    { s = (index - kProxyBase) / kProxies; k = (index - kProxyBase) % kProxies; return true; }
    if (index >= kExtraBase && index < kExtraBase + kSeqExtra) { s = 0; k = kProxies + (index - kExtraBase); return true; }
    return false;
}
static_assert(kNumParams <= 4096, "the MPC addresses plugin parameters 0..4095");

const char* const kSlotName[kSlots] = {"Sequencer", "Sound Source"};
const char* const kSlotShort[kSlots] = {"Seq", "Sound"};
const char* const kSlotId[kSlots] = {"seq", "snd"};
const char* const kSlotTab[kSlots] = {"SEQ", "SOUND"};

float dbToGain(float dB) { return dB <= -59.9f ? 0.0f : std::pow(10.0f, dB / 20.0f); }

// Favorites as positions 1..12 per slot ("" = free). The panel at position p is shown while Panel == p.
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

// Q-LINKS (2.2.1). Q-Links.json gives each page one fixed knob map, but a page shows a different plugin depending on
// the Panel value. So each page's 16 Q-Links drive 16 "QL" parameters, and the controls those knobs belong to (the
// generic knobs, or the favorite panel's controls named in its own Q-Links.json) are bound to the QL parameters too,
// which makes the MPC highlight them. Coupler routes each QL to whichever proxy the panel on show puts there.
// target[slot][panel][page][q] = hosted parameter index, or -1. Built with the skin the MPC read this run.
// The 16 Q-Links in bank order for each Bank Direction (docs/ui-reference.md 8.3; 13 is top left).
inline const int* bankOrder(const std::string& dir)
{
    static const int kColumn[16]   = {13, 9, 5, 1, 14, 10, 6, 2, 15, 11, 7, 3, 16, 12, 8, 4};
    static const int kColumnUp[16] = {1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15, 4, 8, 12, 16};
    static const int kRow[16]      = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    static const int kRowDown[16]  = {13, 14, 15, 16, 9, 10, 11, 12, 5, 6, 7, 8, 1, 2, 3, 4};
    if (dir == "ColumnBottomUp") return kColumnUp;
    if (dir == "Row") return kRow;
    if (dir == "RowTopDown") return kRowDown;
    return kColumn;
}

struct QlTable
{
    short target[kSlots][kPanelSteps][kMaxPages][16];
    QlTable() { for (auto& a : target) for (auto& b : a) for (auto& c : b) for (short& t : c) t = -1; }
};
std::atomic<bool> gSessionQlKnown{false};   // set once, under gSessionMutex
QlTable gSessionQl;             // written once, before gSessionQlKnown is set; read without a lock after that
// 2.4.1: favorite p of slot s whose panel uses parameters past the proxies gets them packed: proxy k stands for
// plugin parameter gSessionMap[s][p][k]. Empty: proxy k is parameter k. Same lifetime as gSessionQl.
std::vector<int> gSessionMap[kSlots][kPanelSteps];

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
    std::vector<int> toParam;     // proxy k -> plugin parameter (-1: none); fixed once loaded
    std::vector<int> toProxy;     // plugin parameter -> proxy k (-1: none)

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
        // (2.3's Clip Mode is appended after the Q-Link parameters below)
        // 2.2.1, appended: the Q-Link parameters, 16 per page ("Seq Q1".."Seq Q128"); their names follow their target
        for (int s = 0; s < kSlots; ++s)
            for (int k = 0; k < kQlPerSlot; ++k)
                addParam(mpc::floatParam((std::string(kSlotId[s]) + "_q" + std::to_string(k + 1)).c_str(),
                                         (std::string(kSlotShort[s]) + " Q" + std::to_string(k + 1)).c_str(), 0.0f, 1.0f, 0.0f, "", 3));
        // 2.3, appended. Live: the sequencer plays the sound source and the pads go to the sequencer. Record: the
        // same, but the track's MIDI is ignored, so the sequencer's notes coming back from "Coupler Seq Out" (the
        // track's MIDI input while recording) don't play twice. Play: the sequencer rests and the track's MIDI (the
        // recorded clip) plays the sound source.
        addParam(mpc::choiceParam("clip_mode", "Clip Mode", {"Live", "Record", "Play"}, 0));
        // 2.4, appended: pickers that step through the slot's favorites only (plus whatever is loaded), whether the
        // sequencer's notes also leave on "Coupler Seq Out" outside Record, and that port's status (SETUP page)
        addParam(mpc::boolParam("seq_fav_only", "Seq Favorites Only", false));
        addParam(mpc::boolParam("snd_fav_only", "Sound Favorites Only", false));
        addParam(mpc::boolParam("send_seq", "Send Seq to MPC", false));
        addParam(mpc::choiceParam("seq_out_status", "Seq Out", {"No MIDI port", "Port open", "Off: Prefs > MIDI", "MPC listening"}, 0));   // set by Coupler; a choice since 2.7.6 so the MPC shows the words itself
        // 2.4.1, appended: the Sequencer's proxies 1025..2560 (big panels such as πClideaN's)
        for (int k = kProxies; k < proxyTotal(0); ++k)
            addParam(mpc::floatParam(("seq_p" + std::to_string(k + 1)).c_str(), ("Seq P" + std::to_string(k + 1)).c_str(),
                                     0.0f, 1.0f, 0.0f, "", 3));
        // 2.5, appended: picker locks (so nobody changes a plugin by accident while it plays), and the Sequencer
        // picker's list: only plugins that can send MIDI (they open an ALSA MIDI port), or every plugin
        addParam(mpc::boolParam("seq_lock", "Seq Lock", false));
        addParam(mpc::boolParam("snd_lock", "Sound Lock", false));
        addParam(mpc::choiceParam("seq_list", "Seq List", {"Sequencers", "All Plugins"}, 0));
        addParam(mpc::choiceParam("snd_list", "Sound List", {"All Plugins", "Hide Sequencers"}, 0));   // 2.6.1
        // 2.7, appended: MIDI effects between the sequencer and the sound source (RACK's FX 1 and FX 2 sub-pages).
        // Every default leaves the notes as they are, so older projects play as before.
        {
            auto list = [](const char* const* names, int n) { return std::vector<std::string>(names, names + n); };
            std::vector<std::string> delays{"Off"};
            for (int i = 0; i < kFxDivCount; ++i) delays.push_back(kFxDivNames[i]);
            addParam(mpc::boolParam("fx_on", "FX On", true));
            addParam(mpc::floatParam("fx_chance", "Chance", 0.0f, 100.0f, 100.0f, "%", 0));
            addParam(mpc::floatParam("fx_hum_time", "Hum Time", 0.0f, 30.0f, 0.0f, "ms", 0));
            addParam(mpc::floatParam("fx_hum_vel", "Hum Vel", 0.0f, 50.0f, 0.0f, "%", 0));
            addParam(mpc::choiceParam("fx_scale", "Scale", list(kFxScaleNames, kFxScaleCount), 0));
            addParam(mpc::choiceParam("fx_root", "Scale Root", list(kFxRootNames, 12), 0));
            addParam(mpc::floatParam("fx_oct_chance", "Oct Chance", 0.0f, 100.0f, 0.0f, "%", 0));
            addParam(mpc::choiceParam("fx_oct_range", "Oct Range", list(kFxOctRangeNames, kFxOctRangeCount), 0));
            addParam(mpc::choiceParam("fx_chord", "Chord", list(kFxChordNames, kFxChordCount), 0));
            addParam(mpc::choiceParam("fx_voicing", "Voicing", list(kFxVoicingNames, kFxVoicingCount), 0));
            addParam(mpc::floatParam("fx_strum", "Strum", 0.0f, 50.0f, 0.0f, "ms", 0));
            addParam(mpc::choiceParam("fx_input", "FX Input", {"Sequencer", "Seq + Pads"}, 0));
            addParam(mpc::floatParam("fx_ratchet", "Ratchet", 0.0f, 100.0f, 0.0f, "%", 0));
            addParam(mpc::choiceParam("fx_rat_count", "Rat Count", list(kFxRatCountNames, kFxRatCountCount), 0));
            addParam(mpc::choiceParam("fx_rat_rate", "Rat Rate", list(kFxRatRateNames, kFxRatRateCount), 1));
            addParam(mpc::floatParam("fx_rat_fade", "Rat Fade", 0.0f, 100.0f, 0.0f, "%", 0));
            addParam(mpc::choiceParam("fx_delay", "Delay", delays, 0));
            addParam(mpc::intParam("fx_dly_repeats", "Dly Repeats", 1, 8, 3));
            addParam(mpc::floatParam("fx_dly_decay", "Dly Decay", 0.0f, 100.0f, 30.0f, "%", 0));
            addParam(mpc::choiceParam("fx_dly_pitch", "Dly Pitch", list(kFxDlyPitchNames, kFxDlyPitchCount), 0));
            addParam(mpc::choiceParam("fx_arp", "Arp", list(kFxArpNames, kFxArpCount), 0));
            addParam(mpc::choiceParam("fx_arp_rate", "Arp Rate", list(kFxDivNames, kFxDivCount), 2));
            addParam(mpc::intParam("fx_arp_oct", "Arp Octaves", 1, 4, 1));
            addParam(mpc::floatParam("fx_arp_gate", "Arp Gate", 10.0f, 100.0f, 50.0f, "%", 0));
        }

        own_ = mpc::pluginFolder();
        plugins_ = scanPlugins(own_);
        if (!own_.empty()) lanes::logOpen(own_ + "/coupler-log.txt", (std::string("Coupler ") + kVersionText).c_str());
        sendsMidi_.reset(new std::atomic<uint8_t>[plugins_.size() + 1]);
        for (size_t i = 0; i <= plugins_.size(); ++i) sendsMidi_[i].store(0, std::memory_order_relaxed);
        checkMidiSenders();   // 2.6: once, here, before anything loads, so the Sequencer list never changes under a plugin
        loadFavorites(favorites_);
        {
            std::lock_guard<std::mutex> lk(gSessionMutex);
            if (!gSessionKnown) { gSessionFavorites = favorites_; gSessionKnown = true; }
        }
        writeSkin();             // brings the skin on disk in line with the favorites (and this version)
        alsa_.start("Coupler");  // catches sequencers that send on their own ALSA MIDI port
        lanes::clog("instance %p started", (void*)this);
        running_.store(true);
        worker_ = std::thread([this] { workerLoop(); });
    }

    ~Coupler() override
    {
        running_.store(false);
        if (worker_.joinable()) worker_.join();
        if (skinDirty_) writeSkin();   // the outline choice not yet written (the plugin was removed within seconds)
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
            for (int w = 0; w < kProxyTotal / 32; ++w)
            {
                uint32_t m = sl.proxyDirty[w].exchange(0, std::memory_order_acq_rel);
                while (m)
                {
                    const int b = __builtin_ctz(m);
                    m &= m - 1;
                    const int k = w * 32 + b;
                    const int t = k < (int)h->toParam.size() ? h->toParam[(size_t)k] : -1;
                    if (t >= 0) h->fx->setParameter(h->fx, t, getNormalised(proxyParam(s, k)));
                }
            }
        }

        // 3. Route: pads go to the sequencer, unless "Pads to Sound" is on or there is no sequencer.
        //    Clip Mode Record ignores the track's MIDI; Play rests the sequencer and sends the track's MIDI to the sound.
        {
            const mpc::Transport& t = ctx.transport;
            const double bpm = t.tempoValid && t.bpm > 1.0 ? t.bpm : 120.0;
            const bool was = countIn_.holding();
            countInHold_.store(countIn_.update(t.playing, t.recording, t.ppqValid, t.ppqPos, t.barStartPpq, n * bpm / 60.0 / ctx.sampleRate),
                               std::memory_order_relaxed);
            if (was != countIn_.holding()) countInEdge_.store(countIn_.holding() ? 1 : 2, std::memory_order_relaxed);
        }
        const int clip = mpc::clamp(getInt(kClipMode), 0, 2);
        const bool hasSeq = slots_[0].active.load(std::memory_order_acquire) != nullptr;
        const bool padsToSound = getBool(kPadsToSound) || !hasSeq || clip == cmPlay;
        const mpc::MidiEvent* track = clip == cmRecord ? nullptr : ctx.midi;
        const int numTrack = clip == cmRecord ? 0 : ctx.numMidiEvents;
        if (padsToSound != lastPadsToSound_ || clip != lastClipMode_)
        {
            slots_[0].notesOffPending = slots_[1].notesOffPending = true;
            lastPadsToSound_ = padsToSound;
            lastClipMode_ = clip;
        }
        slots_[0].curCount = slots_[1].curCount = 0;
        runSlot(0, padsToSound ? nullptr : track, padsToSound ? 0 : numTrack, nullptr, 0, outL, outR, n, clip != cmPlay);
        statSeqOut_.fetch_add((uint32_t)slots_[0].curCount, std::memory_order_relaxed);
        // 2.5.6: Seq Mute also pauses the sequencer's notes (most sequencers make no sound, so muting only their audio
        // did nothing). Note-offs still pass, and the sound source lets go of what it holds, so nothing hangs.
        const bool seqMuted = getBool(slotParam(0, spMute));
        if (seqMuted != lastSeqMuted_) { if (seqMuted) slots_[1].notesOffPending = true; lastSeqMuted_ = seqMuted; }
        if (seqMuted)
        {
            int keep = 0;
            for (int i = 0; i < slots_[0].curCount; ++i)
                if (!slots_[0].curOut[i].isNoteOn()) slots_[0].curOut[keep++] = slots_[0].curOut[i];
            slots_[0].curCount = keep;
        }
        // 2.7: the MIDI effects (Chance, Chord, Octave, Scale, Arp, Ratchet, Humanize, Delay). What they make is what the
        // sound source plays and what Seq Out sends, so a recorded clip holds what you heard. "Seq + Pads": the pads'
        // notes for the sound source go through them too.
        const bool fxPads = padsToSound && getInt(kFxInput) == 1;
        // 2.7.4: when the transport stops, the sound source lets go of everything (some sequencers stop without
        // sending their last note-offs, which left notes hanging)
        if (lastTransportPlaying_ && !ctx.transport.playing) slots_[1].notesOffPending = true;
        lastTransportPlaying_ = ctx.transport.playing;
        noteTransport(ctx.transport, n, ctx.sampleRate);
        mpc::Transport fxTransport = ctx.transport;
        if (countInHold_.load(std::memory_order_relaxed)) fxTransport.playing = fxTransport.recording = false;   // count-in
        {
            if (slots_[1].notesOffPending) midiFx_.reset();   // the sound source lets go of everything anyway
            int nIn = 0;
            const int a = slots_[0].curCount, b = fxPads ? numTrack : 0;
            for (int i = 0, j = 0; (i < a || j < b) && nIn < kMaxEvents;)   // merge by time
            {
                const bool fromSeq = j >= b || (i < a && slots_[0].curOut[i].sampleOffset <= track[j].sampleOffset);
                fxIn_[nIn++] = fromSeq ? slots_[0].curOut[i++] : track[j++];
            }
            slots_[0].curCount = midiFx_.process(fxIn_, nIn, n, ctx.sampleRate, fxTransport, fxSettings(), slots_[0].curOut, kMaxEvents);
        }
        // (not with the pads in the effects in Live: the pads' notes would come back to the track and round again)
        if (clip == cmRecord || (clip == cmLive && getBool(kSendSeq) && !fxPads))   // out of "Coupler Seq Out", for a track to record
            for (int i = 0; i < slots_[0].curCount; ++i) alsa_.send(slots_[0].curOut[i]);
        if (slots_[1].active.load(std::memory_order_relaxed))
            statFed_.fetch_add((uint32_t)(slots_[0].curCount + (padsToSound ? numTrack : 0)), std::memory_order_relaxed);
        runSlot(1, padsToSound && !fxPads ? track : nullptr, padsToSound && !fxPads ? numTrack : 0,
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
            // At most kNotifyBudget a time, the rest next time: a sequencer whose display values move all the time
            // (πClideaN's playhead, lane flashes, LFO traces) made one burst of hundreds of calls into the MPC from
            // the audio thread every 50 ms, a recurring click (2.4.5).
            // The start word is fixed for the pass (2.6.4): moving the cursor inside the loop made it skip words
            // (start, +2, +5, +9, ...), so some values were never reported and their controls froze on screen
            // (Sixteen04's lit fader caps, "Shown 1..64", while the step values underneath changed).
            int budget = kNotifyBudget;
            const int start = notifyCursor_;
            for (int i = 0; i < kAutomateWords && budget > 0; ++i)
            {
                const int w = (start + i) % kAutomateWords;
                uint32_t m = automatePending_[w].exchange(0, std::memory_order_acq_rel);
                while (m && budget > 0)
                {
                    const int b = __builtin_ctz(m);
                    m &= m - 1;
                    notifyHostParameterChanged(w * 32 + b);
                    --budget;
                }
                if (m) { automatePending_[w].fetch_or(m, std::memory_order_acq_rel); notifyCursor_ = w; }
                else notifyCursor_ = (w + 1) % kAutomateWords;
            }
            if (displayUpdatePending_.exchange(false, std::memory_order_acq_rel)) requestDisplayUpdate();
            framesSinceDisplayUpdate_ = 0;
        }
    }

    // ----- parameters -----------------------------------------------------------------
    void parameterChanged(int index, float plainValue) override
    {
        if (tlQuiet_) return;   // Coupler itself is writing the value (it came from the hosted plugin)
        if (index == kSeqOutStatus) { seqOutTouched_.store(true, std::memory_order_release); return; }   // a readout
        if (index >= kFavOnlyBase && index < kFavOnlyBase + kSlots)
        {
            Slot& sl = slots_[index - kFavOnlyBase];
            const int on = plainValue >= 0.5f ? 1 : 0;
            if (sl.favOnlySeen.exchange(on, std::memory_order_acq_rel) != on) sl.choicesDirty.store(true, std::memory_order_release);
            return;
        }
        if (index == kSeqList) { slots_[0].choicesDirty.store(true, std::memory_order_release); return; }
        if (index == kSndList) { slots_[1].choicesDirty.store(true, std::memory_order_release); return; }
        if (index >= kLockBase && index < kLockBase + kSlots) return;
        if (index >= kFxBase && index < kNumParams) return;   // 2.7: the effects read their values in process()
        if (index >= kQlBase && index < kClipMode)
        {
            // a Q-Link (or a control bound to one) moved: pass it to the proxy it stands for
            const int s = (index - kQlBase) / kQlPerSlot, r = (index - kQlBase) % kQlPerSlot;
            const int t = qlTarget(s, r / 16, r % 16);
            noteMove(index, t, getNormalised(index));
            if (t >= 0)
            {
                const int pi = proxyParam(s, t);
                tlFromQl_ = true;
                setNormalised(pi, getNormalised(index));   // not quiet: forwarded like a touch on the proxy
                tlFromQl_ = false;
                markAutomate(pi);
            }
        }
        else if (index >= kPresetBase && index < kQlBase)
        {
            const int s = index - kPresetBase;
            if (!restoring_.load() && nowMs() - bornAt_ > 3000) slots_[s].presetWanted.store(true, std::memory_order_release);
        }
        else if (int s = 0, k = 0; proxyAt(index, s, k))
        {
            slots_[s].proxyDirty[k / 32].fetch_or(1u << (k % 32), std::memory_order_acq_rel);
            slots_[s].touchedAt[k].store((uint32_t)nowMs() | 1u, std::memory_order_relaxed);   // the player moved it
            if (!tlFromQl_) noteMove(index, k, getNormalised(index));
            mirrorQl(s, k);
        }
        else if (index >= kSlotBase && index < kPadsToSound)
        {
            const int s = (index - kSlotBase) / kParamsPerSlot, w = (index - kSlotBase) % kParamsPerSlot;
            if (w == spPlugin)
            {
                // Restart the wait only when the choice itself changed: the MPC can send the same value again and
                // again (a held Q-Link, automation, redraws), which kept the wait from ever ending (2.2.4).
                const int choice = pluginIndexOf(s, plainValue);
                if (slots_[s].pickerChoice.exchange(choice, std::memory_order_acq_rel) != choice)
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
        if (index >= kQlBase && index < kClipMode)
        {
            const int s = (index - kQlBase) / kQlPerSlot, r = (index - kQlBase) % kQlPerSlot;
            std::lock_guard<std::mutex> lk(uiMutex_);
            if (!slots_[s].ui) return false;
            const int t = qlTarget(s, r / 16, r % 16);
            out = t >= 0 ? slots_[s].proxyName[(size_t)t] : std::string();   // empty: a generic knob with nothing hides
            return true;
        }
        int s = 0, k = 0;
        if (!proxyAt(index, s, k)) return false;
        std::lock_guard<std::mutex> lk(uiMutex_);
        if (!slots_[s].ui) return false;   // empty slot: the static name ("Seq P1"); its knobs are hidden anyway
        out = slots_[s].proxyName[(size_t)k];
        return true;
    }

    // The pickers move one plugin per Q-Link detent (the list is known once the drives are scanned).
    bool integerSteps(int index, int& lo, int& hi) override
    {
        if (index != slotParam(0, spPlugin) && index != slotParam(1, spPlugin)) return false;
        const int s = index == slotParam(0, spPlugin) ? 0 : 1;
        // A few detents per choice when the list is short, so the pointer glides instead of leaping a quarter turn
        // per favorite (2.4.3, his call), and one per choice for long lists. Choice k sits at step k * per, so the
        // picker's own values (pickerValueOf) stay on the grid; pluginIndexOf rounds to the nearest choice.
        const int n = listed(s) ? slots_[s].choiceCount.load(std::memory_order_acquire) : (int)plugins_.size();
        const int per = n > 0 ? std::max(1, kPickerDetents / n) : 1;
        lo = 0; hi = n * per;
        return hi > 0;
    }

    bool formatLabel(int index, std::string& out) override
    {
        if (index >= kQlBase && index < kClipMode)
        {
            const int t = qlProxy(index);
            out = t >= 0 ? innerText(t, effGetParamLabel) : std::string();
            return true;
        }
        int s = 0, k = 0;
        if (!proxyAt(index, s, k)) return false;
        out = innerText(index, effGetParamLabel);
        return true;
    }

    // 2.7.6: the MPC shows the program name next to a loaded preset; Coupler has no built-in programs, so it said
    // "Default". Now it names the pairing ("Sixteen04 + Foursome"), which changes when a Coupler preset loads.
    bool formatProgramName(std::string& out) override
    {
        auto nameOf = [this](int s) -> std::string
        {
            const int i = loadedShown_[s].load(std::memory_order_acquire);
            return i > 0 && i <= (int)plugins_.size() ? plugins_[(size_t)i - 1].name : std::string();
        };
        const std::string a = nameOf(0), b = nameOf(1);
        out = a.empty() ? b : b.empty() ? a : a + " + " + b;
        if (out.empty()) return false;
        if (out.size() > 24) out.resize(24);
        return true;
    }
    void programNameSet(const char* name) override { lanes::clog("host named the program: \"%s\"", name ? name : ""); }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        if (int s = 0, k = 0; proxyAt(index, s, k)) { out = innerText(index, effGetParamDisplay); return true; }
        if (index >= kPresetBase && index < kQlBase) { out = presetText(index - kPresetBase, plainValue); return true; }
        if (index == kSeqOutStatus)
        {
            const int l = alsa_.outListeners();
            out = l > 0 ? "MPC listening" : l == 0 ? "Off: Prefs > MIDI" : (alsa_.available() ? "Port open" : "No MIDI port");
            return true;
        }
        if (index >= kQlBase && index < kClipMode)
        {
            const int t = qlProxy(index);
            out = t >= 0 ? innerText(t, effGetParamDisplay) : std::string();
            return true;
        }
        if (index >= kSlotBase && index < kPadsToSound)
        {
            const int s = (index - kSlotBase) / kParamsPerSlot, w = (index - kSlotBase) % kParamsPerSlot;
            if (w == spPlugin)
            {
                const int i = pluginIndexOf(s, plainValue);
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
                lanes::clog("project: slot %s restores %s%s", kSlotId[s], folder.c_str(), index == 0 ? " (not installed)" : "");
                rebuildChoices((int)s, index);   // the restored plugin is always in the list
                setNormalised(slotParam((int)s, spPlugin), pickerValueOf((int)s, index));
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
        {
            std::lock_guard<std::mutex> loadLock(loaderMutex_);
            for (int s = 0; s < kSlots; ++s) { scanPresets(s, true); refreshProxies(s); syncPreset(s); syncPanel(s); }
        }
        displayUpdatePending_.store(true, std::memory_order_release);
        restoring_.store(false);
    }

    // ----- called by the hosted plugins (see hostCallback) ---------------------------------
    VstIntPtr fromHosted(Hosted* h, VstInt32 opcode, VstInt32 index, VstIntPtr value, void* ptr, float opt)
    {
        switch (opcode)
        {
            case audioMasterGetTime:
            {
                // Hosted plugins follow the MPC's tempo and transport.
                if (!host_ || !effect_) return 0;
                const VstIntPtr r = host_(effect_, audioMasterGetTime, 0, value, nullptr, 0.0f);
                VstTimeInfo* ti = reinterpret_cast<VstTimeInfo*>(r);
                // 2.7.3/2.7.5: during the MPC's count-in (see count_in.h) the sequencer is told the transport is still
                // stopped, so it starts with the recording instead of 4 beats early
                if (ti && countInHold_.load(std::memory_order_relaxed))
                {
                    static thread_local VstTimeInfo held;
                    held = *ti;
                    held.flags &= ~(kVstTransportPlaying | kVstTransportRecording);
                    held.flags |= kVstTransportChanged;
                    return reinterpret_cast<VstIntPtr>(&held);
                }
                return r;
            }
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
                if (h && index >= 0 && index < (int)h->toProxy.size() && h->toProxy[(size_t)index] >= 0 && h == slots_[h->slot].ui)
                {
                    const int k = h->toProxy[(size_t)index];
                    const int pi = proxyParam(h->slot, k);
                    if (touchedRecently(h->slot, k, (uint32_t)nowMs())) return 0;   // the player is moving it (2.6.2)
                    tlQuiet_ = true;
                    setNormalised(pi, opt);
                    tlQuiet_ = false;
                    markAutomate(pi);
                    mirrorQl(h->slot, k);
                }
                return 0;
            case audioMasterUpdateDisplay:
                // Names or texts changed: re-read everything on the worker, then ask the MPC to redraw.
                if (h) slots_[h->slot].namesDirty.store(true, std::memory_order_release);   // the worker re-reads, at most 4x a second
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
        std::atomic<long long> pickerMovedAt{0}; // last time the picker's choice changed (any thread)
        std::atomic<int> pickerChoice{-1};       // the choice it changed to
        std::atomic<int> choices[kMaxChoices] = {};   // the picker's short list (plugin indices), see rebuildChoices
        std::atomic<int> choiceCount{0};
        std::atomic<bool> choicesDirty{false};
        std::atomic<int> favOnlySeen{0};          // the switch as parameterChanged last saw it
        int listApplied = 0;                     // the list mode the picker value last reflected (worker): see listMode
        std::atomic<bool> presetWanted{false};   // the user turned the Preset knob
        std::vector<xpl::Entry> presetFiles;     // the loaded plugin's .xpl presets, if it has no programs (uiMutex_)
        int presetFileIndex = 0;                 // the .xpl last loaded (uiMutex_)
        std::atomic<uint32_t> proxyDirty[kProxyTotal / 32] = {};
        std::atomic<uint32_t> touchedAt[kProxyTotal] = {};   // 2.6.2: when the player last moved each proxy (ms, 0 never)
        std::atomic<bool> proxySyncing{false};
        std::atomic<bool> namesDirty{false};     // the hosted plugin said its names/texts changed (updateDisplay)
        long long namesReadAt = 0;               // worker: last refreshProxies for namesDirty
        std::atomic<int> favoriteWanted{-1};     // the user tapped Favorite: 1 add, 0 remove
        std::atomic<bool> panelTouched{false};   // the user turned the (read-only) Panel status
        std::vector<std::string> proxyName = std::vector<std::string>(kProxyTotal);   // uiMutex_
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
    static thread_local bool tlFromQl_;   // a Q-Link parameter is passing its move on to a proxy

    // 2.6.3 diagnostics: Q-Link and control moves, written to coupler-log.txt by the worker (lock-free here)
    struct MoveEv { int index; int target; float value; uint32_t at; };
    static constexpr int kMoveRing = 1024;
    MoveEv moveRing_[kMoveRing] = {};
    std::atomic<uint32_t> moveHead_{0};
    uint32_t moveTail_ = 0;   // worker
    struct MoveRun { int target; float first, last; int count; long long firstAt, lastAt; };
    std::map<int, MoveRun> moveRuns_;   // worker: per Coupler parameter, moves not logged yet
    void noteMove(int index, int target, float v)
    {
        if (restoring_.load(std::memory_order_relaxed) || nowMs() - bornAt_ < 3000) return;
        const uint32_t i = moveHead_.load(std::memory_order_relaxed);
        moveRing_[i % kMoveRing] = MoveEv{index, target, v, (uint32_t)nowMs()};
        moveHead_.store(i + 1, std::memory_order_release);
    }
    // worker: gather moves, and log each control once it has rested 400 ms (first and last value, and what the
    // hosted plugin holds now: a control that "won't move" shows the plugin keeping its old value)
    static bool countIn(const VstTimeInfo& ti)
    {
        return (ti.flags & kVstTransportPlaying) && (ti.flags & kVstPpqPosValid) && ti.ppqPos < -1e-6;
    }

    // 2.7.3 diagnostics: the MPC's transport for the first beats after Play (count-in), written by the worker
    struct TransportEv { float sec; double ppq, bar, samplePos, cs, ce; bool playing, recording, cycling; };
    static constexpr int kTransportRing = 64;
    TransportEv transportRing_[kTransportRing];
    std::atomic<uint32_t> transportHead_{0};
    uint32_t transportTail_ = 0;              // worker
    bool lastPlaying_ = false;                // audio thread
    bool lastTransportPlaying_ = false;       // audio thread
    lanes::CountInDetector countIn_;          // audio thread
    std::atomic<bool> countInHold_{false};    // hosted plugins see a stopped transport (any thread reads)
    std::atomic<int> countInEdge_{0};         // 1 hold began, 2 released (for the log)
    bool skinDirty_ = false;                  // worker: the outline choice changed, rewrite the skin when idle
    long long lastBusyAt_ = 0;                // worker
    int transportBeatsLeft_ = 0;              // audio thread
    double lastLoggedBeat_ = -1e9;            // audio thread
    double secs_ = 0.0;                       // audio thread
    void noteTransport(const mpc::Transport& t, int n, double sr)
    {
        secs_ += n / (sr > 0 ? sr : 44100.0);
        const bool edge = t.playing != lastPlaying_;
        lastPlaying_ = t.playing;
        if (edge && t.playing) { transportBeatsLeft_ = 12; lastLoggedBeat_ = -1e9; }
        const double beat = std::floor(t.ppqPos);
        if (!(edge || (transportBeatsLeft_ > 0 && beat != lastLoggedBeat_))) return;
        if (!edge) --transportBeatsLeft_;
        lastLoggedBeat_ = beat;
        const uint32_t h = transportHead_.load(std::memory_order_relaxed);
        transportRing_[h % kTransportRing] = TransportEv{(float)secs_, t.ppqValid ? t.ppqPos : -9999.0, t.barStartPpq, t.samplePos, t.cycleStartPpq, t.cycleEndPpq, t.playing, t.recording, t.cycling};
        transportHead_.store(h + 1, std::memory_order_release);
    }
    void logTransport()
    {
        if (const int e = countInEdge_.exchange(0, std::memory_order_relaxed))
            lanes::clog(e == 1 ? "count-in: sequencer held until the recording starts" : "count-in over: sequencer starts");
        const uint32_t head = transportHead_.load(std::memory_order_acquire);
        if (head - transportTail_ > (uint32_t)kTransportRing) transportTail_ = head - kTransportRing;
        for (; transportTail_ != head; ++transportTail_)
        {
            const TransportEv& e = transportRing_[transportTail_ % kTransportRing];
            lanes::clog("transport: %.2f s %s%s ppq %.3f bar %.3f sample %.0f loop %s%.2f-%.2f%s", e.sec, e.playing ? "playing" : "stopped",
                        e.recording ? " recording" : "", e.ppq, e.bar, e.samplePos, e.cycling ? "on " : "off ", e.cs, e.ce,
                        "");
        }
    }

    void logMoves()
    {
        const uint32_t head = moveHead_.load(std::memory_order_acquire);
        if (head - moveTail_ > (uint32_t)kMoveRing) moveTail_ = head - kMoveRing;
        for (; moveTail_ != head; ++moveTail_)
        {
            const MoveEv& e = moveRing_[moveTail_ % kMoveRing];
            auto it = moveRuns_.find(e.index);
            if (it == moveRuns_.end()) moveRuns_[e.index] = MoveRun{e.target, e.value, e.value, 1, (long long)e.at, (long long)e.at};
            else { it->second.last = e.value; it->second.target = e.target; ++it->second.count; it->second.lastAt = e.at; }
        }
        const long long now = (long long)(uint32_t)nowMs();
        int ready = 0;
        for (const auto& kv : moveRuns_) if (!(now - kv.second.lastAt < 400 && now >= kv.second.lastAt)) ++ready;
        if (ready > 32)   // a preset or a project setting many values at once: one line, not hundreds
        {
            lanes::clog("move: %d values set at once (a preset or project load)", ready);
            for (auto it = moveRuns_.begin(); it != moveRuns_.end();)
                if (!(now - it->second.lastAt < 400 && now >= it->second.lastAt)) it = moveRuns_.erase(it); else ++it;
            return;
        }
        for (auto it = moveRuns_.begin(); it != moveRuns_.end();)
        {
            const MoveRun& r = it->second;
            if (now - r.lastAt < 400 && now >= r.lastAt) { ++it; continue; }
            const int index = it->first;
            const bool ql = index >= kQlBase && index < kClipMode;
            int s = 0, k = r.target;
            if (ql) s = (index - kQlBase) / kQlPerSlot;
            else { int ss = 0, kk = 0; if (proxyAt(index, ss, kk)) { s = ss; k = kk; } }
            std::string name = "-";
            float held = -1.0f;
            {
                std::lock_guard<std::mutex> lk(uiMutex_);
                Hosted* h = slots_[s].ui;
                const int t = h && k >= 0 && k < (int)h->toParam.size() ? h->toParam[(size_t)k] : -1;
                if (t >= 0)
                {
                    char buf[256] = {0};
                    h->fx->dispatcher(h->fx, effGetParamName, t, 0, buf, 0.0f);
                    buf[63] = 0;
                    name = std::to_string(t) + " '" + buf + "'";
                    held = h->fx->getParameter(h->fx, t);
                }
            }
            const int panel = panelOf(getNormalised(slotParam(s, spPanel)));
            if (ql)
            {
                const int r16 = (index - kQlBase) % kQlPerSlot;
                lanes::clog("move: %s page %d Q-Link param %d (QL %d) -> plugin param %s: %.3f -> %.3f (%d steps), plugin holds %.3f, panel %d",
                            kSlotId[s], r16 / 16 + 1, index, r16 % 16 + 1, name.c_str(), r.first, r.last, r.count, held, panel);
            }
            else
                lanes::clog("move: %s control (proxy %d) -> plugin param %s: %.3f -> %.3f (%d steps), plugin holds %.3f, panel %d",
                            kSlotId[s], k, name.c_str(), r.first, r.last, r.count, held, panel);
            it = moveRuns_.erase(it);
        }
    }

    static long long nowMs()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    bool touchedRecently(int s, int k, uint32_t now) const
    {
        const uint32_t t = slots_[s].touchedAt[k].load(std::memory_order_relaxed);
        return t != 0 && now - t < 600u;
    }
    void markAutomate(int i) { automatePending_[i / 32].fetch_or(1u << (i % 32), std::memory_order_acq_rel); }

    // Run one slot: feed it `a` (pads) and `b` (the sequencer's notes), mix its audio, capture its MIDI out.
    // run = false: the slot rests (Clip Mode Play for the sequencer): not processed, its port drained, no output.
    void runSlot(int s, const mpc::MidiEvent* a, int na, const mpc::MidiEvent* b, int nb, float* outL, float* outR, int n, bool run = true)
    {
        Slot& sl = slots_[s];
        Hosted* h = sl.active.load(std::memory_order_acquire);
        if (!h || !run)
        {
            sl.held.clear(); sl.notesOffPending = false;
            for (mpc::MidiEvent stale; alsa_.pop(s, stale);) {}
            return;
        }

        const int before = sl.curCount;
        for (mpc::MidiEvent e; sl.curCount < kMaxEvents && alsa_.pop(s, e);) sl.curOut[sl.curCount++] = e;   // its ALSA port
        statAlsa_[s].fetch_add((uint32_t)(sl.curCount - before), std::memory_order_relaxed);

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

    // Picker value (0..1) <-> 1-based index into plugins_ (0 = None). With "Favorites Only" on, the picker spreads
    // over None + the slot's choice list (its favorites and whatever is loaded, A-Z) instead of every plugin.
    // 0: every plugin; 1: Favorites Only; 2: the Sequencer's "Sequencers" list; 3: the Sound Source without MIDI senders
    int listMode(int s) const
    {
        if (getBool(kFavOnlyBase + s)) return 1;
        if (s == 0 && getNormalised(kSeqList) < 0.5f && midiChecked_.load(std::memory_order_acquire)) return 2;
        if (s == 1 && getNormalised(kSndList) >= 0.5f && midiChecked_.load(std::memory_order_acquire)) return 3;
        return 0;
    }
    bool listed(int s) const { return listMode(s) != 0 && slots_[s].choiceCount.load(std::memory_order_acquire) > 0; }
    bool locked(int s) const { return getBool(kLockBase + s); }
    int pluginIndexOf(int s, float v) const
    {
        v = mpc::clamp(v, 0.0f, 1.0f);
        if (listed(s))
        {
            const int c = slots_[s].choiceCount.load(std::memory_order_acquire);
            const int pos = mpc::clamp((int)std::lround(v * (float)c), 0, c);
            return pos == 0 ? 0 : slots_[s].choices[pos - 1].load(std::memory_order_relaxed);
        }
        const int n = (int)plugins_.size();
        return n == 0 ? 0 : mpc::clamp((int)std::lround(v * (float)n), 0, n);
    }
    float pickerValueOf(int s, int index) const
    {
        if (listed(s))
        {
            const int c = slots_[s].choiceCount.load(std::memory_order_acquire);
            for (int k = 0; k < c; ++k)
                if (slots_[s].choices[k].load(std::memory_order_relaxed) == index) return (float)(k + 1) / (float)c;
            return 0.0f;
        }
        const int n = (int)plugins_.size();
        return n == 0 ? 0.0f : mpc::clamp((float)index / (float)n, 0.0f, 1.0f);
    }
    // The slot's short list in plugin-list order, plus `include`: its favorites (as the favorites file says now) under
    // Favorites Only, else for the Sequencer the plugins that can send MIDI. Empty when the picker uses every plugin.
    void rebuildChoices(int s, int include)
    {
        const int mode = listMode(s);
        Favorites f;
        if (mode == 1) { std::lock_guard<std::mutex> lk(favMutex_); f = favorites_; }
        int n = 0;
        for (int i = 1; i <= (int)plugins_.size() && n < kMaxChoices && mode != 0; ++i)
            if (i == include || (mode == 1 ? f.find(s, plugins_[(size_t)i - 1].folder) : (sendsMidi_[i].load(std::memory_order_relaxed) == 2) == (mode == 2)))
                slots_[s].choices[n++].store(i, std::memory_order_relaxed);
        slots_[s].choiceCount.store(n, std::memory_order_release);
    }
    // Put the picker back on the plugin that is loaded (a lock, or a list change), without loading anything.
    void pickerToLoaded(int s, int loaded)
    {
        const int pi = slotParam(s, spPlugin);
        tlQuiet_ = true;
        setNormalised(pi, pickerValueOf(s, loaded));
        tlQuiet_ = false;
        slots_[s].pickerChoice.store(loaded, std::memory_order_release);
        markAutomate(pi);
        displayUpdatePending_.store(true, std::memory_order_release);
    }
    // After the list or the switch changed: put the picker where the loaded plugin is, without loading anything.
    void resyncPicker(int s)
    {
        int loaded;
        { std::lock_guard<std::mutex> lk(uiMutex_); loaded = slots_[s].loadedIndex; }
        // a choice still waiting to load keeps its place (the list can change under it, e.g. once the drives'
        // plugins are checked for MIDI): the picker follows it, not the plugin it is about to replace
        const int pending = slots_[s].pickerChoice.load(std::memory_order_acquire);
        if (slots_[s].configDirty.load(std::memory_order_acquire) && pending >= 0 && pending <= (int)plugins_.size()) loaded = pending;
        rebuildChoices(s, loaded);
        // the picker's value only changes meaning when the list mode changes, or when a short list changes
        const int mode = listed(s) ? listMode(s) : 0;
        if (mode == slots_[s].listApplied && mode == 0) return;
        if (mode != slots_[s].listApplied)
            lanes::clog("slot %s: picker list %d -> %d (%d choices), stays on %s", kSlotId[s], slots_[s].listApplied, mode,
                        slots_[s].choiceCount.load(), loaded > 0 ? plugins_[(size_t)loaded - 1].name.c_str() : "None");
        slots_[s].listApplied = mode;
        pickerToLoaded(s, loaded);
    }
    static int panelOf(float v) { return mpc::clamp((int)std::lround(mpc::clamp(v, 0.0f, 1.0f) * (kPanelSteps - 1)), 0, kPanelSteps - 1); }
    static float panelValueOf(int p) { return (float)p / (float)(kPanelSteps - 1); }

    std::string innerText(int index, int opcode)
    {
        int s = 0, k = 0;
        if (!proxyAt(index, s, k)) return std::string();
        std::lock_guard<std::mutex> lk(uiMutex_);
        Hosted* h = slots_[s].ui;
        const int t = h && k < (int)h->toParam.size() ? h->toParam[(size_t)k] : -1;
        if (t < 0) return std::string();
        char buf[256] = {0};
        h->fx->dispatcher(h->fx, opcode, t, 0, buf, 0.0f);
        buf[63] = 0;
        return std::string(buf);
    }

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "Coupler";
        info.vendor       = "deltaphoenix78";   // must match plugin.json "manufacturer"
        info.uniqueId     = MPC_FOURCC('D', 'p', 'C', 'p');
        info.version      = 2707;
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
        if (!lib) { lanes::clog("Coupler: cannot load %s: %s", pe.binary.c_str(), dlerror()); return nullptr; }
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
            lanes::clog("Coupler: %s is not a usable plugin", pe.binary.c_str());
            delete h; dlclose(lib); return nullptr;
        }
        fx->user = h;
        h->fx = fx;
        h->numInputs = fx->numInputs < 0 ? 0 : fx->numInputs;
        h->numOutputs = fx->numOutputs < 0 ? 0 : fx->numOutputs;
        if (h->numOutputs > kMaxChannels || h->numInputs > kMaxChannels)   // it would write past our buffers
        {
            lanes::clog("Coupler: %s has too many channels (%d in, %d out)", pe.binary.c_str(), h->numInputs, h->numOutputs);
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
        mapProxies(h, pe.folder);
        return h;
#endif
    }

    // Which proxy stands for which of h's parameters: the packed list its panel was built with, if it is a
    // favorite shown this MPC run and needed one, else parameter k on proxy k.
    void mapProxies(Hosted* h, const std::string& folder)
    {
        const int np = h->fx->numParams < 0 ? 0 : h->fx->numParams;
        int p = 0;
        {
            std::lock_guard<std::mutex> lk(gSessionMutex);
            if (gSessionKnown) p = gSessionFavorites.find(h->slot, folder);
        }
        const std::vector<int>* packed = (p > 0 && gSessionQlKnown && !gSessionMap[h->slot][p].empty()) ? &gSessionMap[h->slot][p] : nullptr;
        h->toParam.assign((size_t)proxyTotal(h->slot), -1);
        h->toProxy.assign((size_t)np, -1);
        for (int k = 0; k < proxyTotal(h->slot); ++k)
        {
            const int t = packed ? (k < (int)packed->size() ? (*packed)[(size_t)k] : -1) : k;
            if (t < 0 || t >= np) continue;
            h->toParam[(size_t)k] = t;
            h->toProxy[(size_t)t] = k;
        }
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
        std::unique_lock<std::mutex> lk(uiMutex_);
        sl.ui = h;
        sl.loadedIndex = index;
        loadedShown_[s].store(index, std::memory_order_release);
        sl.clearRequested.store(h == nullptr, std::memory_order_release);
        Hosted* stale = sl.pending.exchange(h, std::memory_order_acq_rel);   // never reached the audio thread
        lk.unlock();
        if (stale) unload(stale);
    }

    // Copy the hosted plugin's names and values into the slot's proxies (not the audio thread).
    // Called with loaderMutex_ held (the only place `ui` changes), so the plugin can be asked without uiMutex_:
    // holding it for 1024 calls stalled the MPC's screen, which asks for texts under it (choppy picker, 2.1).
    // fresh = false (2.6.2): the same plugin, re-read because it said its display changed (Sixteen04, πClideaN do
    // that all the time). Then a control the player is moving keeps the player's value: overwriting it, and dropping
    // the move not yet passed on, made Sixteen04's sliders spring back and look stuck.
    void refreshProxies(int s, bool fresh = true)
    {
        Slot& sl = slots_[s];
        Hosted* h;
        { std::lock_guard<std::mutex> lk(uiMutex_); h = sl.ui; }
        sl.proxySyncing.store(true, std::memory_order_release);
        std::vector<std::string> names((size_t)kProxyTotal);   // empty: the generic knob for it hides (HideOnInvalidName)
        std::vector<float> values((size_t)kProxyTotal, 0.0f);
        const int nk = h ? (int)h->toParam.size() : 0;
        for (int k = 0; k < nk; ++k)
        {
            const int t = h->toParam[(size_t)k];
            if (t < 0) continue;
            char buf[256] = {0};
            h->fx->dispatcher(h->fx, effGetParamName, t, 0, buf, 0.0f);
            buf[63] = 0;
            names[(size_t)k] = buf[0] ? buf : ("P" + std::to_string(t + 1));
            values[(size_t)k] = h->fx->getParameter(h->fx, t);
        }
        { std::lock_guard<std::mutex> lk(uiMutex_); sl.proxyName.swap(names); }
        const uint32_t now = (uint32_t)nowMs();
        for (int k = 0; k < proxyTotal(s); ++k)
        {
            const int pi = proxyParam(s, k);
            if (!fresh && (touchedRecently(s, k, now) || (sl.proxyDirty[k / 32].load(std::memory_order_acquire) & (1u << (k % 32)))))
                continue;   // being moved: the player's value wins
            if (std::fabs(getNormalised(pi) - values[(size_t)k]) > 1e-6f)
            {
                tlQuiet_ = true;
                setNormalised(pi, values[(size_t)k]);
                tlQuiet_ = false;
                markAutomate(pi);
            }
        }
        if (fresh) for (auto& w : sl.proxyDirty) w.store(0, std::memory_order_release);   // the values just came from the plugin
        sl.proxySyncing.store(false, std::memory_order_release);
        syncQl(s);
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
        syncQl(s);   // the Q-Links now drive this panel's controls
        displayUpdatePending_.store(true, std::memory_order_release);
    }

    // ----- Q-Link parameters ------------------------------------------------------------------
    // Which hosted parameter Q-Link q of page k of slot s drives right now (-1: none).
    int qlTarget(int s, int k, int q) const
    {
        if (!gSessionQlKnown) return -1;
        const int p = panelOf(getNormalised(slotParam(s, spPanel)));
        const int t = gSessionQl.target[s][p][k][q];
        return t < proxyTotal(s) ? t : -1;
    }
    int qlProxy(int index) const   // the proxy parameter a QL parameter stands for, or -1
    {
        const int s = (index - kQlBase) / kQlPerSlot, r = (index - kQlBase) % kQlPerSlot;
        const int t = qlTarget(s, r / 16, r % 16);
        return t >= 0 ? proxyParam(s, t) : -1;
    }
    static int qlParam(int s, int k, int q) { return kQlBase + s * kQlPerSlot + k * 16 + q; }

    // Proxy t of slot s changed: the QL parameters standing for it follow (any thread, no locks).
    void mirrorQl(int s, int t)
    {
        if (!gSessionQlKnown) return;
        const int p = panelOf(getNormalised(slotParam(s, spPanel)));
        const float v = getNormalised(proxyParam(s, t));
        for (int k = 0; k < kMaxPages; ++k)
            for (int q = 0; q < 16; ++q)
                if (gSessionQl.target[s][p][k][q] == t)
                {
                    const int qi = qlParam(s, k, q);
                    if (std::fabs(getNormalised(qi) - v) > 1e-6f)
                    {
                        const bool was = tlQuiet_;
                        tlQuiet_ = true;
                        setNormalised(qi, v);
                        tlQuiet_ = was;
                        markAutomate(qi);
                    }
                }
    }
    // The panel or the plugin changed: every QL of slot s takes its new target's value.
    void syncQl(int s)
    {
        for (int k = 0; k < kMaxPages; ++k)
            for (int q = 0; q < 16; ++q)
            {
                const int t = qlTarget(s, k, q);
                const float v = t >= 0 ? getNormalised(proxyParam(s, t)) : 0.0f;
                const int qi = qlParam(s, k, q);
                if (std::fabs(getNormalised(qi) - v) > 1e-6f)
                {
                    tlQuiet_ = true;
                    setNormalised(qi, v);
                    tlQuiet_ = false;
                    markAutomate(qi);
                }
            }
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
                        lanes::clog("Coupler: cannot load preset %s", sl.presetFiles[(size_t)want].path.c_str());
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
    // Beside Coupler's folder, not in it: installing an update replaces the folder (2.2.3; it was inside until then).
    // Which plugins can send MIDI (2.6): checked once per plugin file and remembered in "Coupler plugin check.txt"
    // beside the favorites (size and date of each library, so an updated plugin is checked again).
    std::string midiCachePath() const
    {
        const size_t slash = own_.rfind('/');
        return (slash == std::string::npos ? own_ : own_.substr(0, slash)) + "/Coupler plugin check.txt";
    }
    void checkMidiSenders()
    {
        std::map<std::string, std::string> cache;   // binary path -> "size mtime flag"
        std::string text;
        if (!own_.empty() && skin::readText(midiCachePath(), text))
        {
            size_t pos = 0;
            while (pos < text.size())
            {
                size_t eol = text.find('\n', pos);
                if (eol == std::string::npos) eol = text.size();
                const std::string line = text.substr(pos, eol - pos);
                pos = eol + 1;
                const size_t tab = line.find('\t');
                if (line.empty() || line[0] == '#' || tab == std::string::npos) continue;
                cache[line.substr(tab + 1)] = line.substr(0, tab);
            }
        }
        std::string out = "# Coupler: which plugins can send MIDI (size date 1/0 <TAB> library). Delete to check again.\n";
        int senders = 0, checked = 0;
        for (size_t i = 0; i < plugins_.size(); ++i)
        {
            const std::string& bin = plugins_[i].binary;
            long long size = -1, mtime = -1;
#if !defined(_WIN32)
            struct stat st;
            if (stat(bin.c_str(), &st) == 0) { size = (long long)st.st_size; mtime = (long long)st.st_mtime; }
#endif
            const std::string key = std::to_string(size) + " " + std::to_string(mtime) + " ";
            bool yes;
            const auto it = cache.find(bin);
            if (it != cache.end() && it->second.size() == key.size() + 1 && it->second.compare(0, key.size(), key) == 0)
                yes = it->second.back() == '1';
            else { yes = lanes::sendsMidi(bin); ++checked; }
            sendsMidi_[i + 1].store(yes ? 2 : 1, std::memory_order_relaxed);
            senders += yes ? 1 : 0;
            out += key + (yes ? "1" : "0") + "\t" + bin + "\n";
        }
        if (!own_.empty() && out != text) writeAtomically(midiCachePath(), out);
        midiChecked_.store(true, std::memory_order_release);
        for (int s = 0; s < kSlots; ++s) rebuildChoices(s, 0);   // the lists are right from the start
        for (int s = 0; s < kSlots; ++s) slots_[s].listApplied = listed(s) ? listMode(s) : 0;
        lanes::clog("plugins: %d found, %d can send MIDI (%d checked now, the rest remembered)", (int)plugins_.size(), senders, checked);
        for (size_t i = 0; i < plugins_.size(); ++i)
            lanes::clog("  %s %s", sendsMidi_[i + 1].load() == 2 ? "MIDI " : "sound", plugins_[i].name.c_str());
    }

    // 2.6.2: the favorite whose outline each slot's pages use, kept in "Coupler outline.txt" beside the favorites
    // ("seq <folder>" / "snd <folder>"): the one last loaded in that slot.
    std::string outlinePath() const
    {
        const size_t slash = own_.rfind('/');
        return (slash == std::string::npos ? own_ : own_.substr(0, slash)) + "/Coupler outline.txt";
    }
    std::string outlineFolder(int s) const
    {
        std::string text;
        if (own_.empty() || !skin::readText(outlinePath(), text)) return std::string();
        const std::string key = std::string(kSlotId[s]) + " ";
        size_t pos = 0;
        while (pos < text.size())
        {
            size_t eol = text.find('\n', pos);
            if (eol == std::string::npos) eol = text.size();
            if (text.compare(pos, key.size(), key) == 0) return text.substr(pos + key.size(), eol - pos - key.size());
            pos = eol + 1;
        }
        return std::string();
    }
    // A favorite was loaded in slot s: from the next MPC restart its pages show its own outline (worker thread).
    void preferOutline(int s, const std::string& folder)
    {
        if (own_.empty() || folder.empty() || outlineFolder(s) == folder) return;
        Favorites fav;
        { std::lock_guard<std::mutex> lk(favMutex_); fav = favorites_; }
        if (!fav.find(s, folder)) return;
        std::string text = "# Coupler: the favorite whose Q-Link outline each slot's pages use (the one last loaded).\n";
        for (int t = 0; t < kSlots; ++t)
        {
            const std::string f = t == s ? folder : outlineFolder(t);
            if (!f.empty()) text += std::string(kSlotId[t]) + " " + f + "\n";
        }
        writeAtomically(outlinePath(), text);
        lanes::clog("slot %s: outline from %s after the next MPC restart", kSlotId[s], folder.c_str());
        skinDirty_ = true;   // 2.7.4: written once nothing has loaded for a few seconds (rebuilding it held up every load)
    }

    std::string favoritesPath() const
    {
        const size_t slash = own_.find_last_of('/');
        return (slash == std::string::npos ? own_ : own_.substr(0, slash)) + "/Coupler favorites.txt";
    }
    std::string oldFavoritesPath() const { return own_ + "/favorites.txt"; }

    void loadFavorites(Favorites& f) const
    {
        f = Favorites();
        std::string text;
        if (own_.empty() || (!skin::readText(favoritesPath(), text) && !skin::readText(oldFavoritesPath(), text))) return;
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
        const long long t0 = nowMs();
        const bool ok = writeSkinNow();
        lanes::clog("skin written in %lld ms", nowMs() - t0);
        return ok;
    }
    bool writeSkinNow()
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
        std::vector<json::Value> laterTabs;   // the build's pages after GEN (SETUP) go after SEQ (F2) and SOUND (F3)
        int fxSubOfTab[16] = {};              // 2.7: built Q-Link Tab number of an "FX n" page -> its RACK sub-tab (1-based)
        for (size_t i = 0; i < tabs->items.size();)
        {
            json::Value* f = tabs->items[i].get("fnKeyIndex");
            const json::Value* nm = tabs->items[i].get("tabName");
            if (f && nm && nm->text.rfind("FX ", 0) == 0)
            {
                // the MIDI effects pages are sub-pages of RACK (F1): all six function keys are taken
                const int sub = std::atoi(nm->text.c_str() + 3);
                const int builtTab = (int)f->asInt() + 1;
                if (builtTab >= 0 && builtTab < 16) fxSubOfTab[builtTab] = sub + 1;
                f->text = "0";
                if (json::Value* si = tabs->items[i].get("fnKeySubIndex")) si->text = std::to_string(sub);
                else tabs->items[i].add("fnKeySubIndex", json::Value::num(sub));
                laterTabs.push_back(tabs->items[i]);
                tabs->items.erase(tabs->items.begin() + (long)i);
                continue;
            }
            if (f && f->asInt() >= 2)
            {
                f->text = std::to_string(f->asInt() + 1);
                laterTabs.push_back(tabs->items[i]);
                tabs->items.erase(tabs->items.begin() + (long)i);
            }
            else ++i;
        }

        Favorites fav;
        { std::lock_guard<std::mutex> lk(favMutex_); fav = favorites_; }
        const Favorites& favList = fav;   // (a later "fav" is the page maps)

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
        m.keepReplacements = false;
        m.flattenPages = true;        // the MPC's tap-to-select-Q-Link-bank needs the controls straight on the tab   // proxies serve many plugins: always show the loaded plugin's own value text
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
                    for (json::Value& e : qMap->items)   // and their Q-Link maps with them
                        if (json::Value* t = e.get("Tab"))
                        {
                            const long long tn = t->asInt();
                            if (tn >= 0 && tn < 16 && fxSubOfTab[tn])   // an FX page: RACK's sub-tab
                            {
                                t->text = "1";
                                if (json::Value* st = e.get("SubTab")) st->text = std::to_string(fxSubOfTab[tn]);
                            }
                            else if (tn >= 3) t->text = std::to_string(tn + 1);
                        }
                }

        // generic page: Q-Link q -> template knob m (the GEN tab's map points at Seq P1..P16)
        int genQ[16];
        for (int& g : genQ) g = -1;
        if (const json::Value* ql = genericQ.isObject() ? genericQ.get("Q-Links") : nullptr)
            for (const auto& kv : ql->members)
            {
                const int q = std::atoi(kv.first.c_str() + (kv.first.rfind("Q-Link ", 0) == 0 ? 7 : 0)) - 1;
                const long long v = kv.second.asInt(-1) - proxyParam(0, 0);
                if (q >= 0 && q < 16 && v >= 0 && v < 16) genQ[q] = (int)v;
            }
        QlTable table;
        std::vector<int> maps[kSlots][kPanelSteps];
        // 2.4.1: favorites with more than 8 pages get pages 9-16 on F5 (Sequencer) and F6 (Sound Source), as far
        // as the MPC's 32 tabs allow (RACK, 8 + 8 slot pages and SETUP come first).
        int overflow[kSlots] = {0, 0};
        {
            int room = kMaxTabs - 1 - kSlots * kMaxPages - (int)laterTabs.size();
            for (int s = 0; s < kSlots; ++s)
            {
                int most = 0;
                for (int p = 1; p <= kMaxFavorites; ++p)
                {
                    const size_t i = (size_t)(s * kMaxFavorites + p - 1);
                    if (m.usable(i)) most = std::max(most, (int)m.pageCount(i));
                }
                overflow[s] = std::max(0, std::min({most - kMaxPages, kMaxAllPages - kMaxPages, room}));
                room -= overflow[s];
            }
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
            pages = std::min(pages, kMaxPages + overflow[s]);
            sl.paramBase = proxyParam(s, 0);
            sl.paramCount = kProxies;
            sl.fnKey = 1 + s;   // Sequencer F2, Sound Source F3 (8 pages each: press again for the next)
            sl.overflowFnKey = 4 + s;   // pages 9-16: Sequencer F5, Sound Source F6 (after SETUP on F4)
            // Q-Link targets. Each page banks the way the first favorite on it does (its own Bank Direction and
            // rectangles, unchanged, so the knobs and outlines behave as on that plugin's own screen); other
            // favorites and the generic knobs are put at the same place in that bank order.
            struct PageMap { bool have = false; std::string dir = "Column"; const json::Value* q = nullptr; };
            std::vector<json::Value> qFiles((size_t)kMaxFavorites + 1);
            std::vector<std::vector<PageMap>> fav((size_t)kMaxFavorites + 1, std::vector<PageMap>((size_t)kMaxPages));
            std::vector<bool> ownMap((size_t)kMaxFavorites + 1, false);
            std::string pageDir[kMaxPages];
            bool pageHasFav[kMaxPages] = {};
            for (int k = 0; k < kMaxPages; ++k) pageDir[k] = "Column";
            sl.pageBounds.assign((size_t)kMaxAllPages, nullptr);
            // 2.6.2: the favorite last loaded in this slot goes first, so its own outline and bank order are the
            // ones a page shows (after the next MPC restart); the others follow in their places
            std::vector<int> favOrder;
            {
                const std::string pref = outlineFolder(s);
                for (int p = 1; p <= kMaxFavorites; ++p)
                    if (!pref.empty() && favList.at[s][p] == pref) favOrder.push_back(p);
                for (int p = 1; p <= kMaxFavorites; ++p)
                    if (favOrder.empty() || favOrder[0] != p) favOrder.push_back(p);
            }
            for (int p : favOrder)
            {
                const size_t i = (size_t)(s * kMaxFavorites + p - 1);
                if (!sl.stepOf[i]) continue;
                std::string qt;
                const json::Value* map = nullptr;
                if (skin::readText(sources[i].skinDir + "/Q-Links.json", qt) && json::parse(qt, qFiles[(size_t)p]))
                    if (const json::Value* sm = qFiles[(size_t)p].get("Screen Mode Q-Links")) map = sm->get("map");
                ownMap[(size_t)p] = map != nullptr;
                for (int k = 0; k < kMaxPages && k < (int)m.pageCount(i); ++k)
                {
                    PageMap& pm = fav[(size_t)p][(size_t)k];
                    int fn = 0, sub = 0;
                    m.pageKey(i, (size_t)k, fn, sub);
                    if (map)
                        for (const json::Value& e : map->items)
                        {
                            const json::Value* t = e.get("Tab");
                            const json::Value* st2 = e.get("SubTab");
                            if (!t || t->asInt() != fn + 1 || (st2 ? st2->asInt() : 1) != sub + 1) continue;
                            pm.have = true;
                            if (const json::Value* bd = e.get("Bank Direction")) pm.dir = bd->text;
                            pm.q = e.get("Q-Links");
                            break;
                        }
                    if (!pageHasFav[k])   // the first favorite with this page decides how it banks
                    {
                        pageHasFav[k] = true;
                        pageDir[k] = pm.dir;
                        sl.pageBounds[(size_t)k] = m.pageBounds(i, (size_t)k);
                    }
                }
            }
            // 2.4.1: a favorite whose panel uses parameters past the last proxy gets the ones it uses packed onto
            // the proxies, in order (πClideaN: 1119 parameters up to 4095). Others keep parameter k on proxy k.
            std::vector<std::vector<int>> packed((size_t)kPanelSteps);
            for (int p = 1; p <= kMaxFavorites; ++p)
            {
                const size_t i = (size_t)(s * kMaxFavorites + p - 1);
                if (!sl.stepOf[i]) continue;
                std::set<int> used = m.paramsOf(i);
                if (const json::Value* sm = qFiles[(size_t)p].get("Screen Mode Q-Links"))
                    if (const json::Value* mp = sm->get("map"))
                        for (const json::Value& e : mp->items)
                            if (const json::Value* ql = e.get("Q-Links"))
                                for (const auto& kv : ql->members)
                                    if (kv.second.asInt(-1) >= 0 && kv.second.asInt(-1) < 1000000) used.insert((int)kv.second.asInt(-1));
                if (used.empty() || *used.rbegin() < proxyTotal(s)) continue;
                packed[(size_t)p].assign(used.begin(), used.end());
                if ((int)packed[(size_t)p].size() > proxyTotal(s))
                {
                    lanes::clog("Coupler: %s's panel uses %d parameters; only the first %d work", sources[i].name.c_str(),
                             (int)packed[(size_t)p].size(), proxyTotal(s));
                    packed[(size_t)p].resize((size_t)proxyTotal(s));
                }
            }
            // plugin parameter n of favorite p -> proxy number, or -1
            auto proxyFor = [&packed, s](int p, int n) -> int {
                const std::vector<int>& v = packed[(size_t)p];
                if (v.empty()) return n >= 0 && n < proxyTotal(s) ? n : -1;
                const auto it = std::lower_bound(v.begin(), v.end(), n);
                return it != v.end() && *it == n ? (int)(it - v.begin()) : -1;
            };
            sl.hostParam = [&sl, &proxyFor, s](int src, int n) -> int {
                const int p = src >= 0 && src < (int)sl.stepOf.size() ? sl.stepOf[(size_t)src] : 0;
                const int k = proxyFor(p, n);
                return k >= 0 ? proxyParam(s, k) : -1;
            };
            sl.proxyOf = [s](int host) -> int { int ss = 0, k = 0; return proxyAt(host, ss, k) && ss == s ? k : -1; };
            auto place = [](const std::string& fromDir, const std::string& toDir, int q) {   // 0-based q -> 0-based q
                const int* from = bankOrder(fromDir);
                const int* to = bankOrder(toDir);
                for (int j = 0; j < 16; ++j) if (from[j] == q + 1) return to[j] - 1;
                return q;
            };
            for (int k = 0; k < kMaxPages; ++k)   // generic knobs (the GEN map banks by Column)
                for (int q = 0; q < 16; ++q)
                    if (genQ[q] >= 0 && k < kGenericPages) table.target[s][0][k][place("Column", pageDir[k], q)] = (short)(k * 16 + genQ[q]);
            for (int p = 1; p <= kMaxFavorites; ++p)
            {
                const size_t i = (size_t)(s * kMaxFavorites + p - 1);
                if (!sl.stepOf[i]) continue;
                for (int k = 0; k < kMaxPages && k < (int)m.pageCount(i); ++k)
                {
                    const PageMap& pm = fav[(size_t)p][(size_t)k];
                    if (!ownMap[(size_t)p])   // no Q-Links.json: the MPC maps parameters in order, 16 a page
                    {
                        for (int q = 0; q < 16; ++q) table.target[s][p][k][place("Column", pageDir[k], q)] = (short)proxyFor(p, k * 16 + q);
                        continue;
                    }
                    if (!pm.q) continue;
                    for (const auto& kv : pm.q->members)
                    {
                        const int q = std::atoi(kv.first.c_str() + (kv.first.rfind("Q-Link ", 0) == 0 ? 7 : 0)) - 1;
                        const long long v = kv.second.asInt(-1);
                        if (q < 0 || q >= 16 || v < 0 || v >= 1000000) continue;
                        const int pk = proxyFor(p, (int)v);
                        if (pk >= 0) table.target[s][p][k][place(pm.dir, pageDir[k], q)] = (short)pk;
                    }
                }
            }
            // Pages 9-16 (F5/F6) have no QL parameters: their Q-Links point straight at the proxies of the first
            // favorite with that page, banked and outlined as on its own screen.
            struct Overflow { std::string dir = "Column"; int target[16]; };
            std::vector<Overflow> over((size_t)std::max(0, pages - kMaxPages));
            for (int k = kMaxPages; k < pages; ++k)
            {
                Overflow& o = over[(size_t)(k - kMaxPages)];
                for (int& x : o.target) x = -1;
                for (int p : favOrder)
                {
                    const size_t i = (size_t)(s * kMaxFavorites + p - 1);
                    if (!sl.stepOf[i] || k >= (int)m.pageCount(i)) continue;
                    sl.pageBounds[(size_t)k] = m.pageBounds(i, (size_t)k);
                    int fn = 0, sub = 0;
                    m.pageKey(i, (size_t)k, fn, sub);
                    const json::Value* map = nullptr;
                    if (const json::Value* sm = qFiles[(size_t)p].get("Screen Mode Q-Links")) map = sm->get("map");
                    if (!map)
                        for (int q = 0; q < 16; ++q) { const int pk = proxyFor(p, k * 16 + q); o.target[q] = pk >= 0 ? proxyParam(s, pk) : -1; }
                    else
                        for (const json::Value& e : map->items)
                        {
                            const json::Value* tb = e.get("Tab");
                            const json::Value* st2 = e.get("SubTab");
                            if (!tb || tb->asInt() != fn + 1 || (st2 ? st2->asInt() : 1) != sub + 1) continue;
                            if (const json::Value* bd = e.get("Bank Direction")) o.dir = bd->text;
                            if (const json::Value* ql = e.get("Q-Links"))
                                for (const auto& kv : ql->members)
                                {
                                    const int q = std::atoi(kv.first.c_str() + (kv.first.rfind("Q-Link ", 0) == 0 ? 7 : 0)) - 1;
                                    const long long v = kv.second.asInt(-1);
                                    if (q < 0 || q >= 16 || v < 0 || v >= 1000000) continue;
                                    const int pk = proxyFor(p, (int)v);
                                    o.target[q] = pk >= 0 ? proxyParam(s, pk) : -1;
                                }
                            break;
                        }
                    break;   // the first favorite with this page
                }
            }
            // Bind the controls on each page's Q-Links to that page's QL parameters, so the MPC outlines and
            // highlights them. The generic knobs stay on their proxies on a page a favorite also uses: two
            // controls on one QL (one of them hidden) confused the MPC's highlight (2.2.2).
            sl.rebind = [&table, &sl, s](int src, int page, int n) -> int {
                if (page < 0 || page >= kMaxPages) return -1;
                // 2.4.4: generic knobs are bound on every page again (they were left on their proxies on pages a
                // favorite uses, 2.2.2, so tapping them never selected a Q-Link bank)
                const int p = src < 0 ? 0 : (src < (int)sl.stepOf.size() ? sl.stepOf[(size_t)src] : 0);
                if (src >= 0 && p == 0) return -1;
                for (int q = 0; q < 16; ++q)
                    if (table.target[s][p][page][q] == n) return qlParam(s, page, q);
                return -1;
            };
            std::vector<std::string> dirs(pageDir, pageDir + kMaxPages);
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
            for (int p = 0; p < kPanelSteps; ++p) maps[s][p] = packed[(size_t)p];
            // Q-Links: knob q of page k is always QL(s, k, q); Coupler points it at the panel on show
            if (qMap && genericQ.isObject())
                for (int k = 0; k < pages && k < kMaxPages; ++k)
                {
                    json::Value e = genericQ;
                    if (json::Value* t = e.get("Tab")) t->text = std::to_string(2 + s);
                    if (json::Value* t = e.get("SubTab")) t->text = std::to_string(k + 1);
                    if (json::Value* d = e.get("Bank Direction")) d->text = dirs[(size_t)k];   // the page's first favorite's
                    if (json::Value* ql = e.get("Q-Links"))
                        for (auto& kv : ql->members)
                        {
                            const int q = std::atoi(kv.first.c_str() + (kv.first.rfind("Q-Link ", 0) == 0 ? 7 : 0)) - 1;
                            if (q >= 0 && q < 16) kv.second.text = std::to_string(qlParam(s, k, q));
                        }
                    qMap->push(std::move(e));
                }
            if (qMap && genericQ.isObject())
                for (int k = kMaxPages; k < pages; ++k)
                {
                    const Overflow& o = over[(size_t)(k - kMaxPages)];
                    json::Value e = genericQ;
                    if (json::Value* t = e.get("Tab")) t->text = std::to_string(sl.overflowFnKey + 1);
                    if (json::Value* t = e.get("SubTab")) t->text = std::to_string(k - kMaxPages + 1);
                    if (json::Value* d = e.get("Bank Direction")) d->text = o.dir;
                    if (json::Value* ql = e.get("Q-Links"))
                        for (auto& kv : ql->members)
                        {
                            const int q = std::atoi(kv.first.c_str() + (kv.first.rfind("Q-Link ", 0) == 0 ? 7 : 0)) - 1;
                            if (q >= 0 && q < 16) kv.second.text = std::to_string(o.target[q]);
                        }
                    qMap->push(std::move(e));
                }
        }
        for (const json::Value& t : laterTabs) m.appendTab(t);
        m.sortTabs();
        {
            std::lock_guard<std::mutex> lk(gSessionMutex);   // the first skin of this MPC run is the one on screen
            if (!gSessionQlKnown)
            {
                gSessionQl = table;
                for (int s = 0; s < kSlots; ++s) for (int p = 0; p < kPanelSteps; ++p) gSessionMap[s][p] = maps[s][p];
                gSessionQlKnown = true;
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
                if (!p) note = "Full (12 favorites)";
                else if (mb > kArtBudgetMB)
                {
                    char t[48];
                    std::snprintf(t, sizeof t, "Too much art (%.0f/%.0f MB)", mb, kArtBudgetMB);
                    note = t;
                    lanes::clog("favorite %s refused: artwork %.0f MB with it, limit %.0f MB", folder.c_str(), mb, kArtBudgetMB);
                }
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
        slots_[s].choicesDirty.store(true, std::memory_order_release);   // Favorites Only lists follow
    }

    void workerLoop()
    {
        while (running_.load())
        {
            bool any = false;
            logMoves();
            logTransport();
            if (nowMs() - statAt_ >= 10000)   // what reached where, every 10 s while anything moves (the log)
            {
                statAt_ = nowMs();
                const uint32_t seq = statSeqOut_.load(std::memory_order_relaxed), a0 = statAlsa_[0].load(std::memory_order_relaxed),
                               a1 = statAlsa_[1].load(std::memory_order_relaxed), fed = statFed_.load(std::memory_order_relaxed);
                if (seq != lastStat_[0] || a0 != lastStat_[1] || a1 != lastStat_[2] || fed != lastStat_[3])
                    lanes::clog("events so far: sequencer out %u (its ALSA port %u, sound source's port %u), sound source in %u; "
                                "clip %d, pads to sound %d, seq mute %d, seq list %d",
                                seq, a0, a1, fed, getInt(kClipMode), (int)getBool(kPadsToSound), (int)getBool(slotParam(0, spMute)), listMode(0));
                lastStat_[0] = seq; lastStat_[1] = a0; lastStat_[2] = a1; lastStat_[3] = fed;
            }
            for (int s = 0; s < kSlots; ++s)
            {
                Slot& sl = slots_[s];
                if (Hosted* r = sl.retired.exchange(nullptr, std::memory_order_acq_rel))   // free what the audio thread let go
                {
                    { std::lock_guard<std::mutex> lk(uiMutex_); if (r == sl.ui) r = nullptr; }
                    if (r) unload(r);   // outside the lock: freeing a big synth must not stall the screen
                }
                const int fw = sl.favoriteWanted.exchange(-1, std::memory_order_acq_rel);
                if (fw >= 0) toggleFavorite(s, fw == 1);
                if (sl.panelTouched.exchange(false, std::memory_order_acq_rel)) syncPanel(s);
                if (s == 0)   // the SETUP page's "Seq Out" status follows the port
                {
                    const int l = alsa_.outListeners();
                    if (l != lastListeners_ || seqOutTouched_.exchange(false, std::memory_order_acq_rel))
                    {
                        lastListeners_ = l;
                        // 2.7.6: the value moves with the status (0 no port, 1/3 port open, 2/3 off in Prefs, 1 listening),
                        // so the MPC redraws the text: with the value always 0 the device showed no text at all
                        const float code = l > 0 ? 1.0f : l == 0 ? 2.0f / 3.0f : (alsa_.available() ? 1.0f / 3.0f : 0.0f);
                        tlQuiet_ = true;
                        setNormalised(kSeqOutStatus, code);
                        tlQuiet_ = false;
                        markAutomate(kSeqOutStatus);
                        displayUpdatePending_.store(true, std::memory_order_release);
                        lanes::clog("Seq Out: %s", l > 0 ? "MPC listening" : l == 0 ? "off in Prefs > MIDI" : (alsa_.available() ? "port open" : "no MIDI port"));
                    }
                }
                if (sl.choicesDirty.exchange(false, std::memory_order_acq_rel))
                {
                    std::lock_guard<std::mutex> loadLock(loaderMutex_);
                    resyncPicker(s);
                }
                if (sl.presetWanted.exchange(false, std::memory_order_acq_rel))
                {
                    std::lock_guard<std::mutex> loadLock(loaderMutex_);
                    applyPreset(s);
                }
                // updateDisplay: some plugins send it all the time (πClideaN while playing); re-reading 1000+ names
                // and values each time kept the worker busy inside the plugin, so at most every 250 ms (2.4.5)
                if (!sl.configDirty.load(std::memory_order_acquire) && sl.namesDirty.load(std::memory_order_acquire) &&
                    nowMs() - sl.namesReadAt >= 250)
                {
                    sl.namesDirty.store(false, std::memory_order_release);
                    sl.namesReadAt = nowMs();
                    std::lock_guard<std::mutex> loadLock(loaderMutex_);
                    refreshProxies(s, false);
                    any = true;
                    continue;
                }
                if (!sl.configDirty.exchange(false, std::memory_order_acq_rel)) continue;
                std::lock_guard<std::mutex> loadLock(loaderMutex_);
                const int want = pluginIndexOf(s, getNormalised(slotParam(s, spPlugin)));
                const bool changed = want != sl.loadedIndex;
                if (changed && locked(s) && !restoring_.load() && nowMs() - bornAt_ > 3000)
                {
                    pickerToLoaded(s, sl.loadedIndex);   // locked: the picker springs back, nothing loads
                    continue;
                }
                if (changed && !restoring_.load() && nowMs() - sl.pickerMovedAt.load(std::memory_order_acquire) < kPickerSettleMs)
                {
                    // still turning: loading every plugin passed on the way made the knob choppy, so wait
                    sl.configDirty.store(true, std::memory_order_release);
                    continue;
                }
                if (changed)
                {
                    lanes::clog("slot %s: picker %.4f (list %d, %d choices) -> load %s (was %s)", kSlotId[s], getNormalised(slotParam(s, spPlugin)),
                                listMode(s), slots_[s].choiceCount.load(), want > 0 ? plugins_[(size_t)want - 1].name.c_str() : "None",
                                sl.loadedIndex > 0 ? plugins_[(size_t)sl.loadedIndex - 1].name.c_str() : "None");
                    if (want > 0) alsa_.beforeLoad(s);
                    const long long tl = nowMs();
                    Hosted* h = want > 0 ? load(s, want) : nullptr;
                    if (want > 0) lanes::clog("slot %s: %s opened in %lld ms (picker rested %lld ms)", kSlotId[s], plugins_[(size_t)want - 1].name.c_str(),
                                              nowMs() - tl, tl - sl.pickerMovedAt.load(std::memory_order_acquire));
                    {
                        std::lock_guard<std::mutex> lk(uiMutex_);
                        sl.missingFolder.clear();
                        sl.missingState.clear();
                    }
                    install(s, h, want);
                    alsa_.setSlot(s, h ? plugins_[(size_t)want - 1].name : std::string());
                }
                if (changed) scanPresets(s);
                refreshProxies(s, changed);
                if (changed && want > 0) preferOutline(s, plugins_[(size_t)want - 1].folder);
                if (changed) lastBusyAt_ = nowMs();
                syncPreset(s);
                if (changed) syncPanel(s);
                any = true;
            }
            if (any) displayUpdatePending_.store(true, std::memory_order_release);
            if (skinDirty_ && nowMs() - lastBusyAt_ > 4000 && !slots_[0].configDirty.load() && !slots_[1].configDirty.load())
            {
                skinDirty_ = false;
                std::lock_guard<std::mutex> loadLock(loaderMutex_);
                writeSkin();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
    }

    std::string own_;
    std::vector<PluginEntry> plugins_;
    std::unique_ptr<std::atomic<uint8_t>[]> sendsMidi_;   // per plugin index: 0 not checked, 1 no, 2 opens an ALSA MIDI port
    std::atomic<bool> midiChecked_{false};
    std::atomic<uint32_t> statSeqOut_{0}, statFed_{0}, statAlsa_[kSlots] = {};   // audio thread counts, for the log
    long long statAt_ = 0;                                 // worker
    uint32_t lastStat_[4] = {};                            // worker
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
    lanes::MidiFx midiFx_;                  // audio thread
    mpc::MidiEvent fxIn_[kMaxEvents];       // audio thread

    lanes::FxSettings fxSettings() const
    {
        lanes::FxSettings f;
        f.on = getBool(kFxOn);
        f.keep = get(kFxChance) * 0.01f;
        f.humMs = get(kFxHumTime);
        f.humVel = get(kFxHumVel) * 0.01f;
        f.scale = getInt(kFxScale); f.root = getInt(kFxRoot);
        f.octChance = get(kFxOctChance) * 0.01f; f.octRange = getInt(kFxOctRange);
        f.chord = getInt(kFxChord); f.voicing = getInt(kFxVoicing);
        f.strumMs = get(kFxStrum);
        f.ratChance = get(kFxRatchet) * 0.01f; f.ratCount = getInt(kFxRatCount); f.ratRate = getInt(kFxRatRate);
        f.ratFade = get(kFxRatFade) * 0.01f;
        f.delay = getInt(kFxDelay); f.dlyRepeats = getInt(kFxDlyRepeats); f.dlyDecay = get(kFxDlyDecay) * 0.01f;
        f.dlyPitch = getInt(kFxDlyPitch);
        f.arp = getInt(kFxArp); f.arpRate = getInt(kFxArpRate); f.arpOct = getInt(kFxArpOct); f.arpGate = get(kFxArpGate) * 0.01f;
        return f;
    }
    bool lastSeqMuted_ = false;
    bool lastPadsToSound_ = false;
    int lastClipMode_ = 0;
    int lastListeners_ = -2;   // worker thread
    std::atomic<int> loadedShown_[kSlots] = {};   // 2.7.6: plugin index loaded per slot, for the program name
    std::atomic<bool> seqOutTouched_{false};   // 2.7.6: the user turned the Seq Out readout: put it back
    std::atomic<bool> displayUpdatePending_{false};
    std::atomic<uint32_t> automatePending_[kAutomateWords] = {};
    static constexpr int kNotifyBudget = 48;   // host notifications per 50 ms (audio thread)
    int notifyCursor_ = 0;                     // audio thread
    int framesSinceDisplayUpdate_ = 1 << 20;
    static thread_local Hosted* constructing_;
};

thread_local Hosted* Coupler::constructing_ = nullptr;
thread_local bool Coupler::tlQuiet_ = false;
thread_local bool Coupler::tlFromQl_ = false;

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
