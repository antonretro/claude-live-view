// Claude Live View: the window, and the threads that wait for something to happen.
#include "data.h"
#include "media.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <d2d1.h>
#include <d2d1helper.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <thread>
#include <wincodec.h>
#include <windowsx.h>

typedef D2D1_RECT_F R;
static R rc(float l, float t, float r, float b) { return D2D1::RectF(l, t, r, b); }
struct Col { float r, g, b, a = 1; };
static constexpr Col c8(int r, int g, int b, float a = 1) { return {r / 255.f, g / 255.f, b / 255.f, a}; }

// Near-black, soft grey text, one red.
static const Col BG0 = c8(11, 11, 13), BG1 = c8(21, 21, 24), BG2 = c8(30, 30, 34), LINE = c8(44, 44, 50), TEXT = c8(232, 232, 237), DIM = c8(158, 158, 168),
                 FAINT = c8(128, 128, 138), RED = c8(230, 0, 18), OKC = c8(72, 199, 120), WARNC = c8(240, 178, 50), BLUE = c8(96, 156, 255), VIOLET = c8(178, 132, 236),
                 ADDBG = c8(22, 50, 33), DELBG = c8(58, 24, 29), ADDT = c8(164, 236, 188), DELT = c8(246, 168, 172);

enum { WM_NEWS = WM_APP + 1, WM_MEDIA, WM_PLAYER, WM_SHOWME };

static Data D;
static HWND hwnd;
static std::atomic<bool> paused{false}, quitting{false}, wantOutput{false}, newsPosted{false}, ready{false}, historyDone{false};
static HANDLE wake;
static u64 firstLive = 3u << 20, firstOther = 1u << 20;

static void news() {
    if (hwnd && !paused && !newsPosted.exchange(true)) PostMessageW(hwnd, WM_NEWS, 0, 0);
}

// A quiet thread must never hold a lock at low priority: on a fully busy PC it
// would not get its turn, and the window would wait for it.
struct Quick {
    int back;
    explicit Quick(int p) : back(p) { SetThreadPriority(GetCurrentThread(), p == THREAD_MODE_BACKGROUND_BEGIN ? THREAD_MODE_BACKGROUND_END : THREAD_PRIORITY_NORMAL); }
    ~Quick() { SetThreadPriority(GetCurrentThread(), back); }
};

// ---------------------------------------------------------------- history

static std::mutex mergeMx;
static std::vector<std::function<void()>> merges;
static bool doMerges() {
    std::vector<std::function<void()>> m;
    { std::lock_guard<std::mutex> l(mergeMx); m.swap(merges); }
    for (auto& f : m) f();
    return !m.empty();
}

// Reads the earlier part of today once, slowly, in the background.
static void history() {
    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
    struct Job { int idx; std::string file; u64 end; i64 firstTs; std::string cwd; };
    std::vector<Job> jobs;
    {
        Quick q(THREAD_MODE_BACKGROUND_BEGIN);
        std::lock_guard<std::mutex> l(D.mx);
        for (auto& s : D.ss) if (!s->isHelperFile) jobs.push_back({s->idx, s->file, statFile(s->file).size, s->firstTs, s->cwd});
    }
    i64 mid = midnightMs();
    std::string buf;
    for (auto& j : jobs) {
        if (quitting) return;
        auto stampAt = [&](u64 off) -> i64 {
            for (int k = 0; k < 4; k++, off += 256 << 10) {
                if (!readRange(j.file, off, 256 << 10, buf)) return 0;
                size_t p = buf.find("\"timestamp\":\"20");
                if (p != std::string::npos && p + 40 < buf.size()) return parseIso(std::string_view(buf).substr(p + 13, 24));
            }
            return 0;
        };
        const u64 CAP = 40u << 20;
        u64 lo = j.end > CAP ? j.end - CAP : 0, start = lo;
        for (u64 back = 2u << 20; back < CAP && back < j.end; back *= 2) {
            i64 t = stampAt(j.end - back);
            if (t && t < mid) { start = j.end - back; break; }
        }
        auto Hp = std::make_shared<Data>();
        Data& H = *Hp;
        H.init();
        Sess* s = H.addFile(j.file);
        if (!s) continue;
        s->cwd = j.cwd;
        s->offset = start;
        u64 off = start;
        bool drop = start > 0;
        std::string part;
        while (off < j.end && !quitting) {
            while (paused && !quitting) Sleep(500);
            if (!readRange(j.file, off, std::min<u64>(j.end - off, 1 << 20), buf) || buf.empty()) break;
            off += buf.size();
            size_t i = 0;
            for (;;) {
                size_t k = buf.find('\n', i);
                if (k == std::string::npos) { part.append(buf, i, std::string::npos); break; }
                part.append(buf, i, k - i);
                if (!drop) H.line(*s, part, false);
                drop = false;
                part.clear();
                i = k + 1;
            }
            Sleep(4);
        }
        // only the worker may change the data, so the result is handed to it
        Quick q(THREAD_MODE_BACKGROUND_BEGIN);
        {
            std::lock_guard<std::mutex> l(mergeMx);
            merges.push_back([Hp, s, j] {
                Data& H = *Hp;
                std::lock_guard<std::mutex> l(D.mx);
                Sess& m = *D.ss[j.idx];
                i64 cut = j.firstTs ? j.firstTs : nowMs();
                for (auto& t : s->time) if (t.ts < cut) { t.sess = m.idx; t.id = D.nextId++; m.time.push_back(t); }
                for (auto& c : s->art) if (c.ts < cut && m.art.size() < 12) {
                    // a drawing that goes on after the cut stays one drawing
                    if (!m.art.empty() && &c == &s->art.front() && m.art.back().title == c.title && m.art.back().solid == c.solid) {
                        auto& b = m.art.back();
                        b.shapes.insert(b.shapes.begin(), c.shapes.begin(), c.shapes.end());
                        b.parts.insert(b.parts.begin(), c.parts.begin(), c.parts.end());
                        b.version++;
                        continue;
                    }
                    c.id = D.nextId++;
                    m.art.push_back(std::move(c));
                }
                size_t lines = 0;
                for (auto& c : m.code) lines += c.lines.size();
                for (auto& c : s->code) if (c.ts < cut && lines < 5000 && m.code.size() < 80) { c.id = D.nextId++; lines += c.lines.size(); m.code.push_back(std::move(c)); }
                for (auto& c : s->cmds) if (c.ts < cut && m.cmds.size() < 120) {
                    c.id = D.nextId++;
                    if (c.st == CmdEv::Running || c.st == CmdEv::Background) c.st = c.st == CmdEv::Background && m.live ? CmdEv::Background : CmdEv::Stopped;
                    m.cmds.push_back(std::move(c));
                }
                if (m.plan.empty() && m.turnStart == 0) m.plan = s->plan;
                std::set<std::string> have;
                for (auto& x : D.made) have.insert(lower(x.path));
                for (auto& x : H.made) if (!have.count(lower(x.path))) { x.sess = m.idx; x.id = D.nextId++; D.made.push_back(x); }
                std::stable_sort(D.made.begin(), D.made.end(), [](const MadeEv& a, const MadeEv& b) { return a.ts > b.ts; });
                D.version++;
            });
        }
        if (!hwnd) doMerges(); else SetEvent(wake);
    }
    historyDone = true;
    news();
    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
}

// ------------------------------------------------------- waiting for changes

