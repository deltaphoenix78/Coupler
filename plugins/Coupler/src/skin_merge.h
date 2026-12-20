// skin_merge.h - build one MPC touch skin (TUI.json) that holds other plugins' own panels.
//
// The MPC reads a plugin's skin once, when the plugin is put on a track, and never swaps it while it runs. So a host
// that wants to show the panel of whatever plugin is in a slot builds, ahead of time, one skin that holds the pages of
// every plugin that could be there, and shows only the one that matches the slot's picker (IndexedEnabling on the
// picker parameter, docs/ui-reference.md 7.4). For each slot and source plugin:
//   * the plugin's custom components are copied under a unique prefix ("s0p3:knob_cutoff"),
//   * every "Parameter N" handle becomes "Parameter <slot base + N>", the host's proxy for that plugin parameter,
//   * every image path is pointed at the image in the plugin's own Plugin Skins folder,
//   * each of the plugin's tabs becomes a page; the host's tab "<slot> <k>" shows page k of the selected plugin.
// Plugins' replacementStrings are merged first come, first served (a proxy index can only have one list).
#pragma once

#include "mini_json.h"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace lanes {
namespace skin {

using json::Value;

struct Source
{
    std::string name;          // shown in logs
    std::string skinDir;       // absolute path of the plugin's "Plugin Skins" folder
    std::string imagePrefix;   // put in front of every image path of this plugin ("../../X/Plugin Skins/" or "/abs/.../")
};

struct Slot
{
    std::string letter;        // tab names are "<letter> <page>", e.g. "SEQ 1"
    int pickerParam = 0;       // host parameter that selects the plugin (-1: one plugin per slot, always shown)
    int pickerSteps = 1;       // None + number of plugins in the picker
    std::vector<int> stepOf;   // stepOf[source index] = picker step showing it (0 = not in this picker)
    int paramBase = 0;         // host parameter index of the plugin's parameter 0
    int paramCount = 0;        // proxies this slot has; handles past it are dropped
    // Optional (Coupler 2.4.1): host parameter for parameter n of source i, or -1 (dropped); replaces
    // paramBase + n for the panels. proxyOf: host parameter -> this slot's proxy number, or -1.
    std::function<int(int, int)> hostParam;
    std::function<int(int)> proxyOf;
    int fnKey = 1;             // first function key of this slot's pages (8 sub-tabs each, then the next key)
    int overflowFnKey = -1;    // Coupler 2.4.1: pages 9-16 go on this function key instead of the next one
    // Optional generic page (the host's own knobs) shown while no panel matches, repeated genericPages times, each
    // copy's "Parameter N" handles shifted by paramBase - genericTemplateBase + page * genericStride.
    const Value* genericTemplate = nullptr;   // a CustomComponentDefinition
    int genericTemplateBase = 0;
    int genericStride = 16;
    int genericPages = 0;
    std::string genericEnable;                // e.g. "IndexedEnabling/0/9/Parameter 5"
    const Value* qlinkBounds = nullptr;       // qlinkBoundsData for every page (Q-Link groups); null: []
    std::vector<const Value*> pageBounds;     // per page, overrides qlinkBounds where set (a favorite's own groups)
    // Optional: rebind a control to another host parameter. Called for every handle that is exactly "Parameter N"
    // with N one of this slot's proxies, on each page: (source index or -1 for the generic page, page, proxy number).
    // Returns the host parameter to bind instead, or -1 to keep the proxy. Coupler binds the controls on a page's
    // Q-Links to that page's Q-Link parameters this way, so the knobs turn them and the MPC highlights them.
    std::function<int(int, int, int)> rebind;
};

struct Stats
{
    int panels = 0;            // sources whose skin was read
    int pages = 0;             // pages copied, all slots
    int maxParam = -1;         // highest "Parameter N" any source uses
    int replacementConflicts = 0;
    std::vector<std::string> problems;
};

inline bool readText(const std::string& path, std::string& out)
{
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out.clear();
    char buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    std::fclose(f);
    return true;
}

inline bool endsWithImageExt(const std::string& s)
{
    auto ends = [&](const char* e) {
        const size_t n = std::strlen(e);
        if (s.size() < n) return false;
        for (size_t i = 0; i < n; ++i)
        {
            char c = s[s.size() - n + i];
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            if (c != e[i]) return false;
        }
        return true;
    };
    return ends(".png") || ends(".jpg") || ends(".jpeg");
}

// Highest N in "Parameter N" / "Parameter {Increment:Base=N" inside a string, or -1.
inline int maxParamIn(const std::string& s)
{
    int best = -1;
    static const char* kP = "Parameter ";
    for (size_t p = s.find(kP); p != std::string::npos; p = s.find(kP, p + 1))
    {
        size_t q = p + std::strlen(kP);
        if (s.compare(q, 15, "{Increment:Base") == 0) { q = s.find('=', q); if (q == std::string::npos) break; ++q; }
        if (q >= s.size() || s[q] < '0' || s[q] > '9') continue;
        int n = 0;
        while (q < s.size() && s[q] >= '0' && s[q] <= '9') n = n * 10 + (s[q++] - '0');
        best = std::max(best, n);
    }
    return best;
}

// Every N in "Parameter N" / "Parameter {Increment:Base=N" inside a string, added to out.
inline void paramsIn(const std::string& s, std::set<int>& out)
{
    static const char* kP = "Parameter ";
    for (size_t p = s.find(kP); p != std::string::npos; p = s.find(kP, p + 1))
    {
        size_t q = p + std::strlen(kP);
        if (s.compare(q, 15, "{Increment:Base") == 0) { q = s.find('=', q); if (q == std::string::npos) break; ++q; }
        if (q >= s.size() || s[q] < '0' || s[q] > '9') continue;
        int n = 0;
        while (q < s.size() && s[q] >= '0' && s[q] <= '9' && n < 1000000) n = n * 10 + (s[q++] - '0');
        out.insert(n);
    }
}
inline void paramsDeep(const Value& v, std::set<int>& out)
{
    if (v.type == Value::String) { paramsIn(v.text, out); return; }
    for (const Value& i : v.items) paramsDeep(i, out);
    for (const auto& kv : v.members) paramsDeep(kv.second, out);
}

// "Parameter N" -> "Parameter base+N"; an index the host has no proxy for becomes "Invalid" (hidden, inert).
// With map set, N goes to map(N) instead (-1: no proxy).
inline std::string shiftParams(const std::string& s, int base, int count, const std::function<int(int)>* map = nullptr)
{
    static const char* kP = "Parameter ";
    if (s.find(kP) == std::string::npos) return s;
    std::string o;
    size_t from = 0;
    for (size_t p = s.find(kP); p != std::string::npos; p = s.find(kP, p + 1))
    {
        size_t q = p + std::strlen(kP);
        size_t numAt = q;
        if (s.compare(q, 15, "{Increment:Base") == 0) { numAt = s.find('=', q); if (numAt == std::string::npos) break; ++numAt; }
        if (numAt >= s.size() || s[numAt] < '0' || s[numAt] > '9') continue;
        size_t e = numAt;
        long n = 0;
        while (e < s.size() && s[e] >= '0' && s[e] <= '9') n = n * 10 + (s[e++] - '0');
        const long to = map ? (long)(*map)((int)n) : (n < count ? n + base : -1);
        if (numAt == q && to < 0) { o.append(s, from, p - from); o += "Invalid"; from = e; continue; }
        o.append(s, from, numAt - from);
        o += std::to_string(to < 0 ? n + base : to);
        from = e;
    }
    o.append(s, from, std::string::npos);
    return o;
}

// Rewrite every string that is exactly "Parameter N" with proxyOf(N) >= 0 through f(proxyOf(N)); -1 keeps it.
inline void rebindParams(Value& v, const std::function<int(int)>& proxyOf, const std::function<int(int)>& f)
{
    static const char* kP = "Parameter ";
    if (v.type == Value::String)
    {
        if (v.text.compare(0, 10, kP) != 0 || v.text.size() <= 10) return;
        long n = 0;
        for (size_t i = 10; i < v.text.size(); ++i) { const char c = v.text[i]; if (c < '0' || c > '9') return; n = n * 10 + (c - '0'); }
        if (n > 1000000) return;
        const int k = proxyOf((int)n);
        if (k < 0) return;
        const int r = f(k);
        if (r >= 0) v.text = "Parameter " + std::to_string(r);
        return;
    }
    for (Value& i : v.items) rebindParams(i, proxyOf, f);
    for (auto& kv : v.members) rebindParams(kv.second, proxyOf, f);
}

class Merger
{
public:
    bool flattenPages = false;   // Coupler 2.4.4: page controls straight on the tab (see flattenInto)
    // A proxy can carry only one replacement list, and a list also replaces the plugin's own (live) value text, so a
    // host whose proxies serve several plugins should leave them out.
    bool keepReplacements = true;

