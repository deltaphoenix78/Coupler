// xpl_preset.h - read an MPC preset file (.xpl) of another plugin, for Coupler's Preset knobs.
//
// Many SDK plugins ship their sounds as .xpl files in "<plugin folder>/Presets/" instead of VST programs, and the
// MPC's own preset bar only lists the plugin it hosts (Coupler). So Coupler lists those files itself and loads one
// by handing its state to the hosted plugin with effSetChunk. Format: docs/presets.md section 4.
//   <state64>  standard base 64        <state>  JUCE base 64 ("<size>.<data>", 6 bits at a time, low bits first)
//   the state: a VST "CcnK" file, big-endian: FBCh (bank chunk at 160), FPCh (program chunk at 60),
//   FxCk (program of plain float values at 56).
#pragma once

#include "plugin_scan.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <dirent.h>
#include <string>
#include <vector>

namespace xpl {

struct Entry
{
    std::string name;   // shown on the knob (the last item of the file name)
    std::string path;   // absolute path of the .xpl file
};

inline std::string lower(std::string s) { for (char& c : s) c = (char)std::tolower((unsigned char)c); return s; }

// The plugin's factory presets, in the MPC's order (whole file name, as text, ignoring case).
inline std::vector<Entry> list(const std::string& pluginDir)
{
    std::vector<Entry> out;
    const std::string dir = pluginDir + "/Presets";
    DIR* d = opendir(dir.c_str());
    if (!d) return out;
    std::vector<std::string> files;
    while (dirent* e = readdir(d))
    {
        const std::string n = e->d_name;
        if (n.size() > 4 && lower(n.substr(n.size() - 4)) == ".xpl" && n[0] != '.') files.push_back(n);
    }
    closedir(d);
    std::sort(files.begin(), files.end(), [](const std::string& a, const std::string& b) { return lower(a) < lower(b); });
    for (const std::string& f : files)
    {
        std::string stem = f.substr(0, f.size() - 4);
        const size_t dash = stem.rfind('-');
        const bool numbered = !stem.empty() && std::isdigit((unsigned char)stem[0]);
        Entry en;
        en.name = (numbered && dash != std::string::npos) ? stem.substr(dash + 1) : stem;
        en.path = dir + "/" + f;
        out.push_back(en);
    }
    return out;
}

inline bool between(const std::string& text, const char* open, const char* close, std::string& out)
{
    const size_t a = text.find(open);
    if (a == std::string::npos) return false;
    const size_t b = text.find(close, a);
    if (b == std::string::npos) return false;
    out = text.substr(a + std::strlen(open), b - a - std::strlen(open));
    return true;
}

inline std::vector<uint8_t> base64(const std::string& s)
{
    std::vector<uint8_t> out;
    uint32_t acc = 0; int bits = 0;
    for (char c : s)
    {
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else continue;   // whitespace, padding
        acc = (acc << 6) | (uint32_t)v; bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back((uint8_t)(acc >> bits)); }
    }
    return out;
}

inline std::vector<uint8_t> juceBase64(const std::string& text)
{
    static const char* kAlphabet = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+";
    std::vector<uint8_t> out;
    const size_t dot = text.find('.');
    if (dot == std::string::npos) return out;
    long size = std::strtol(text.c_str(), nullptr, 10);
    if (size <= 0 || size > (64 << 20)) return out;
    out.assign((size_t)size, 0);
    size_t i = 0;
    for (size_t p = dot + 1; p < text.size(); ++p)
    {
        const char* f = std::strchr(kAlphabet, text[p]);
        if (!f || !text[p]) continue;
        const int v = (int)(f - kAlphabet);
        for (int k = 0; k < 6; ++k)
        {
            const size_t pos = i * 6 + (size_t)k;
            if ((pos >> 3) < out.size() && ((v >> k) & 1)) out[pos >> 3] |= (uint8_t)(1 << (pos & 7));
        }
        ++i;
    }
    return out;
}

inline uint32_t be32(const std::vector<uint8_t>& b, size_t at)
{
    return at + 4 > b.size() ? 0 : ((uint32_t)b[at] << 24) | ((uint32_t)b[at + 1] << 16) | ((uint32_t)b[at + 2] << 8) | b[at + 3];
}

// What to give the plugin: a chunk (bank or program) or plain parameter values.
struct State
{
    enum Kind { None, BankChunk, ProgramChunk, Values } kind = None;
    std::vector<uint8_t> chunk;
    std::vector<float> values;
};

inline State read(const std::string& path)
{
    State st;
    std::string text;
    if (!lanes::readFile(path, text)) return st;
    std::string enc;
    std::vector<uint8_t> b;
    if (between(text, "<state64>", "</state64>", enc)) b = base64(enc);
    else if (between(text, "<state>", "</state>", enc)) b = juceBase64(enc);
    if (b.size() < 60 || std::memcmp(b.data(), "CcnK", 4) != 0) return st;
    const std::string magic(reinterpret_cast<const char*>(b.data() + 8), 4);
    if (magic == "FBCh" && b.size() >= 160)
    {
        const uint32_t n = be32(b, 156);
        if (160 + (size_t)n <= b.size()) { st.kind = State::BankChunk; st.chunk.assign(b.begin() + 160, b.begin() + 160 + n); }
    }
    else if (magic == "FPCh")
    {
        const uint32_t n = be32(b, 56);
        if (60 + (size_t)n <= b.size()) { st.kind = State::ProgramChunk; st.chunk.assign(b.begin() + 60, b.begin() + 60 + n); }
    }
    else if (magic == "FxCk")
    {
        const uint32_t n = be32(b, 24);
        if (n < 100000 && 56 + (size_t)n * 4 <= b.size())
        {
            st.kind = State::Values;
            for (uint32_t i = 0; i < n; ++i) { const uint32_t u = be32(b, 56 + i * 4); float f; std::memcpy(&f, &u, 4); st.values.push_back(f); }
        }
    }
    return st;
}

} // namespace xpl
