// mini_json.h - a small JSON reader/writer for MPC skin files (TUI.json, Q-Links.json).
//
// MPC skins are not quite ordinary JSON: key order matters to the MPC's parser and some objects carry the same key
// twice (the overlay widgets' two "version" keys, docs/ui-reference.md 1.8). So objects here are ordered lists of
// key/value pairs that keep duplicates, and numbers keep their original text. Not for the audio thread.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace lanes {
namespace json {

struct Value
{
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    std::string text;                                   // String: decoded UTF-8; Number: the literal as written
    std::vector<Value> items;                           // Array
    std::vector<std::pair<std::string, Value>> members; // Object, in file order, duplicates kept

    static Value str(const std::string& s) { Value v; v.type = String; v.text = s; return v; }
    static Value num(long long n) { Value v; v.type = Number; v.text = std::to_string(n); return v; }
    static Value boolean(bool x) { Value v; v.type = Bool; v.b = x; return v; }
    static Value arr() { Value v; v.type = Array; return v; }
    static Value obj() { Value v; v.type = Object; return v; }

    bool isObject() const { return type == Object; }
    bool isArray() const { return type == Array; }
    bool isString() const { return type == String; }

    // first member with this key, or nullptr
    Value* get(const std::string& k) { for (auto& m : members) if (m.first == k) return &m.second; return nullptr; }
    const Value* get(const std::string& k) const { for (auto& m : members) if (m.first == k) return &m.second; return nullptr; }
    Value& add(const std::string& k, Value v) { members.emplace_back(k, std::move(v)); return members.back().second; }
    Value& push(Value v) { items.push_back(std::move(v)); return items.back(); }
    long long asInt(long long dflt = 0) const
    {
        if (type != Number) return dflt;
        char* end = nullptr;
        const long long n = std::strtoll(text.c_str(), &end, 10);
        return end && end != text.c_str() ? n : dflt;
    }
    std::string asString(const std::string& dflt = std::string()) const { return type == String ? text : dflt; }
};

class Parser
{
public:
    explicit Parser(const std::string& s) : s_(s) {}
    bool parse(Value& out)
    {
        skipWs();
        if (s_.compare(0, 3, "\xEF\xBB\xBF") == 0) { p_ = 3; skipWs(); }   // UTF-8 byte order mark
        if (!value(out, 0)) return false;
        skipWs();
        return p_ == s_.size();
    }
    std::string error() const { return "JSON error near byte " + std::to_string(p_); }

private:
    const std::string& s_;
    size_t p_ = 0;

