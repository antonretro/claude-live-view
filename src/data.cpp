#include "data.h"
#include <algorithm>
#include <cstring>

static const char* DOTS = "\xE2\x80\xA6";
typedef std::lock_guard<std::mutex> Lock;

// ------------------------------------------------------------- small rules

static bool inList(const std::string& v, const char* list) {   // list like " a b c "
    return !v.empty() && has(list, " " + v + " ");
}
bool isCodeExt(const std::string& e) {
    return inList(e, " c cc cpp cxx h hh hpp inc inl cs py js mjs cjs ts tsx jsx rs lua luau gml glsl vert frag hlsl shader html htm css scss md "
                     "java kt kts gd go rb php swift m mm asm s bat cmd ps1 sh toml ini cfg yaml yml cmake json txt xml svg gradle vue sql ");
}
static bool isRealCode(const std::string& e) { return isCodeExt(e) && !inList(e, " json txt xml svg ini cfg md "); }
MadeKind kindOf(const std::string& e, bool& made) {
    made = true;
    if (inList(e, " png jpg jpeg webp gif bmp tga tif tiff ")) return MPic;
    if (inList(e, " glb gltf obj bbmodel stl blend fbx ply dae vox rbxm rbxmx ")) return MModel;
    if (inList(e, " mp4 webm mov avi mkv m4v ")) return MClip;
    if (inList(e, " wav ogg mp3 mid midi flac m4a opus ")) return MSound;
    made = false;
    return MOther;
}
static std::string keyOf(const std::string& p) {
    std::string k = lower(p);
    for (char& c : k) if (c == '/') c = '\\';
    return k;
}
std::string toWinPath(std::string p, const std::string& cd) {
    for (char& c : p) if (c == '/') c = '\\';
    if (startsWith(p, "~\\")) {
        char b[300];
        if (GetEnvironmentVariableA("USERPROFILE", b, 300)) p = std::string(b) + p.substr(1);
    }
    if (p.size() >= 2 && p[0] == '\\' && p[1] != '\\' && isalpha((unsigned char)p[1]) && (p.size() == 2 || p[2] == '\\'))
        p = std::string(1, (char)toupper(p[1])) + ":" + (p.size() == 2 ? "\\" : p.substr(2));
    bool abs = (p.size() > 2 && p[1] == ':') || startsWith(p, "\\\\");
    if (!abs) {
        if (cd.empty() || p.empty() || p[0] == '\\') return {};
        p = cd + "\\" + p;
    }
    // tidy . and .. and doubled strokes
    std::vector<std::string> parts;
    size_t i = 0;
    bool unc = startsWith(p, "\\\\");
    while (i <= p.size()) {
        size_t j = p.find('\\', i);
        if (j == std::string::npos) j = p.size();
        std::string q = p.substr(i, j - i);
        if (q == "..") { if (parts.size() > 1) parts.pop_back(); }
        else if (!q.empty() && q != ".") parts.push_back(q);
        i = j + 1;
    }
    std::string r = unc ? "\\\\" : "";
    for (size_t k = 0; k < parts.size(); k++) r += (k ? "\\" : "") + parts[k];
    if (r.size() == 2 && r[1] == ':') r += "\\";
    return r;
}

// Every file a piece of text names, by known ending.
static std::vector<std::string> pathsIn(const std::string& t, const std::string& cd, bool wantMade, bool wantCode, size_t maxN = 60) {
    std::vector<std::string> r;
    std::set<std::string> seen;
    auto pc = [](char c) { return isalnum((unsigned char)c) || strchr("_./\\:~+@%-", c) || (unsigned char)c >= 0x80; };
    for (size_t i = 1; i + 1 < t.size() && r.size() < maxN; i++) {
        if (t[i] != '.' || !isalnum((unsigned char)t[i + 1])) continue;
        size_t e = i + 1;
        while (e < t.size() && isalnum((unsigned char)t[e]) && e - i < 9) e++;
        if (e < t.size() && (isalnum((unsigned char)t[e]) || t[e] == '_' || t[e] == '(')) continue;
        std::string ext = lower(std::string_view(t).substr(i + 1, e - i - 1));
        bool m;
        kindOf(ext, m);
        if (!((m && wantMade) || (wantCode && isCodeExt(ext)))) continue;
        size_t b = i;
        while (b > 0 && pc(t[b - 1]) && i - b < 260) b--;
        // names with spaces live inside quotes
        if (e < t.size() && (t[e] == '"' || t[e] == '\'') && b > 0 && t[b - 1] == ' ') {
            size_t q = b;
            while (q > 0 && i - q < 260 && t[q - 1] != t[e] && t[q - 1] != '\n') q--;
            if (q > 0 && t[q - 1] == t[e]) b = q;
        }
        std::string raw = t.substr(b, e - b);
        if (raw.size() < 4 || has(raw, "://") || startsWith(raw, "//")) continue;
        size_t c = raw.rfind(':');
        if (c != std::string::npos && c > 1) raw = raw.substr(c + 1);
        std::string p = toWinPath(raw, cd);
        if (p.empty() || !seen.insert(keyOf(p)).second) continue;
        r.push_back(p);
    }
    return r;
}

// NAME=value lines of a command, filled in where $NAME is used.
static std::string fillVars(const std::string& c) {
    std::map<std::string, std::string> v;
    if (!has(c, "$")) return c;
    std::string r;
    r.reserve(c.size());
    bool start = true;
    for (size_t i = 0; i < c.size();) {
        if (start && (isalpha((unsigned char)c[i]) || c[i] == '_')) {
            size_t e = i;
            while (e < c.size() && (isalnum((unsigned char)c[e]) || c[e] == '_')) e++;
            if (e < c.size() && c[e] == '=') {
                size_t f = e + 1;
                std::string val;
                if (f < c.size() && (c[f] == '"' || c[f] == '\'')) {
                    size_t g = c.find(c[f], f + 1);
                    if (g != std::string::npos) val = c.substr(f + 1, g - f - 1);
                } else {
                    while (f < c.size() && !isspace((unsigned char)c[f]) && c[f] != ';' && c[f] != '&') val += c[f++];
                }
                if (!val.empty() && val.size() < 260 && val[0] != '$') v[c.substr(i, e - i)] = val;
            }
        }
        start = c[i] == '\n' || c[i] == ';' || (start && c[i] == ' ') || c[i] == '&';
        if (c[i] == '$' && i + 1 < c.size()) {
            bool br = c[i + 1] == '{';
            size_t e = i + 1 + br;
            while (e < c.size() && (isalnum((unsigned char)c[e]) || c[e] == '_')) e++;
            auto it = v.find(c.substr(i + 1 + br, e - i - 1 - br));
            if (it != v.end()) { r += it->second; i = e + (br && e < c.size() && c[e] == '}'); continue; }
        }
        r += c[i++];
    }
    return r;
}
static std::string cdIn(const std::string& c, const std::string& cwd) {
    std::string cd = cwd;
    for (size_t i = 0; i < c.size() && i < 3000; i++) {
        bool at = i == 0 || c[i - 1] == '\n' || c[i - 1] == ';' || c[i - 1] == '&' || c[i - 1] == '(' ||
                  (c[i - 1] == ' ' && i > 1 && (c[i - 2] == ';' || c[i - 2] == '&'));
        size_t n = 0;
        if (at && !c.compare(i, 3, "cd ")) n = 3;
        else if (at && !c.compare(i, 13, "Set-Location ")) n = 13;
        if (!n) continue;
        size_t b = i + n;
        while (b < c.size() && c[b] == ' ') b++;
        std::string p;
        if (b < c.size() && (c[b] == '"' || c[b] == '\'')) {
            size_t e = c.find(c[b], b + 1);
            if (e == std::string::npos) break;
            p = c.substr(b + 1, e - b - 1);
        } else while (b < c.size() && !isspace((unsigned char)c[b]) && !strchr(";&|)", c[b])) p += c[b++];
        std::string w = toWinPath(p, cd);
        if (!w.empty() && statFile(w).dir) { cd = w; break; }
    }
    return cd;
}

