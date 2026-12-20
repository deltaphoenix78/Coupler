// Lanes - an MPC instrument that hosts other MPC plugins, by deltaphoenix78
//
// WHAT IT DOES
//   Lanes is one instrument on one MPC track that loads up to four other
//   MPC plugins (built with the MPC Plugin SDK) into slots A-D and wires them
//   together with an internal MIDI bus. The usual use is a MIDI sequencer in
//   slot A playing a synth in slot B: the MPC throws away MIDI that a plugin
//   sends, but here Lanes is the sequencer's host, so it catches the notes
//   and hands them to the synth. Everything plays out of this one track, so it
//   records into clips like any other instrument.
//
// SIGNAL FLOW (per audio block)
//   track MIDI --+
//                +-> slot A -(MIDI out)-+   each slot picks one MIDI source:
//                +-> slot B <-----------+   Off, the track, or another slot's
//                +-> slot C                 MIDI output. Channel filter and
//                +-> slot D                 transpose are applied on the way in.
//   slot audio -> level / pan / mute -> sum -> master volume -> outputs 1/2
//
//   Slots run in order A, B, C, D. MIDI from an earlier slot reaches a later
//   one in the same block; MIDI going "backwards" (D -> A) arrives one block
//   later (a few milliseconds). Put sequencers in the earlier slots.
//
// CONTROLS
//   Each slot's page shows 16 "proxy" controls that follow the hosted plugin's
//   own parameters (names and values come from the plugin). "Ctl Bank" picks
//   which 16 of the plugin's parameters are shown when it has more than 16.
//
// THREADS (see docs/host-contract.md)
//   * The audio thread never loads, frees or locks anything. Plugins are
//     loaded on a small worker thread (or the UI thread during a project load)
//     and handed over through atomics: pending -> active -> retired.
//   * Parameter writes can arrive on any thread, so proxy changes only set a
//     bit; the audio thread forwards them to the hosted plugin before the next
//     block.
//   * UI-thread queries (names, value text, state) go through uiMutex_, and an
//     instance is only freed under that mutex after the audio thread let go.
//
// LIMITS
//   * Only plugins in the same "VST2 Plugins" folder as Lanes are listed,
//     and only instruments (MIDI sequencers are instruments in the SDK).
//   * Hosted plugins' own touch skins are not shown: their controls appear as
//     generic knobs on the slot page.
//   * Standalone MPCs (Linux) only; the desktop MPC software build is not
//     supported yet.

#include "mpc_plugin.h"
#include "alsa_bridge.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
  #include <dirent.h>
  #include <dlfcn.h>
  #include <sys/stat.h>
#endif

namespace {

constexpr int kSlots         = 4;
constexpr int kProxies       = 16;      // controls per slot page
constexpr int kMaxPlugins    = 500;     // plugins listed in the slot picker
constexpr int kMaxEvents     = 512;     // MIDI events per slot per block
constexpr int kChunkFrames   = 1024;    // hosted plugins never see bigger blocks than this
constexpr const char* kVersionText = "1.0.3";   // keep in step with plugin.json
constexpr int kMaxChannels   = 32;      // hosted outputs we provide buffers for (we mix the first 2; Sixteen04 has 24)
constexpr int kParamsPerSlot = 8;

// ----- parameter layout (never reorder once projects exist) -------------------
enum : int
{
    kMaster = 0,                        // parameter 0 is nudged by the MPC on load: keep it harmless
    kSlotBase = 1,
    kProxyBase = kSlotBase + kSlots * kParamsPerSlot,
    kNumParams = kProxyBase + kSlots * kProxies
};
enum SlotParam : int { spPlugin = 0, spLevel, spPan, spMute, spFrom, spChannel, spTranspose, spBank };

inline int slotParam(int slot, int which) { return kSlotBase + slot * kParamsPerSlot + which; }
inline int proxyParam(int slot, int k) { return kProxyBase + slot * kProxies + k; }

const char* const kSlotLetter[kSlots] = {"A", "B", "C", "D"};

// MIDI source choices for spFrom
enum From : int { kFromOff = 0, kFromTrack, kFromSlotA };   // kFromSlotA + n = slot n

float dbToGain(float dB) { return dB <= -59.9f ? 0.0f : std::pow(10.0f, dB / 20.0f); }

// ----- a plugin found on the drive ---------------------------------------------
struct PluginEntry
{
    std::string folder;     // folder name inside "VST2 Plugins" (saved in projects)
    std::string name;       // plugin.json "name"
    std::string vendor;     // plugin.json "manufacturer"
    std::string binary;     // absolute path of the library for this CPU
};

inline bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

// Minimal reader for flat JSON values ("key": "value" or "key": true). plugin.json is simple and flat.
bool jsonString(const std::string& json, const char* key, std::string& out)
{
    const std::string needle = std::string("\"") + key + "\"";
    size_t p = json.find(needle);
    while (p != std::string::npos)
    {
        size_t q = p + needle.size();
        while (q < json.size() && isSpace(json[q])) ++q;
        if (q < json.size() && json[q] == ':')
        {
            ++q;
            while (q < json.size() && isSpace(json[q])) ++q;
            if (q < json.size() && json[q] == '"')
            {
                std::string v;
                for (++q; q < json.size() && json[q] != '"'; ++q)
                {
                    if (json[q] == '\\' && q + 1 < json.size()) ++q;
                    v.push_back(json[q]);
                }
                out = v;
                return true;
            }
            size_t e = q;   // bare token: true / false / number
            while (e < json.size() && json[e] != ',' && json[e] != '}' && json[e] != '\n') ++e;
            out = json.substr(q, e - q);
            while (!out.empty() && isSpace(out.back())) out.pop_back();
            return true;
        }
        p = json.find(needle, p + 1);
    }
    return false;
}

bool readFile(const std::string& path, std::string& out)
{
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[4096];
    size_t n;
    out.clear();
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0 && out.size() < 256 * 1024) out.append(buf, n);
    std::fclose(f);
    return true;
}