    // base: the host's own skin (its tabs are kept first). Returns false only if base is unusable.
    bool begin(const Value& base)
    {
        out_ = base;
        Value* pd = out_.get("pageData");
        if (!pd || !pd->isObject()) return false;
        Value* cd = pd->get("componentDefinitions");
        if (!cd) { cd = &pd->add("componentDefinitions", Value::obj()); cd->add("version", Value::num(2)); cd->add("importFiles", Value::arr()); }
        if (!cd->get("localComponentDefinitions")) cd->add("localComponentDefinitions", Value::arr());
        if (!pd->get("replacementStrings")) pd->add("replacementStrings", Value::arr());
        if (!pd->get("tabs")) pd->add("tabs", Value::arr());
        for (const Value& r : pd->get("replacementStrings")->items)
            if (const Value* k = r.get("key")) usedReplacement_.insert(k->text);
        return true;
    }

    // Read every source once (index = position in `sources`).
    void load(const std::vector<Source>& sources, Stats& st)
    {
        src_.clear();
        for (const Source& s : sources)
        {
            Loaded L;
            L.src = s;
            std::string text, err;
            if (!readText(s.skinDir + "/TUI.json", text)) { src_.push_back(std::move(L)); continue; }
            Value v;
            if (!json::parse(text, v, &err)) { st.problems.push_back(s.name + ": " + err); src_.push_back(std::move(L)); continue; }
            Value* pd = v.get("pageData");
            if (!pd) { st.problems.push_back(s.name + ": no pageData"); src_.push_back(std::move(L)); continue; }
            if (const Value* info = pd->get("info"))
                if (const Value* t = info->get("type"))
                    if (t->text != "CompleteDescription") { st.problems.push_back(s.name + ": " + t->text + " skins are not supported"); src_.push_back(std::move(L)); continue; }
            if (Value* cd = pd->get("componentDefinitions"))
            {
                if (Value* lc = cd->get("localComponentDefinitions"))
                    for (Value& d : lc->items) L.defs.push_back(d);
                if (Value* imp = cd->get("importFiles"))
                    for (const Value& f : imp->items) importDefs(s.skinDir, f.text, L.defs, 0, st, s.name);
            }
            for (const Value& d : L.defs) if (const Value* k = d.get("key")) L.defNames.insert(k->text);
            if (Value* rs = pd->get("replacementStrings")) L.replacements = rs->items;
            std::vector<const Value*> tabs;
            if (Value* t = pd->get("tabs")) for (const Value& tab : t->items) tabs.push_back(&tab);
            std::stable_sort(tabs.begin(), tabs.end(), [](const Value* a, const Value* b) {
                const long long ka = a->get("fnKeyIndex") ? a->get("fnKeyIndex")->asInt() : 0, kb = b->get("fnKeyIndex") ? b->get("fnKeyIndex")->asInt() : 0;
                if (ka != kb) return ka < kb;
                const long long sa = a->get("fnKeySubIndex") ? a->get("fnKeySubIndex")->asInt() : 0, sb = b->get("fnKeySubIndex") ? b->get("fnKeySubIndex")->asInt() : 0;
                return sa < sb;
            });
            for (const Value* t : tabs) L.tabs.push_back(*t);
            L.ok = !L.tabs.empty();
            if (L.ok)
            {
                ++st.panels;
                L.maxParam = maxParamDeep(v);
                for (const Value& d : L.defs) paramsDeep(d, L.params);
                for (const Value& tb : L.tabs) paramsDeep(tb, L.params);
                if (!L.params.empty()) L.maxParam = std::max(L.maxParam, *L.params.rbegin());
                st.maxParam = std::max(st.maxParam, L.maxParam);
            }
            src_.push_back(std::move(L));
        }
    }