struct Heredoc { std::string path, body, runner; bool append = false; };
static std::vector<Heredoc> heredocs(const std::string& c) {
    std::vector<Heredoc> r;
    size_t i = 0;
    while ((i = c.find("<<", i)) != std::string::npos) {
        size_t k = i + 2;
        if (k < c.size() && c[k] == '<') { i = k + 1; continue; }
        if (k < c.size() && c[k] == '-') k++;
        while (k < c.size() && c[k] == ' ') k++;
        char q = k < c.size() && (c[k] == '\'' || c[k] == '"') ? c[k++] : 0;
        std::string w;
        while (k < c.size() && (isalnum((unsigned char)c[k]) || c[k] == '_')) w += c[k++];
        if (q) k++;
        size_t ls = c.rfind('\n', i);
        ls = ls == std::string::npos ? 0 : ls + 1;
        size_t le = c.find('\n', k);
        if (w.empty() || le == std::string::npos) { i = k; continue; }
        std::string head = c.substr(ls, i - ls) + " " + c.substr(std::min(k, le), le - std::min(k, le));
        size_t p = le + 1, end = std::string::npos;
        while (p < c.size()) {
            size_t n = c.find('\n', p);
            std::string ln = c.substr(p, (n == std::string::npos ? c.size() : n) - p);
            if (trim(ln) == w) { end = p; break; }
            if (n == std::string::npos) break;
            p = n + 1;
        }
        Heredoc h;
        h.body = c.substr(le + 1, (end == std::string::npos ? c.size() : end) - le - 1);
        // only the last command before << counts
        size_t cut = head.find_last_of(";&", i - ls);
        std::string cmd = trim(cut == std::string::npos ? head : head.substr(cut + 1));
        size_t g = cmd.find('>');
        while (g != std::string::npos && g > 0 && isdigit((unsigned char)cmd[g - 1])) g = cmd.find('>', g + 1);
        size_t tee = cmd.find("tee ");
        if (g == std::string::npos && tee != std::string::npos) g = tee + 3;
        if (g != std::string::npos && (startsWith(cmd, "cat") || tee != std::string::npos)) {
            g++;
            if (g < cmd.size() && cmd[g] == '>') { h.append = true; g++; }
            while (g < cmd.size() && cmd[g] == ' ') g++;
            if (!cmd.compare(g, 3, "-a ")) { h.append = true; g += 3; }
            if (g < cmd.size() && (cmd[g] == '"' || cmd[g] == '\'')) {
                size_t e = cmd.find(cmd[g], g + 1);
                if (e != std::string::npos) h.path = cmd.substr(g + 1, e - g - 1);
            } else while (g < cmd.size() && !isspace((unsigned char)cmd[g])) h.path += cmd[g++];
        } else {
            h.runner = cmd.substr(0, cmd.find(' '));
        }
        r.push_back(h);
        i = end == std::string::npos ? c.size() : end + w.size();
    }
    return r;
}

static std::vector<std::string> splitLines(const std::string& s) {
    std::vector<std::string> r;
    size_t i = 0;
    while (i < s.size()) {
        size_t j = s.find('\n', i);
        if (j == std::string::npos) j = s.size();
        size_t e = j;
        if (e > i && s[e - 1] == '\r') e--;
        r.emplace_back(s, i, e - i);
        i = j + 1;
    }
    return r;
}
static std::string shown(const std::string& l) {
    std::string t;
    for (char c : l) { if (c == '\t') t += "    "; else if ((unsigned char)c >= 32) t += c; if (t.size() > 400) break; }
    return hideSecrets(cutUtf8(t, 400));
}

std::vector<DiffLine> diffText(const std::string& sa, const std::string& sb, int& add, int& del, int ctx) {
    auto A = splitLines(sa), B = splitLines(sb);
    int n = (int)A.size(), m = (int)B.size(), pre = 0, suf = 0;
    while (pre < n && pre < m && A[pre] == B[pre]) pre++;
    while (suf < n - pre && suf < m - pre && A[n - 1 - suf] == B[m - 1 - suf]) suf++;
    int N = n - pre - suf, M = m - pre - suf;
    std::vector<char> ops;   // 'd' 'i' 'e' over the middle part
    const int MAXD = 1200;
    bool done = false;
    if (N && M) {
        int maxd = std::min(N + M, MAXD);
        std::vector<int> V(2 * maxd + 3, 0);
        std::vector<std::vector<int>> tr;
        int off = maxd + 1, D = -1;
        for (int d = 0; d <= maxd && D < 0; d++) {
            for (int k = -d; k <= d; k += 2) {
                int x = (k == -d || (k != d && V[off + k - 1] < V[off + k + 1])) ? V[off + k + 1] : V[off + k - 1] + 1;
                int y = x - k;
                while (x < N && y < M && A[pre + x] == B[pre + y]) { x++; y++; }
                V[off + k] = x;
                if (x >= N && y >= M) { D = d; break; }
            }
            tr.emplace_back(V.begin() + off - d - 1, V.begin() + off + d + 2);
        }
        if (D >= 0) {
            int x = N, y = M;
            for (int d = D; d > 0; d--) {
                auto& P = tr[d - 1];
                auto at = [&](int k) { int i = k + d; return i >= 0 && i < (int)P.size() ? P[i] : 0; };
                int k = x - y;
                int pk = (k == -d || (k != d && at(k - 1) < at(k + 1))) ? k + 1 : k - 1;
                int px = at(pk), py = px - pk;
                while (x > px && y > py && x > 0 && y > 0) { ops.push_back('e'); x--; y--; }
                if (pk == k + 1) { ops.push_back('i'); y--; } else { ops.push_back('d'); x--; }
            }
            while (x > 0 && y > 0) { ops.push_back('e'); x--; y--; }
            std::reverse(ops.begin(), ops.end());
            done = true;
        }
    }
    if (!done) { ops.assign(N, 'd'); ops.insert(ops.end(), M, 'i'); }
    add = del = 0;
    std::vector<DiffLine> full;
    int ai = std::max(0, pre - ctx), bi = std::max(0, pre - ctx);
    for (; bi < pre; ai++, bi++) full.push_back({' ', bi + 1, shown(B[bi])});
    for (char o : ops) {
        if (o == 'e') { full.push_back({' ', bi + 1, B[bi]}); ai++; bi++; }
        else if (o == 'd') { full.push_back({'-', ai + 1, shown(A[ai])}); ai++; del++; }
        else { full.push_back({'+', bi + 1, shown(B[bi])}); bi++; add++; }
    }
    for (int i = 0; i < ctx && i < suf; i++, bi++) full.push_back({' ', bi + 1, shown(B[bi])});
    // keep only a little of what did not change
    std::vector<DiffLine> r;
    for (size_t i = 0; i < full.size();) {
        if (full[i].k != ' ') { r.push_back(full[i++]); continue; }
        size_t j = i;
        while (j < full.size() && full[j].k == ' ') j++;
        size_t len = j - i;
        if (len <= (size_t)ctx * 2 + 1) for (; i < j; i++) r.push_back({' ', full[i].no, shown(full[i].t)});
        else {
            for (size_t k = i; k < i + ctx; k++) if (i) r.push_back({' ', full[k].no, shown(full[k].t)});
            if (i) r.push_back({'@', 0, ""});
            for (size_t k = j - ctx; k < j; k++) if (j < full.size() || !i) r.push_back({' ', full[k].no, shown(full[k].t)});
            i = j;
        }
    }
    return r;
}

std::string plainCommand(const std::string& raw) {
    auto docs = heredocs(raw);
    for (auto& h : docs) if (!h.path.empty()) return "Writing " + fileName(h.path);
    std::string l = lower(raw);
    auto any = [&](std::initializer_list<const char*> w) { for (auto x : w) if (has(l, x)) return true; return false; };
    if (any({"cargo build", "cargo run", "g++ ", "cmake --build", "ninja", "msbuild", "dotnet build", "gradlew", "npm run build", "make ", "build.bat", "build.sh", "cl.exe"})) return "Building the program";
    if (any({"cargo test", "ctest", "pytest", "npm test", "--test", "run_tests"})) return "Running the tests";
    if (any({"blender"})) return "Working on a 3D model in Blender";
    if (any({"ffmpeg"})) return "Making a clip, picture or sound";
    if (any({"git commit", "git add", "git push"})) return "Saving the work (git)";
    if (any({"git "})) return "Checking what changed (git)";
    if (any({"python", "node "})) return "Running a small script";
    if (any({"sed -i"})) return "Changing text in files";
    if (any({"taskkill", "stop-process"})) return "Closing a program it started";
    if (any({"sleep ", "start-sleep"}) && l.size() < 120) return "Waiting a moment";
    if (any({"grep", "cat ", "ls ", "head ", "tail ", "sed -n", "find ", "get-content", "get-childitem", "rg "})) return "Looking through files";
    if (any({"cp ", "mv ", "mkdir", "copy-item"})) return "Sorting files";
    if (any({"rm ", "remove-item"})) return "Clearing up files";
    if (any({".exe", "start "})) return "Running a program";
    return "Running a command";
}

