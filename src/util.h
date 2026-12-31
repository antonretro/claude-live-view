// Small helpers: text, time, reading files without getting in anyone's way,
// hiding secrets, and a small JSON reader.
#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

typedef int64_t i64;
typedef uint64_t u64;

std::wstring W(std::string_view s);
std::string U8(std::wstring_view s);
std::string lower(std::string_view s);
bool has(std::string_view s, std::string_view what);
bool startsWith(std::string_view s, std::string_view what);
bool endsWith(std::string_view s, std::string_view what);
std::string trim(std::string_view s);
std::string fileName(std::string_view path);   // last part of a path
std::string parentDir(std::string_view path);
std::string extOf(std::string_view path);      // lower case, without the dot
std::string oneLine(std::string_view s, size_t maxChars);
std::string cutUtf8(std::string_view s, size_t maxBytes);

// Time is always milliseconds since 1970 in UTC.
i64 nowMs();
i64 parseIso(std::string_view s);
i64 midnightMs();                 // the start of today, local time
std::string clockText(i64 ms);    // "13:04"
i64 fileTimeMs(const FILETIME& ft);

struct Stat { bool ok = false; bool dir = false; u64 size = 0; i64 mtime = 0; };
Stat statFile(const std::string& path);

// Opens for reading only and lets every other program read, write, rename and
// delete the file meanwhile.
HANDLE openShared(const std::string& path);
bool readRange(const std::string& path, u64 off, u64 len, std::string& out);
bool readWhole(const std::string& path, u64 maxLen, std::string& out);

// Replaces passwords, keys and tokens by dots.
std::string hideSecrets(std::string_view s);

struct J {
    enum T : char { Null, Bool, Num, Str, Arr, Obj } t = Null;
    double n = 0;
    std::string s;
    std::vector<J> a;
    std::vector<std::pair<std::string, J>> o;

    const J& operator[](const char* key) const;
    const J& at(size_t i) const;
    bool is(T k) const { return t == k; }
    explicit operator bool() const { return t != Null; }
    const std::string& str() const { return s; }
    double num(double d = 0) const { return t == Num ? n : d; }
    bool yes() const { return t == Bool && n != 0; }
    size_t size() const { return t == Obj ? o.size() : a.size(); }
};
// keepBlobs = false leaves out picture data and signatures, which are large
// and never shown.
bool parseJson(std::string_view text, J& out, bool keepBlobs = false);