    int maxParamOf(size_t i) const { return i < src_.size() ? src_[i].maxParam : -1; }
    const std::set<int>& paramsOf(size_t i) const { static const std::set<int> none; return i < src_.size() ? src_[i].params : none; }
    bool usable(size_t i) const { return i < src_.size() && src_[i].ok; }
    size_t pageCount(size_t i) const { return i < src_.size() ? src_[i].tabs.size() : 0; }
    // Source i's page k's own Q-Link rectangles (qlinkBoundsData), or null if it has none.
    const Value* pageBounds(size_t i, size_t k) const
    {
        if (i >= src_.size() || k >= src_[i].tabs.size()) return nullptr;
        const Value* b = src_[i].tabs[k].get("qlinkBoundsData");
        return (b && b->isArray() && !b->items.empty()) ? b : nullptr;
    }
    // Function key and sub-tab (0-based) of source i's page k, as its own skin had them.
    void pageKey(size_t i, size_t k, int& fn, int& sub) const
    {
        fn = 0; sub = 0;
        if (i >= src_.size() || k >= src_[i].tabs.size()) return;
        if (const Value* f = src_[i].tabs[k].get("fnKeyIndex")) fn = (int)f->asInt();
        if (const Value* f = src_[i].tabs[k].get("fnKeySubIndex")) sub = (int)f->asInt();
    }
    std::string pageName(size_t i, size_t k) const
    {
        if (i >= src_.size() || k >= src_[i].tabs.size()) return std::string();
        const Value* n = src_[i].tabs[k].get("tabName");
        return n ? n->text : std::string();
    }