static std::string pretty(std::string n) {
    for (char& c : n) if (c == '_' || c == '-') c = ' ';
    return n;
}
// the two drawing tools of this program, whatever name the server was given
static bool isArt(const std::string& n) {
    return startsWith(n, "mcp__") && has(lower(n), "live") && (endsWith(n, "__draw") || endsWith(n, "__build"));
}
static std::string sentenceFor(const std::string& n, const J& in) {
    auto f = [&](const char* k) { return fileName(in[k].str()); };
    bool m;
    if (n == "Read") {
        std::string x = f("file_path");
        MadeKind k = kindOf(extOf(x), m);
        return (m && k == MPic ? "Looking at the picture " : "Reading ") + x;
    }
    if (n == "Edit" || n == "MultiEdit") return "Changing " + f("file_path");
    if (n == "NotebookEdit") return "Changing " + f("notebook_path");
    if (n == "Write") return "Writing " + f("file_path");
    if (n == "Bash" || n == "PowerShell") {
        std::string d = oneLine(in["description"].str(), 160);
        return hideSecrets(d.empty() ? plainCommand(in["command"].str()) : d);
    }
    if (n == "Grep") return "Searching the files for \"" + hideSecrets(oneLine(in["pattern"].str(), 50)) + "\"";
    if (n == "Glob") return "Looking for files";
    if (n == "Agent" || n == "Task") return "Giving a helper a job: " + oneLine(in["description"].str(), 90);
    if (n == "WebSearch") return "Searching the web for \"" + oneLine(in["query"].str(), 70) + "\"";
    if (n == "WebFetch") return "Reading a web page";
    if (n == "SendMessage") return "Sending a message to another session";
    if (n == "SendUserFile") {
        std::string x = in["files"].size() ? fileName(in["files"].at(0).str()) : "";
        return "Sending you " + (x.empty() ? "a file" : x) + (in["files"].size() > 1 ? " and more" : "");
    }
    if (n == "ToolSearch" || n == "Skill") return "Getting its tools ready";
    if (n == "AskUserQuestion") return "Has a question for you";
    if (n == "ExitPlanMode") return "Has a plan for you to look at";
    if (n == "TaskStop") return "Stopping something it had started";
    if (n == "Monitor" || n == "ScheduleWakeup") return "Waiting for something to finish";
    if (n == "Workflow") return "Running several helpers together";
    if (has(n, "update_plan") || n == "TodoWrite") return "Planning the next steps";
    if (has(n, "wrap_up")) return "Writing up the result";
    if (has(n, "start_session")) return "Starting another session";
    if (isArt(n)) {
        std::string t = hideSecrets(oneLine(in["title"].str(), 80));
        return (endsWith(n, "__build") ? "Building in 3D" : "Drawing") + (t.empty() ? "" : ": " + t);
    }
    if (has(n, "Roblox_Studio")) return "Working in Roblox Studio (" + pretty(n.substr(n.rfind("__") + 2)) + ")";
    if (has(n, "Browser") || has(n, "in-chrome")) return "Using the browser";
    if (has(n, "computer-use")) return "Using the screen";
    if (has(n, "unity")) return "Working in Unity (" + pretty(n.substr(n.rfind("__") + 2)) + ")";
    if (startsWith(n, "mcp__")) return "Using a tool: " + pretty(n.substr(n.rfind("__") + 2));
    return "Using " + n;
}

// ------------------------------------------------------------------ files

// settings.ini next to the program: "name = value", one on a line, # for remarks
void Data::settings(const std::string& file) {
    std::string t;
    if (!readWhole(file, 64 << 10, t)) return;
    for (auto& l : splitLines(t)) {
        size_t k = l.find('=');
        std::string n = trim(l.substr(0, k));
        if (k == std::string::npos || n.empty() || n[0] == '#') continue;
        std::string v = trim(l.substr(k + 1));
        if (n == "busy") busyPath = v;
        else if (n == "flag") flagPath = v;
        else if (n == "flag_text") flagText = v;
        else if (n == "typing") typing = lower(v) != "off";
    }
}
void Data::init() {
    wchar_t b[400] = L"";
    std::string home;
    if (projects.empty()) {
        // the same setting that Claude Code itself uses for another folder
        if (DWORD n = GetEnvironmentVariableW(L"CLAUDE_CONFIG_DIR", b, 400); n && n < 400) home = U8(b);
        else { GetEnvironmentVariableW(L"USERPROFILE", b, 400); home = U8(b) + "\\.claude"; }
    } else home = projects;                    // --claude <folder>
    projects = home + "\\projects";
    liveDir = home + "\\sessions";
    GetEnvironmentVariableW(L"LOCALAPPDATA", b, 400);
    tasks = U8(b) + "\\Temp\\claude";
}
template <class F> static void listDir(const std::string& dir, const char* pat, F f) {
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileExW(W(dir + "\\" + pat).c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (d.cFileName[0] == '.' && (!d.cFileName[1] || (d.cFileName[1] == '.' && !d.cFileName[2]))) continue;
        f(U8(d.cFileName), d);
    } while (FindNextFileW(h, &d));
    FindClose(h);
}
Sess* Data::byFile(const std::string& f) {
    for (auto& s : ss) if (!_stricmp(s->file.c_str(), f.c_str())) return s.get();
    return nullptr;
}
// Claude names its folder after the place where a session started, with every
// sign replaced by "-". This finds the real folder again: "C--My-Work-app" is
// C:/My Work/app or C:/My/Work-app, whichever exists.
static std::string coded(const std::string& p) {
    std::string r;
    for (size_t i = 0; i < p.size(); i++) if (((unsigned char)p[i] & 0xC0) != 0x80) r += isalnum((unsigned char)p[i]) ? (char)tolower((unsigned char)p[i]) : '-';
    return r;
}
static std::string realFolder(const std::string& dir, const std::string& rest, int& budget) {
    std::vector<std::string> fit;
    listDir(dir, "*", [&](const std::string& n, const WIN32_FIND_DATAW& d) {
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return;
        std::string c = coded(n);
        if (rest == c || startsWith(rest, c + "-")) fit.push_back(n);
    });
    std::sort(fit.begin(), fit.end(), [](auto& a, auto& b) { return a.size() > b.size(); });
    for (auto& n : fit) {
        if (coded(n).size() == rest.size()) return dir + "\\" + n;
        if (--budget < 0) return "";
        if (auto r = realFolder(dir + "\\" + n, rest.substr(coded(n).size() + 1), budget); !r.empty()) return r;
    }
    return "";
}
static std::string startFolder(const std::string& project) {
    if (project.size() < 4 || project.substr(1, 2) != "--") return "";
    static std::mutex m;
    static std::map<std::string, std::string> known;
    std::lock_guard<std::mutex> l(m);
    auto it = known.find(project);
    if (it != known.end()) return it->second;
    int budget = 40;
    return known[project] = realFolder(project.substr(0, 1) + ":", lower(project.substr(3)), budget);
}

