// plugin_scan.h - find the MPC plugins installed on every drive (Coupler and its tools).
// Every "VST2 Plugins" folder the MPC lists is scanned; only instruments built for this CPU are kept, A to Z.
#pragma once
#include "mpc_plugin.h"

#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#if !defined(_WIN32)
  #include <dirent.h>
  #include <sys/stat.h>
#endif

namespace lanes {

constexpr int kMaxPlugins = 500;     // plugins listed in a slot picker

// ----- a plugin found on the drive ---------------------------------------------
struct PluginEntry
{
    std::string folder;     // folder name inside "VST2 Plugins" (saved in projects)
    std::string name;       // plugin.json "name"
    std::string vendor;     // plugin.json "manufacturer"
    std::string binary;     // absolute path of the library for this CPU
    std::string dir;        // absolute path of the plugin folder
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
                auto hex4 = [&](size_t at, unsigned& cp) {
                    if (at + 4 > json.size()) return false;
                    cp = 0;
                    for (size_t i = at; i < at + 4; ++i)
                    {
                        const char h = json[i];
                        cp = cp * 16 + (unsigned)(h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : 99);
                        if (cp > 0xFFFFF) return false;
                    }
                    return true;
                };
                for (++q; q < json.size() && json[q] != '"'; ++q)
                {
                    if (json[q] != '\\' || q + 1 >= json.size()) { v.push_back(json[q]); continue; }
                    const char e = json[++q];
                    unsigned cp = 0;
                    if (e == 'u' && hex4(q + 1, cp))   // "\u03c0" (πClideaN's plugin.json) -> UTF-8
                    {
                        q += 4;
                        unsigned lo = 0;
                        if (cp >= 0xD800 && cp < 0xDC00 && q + 6 < json.size() && json[q + 1] == '\\' && json[q + 2] == 'u' && hex4(q + 3, lo))
                        { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); q += 6; }
                        if (cp < 0x80) v.push_back((char)cp);
                        else if (cp < 0x800) { v.push_back((char)(0xC0 | (cp >> 6))); v.push_back((char)(0x80 | (cp & 0x3F))); }
                        else if (cp < 0x10000) { v.push_back((char)(0xE0 | (cp >> 12))); v.push_back((char)(0x80 | ((cp >> 6) & 0x3F))); v.push_back((char)(0x80 | (cp & 0x3F))); }
                        else { v.push_back((char)(0xF0 | (cp >> 18))); v.push_back((char)(0x80 | ((cp >> 12) & 0x3F))); v.push_back((char)(0x80 | ((cp >> 6) & 0x3F))); v.push_back((char)(0x80 | (cp & 0x3F))); }
                        continue;
                    }
                    v.push_back(e == 'n' ? '\n' : e == 't' ? '\t' : e);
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

// Every "VST2 Plugins" folder the MPC could list plugins from: the one Coupler is in first, then the same folder at the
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
            if (pe.name.empty() || pe.name == "Coupler" || pe.name == "Lanes") continue;   // never host ourselves (or Lanes)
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
            pe.dir = dir;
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

// Can this plugin send MIDI? Every community sequencer we know of sends its notes on its own ALSA MIDI port, so its
// library names "snd_seq_open" (libasound, often through dlopen) or "/dev/snd/seq"; plain synths name neither
// (checked on the 28 catalog sequencers and on synths, 2.5). Only the ELF string and read-only data sections are
// read, not the code, so a big synth costs a few MB at most. Not an ELF file: the whole file is searched.
inline bool sendsMidi(const std::string& path)
{
#if !defined(_WIN32)
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    static const char* const kNeedles[] = {"snd_seq_open", "/dev/snd/seq"};
    auto searchRange = [f](long off, long len) {
        if (off < 0 || len <= 0 || std::fseek(f, off, SEEK_SET) != 0) return false;
        std::string carry;
        char buf[65536];
        while (len > 0)
        {
            const size_t want = (size_t)std::min<long>(len, (long)sizeof(buf));
            const size_t got = std::fread(buf, 1, want, f);
            if (got == 0) break;
            len -= (long)got;
            std::string chunk = carry;
            chunk.append(buf, got);
            for (const char* n : kNeedles) if (chunk.find(n) != std::string::npos) return true;
            carry = chunk.size() > 16 ? chunk.substr(chunk.size() - 16) : chunk;
        }
        return false;
    };
    unsigned char e[64] = {0};
    bool found = false;
    const bool elf = std::fread(e, 1, sizeof(e), f) == sizeof(e) && e[0] == 0x7f && e[1] == 'E' && e[2] == 'L' && e[3] == 'F' && e[5] == 1;
    if (elf)
    {
        const bool is64 = e[4] == 2;
        auto rd = [](const unsigned char* p, int n) { unsigned long long v = 0; for (int i = n - 1; i >= 0; --i) v = (v << 8) | p[i]; return v; };
        const unsigned long long shoff = is64 ? rd(e + 0x28, 8) : rd(e + 0x20, 4);
        const unsigned shentsize = (unsigned)(is64 ? rd(e + 0x3A, 2) : rd(e + 0x2E, 2));
        const unsigned shnum = (unsigned)(is64 ? rd(e + 0x3C, 2) : rd(e + 0x30, 2));
        if (shoff == 0 || shnum == 0 || shentsize < (is64 ? 64u : 40u) || shnum > 4096) found = searchRange(0, LONG_MAX);
        else
        {
            std::vector<unsigned char> sh((size_t)shentsize * shnum);
            if (std::fseek(f, (long)shoff, SEEK_SET) == 0 && std::fread(sh.data(), 1, sh.size(), f) == sh.size())
                for (unsigned i = 0; i < shnum && !found; ++i)
                {
                    const unsigned char* h = sh.data() + (size_t)i * shentsize;
                    const unsigned type = (unsigned)rd(h + 4, 4);
                    const unsigned long long flags = is64 ? rd(h + 8, 8) : rd(h + 8, 4);
                    const unsigned long long off = is64 ? rd(h + 0x18, 8) : rd(h + 0x10, 4);
                    const unsigned long long size = is64 ? rd(h + 0x20, 8) : rd(h + 0x14, 4);
                    const bool strtab = type == 3, data = type == 1 && !(flags & 0x4);   // SHT_STRTAB / PROGBITS without code
                    if (strtab || data) found = searchRange((long)off, (long)size);
                }
        }
    }
    else found = searchRange(0, LONG_MAX);
    std::fclose(f);
    return found;
#else
    (void)path;
    return false;
#endif
}

}  // namespace lanes