    // Add one slot's pages (maxPages tabs on slot.fnKey, sub-tabs 0..maxPages-1).
    void addSlot(const Slot& slot, int slotIndex, int maxPages, Stats& st)
    {
        Value* pd = out_.get("pageData");
        Value& defs = *pd->get("componentDefinitions")->get("localComponentDefinitions");
        Value& reps = *pd->get("replacementStrings");
        std::vector<Value> pageEntries((size_t)maxPages, Value::arr());
        for (size_t i = 0; i < src_.size(); ++i)
        {
            const Loaded& L = src_[i];
            const int step = i < slot.stepOf.size() ? slot.stepOf[i] : 0;
            if (!L.ok || step <= 0) continue;
            const std::string prefix = "s" + std::to_string(slotIndex) + "p" + std::to_string(i) + ":";
            Ctx c{prefix, &L.defNames, slot.paramBase, slot.paramCount, L.src.imagePrefix, nullptr};
            if (slot.hostParam) c.map = [&slot, i](int n) { return slot.hostParam((int)i, n); };
            const std::function<int(int)> proxyOf = slot.proxyOf ? slot.proxyOf : std::function<int(int)>(
                [&slot](int h) { return h >= slot.paramBase && h < slot.paramBase + slot.paramCount ? h - slot.paramBase : -1; });
            for (const Value& d : L.defs)
            {
                Value nd = d;
                if (Value* k = nd.get("key")) k->text = prefix + k->text;
                if (Value* v = nd.get("value")) transform(*v, c, std::string());
                defs.push(std::move(nd));
            }
            for (const Value& r : keepReplacements ? L.replacements : std::vector<Value>())
            {
                Value nr = r;
                transform(nr, c, std::string());
                const Value* k = nr.get("key");
                if (!k || k->text == "Invalid") continue;
                if (usedReplacement_.count(k->text)) { ++st.replacementConflicts; continue; }
                usedReplacement_.insert(k->text);
                reps.push(std::move(nr));
            }
            for (size_t k = 0; k < L.tabs.size() && (int)k < maxPages; ++k)
            {
                const Value& tab = L.tabs[k];
                std::string pageDef;
                if (const Value* cd = tab.get("componentDefinition"))   // version 1: inline root
                {
                    Value d = *cd;
                    transform(d, c, std::string());
                    if (slot.rebind)
                        rebindParams(d, proxyOf, [&](int n) { return slot.rebind((int)i, (int)k, n); });
                    pageDef = prefix + "page" + std::to_string(k);
                    Value entry = Value::obj();
                    entry.add("key", Value::str(pageDef));
                    entry.add("value", std::move(d));
                    defs.push(std::move(entry));
                }
                else if (const Value* cn = tab.get("componentName"))   // versions 2/3: a named root
                {
                    pageDef = L.defNames.count(cn->text) ? prefix + cn->text : cn->text;
                    if (slot.rebind && L.defNames.count(cn->text))   // a copy of the root for this page, rebound
                        for (const Value& od : L.defs)
                            if (const Value* key = od.get("key"))
                                if (key->text == cn->text)
                                {
                                    Value nd = od;
                                    if (Value* v = nd.get("value"))
                                    {
                                        transform(*v, c, std::string());
                                        rebindParams(*v, proxyOf, [&](int n) { return slot.rebind((int)i, (int)k, n); });
                                    }
                                    pageDef = prefix + "qlpage" + std::to_string(k);
                                    nd.get("key")->text = pageDef;
                                    defs.push(std::move(nd));
                                    break;
                                }
                }
                if (pageDef.empty()) continue;
                ++st.pages;
                const std::string enable = slot.pickerParam < 0 ? std::string() :   // < 0: always shown
                                           "IndexedEnabling/" + std::to_string(step) + "/" + std::to_string(slot.pickerSteps) +
                                               "/Parameter " + std::to_string(slot.pickerParam);
                if (!flattenPages || !flattenInto(pageEntries[k], defs, pageDef, enable)) pageEntries[k].push(pageEntry(pageDef, enable));
                else if (pageDef.rfind(prefix + "page", 0) == 0 || pageDef.rfind(prefix + "qlpage", 0) == 0) dropDef(defs, pageDef);
            }
        }
        for (int k = 0; k < slot.genericPages && k < maxPages && slot.genericTemplate; ++k)
        {
            Value d = *slot.genericTemplate;
            if (Value* cds = d.get("componentsData"))   // an empty proxy (no plugin parameter) hides its knob
                for (Value& e : cds->items)
                    if (Value* b = e.get("bounds"))
                        if (Value* sw = b->get("showWhenDataModelInvalid")) sw->text = "HideOnInvalidName";
            static const std::set<std::string> kNoNames;
            Ctx c{std::string(), &kNoNames, slot.paramBase - slot.genericTemplateBase + k * slot.genericStride, 1 << 30, std::string(), nullptr};
            transform(d, c, std::string());
            const std::function<int(int)> proxyOf = slot.proxyOf ? slot.proxyOf : std::function<int(int)>(
                [&slot](int h) { return h >= slot.paramBase && h < slot.paramBase + slot.paramCount ? h - slot.paramBase : -1; });
            if (slot.rebind)
                rebindParams(d, proxyOf, [&](int n) { return slot.rebind(-1, k, n); });
            const std::string def = "s" + std::to_string(slotIndex) + "gen" + std::to_string(k);
            Value entry = Value::obj();
            entry.add("key", Value::str(def));
            entry.add("value", std::move(d));
            defs.push(std::move(entry));
            if (!flattenPages || !flattenInto(pageEntries[(size_t)k], defs, def, slot.genericEnable))
                pageEntries[(size_t)k].push(pageEntry(def, slot.genericEnable));
            else dropDef(defs, def);
        }
        Value& tabs = *pd->get("tabs");
        for (int k = 0; k < maxPages; ++k)
        {
            Value root = Value::obj();
            root.add("version", Value::num(2));
            root.add("actions", Value::arr());
            root.add("backgroundData", background("ff101012"));
            root.add("ignoreMousePresses", Value::boolean(false));
            root.add("disableCoarseDataWheel", Value::boolean(false));
            root.add("componentsData", std::move(pageEntries[(size_t)k]));
            Value tab = Value::obj();
            tab.add("version", Value::num(1));
            tab.add("tabName", Value::str(slot.letter + " " + std::to_string(k + 1)));
            tab.add("fnKeyIndex", Value::num(k >= 8 && slot.overflowFnKey >= 0 ? slot.overflowFnKey : slot.fnKey + k / 8));
            tab.add("fnKeySubIndex", Value::num(k % 8));
            tab.add("componentDefinition", std::move(root));
            const Value* qb = (size_t)k < slot.pageBounds.size() && slot.pageBounds[(size_t)k] ? slot.pageBounds[(size_t)k] : slot.qlinkBounds;
            tab.add("qlinkBoundsData", qb ? *qb : Value::arr());
            tabs.push(std::move(tab));
        }
    }

