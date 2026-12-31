#include "util.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>

std::wstring W(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}
std::string U8(std::wstring_view s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string r(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), n, nullptr, nullptr);
    return r;
}
std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r) if (c >= 'A' && c <= 'Z') c += 32;
    return r;
}
bool has(std::string_view s, std::string_view what) { return s.find(what) != std::string_view::npos; }
bool startsWith(std::string_view s, std::string_view w) { return s.size() >= w.size() && s.substr(0, w.size()) == w; }
bool endsWith(std::string_view s, std::string_view w) { return s.size() >= w.size() && s.substr(s.size() - w.size()) == w; }
std::string trim(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= 32) a++;
    while (b > a && (unsigned char)s[b - 1] <= 32) b--;
    return std::string(s.substr(a, b - a));
}
std::string fileName(std::string_view p) {
    while (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.remove_suffix(1);
    size_t i = p.find_last_of("/\\");
    return std::string(i == std::string_view::npos ? p : p.substr(i + 1));
}
std::string parentDir(std::string_view p) {
    size_t i = p.find_last_of("/\\");
    return i == std::string_view::npos ? std::string() : std::string(p.substr(0, i));
}
std::string extOf(std::string_view p) {
    size_t i = p.find_last_of("./\\");
    if (i == std::string_view::npos || p[i] != '.') return {};
    return lower(p.substr(i + 1));
}
std::string cutUtf8(std::string_view s, size_t m) {
    if (s.size() <= m) return std::string(s);
    while (m > 0 && ((unsigned char)s[m] & 0xC0) == 0x80) m--;
    return std::string(s.substr(0, m));
}
std::string oneLine(std::string_view s, size_t m) {
    std::string r;
    bool sp = false;
    for (char c : s) {
        if ((unsigned char)c <= 32) { sp = !r.empty(); continue; }
        if (sp) { r += ' '; sp = false; }
        r += c;
        if (r.size() > m + 4) break;
    }
    if (r.size() > m) r = cutUtf8(r, m) + "\xE2\x80\xA6";
    return r;
}

i64 fileTimeMs(const FILETIME& ft) {
    u64 v = ((u64)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return (i64)(v / 10000) - 11644473600000LL;
}
static FILETIME toFileTime(i64 ms) {
    u64 v = (u64)(ms + 11644473600000LL) * 10000;
    return FILETIME{(DWORD)v, (DWORD)(v >> 32)};
}
i64 nowMs() { FILETIME f; GetSystemTimeAsFileTime(&f); return fileTimeMs(f); }
i64 parseIso(std::string_view s) {
    if (s.size() < 19 || s[4] != '-' || s[10] != 'T') return 0;
    auto d = [&](int i, int n) { int v = 0; while (n--) v = v * 10 + (s[i++] - '0'); return v; };
    SYSTEMTIME st{};
    st.wYear = (WORD)d(0, 4); st.wMonth = (WORD)d(5, 2); st.wDay = (WORD)d(8, 2);
    st.wHour = (WORD)d(11, 2); st.wMinute = (WORD)d(14, 2); st.wSecond = (WORD)d(17, 2);
    if (s.size() >= 23 && s[19] == '.') st.wMilliseconds = (WORD)d(20, 3);
    FILETIME f;
    if (!SystemTimeToFileTime(&st, &f)) return 0;
    return fileTimeMs(f);
}
i64 midnightMs() {
    SYSTEMTIME l;
    GetLocalTime(&l);
    l.wHour = l.wMinute = l.wSecond = l.wMilliseconds = 0;
    SYSTEMTIME u;
    FILETIME f;
    if (!TzSpecificLocalTimeToSystemTime(nullptr, &l, &u) || !SystemTimeToFileTime(&u, &f)) return nowMs() - 86400000;
    return fileTimeMs(f);
}
std::string clockText(i64 ms) {
    if (ms <= 0) return {};
    FILETIME f = toFileTime(ms);
    SYSTEMTIME u, l;
    FileTimeToSystemTime(&f, &u);
    SystemTimeToTzSpecificLocalTime(nullptr, &u, &l);
    char b[16];
    snprintf(b, sizeof b, "%d:%02d", l.wHour, l.wMinute);
    return b;
}

Stat statFile(const std::string& p) {
    Stat r;
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (p.empty() || !GetFileAttributesExW(W(p).c_str(), GetFileExInfoStandard, &d)) return r;
    r.ok = true;
    r.dir = d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
    r.size = ((u64)d.nFileSizeHigh << 32) | d.nFileSizeLow;
    r.mtime = fileTimeMs(d.ftLastWriteTime);
    return r;
}
HANDLE openShared(const std::string& p) {
    return CreateFileW(W(p).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
}
bool readRange(const std::string& p, u64 off, u64 len, std::string& out) {
    out.clear();
    HANDLE h = openShared(p);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)off;
    bool ok = SetFilePointerEx(h, li, nullptr, FILE_BEGIN);
    if (ok) {
        out.resize((size_t)len);
        size_t got = 0;
        while (got < len) {
            DWORD n = 0;
            if (!ReadFile(h, out.data() + got, (DWORD)std::min<u64>(len - got, 1 << 20), &n, nullptr) || !n) break;
            got += n;
        }
        out.resize(got);
    }
    CloseHandle(h);
    return ok;
}
bool readWhole(const std::string& p, u64 maxLen, std::string& out) {
    Stat s = statFile(p);
    if (!s.ok || s.dir || s.size > maxLen) { out.clear(); return false; }
    return readRange(p, 0, s.size, out);
}

// ---------------------------------------------------------------- secrets

static bool idc(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; }
static const char* HIDDEN = "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2 hidden \xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2";

// Is the word at i the start of a key that is known by its looks?
static size_t knownKey(std::string_view s, size_t i) {
    static const struct { const char* p; size_t minLen; } K[] = {
        {"sk-", 20}, {"ghp_", 20}, {"gho_", 20}, {"ghs_", 20}, {"ghu_", 20}, {"github_pat_", 20}, {"glpat-", 16},
        {"xoxb-", 16}, {"xoxp-", 16}, {"xoxa-", 16}, {"xapp-", 16}, {"AKIA", 20}, {"ASIA", 20}, {"AIza", 30},
        {"eyJ", 40}, {"npm_", 24}, {"rpa_", 24}, {"hf_", 24}, {"pk_live_", 16}, {"sk_live_", 16}, {"rk_live_", 16},
        {"whsec_", 16}, {"shpat_", 16}, {"shpss_", 16}, {"SG.", 40}, {"ya29.", 24}, {"1//", 40}, {"_|WARNING:", 20}};
    for (auto& k : K) {
        if (!startsWith(s.substr(i), k.p)) continue;
        size_t e = i + strlen(k.p);
        while (e < s.size() && (idc(s[e]) || s[e] == '.' || s[e] == '|' || s[e] == '/' || s[e] == '+' || s[e] == ':')) e++;
        if (e - i >= k.minLen) return e;
    }
    return 0;
}
static bool secretName(std::string_view word) {
    std::string w;
    for (char c : word) if (c != '_' && c != '-') w += (c >= 'A' && c <= 'Z') ? c + 32 : c;
    static const char* N[] = {"password", "passwd", "passphrase", "secret", "apikey", "accesskey", "privatekey", "token",
                              "authkey", "credential", "clientsecret", "sessionkey", "cookie", "storepass", "keypass", "pwd"};
    for (auto n : N) if (endsWith(w, n) || (w.size() < 40 && endsWith(w, std::string(n) + "s"))) return !endsWith(w, "tokens") && w != "pwd";
    return false;
}
std::string hideSecrets(std::string_view s) {
    std::string r;
    r.reserve(s.size());
    size_t i = 0;
    bool pem = false;
    while (i < s.size()) {
        char c = s[i];
        if (c == '-' && startsWith(s.substr(i), "-----BEGIN") && has(s.substr(i, 60), "PRIVATE KEY")) {
            size_t e = s.find("-----END", i);
            r += HIDDEN;
            pem = true;
            if (e == std::string_view::npos) return r;
            size_t nl = s.find('\n', e);
            i = nl == std::string_view::npos ? s.size() : nl;
            continue;
        }
        bool wordStart = idc(c) && (i == 0 || !idc(s[i - 1]));
        if (!wordStart && !(c == '_' && i + 1 < s.size() && s[i + 1] == '|')) {
            // user:password@host in a web address
            if (c == ':' && startsWith(s.substr(i), "://")) {
                size_t e = i + 3, colon = 0;
                while (e < s.size() && (unsigned char)s[e] > 32 && s[e] != '/' && s[e] != '@' && s[e] != '"' && s[e] != '\'') {
                    if (s[e] == ':' && !colon) colon = e;
                    e++;
                }
                if (e < s.size() && s[e] == '@' && colon) {
                    r.append(s.substr(i, colon + 1 - i));
                    r += HIDDEN;
                    i = e;
                    continue;
                }
            }
            r += c;
            i++;
            continue;
        }
        if (size_t e = knownKey(s, i)) { r += HIDDEN; i = e; continue; }
        size_t e = i;
        while (e < s.size() && idc(s[e])) e++;
        std::string_view word = s.substr(i, e - i);
        // very long unbroken data (picture bytes, keys): nobody can read it
        if (word.size() >= 60) {
            size_t f = e;
            while (f < s.size() && (idc(s[f]) || s[f] == '+' || s[f] == '/' || s[f] == '=')) f++;
            bool up = false, lo = false, di = false;
            for (size_t k = i; k < f; k++) { up |= s[k] >= 'A' && s[k] <= 'Z'; lo |= s[k] >= 'a' && s[k] <= 'z'; di |= s[k] >= '0' && s[k] <= '9'; }
            if (up && lo && di) { r += "[long data]"; i = f; continue; }
        }
        r.append(word);
        i = e;
        std::string lw = lower(word);
        if (lw == "bearer" || lw == "basic") {
            size_t k = i;
            while (k < s.size() && s[k] == ' ') k++;
            size_t f = k;
            while (f < s.size() && (idc(s[f]) || s[f] == '.' || s[f] == '+' || s[f] == '/' || s[f] == '=')) f++;
            if (k > i && f - k >= 16) { r.append(s.substr(i, k - i)); r += HIDDEN; i = f; }
            continue;
        }
        if (!secretName(word)) continue;
        // name = value, name: value, "name": "value", --name value
        bool flag = startsWith(word, "--");
        size_t k = i;
        while (k < s.size() && (s[k] == '"' || s[k] == '\'' || s[k] == '\\')) k++;
        while (k < s.size() && (s[k] == ' ' || s[k] == '\t')) k++;
        bool sep = false;
        while (k < s.size() && (s[k] == '=' || s[k] == ':')) { sep = true; k++; }
        if (!sep && !(flag && k > i)) continue;
        if (k < s.size() && s[k] == '=') continue;
        while (k < s.size() && (s[k] == ' ' || s[k] == '\t')) k++;
        size_t v = k;
        while (v < s.size() && s[v] == '\\') v++;
        if (v < s.size() && (s[v] == '"' || s[v] == '\'')) {
            char q = s[v];
            size_t f = v + 1;
            while (f < s.size() && s[f] != q && s[f] != '\n' && s[f] != '\\') f++;
            if (f - v - 1 >= 4 && s[v + 1] != '$' && s[v + 1] != '{') { r.append(s.substr(i, v + 1 - i)); r += HIDDEN; i = f; }
            continue;
        }
        size_t f = v;
        bool digit = false, call = false;
        while (f < s.size() && (unsigned char)s[f] > 32 && !strchr("\"',;)}&|<>", s[f])) {
            digit |= s[f] >= '0' && s[f] <= '9';
            call |= s[f] == '(' || s[f] == '[' || s[f] == '$' || s[f] == '{';
            f++;
        }
        bool strong = has(lw, "pass");
        if (!call && f - v >= 6 && (digit || strong || f - v >= 20)) { r.append(s.substr(i, v - i)); r += HIDDEN; i = f; }
    }
    (void)pem;
    return r;
}

// ------------------------------------------------------------------- JSON

static const J nullJ;
const J& J::operator[](const char* key) const {
    if (t == Obj) for (auto& p : o) if (p.first == key) return p.second;
    return nullJ;
}
const J& J::at(size_t i) const { return i < a.size() ? a[i] : nullJ; }

namespace {
struct P {
    const char *p, *e;
    bool keep;
    int depth = 0;
    void ws() { while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; }
    static void utf8(std::string& s, unsigned c) {
        if (c < 0x80) s += (char)c;
        else if (c < 0x800) { s += (char)(0xC0 | c >> 6); s += (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { s += (char)(0xE0 | c >> 12); s += (char)(0x80 | ((c >> 6) & 63)); s += (char)(0x80 | (c & 63)); }
        else { s += (char)(0xF0 | c >> 18); s += (char)(0x80 | ((c >> 12) & 63)); s += (char)(0x80 | ((c >> 6) & 63)); s += (char)(0x80 | (c & 63)); }
    }
    bool hex(unsigned& v) {
        if (e - p < 4) return false;
        v = 0;
        for (int i = 0; i < 4; i++) {
            char c = *p++;
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return false;
        }
        return true;
    }
    bool skipString() {
        p++;
        while (p < e) {
            const char* q = (const char*)memchr(p, '"', e - p);
            if (!q) return false;
            const char* b = q;
            while (b > p && b[-1] == '\\') b--;
            p = q + 1;
            if (((q - b) & 1) == 0) return true;
        }
        return false;
    }
    bool string(std::string& s) {
        p++;
        while (p < e) {
            const char* q = p;
            while (q < e && *q != '"' && *q != '\\') q++;
            s.append(p, q - p);
            if (q >= e) return false;
            p = q + 1;
            if (*q == '"') return true;
            if (p >= e) return false;
            char c = *p++;
            switch (c) {
            case 'n': s += '\n'; break;
            case 't': s += '\t'; break;
            case 'r': s += '\r'; break;
            case 'b': case 'f': break;
            case 'u': {
                unsigned v, w;
                if (!hex(v)) return false;
                if (v >= 0xD800 && v < 0xDC00 && e - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    p += 2;
                    if (!hex(w)) return false;
                    v = 0x10000 + ((v - 0xD800) << 10) + (w - 0xDC00);
                }
                utf8(s, v);
                break;
            }
            default: s += c;
            }
        }
        return false;
    }
    bool value(J& j) {
        ws();
        if (p >= e || depth > 200) return false;
        if (*p == '{') {
            j.t = J::Obj;
            p++; depth++;
            ws();
            if (p < e && *p == '}') { p++; depth--; return true; }
            while (p < e) {
                ws();
                if (p >= e || *p != '"') return false;
                j.o.emplace_back();
                auto& kv = j.o.back();
                if (!string(kv.first)) return false;
                ws();
                if (p >= e || *p != ':') return false;
                p++;
                ws();
                if (!keep && p < e && *p == '"' &&
                    (kv.first == "data" || kv.first == "base64" || kv.first == "signature" || kv.first == "originalFile" || kv.first == "encrypted_content")) {
                    if (!skipString()) return false;
                    kv.second.t = J::Str;
                } else if (!value(kv.second)) return false;
                ws();
                if (p < e && *p == ',') { p++; continue; }
                if (p < e && *p == '}') { p++; depth--; return true; }
                return false;
            }
            return false;
        }
        if (*p == '[') {
            j.t = J::Arr;
            p++; depth++;
            ws();
            if (p < e && *p == ']') { p++; depth--; return true; }
            while (p < e) {
                j.a.emplace_back();
                if (!value(j.a.back())) return false;
                ws();
                if (p < e && *p == ',') { p++; continue; }
                if (p < e && *p == ']') { p++; depth--; return true; }
                return false;
            }
            return false;
        }
        if (*p == '"') { j.t = J::Str; return string(j.s); }
        if (e - p >= 4 && !memcmp(p, "true", 4)) { p += 4; j.t = J::Bool; j.n = 1; return true; }
        if (e - p >= 5 && !memcmp(p, "false", 5)) { p += 5; j.t = J::Bool; return true; }
        if (e - p >= 4 && !memcmp(p, "null", 4)) { p += 4; return true; }
        char b[48];
        int n = 0;
        while (p < e && n < 47 && ((*p >= '0' && *p <= '9') || *p == '-' || *p == '+' || *p == '.' || *p == 'e' || *p == 'E')) b[n++] = *p++;
        if (!n) return false;
        b[n] = 0;
        j.t = J::Num;
        j.n = strtod(b, nullptr);
        return true;
    }
};
}
bool parseJson(std::string_view text, J& out, bool keepBlobs) {
    out = J();
    P p{text.data(), text.data() + text.size(), keepBlobs};
    return p.value(out);
}
