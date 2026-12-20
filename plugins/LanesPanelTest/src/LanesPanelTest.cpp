// Lanes Panel Test 1.1 - a throwaway test for Lanes 2, by deltaphoenix78
//
// WHAT IT CHECKS ON THE MPC
//   Lanes 2 will show each slot's plugin with that plugin's own touch panel. The MPC reads a plugin's skin once, when
//   the plugin goes on a track. Version 1.0 of this test put the panels of every installed plugin into one skin; with
//   48 plugins that froze the MPC (the MPC loads every picture of a skin, hidden or not). So Lanes 2 will hold only the
//   panels of the plugins actually loaded in its slots, and rewrite its skin when a slot changes. This test checks that:
//     1. "A Panel" lists every synth and sequencer on every drive that has a touch panel (names only, nothing loaded),
//     2. a second after you settle on one, its panel (and only its) is written into this plugin's skin, the original
//        kept as TUI.base.json; "None" puts the original back,
//     3. the A tab (F2, press again for further pages) shows that panel the next time the plugin is added to a track,
//        or after a restart; the test is which of the two the MPC needs.
//   "Images" picks how the panel's pictures are found: by a path relative to this folder (same drive only) or by the
//   absolute path. The panel's controls move this plugin's own stand-in parameters; nothing is hosted or played.
//
// PARAMETERS
//   0 Master (unused; parameter 0 is nudged by the MPC), 1 A Panel, 2 Images, 3 Status (its value text is the
//   report), then 1024 stand-ins (Euclid's panel uses parameters up to 983).

#include "mpc_plugin.h"
#include "../../Lanes/src/plugin_scan.h"
#include "../../Lanes/src/skin_merge.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int kProxies = 1024;
constexpr int kPages = 8;           // sub-tabs on the A key (the MPC allows 8 per function key)
enum : int { kMaster = 0, kPanelA, kImages, kStatus, kProxyBase };

class LanesPanelTest : public mpc::Plugin
{
public:
    LanesPanelTest() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::floatParam("master", "Master", -40.0f, 6.0f, 0.0f, "dB", 1));
        addParam(mpc::floatParam("a_panel", "A Panel", 0.0f, 1.0f, 0.0f, "", 3));
        addParam(mpc::choiceParam("images", "Images", {"Relative", "Absolute"}, 0));
        addParam(mpc::floatParam("status", "Status", 0.0f, 1.0f, 0.0f, "", 3));
        for (int i = 0; i < kProxies; ++i)
        {
            const std::string id = "a_p" + std::to_string(i), nm = "A P" + std::to_string(i);
            addParam(mpc::floatParam(id.c_str(), nm.c_str(), 0.0f, 1.0f, 0.0f, "", 2));
        }
        own_ = mpc::pluginFolder();
        for (const lanes::PluginEntry& e : lanes::scanPlugins(own_))
        {
            if (e.name == "Lanes Panel Test") continue;
            if (mpc::detail::fileExists(e.dir + "/Plugin Skins/TUI.json")) list_.push_back(e);
        }
        setStatus(std::to_string(list_.size()) + " panels found. Pick one with A Panel.");
        worker_ = std::thread([this] { workerMain(); });
    }

    ~LanesPanelTest() override
    {
        quit_.store(true);
        if (worker_.joinable()) worker_.join();
    }

    void parameterChanged(int index, float) override
    {
        // Only a change the user makes counts: whatever the MPC sets while adding the plugin or loading a project
        // (the first 3 seconds) must not overwrite the panel it is about to show.
        if ((index == kPanelA || index == kImages) && nowMs() - bornAt_ > 3000) changedAt_.store(nowMs());
    }

    void process(mpc::ProcessContext& ctx) override
    {
        for (int c = 0; c < ctx.numOutputs; ++c)
            for (int i = 0; i < ctx.numFrames; ++i) ctx.outputs[c][i] = 0.0f;
        frames_ += ctx.numFrames;
        if (frames_ >= 4410 && statusDirty_.exchange(false)) { frames_ = 0; requestDisplayUpdate(); }
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        if (index == kStatus) { std::lock_guard<std::mutex> lk(statusMutex_); out = status_; return true; }
        if (index == kPanelA)
        {
            const int i = pick(plainValue);
            out = i == 0 ? "None (" + std::to_string(list_.size()) + ")" : list_[(size_t)i - 1].name;
            return true;
        }
        return false;
    }