    void skipWs() { while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\t' || s_[p_] == '\r' || s_[p_] == '\n')) ++p_; }
    bool lit(const char* w)
    {
        size_t n = std::strlen(w);
        if (s_.compare(p_, n, w) != 0) return false;
        p_ += n; return true;
    }
    static void putUtf8(std::string& o, unsigned cp)
    {
        if (cp < 0x80) o.push_back((char)cp);
        else if (cp < 0x800) { o.push_back((char)(0xC0 | (cp >> 6))); o.push_back((char)(0x80 | (cp & 0x3F))); }
        else if (cp < 0x10000) { o.push_back((char)(0xE0 | (cp >> 12))); o.push_back((char)(0x80 | ((cp >> 6) & 0x3F))); o.push_back((char)(0x80 | (cp & 0x3F))); }
        else { o.push_back((char)(0xF0 | (cp >> 18))); o.push_back((char)(0x80 | ((cp >> 12) & 0x3F))); o.push_back((char)(0x80 | ((cp >> 6) & 0x3F))); o.push_back((char)(0x80 | (cp & 0x3F))); }
    }
    bool hex4(unsigned& cp)
    {
        if (p_ + 4 > s_.size()) return false;
        cp = 0;
        for (int i = 0; i < 4; ++i)
        {
            const char c = s_[p_++];
            cp <<= 4;
            if (c >= '0' && c <= '9') cp |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') cp |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') cp |= (unsigned)(c - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool string(std::string& o)
    {
        if (p_ >= s_.size() || s_[p_] != '"') return false;
        ++p_;
        while (p_ < s_.size())
        {
            const char c = s_[p_++];
            if (c == '"') return true;
            if (c != '\\') { o.push_back(c); continue; }
            if (p_ >= s_.size()) return false;
            const char e = s_[p_++];
            switch (e)
            {
                case '"': o.push_back('"'); break;
                case '\\': o.push_back('\\'); break;
                case '/': o.push_back('/'); break;
                case 'b': o.push_back('\b'); break;
                case 'f': o.push_back('\f'); break;
                case 'n': o.push_back('\n'); break;
                case 'r': o.push_back('\r'); break;
                case 't': o.push_back('\t'); break;
                case 'u':
                {
                    unsigned cp;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp < 0xDC00 && p_ + 6 <= s_.size() && s_[p_] == '\\' && s_[p_ + 1] == 'u')
                    {
                        p_ += 2;
                        unsigned lo;
                        if (!hex4(lo)) return false;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    putUtf8(o, cp);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }
    bool value(Value& v, int depth)
    {
        if (depth > 200) return false;
        skipWs();
        if (p_ >= s_.size()) return false;
        const char c = s_[p_];
        if (c == '{')
        {
            v.type = Value::Object; ++p_; skipWs();
            if (p_ < s_.size() && s_[p_] == '}') { ++p_; return true; }
            for (;;)
            {
                skipWs();
                std::string k;
                if (!string(k)) return false;
                skipWs();
                if (p_ >= s_.size() || s_[p_] != ':') return false;
                ++p_;
                Value child;
                if (!value(child, depth + 1)) return false;
                v.members.emplace_back(std::move(k), std::move(child));
                skipWs();
                if (p_ < s_.size() && s_[p_] == ',') { ++p_; continue; }
                if (p_ < s_.size() && s_[p_] == '}') { ++p_; return true; }
                return false;
            }
        }
        if (c == '[')
        {
            v.type = Value::Array; ++p_; skipWs();
            if (p_ < s_.size() && s_[p_] == ']') { ++p_; return true; }
            for (;;)
            {
                Value child;
                if (!value(child, depth + 1)) return false;
                v.items.push_back(std::move(child));
                skipWs();
                if (p_ < s_.size() && s_[p_] == ',') { ++p_; continue; }
                if (p_ < s_.size() && s_[p_] == ']') { ++p_; return true; }
                return false;
            }
        }
        if (c == '"') { v.type = Value::String; return string(v.text); }
        if (lit("true")) { v.type = Value::Bool; v.b = true; return true; }
        if (lit("false")) { v.type = Value::Bool; v.b = false; return true; }
        if (lit("null")) { v.type = Value::Null; return true; }
        const size_t start = p_;
        while (p_ < s_.size() && (std::strchr("+-0123456789.eE", s_[p_]) != nullptr)) ++p_;
        if (p_ == start) return false;
        v.type = Value::Number; v.text = s_.substr(start, p_ - start);
        return true;
    }
};

inline bool parse(const std::string& text, Value& out, std::string* err = nullptr)
{
    Parser p(text);
    if (p.parse(out)) return true;
    if (err) *err = p.error();
    return false;
}

inline void writeString(std::string& o, const std::string& s)
{
    o.push_back('"');
    for (unsigned char c : s)
    {
        switch (c)
        {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
                else o.push_back((char)c);
        }
    }
    o.push_back('"');
}

inline void write(std::string& o, const Value& v)
{
    switch (v.type)
    {
        case Value::Null: o += "null"; break;
        case Value::Bool: o += v.b ? "true" : "false"; break;
        case Value::Number: o += v.text; break;
        case Value::String: writeString(o, v.text); break;
        case Value::Array:
            o.push_back('[');
            for (size_t i = 0; i < v.items.size(); ++i) { if (i) o.push_back(','); write(o, v.items[i]); }
            o.push_back(']');
            break;
        case Value::Object:
            o.push_back('{');
            for (size_t i = 0; i < v.members.size(); ++i)
            {
                if (i) o.push_back(',');
                writeString(o, v.members[i].first);
                o.push_back(':');
                write(o, v.members[i].second);
            }
            o.push_back('}');
            break;
    }
}

inline std::string write(const Value& v) { std::string o; write(o, v); return o; }

}  // namespace json
}  // namespace lanes