Sess* Data::addFile(const std::string& f) {
    if (Sess* s = byFile(f)) return s;
    auto s = std::make_unique<Sess>();
    s->idx = (int)ss.size();
    s->file = f;
    s->id = fileName(f);
    if (s->id.size() > 6) s->id.resize(s->id.size() - 6);
    size_t k = f.find("\\subagents\\");
    if (k != std::string::npos) {
        s->isHelperFile = true;
        std::string pf = f.substr(0, k) + ".jsonl";
        Sess* p = byFile(pf);
        if (!p) return nullptr;
        s->parent = p->idx;
        s->idx = (int)ss.size();
    }
    s->project = fileName(parentDir(f));
    if (!s->isHelperFile) s->startDir = startFolder(s->project);
    ss.push_back(std::move(s));
    return ss.back().get();
}
void Data::loadToday() {
    i64 mid = midnightMs(), now = nowMs();
    listDir(projects, "*", [&](const std::string& n, const WIN32_FIND_DATAW& d) {
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return;
        std::string dir = projects + "\\" + n;
        listDir(dir, "*.jsonl", [&](const std::string& f, const WIN32_FIND_DATAW& e) {
            if (fileTimeMs(e.ftLastWriteTime) >= mid && e.nFileSizeLow + e.nFileSizeHigh > 0) addFile(dir + "\\" + f);
        });
    });
    size_t n = ss.size();
    for (size_t i = 0; i < n; i++) {
        if (ss[i]->isHelperFile) continue;
        std::string dir = ss[i]->file.substr(0, ss[i]->file.size() - 6) + "\\subagents";
        listDir(dir, "*.jsonl", [&](const std::string& f, const WIN32_FIND_DATAW& e) {
            if (fileTimeMs(e.ftLastWriteTime) >= now - 15 * 60000) addFile(dir + "\\" + f);
        });
    }
}
static bool alive(unsigned pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return GetLastError() == ERROR_ACCESS_DENIED;
    DWORD c = 0;
    GetExitCodeProcess(h, &c);
    CloseHandle(h);
    return c == STILL_ACTIVE;
}
void Data::refreshLive() {
    struct Row { std::string id, name, cwd, st; unsigned pid; i64 at; };
    std::vector<Row> rows;
    listDir(liveDir, "*.json", [&](const std::string& n, const WIN32_FIND_DATAW&) {
        std::string t;
        J j;
        if (!readWhole(liveDir + "\\" + n, 1 << 20, t) || !parseJson(t, j)) return;
        Row r{j["sessionId"].str(), j["name"].str(), j["cwd"].str(), j["status"].str(), (unsigned)j["pid"].num(), (i64)j["statusUpdatedAt"].num()};
        if (!r.id.empty() && alive(r.pid)) rows.push_back(r);
    });
    Lock l(mx);
    std::set<std::string> on;
    for (auto& r : rows) {
        on.insert(r.id);
        Sess* s = nullptr;
        for (auto& x : ss) if (!x->isHelperFile && x->id == r.id) s = x.get();
        if (!s) {
            std::string found;
            io([&] { listDir(projects, "*", [&](const std::string& n, const WIN32_FIND_DATAW& d) {
                if (!found.empty() || !(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return;
                std::string f = projects + "\\" + n + "\\" + r.id + ".jsonl";
                if (statFile(f).ok) found = f;
            }); });
            if (found.empty()) continue;
            s = addFile(found);
        }
        s->live = true;
        s->pid = r.pid;
        if (!r.name.empty()) s->name = r.name;
        if (s->cwd.empty()) s->cwd = r.cwd;
        s->status = r.st;
        s->statusAt = r.at;
    }
    for (auto& s : ss) if (s->live && !on.count(s->id)) {
        s->live = false;
        s->running.clear();
        for (auto& c : s->cmds) if (c.st == CmdEv::Running || c.st == CmdEv::Background) c.st = CmdEv::Stopped;
    }
    version++;
}
void Data::refreshPc() {
    std::string who;
    Stat d;
    if (!busyPath.empty()) d = statFile(busyPath);
    if (d.ok) { readWhole(d.dir ? busyPath + "\\who" : busyPath, 4000, who); who = oneLine(hideSecrets(who), 200);
        // keep the name, leave out a command written behind it
        for (const char* cut : {": sh ", ": bash ", ": /", ": C:", ": python", ": cmd"}) if (size_t k = who.find(cut); k != std::string::npos) who.resize(k);
        who = oneLine(who, 70);
        if (who.empty()) who = "Another session"; }
    bool flag = !flagPath.empty() && statFile(flagPath).ok;
    Lock l(mx);
    if (who != pcWho || flag != flagOn) version++;
    pcWho = who;
    pcSince = d.mtime;
    flagOn = flag;
}

bool Data::readNew(Sess& s, u64 firstBytes) {
    Stat st = statFile(s.file);
    if (!st.ok || st.size == s.offset) return false;
    if (st.size < s.offset) { s.offset = 0; s.partial.clear(); s.primed = false; }
    bool drop = false;
    if (!s.primed || st.size - s.offset > 12u << 20) {
        u64 from = st.size > firstBytes ? st.size - firstBytes : 0;
        if (from > s.offset) { s.offset = from; s.partial.clear(); drop = from > 0; }
    }
    bool live = s.primed;
    std::string buf;
    while (s.offset < st.size) {
        if (!readRange(s.file, s.offset, std::min<u64>(st.size - s.offset, 1 << 20), buf) || buf.empty()) break;
        s.offset += buf.size();
        size_t i = 0;
        for (;;) {
            size_t j = buf.find('\n', i);
            if (j == std::string::npos) { s.partial.append(buf, i, std::string::npos); break; }
            if (drop) { drop = false; s.partial.clear(); }
            else if (s.partial.empty()) line(s, std::string_view(buf).substr(i, j - i), live);
            else { s.partial.append(buf, i, j - i); line(s, s.partial, live); s.partial.clear(); }
            i = j + 1;
        }
    }
    s.primed = true;
    Lock l(mx);
    version++;
    return true;
}

// ------------------------------------------------------ one line of a file

static std::string resultText(const J& c) {
    if (c.is(J::Str)) return c.str();
    std::string r;
    for (auto& b : c.a) {
        if (b["type"].str() == "text") r += b["text"].str() + "\n";
        else if (b["type"].str() == "image") r += "[picture]\n";
    }
    return r;
}
static std::string tailOf(const std::string& t, size_t m = 5000) {
    std::string s = t;
    size_t k = s.find("Shell cwd was reset to");
    if (k != std::string::npos) s.resize(k);
    // progress bars rewrite their line with a carriage return: keep the last state
    std::string r;
    size_t ls = 0;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\r') { if (i + 1 < s.size() && s[i + 1] != '\n' && s[i + 1] != '\r') r.resize(ls); continue; }
        if (s[i] == 27) { while (i + 1 < s.size() && !isalpha((unsigned char)s[i])) i++; continue; }
        if (s[i] == '\t') r += "    "; else if ((unsigned char)s[i] >= 32 || s[i] == '\n') r += s[i];
        if (s[i] == '\n') ls = r.size();
    }
    r = trim(r);
    if (r.size() > m) { size_t b = r.size() - m; while (b < r.size() && r[b] != '\n' && r.size() - b > m / 2) b++; r = r.substr(b); }
    return hideSecrets(r);
}

void Data::note(Sess& s, TimeEv e) {
    if (e.ts < midnightMs()) return;
    e.sess = s.idx;
    e.id = nextId++;
    if (!e.end) e.end = e.ts;
    s.time.push_front(std::move(e));
    if (s.time.size() > 700) s.time.pop_back();
}
void Data::fileChanged(Sess& s, const std::string& path, i64 ts, int add, int del) {
    std::string k = keyOf(path);
    for (auto& t : s.time) {
        if (ts - t.end > 45 * 60000) break;
        if (t.k == TimeEv::File && keyOf(t.path) == k) { t.n++; t.add += add; t.del += del; t.end = ts; return; }
    }
    TimeEv e;
    e.ts = ts; e.k = TimeEv::File; e.path = path; e.text = fileName(path); e.add = add; e.del = del;
    note(s, e);
}
CodeEv& Data::pushCode(Sess& s, CodeEv e) {
    if (e.id == 0) e.id = nextId++;
    if (!e.born && nowMs() - e.ts < 20000) e.born = nowMs();
    if (e.file.empty()) e.file = fileName(e.path);
    if (e.lines.size() > 900) {
        e.note = std::to_string(e.lines.size() - 900) + " more lines are not shown";
        e.lines.resize(900);
        e.lines.shrink_to_fit();
    }
    s.code.push_front(std::move(e));
    version++;
    size_t sum = 0;
    for (size_t i = 0; i < s.code.size(); i++) {
        sum += s.code[i].lines.size() + 5;
        if (i > 80 || sum > 6000) { s.code.resize(std::max<size_t>(i, 1)); break; }
    }
    return s.code.front();
}

void Data::snapshot(const std::string& path) {
    Stat st;
    io([&] { st = statFile(path); });
    std::string k = keyOf(path);
    auto it = snaps.find(k);
    if (it != snaps.end() && it->second.second == st.mtime) return;
    if (it != snaps.end()) { snapBytes -= it->second.first.size(); snaps.erase(it); snapOrder.erase(std::find(snapOrder.begin(), snapOrder.end(), k)); }
    if (!st.ok || st.dir || st.size > 1200000) return;
    std::string t;
    bool got = false;
    io([&] { got = readWhole(path, 1200000, t); });
    if (!got) return;
    snapBytes += t.size();
    snaps[k] = {std::move(t), st.mtime};
    snapOrder.push_back(k);
    while (snapBytes > (10u << 20) && snapOrder.size() > 1) {
        auto o = snaps.find(snapOrder.front());
        snapBytes -= o->second.first.size();
        snaps.erase(o);
        snapOrder.pop_front();
    }
}
bool Data::compare(Sess& s, const std::string& path, const std::string& tool, i64 ts, bool allowUnknown) {
    Stat st;
    io([&] { st = statFile(path); });
    if (!st.ok || st.dir) return false;
    std::string k = keyOf(path);
    auto it = snaps.find(k);
    bool known = it != snaps.end();
    if (known && it->second.second == st.mtime) return false;
    if (!known && !allowUnknown) return false;
    std::string before = known ? it->second.first : std::string();
    snapshot(path);
    it = snaps.find(k);
    if (it == snaps.end()) return false;
    CodeEv e;
    e.ts = ts; e.tool = tool; e.path = path;
    e.helper = s.isHelperFile;
    e.verb = "Changed";
    if (known) {
        if (before == it->second.first) return false;
        e.lines = diffText(before, it->second.first, e.add, e.del);
        if (e.lines.empty()) return false;
        // a file that was just written in full: show what really differs
        for (auto& c : s.code) if (c.tool == tool && keyOf(c.path) == k) {
            version++;
            c.lines = std::move(e.lines); c.add = e.add; c.del = e.del; c.verb = "Changed";
            if (c.lines.size() > 900) { c.note = std::to_string(c.lines.size() - 900) + " more lines are not shown"; c.lines.resize(900); }
            return true;
        }
    } else {
        for (auto& c : s.code) if (c.tool == tool && keyOf(c.path) == k) return true;
        e.note = "Changed by a program. The earlier version was not seen, so the exact lines are unknown. The next change will show them.";
    }
    fileChanged(s, path, ts, e.add, e.del);
    pushCode(s, std::move(e));
    return true;
}

void Data::addMade(Sess& s0, const std::string& path, i64 notBefore, bool direct) {
    Sess& s = s0.parent >= 0 ? *ss[s0.parent] : s0;
    bool m;
    MadeKind k = kindOf(extOf(path), m);
    if (!m) return;
    Stat st;
    std::string head;
    io([&] {
        st = statFile(path);
        if (st.ok && extOf(path) == "obj") readRange(path, 0, 400, head);
    });
    if (!st.ok || st.dir || st.size < 40 || st.mtime < notBefore || st.mtime < midnightMs()) return;
    if (extOf(path) == "obj") {
        // compilers use the same ending for something else entirely
        for (char c : head) if ((unsigned char)c < 9) return;
    }
    std::string key = keyOf(path);
    for (auto it = made.begin(); it != made.end(); ++it) {
        if (keyOf(it->path) != key) continue;
        if (direct && !it->direct) { it->direct = true; it->sess = s.idx; }
        if (it->ts == st.mtime) return;
        made.erase(it);
        break;
    }
    MadeEv e;
    e.id = nextId++; e.ts = st.mtime; e.path = path; e.file = fileName(path); e.kind = k; e.size = st.size; e.sess = s.idx; e.direct = direct;
    auto at = std::find_if(made.begin(), made.end(), [&](const MadeEv& x) { return x.ts <= e.ts; });
    made.insert(at, e);
    version++;
    if (made.size() > 1500) made.pop_back();
    // the timeline counts them together: "14 pictures"
    for (auto& t : s.time) {
        if (e.ts - t.end > 60 * 60000) break;
        if (t.k != TimeEv::Made || t.mk != k || e.ts > t.end + 30 * 60000 || e.ts < t.ts - 30 * 60000) continue;
        t.n++;
        t.ts = std::min(t.ts, e.ts);
        if (e.ts >= t.end) { t.end = e.ts; t.path = path; t.text = e.file; }
        return;
    }
    TimeEv t;
    t.ts = e.ts; t.k = TimeEv::Made; t.mk = k; t.path = path; t.text = e.file;
    note(s, t);
}

void Data::scanFolder(Sess& s, const std::string& root, i64 since, const std::string& tool, bool live) {
    // Not the whole drive and not the whole user folder.
    if (std::count(root.begin(), root.end(), '\\') < 2 && root.size() < 12) return;
    std::string kr = keyOf(root);
    wchar_t b[300];
    GetEnvironmentVariableW(L"USERPROFILE", b, 300);
    std::string home = keyOf(U8(b));
    if (startsWith(home, kr) || kr == home + "\\documents" || kr == home + "\\desktop" || kr == home + "\\downloads" || has(kr, "\\appdata\\local\\claude-data") ||
        startsWith(kr, home + "\\.claude") || startsWith(kr, "c:\\windows") || startsWith(kr, "c:\\program files")) return;
    int budget = 3500, unknown = 0;
    std::vector<std::pair<std::string, int>> q{{root, 0}};
    for (size_t qi = 0; qi < q.size() && budget > 0; qi++) {
        auto [dir, depth] = q[qi];
        std::vector<std::pair<std::string, WIN32_FIND_DATAW>> list;
        io([&] { listDir(dir, "*", [&](const std::string& n, const WIN32_FIND_DATAW& d) {
            if (--budget < 0) return;
            if ((d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fileTimeMs(d.ftLastWriteTime) >= since) list.push_back({n, d});
        }); });
        for (auto& [n, d] : list) {
            if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                std::string l = lower(n);
                if (depth >= 3 || (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || l[0] == '.' || startsWith(l, "build") || startsWith(l, "cmake") ||
                    inList(l, " node_modules target obj __pycache__ library cache bin deps vendor third_party ")) continue;
                q.push_back({dir + "\\" + n, depth + 1});
                continue;
            }
            std::string e = extOf(n), p = dir + "\\" + n;
            bool m;
            kindOf(e, m);
            if (m) addMade(s, p, since, false);
            else if (live && isRealCode(e) && unknown < 6 && compare(s, p, tool, nowMs(), true)) unknown++;
        }
    }
}

void Data::lookAround(Sess& s, const CmdEv& c, bool live) {
    std::string raw = fillVars(c.raw), cd, cwd = s.cwd;
    io([&] { cd = cdIn(raw, cwd); });
    i64 since = live ? c.ts - 1500 : midnightMs();
    std::set<std::string> dirs;
    for (auto& p : pathsIn(raw + "\n" + c.out, cd, true, false)) { addMade(s, p, since, true); dirs.insert(parentDir(p)); }
    if (!live) return;
    auto w = s.watchFor.find(c.tool);
    if (w != s.watchFor.end()) {
        for (auto& p : w->second) compare(s, p, c.tool, nowMs(), true);
        s.watchFor.erase(w);
    }
    i64 now = nowMs();
    dirs.insert(cd);
    int n = 0;
    for (auto& d : dirs) {
        if (d.empty() || ++n > 6) continue;
        i64& seen = s.scanned[keyOf(d)];
        if (now - seen < 15000) continue;
        i64 from = seen ? std::max(seen - 1000, s.turnStart) : c.ts - 1500;
        seen = now;
        scanFolder(s, d, std::min(from, c.ts - 1500), c.tool, live);
    }
    if (s.scanned.size() > 60) s.scanned.clear();
}

static bool waitsForPc(const std::string& raw, const std::string& busy) {
    return !busy.empty() && has(raw, fileName(busy)) && (has(raw, "while") || has(raw, "until") || has(raw, "sleep") || has(raw, "Start-Sleep"));
}

void Data::startTool(Sess& s, const J& b, i64 ts, bool live) {
    const std::string &n = b["name"].str(), &id = b["id"].str();
    const J& in = b["input"];
    Tool t;
    t.id = id; t.name = n; t.ts = ts;
    t.sentence = hideSecrets(sentenceFor(n, in));
    t.asks = n == "AskUserQuestion" || n == "ExitPlanMode";
    if (t.asks && in["questions"].size()) t.sentence = "Asks you: " + oneLine(in["questions"].at(0)["question"].str(), 140);

    auto code = [&](const std::string& path, const char* verb) {
        CodeEv e;
        e.ts = ts; e.tool = id; e.path = path; e.verb = verb; e.helper = s.isHelperFile;
        return e;
    };
    auto allNew = [&](CodeEv& e, const std::string& text, char k) {
        int no = 1;
        for (auto& l : splitLines(text)) e.lines.push_back({k, no++, shown(l)});
        if (k == '+') e.add = (int)e.lines.size();
    };
    if (n == "Edit" || n == "MultiEdit") {
        std::string p = toWinPath(in["file_path"].str(), s.cwd);
        CodeEv e = code(p, "Changed");
        if (in["edits"].size()) {
            for (auto& x : in["edits"].a) {
                int a, d;
                auto l = diffText(x["old_string"].str(), x["new_string"].str(), a, d);
                if (!e.lines.empty()) e.lines.push_back({'@', 0, ""});
                e.lines.insert(e.lines.end(), l.begin(), l.end());
                e.add += a; e.del += d;
            }
        } else e.lines = diffText(in["old_string"].str(), in["new_string"].str(), e.add, e.del);
        for (auto& l : e.lines) l.no = 0;      // the real line numbers come with the result
        fileChanged(s, p, ts, e.add, e.del);
        pushCode(s, std::move(e));
    } else if (n == "Write" || n == "NotebookEdit") {
        std::string p = toWinPath(in[n == "Write" ? "file_path" : "notebook_path"].str(), s.cwd);
        const std::string& text = in[n == "Write" ? "content" : "new_source"].str();
        CodeEv e = code(p, "New file");
        std::string old;
        if (live) io([&] { readWhole(p, 1200000, old); });
        if (!old.empty() && old != text) { e.verb = "Changed"; e.lines = diffText(old, text, e.add, e.del); }
        else allNew(e, text, '+');
        fileChanged(s, p, ts, e.add, e.del);
        pushCode(s, std::move(e));
    } else if (n == "Bash" || n == "PowerShell") {
        const std::string& raw0 = in["command"].str();
        CmdEv c;
        c.id = nextId++; c.ts = ts; c.tool = id; c.helper = s.isHelperFile;
        c.desc = t.sentence;
        c.raw = hideSecrets(cutUtf8(raw0, 20000));
        c.waitsForPc = waitsForPc(raw0, busyPath);
        std::string raw = fillVars(raw0), cd, cwd = s.cwd;
        io([&] { cd = cdIn(raw, cwd); });
        if (live) {
            auto ps = pathsIn(raw, cd, false, true, 40);
            for (auto& p : ps) snapshot(p);
            s.watchFor[id] = ps;
            if (s.watchFor.size() > 40) s.watchFor.erase(s.watchFor.begin());
        }
        for (auto& h : heredocs(raw)) {
            if (h.body.size() < 8) continue;
            if (!h.path.empty()) {
                std::string p = toWinPath(h.path, cd);
                if (p.empty()) p = h.path;
                CodeEv e = code(p, h.append ? "Added to the end" : "Written");
                allNew(e, h.body, '+');
                fileChanged(s, p, ts, e.add, 0);
                pushCode(s, std::move(e));
            } else if (h.runner != "git" && h.runner != "ssh") {
                CodeEv e = code("", "Small script");
                std::string r = lower(h.runner);
                e.file = has(r, "python") || has(r, "py") ? "Python" : has(r, "node") ? "JavaScript" : has(r, "bash") || r == "sh" ? "Shell" : h.runner.empty() ? "Text" : fileName(h.runner);
                e.script = true;
                e.note = t.sentence;
                allNew(e, h.body, ' ');
                pushCode(s, std::move(e));
            }
        }
        for (const char* q : {"-c \"\n", "-c '\n", "-e \"\n", "-e '\n"}) {
            size_t k = raw.find(q);
            if (k == std::string::npos) continue;
            char quote = q[3];
            size_t e0 = k + 5, e1 = e0;
            while (e1 < raw.size() && !(raw[e1] == quote && raw[e1 - 1] != '\\')) e1++;
            CodeEv e = code("", "Small script");
            e.file = has(raw.substr(k > 30 ? k - 30 : 0, 30), "node") ? "JavaScript" : "Python";
            e.script = true;
            e.note = t.sentence;
            allNew(e, raw.substr(e0, e1 - e0), ' ');
            if (e.lines.size() > 2) pushCode(s, std::move(e));
            break;
        }
        s.cmds.push_front(std::move(c));
        if (s.cmds.size() > 150) s.cmds.pop_back();
        if (t.sentence == "Building the program" || startsWith(lower(t.sentence), "build")) {
            TimeEv e;
            e.ts = ts; e.k = TimeEv::Built; e.text = t.sentence;
            if (!s.time.empty() && s.time.front().k == TimeEv::Built) { s.time.front().n++; s.time.front().end = ts; s.time.front().text = t.sentence; }
            else note(s, e);
        }
    } else if (isArt(n)) {
        const Canvas* last = s.art.empty() ? nullptr : &s.art.front();
        bool fresh = newArt(in, last);
        Canvas c;
        if (!fresh) c = *last;
        size_t a0 = c.shapes.size(), b0 = c.parts.size();
        std::string why;
        int k = 0;
        if (addArt(in, c, why, k)) {
            // one piece after the other, a call never longer than about two seconds
            i64 now = nowMs(), at = 0, step = std::clamp<i64>(1800 / std::max(1, k), 5, 260);
            if (live && now - ts < 20000) at = std::max(now, c.done);
            auto turn = [&] { i64 r = at; if (at) at += step; return r; };
            for (size_t i = a0; i < c.shapes.size(); i++) c.shapes[i].at = turn();
            for (size_t i = b0; i < c.parts.size(); i++) c.parts[i].at = turn();
            if (at) c.done = at + 250;
            c.ts = ts;
            if (fresh) {
                c.id = nextId++;
                s.art.push_front(std::move(c));
                if (s.art.size() > 12) s.art.pop_back();
                TimeEv e;
                e.ts = ts; e.k = TimeEv::Built; e.text = t.sentence;
                note(s, e);
            } else s.art.front() = std::move(c);
        }
    } else if (n == "SendUserFile") {
        for (auto& f : in["files"].a) addMade(s, toWinPath(f.str(), s.cwd), 0, true);
        TimeEv e;
        e.ts = ts; e.k = TimeEv::Sent;
        e.text = hideSecrets(oneLine(in["caption"].str(), 300));
        if (e.text.empty()) e.text = t.sentence;
        if (in["files"].size()) e.path = toWinPath(in["files"].at(0).str(), s.cwd);
        note(s, e);
    } else if (n == "Read") {
        addMade(s, toWinPath(in["file_path"].str(), s.cwd), midnightMs(), true);
    } else if (has(n, "update_plan") || n == "TodoWrite") {
        const J& items = in["items"].size() ? in["items"] : in["todos"];
        if (items.size()) {
            s.plan.clear();
            for (auto& i : items.a) {
                const std::string& st = i["status"].str();
                s.plan.push_back({hideSecrets(oneLine(i["content"].str(), 120)), st == "completed" ? 'c' : st == "in_progress" ? 'i' : 'p'});
            }
        } else if (in["advance"].yes()) {
            for (size_t i = 0; i < s.plan.size(); i++) if (s.plan[i].second == 'i') {
                s.plan[i].second = 'c';
                for (size_t k = 0; k < s.plan.size(); k++) if (s.plan[k].second == 'p') { s.plan[k].second = 'i'; break; }
                break;
            }
        }
        for (auto& d : in["done"].a) if (d.num() >= 1 && d.num() <= s.plan.size()) s.plan[(size_t)d.num() - 1].second = 'c';
        if (in["start"].is(J::Num) && in["start"].num() >= 1 && in["start"].num() <= s.plan.size()) s.plan[(size_t)in["start"].num() - 1].second = 'i';
    } else if (has(n, "wrap_up")) {
        s.ask = hideSecrets(oneLine(in["ask"].str(), 200));
        s.recap = hideSecrets(oneLine(in["recap"].str(), 500));
        for (auto& p : s.plan) p.second = 'c';
        TimeEv e;
        e.ts = ts; e.k = TimeEv::Said; e.text = s.recap;
        if (!e.text.empty()) note(s, e);
    } else {
        // code handed to another program, such as Roblox Studio
        for (const char* k : {"code", "luau", "source", "script", "new_string", "new_source", "html", "widget_code"}) {
            const std::string& v = in[k].str();
            if (v.size() < 60 || !has(v, "\n")) continue;
            CodeEv e = code("", "Sent to a program");
            e.file = has(n, "Roblox") ? "Roblox Studio" : pretty(n.substr(n.rfind("__") == std::string::npos ? 0 : n.rfind("__") + 2));
            e.script = true;
            e.note = t.sentence;
            allNew(e, v, ' ');
            pushCode(s, std::move(e));
            break;
        }
    }
    if (n == "TaskStop") for (auto& c : s.cmds) if (!c.bg.empty() && c.bg == in["task_id"].str()) { c.st = CmdEv::Stopped; c.end = ts; }
    s.steps++;
    s.running.push_back(std::move(t));
    if (s.running.size() > 30) s.running.erase(s.running.begin());
}

void Data::endTool(Sess& s, const std::string& id, bool err, const J& res, const J& content, i64 ts, bool live) {
    std::string name;
    for (size_t i = 0; i < s.running.size(); i++) if (s.running[i].id == id) { name = s.running[i].name; s.running.erase(s.running.begin() + i); break; }
    for (auto& c : s.cmds) {
        if (c.tool != id) continue;
        std::string out;
        if (res.is(J::Obj)) {
            out = res["stdout"].str();
            std::string e2 = res["stderr"].str();
            if (!trim(e2).empty()) out += (out.empty() || out.back() == '\n' ? "" : "\n") + e2;
        }
        if (trim(out).empty()) out = resultText(content);
        c.out = tailOf(out);
        c.end = ts;
        c.st = err ? CmdEv::Failed : CmdEv::Done;
        if (!res["backgroundTaskId"].str().empty()) {
            c.st = CmdEv::Background;
            c.end = 0;
            c.bg = res["backgroundTaskId"].str();
            c.outPath = res["backgroundOutputPath"].str();
            c.out.clear();
        }
        // changes the tool itself measured are the most exact ones
        for (auto& f : res["bashEditDiff"]["files"].a) {
            CodeEv e;
            e.ts = ts; e.tool = id; e.path = f["filePath"].str(); e.verb = "Changed"; e.helper = s.isHelperFile;
            for (auto& h : f["hunks"].a) {
                if (!e.lines.empty()) e.lines.push_back({'@', 0, ""});
                int o = (int)h["oldStart"].num(), nn = (int)h["newStart"].num();
                for (auto& l : h["lines"].a) {
                    char k = l.str().empty() ? ' ' : l.str()[0];
                    e.lines.push_back({k, k == '-' ? o : nn, shown(l.str().empty() ? "" : l.str().substr(1))});
                    if (k == '-') { o++; e.del++; } else if (k == '+') { nn++; e.add++; } else { o++; nn++; }
                }
            }
            if (live) snapshot(e.path);
            if (e.lines.empty()) continue;
            for (auto it = s.code.begin(); it != s.code.end(); ++it) if (it->tool == id && !it->script && keyOf(it->path) == keyOf(e.path)) { e.id = it->id; e.born = it->born; s.code.erase(it); break; }
            if (!e.id) fileChanged(s, e.path, ts, e.add, e.del);
            pushCode(s, std::move(e));
        }
        CmdEv copy;
        copy.ts = c.ts; copy.raw = c.raw; copy.out = c.out; copy.tool = c.tool;
        if (c.st != CmdEv::Background) {
            if (live) later.push_back([this, &s, copy] { Lock l(mx); lookAround(s, copy, true); });
            else lookAround(s, copy, false);
        }
        break;
    }
    if (name == "Edit" || name == "Write" || name == "MultiEdit") {
        for (auto& c : s.code) {
            if (c.tool != id) continue;
            if (err) { c.verb = "Tried to change"; c.note = "This change did not go through."; break; }
            const J& sp = res["structuredPatch"];
            if (sp.size()) {
                c.lines.clear();
                c.add = c.del = 0;
                for (auto& h : sp.a) {
                    if (!c.lines.empty()) c.lines.push_back({'@', 0, ""});
                    int o = (int)h["oldStart"].num(), nn = (int)h["newStart"].num();
                    for (auto& l : h["lines"].a) {
                        char k = l.str().empty() ? ' ' : l.str()[0];
                        if (k == '\\') continue;
                        c.lines.push_back({k, k == '-' ? o : nn, shown(l.str().empty() ? "" : l.str().substr(1))});
                        if (k == '-') { o++; c.del++; } else if (k == '+') { nn++; c.add++; } else { o++; nn++; }
                    }
                }
                if (c.lines.size() > 900) { c.note = std::to_string(c.lines.size() - 900) + " more lines are not shown"; c.lines.resize(900); }
            }
            if (live) snapshot(c.path);
            break;
        }
    } else if (name != "Bash" && name != "PowerShell" && !name.empty() && name != "Read") {
        std::string out = resultText(content);
        if (out.size() < 200000) for (auto& p : pathsIn(out, s.cwd, true, false, 20)) addMade(s, p, live ? ts - 120000 : midnightMs(), true);
    } else if (name == "Read" && live && res["file"]["filePath"].is(J::Str)) {
        if (isCodeExt(extOf(res["file"]["filePath"].str()))) snapshot(res["file"]["filePath"].str());
    }
}

void Data::line(Sess& s, std::string_view l, bool live) {
    if (l.size() < 10) return;
    if (startsWith(l, "{\"type\":\"")) {
        std::string_view t = l.substr(9, 24);
        static const char* KEEP[] = {"assistant\"", "user\"", "system\"", "custom-title\"", "agent-name\"", "queue-operation\"", "call-started\""};
        bool keep = false;
        for (auto k : KEEP) keep |= startsWith(t, k);
        if (!keep) return;
    }
    J j;
    if (!parseJson(l, j)) return;
    Lock lk(mx);
    const std::string& type = j["type"].str();
    i64 ts = parseIso(j["timestamp"].str());
    if (ts) { s.last = std::max(s.last, ts); if (!s.firstTs) s.firstTs = ts; }
    if (j["cwd"].is(J::Str)) s.cwd = j["cwd"].str();

    if (type == "custom-title" || type == "agent-name") {
        const std::string& n = j[type == "custom-title" ? "customTitle" : "agentName"].str();
        if (!n.empty()) s.name = n;
        return;
    }
    if (type == "call-started") {
        const std::string& id = j["toolUseId"].str();
        for (auto& t : s.running) if (t.id == id) t.ts = ts;
        for (auto& c : s.cmds) if (c.tool == id && c.st == CmdEv::Running) { c.ts = ts; break; }
        return;
    }
    auto look = [&](const CmdEv& c) {
        if (live) later.push_back([this, &s, c] { Lock l(mx); lookAround(s, c, true); });
        else lookAround(s, c, false);
    };
    auto finished = [&](const std::string& text) {
        size_t a = text.find("<task-id>");
        if (a == std::string::npos) return false;
        size_t b = text.find("</task-id>", a);
        if (b == std::string::npos) return false;
        std::string id = text.substr(a + 9, b - a - 9);
        for (auto& c : s.cmds) if (c.bg == id && c.st == CmdEv::Background) {
            c.st = has(text, "<status>failed") ? CmdEv::Failed : has(text, "<status>killed") || has(text, "<status>stopped") ? CmdEv::Stopped : CmdEv::Done;
            c.end = ts;
            std::string o;
            io([&] { Stat f = statFile(c.outPath); if (f.ok) readRange(c.outPath, f.size > 16000 ? f.size - 16000 : 0, 16000, o); });
            if (!o.empty()) c.out = tailOf(o);
            CmdEv copy;
            copy.ts = c.ts; copy.raw = c.raw; copy.out = c.out; copy.tool = c.tool;
            look(copy);
            break;
        }
        return true;
    };
    if (type == "queue-operation") { finished(j["content"].str()); return; }
    if (type == "system") {
        if (j["subtype"].str() == "stop_hook_summary" || j["subtype"].str() == "turn_duration") { s.turnOver = true; s.thinking = false; }
        return;
    }
    const J& c = j["message"]["content"];
    if (type == "assistant") {
        s.turnOver = false;
        for (auto& b : c.a) {
            const std::string& bt = b["type"].str();
            if (bt == "text") {
                std::string t = trim(b["text"].str());
                if (t.empty()) continue;
                s.said = hideSecrets(oneLine(t, 700));
                s.saidTs = ts;
                s.thinking = true;
            } else if (bt == "tool_use") { s.thinking = false; startTool(s, b, ts, live); }
            else if (bt == "thinking") s.thinking = true;
        }
        const std::string& stop = j["message"]["stop_reason"].str();
        if (stop == "end_turn" && !c.a.empty() && c.a.back()["type"].str() == "text") { s.turnOver = true; s.thinking = false; s.running.clear(); }
        return;
    }
    if (type != "user") return;
    if (c.is(J::Arr)) {
        bool any = false;
        for (auto& b : c.a) if (b["type"].str() == "tool_result") {
            any = true;
            endTool(s, b["tool_use_id"].str(), b["is_error"].yes(), j["toolUseResult"], b["content"], ts, live);
        }
        if (any) { s.thinking = true; return; }
    }
    if (j["isMeta"].yes()) return;
    std::string t = trim(resultText(c));
    if (t.empty()) return;
    s.turnOver = false;
    s.thinking = true;
    s.turnStart = ts;
    s.steps = 0;
    s.running.clear();
    s.ask.clear();
    s.recap.clear();
    s.plan.clear();
    if (finished(t)) return;
    if (t[0] == '<' || startsWith(t, "[Image") || startsWith(t, "[Request interrupted") || startsWith(t, "Caveat:") || startsWith(t, "[picture]") || startsWith(t, "This session is being continued")) return;
    if (s.isHelperFile) return;
    TimeEv e;
    e.ts = ts; e.k = TimeEv::Asked; e.text = hideSecrets(oneLine(t, 220));
    note(s, e);
}

void Data::doLater() {
    auto todo = std::move(later);
    later.clear();
    for (auto& f : todo) f();
}

// ---------------------------------------------------- output while running

void Data::readOutputs(bool) {
    struct Job { int s; u64 cmd; std::string path; i64 ts; };
    std::vector<Job> jobs;
    std::set<std::string> taken;
    {
        Lock l(mx);
        for (auto& s : ss) for (auto& c : s->cmds) {
            if (!c.outPath.empty()) taken.insert(keyOf(c.outPath));
            if (s->live && (c.st == CmdEv::Running || c.st == CmdEv::Background)) jobs.push_back({s->idx, c.id, c.outPath, c.ts});
        }
    }
    if (jobs.empty()) return;
    std::map<int, std::vector<std::pair<std::string, i64>>> files;
    for (auto& j : jobs) {
        if (j.path.empty()) {
            auto it = files.find(j.s);
            if (it == files.end()) {
                it = files.emplace(j.s, std::vector<std::pair<std::string, i64>>()).first;
                listDir(tasks, "*", [&](const std::string& n, const WIN32_FIND_DATAW& d) {
                    if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return;
                    std::string dir = tasks + "\\" + n + "\\" + ss[j.s]->id + "\\tasks";
                    listDir(dir, "*.output", [&](const std::string& f, const WIN32_FIND_DATAW& e) {
                        i64 made = fileTimeMs(e.ftCreationTime);
                        if (made > nowMs() - 6 * 3600000) it->second.push_back({dir + "\\" + f, made});
                    });
                });
            }
            i64 best = 2500;
            for (auto& f : it->second) {
                i64 d = f.second - j.ts;
                if (d < 0) d = -d;
                if (d < best && !taken.count(keyOf(f.first))) { best = d; j.path = f.first; }
            }
            if (j.path.empty()) continue;
            taken.insert(keyOf(j.path));
        }
        Stat st = statFile(j.path);
        if (!st.ok) continue;
        // The size in the folder list can lag behind while a program keeps the
        // file open, so the end of the file is read directly.
        HANDLE h = openShared(j.path);
        if (h == INVALID_HANDLE_VALUE) continue;
        LARGE_INTEGER sz{};
        GetFileSizeEx(h, &sz);
        CloseHandle(h);
        std::string o;
        u64 from = sz.QuadPart > 9000 ? sz.QuadPart - 9000 : 0;
        if (!readRange(j.path, from, sz.QuadPart - from, o)) continue;
        o = tailOf(o);
        Lock l(mx);
        for (auto& c : ss[j.s]->cmds) if (c.id == j.cmd && (c.st == CmdEv::Running || c.st == CmdEv::Background)) {
            c.outPath = j.path;
            if (c.out != o) { c.out = o; c.outMtime = st.mtime; version++; }
        }
    }
}

// ---------------------------------------------------------- plain sentences

std::vector<const Sess*> Data::helpersOf(const Sess& s) const {
    std::vector<const Sess*> v;
    i64 now = nowMs();
    for (auto& h : ss) if (h->parent == s.idx && !h->turnOver && now - h->last < 5 * 60000) v.push_back(h.get());
    return v;
}
int Data::helpers(const Sess& s) const { return (int)helpersOf(s).size(); }
std::string Data::projectOf(const Sess& s0) const {
    const Sess& s = s0.parent >= 0 ? *ss[s0.parent] : s0;
    std::string at = s.startDir.empty() ? s.cwd : s.startDir;
    std::string l = lower(at);
    if (has(l, "\\scratch-workspaces\\") || has(lower(s.project), "-scratch-workspaces-")) return "No project folder";
    if (size_t k = l.find("\\.claude\\worktrees\\"); k != std::string::npos) at.resize(k);
    if (size_t k = l.find("\\.claude-worktrees\\"); k != std::string::npos) at.resize(k);
    std::string home = parentDir(parentDir(projects));
    if (lower(at) == lower(home)) return "Home folder";
    std::string n = fileName(at);
    return n.empty() ? s.project : n;
}
static int jobs(const Sess& s) {
    int n = 0;
    for (auto& c : s.cmds) n += c.st == CmdEv::Background;
    return n;
}
Mood Data::mood(const Sess& s) const {
    if (!s.live) return Earlier;
    bool busy = s.status.empty() ? !s.turnOver : s.status == "busy";
    for (auto& t : s.running) if (t.asks && busy) return WaitsYou;
    if (!busy) return s.status != "idle" && !s.status.empty() && s.status != "shell" ? WaitsYou : !s.ask.empty() ? WaitsYou : jobs(s) ? WaitsJob : Finished;
    if (!s.running.empty() && !pcWho.empty())
        for (auto& c : s.cmds) if (c.st == CmdEv::Running && c.waitsForPc && pcSince < c.ts) return WaitsPc;
    return Working;
}
std::string Data::sentence(const Sess& s, i64* since) const {
    Mood m = mood(s);
    if (since) *since = s.running.empty() ? s.last : s.running.back().ts;
    int bg = 0;
    std::string bgName;
    for (auto& c : s.cmds) if (c.st == CmdEv::Background) { if (!bg++) bgName = c.desc; }
    switch (m) {
    case Earlier: return "Closed";
    case WaitsYou:
        for (auto& t : s.running) if (t.asks) return t.sentence;
        if (since && s.statusAt) *since = s.statusAt;
        return s.ask.empty() ? "Waiting for you" : "Waiting for you: " + s.ask;
    case WaitsJob:
        if (since && s.statusAt) *since = s.statusAt;
        return "Waiting for: " + bgName + (bg > 1 ? " (and " + std::to_string(bg - 1) + " more)" : "");
    case Finished:
        if (since && s.statusAt) *since = s.statusAt;
        return "Finished";
    case WaitsPc: return "Waiting for its turn on the PC";
    case Working: break;
    }
    if (!s.running.empty()) {
        std::string r = s.running.back().sentence;
        if (s.running.size() > 1) r += " (and " + std::to_string(s.running.size() - 1) + " more)";
        return r;
    }
    return !s.steps && (s.said.empty() || s.saidTs < s.turnStart) ? "Reading the message and thinking" : std::string("Thinking about the next step");
    (void)DOTS;
}