private:
    std::string own_;
    std::vector<lanes::PluginEntry> list_;
    std::thread worker_;
    std::atomic<bool> quit_{false}, statusDirty_{false};
    const long long bornAt_ = nowMs();
    std::atomic<long long> changedAt_{0};
    std::mutex statusMutex_;
    std::string status_;
    int frames_ = 0;

    static long long nowMs()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    int pick(float v) const
    {
        const int n = (int)list_.size();
        int i = n > 0 ? (int)(v * n + 0.5f) : 0;
        return i < 0 ? 0 : (i > n ? n : i);
    }

    void setStatus(const std::string& s)
    {
        { std::lock_guard<std::mutex> lk(statusMutex_); status_ = s; }
        statusDirty_.store(true);
        mpc::log("Lanes Panel Test: %s", s.c_str());
    }

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "Lanes Panel Test";
        info.vendor       = "deltaphoenix78";
        info.uniqueId     = MPC_FOURCC('D', 'p', 'L', 't');
        info.version      = 1100;
        info.isInstrument = true;
        info.numInputs    = 0;
        info.numOutputs   = 2;
        info.tailSamples  = 0;
        return info;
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

    void workerMain()
    {
        long long handled = 0;
        while (!quit_.load())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            const long long at = changedAt_.load();
            if (at == 0 || at == handled || nowMs() - at < 1000) continue;   // wait until the knob has settled
            handled = at;
            writeSkin(pick(get(kPanelA)), get(kImages) >= 0.5f);
        }
    }

    void writeSkin(int index, bool absolute)
    {
        if (own_.empty()) { setStatus("can't find my own folder"); return; }
        const std::string skins = own_ + "/Plugin Skins";
        std::string baseText;
        if (!lanes::skin::readText(skins + "/TUI.base.json", baseText))
        {
            if (!lanes::skin::readText(skins + "/TUI.json", baseText)) { setStatus("no TUI.json in my folder"); return; }
            writeAtomically(skins + "/TUI.base.json", baseText);
        }
        if (index == 0)
        {
            setStatus(writeAtomically(skins + "/TUI.json", baseText) ? "Original skin back. Re-add or restart." : "CAN'T WRITE SKIN");
            return;
        }
        const lanes::PluginEntry& e = list_[(size_t)index - 1];
        const bool sameDrive = mpc::detail::parentOf(e.dir) == mpc::detail::parentOf(own_);
        const bool relative = !absolute && sameDrive;
        lanes::skin::Source src;
        src.name = e.name;
        src.skinDir = e.dir + "/Plugin Skins";
        src.imagePrefix = relative ? "../../" + e.folder + "/Plugin Skins/" : src.skinDir + "/";

        lanes::json::Value base;
        std::string err;
        if (!lanes::json::parse(baseText, base, &err)) { setStatus("my base skin: " + err); return; }
        lanes::skin::Merger m;
        lanes::skin::Stats st;
        if (!m.begin(base)) { setStatus("my base skin has no pageData"); return; }
        m.load({src}, st);
        if (!m.usable(0)) { setStatus(e.name + ": panel not readable" + (st.problems.empty() ? "" : " (" + st.problems[0] + ")")); return; }
        lanes::skin::Slot sl;
        sl.letter = "A";
        sl.pickerParam = -1;                 // the only panel in the skin: always shown
        sl.pickerSteps = 2;
        sl.stepOf = {1};
        sl.paramBase = kProxyBase;
        sl.paramCount = kProxies;
        sl.fnKey = 1;
        m.addSlot(sl, 0, kPages, st);
        const std::string text = m.result();
        if (!writeAtomically(skins + "/TUI.json", text)) { setStatus("CAN'T WRITE SKIN"); return; }
        char line[200];
        std::snprintf(line, sizeof line, "%s [%s%s] ready: re-add it (%d pg, %d KB)", e.name.c_str(),
                      relative ? "rel" : "abs", (!absolute || relative) ? "" : sameDrive ? "" : ", other drive",
                      st.pages, (int)(text.size() / 1024));
        setStatus(line);
        std::string report = std::string(line) + "\n" + e.dir + "\n";
        if (st.maxParam >= kProxies) report += "uses parameters past " + std::to_string(kProxies) + ": those controls are inert\n";
        for (const std::string& p : st.problems) report += "problem: " + p + "\n";
        writeAtomically(own_ + "/panel-test.txt", report);
    }
};

}  // namespace

MPC_PLUGIN_ENTRY(LanesPanelTest)