// Which plugin.json key names the library for the CPU we were built for.
const char* binaryKey()
{
#if defined(__aarch64__)
    return "file64";
#elif defined(__arm__)
    return "file32";
#else
    return "file-native";   // test builds only (host simulator on a computer)
#endif
}

// Lower-case copy, for sorting and matching names.
std::string lowerCopy(std::string t) { for (char& c : t) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a'); return t; }

// Plugins that are tools rather than instruments (they would never play notes in a chain).
bool isUtility(const std::string& name, const std::string& category)
{
    const std::string c = lowerCopy(category), n = lowerCopy(name);
    if (c == "utility" || c == "utilities" || c == "tool" || c == "tools" || c == "manager") return true;
    return n.find("plugin manager") != std::string::npos;
}

// Every "VST2 Plugins" folder the MPC could list plugins from: the one Lanes is in first, then the same folder at the
// top of every mounted drive (the MPC watches each attached drive's "VST2 Plugins", docs/plugin-folder-format.md).
std::vector<std::string> pluginRoots(const std::string& ownFolder)
{
    std::vector<std::string> roots;
#if !defined(_WIN32)
    auto add = [&roots](const std::string& dir)
    {
        if (dir.empty()) return;
        char resolved[4096];
        const std::string real = realpath(dir.c_str(), resolved) ? std::string(resolved) : std::string();
        if (real.empty()) return;
        for (const std::string& r : roots) if (r == real) return;
        struct stat st;
        if (stat(real.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) roots.push_back(real);
    };
    if (!ownFolder.empty()) add(mpc::detail::parentOf(ownFolder));
    if (const char* extra = std::getenv("LANES_PLUGIN_ROOTS"))   // tests: more folders, separated by ':'
    {
        std::string all = extra, part;
        for (size_t i = 0; i <= all.size(); ++i)
            if (i == all.size() || all[i] == ':') { add(part); part.clear(); } else part.push_back(all[i]);
    }
    std::string mounts;
    if (readFile("/proc/mounts", mounts))
    {
        size_t pos = 0;
        while (pos < mounts.size())
        {
            size_t eol = mounts.find('\n', pos);
            if (eol == std::string::npos) eol = mounts.size();
            const std::string line = mounts.substr(pos, eol - pos);
            pos = eol + 1;
            const size_t a = line.find(' ');
            if (a == std::string::npos) continue;
            const size_t b = line.find(' ', a + 1);
            std::string mp = line.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
            std::string un;   // /proc/mounts writes a space as \040
            for (size_t i = 0; i < mp.size(); ++i)
            {
                if (mp[i] == '\\' && i + 3 < mp.size() && mp[i + 1] >= '0' && mp[i + 1] <= '7')
                {
                    un.push_back((char)((mp[i + 1] - '0') * 64 + (mp[i + 2] - '0') * 8 + (mp[i + 3] - '0')));
                    i += 3;
                }
                else un.push_back(mp[i]);
            }
            add((un == "/" ? std::string() : un) + "/VST2 Plugins");
        }
    }
#else
    (void)ownFolder;
#endif
    return roots;
}

std::vector<PluginEntry> scanPlugins(const std::string& ownFolder)
{
    std::vector<PluginEntry> list;
#if !defined(_WIN32)
    for (const std::string& root : pluginRoots(ownFolder))
    {
        DIR* d = opendir(root.c_str());
        if (!d) continue;
        while (dirent* e = readdir(d))
        {
            const std::string folder = e->d_name;
            if (folder.empty() || folder[0] == '.') continue;
            const std::string dir = root + "/" + folder;
            if (dir == ownFolder) continue;
            std::string json;
            if (!readFile(dir + "/plugin.json", json)) continue;
            PluginEntry pe;
            pe.folder = folder;
            std::string kind, isInst, rel, category;
            jsonString(json, "name", pe.name);
            jsonString(json, "manufacturer", pe.vendor);
            jsonString(json, "category", category);
            if (pe.name.empty() || pe.name == "Lanes") continue;          // never host ourselves
            if (isUtility(pe.name, category)) continue;                   // the Plugin Manager and other tools
            bool instrument = true;
            if (jsonString(json, "kind", kind)) instrument = lowerCopy(kind) != "effect";
            if (jsonString(json, "isInstrument", isInst)) instrument = (isInst == "true");
            if (!instrument) continue;                                     // sequencers and synths are instruments
            if (!jsonString(json, binaryKey(), rel))
            {
                std::string f32, f64;
                if (jsonString(json, "file32", f32) || jsonString(json, "file64", f64)) continue;   // not built for this CPU
                if (!jsonString(json, "file", rel)) continue;
            }
            if (rel.empty() || rel[0] == '/' || rel.find("..") != std::string::npos) continue;
            pe.binary = dir + "/" + rel;
            struct stat st;
            if (stat(pe.binary.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
            bool dup = false;                                              // the same plugin on two drives: keep the first
            for (const PluginEntry& o : list) if (o.folder == pe.folder) { dup = true; break; }
            if (!dup) list.push_back(pe);
        }
        closedir(d);
    }
    // Alphabetical, ignoring case, so the list is stable and easy to scroll.
    for (size_t i = 1; i < list.size(); ++i)
        for (size_t j = i; j > 0 && lowerCopy(list[j].name) < lowerCopy(list[j - 1].name); --j) std::swap(list[j], list[j - 1]);
    if ((int)list.size() > kMaxPlugins) list.resize(kMaxPlugins);
#else
    (void)ownFolder;
#endif
    return list;
}

} // namespace

class Lanes;

// ---------------------------------------------------------------------------
// One loaded plugin instance, owned by a slot.
// ---------------------------------------------------------------------------
struct Hosted
{
    Lanes* owner = nullptr;
    int slot = 0;
    int pluginIndex = 0;          // 1-based index into the scanned list
    void* lib = nullptr;
    AEffect* fx = nullptr;
    int numOutputs = 0;
    int numInputs = 0;

    std::vector<float> storage;   // kMaxChannels outputs + kMaxChannels silent inputs
    float* outs[kMaxChannels] = {};
    float* ins[kMaxChannels] = {};

    // MIDI into the plugin
    VstMidiEvent inEvents[kMaxEvents];
    alignas(VstEvents) char inStorage[sizeof(VstEvents) + sizeof(VstEvent*) * kMaxEvents];

    // MIDI the plugin sent out during its last process call (audio thread only)
    mpc::MidiEvent captured[kMaxEvents];
    int numCaptured = 0;
};

// ---------------------------------------------------------------------------
// The plugin
// ---------------------------------------------------------------------------
class Lanes : public mpc::Plugin
{
public:
    Lanes() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::floatParam("master", "Master", -40.0f, 6.0f, 0.0f, "dB", 1));
        const std::vector<std::string> fromChoices = {"Off", "Track", "Slot A", "Slot B", "Slot C", "Slot D"};
        std::vector<std::string> channelChoices = {"All"};
        for (int c = 1; c <= 16; ++c) channelChoices.push_back(std::to_string(c));
        for (int s = 0; s < kSlots; ++s)
        {
            const std::string L = kSlotLetter[s];
            const std::string id = std::string("s") + (char)('a' + s) + "_";
            // The picker spreads 0..1 over "None" + the plugins found on this drive, so every position of the knob is
            // a real choice whatever is installed (a fixed choice list in the skin cannot know the plugins).
            addParam(mpc::floatParam((id + "plugin").c_str(), (L + " Plugin").c_str(), 0.0f, 1.0f, 0.0f, "", 3));
            addParam(mpc::floatParam((id + "level").c_str(), (L + " Level").c_str(), -60.0f, 6.0f, 0.0f, "dB", 1));
            addParam(mpc::floatParam((id + "pan").c_str(), (L + " Pan").c_str(), -100.0f, 100.0f, 0.0f, "", 0));
            addParam(mpc::boolParam((id + "mute").c_str(), (L + " Mute").c_str(), false));
            addParam(mpc::choiceParam((id + "from").c_str(), (L + " MIDI From").c_str(), fromChoices, kFromTrack));
            addParam(mpc::choiceParam((id + "chan").c_str(), (L + " Channel").c_str(), channelChoices, 0));
            addParam(mpc::intParam((id + "transp").c_str(), (L + " Transpose").c_str(), -24, 24, 0, "st"));
            addParam(mpc::intParam((id + "bank").c_str(), (L + " Ctl Bank").c_str(), 0, 15, 0));
        }
        for (int s = 0; s < kSlots; ++s)
            for (int k = 0; k < kProxies; ++k)
            {
                const std::string id = std::string("s") + (char)('a' + s) + "_ctl" + std::to_string(k + 1);
                const std::string nm = std::string(kSlotLetter[s]) + " Ctl " + std::to_string(k + 1);
                addParam(mpc::floatParam(id.c_str(), nm.c_str(), 0.0f, 1.0f, 0.0f, "", 3));
            }

        plugins_ = scanPlugins(mpc::pluginFolder());
        for (int s = 0; s < kSlots; ++s)
            for (int k = 0; k < kProxies; ++k) slots_[s].proxyName[k] = param(proxyParam(s, k)).name;
        alsa_.start("Lanes");   // catches sequencers that send on their own ALSA MIDI port (alsa_bridge.h)
        running_.store(true);
        worker_ = std::thread([this] { workerLoop(); });
    }

    ~Lanes() override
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
        // Re-announce the format to every loaded plugin (processing is stopped while the host prepares us).
        std::lock_guard<std::mutex> lk(uiMutex_);
        for (Slot& sl : slots_)
            if (sl.ui) configure(sl.ui, true);
    }

    void reset() override
    {
        for (Slot& sl : slots_)
        {
            sl.prevCount = 0; sl.curCount = 0;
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
            if (sl.retired.load(std::memory_order_acquire) != nullptr) continue;   // wait for the worker to free the last one
            if (sl.pending.load(std::memory_order_acquire) != nullptr)
            {
                Hosted* incoming = sl.pending.exchange(nullptr, std::memory_order_acq_rel);
                Hosted* old = sl.active.exchange(incoming, std::memory_order_acq_rel);
                sl.retired.store(old, std::memory_order_release);
                sl.held.clear();
                sl.curCount = 0;
                sl.proxyDirty.store(0xFFFFu, std::memory_order_release);
                for (mpc::MidiEvent stale; alsa_.pop(s, stale);) {}   // push the proxy values to the new plugin
            }
            else if (sl.clearRequested.exchange(false, std::memory_order_acq_rel))
            {
                Hosted* old = sl.active.exchange(nullptr, std::memory_order_acq_rel);
                sl.retired.store(old, std::memory_order_release);
                sl.held.clear();
                sl.curCount = 0;
            }
        }

        // 2. Forward proxy knob moves to the hosted plugins.
        for (int s = 0; s < kSlots; ++s)
        {
            Slot& sl = slots_[s];
            Hosted* h = sl.active.load(std::memory_order_acquire);
            if (!h || sl.proxySyncing.load(std::memory_order_acquire)) continue;
            const uint32_t dirty = sl.proxyDirty.exchange(0, std::memory_order_acq_rel);
            if (!dirty) continue;
            const int bank = getInt(slotParam(s, spBank));
            for (int k = 0; k < kProxies; ++k)
            {
                if (!(dirty & (1u << k))) continue;
                const int inner = bank * kProxies + k;
                if (inner < h->fx->numParams) h->fx->setParameter(h->fx, inner, getNormalised(proxyParam(s, k)));
            }
        }

        // 3. Last block's MIDI output becomes "previous" for slots that listen backwards.
        for (Slot& sl : slots_)
        {
            sl.prevCount = sl.curCount;
            std::memcpy(sl.prevOut, sl.curOut, sizeof(mpc::MidiEvent) * (size_t)sl.prevCount);
            sl.curCount = 0;
        }

        // 4. Run the slots in order and mix.
        for (int s = 0; s < kSlots; ++s)
            runSlot(s, ctx, outL, outR, n);

        const float master = dbToGain(get(kMaster));
        if (masterGain_ < 0.0f) masterGain_ = master;
        for (int i = 0; i < n; ++i)
        {
            masterGain_ += 0.002f * (master - masterGain_);
            outL[i] *= masterGain_;
            if (outR) outR[i] *= masterGain_;
        }

        // 5. Tell the MPC about proxy values and names that changed. Only from here, the audio thread, and at most
        //    every 50 ms: that is how community plugins that work on the device do it (the MPC rebuilds its whole
        //    plugin screen on each display update). Sent from the loader thread, the MPC lost Lanes' screen.
        for (int s = 0; s < kSlots; ++s)
        {
            uint32_t m = automatePending_[s].exchange(0, std::memory_order_acq_rel);
            for (int k = 0; m && k < kProxies; ++k)
                if (m & (1u << k)) { notifyHostParameterChanged(proxyParam(s, k)); m &= ~(1u << k); }
        }
        framesSinceDisplayUpdate_ += n;
        if (framesSinceDisplayUpdate_ >= 2205 && displayUpdatePending_.exchange(false, std::memory_order_acq_rel))
        {
            framesSinceDisplayUpdate_ = 0;
            requestDisplayUpdate();
        }
    }

    // ----- parameters -----------------------------------------------------------------
    void parameterChanged(int index, float plainValue) override
    {
        (void)plainValue;
        if (index >= kProxyBase && index < kNumParams)
        {
            const int s = (index - kProxyBase) / kProxies, k = (index - kProxyBase) % kProxies;
            slots_[s].proxyDirty.fetch_or(1u << k, std::memory_order_acq_rel);
        }
        else if (index >= kSlotBase && index < kProxyBase)
        {
            const int s = (index - kSlotBase) / kParamsPerSlot, w = (index - kSlotBase) % kParamsPerSlot;
            if (w == spPlugin || w == spBank) slots_[s].configDirty.store(true, std::memory_order_release);
        }
    }

    bool formatName(int index, std::string& out) override
    {
        if (index < kProxyBase || index >= kNumParams) return false;
        const int s = (index - kProxyBase) / kProxies, k = (index - kProxyBase) % kProxies;
        std::lock_guard<std::mutex> lk(uiMutex_);
        out = slots_[s].proxyName[k];
        return true;
    }

    bool formatLabel(int index, std::string& out) override
    {
        if (index < kProxyBase || index >= kNumParams) return false;
        out = innerText(index, effGetParamLabel);
        return true;
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        if (index >= kProxyBase && index < kNumParams)
        {
            out = innerText(index, effGetParamDisplay);
            return true;
        }
        if (index >= kSlotBase && index < kProxyBase)
        {
            const int w = (index - kSlotBase) % kParamsPerSlot;
            const int v = (int)std::lround(plainValue);
            if (w == spPlugin)
            {
                const int i = pluginIndexOf(plainValue);
                // "None" also says how many plugins Lanes found and which version is running (to check an update took)
                out = i <= 0 ? "None (" + std::to_string(plugins_.size()) + ") v" + kVersionText : plugins_[(size_t)i - 1].name;
                return true;
            }
            if (w == spBank) { out = std::to_string(v * kProxies + 1) + "-" + std::to_string(v * kProxies + kProxies); return true; }
            if (w == spPan) { out = v == 0 ? "C" : (v < 0 ? std::to_string(-v) + " L" : std::to_string(v) + " R"); return true; }
            if (w == spLevel && plainValue <= -59.9f) { out = "-inf"; return true; }
        }
        return false;
    }

    // ----- state: which plugin is in each slot, and that plugin's own state ----------------
    // "LNS1" | u32 slots | per slot: u32 len, folder | u8 kind (0 none, 1 chunk, 2 params) | u32 len | data
    void saveExtraState(std::vector<uint8_t>& out) override
    {
        std::lock_guard<std::mutex> lk(uiMutex_);
        auto putU32 = [&out](uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back((uint8_t)(v >> (8 * i))); };
        auto putStr = [&](const std::string& s) { putU32((uint32_t)s.size()); out.insert(out.end(), s.begin(), s.end()); };
        out.push_back('L'); out.push_back('N'); out.push_back('S'); out.push_back('1');
        putU32(kSlots);
        for (int s = 0; s < kSlots; ++s)
        {
            Slot& sl = slots_[s];
            Hosted* h = sl.ui;
            if (!h)
            {
                // Keep a plugin that is missing from this drive, so saving again does not lose it.
                putStr(sl.missingFolder);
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
        if (size < 8 || std::memcmp(data, "LNS1", 4) != 0) return;
        size_t pos = 4;
        auto getU32 = [&](uint32_t& v) { if (pos + 4 > size) return false; v = 0; for (int i = 0; i < 4; ++i) v |= (uint32_t)data[pos + (size_t)i] << (8 * i); pos += 4; return true; };
        uint32_t n = 0;
        if (!getU32(n)) return;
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
                // Nothing was saved in this slot: leave the restored "Plugin" value alone (the worker follows it).
                std::lock_guard<std::mutex> lk(uiMutex_);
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
        for (int s = 0; s < kSlots; ++s) refreshProxies(s);
        displayUpdatePending_.store(true, std::memory_order_release);
    }

    // ----- called by the hosted plugins (see hostCallback) ---------------------------------
    VstIntPtr fromHosted(Hosted* h, VstInt32 opcode, VstIntPtr value, void* ptr)
    {
        switch (opcode)
        {
            case audioMasterGetTime:
                // Hosted plugins follow the MPC's tempo and transport: ask the MPC for them.
                if (host_ && effect_) return host_(effect_, audioMasterGetTime, 0, value, nullptr, 0.0f);
                return 0;
            case audioMasterProcessEvents:
            {
                // The MIDI a hosted plugin sends: keep it for the slots that listen to this one.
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
            case audioMasterUpdateDisplay:
                // The plugin changed its own values or names: refresh the proxies on the next worker pass.
                if (h) slots_[h->slot].configDirty.store(true, std::memory_order_release);
                return opcode == audioMasterUpdateDisplay ? 1 : 0;
            case audioMasterGetSampleRate: return (VstIntPtr)sr_.load();
            case audioMasterGetBlockSize: return block_.load();
            default: return 0;
        }
    }

private:
    struct HeldNote { uint8_t channel, note, sent; };
    struct HeldNotes
    {
        HeldNote notes[128];
        int count = 0;
        void clear() { count = 0; }
        void add(int ch, int note, int sent) { if (count < 128) notes[count++] = HeldNote{(uint8_t)ch, (uint8_t)note, (uint8_t)sent}; }
        int release(int ch, int note)
        {
            for (int i = 0; i < count; ++i)
                if (notes[i].channel == ch && notes[i].note == note)
                {
                    const int sent = notes[i].sent;
                    notes[i] = notes[--count];
                    return sent;
                }
            return -1;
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
        std::atomic<uint32_t> proxyDirty{0};
        std::atomic<bool> proxySyncing{false};
        std::string proxyName[kProxies];         // uiMutex_

        // a plugin saved in the project but not on this drive (uiMutex_)
        std::string missingFolder;
        uint8_t missingKind = 0;
        std::vector<uint8_t> missingState;

        // audio thread only
        mpc::MidiEvent curOut[kMaxEvents];
        mpc::MidiEvent prevOut[kMaxEvents];
        mpc::MidiEvent in[kMaxEvents];
        int curCount = 0, prevCount = 0;
        HeldNotes held;
        bool notesOffPending = false;
        int lastFrom = -1, lastChan = -1, lastTransp = 0;
        float gainL = -1.0f, gainR = -1.0f;
    };

    void runSlot(int s, mpc::ProcessContext& ctx, float* outL, float* outR, int n)
    {
        Slot& sl = slots_[s];
        Hosted* h = sl.active.load(std::memory_order_acquire);

        // A routing change releases the notes this slot is holding.
        const int from = getInt(slotParam(s, spFrom));
        const int chan = getInt(slotParam(s, spChannel));
        const int transp = getInt(slotParam(s, spTranspose));
        if (from != sl.lastFrom || chan != sl.lastChan || transp != sl.lastTransp)
        {
            sl.notesOffPending = true;
            sl.lastFrom = from; sl.lastChan = chan; sl.lastTransp = transp;
        }
        if (!h)
        {
            sl.held.clear(); sl.notesOffPending = false;
            for (mpc::MidiEvent stale; alsa_.pop(s, stale);) {}
            return;
        }

        // MIDI the plugin sent on its own ALSA port since the last block counts as this slot's output.
        for (mpc::MidiEvent e; sl.curCount < kMaxEvents && alsa_.pop(s, e);) sl.curOut[sl.curCount++] = e;

        // Gather this slot's MIDI input.
        int numIn = 0;
        if (sl.notesOffPending)
        {
            for (int i = 0; i < sl.held.count && numIn < kMaxEvents; ++i)
                sl.in[numIn++] = mpc::MidiEvent::noteOff(sl.held.notes[i].channel, sl.held.notes[i].sent, 0);
            sl.held.clear();
            sl.notesOffPending = false;
        }
        const mpc::MidiEvent* src = nullptr;
        int srcCount = 0;
        if (from == kFromTrack) { src = ctx.midi; srcCount = ctx.numMidiEvents; }
        else if (from >= kFromSlotA && from - kFromSlotA < kSlots && from - kFromSlotA != s)
        {
            const int o = from - kFromSlotA;
            if (o < s) { src = slots_[o].curOut; srcCount = slots_[o].curCount; }    // already ran this block
            else       { src = slots_[o].prevOut; srcCount = slots_[o].prevCount; }  // one block late
        }
        for (int i = 0; i < srcCount && numIn < kMaxEvents; ++i)
        {
            mpc::MidiEvent e = src[i];
            if (e.data[0] < 0xF0 && chan > 0 && e.channel() != chan - 1) continue;
            if (e.sampleOffset >= n) e.sampleOffset = n - 1;
            if (e.isNoteOn())
            {
                const int sent = mpc::clamp(e.note() + transp, 0, 127);
                sl.held.add(e.channel(), e.note(), sent);
                e.data[1] = (uint8_t)sent;
            }
            else if (e.isNoteOff())
            {
                int sent = sl.held.release(e.channel(), e.note());
                if (sent < 0) sent = mpc::clamp(e.note() + transp, 0, 127);
                e.data[1] = (uint8_t)sent;
            }
            sl.in[numIn++] = e;
        }

        // Gain targets: level, mute, equal-power pan (unity in the centre).
        const float lvl = getBool(slotParam(s, spMute)) ? 0.0f : dbToGain(get(slotParam(s, spLevel)));
        const float pan = mpc::clamp(get(slotParam(s, spPan)) * 0.01f, -1.0f, 1.0f);
        const float a = (pan + 1.0f) * 0.25f * 3.14159265f;
        const float targetL = lvl * std::cos(a) * 1.41421356f;
        const float targetR = lvl * std::sin(a) * 1.41421356f;
        if (sl.gainL < 0.0f) { sl.gainL = targetL; sl.gainR = targetR; }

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
                    sl.gainL += 0.002f * (targetL - sl.gainL);
                    sl.gainR += 0.002f * (targetR - sl.gainR);
                    outL[start + i] += l[i] * sl.gainL;
                    if (outR) outR[start + i] += r[i] * sl.gainR;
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

    // Name, value text or unit of the hosted parameter behind a proxy (UI thread).
    std::string innerText(int index, int opcode)
    {
        const int s = (index - kProxyBase) / kProxies, k = (index - kProxyBase) % kProxies;
        std::lock_guard<std::mutex> lk(uiMutex_);
        Hosted* h = slots_[s].ui;
        const int inner = getInt(slotParam(s, spBank)) * kProxies + k;
        if (!h || inner >= h->fx->numParams) return std::string();
        char buf[256] = {0};
        h->fx->dispatcher(h->fx, opcode, inner, 0, buf, 0.0f);
        buf[63] = 0;
        return std::string(buf);
    }

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "Lanes";
        info.vendor       = "deltaphoenix78";   // must match plugin.json "manufacturer"
        info.uniqueId     = MPC_FOURCC(kUid[0], kUid[1], kUid[2], kUid[3]);
        info.version      = 1003;
        info.isInstrument = true;
        info.numInputs    = 0;
        info.numOutputs   = 2;
        info.tailSamples  = 0;
        return info;
    }
    static constexpr char kUid[5] = "DpLn";

    static VstIntPtr hostCallback(AEffect* effect, VstInt32 opcode, VstInt32 index, VstIntPtr value, void* ptr, float opt);

    // Load a plugin (never on the audio thread). Returns nullptr on failure.
    Hosted* load(int slot, int pluginIndex)
    {
#if defined(_WIN32)
        (void)slot; (void)pluginIndex;
        return nullptr;
#else
        if (pluginIndex <= 0 || pluginIndex > (int)plugins_.size()) return nullptr;
        const PluginEntry& pe = plugins_[(size_t)pluginIndex - 1];
        void* lib = dlopen(pe.binary.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!lib) { mpc::log("Lanes: cannot load %s: %s", pe.binary.c_str(), dlerror()); return nullptr; }
        typedef AEffect* (*MainProc)(audioMasterCallback);
        MainProc mainProc = reinterpret_cast<MainProc>(dlsym(lib, "VSTPluginMain"));
        if (!mainProc) { dlclose(lib); return nullptr; }
        Hosted* h = new Hosted();
        h->owner = this; h->slot = slot; h->pluginIndex = pluginIndex; h->lib = lib;
        constructing_ = h;                       // lets the callback find us before fx->user is set
        AEffect* fx = mainProc(&Lanes::hostCallback);
        constructing_ = nullptr;
        if (!fx || fx->magic != kEffectMagic || !fx->processReplacing || !fx->dispatcher)
        {
            mpc::log("Lanes: %s is not a usable plugin", pe.binary.c_str());
            delete h; dlclose(lib); return nullptr;
        }
        fx->user = h;
        h->fx = fx;
        h->numInputs = fx->numInputs < 0 ? 0 : fx->numInputs;
        h->numOutputs = fx->numOutputs < 0 ? 0 : fx->numOutputs;
        if (h->numOutputs > kMaxChannels || h->numInputs > kMaxChannels)   // it would write past our buffers
        {
            mpc::log("Lanes: %s has too many channels (%d in, %d out)", pe.binary.c_str(), h->numInputs, h->numOutputs);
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

    // Make `h` the slot's instance: visible to the UI now, to the audio thread at its next block.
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

    // Copy the hosted plugin's names and values into the slot's proxy controls (not the audio thread).
    void refreshProxies(int s)
    {
        Slot& sl = slots_[s];
        const int bank = getInt(slotParam(s, spBank));
        std::lock_guard<std::mutex> lk(uiMutex_);
        Hosted* h = sl.ui;
        sl.proxySyncing.store(true, std::memory_order_release);
        for (int k = 0; k < kProxies; ++k)
        {
            const int inner = bank * kProxies + k;
            std::string name = param(proxyParam(s, k)).name;   // "A Ctl 1" while nothing is there
            float v = 0.0f;
            if (h && inner < h->fx->numParams)
            {
                char buf[256] = {0};
                h->fx->dispatcher(h->fx, effGetParamName, inner, 0, buf, 0.0f);
                buf[63] = 0;
                name = buf;
                v = h->fx->getParameter(h->fx, inner);
            }
            sl.proxyName[k] = name;
            const int pi = proxyParam(s, k);
            if (std::fabs(getNormalised(pi) - v) > 1e-6f)
            {
                setNormalised(pi, v);
                automatePending_[s].fetch_or(1u << k, std::memory_order_acq_rel);   // told to the MPC from process()
            }
        }
        sl.proxyDirty.store(0, std::memory_order_release);   // the values just came from the plugin
        sl.proxySyncing.store(false, std::memory_order_release);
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
                if (!sl.configDirty.exchange(false, std::memory_order_acq_rel)) continue;
                std::lock_guard<std::mutex> loadLock(loaderMutex_);
                const int want = pluginIndexOf(getNormalised(slotParam(s, spPlugin)));
                if (want != sl.loadedIndex)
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
                refreshProxies(s);
                any = true;
            }
            if (any) displayUpdatePending_.store(true, std::memory_order_release);   // sent from process()
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
    }

    std::vector<PluginEntry> plugins_;
    lanes::AlsaBridge alsa_;
    Slot slots_[kSlots];
    std::mutex uiMutex_;       // guards Slot::ui, proxy names, freeing instances
    std::mutex loaderMutex_;   // one loader at a time (worker or project load)
    std::thread worker_;
    std::atomic<bool> running_{false};
    std::atomic<float> sr_{44100.0f};
    std::atomic<int> block_{512};
    float masterGain_ = -1.0f;
    std::atomic<bool> displayUpdatePending_{false};
    std::atomic<uint32_t> automatePending_[kSlots] = {};
    int framesSinceDisplayUpdate_ = 1 << 20;
    static thread_local Hosted* constructing_;

};

thread_local Hosted* Lanes::constructing_ = nullptr;

VstIntPtr Lanes::hostCallback(AEffect* effect, VstInt32 opcode, VstInt32 index, VstIntPtr value, void* ptr, float opt)
{
    (void)index; (void)opt;
    Hosted* h = (effect && effect->user) ? static_cast<Hosted*>(effect->user) : constructing_;
    switch (opcode)
    {
        case audioMasterVersion: return 2400;
        case audioMasterCurrentId: return 0;
        case audioMasterIdle: return 0;
        case audioMasterGetVendorString: if (ptr) mpc::copyString(static_cast<char*>(ptr), 64, "deltaphoenix78"); return 1;
        case audioMasterGetProductString: if (ptr) mpc::copyString(static_cast<char*>(ptr), 64, "Lanes"); return 1;
        case audioMasterGetVendorVersion: return 1000;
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
    return h->owner->fromHosted(h, opcode, value, ptr);
}

MPC_PLUGIN_ENTRY(Lanes)