    // Add a tab after the slots' tabs (a host page that sits on a later function key).
    void appendTab(const Value& tab) { if (Value* pd = out_.get("pageData")) if (Value* t = pd->get("tabs")) t->push(tab); }
    // Tabs in function key order (F1 sub-tabs, F2 sub-tabs, ...), as a built skin has them.
    void sortTabs()
    {
        Value* pd = out_.get("pageData");
        Value* t = pd ? pd->get("tabs") : nullptr;
        if (!t) return;
        auto key = [](const Value& v, const char* k) { const Value* x = v.get(k); return x ? x->asInt() : 0; };
        std::stable_sort(t->items.begin(), t->items.end(), [&](const Value& a, const Value& b) {
            const long long fa = key(a, "fnKeyIndex"), fb = key(b, "fnKeyIndex");
            return fa != fb ? fa < fb : key(a, "fnKeySubIndex") < key(b, "fnKeySubIndex");
        });
    }

    std::string result() const { return json::write(out_); }

private:
    struct Loaded
    {
        Source src;
        bool ok = false;
        int maxParam = -1;
        std::set<int> params;      // every parameter its pages use
        std::vector<Value> defs;
        std::set<std::string> defNames;
        std::vector<Value> replacements;
        std::vector<Value> tabs;
    };
    struct Ctx
    {
        std::string prefix;
        const std::set<std::string>* names;
        int base, count;
        std::string imagePrefix;
        std::function<int(int)> map;   // set: plugin parameter -> host parameter (-1: none), instead of base/count
    };
    Value out_;
    std::vector<Loaded> src_;
    std::set<std::string> usedReplacement_;