struct Watch {
    HANDLE dir = INVALID_HANDLE_VALUE;
    // always there, also for a folder that is not watched: waiting on a missing one fails at once, over and over
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    OVERLAPPED ov{};
    bool sub = false, armed = false;
    DWORD what = 0;
    std::string root;
    std::vector<DWORD> buf;
    void open(const std::string& r, bool s, DWORD w, size_t bytes) {
        root = r; sub = s; what = w;
        buf.resize(bytes / 4);
        dir = CreateFileW(W(r).c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        arm();
    }
    void arm() {
        armed = false;
        ResetEvent(ev);
        if (dir == INVALID_HANDLE_VALUE) return;
        ov = OVERLAPPED{};
        ov.hEvent = ev;
        armed = ReadDirectoryChangesW(dir, buf.data(), (DWORD)buf.size() * 4, sub, what, nullptr, &ov, nullptr);
    }
    void close() {
        if (dir == INVALID_HANDLE_VALUE) return;
        if (armed) { CancelIo(dir); DWORD n; GetOverlappedResult(dir, &ov, &n, TRUE); }
        CloseHandle(dir);
        dir = INVALID_HANDLE_VALUE;
        armed = false;
        ResetEvent(ev);
    }
    // false when too much happened to be listed one by one
    template <class F> bool take(F f) {
        DWORD n = 0;
        bool ok = GetOverlappedResult(dir, &ov, &n, FALSE) && n;
        std::vector<std::string> names;
        if (ok) for (char* p = (char*)buf.data();;) {
            auto* e = (FILE_NOTIFY_INFORMATION*)p;
            names.push_back(U8(std::wstring_view(e->FileName, e->FileNameLength / 2)));
            if (!e->NextEntryOffset) break;
            p += e->NextEntryOffset;
        }
        arm();
        for (auto& x : names) f(x);
        return ok;
    }
};

static bool isSession(const std::string& rel) {   // project\id.jsonl or project\id\subagents\...\agent-x.jsonl
    if (!endsWith(rel, ".jsonl")) return false;
    return std::count(rel.begin(), rel.end(), '\\') == 1 || has(rel, "\\subagents\\");
}
static void readAll() {
    D.refreshPc();
    D.loadToday();
    D.refreshLive();
    size_t n = D.ss.size();
    for (int round = 0; round < 2; round++) for (size_t i = 0; i < n; i++) if (D.ss[i]->live == (round == 0)) D.readNew(*D.ss[i], round == 0 ? firstLive : firstOther);
}
static void worker() {
    readAll();
    ready = true;
    news();
    std::thread hist(history);
    Watch w[4];
    const DWORD FW = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE;
    auto openAll = [&] {
        w[0].open(D.projects, true, FW, 64 << 10);
        w[1].open(D.liveDir, false, FW, 8 << 10);
        const DWORD NAMES = FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_FILE_NAME;
        if (!D.busyPath.empty()) w[2].open(parentDir(D.busyPath), false, NAMES, 4 << 10);
        if (!D.flagPath.empty()) w[3].open(parentDir(D.flagPath), false, NAMES, 4 << 10);
    };
    openAll();
    std::set<std::string> dirty;
    bool live = false, pc = false;
    i64 first = 0, lastOut = 0;
    while (!quitting) {
        HANDLE h[5] = {wake, w[0].ev, w[1].ev, w[2].ev, w[3].ev};
        bool any = !dirty.empty() || live || pc;
        DWORD wait = any ? 120 : INFINITE;
        if (!any && wantOutput) {
            bool run = false;
            std::lock_guard<std::mutex> l(D.mx);
            for (auto& s : D.ss) if (s->live) for (auto& c : s->cmds) run |= c.st == CmdEv::Running || c.st == CmdEv::Background;
            if (run) wait = 2000;
        }
        DWORD r = WaitForMultipleObjects(5, h, FALSE, wait);
        if (quitting) break;
        if (r == WAIT_FAILED) { Sleep(1000); continue; }
        if (r == WAIT_OBJECT_0) {
            if (paused) {
                // minimised: stop listening altogether until the window is back
                for (auto& x : w) x.close();
                while (paused && !quitting) WaitForSingleObject(wake, INFINITE);
                if (quitting) break;
                openAll();
                readAll();
                dirty.clear();
                news();
            }
            if (doMerges()) news();
            continue;
        }
        if (r >= WAIT_OBJECT_0 + 1 && r <= WAIT_OBJECT_0 + 4) {
            if (!any) first = nowMs();
            for (int i = 0; i < 4; i++) {
                if (WaitForSingleObject(w[i].ev, 0) != WAIT_OBJECT_0) continue;
                if (i == 0) {
                    if (!w[0].take([&](const std::string& n) { if (isSession(n)) dirty.insert(D.projects + "\\" + n); }))
                        for (auto& s : D.ss) dirty.insert(s->file);
                } else if (i == 1) w[1].take([&](const std::string& n) { if (endsWith(n, ".json")) live = true; });
                else w[i].take([&](const std::string&) { pc = true; });
            }
            if (nowMs() - first < 250) continue;   // gather what comes together
        }
        if (!dirty.empty() || live || pc) {
            u64 v = D.version;
            if (pc) D.refreshPc();
            if (live) D.refreshLive();
            auto todo = std::move(dirty);
            dirty.clear();
            live = pc = false;
            for (auto& f : todo) {
                Sess* s = D.byFile(f);
                if (!s) { std::lock_guard<std::mutex> l(D.mx); s = D.addFile(f); }
                if (s) D.readNew(*s, firstOther);
            }
            if (D.version != v) news();
            v = D.version;
            D.doLater();
            if (D.version != v) news();
            first = 0;
        }
        if (wantOutput && nowMs() - lastOut > 1500) {
            u64 v = D.version;
            D.readOutputs(true);
            lastOut = nowMs();
            if (D.version != v) news();
        }
    }
    for (auto& x : w) x.close();
    hist.join();
}

// ---------------------------------------------------------------- previews

struct Prev {
    enum S : char { Wanted, Ready, Bad } st = Wanted;
    Image im;
    ID2D1Bitmap* bmp = nullptr;
    std::string why;
    double sec = 0;
    std::vector<float> shape;
    std::shared_ptr<Mesh> mesh;
    u64 used = 0;
    i64 at = 0;          // when it was tried
    int tries = 0;
};
static std::map<std::string, Prev> prevs;     // small ones, by path and time
static Prev full;                             // the big one
static std::string fullKey;
struct PJob { std::string key, path; MadeKind kind; bool big; u64 size; };
static std::deque<PJob> pjobs;
static std::mutex pmx;
static std::condition_variable pcv;
static u64 pclock_ = 0, drawStart = 0;     // what is on screen now was used after drawStart

static void previewWorker() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    for (;;) {
        PJob j;
        {
            Quick q(THREAD_PRIORITY_LOWEST);
            std::unique_lock<std::mutex> l(pmx);
            pcv.wait(l, [] { return quitting || (!pjobs.empty() && !paused); });
            if (quitting) return;
            // the big one first, then what is on screen from the top down;
            // what has been scrolled past is dropped
            auto rank = [](const PJob& x) { return x.big ? 0 : prevs[x.key].used; };
            for (size_t i = 0; i < pjobs.size();) {
                if (!pjobs[i].big && rank(pjobs[i]) <= drawStart) { prevs.erase(pjobs[i].key); pjobs.erase(pjobs.begin() + i); }
                else i++;
            }
            if (pjobs.empty()) continue;
            size_t best = 0;
            for (size_t i = 1; i < pjobs.size(); i++) if (rank(pjobs[i]) < rank(pjobs[best])) best = i;
            j = pjobs[best];
            pjobs.erase(pjobs.begin() + best);
        }
        Prev p;
        bool ok = false;
        std::string e = extOf(j.path);
        for (int tryNo = 0; tryNo < 2 && !ok; tryNo++) {
            if (tryNo) Sleep(700);          // it may still be being written
            if (j.kind == MPic) { ok = loadPicture(j.path, j.big ? 2600 : 420, p.im); p.why = "This picture cannot be shown."; }
            else if (j.kind == MClip) { ok = clipFrame(j.path, j.big ? 1280 : 420, p.im, &p.sec); p.why = "No picture from this clip."; }
            else if (j.kind == MSound) {
                if (e == "mid" || e == "midi") { p.why = "Notes (MIDI)"; break; }
                ok = soundShape(j.path, j.big ? 600 : 90, p.shape, &p.sec);
                p.why = "Sound";
            } else if (j.kind == MModel) {
                if (!j.big && j.size > (30u << 20)) { p.why = "Big model. Click to load it."; break; }
                auto m = loadMesh(j.path);
                ok = m->error.empty();
                p.why = m->error;
                if (ok && j.big) p.mesh = m;
                if (ok && !j.big) drawMesh(*m, 400, 240, 0.6f, 0.32f, 1.f, true, p.im);
                if (!ok && !has(p.why, "finished")) break;
            }
        }
        p.st = ok ? Prev::Ready : Prev::Bad;
        {
            Quick q(THREAD_PRIORITY_LOWEST);
            std::lock_guard<std::mutex> l(pmx);
            if (j.big) { if (fullKey == j.key) { ID2D1Bitmap* old = full.bmp; full = std::move(p); full.bmp = nullptr; if (old) old->Release(); } }
            else { auto& q = prevs[j.key]; p.used = q.used; p.at = nowMs(); p.tries = q.tries + 1; if (q.bmp) q.bmp->Release(); q = std::move(p); }
        }
        if (hwnd) PostMessageW(hwnd, WM_MEDIA, 0, 0);
    }
}
static std::string pkey(const MadeEv& m) { return m.path + "|" + std::to_string(m.ts); }
static Prev* prevFor(const MadeEv& m) {      // with pmx held
    auto k = pkey(m);
    auto it = prevs.find(k);
    if (it == prevs.end()) {
        prevs[k].used = ++pclock_;
        pjobs.push_front({k, m.path, m.kind, false, m.size});
        pcv.notify_one();
        while (prevs.size() > 90) {
            auto o = prevs.end();
            for (auto i = prevs.begin(); i != prevs.end(); ++i) if (i->second.st != Prev::Wanted && (o == prevs.end() || i->second.used < o->second.used)) o = i;
            if (o == prevs.end()) break;
            if (o->second.bmp) o->second.bmp->Release();
            prevs.erase(o);
        }
        return &prevs[k];
    }
    Prev& p = it->second;
    p.used = ++pclock_;
    // it was perhaps not finished: try again a few times, further and further apart
    if (p.st == Prev::Bad && p.tries < 6 && m.kind != MModel && nowMs() - p.at > 8000ll * p.tries) {
        p.at = nowMs();
        pjobs.push_back({k, m.path, m.kind, false, m.size});
        pcv.notify_one();
    }
    return &p;
}

// ------------------------------------------------------------------ window

enum Fmt { F28, F20, F17, F17B, F15, F15B, F13, MONO, FN };
static ID2D1Factory* fac;
static IDWriteFactory* dw;
static IDWriteTextFormat* fm[FN];
static ID2D1RenderTarget* rt;
static ID2D1DCRenderTarget* drt;
static ID2D1SolidColorBrush* br;
static float zoomF = 1, dpiF = 1, WW = 0, HH = 0;
static float mouseX = -1, mouseY = -1;
static bool stats = false;
static std::string openFirst;     // a file to show at the start
static int drawings = 0;
static i64 lastDraw = 0;
static double drawMs = 0, drawMax = 0;

struct Hit { R r; std::function<void()> f; };
static std::vector<Hit> hits;
static R clipNow;
static int sel = -1, tab = 4, madeFilter = -1;
static float scrollY[6] = {}, sideScroll = 0, contentH = 0, viewH = 0, sideH = 0;
static R viewR, sideR;
static u64 anchorId = 0;
static float anchorDy = 0;
static bool scrolled = false;
static bool viewing = false;
static MadeEv viewIt;
static std::vector<MadeEv> viewList;
static float yaw = 0.6f, pitch = 0.32f, vzoom = 1, panX = 0, panY = 0;
static bool dragging = false, meshDirty = true;
static POINT dragAt;
static Player* player;
static HWND videoWnd;
static R playBar;
// What moves at the moment. Only this part of the window is drawn again for it.
static R animR, viewAll;
static bool animOn = false, onlyAnim = false, still = false;
static void moving(R r) {
    r = rc(std::max(r.left, viewAll.left), std::max(r.top, viewAll.top), std::min(r.right, viewAll.right), std::min(r.bottom, viewAll.bottom));
    if (r.right <= r.left || r.bottom <= r.top) return;
    animR = animOn ? rc(std::min(r.left, animR.left), std::min(r.top, animR.top), std::max(r.right, animR.right), std::max(r.bottom, animR.bottom)) : r;
    animOn = true;
}
// the drawing page
static u64 artPick = 0, artMeshId = 0, artMeshVer = 0;
static int artShown = -1;
static Prev artView;
static Mesh artMesh;
static R artR;
static bool artSolid = false, artDrag = false, artDirty = true;
static float artYaw = 0.6f, artPitch = 0.32f, artZoom = 1;

static ID2D1SolidColorBrush* ink(Col c) { br->SetColor(D2D1::ColorF(c.r, c.g, c.b, c.a)); return br; }
static void box(R r, Col c, float rad = 0) {
    if (rad > 0) rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), ink(c));
    else rt->FillRectangle(r, ink(c));
}
static void frame(R r, Col c, float rad = 8) {
    rt->DrawRoundedRectangle(D2D1::RoundedRect(rc(r.left + .5f, r.top + .5f, r.right - .5f, r.bottom - .5f), rad, rad), ink(c), 1);
}
static void text(const std::string& s, R r, Fmt f, Col c, int al = 0) {
    if (s.empty() || r.right <= r.left) return;
    std::wstring w = W(s);
    fm[f]->SetTextAlignment(al == 0 ? DWRITE_TEXT_ALIGNMENT_LEADING : al == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_TRAILING);
    rt->DrawTextW(w.c_str(), (UINT32)w.size(), fm[f], r, ink(c), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
static float widthOf(const std::string& s, Fmt f) {
    std::wstring w = W(s);
    IDWriteTextLayout* l = nullptr;
    if (FAILED(dw->CreateTextLayout(w.c_str(), (UINT32)w.size(), fm[f], 4000, 100, &l))) return 0;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    l->Release();
    return m.widthIncludingTrailingWhitespace;
}
// Several lines, cut with dots after maxLines. Returns the height used.
static float para(const std::string& s, float x, float y, float w, Fmt f, Col c, int maxLines, bool draw = true) {
    if (s.empty()) return 0;
    std::wstring t = W(s);
    IDWriteTextLayout* l = nullptr;
    if (FAILED(dw->CreateTextLayout(t.c_str(), (UINT32)t.size(), fm[f], std::max(20.f, w), 4000, &l))) return 0;
    l->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    l->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    l->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK);
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    if ((int)m.lineCount > maxLines) {
        std::vector<DWRITE_LINE_METRICS> lm(m.lineCount);
        UINT32 n = 0;
        l->GetLineMetrics(lm.data(), m.lineCount, &n);
        float h = 0;
        UINT32 ch = 0;
        for (int i = 0; i < maxLines; i++) { h += lm[i].height; ch += lm[i].length; }
        std::wstring cut = t.substr(0, ch > 3 ? ch - 3 : ch);
        while (!cut.empty() && cut.back() <= 32) cut.pop_back();
        l->Release();
        cut += L"\x2026";
        dw->CreateTextLayout(cut.c_str(), (UINT32)cut.size(), fm[f], std::max(20.f, w), 4000, &l);
        l->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        l->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        l->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK);
        m.height = h;
    }
    if (draw) rt->DrawTextLayout({x, y}, l, ink(c), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    l->Release();
    return m.height;
}
static bool in(R r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }
static bool hot(R r) { return in(r, mouseX, mouseY) && in(clipNow, mouseX, mouseY); }
static void hit(R r, std::function<void()> f) {
    r.left = std::max(r.left, clipNow.left); r.top = std::max(r.top, clipNow.top);
    r.right = std::min(r.right, clipNow.right); r.bottom = std::min(r.bottom, clipNow.bottom);
    if (r.right > r.left && r.bottom > r.top) hits.push_back({r, std::move(f)});
}
static void clip(R r) { clipNow = r; rt->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_ALIASED); }
static void unclip() { rt->PopAxisAlignedClip(); clipNow = rc(0, 0, WW, HH); }
static float button(const std::string& s, float x, float y, bool on, std::function<void()> f, float h = 38) {
    float w = widthOf(s, F15B) + 32;
    R r = rc(x, y, x + w, y + h);
    box(r, on ? c8(58, 58, 66) : hot(r) ? c8(44, 44, 50) : BG2, 9);
    text(s, r, F15B, on ? TEXT : hot(r) ? TEXT : DIM, 1);
    hit(r, std::move(f));
    return w;
}
static ID2D1Bitmap* bitmap(Prev& p) {
    if (!p.bmp && p.im.w && rt) {
        rt->CreateBitmap(D2D1::SizeU(p.im.w, p.im.h), p.im.px.data(), p.im.w * 4,
                         D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &p.bmp);
    }
    return p.bmp;
}
static void dropBitmaps() {
    std::lock_guard<std::mutex> l(pmx);
    for (auto& p : prevs) if (p.second.bmp) { p.second.bmp->Release(); p.second.bmp = nullptr; }
    if (full.bmp) { full.bmp->Release(); full.bmp = nullptr; }
}

