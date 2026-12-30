#pragma once
#include <string>
#include <vector>
#include <map>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <algorithm>

// Minimal UTF-8 JSON parser/serializer for the native overlay engine.
struct J {
    enum Type { Null, Bool, Num, Str, Arr, Obj };
    Type t = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<J> a;
    std::map<std::string, J> o;

    J() = default;
    J(bool v) : t(Bool), b(v) {}
    J(double v) : t(Num), n(v) {}
    J(int v) : t(Num), n(v) {}
    J(int64_t v) : t(Num), n((double)v) {}
    J(const char* v) : t(Str), s(v ? v : "") {}
    J(const std::string& v) : t(Str), s(v) {}

    bool isNull() const { return t == Null; }
    bool isNum() const { return t == Num; }
    bool isStr() const { return t == Str; }
    bool isArr() const { return t == Arr; }
    bool isObj() const { return t == Obj; }
    bool truthy() const {
        if (t == Bool) return b;
        if (t == Num) return n != 0;
        if (t == Str) return !s.empty() && s != "false" && s != "0";
        return false;
    }
    bool truthy(const std::string& k) const { return at(k).truthy(); }
    double num(double def = 0) const { return t == Num ? n : def; }
    int inum(int def = 0) const { return t == Num ? (int)std::llround(n) : def; }
    std::string str(const std::string& def = "") const { return t == Str ? s : def; }
    const J* get(const std::string& k) const {
        if (t != Obj) return nullptr;
        auto it = o.find(k);
        return it == o.end() ? nullptr : &it->second;
    }
    const J& at(const std::string& k) const {
        static const J empty;
        const J* p = get(k);
        return p ? *p : empty;
    }
    double dnum(const std::string& k, double def = 0) const { return at(k).num(def); }
    int inum(const std::string& k, int def = 0) const { return at(k).inum(def); }
    std::string dstr(const std::string& k, const std::string& def = "") const { return at(k).str(def); }
    const J& operator[](size_t i) const { static const J empty; return i < a.size() ? a[i] : empty; }
    J& operator[](const std::string& k) { t = Obj; return o[k]; }

    static J parse(const std::string& text) {
        size_t p = 0;
        J v = parseVal(text, p);
        return v;
    }
    std::string dump() const {
        std::string out;
        dumpTo(out);
        return out;
    }

private:
    static void skipWS(const std::string& s, size_t& p) {
        while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\n' || s[p] == '\r')) ++p;
    }
    static J parseVal(const std::string& s, size_t& p) {
        skipWS(s, p);
        if (p >= s.size()) return J();
        char c = s[p];
        if (c == '{') return parseObj(s, p);
        if (c == '[') return parseArr(s, p);
        if (c == '"') return J(parseStr(s, p));
        if (c == 't' && s.compare(p, 4, "true") == 0) { p += 4; return J(true); }
        if (c == 'f' && s.compare(p, 5, "false") == 0) { p += 5; return J(false); }
        if (c == 'n' && s.compare(p, 4, "null") == 0) { p += 4; return J(); }
        // number
        size_t st = p;
        if (s[p] == '-') ++p;
        while (p < s.size() && ((s[p] >= '0' && s[p] <= '9') || s[p] == '.' || s[p] == 'e' || s[p] == 'E' || s[p] == '+' || s[p] == '-')) ++p;
        if (p == st) { ++p; return J(); }
        try { return J(std::stod(s.substr(st, p - st))); } catch (...) { return J(); }
    }
    static std::string parseStr(const std::string& s, size_t& p) {
        ++p; // skip "
        std::string out;
        while (p < s.size()) {
            char c = s[p++];
            if (c == '"') break;
            if (c == '\\' && p < s.size()) {
                char e = s[p++];
                switch (e) {
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'u': {
                        if (p + 4 <= s.size()) {
                            unsigned cp = 0;
                            for (int i = 0; i < 4; ++i) {
                                char h = s[p++];
                                cp <<= 4;
                                if (h >= '0' && h <= '9') cp |= (h - '0');
                                else if (h >= 'a' && h <= 'f') cp |= (h - 'a' + 10);
                                else if (h >= 'A' && h <= 'F') cp |= (h - 'A' + 10);
                            }
                            if (cp < 0x80) out += (char)cp;
                            else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
                            else { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
                        }
                        break;
                    }
                    default: out += e; break;
                }
            } else out += c;
        }
        return out;
    }
    static J parseArr(const std::string& s, size_t& p) {
        ++p; J v; v.t = Arr;
        skipWS(s, p);
        if (p < s.size() && s[p] == ']') { ++p; return v; }
        while (p < s.size()) {
            v.a.push_back(parseVal(s, p));
            skipWS(s, p);
            if (p < s.size() && s[p] == ',') { ++p; continue; }
            if (p < s.size() && s[p] == ']') { ++p; break; }
            break;
        }
        return v;
    }
    static J parseObj(const std::string& s, size_t& p) {
        ++p; J v; v.t = Obj;
        skipWS(s, p);
        if (p < s.size() && s[p] == '}') { ++p; return v; }
        while (p < s.size()) {
            skipWS(s, p);
            if (p >= s.size() || s[p] != '"') break;
            std::string k = parseStr(s, p);
            skipWS(s, p);
            if (p < s.size() && s[p] == ':') ++p;
            v.o[k] = parseVal(s, p);
            skipWS(s, p);
            if (p < s.size() && s[p] == ',') { ++p; continue; }
            if (p < s.size() && s[p] == '}') { ++p; break; }
            break;
        }
        return v;
    }
    static void appendEsc(std::string& out, const std::string& s) {
        out += '"';
        for (unsigned char c : s) {
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) { char buf[8]; std::snprintf(buf, sizeof(buf), "\\u%04x", c); out += buf; }
                    else out += (char)c;
            }
        }
        out += '"';
    }
    void dumpTo(std::string& out) const {
        switch (t) {
            case Null: out += "null"; break;
            case Bool: out += b ? "true" : "false"; break;
            case Num: {
                char buf[40];
                if (std::floor(n) == n && std::fabs(n) < 1e15) std::snprintf(buf, sizeof(buf), "%lld", (long long)n);
                else std::snprintf(buf, sizeof(buf), "%.6g", n);
                out += buf; break;
            }
            case Str: appendEsc(out, s); break;
            case Arr: {
                out += '[';
                for (size_t i = 0; i < a.size(); ++i) { if (i) out += ','; a[i].dumpTo(out); }
                out += ']'; break;
            }
            case Obj: {
                out += '{'; bool first = true;
                for (const auto& kv : o) {
                    if (!first) out += ','; first = false;
                    appendEsc(out, kv.first); out += ':'; kv.second.dumpTo(out);
                }
                out += '}'; break;
            }
        }
    }
};

inline std::string readAllText(const std::wstring& path) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return "";
    std::string out;
    char buf[16384];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

inline bool writeAllText(const std::wstring& path, const std::string& data) {
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) return false;
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
    return true;
}