    static int maxParamDeep(const Value& v)
    {
        int m = -1;
        if (v.type == Value::String) return maxParamIn(v.text);
        for (const Value& i : v.items) m = std::max(m, maxParamDeep(i));
        for (const auto& kv : v.members)
        {
            // replacementStrings keys are "Parameter N" too, and count
            m = std::max(m, maxParamDeep(kv.second));
        }
        return m;
    }

    static void importDefs(const std::string& dir, const std::string& rel, std::vector<Value>& defs, int depth, Stats& st, const std::string& who)
    {
        if (depth > 4 || rel.empty()) return;
        const std::string path = rel[0] == '/' ? rel : dir + "/" + rel;
        std::string text, err;
        if (!readText(path, text)) return;   // the MPC ignores a missing import too
        Value v;
        if (!json::parse(text, v, &err)) { st.problems.push_back(who + ": " + rel + ": " + err); return; }
        const size_t slash = path.find_last_of('/');
        const std::string sub = slash == std::string::npos ? dir : path.substr(0, slash);
        if (Value* lc = v.get("localComponentDefinitions")) for (Value& d : lc->items) defs.push_back(d);
        if (Value* imp = v.get("importFiles")) for (const Value& f : imp->items) importDefs(sub, f.text, defs, depth + 1, st, who);
    }