static std::string took(i64 ms) {
    if (ms < 1000) return "under a second";
    i64 s = ms / 1000;
    if (s < 60) return std::to_string(s) + (s == 1 ? " second" : " seconds");
    if (s < 3600) return std::to_string(s / 60) + " min " + (s % 60 ? std::to_string(s % 60) + " s" : "");
    return std::to_string(s / 3600) + " h " + std::to_string(s / 60 % 60) + " min";
}
static std::string sizeText(u64 b) {
    char t[32];
    if (b < 1000000) snprintf(t, sizeof t, "%d KB", (int)((b + 1023) / 1024)); else snprintf(t, sizeof t, "%.1f MB", b / 1048576.0);
    return t;
}
static std::string lenText(double s) { char t[32]; snprintf(t, sizeof t, "%d:%02d", (int)s / 60, (int)s % 60); return t; }
static const char* kindName(MadeKind k) { return k == MPic ? "Picture" : k == MModel ? "3D model" : k == MClip ? "Clip" : k == MSound ? "Sound" : "File"; }
static Col kindCol(MadeKind k) { return k == MPic ? BLUE : k == MModel ? VIOLET : k == MClip ? WARNC : OKC; }
static Col moodCol(Mood m) { return m == Working ? OKC : m == WaitsPc || m == WaitsJob ? WARNC : m == WaitsYou ? BLUE : FAINT; }
static std::string nameOf(const Sess& s) { return s.name.empty() ? "Session in " + D.projectOf(s) : s.name; }
static const Sess& topOf(const Sess& s) { return s.parent >= 0 ? *D.ss[s.parent] : s; }
static bool mine(const Sess& s) { return sel < 0 || s.idx == sel || s.parent == sel; }

static void redraw() { if (hwnd) InvalidateRect(hwnd, nullptr, FALSE); }
static void pick(int i) { sel = i; std::fill(scrollY, scrollY + 6, 0.f); anchorId = 0; redraw(); }
static void setTab(int t) { tab = t; anchorId = 0; wantOutput = tab == 1 && !paused; SetEvent(wake); redraw(); }

static void closeView() {
    viewing = false;
    if (player) { playerClose(player); player = nullptr; KillTimer(hwnd, 7); }
    if (videoWnd) { DestroyWindow(videoWnd); videoWnd = nullptr; }
    std::lock_guard<std::mutex> l(pmx);
    fullKey.clear();
    if (full.bmp) full.bmp->Release();
    full = Prev();
    redraw();
}
static void openView(const MadeEv& m) {
    closeView();
    viewing = true;
    viewIt = m;
    yaw = 0.6f; pitch = 0.32f; vzoom = 1; panX = panY = 0;
    meshDirty = true;
    std::lock_guard<std::mutex> l(pmx);
    fullKey = pkey(m);
    pjobs.push_front({fullKey, m.path, m.kind, true, m.size});
    pcv.notify_one();
    redraw();
}
static void stepView(int d) {
    for (size_t i = 0; i < viewList.size(); i++) if (viewList[i].id == viewIt.id) {
        i64 k = (i64)i + d;
        if (k >= 0 && k < (i64)viewList.size()) { MadeEv m = viewList[(size_t)k]; openView(m); }
        return;
    }
}

