// Lanes Panel Test - a throwaway test for Lanes 2, by deltaphoenix78
//
// WHAT IT CHECKS ON THE MPC
//   Lanes 2 will show each slot's plugin with that plugin's own touch panel. The MPC reads a plugin's skin once, when
//   the plugin goes on a track, so Lanes has to build one skin that already holds the panels of every installed plugin
//   and show only the one picked in each slot. This test does exactly that, without loading or playing anything:
//     1. it finds every synth and sequencer on every drive (same scan as Lanes),
//     2. it writes a combined TUI.json into its own Plugin Skins folder (the original is kept as TUI.base.json),
//     3. the "A Panel" and "B Panel" knobs pick which plugin's panel the A and B tabs show.
//   Images are pointed at the other plugins' folders, alternately by relative path ([rel]) and absolute path ([abs]),
//   so the test shows which of the two the MPC accepts. The panel controls move this plugin's own stand-in
//   parameters; nothing is hosted and no sound is made.
//
// PARAMETERS
//   0 Master (unused, parameter 0 is nudged by the MPC), 1 A Panel, 2 B Panel, 3 Status (its value text is the
//   report), then one stand-in per parameter of the biggest panel, for slot A, then the same for slot B.

#include "mpc_plugin.h"
#include "../../Lanes/src/plugin_scan.h"
#include "../../Lanes/src/skin_merge.h"

#include <cstdio>
#include <string>
#include <vector>

#if !defined(_WIN32)
  #include <unistd.h>
#endif

namespace {

constexpr int kMaxProxies = 1024;   // stand-ins per slot
constexpr int kPages = 8;           // sub-tabs per slot (the MPC allows 8 per function key)
enum : int { kMaster = 0, kPanelA, kPanelB, kStatus, kProxyBase };

struct Panel { lanes::PluginEntry entry; bool relative = false; };

class LanesPanelTest : public mpc::Plugin
{
public:
    LanesPanelTest() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::floatParam("master", "Master", -40.0f, 6.0f, 0.0f, "dB", 1));
        addParam(mpc::floatParam("a_panel", "A Panel", 0.0f, 1.0f, 0.0f, "", 3));
        addParam(mpc::floatParam("b_panel", "B Panel", 0.0f, 1.0f, 0.0f, "", 3));
        addParam(mpc::floatParam("status", "Status", 0.0f, 1.0f, 0.0f, "", 3));
        build();
        for (int s = 0; s < 2; ++s)
            for (int i = 0; i < proxies_; ++i)
            {
                const std::string id = std::string(s ? "b" : "a") + "_p" + std::to_string(i);
                const std::string nm = std::string(s ? "B" : "A") + " P" + std::to_string(i);
                addParam(mpc::floatParam(id.c_str(), nm.c_str(), 0.0f, 1.0f, 0.0f, "", 2));
            }
    }

    void process(mpc::ProcessContext& ctx) override
    {
        for (int c = 0; c < ctx.numOutputs; ++c)
            for (int i = 0; i < ctx.numFrames; ++i) ctx.outputs[c][i] = 0.0f;
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        if (index == kStatus) { out = status_; return true; }
        if (index == kPanelA || index == kPanelB)
        {
            const int n = (int)panels_.size();
            int i = n > 0 ? (int)(plainValue * n + 0.5f) : 0;
            if (i < 0) i = 0;
            if (i > n) i = n;
            out = i == 0 ? "None (" + std::to_string(n) + ")" : panels_[(size_t)i - 1].entry.name + (panels_[(size_t)i - 1].relative ? " [rel]" : " [abs]");
            return true;
        }
        return false;
    }