    static void transform(Value& v, const Ctx& c, const std::string& key)
    {
        switch (v.type)
        {
            case Value::String:
                if ((key == "type" || key == "componentName" || key == "additionalData") && c.names->count(v.text)) { v.text = c.prefix + v.text; return; }
                if (!v.text.empty() && v.text[0] != '/' && endsWithImageExt(v.text)) { v.text = c.imagePrefix + v.text; return; }
                v.text = shiftParams(v.text, c.base, c.count, c.map ? &c.map : nullptr);
                return;
            case Value::Array:
                for (Value& i : v.items) transform(i, c, key);
                return;
            case Value::Object:
                for (auto& kv : v.members) transform(kv.second, c, kv.first);
                return;
            default:
                return;
        }
    }

    static Value background(const char* colour)
    {
        auto one = [&]() { Value f = Value::obj(); f.add("version", Value::num(1)); f.add("colour", Value::str(colour)); f.add("image", Value::str("")); return f; };
        Value b = Value::obj();
        b.add("version", Value::num(1));
        b.add("focussed", one());
        b.add("unfocussed", one());
        return b;
    }

    // Put the controls of page definition `def` straight on the tab, each shown only while `enable` holds, instead
    // of one child component holding them: the MPC's tap-to-select-Q-Link-bank ("Q-Link" action) only moved the
    // outline for controls directly on the tab (Coupler 2.4.4, seen on a Live III). False if def is not found.
    static bool flattenInto(Value& out, const Value& defs, const std::string& def, const std::string& enable)
    {
        const Value* page = nullptr;
        for (const Value& d : defs.items)
            if (const Value* k = d.get("key")) if (k->text == def) { page = d.get("value"); break; }
        const Value* cds = page ? page->get("componentsData") : nullptr;
        if (!cds) return false;
        for (const Value& e : cds->items)
        {
            Value ne = e;
            Value* b = ne.get("bounds");
            if (!b) { ne.add("bounds", Value::obj()); b = ne.get("bounds"); }
            if (Value* v = b->get("version")) v->text = "2"; else b->add("version", Value::num(2));
            Value* inv = b->get("additionalInvalidatingHandles");
            if (!inv) { b->add("additionalInvalidatingHandles", Value::arr()); inv = b->get("additionalInvalidatingHandles"); }
            for (size_t a = 0; a < enable.size();)
            {
                size_t z = enable.find('|', a);
                if (z == std::string::npos) z = enable.size();
                if (z > a) inv->push(Value::str(enable.substr(a, z - a)));
                a = z + 1;
            }
            out.push(std::move(ne));
        }
        return true;
    }

    static void dropDef(Value& defs, const std::string& def)
    {
        for (size_t i = defs.items.size(); i-- > 0;)
            if (const Value* k = defs.items[i].get("key")) if (k->text == def) { defs.items.erase(defs.items.begin() + (long)i); return; }
    }

    static Value pageEntry(const std::string& def, const std::string& enable)
    {
        Value cd = Value::obj();
        cd.add("version", Value::num(1));
        cd.add("name", Value::str(def));
        cd.add("type", Value::str(def));
        Value data = Value::obj();
        data.add("version", Value::num(1));
        data.add("handleName", Value::str("Data"));
        cd.add("data", std::move(data));
        Value remap = Value::obj();
        remap.add("version", Value::num(1));
        remap.add("map", Value::arr());
        Value bounds = Value::obj();
        bounds.add("version", Value::num(2));
        bounds.add("acceptsHWFocus", Value::str("Children"));
        bounds.add("showWhenDataModelInvalid", Value::str("Show"));
        bounds.add("whenVisible", Value::str("Always"));
        bounds.add("boundsType", Value::str("Absolute"));
        bounds.add("bounds", Value::str("0 0 1280 628"));
        Value inv = Value::arr();
        for (size_t a = 0; a < enable.size();)   // several handles separated by '|'
        {
            size_t b = enable.find('|', a);
            if (b == std::string::npos) b = enable.size();
            if (b > a) inv.push(Value::str(enable.substr(a, b - a)));
            a = b + 1;
        }
        bounds.add("additionalInvalidatingHandles", std::move(inv));
        Value e = Value::obj();
        e.add("version", Value::num(2));
        e.add("componentData", std::move(cd));
        e.add("handle remapping", std::move(remap));
        e.add("bounds", std::move(bounds));
        return e;
    }
};

}  // namespace skin
}  // namespace lanes