// one picture tile
static void tile(const MadeEv& m, R r, bool showSess) {
    bool h = hot(r);
    box(r, h ? c8(36, 36, 41) : BG1, 10);
    R p = rc(r.left + 8, r.top + 8, r.right - 8, r.bottom - 58);
    box(p, c8(15, 15, 17), 6);
    std::lock_guard<std::mutex> l(pmx);
    Prev* v = prevFor(m);
    float pw = p.right - p.left, ph = p.bottom - p.top;
    if (v->st == Prev::Ready && m.kind != MSound) {
        if (ID2D1Bitmap* b = bitmap(*v)) {
            float k = std::min(pw / v->im.w, ph / v->im.h);
            bool px = k >= 2;
            if (px) k = floorf(k);
            float w = v->im.w * k, hh = v->im.h * k, x = floorf((p.left + p.right - w) / 2), y = floorf((p.top + p.bottom - hh) / 2);
            rt->DrawBitmap(b, rc(x, y, x + w, y + hh), 1, px ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
    } else if (v->st == Prev::Ready) {
        float n = (float)v->shape.size(), st = (pw - 20) / n;
        for (size_t i = 0; i < v->shape.size(); i++) {
            float a = std::max(1.f, v->shape[i] * (ph / 2 - 12)), x = p.left + 10 + i * st;
            box(rc(x, (p.top + p.bottom) / 2 - a, x + std::max(1.f, st - 1), (p.top + p.bottom) / 2 + a), c8(110, 205, 150));
        }
    } else text(v->st == Prev::Wanted ? "" : v->why, rc(p.left + 10, p.top, p.right - 10, p.bottom), F13, DIM, 1);
    std::string kn = kindName(m.kind);
    if (v->sec > 0) kn += "  " + lenText(v->sec);
    if (m.kind != MPic) {
        float w = widthOf(kn, F13) + 16;
        R k = rc(p.left + 6, p.bottom - 28, p.left + 6 + w, p.bottom - 6);
        box(k, c8(0, 0, 0, 0.72f), 5);
        text(kn, k, F13, kindCol(m.kind), 1);
    }
    text(m.file, rc(r.left + 12, r.bottom - 52, r.right - 12, r.bottom - 30), F15B, TEXT);
    std::string sub = clockText(m.ts);
    if (showSess) sub += "  \xC2\xB7  " + nameOf(*D.ss[m.sess]);
    text(sub, rc(r.left + 12, r.bottom - 31, r.right - 12, r.bottom - 8), F13, DIM);
    if (h) frame(r, c8(90, 90, 100), 10);
    MadeEv c = m;
    hit(r, [c] { openView(c); });
}

static std::vector<const MadeEv*> madeList(int filter) {
    std::vector<const MadeEv*> v;
    i64 mid = midnightMs();
    for (auto& m : D.made) if ((sel < 0 || m.sess == sel) && (filter < 0 || m.kind == filter) && m.ts >= mid) v.push_back(&m);
    return v;
}

// Keeps what is being read in place when something new arrives above it.
struct Flow {
    float y, top, x0, x1;
    u64 firstId = 0;
    float firstDy = 0;
    float base;
    explicit Flow(R r) : top(r.top), x0(r.left), x1(r.right) { base = y = r.top - scrollY[tab]; }
    bool seen(u64 id, float h) {
        if (!firstId && y + h > top) { firstId = id; firstDy = top - y; }
        return y + h > top && y < clipNow.bottom;
    }
};

struct CodeRow { const CodeEv* e; const Sess* s; };
static float codeH(const CodeEv& e) {
    int n = (int)e.lines.size(), lim = e.open ? n : e.script ? 9 : 26;
    float h = 62;
    if (n) h += std::min(n, lim) * 22.f + 10;
    if (n > lim || (e.open && n > (e.script ? 9 : 26))) h += 34;
    if (!e.note.empty() && !e.script) h += 28;
    return h;
}
static void codeCard(const CodeEv& e, const Sess& s, float x0, float x1, float y, float h) {
    R r = rc(x0, y, x1, y + h);
    box(r, BG1, 10);
    float x = x0 + 18;
    Col vc = e.script ? VIOLET : e.verb == "New file" || e.verb == "Written" ? OKC : e.verb == "Tried to change" ? RED : BLUE;
    text(e.verb, rc(x, y + 8, x1, y + 34), F15B, vc);
    x += widthOf(e.verb, F15B) + 12;
    float right = x1 - 18;
    std::string t = clockText(e.ts);
    text(t, rc(right - 80, y + 8, right, y + 34), F15, DIM, 2);
    right -= widthOf(t, F15) + 18;
    if (e.del) { std::string d = "\xE2\x88\x92" + std::to_string(e.del); text(d, rc(right - 90, y + 8, right, y + 34), F15B, c8(255, 120, 126), 2); right -= widthOf(d, F15B) + 12; }
    if (e.add) { std::string d = "+" + std::to_string(e.add); text(d, rc(right - 90, y + 8, right, y + 34), F15B, OKC, 2); right -= widthOf(d, F15B) + 12; }
    text(e.script && !e.note.empty() ? e.note : e.file, rc(x, y + 6, right, y + 34), F17B, TEXT);
    std::string sub = sel < 0 ? nameOf(topOf(s)) : "";
    if (e.helper) sub += sub.empty() ? "by a helper" : "  (a helper)";
    std::string dir = e.script ? e.file : parentDir(e.path);
    // inside the session's own folder the short way is enough
    if (const std::string& own = s.cwd; !e.script && !own.empty() && startsWith(lower(dir), lower(own))) {
        if (dir.size() == own.size()) dir = fileName(own);
        else if (dir[own.size()] == '\\') dir = fileName(own) + dir.substr(own.size());
    }
    if (!dir.empty()) sub += (sub.empty() ? "" : "   \xC2\xB7   ") + dir;
    text(sub, rc(x0 + 18, y + 32, x1 - 18, y + 54), F13, DIM);
    y += 62;
    int n = (int)e.lines.size(), base = e.script ? 9 : 26, lim = e.open ? n : base;
    int shownN = std::min(n, lim);
    // New code is written out letter by letter: at least 400 a second, four seconds at most.
    i64 left = -1;
    if (D.typing && !still && e.born && nowMs() - e.born < 4000 && !e.open) {
        i64 all = 0, gone = nowMs() - e.born;
        for (int i = 0; i < shownN; i++) if (e.lines[i].k == '+' || e.script) all += (i64)e.lines[i].t.size() + 1;
        left = gone * std::max<i64>(400, all * 10 / 38) / 1000;
        if (left >= all) left = -1; else moving(r);
    }
    int from = std::max(0, (int)((clipNow.top - y) / 22)), to = std::min(shownN, (int)((clipNow.bottom - y) / 22) + 1);
    if (left >= 0) for (int i = 0; i < from; i++) if (e.lines[i].k == '+' || e.script) left = std::max<i64>(0, left - (i64)e.lines[i].t.size() - 1);
    bool typed = left >= 0;
    for (int i = from; i < to; i++) {
        auto& l = e.lines[i];
        float ly = y + i * 22;
        if (typed && (l.k == '+' || e.script)) {
            if (left <= 0) continue;
            if (left <= (i64)l.t.size()) {
                std::string part = cutUtf8(l.t, (size_t)left);
                left = 0;
                if (!e.script) box(rc(x0 + 10, ly, x1 - 10, ly + 22), ADDBG);
                text(part, rc(x0 + 82, ly, x1 - 14, ly + 22), MONO, e.script ? c8(212, 206, 226) : ADDT);
                float cx = x0 + 83 + (part.empty() ? 0 : widthOf(part, MONO));
                if (cx < x1 - 16) box(rc(cx, ly + 3, cx + 8, ly + 19), TEXT);
                continue;
            }
            left -= (i64)l.t.size() + 1;
        }
        R lr = rc(x0 + 10, ly, x1 - 10, ly + 22);
        if (l.k == '+' && !e.script) box(lr, ADDBG);
        else if (l.k == '-') box(lr, DELBG);
        if (l.k == '@') { box(rc(x0 + 74, ly + 10, x1 - 18, ly + 11), LINE); continue; }
        if (l.no) text(std::to_string(l.no), rc(x0 + 10, ly, x0 + 58, ly + 22), F13, FAINT, 2);
        if (!e.script && l.k != ' ') text(l.k == '+' ? "+" : "\xE2\x88\x92", rc(x0 + 62, ly, x0 + 76, ly + 22), MONO, l.k == '+' ? OKC : c8(255, 120, 126), 1);
        text(l.t, rc(x0 + 82, ly, x1 - 14, ly + 22), MONO, e.script ? c8(212, 206, 226) : l.k == '+' ? ADDT : l.k == '-' ? DELT : c8(176, 176, 186));
    }
    if (n) y += shownN * 22 + 10;
    if (n > base) {
        R b = rc(x0 + 10, y - 4, x1 - 10, y + 26);
        text(e.open ? "Show less" : "Show all " + std::to_string(n) + " lines", rc(x0 + 82, y - 4, x1, y + 26), F15B, hot(b) ? TEXT : BLUE);
        u64 id = e.id;
        hit(b, [id] { std::lock_guard<std::mutex> l(D.mx); for (auto& q : D.ss) for (auto& c : q->code) if (c.id == id) c.open = !c.open; redraw(); });
        y += 34;
    }
    if (!e.note.empty() && !e.script) text(e.note, rc(x0 + 18, y - 4, x1 - 18, y + 20), F13, DIM);
}

static void drawCode(R v) {
    std::vector<CodeRow> rows;
    for (auto& s : D.ss) if (mine(*s)) for (auto& e : s->code) rows.push_back({&e, s.get()});
    std::stable_sort(rows.begin(), rows.end(), [](const CodeRow& a, const CodeRow& b) { return a.e->ts > b.e->ts; });
    if (sel < 0 && rows.size() > 160) rows.resize(160);
    if (!scrolled && scrollY[0] > 4 && anchorId) {
        float y = 0;
        for (auto& r : rows) { if (r.e->id == anchorId) { scrollY[0] = y + anchorDy; break; } y += codeH(*r.e) + 14; }
    }
    Flow f(v);
    for (auto& r : rows) {
        float h = codeH(*r.e);
        if (f.seen(r.e->id, h)) codeCard(*r.e, *r.s, f.x0, f.x1, f.y, h);
        f.y += h + 14;
    }
    if (rows.empty()) text(ready ? "No code written here yet today." : "Looking at what Claude is doing\xE2\x80\xA6", rc(v.left, v.top + 40, v.right, v.top + 80), F17, DIM, 1);
    contentH = f.y - f.base;
    anchorId = f.firstId; anchorDy = f.firstDy;
}

struct CmdRow { const CmdEv* e; const Sess* s; };
static int countLines(const std::string& s) { return s.empty() ? 0 : 1 + (int)std::count(s.begin(), s.end(), '\n'); }
static float cmdH(const CmdEv& e, float w) {
    float h = 62;
    int n = countLines(e.out), lim = e.open ? 60 : e.st == CmdEv::Running || e.st == CmdEv::Background ? 10 : 4;
    if (e.open) h += para(cutUtf8(e.raw, 6000), 0, 0, w - 36, MONO, DIM, 60, false) + 34;
    if (n) h += std::min(n, lim) * 21.f + 12;
    return h;
}
static void drawCmds(R v) {
    std::vector<CmdRow> rows;
    for (auto& s : D.ss) if (mine(*s)) for (auto& e : s->cmds) rows.push_back({&e, s.get()});
    auto on = [](const CmdEv* e) { return e->st == CmdEv::Running; };
    std::stable_sort(rows.begin(), rows.end(), [&](const CmdRow& a, const CmdRow& b) { return on(a.e) != on(b.e) ? on(a.e) : a.e->ts > b.e->ts; });
    if (rows.size() > 200) rows.resize(200);
    float w = v.right - v.left;
    if (!scrolled && scrollY[1] > 4 && anchorId) {
        float y = 0;
        for (auto& r : rows) { if (r.e->id == anchorId) { scrollY[1] = y + anchorDy; break; } y += cmdH(*r.e, w) + 12; }
    }
    Flow f(v);
    for (auto& r : rows) {
        const CmdEv& e = *r.e;
        float h = cmdH(e, w), y = f.y;
        if (f.seen(e.id, h)) {
            R q = rc(f.x0, y, f.x1, y + h), head = rc(f.x0, y, f.x1, y + 60);
            box(q, hot(head) ? c8(26, 26, 30) : BG1, 10);
            static const char* N[] = {"Running", "Done", "Did not work", "Running in the background", "Stopped"};
            Col c = e.st == CmdEv::Running || e.st == CmdEv::Background ? OKC : e.st == CmdEv::Failed ? c8(255, 120, 126) : e.st == CmdEv::Stopped ? WARNC : DIM;
            float rx = f.x1 - 18;
            std::string t = clockText(e.ts);
            text(t, rc(rx - 80, y + 8, rx, y + 34), F15, DIM, 2);
            rx -= widthOf(t, F15) + 18;
            text(N[e.st], rc(rx - 260, y + 8, rx, y + 34), F15B, c, 2);
            rx -= widthOf(N[e.st], F15B) + 16;
            text(e.desc, rc(f.x0 + 18, y + 6, rx, y + 34), F17B, TEXT);
            std::string sub = sel < 0 ? nameOf(topOf(*r.s)) + "   \xC2\xB7   " : "";
            if (e.helper) sub += "a helper   \xC2\xB7   ";
            if (e.end > e.ts) sub += "took " + took(e.end - e.ts) + "   \xC2\xB7   ";
            sub += e.open ? "click to close" : "click to see the exact command";
            text(sub, rc(f.x0 + 18, y + 32, f.x1 - 18, y + 54), F13, DIM);
            y += 62;
            if (e.open) {
                text("The exact command", rc(f.x0 + 18, y, f.x1, y + 20), F13, FAINT);
                y += 22 + para(cutUtf8(e.raw, 6000), f.x0 + 18, y + 22, w - 36, MONO, c8(200, 196, 214), 60) + 12;
            }
            int n = countLines(e.out), lim = e.open ? 60 : e.st == CmdEv::Running || e.st == CmdEv::Background ? 10 : 4, k = std::min(n, lim);
            if (n) {
                box(rc(f.x0 + 10, y, f.x1 - 10, y + k * 21 + 4), c8(14, 14, 16), 6);
                size_t p = 0;
                for (int i = 0; i < n - k; i++) p = e.out.find('\n', p) + 1;
                for (int i = 0; i < k; i++) {
                    size_t z = std::min(e.out.find('\n', p), e.out.size());
                    if (y + i * 21 < v.bottom && y + i * 21 + 21 > v.top) text(cutUtf8(std::string_view(e.out).substr(p, z - p), 300), rc(f.x0 + 20, y + 2 + i * 21, f.x1 - 18, y + 23 + i * 21), MONO, c8(186, 186, 196));
                    p = z + 1;
                }
            }
            u64 id = e.id;
            hit(head, [id] { std::lock_guard<std::mutex> l(D.mx); for (auto& s : D.ss) for (auto& c2 : s->cmds) if (c2.id == id) c2.open = !c2.open; redraw(); });
        }
        f.y += h + 12;
    }
    if (rows.empty()) text("Nothing has run here yet today.", rc(v.left, v.top + 40, v.right, v.top + 80), F17, DIM, 1);
    contentH = f.y - f.base;
    anchorId = f.firstId; anchorDy = f.firstDy;
}

static void drawMade(R v) {
    float x = v.left;
    static const char* N[] = {"All", "Pictures", "3D models", "Clips", "Sounds"};
    int cnt[5] = {};
    for (auto* m : madeList(-1)) { cnt[0]++; if (m->kind < 4) cnt[m->kind + 1]++; }
    for (int i = 0; i < 5; i++) {
        int k = i - 1;
        x += button(std::string(N[i]) + "  " + std::to_string(cnt[i]), x, v.top, madeFilter == k, [k] { madeFilter = k; scrollY[2] = 0; redraw(); }, 36) + 8;
    }
    v.top += 50;
    unclip();
    clip(v);
    auto l = madeList(madeFilter);
    viewList.clear();
    for (auto* m : l) viewList.push_back(*m);
    float w = v.right - v.left;
    int cols = std::max(1, (int)((w + 14) / 310));
    float tw = (w - (cols - 1) * 14) / cols, th = tw * 0.62f + 58;
    float y = v.top - scrollY[2];
    for (size_t i = 0; i < l.size(); i++) {
        float ty = y + (i / cols) * (th + 14), tx = v.left + (i % cols) * (tw + 14);
        if (ty + th > v.top && ty < v.bottom) tile(*l[i], rc(tx, ty, tx + tw, ty + th), sel < 0);
    }
    if (l.empty()) text(historyDone ? "Nothing of this kind was made here today." : "Still looking through today\xE2\x80\xA6", rc(v.left, v.top + 40, v.right, v.top + 80), F17, DIM, 1);
    contentH = ((l.size() + cols - 1) / cols) * (th + 14) + 50;
}

static void drawToday(R v) {
    std::vector<const TimeEv*> rows;
    i64 mid = midnightMs();
    int files = 0, made[4] = {};
    std::set<std::string> fs;
    for (auto& s : D.ss) if (mine(*s)) for (auto& t : s->time) if (t.ts >= mid) {
        rows.push_back(&t);
        if (t.k == TimeEv::File && fs.insert(lower(t.path)).second) files++;
    }
    for (auto* m : madeList(-1)) if (m->kind < 4) made[m->kind]++;
    std::stable_sort(rows.begin(), rows.end(), [](const TimeEv* a, const TimeEv* b) { return a->end > b->end; });
    // code work of one session that belongs together becomes one row
    struct Work { size_t row; i64 end; int files; };
    std::vector<std::pair<const TimeEv*, TimeEv>> out;
    std::map<int, Work> open;
    for (auto* t : rows) {
        auto it = open.find(t->sess);
        if (t->k == TimeEv::File && it != open.end() && it->second.end - t->end < 40 * 60000) {
            TimeEv& g = out[it->second.row].second;
            int& n = it->second.files;
            n++;
            if (n <= 4) g.text += ", " + t->text;
            g.add += t->add; g.del += t->del; g.n = n;
            it->second.end = t->end;
            continue;
        }
        if (t->k == TimeEv::File) { out.push_back({t, *t}); out.back().second.n = 1; open[t->sess] = {out.size() - 1, t->end, 1}; }
        else { out.push_back({t, *t}); if (t->k == TimeEv::Said || t->k == TimeEv::Asked) open.erase(t->sess); }
    }
    float y = v.top - scrollY[3], y0 = y, w = v.right - v.left;
    auto num = [](int n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); };
    std::string sum = num(files, "file changed", "files changed") + "   \xC2\xB7   " + num(made[MPic], "picture", "pictures") + "   \xC2\xB7   " + num(made[MModel], "3D model", "3D models") +
                      "   \xC2\xB7   " + num(made[MClip], "clip", "clips") + "   \xC2\xB7   " + num(made[MSound], "sound", "sounds");
    if (!historyDone) sum += "   (still reading the morning)";
    text(sum, rc(v.left + 4, y, v.right, y + 34), F17B, TEXT);
    y += 48;
    for (auto& o : out) {
        const TimeEv* t = &o.second;
        std::string lab, tx = t->text;
        Col c = DIM;
        Fmt f = F17;
        int ml = 1;
        switch (t->k) {
        case TimeEv::Said: lab = "Finished"; c = OKC; ml = 6; break;
        case TimeEv::Asked: lab = "Asked"; c = BLUE; ml = 2; break;
        case TimeEv::Sent: lab = "Sent to you"; c = WARNC; ml = 3; break;
        case TimeEv::Built: lab = "Built"; c = VIOLET; if (t->n > 1) tx += "  (" + std::to_string(t->n) + " times)"; break;
        case TimeEv::File: lab = "Code"; ml = 2; if (t->n > 4) tx += " and " + std::to_string(t->n - 4) + " more"; if (t->add) tx += "   +" + std::to_string(t->add); if (t->del) tx += "   \xE2\x88\x92" + std::to_string(t->del); break;
        case TimeEv::Made: {
            static const char* P[] = {"pictures", "3D models", "clips", "sounds", "files"};
            lab = kindName(t->mk); c = kindCol(t->mk);
            if (t->n > 1) tx = std::to_string(t->n) + " " + P[t->mk] + ", the newest is " + tx;
            break;
        }
        }
        float tw = w - 236, h;
        // measuring text is the slow part, so sizes are remembered
        static std::unordered_map<std::string, float> sizes;
        std::string key = std::to_string((int)tw) + "|" + tx;
        if (auto it = sizes.find(key); it != sizes.end()) h = it->second;
        else { if (sizes.size() > 3000) sizes.clear(); h = sizes[key] = para(tx, 0, 0, tw, f, TEXT, ml, false); }
        float who = sel < 0 ? 22 : 0;
        float hh = std::max(26.f, h) + who + 14;
        if (y + hh > v.top && y < v.bottom) {
            text(clockText(t->end), rc(v.left + 4, y, v.left + 70, y + 26), F15, DIM);
            box(rc(v.left + 78, y + 9, v.left + 86, y + 17), c, 4);
            text(lab, rc(v.left + 98, y, v.left + 210, y + 26), F15B, c);
            para(tx, v.left + 216, y + 1, tw, f, t->k == TimeEv::File ? c8(200, 200, 208) : TEXT, ml);
            if (who) text(nameOf(topOf(*D.ss[t->sess])), rc(v.left + 216, y + std::max(26.f, h), v.right, y + std::max(26.f, h) + 20), F13, FAINT);
            if (t->k == TimeEv::Made || t->k == TimeEv::Sent) {
                std::string p = lower(t->path);
                for (auto& m : D.made) if (lower(m.path) == p) { MadeEv q = m; hit(rc(v.left, y, v.right, y + hh), [q] { openView(q); }); break; }
            }
        }
        y += hh;
    }
    contentH = y - y0;
}

// Every session of today in every project, the ones at work first.
static std::vector<Sess*> sessionList(int& busy, int& wait) {
    std::vector<Sess*> v;
    i64 mid = midnightMs();
    busy = wait = 0;
    for (auto& s : D.ss) {
        if (s->isHelperFile || (!s->live && s->last < mid)) continue;
        if (!s->live && s->time.empty() && s->cmds.empty()) continue;
        v.push_back(s.get());
        Mood m = D.mood(*s);
        busy += m == Working || m == WaitsPc;
        wait += m == WaitsYou;
    }
    auto ord = [](Mood m) { return m == WaitsPc ? 0 : (int)m; };
    std::stable_sort(v.begin(), v.end(), [&](Sess* a, Sess* b) {
        int x = ord(D.mood(*a)), y = ord(D.mood(*b));
        return x != y ? x < y : x == Earlier ? a->last > b->last : a->idx < b->idx;
    });
    return v;
}
// what a session is doing, or how it ended
static std::string lineOf(const Sess& s, Mood m, i64* since) {
    std::string line = D.sentence(s, since);
    if (m == Earlier) line = s.recap.empty() ? s.said : s.recap;
    if (m == Finished && line == "Finished" && !s.recap.empty()) line = "Finished: " + s.recap;
    return line;
}

// One flat drawing, as far as it has appeared.
static void drawShapes(const Canvas& c, R v, i64 now) {
    float k = std::min((v.right - v.left) / c.w, (v.bottom - v.top) / c.h);
    float ox = (v.left + v.right - c.w * k) / 2, oy = v.top;
    auto col = [](uint32_t x, float a) { Col q = c8(x >> 16 & 255, x >> 8 & 255, x & 255); q.a = a; return q; };
    R page = rc(ox, oy, ox + c.w * k, oy + c.h * k);
    box(page, col(c.bg, 1));
    rt->PushAxisAlignedClip(page, D2D1_ANTIALIAS_MODE_ALIASED);
    D2D1_MATRIX_3X2_F old;
    rt->GetTransform(&old);
    rt->SetTransform(D2D1::Matrix3x2F(k, 0, 0, k, ox, oy) * *D2D1::Matrix3x2F::ReinterpretBaseType(&old));
    static ID2D1StrokeStyle* round;
    if (!round) fac->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND), nullptr, 0, &round);
    for (auto& s : c.shapes) {
        if (now < s.at) continue;
        float t = s.at ? std::min(1.f, (now - s.at + 40) / 250.f) : 1;
        if (s.k == Shape::Rect || s.k == Shape::Ellipse) {
            R r = rc(s.x, s.y, s.x + s.w, s.y + s.h);
            auto el = D2D1::Ellipse(D2D1::Point2F(s.x + s.w / 2, s.y + s.h / 2), s.w / 2, s.h / 2);
            if (s.filled) { if (s.k == Shape::Rect) rt->FillRectangle(r, ink(col(s.fill, t))); else rt->FillEllipse(el, ink(col(s.fill, t))); }
            if (s.line) { if (s.k == Shape::Rect) rt->DrawRectangle(r, ink(col(s.color, t)), s.thick, round); else rt->DrawEllipse(el, ink(col(s.color, t)), s.thick); }
        } else if (s.k == Shape::Text) {
            std::wstring w = W(cutUtf8(s.text, std::max<size_t>(1, (size_t)(s.text.size() * t))));
            IDWriteTextLayout* l = nullptr;
            if (SUCCEEDED(dw->CreateTextLayout(w.c_str(), (UINT32)w.size(), fm[F17], 10000, 1000, &l))) {
                l->SetFontSize(s.size, {0, (UINT32)w.size()});
                l->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                l->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                rt->DrawTextLayout(D2D1::Point2F(s.x, s.y), l, ink(col(s.line ? s.color : s.fill, 1)));
                l->Release();
            }
        } else if (s.filled) {
            ID2D1PathGeometry* g = nullptr;
            ID2D1GeometrySink* k2 = nullptr;
            if (SUCCEEDED(fac->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&k2))) {
                k2->BeginFigure(D2D1::Point2F(s.pts[0].first, s.pts[0].second), D2D1_FIGURE_BEGIN_FILLED);
                for (size_t i = 1; i < s.pts.size(); i++) k2->AddLine(D2D1::Point2F(s.pts[i].first, s.pts[i].second));
                k2->EndFigure(D2D1_FIGURE_END_CLOSED);
                k2->Close();
                rt->FillGeometry(g, ink(col(s.fill, t)));
            }
            if (k2) k2->Release();
            if (g) g->Release();
        }
        if (s.line && !s.pts.empty()) {
            // the pen moves along the line
            auto p = s.pts;
            if (s.k == Shape::Polygon) p.push_back(p[0]);
            float all = 0;
            for (size_t i = 1; i < p.size(); i++) all += hypotf(p[i].first - p[i - 1].first, p[i].second - p[i - 1].second);
            float go = all * t;
            for (size_t i = 1; i < p.size() && go > 0; i++) {
                float d = hypotf(p[i].first - p[i - 1].first, p[i].second - p[i - 1].second), q = d > go ? go / d : 1;
                rt->DrawLine(D2D1::Point2F(p[i - 1].first, p[i - 1].second), D2D1::Point2F(p[i - 1].first + (p[i].first - p[i - 1].first) * q, p[i - 1].second + (p[i].second - p[i - 1].second) * q), ink(col(s.color, 1)), s.thick, round);
                go -= d;
            }
        }
    }
    rt->SetTransform(old);
    rt->PopAxisAlignedClip();
}
static void drawArt(R v) {
    struct Row { const Canvas* c; const Sess* s; };
    std::vector<Row> l;
    for (auto& s : D.ss) if (mine(*s)) for (auto& c : s->art) l.push_back({&c, s.get()});
    std::stable_sort(l.begin(), l.end(), [](const Row& a, const Row& b) { return a.c->ts > b.c->ts; });
    contentH = 0;
    artSolid = false;
    artR = rc(0, 0, 0, 0);
    if (l.empty()) {
        text("Nothing was drawn here today.", rc(v.left, v.top + 40, v.right, v.top + 80), F17, DIM, 1);
        text("Once Claude has the drawing tools of this program, you can watch it draw and build here.", rc(v.left, v.top + 76, v.right, v.top + 110), F15, FAINT, 1);
        return;
    }
    Row now = l[0];
    for (auto& r : l) if (r.c->id == artPick) now = r;
    float x = v.left;
    for (size_t i = 0; i < l.size() && l.size() > 1; i++) {
        std::string t = l[i].c->title.empty() ? clockText(l[i].c->ts) : oneLine(l[i].c->title, 26);
        if (x + widthOf(t, F15B) + 32 > v.right) break;
        u64 id = i ? l[i].c->id : 0;          // the first one always follows the newest
        x += button(t, x, v.top, l[i].c == now.c, [id] { artPick = id; artYaw = 0.6f; artPitch = 0.32f; artZoom = 1; redraw(); }, 36) + 8;
    }
    if (l.size() > 1) v.top += 48;
    const Canvas& c = *now.c;
    std::string sub = clockText(c.ts) + "   \xC2\xB7   " + nameOf(topOf(*now.s)) + "   \xC2\xB7   " + std::to_string(c.shapes.size() + c.parts.size()) + " pieces" + (c.solid ? "   \xC2\xB7   drag to turn, wheel for closer" : "");
    text(c.title.empty() ? "Drawing" : c.title, rc(v.left, v.top, v.right, v.top + 28), F17B, TEXT);
    text(sub, rc(v.left, v.top + 26, v.right, v.top + 50), F13, DIM);
    artR = rc(v.left, v.top + 58, v.right, v.bottom);
    if (artR.bottom - artR.top < 60) return;
    i64 t = still ? c.done : nowMs();
    if (t < c.done) moving(artR);
    if (!c.solid) { drawShapes(c, artR, t); return; }
    artSolid = true;
    int shown = 0;
    for (auto& p : c.parts) shown += t >= p.at;
    float k = dpiF * zoomF;
    int w = std::max(16, (int)((artR.right - artR.left) * k)), h = std::max(16, (int)((artR.bottom - artR.top) * k));
    if (artDirty || artMeshId != c.id || artMeshVer != c.version || artShown != shown || !artView.bmp || artView.im.w != w || artView.im.h != h) {
        if (artMeshId != c.id || artMeshVer != c.version || artShown != shown) partsMesh(c, t, artMesh);
        artMeshId = c.id; artMeshVer = c.version; artShown = shown; artDirty = false;
        if (artView.bmp) { artView.bmp->Release(); artView.bmp = nullptr; }
        drawMesh(artMesh, w, h, artYaw, artPitch, artZoom, !artDrag && t >= c.done, artView.im);
    }
    if (ID2D1Bitmap* b = bitmap(artView)) rt->DrawBitmap(b, artR, 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
}

static void drawOverview(R v) {
    int busy, wait;
    auto all = sessionList(busy, wait);
    if (sel >= 0) std::erase_if(all, [](Sess* s) { return s->idx != sel; });
    float w = v.right - v.left, y = v.top - scrollY[4], y0 = y;
    int cols = sel >= 0 ? 1 : std::max(1, (int)((w + 14) / 460));
    float cw = (w - (cols - 1) * 14) / cols;
    struct Row { std::string head, text; Col c; };
    for (size_t i = 0; i < all.size();) {
        // one line of cards: as tall as the tallest of them
        float tall = 0;
        for (int pass = 0; pass < 2; pass++) for (int c = 0; c < cols && i + c < all.size(); c++) {
            const Sess& s = *all[i + c];
            Mood m = D.mood(s);
            i64 since = 0;
            std::string line = lineOf(s, m, &since);
            std::vector<Row> rows;
            auto hs = D.helpersOf(s);
            for (size_t k = 0; k < hs.size() && k < 4; k++) rows.push_back({"Helper", hs[k]->running.empty() ? "Thinking about the next step" : hs[k]->running.back().sentence, VIOLET});
            if (hs.size() > 4) rows.push_back({"", "and " + std::to_string(hs.size() - 4) + " more helpers", VIOLET});
            int bg = 0;
            for (auto& q : s.cmds) if (q.st == CmdEv::Background && ++bg <= 4) rows.push_back({"In the background", q.desc, WARNC});
            if (bg > 4) rows.push_back({"", "and " + std::to_string(bg - 4) + " more in the background", WARNC});
            if (!s.art.empty() && nowMs() - s.art.front().ts < 10 * 60000) rows.push_back({s.art.front().solid ? "Building in 3D" : "Drawing", s.art.front().title + "  " + clockText(s.art.front().ts), OKC});
            if (!s.code.empty() && m != Earlier) {
                auto& e = s.code.front();
                rows.push_back({"Last code", (e.script && !e.note.empty() ? e.note : e.file) + "  " + clockText(e.ts), DIM});
            }
            float x = v.left + c * (cw + 14), in = cw - 36, lh = para(line, 0, 0, in, F17, TEXT, 3, false), h = 74 + lh + (rows.empty() ? 0 : 8) + rows.size() * 24 + 12;
            if (!pass) { tall = std::max(tall, h); continue; }
            if (y + tall < v.top || y > v.bottom) continue;
            R r = rc(x, y, x + cw, y + tall);
            bool dim = m == Earlier;
            box(r, hot(r) ? c8(30, 30, 34) : BG1, 10);
            static const char* W[] = {"Working", "Waits for the PC", "Waits for a job", "Waits for you", "Finished", "Earlier today"};
            std::string state = std::string(W[m]) + "  " + clockText(since);
            float sw = widthOf(state, F13) + 26;
            box(rc(r.right - 18 - sw, y + 20, r.right - 8 - sw, y + 30), moodCol(m), 5);
            text(state, rc(r.right - 14 - sw, y + 12, r.right - 18, y + 38), F13, dim ? FAINT : DIM, 2);
            text(nameOf(s), rc(x + 18, y + 10, r.right - 32 - sw, y + 38), F17B, dim ? DIM : TEXT);
            text(D.projectOf(s), rc(x + 18, y + 38, r.right - 18, y + 62), F15, dim ? FAINT : BLUE);
            float ly = y + 68 + para(line, x + 18, y + 66, in, F17, dim ? DIM : TEXT, 3) + 8;
            for (auto& q : rows) {
                float hw = q.head.empty() ? 0 : widthOf(q.head, F13) + 10;
                text(q.head, rc(x + 18, ly, x + 18 + hw + 4, ly + 24), F13, q.c);
                text(q.text, rc(x + 18 + hw, ly, r.right - 18, ly + 24), F15, DIM);
                ly += 24;
            }
            int idx = s.idx;
            hit(r, [idx] { pick(idx); setTab(0); });
        }
        y += tall + 14;
        i += cols;
    }
    if (all.empty()) text(ready ? "No Claude session was used on this PC today." : "Looking for sessions\xE2\x80\xA6", rc(v.left, v.top + 40, v.right, v.top + 80), F17, DIM, 1);
    contentH = y - y0;
}
static void drawSide(R r) {
    clip(r);
    int busy, wait;
    auto v = sessionList(busy, wait);
    float y = r.top - sideScroll, y0 = y;
    auto card = [&](int idx, const std::string& name, const std::string& line, const std::string& sub, Col dot, bool dim) {
        float lh = para(line, 0, 0, r.right - r.left - 62, F15, DIM, 2, false), h = 46 + lh + (sub.empty() ? 0 : 22) + 10;
        R c = rc(r.left, y, r.right - 6, y + h);
        bool on = sel == idx;
        if (y + h > r.top && y < r.bottom) {
            box(c, on ? c8(42, 42, 48) : hot(c) ? c8(30, 30, 34) : BG1, 10);
            if (on) box(rc(c.left, c.top + 12, c.left + 4, c.bottom - 12), RED, 2);
            box(rc(c.left + 18, y + 20, c.left + 28, y + 30), dot, 5);
            text(name, rc(c.left + 40, y + 10, c.right - 14, y + 38), F17B, dim ? DIM : TEXT);
            para(line, c.left + 40, y + 40, c.right - c.left - 56, F15, dim ? FAINT : c8(196, 196, 206), 2);
            text(sub, rc(c.left + 40, y + 40 + lh, c.right - 14, y + 62 + lh), F13, dim ? FAINT : DIM);
            hit(c, [idx] { pick(idx); });
        }
        y += h + 8;
    };
    std::string all = busy == 0 ? "Nobody is working right now" : std::to_string(busy) + (busy == 1 ? " session is working" : " sessions are working");
    if (wait) all += ", " + std::to_string(wait) + (wait == 1 ? " waits for you" : " wait for you");
    card(-1, "Everything", all, "", RED, false);
    y += 6;
    int sect = -1;
    for (auto* s : v) {
        Mood m = D.mood(*s);
        int k = m == Working || m == WaitsPc ? 0 : m == WaitsJob ? 1 : m == WaitsYou ? 2 : m == Finished ? 3 : 4;
        if (k != sect) {
            static const char* T[] = {"WORKING NOW", "WAITING FOR A JOB TO END", "WAITING FOR YOU", "FINISHED, STILL OPEN", "EARLIER TODAY"};
            text(T[k], rc(r.left + 6, y + 4, r.right, y + 26), F13, FAINT);
            y += 30;
            sect = k;
        }
        i64 since = 0;
        std::string line = lineOf(*s, m, &since), sub = D.projectOf(*s) + "   \xC2\xB7   ";
        sub += (m == Working || m == WaitsPc || m == WaitsYou || m == WaitsJob ? "since " : "") + clockText(since);
        int h = D.helpers(*s);
        if (h) sub += "   \xC2\xB7   " + std::to_string(h) + (h == 1 ? " helper working" : " helpers working");
        card(s->idx, nameOf(*s), line, sub, moodCol(m), m == Earlier);
    }
    sideH = y - y0;
    unclip();
}

static void drawView() {
    box(rc(0, 0, WW, HH), c8(8, 8, 10));
    text(viewIt.file, rc(28, 16, WW - 460, 48), F20, TEXT);
    std::string sub = std::string(kindName(viewIt.kind)) + "   \xC2\xB7   " + clockText(viewIt.ts) + "   \xC2\xB7   " + sizeText(viewIt.size) + (viewIt.sess >= 0 ? "   \xC2\xB7   " + nameOf(*D.ss[viewIt.sess]) : "");
    text(sub, rc(28, 46, WW - 460, 72), F15, DIM);
    float bx = WW - 28;
    auto rb = [&](const char* t, std::function<void()> f) { bx -= widthOf(t, F15B) + 32; button(t, bx, 20, false, std::move(f)); bx -= 10; };
    std::string p = viewIt.path;
    rb("Close", [] { closeView(); });
    rb("Show in folder", [p] { std::wstring a = L"/select,\"" + W(p) + L"\""; ShellExecuteW(nullptr, L"open", L"explorer.exe", a.c_str(), nullptr, SW_SHOWNORMAL); });
    R v = rc(28, 88, WW - 28, HH - 28);
    float vw = v.right - v.left, vh = v.bottom - v.top, cx = (v.left + v.right) / 2, cy = (v.top + v.bottom) / 2;
    std::lock_guard<std::mutex> l(pmx);
    if (full.st == Prev::Wanted) { text("Loading\xE2\x80\xA6", v, F17, DIM, 1); return; }
    if (viewIt.kind == MPic && full.st == Prev::Ready) {
        if (ID2D1Bitmap* b = bitmap(full)) {
            float k = std::min(vw / full.im.w, vh / full.im.h);
            bool px = k >= 2;
            if (px) k = floorf(k); else k = std::min(k, 1.f);
            k *= vzoom;
            float w = full.im.w * k, h = full.im.h * k;
            rt->PushAxisAlignedClip(v, D2D1_ANTIALIAS_MODE_ALIASED);
            rt->DrawBitmap(b, rc(cx - w / 2 + panX, cy - h / 2 + panY, cx + w / 2 + panX, cy + h / 2 + panY), 1, px || vzoom > 2.5f ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            rt->PopAxisAlignedClip();
        }
        text("Wheel: closer or further     Left and right arrow: next picture     Esc: close", rc(28, HH - 28, WW - 28, HH - 4), F13, FAINT, 1);
    } else if (full.mesh) {
        float px = dpiF * zoomF;
        int w = std::max(16, (int)(vw * px)), h = std::max(16, (int)(vh * px));
        if (dragging && full.mesh->triMat.size() > 250000) { w /= 2; h /= 2; }
        if (meshDirty || !full.bmp) {
            if (full.bmp) { full.bmp->Release(); full.bmp = nullptr; }
            drawMesh(*full.mesh, w, h, yaw, pitch, vzoom, !dragging, full.im);
            meshDirty = false;
        }
        if (ID2D1Bitmap* b = bitmap(full)) rt->DrawBitmap(b, v, 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        text("Drag to turn     Wheel: closer or further     " + std::to_string(full.mesh->triMat.size()) + " triangles", rc(28, HH - 28, WW - 28, HH - 4), F13, FAINT, 1);
    } else if (viewIt.kind == MClip || viewIt.kind == MSound) {
        float by = v.bottom - 54;
        if (viewIt.kind == MClip && !player && full.st == Prev::Ready) {
            if (ID2D1Bitmap* b = bitmap(full)) {
                float k = std::min(vw / full.im.w, (vh - 70) / full.im.h), w = full.im.w * k, h = full.im.h * k;
                rt->DrawBitmap(b, rc(cx - w / 2, v.top, cx + w / 2, v.top + h));
            }
        }
        if (viewIt.kind == MSound && full.st == Prev::Ready) {
            float n = (float)full.shape.size(), st = vw / n, m = v.top + (vh - 70) / 2, ph = player && full.sec > 0 ? (float)(playerPos(player) / full.sec) : 0;
            for (size_t i = 0; i < full.shape.size(); i++) {
                float a = std::max(1.f, full.shape[i] * (vh - 90) / 2.4f);
                box(rc(v.left + i * st, m - a, v.left + i * st + std::max(1.f, st - 1), m + a), i / n < ph ? c8(150, 240, 190) : c8(64, 120, 88));
            }
        }
        bool pl = playerPlaying(player);
        std::string note = player && playerFailed(player) ? "Windows cannot play this file here." : full.st == Prev::Bad && viewIt.kind == MSound ? full.why : "";
        text(note, rc(v.left, v.top + 40, v.right, by), F17, DIM, 1);
        float bw = button(pl ? "Pause" : "Play", v.left, by, true, [] {
            if (!player || playerFailed(player)) {
                if (player) playerClose(player);
                if (viewIt.kind == MClip && !videoWnd) {
                    RECT c;
                    GetClientRect(hwnd, &c);
                    float k = dpiF * zoomF;
                    videoWnd = CreateWindowExW(0, L"ClaudeLiveVideo", L"", WS_CHILD | WS_VISIBLE, (int)(28 * k), (int)(88 * k), c.right - (int)(56 * k), c.bottom - (int)((88 + 28 + 70) * k), hwnd, nullptr, nullptr, nullptr);
                }
                player = playerOpen(viewIt.path, videoWnd, hwnd, WM_PLAYER);
            } else playerToggle(player);
            redraw();
        }, 44);
        double len = player ? playerLen(player) : full.sec, pos = player ? playerPos(player) : 0;
        if (len <= 0) len = full.sec;
        playBar = rc(v.left + bw + 24, by + 18, v.right - 130, by + 26);
        box(playBar, c8(52, 54, 62), 4);
        if (len > 0) box(rc(playBar.left, playBar.top, playBar.left + (playBar.right - playBar.left) * (float)std::min(1.0, pos / len), playBar.bottom), RED, 4);
        text(lenText(pos) + " / " + lenText(len), rc(v.right - 120, by, v.right, by + 44), F15, DIM, 2);
        hit(rc(playBar.left, by, playBar.right, by + 44), [len] { if (player && len > 0) playerSeek(player, len * (mouseX - playBar.left) / (playBar.right - playBar.left)); redraw(); });
    } else text(full.why, v, F17, DIM, 1);
}

static void draw() {
    std::lock_guard<std::mutex> l(D.mx);
    // when this drawing is done, what it did not use may be dropped
    struct Used { u64 from; ~Used() { std::lock_guard<std::mutex> q(pmx); drawStart = from; } } used{[] { std::lock_guard<std::mutex> q(pmx); return pclock_; }()};
    hits.clear();
    clipNow = rc(0, 0, WW, HH);
    rt->Clear(D2D1::ColorF(BG0.r, BG0.g, BG0.b));
    if (sel >= (int)D.ss.size()) sel = -1;
    if (viewing) { drawView(); return; }
    // top line
    box(rc(24, 20, 32, 44), RED, 2);
    text("Claude Live View", rc(44, 12, 400, 52), F20, TEXT);
    std::string pc = D.busyPath.empty() ? "" : D.pcWho.empty() ? "The PC is free for the next job" : "The PC is in use: " + D.pcWho;
    if (D.flagOn) pc = D.flagText + "   " + pc;
    text(pc, rc(420, 12, WW - 24, 52), F15, D.pcWho.empty() ? DIM : WARNC, 2);
    float sideW = WW > 1300 ? 440.f : 340.f;
    sideR = rc(20, 64, 20 + sideW, HH - 12);
    drawSide(sideR);

    float x = 20 + sideW + 20, right = WW - 24, y = 64;
    // who
    std::string say;
    if (sel < 0) {
        text("Everything", rc(x, y, right, y + 40), F28, TEXT);
        y += 46;
        text("Every session in every project on this PC.", rc(x, y, right, y + 26), F17, DIM);
        y += 34;
    } else {
        Sess& s = *D.ss[sel];
        Mood m = D.mood(s);
        text(nameOf(s), rc(x, y, right, y + 40), F28, TEXT);
        y += 44;
        i64 since = 0;
        std::string line = D.sentence(s, &since);
        box(rc(x + 1, y + 9, x + 11, y + 19), moodCol(m), 5);
        y += std::max(28.f, para(line, x + 22, y, right - x - 22, F17B, m == Working ? OKC : m == WaitsPc || m == WaitsJob ? WARNC : m == WaitsYou ? BLUE : DIM, 2)) + 4;
        int done = 0, cur = -1;
        for (size_t i = 0; i < s.plan.size(); i++) { if (s.plan[i].second == 'c') done++; if (s.plan[i].second == 'i') cur = (int)i; }
        if (cur >= 0) {
            float bw = 150;
            box(rc(x, y + 9, x + bw, y + 17), c8(48, 48, 55), 4);
            box(rc(x, y + 9, x + bw * (done + 0.5f) / s.plan.size(), y + 17), RED, 4);
            text("Step " + std::to_string(cur + 1) + " of " + std::to_string(s.plan.size()) + ":  " + s.plan[cur].first, rc(x + bw + 14, y, right, y + 26), F15, TEXT);
            y += 30;
        }
        if (!s.said.empty()) y += para("Claude: " + s.said, x, y, right - x, F15, DIM, 2) + 8;
        y += 4;
    }
    static const char* T[] = {"Code", "Commands", "Things made", "Today", "Overview", "Drawing"};
    float bx = x;
    for (int i : {4, 0, 1, 2, 5, 3}) bx += button(T[i], bx, y, tab == i, [i] { setTab(i); }, 42) + 8;
    if (const char* t = D.typing ? "Live writing: on" : "Live writing: off"; tab == 0 && bx + 24 + widthOf(t, F15) < right - (WW >= 1500 ? 350 : 0)) {
        R b = rc(bx + 8, y, bx + 24 + widthOf(t, F15), y + 42);
        text(t, b, F15, hot(b) ? TEXT : DIM, 1);
        hit(b, [] { D.typing = !D.typing; redraw(); });
    }
    y += 56;
    viewR = rc(x, y, right, HH - 12);
    if (WW >= 1500 && (tab < 2 || tab == 4)) {
        auto l2 = madeList(-1);
        float pw = 330, px = right - pw, th = pw * 0.6f + 58, py = y;
        viewR.right = px - 20;
        text("JUST MADE", rc(px, py - 34, right, py - 8), F13, FAINT);
        viewList.clear();
        for (auto* m : l2) viewList.push_back(*m);
        for (auto* m : l2) {
            if (py + th > HH - 12) break;
            tile(*m, rc(px, py, right, py + th), sel < 0);
            py += th + 14;
        }
        if (l2.empty()) text(historyDone ? "No pictures, models, clips or sounds yet today." : "Still looking through today\xE2\x80\xA6", rc(px, py, right, py + 60), F13, FAINT);
    }
    viewH = viewR.bottom - viewR.top;
    viewAll = viewR;
    clip(viewR);
    if (tab == 5) drawArt(viewR); else if (tab == 4) drawOverview(viewR); else if (tab == 0) drawCode(viewR); else if (tab == 1) drawCmds(viewR); else if (tab == 2) drawMade(viewR); else drawToday(viewR);
    unclip();
    scrolled = false;
    // where we are in the list
    if (contentH > viewH) {
        float h = std::max(40.f, viewH * viewH / contentH), t = viewR.top + (viewH - h) * std::min(1.f, scrollY[tab] / (contentH - viewH));
        box(rc(viewR.right + 5, t, viewR.right + 11, t + h), c8(70, 70, 78), 3);
    }
    if (scrollY[tab] > 300) {
        const char* up = tab == 4 ? "Back to the top" : "Back to the newest";
        float w = widthOf(up, F15B) + 32, cx = (viewR.left + viewR.right) / 2;
        R b = rc(cx - w / 2, viewR.top + 8, cx + w / 2, viewR.top + 46);
        box(b, RED, 19);
        text(up, b, F15B, c8(255, 255, 255), 1);
        hit(b, [] { scrollY[tab] = 0; redraw(); });
        std::rotate(hits.begin(), hits.end() - 1, hits.end());
    }
}

static bool makeText() {
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&dw))) return false;
    static const struct { const wchar_t* f; DWRITE_FONT_WEIGHT w; float s; } K[FN] = {
        {L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 28}, {L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 20}, {L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 17},
        {L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 17}, {L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 15}, {L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 15},
        {L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 13.5f}, {L"Cascadia Mono", DWRITE_FONT_WEIGHT_NORMAL, 15}};
    IDWriteFontCollection* fc = nullptr;
    BOOL have = FALSE;
    UINT32 ix;
    if (SUCCEEDED(dw->GetSystemFontCollection(&fc))) { fc->FindFamilyName(L"Cascadia Mono", &ix, &have); fc->Release(); }
    for (int i = 0; i < FN; i++) {
        dw->CreateTextFormat(i == MONO && !have ? L"Consolas" : K[i].f, nullptr, K[i].w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, K[i].s, L"en-us", &fm[i]);
        if (!fm[i]) return false;
        fm[i]->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        fm[i]->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        if (i != MONO) {
            DWRITE_TRIMMING t{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            IDWriteInlineObject* e = nullptr;
            dw->CreateEllipsisTrimmingSign(fm[i], &e);
            fm[i]->SetTrimming(&t, e);
            if (e) e->Release();
        }
    }
    return true;
}
static void setSize() {
    if (!rt) return;
    rt->SetDpi(96 * dpiF * zoomF, 96 * dpiF * zoomF);
    D2D1_SIZE_F s = rt->GetSize();
    WW = s.width; HH = s.height;
}
// Everything is drawn by the processor into a picture in memory, which is then
// copied to the window. The graphics card stays free for his games.
static HDC memDC;
static HBITMAP memBmp;
static int memW = 0, memH = 0;
static bool ensureTarget() {
    RECT c;
    GetClientRect(hwnd, &c);
    int w = std::max(1L, c.right), h = std::max(1L, c.bottom);
    if (!drt) {
        auto p = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        if (FAILED(fac->CreateDCRenderTarget(&p, &drt))) return false;
        rt = drt;
        rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1), &br);
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        memW = 0;
    }
    if (!memDC) memDC = CreateCompatibleDC(nullptr);
    if (w != memW || h != memH || !memBmp) {
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        void* bits;
        HBITMAP n = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!n) return false;
        SelectObject(memDC, n);
        if (memBmp) DeleteObject(memBmp);
        memBmp = n;
        memW = w; memH = h;
    }
    RECT r{0, 0, w, h};
    if (FAILED(drt->BindDC(memDC, &r))) return false;
    setSize();
    return true;
}
// The same page once more, but only inside the part that moves.
static void drawMoving() {
    std::lock_guard<std::mutex> l(D.mx);
    auto keep = hits;
    R r = animR;
    animOn = false;
    clip(r);
    box(r, BG0);
    if (tab == 0) drawCode(viewR); else if (tab == 5) drawArt(viewR);
    unclip();
    hits = std::move(keep);
}
static void paint() {
    PAINTSTRUCT ps;
    LARGE_INTEGER t0, t1, fq;
    QueryPerformanceCounter(&t0);
    BeginPaint(hwnd, &ps);
    if (ensureTarget()) {
        rt->BeginDraw();
        // when only something is moving, only that part is drawn again
        float q = dpiF * zoomF;
        bool part = onlyAnim && animOn && !viewing && scrollY[tab] <= 300 && ps.rcPaint.left >= (int)(animR.left * q) - 2 && ps.rcPaint.top >= (int)(animR.top * q) - 2 &&
                    ps.rcPaint.right <= (int)(animR.right * q) + 2 && ps.rcPaint.bottom <= (int)(animR.bottom * q) + 2;
        onlyAnim = false;
        if (part) drawMoving(); else { animOn = false; draw(); }
        if (animOn) SetTimer(hwnd, 9, 100, nullptr); else KillTimer(hwnd, 9);
        HRESULT hr = rt->EndDraw();
        if (stats && FAILED(hr)) printf("drawing failed: %08lx\n", (unsigned long)hr);
        BitBlt(ps.hdc, 0, 0, memW, memH, memDC, 0, 0, SRCCOPY);
        if (hr == (HRESULT)D2DERR_RECREATE_TARGET) {
            dropBitmaps();
            br->Release(); drt->Release();
            br = nullptr; drt = nullptr; rt = nullptr;
            redraw();
        }
    } else if (stats) printf("no drawing surface\n");
    EndPaint(hwnd, &ps);
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&fq);
    double ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / fq.QuadPart;
    lastDraw = nowMs();
    drawings++; drawMs += ms; drawMax = std::max(drawMax, ms);
}
static void scrollBy(float d) {
    if (in(sideR, mouseX, mouseY)) { sideScroll = std::clamp(sideScroll + d, 0.f, std::max(0.f, sideH - (sideR.bottom - sideR.top))); }
    else { scrollY[tab] = std::clamp(scrollY[tab] + d, 0.f, std::max(0.f, contentH - viewH)); scrolled = true; }
    redraw();
}
static int hoverIx() {
    for (size_t i = 0; i < hits.size(); i++) if (in(hits[i].r, mouseX, mouseY)) return (int)i;
    return -1;
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    float k = 1 / (dpiF * zoomF);
    switch (m) {
    case WM_NEWS:
    case WM_MEDIA: {
        // however busy the sessions are, at most two drawings a second
        if (m == WM_NEWS) newsPosted = false;
        if (paused) return 0;
        i64 gap = 500 - (nowMs() - lastDraw);
        if (gap <= 0 || gap > 500) redraw(); else SetTimer(h, 8, (UINT)gap, nullptr);
        return 0;
    }
    case WM_PLAYER:
        if (playerPlaying(player)) SetTimer(h, 7, 200, nullptr); else KillTimer(h, 7);
        redraw();
        return 0;
    case WM_TIMER:
        if (w == 9) {
            if (paused || !animOn) { KillTimer(h, 9); return 0; }
            float q = dpiF * zoomF;
            RECT a{(int)(animR.left * q), (int)(animR.top * q), (int)(animR.right * q) + 1, (int)(animR.bottom * q) + 1};
            onlyAnim = true;
            InvalidateRect(h, &a, FALSE);
            return 0;
        }
        if (w == 8) KillTimer(h, 8);
        if (!paused) redraw();
        return 0;
    case WM_SHOWME: ShowWindow(h, IsIconic(h) ? SW_RESTORE : SW_SHOW); SetForegroundWindow(h); return 0;
    case WM_PAINT: paint(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: {
        bool min = w == SIZE_MINIMIZED;
        if (min != paused) {
            paused = min;
            wantOutput = !min && tab == 1;
            SetEvent(wake);
            pcv.notify_all();
            if (min) {
                if (playerPlaying(player)) playerToggle(player);
                KillTimer(h, 7);
                newsPosted = false;
            }
        }
        if (min) return 0;
        meshDirty = true;
        if (videoWnd) { MoveWindow(videoWnd, (int)(28 * k), (int)(88 * k), LOWORD(l) - (int)(56 * k), HIWORD(l) - (int)(186 * k), TRUE); playerResize(player); }
        redraw();
        return 0;
    }
    case WM_DPICHANGED: {
        dpiF = HIWORD(w) / 96.f;
        RECT* r = (RECT*)l;
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        setSize();
        redraw();
        return 0;
    }
    case WM_GETMINMAXINFO: ((MINMAXINFO*)l)->ptMinTrackSize = {900, 560}; return 0;
    case WM_MOUSEMOVE: {
        int before = hoverIx();
        R br0 = before >= 0 ? hits[before].r : R{};
        mouseX = GET_X_LPARAM(l) * k; mouseY = GET_Y_LPARAM(l) * k;
        if (artDrag) {
            artYaw += (GET_X_LPARAM(l) - dragAt.x) * 0.008f;
            artPitch = std::clamp(artPitch + (GET_Y_LPARAM(l) - dragAt.y) * 0.008f, -1.5f, 1.5f);
            dragAt = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            artDirty = true;
            redraw();
            return 0;
        }
        if (dragging) {
            int dx = GET_X_LPARAM(l) - dragAt.x, dy = GET_Y_LPARAM(l) - dragAt.y;
            dragAt = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (viewIt.kind == MModel) { yaw += dx * 0.008f; pitch = std::clamp(pitch + dy * 0.008f, -1.5f, 1.5f); meshDirty = true; }
            else { panX += dx * k; panY += dy * k; }
            redraw();
            return 0;
        }
        int now = hoverIx();
        R nr = now >= 0 ? hits[now].r : R{};
        if (memcmp(&br0, &nr, sizeof nr)) redraw();       // only when something lights up or goes dark
        SetCursor(LoadCursorW(nullptr, now >= 0 ? IDC_HAND : IDC_ARROW));
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        return 0;
    }
    case WM_MOUSELEAVE: { bool on = hoverIx() >= 0; mouseX = mouseY = -1; if (on) redraw(); return 0; }
    case WM_SETCURSOR: if (LOWORD(l) == HTCLIENT) return 1; break;
    case WM_LBUTTONDOWN: {
        mouseX = GET_X_LPARAM(l) * k; mouseY = GET_Y_LPARAM(l) * k;
        int i = hoverIx();
        if (i >= 0) { auto f = hits[i].f; f(); return 0; }
        if (!viewing && tab == 5 && artSolid && in(artR, mouseX, mouseY)) { artDrag = true; dragAt = {GET_X_LPARAM(l), GET_Y_LPARAM(l)}; SetCapture(h); }
        if (viewing && (viewIt.kind == MModel || viewIt.kind == MPic)) { dragging = true; dragAt = {GET_X_LPARAM(l), GET_Y_LPARAM(l)}; SetCapture(h); }
        return 0;
    }
    case WM_LBUTTONUP:
        if (artDrag) { artDrag = false; ReleaseCapture(); artDirty = true; redraw(); }
        if (dragging) { dragging = false; ReleaseCapture(); meshDirty = true; redraw(); }
        return 0;
    case WM_MOUSEWHEEL: {
        float d = GET_WHEEL_DELTA_WPARAM(w) / 120.f;
        if (GetKeyState(VK_CONTROL) < 0) { zoomF = std::clamp(zoomF * (d > 0 ? 1.1f : 1 / 1.1f), 0.7f, 2.f); setSize(); meshDirty = true; redraw(); return 0; }
        if (viewing) { vzoom = std::clamp(vzoom * powf(1.15f, d), 0.3f, 12.f); meshDirty = true; redraw(); return 0; }
        if (tab == 5 && artSolid && in(artR, mouseX, mouseY)) { artZoom = std::clamp(artZoom * powf(1.15f, d), 0.3f, 12.f); artDirty = true; redraw(); return 0; }
        scrollBy(-d * 110);
        return 0;
    }
    case WM_KEYDOWN:
        if (GetKeyState(VK_CONTROL) < 0 && (w == VK_OEM_PLUS || w == VK_ADD || w == VK_OEM_MINUS || w == VK_SUBTRACT || w == '0')) {
            zoomF = w == '0' ? 1.f : std::clamp(zoomF * (w == VK_OEM_PLUS || w == VK_ADD ? 1.1f : 1 / 1.1f), 0.7f, 2.f);
            setSize(); meshDirty = true; redraw();
            return 0;
        }
        if (viewing) {
            if (w == VK_ESCAPE) closeView();
            else if (w == VK_LEFT) stepView(-1);
            else if (w == VK_RIGHT) stepView(1);
            else if (w == VK_SPACE && player) { playerToggle(player); redraw(); }
            return 0;
        }
        if (w == VK_HOME) { scrollY[tab] = 0; redraw(); }
        else if (w == VK_NEXT) scrollBy(viewH * 0.85f);
        else if (w == VK_PRIOR) scrollBy(-viewH * 0.85f);
        else if (w == VK_DOWN) scrollBy(80);
        else if (w == VK_UP) scrollBy(-80);
        else if (w >= '1' && w <= '6') { static const int P[] = {4, 0, 1, 2, 5, 3}; setTab(P[w - '1']); }
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void openStart() {
    if (openFirst.empty()) return;
    MadeEv m;
    bool k;
    Stat s = statFile(openFirst);
    m.path = openFirst; m.file = fileName(openFirst); m.kind = kindOf(extOf(openFirst), k); m.size = s.size; m.ts = s.mtime;
    m.sess = -1;
    for (auto& x : D.made) if (lower(x.path) == lower(openFirst)) m = x;
    openFirst.clear();
    openView(m);
}

// A picture of the window without opening one, for testing.
static bool savePng(const std::string& path, int w, int h) {
    IWICImagingFactory* f = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory), (void**)&f))) return false;
    IWICBitmap* b = nullptr;
    f->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &b);
    if (FAILED(fac->CreateWicBitmapRenderTarget(b, D2D1::RenderTargetProperties(), &rt))) return false;
    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1), &br);
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    setSize();
    for (int i = 0; i < 40; i++) {
        LARGE_INTEGER a, c, q;
        QueryPerformanceCounter(&a);
        rt->BeginDraw();
        draw();
        rt->EndDraw();
        QueryPerformanceCounter(&c);
        QueryPerformanceFrequency(&q);
        if (i == 0) printf("one full drawing: %.1f ms\n", (c.QuadPart - a.QuadPart) * 1000.0 / q.QuadPart);
        Sleep(150);
        std::lock_guard<std::mutex> l(pmx);
        bool open = !pjobs.empty() || (viewing && full.st == Prev::Wanted);
        for (auto& p : prevs) open |= p.second.st == Prev::Wanted;
        if (!open && i > 1) break;
    }
    IWICStream* st = nullptr;
    IWICBitmapEncoder* e = nullptr;
    IWICBitmapFrameEncode* fr = nullptr;
    f->CreateStream(&st);
    if (FAILED(st->InitializeFromFilename(W(path).c_str(), GENERIC_WRITE))) return false;
    f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &e);
    e->Initialize(st, WICBitmapEncoderNoCache);
    e->CreateNewFrame(&fr, nullptr);
    fr->Initialize(nullptr);
    fr->SetSize(w, h);
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    fr->SetPixelFormat(&pf);
    fr->WriteSource(b, nullptr);
    fr->Commit();
    bool ok = SUCCEEDED(e->Commit());
    fr->Release(); e->Release(); st->Release();
    return ok;
}
int selfTest();

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    int argc = 0;
    wchar_t** av = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::string shot, openPath, who;
    int sw = 1920, sh = 1040, waitMs = 0;
    float sc = 0;
    bool behind = false, big = false;
    for (int i = 1; i < argc; i++) {
        std::string a = U8(av[i]);
        auto next = [&] { return i + 1 < argc ? U8(av[++i]) : std::string(); };
        if (a == "--shot") shot = next();
        else if (a == "--tab") tab = std::clamp(atoi(next().c_str()), 0, 5);
        else if (a == "--pick") who = lower(next());
        else if (a == "--open") openPath = next();
        else if (a == "--w") sw = atoi(next().c_str());
        else if (a == "--h") sh = atoi(next().c_str());
        else if (a == "--scroll") sc = (float)atof(next().c_str());
        else if (a == "--wait") waitMs = atoi(next().c_str());
        else if (a == "--claude") D.projects = next();
        else if (a == "--behind") behind = true;
        else if (a == "--stats") stats = true;
        else if (a == "--big") big = true;
        else if (a == "--test") { AttachConsole(ATTACH_PARENT_PROCESS); return selfTest(); }
    }
    LocalFree(av);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    if (shot.empty() && !behind && D.projects.empty()) {
        CreateMutexW(nullptr, TRUE, L"ClaudeLiveViewOne");
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            if (HWND o = FindWindowW(L"ClaudeLiveView", nullptr)) { AllowSetForegroundWindow(ASFW_ANY); PostMessageW(o, WM_SHOWME, 0, 0); }
            return 0;
        }
    }
    wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, &fac);
    if (!fac || !makeText()) { MessageBoxW(nullptr, L"The drawing parts of Windows could not be started.", L"Claude Live View", MB_ICONERROR); return 1; }
    wchar_t own[1000];
    GetModuleFileNameW(nullptr, own, 1000);
    if (D.projects.empty()) D.settings(parentDir(U8(own)) + "\\settings.ini");
    D.init();
    if (!statFile(D.projects).dir) { MessageBoxW(nullptr, L"Claude's session folder was not found on this PC.", L"Claude Live View", MB_ICONERROR); return 1; }
    std::thread pv(previewWorker);

    if (!shot.empty()) {
        still = true;
        readAll();
        ready = true;
        history();
        if (tab == 1) D.readOutputs(true);
        for (auto& s : D.ss) if (!who.empty() && !s->isHelperFile && has(lower(nameOf(*s)), who)) sel = s->idx;
        if (big) for (auto& s : D.ss) if (mine(*s) && !s->cmds.empty()) s->cmds.front().open = true;
        if (waitMs) Sleep(waitMs);
        scrollY[tab] = sc;
        scrolled = true;
        openFirst = openPath;
        openStart();
        bool ok = savePng(shot, sw, sh);
        quitting = true;
        pcv.notify_all();
        pv.join();
        return ok ? 0 : 2;
    }

    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"ClaudeLiveView";
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassW(&wc);
    WNDCLASSW vc{};
    vc.lpfnWndProc = DefWindowProcW;
    vc.hInstance = inst;
    vc.lpszClassName = L"ClaudeLiveVideo";
    vc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RegisterClassW(&vc);
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int ww = std::min<int>(1760, (wa.right - wa.left) * 94 / 100), wh = std::min<int>(980, (wa.bottom - wa.top) * 94 / 100);
    hwnd = CreateWindowExW(behind ? WS_EX_NOACTIVATE : 0, wc.lpszClassName, L"Claude Live View", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, wa.left + (wa.right - wa.left - ww) / 2,
                           wa.top + (wa.bottom - wa.top - wh) / 2, ww, wh, nullptr, nullptr, inst, nullptr);
    dpiF = GetDpiForWindow(hwnd) / 96.f;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof dark);
    COLORREF cap = RGB(11, 11, 13);
    DwmSetWindowAttribute(hwnd, 35, &cap, sizeof cap);
    if (behind) {   // for measuring: never in front, never takes the keyboard
        SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    } else ShowWindow(hwnd, show);
    wantOutput = tab == 1;
    openFirst = openPath;
    openStart();
    std::thread wk(worker);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    closeView();
    hwnd = nullptr;
    quitting = true;
    SetEvent(wake);
    pcv.notify_all();
    if (stats) { printf("drawn %d times, %.1f ms each, %.1f ms at most\n", drawings, drawings ? drawMs / drawings : 0, drawMax); fflush(stdout); }
    // A helper thread may still be reading a large clip. Nothing is ever written,
    // so there is nothing to wait for: closed means closed.
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}