private:
    std::vector<Panel> panels_;
    int proxies_ = 16;
    std::string status_ = "not built";

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "Lanes Panel Test";
        info.vendor       = "deltaphoenix78";
        info.uniqueId     = MPC_FOURCC('D', 'p', 'L', 't');
        info.version      = 1000;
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

    void build()
    {
        const std::string own = mpc::pluginFolder();
        if (own.empty()) { status_ = "can't find my own folder"; return; }
        const std::string skins = own + "/Plugin Skins";
        const std::string ownRoot = mpc::detail::parentOf(own);

        // 1. the skin this plugin was built with, kept once as TUI.base.json
        std::string baseText;
        if (!lanes::skin::readText(skins + "/TUI.base.json", baseText))
        {
            if (!lanes::skin::readText(skins + "/TUI.json", baseText)) { status_ = "no TUI.json in my folder"; return; }
            writeAtomically(skins + "/TUI.base.json", baseText);
        }
        lanes::json::Value base;
        std::string err;
        if (!lanes::json::parse(baseText, base, &err)) { status_ = "my base skin: " + err; return; }

        // 2. every instrument on every drive that has a skin
        std::vector<lanes::skin::Source> sources;
        std::vector<Panel> found;
        int n = 0;
        for (const lanes::PluginEntry& e : lanes::scanPlugins(own))
        {
            if (e.name == "Lanes Panel Test") continue;
            const std::string dir = e.dir + "/Plugin Skins";
            std::string probe;
            if (!lanes::skin::readText(dir + "/TUI.json", probe)) continue;
            Panel p; p.entry = e;
            p.relative = mpc::detail::parentOf(e.dir) == ownRoot && (n % 2 == 0);
            lanes::skin::Source s;
            s.name = e.name;
            s.skinDir = dir;
            s.imagePrefix = p.relative ? "../../" + e.folder + "/Plugin Skins/" : dir + "/";
            sources.push_back(s);
            found.push_back(p);
            ++n;
        }

        lanes::skin::Merger m;
        lanes::skin::Stats st;
        if (!m.begin(base)) { status_ = "my base skin has no pageData"; return; }
        m.load(sources, st);
        for (size_t i = 0; i < found.size(); ++i) if (m.usable(i)) panels_.push_back(found[i]);
        proxies_ = st.maxParam + 1 < 16 ? 16 : (st.maxParam + 1 > kMaxProxies ? kMaxProxies : st.maxParam + 1);

        const int steps = (int)panels_.size() + 1;
        for (int s = 0; s < 2; ++s)
        {
            lanes::skin::Slot sl;
            sl.letter = s ? "B" : "A";
            sl.pickerParam = s ? kPanelB : kPanelA;
            sl.pickerSteps = steps;
            sl.stepOf.assign(found.size(), 0);
            for (size_t i = 0, k = 0; i < found.size(); ++i) if (m.usable(i)) sl.stepOf[i] = (int)++k;
            sl.paramBase = kProxyBase + s * proxies_;
            sl.paramCount = proxies_;
            sl.fnKey = 1 + s;
            m.addSlot(sl, s, kPages, st);
        }
        const std::string text = m.result();
        std::string current;
        lanes::skin::readText(skins + "/TUI.json", current);
        const bool changed = current != text;
        bool wrote = true;
        if (changed) wrote = writeAtomically(skins + "/TUI.json", text);

        // 3. the report: on the Status knob, and in panel-test.txt beside the plugin
        char line[200];
        std::snprintf(line, sizeof line, "%d panels, %d pages, %d KB, %d params. %s", (int)panels_.size(), st.pages,
                      (int)(text.size() / 1024), kProxyBase + 2 * proxies_,
                      !wrote ? "CAN'T WRITE SKIN" : changed ? "Skin rebuilt: re-add or restart" : "Skin up to date");
        status_ = line;
        std::string report = status_ + "\n\n";
        for (size_t i = 0; i < panels_.size(); ++i)
            report += panels_[i].entry.name + (panels_[i].relative ? " [rel] " : " [abs] ") + panels_[i].entry.dir + "\n";
        if (st.replacementConflicts) report += "\nreplacementStrings conflicts: " + std::to_string(st.replacementConflicts) + "\n";
        for (const std::string& p : st.problems) report += "problem: " + p + "\n";
        writeAtomically(own + "/panel-test.txt", report);
        mpc::log("Lanes Panel Test: %s", status_.c_str());
    }
};

}  // namespace

MPC_PLUGIN_ENTRY(LanesPanelTest)
