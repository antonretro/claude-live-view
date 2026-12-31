// What Claude is doing: reads the session files and turns them into plain
// sentences, code changes, commands, made things and a timeline.
#pragma once
#include "art.h"
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>

struct DiffLine { char k; int no; std::string t; };   // k: '+', '-', ' ' or '@' (gap)

struct CodeEv {
    u64 id = 0;
    i64 ts = 0, born = 0;                 // born: when it arrived here while it was fresh
    std::string tool, path, file, verb, note;
    int add = 0, del = 0;
    bool script = false, helper = false, open = false;
    std::vector<DiffLine> lines;
};
struct CmdEv {
    u64 id = 0;
    i64 ts = 0, end = 0;
    std::string tool, desc, raw, out, outPath, bg;
    enum S : char { Running, Done, Failed, Background, Stopped } st = Running;
    bool helper = false, open = false, waitsForPc = false;
    i64 outMtime = 0;
};
enum MadeKind : char { MPic, MModel, MClip, MSound, MOther };
struct MadeEv {
    u64 id = 0;
    i64 ts = 0;                  // when the file was written
    std::string path, file;
    MadeKind kind = MOther;
    u64 size = 0;
    int sess = 0;
    bool direct = false;         // named by the session itself, not only found in its folder
};
struct TimeEv {
    u64 id = 0;
    i64 ts = 0, end = 0;
    enum K : char { Said, Asked, File, Made, Built, Sent } k = Said;
    std::string text, path;
    int n = 1, add = 0, del = 0;
    MadeKind mk = MOther;
    int sess = 0;
};
struct Tool { std::string id, name, sentence, raw; i64 ts = 0; bool asks = false; };
struct Snap { std::string path; };

enum Mood { Working, WaitsPc, WaitsJob, WaitsYou, Finished, Earlier };

struct Sess {
    int idx = 0;
    std::string id, name, cwd, file, status, project;
    std::string startDir;                 // the real folder behind "project", if it still exists
    unsigned pid = 0;
    bool live = false, isHelperFile = false;
    int parent = -1;                      // helper files report to this session
    u64 offset = 0;
    std::string partial;
    i64 last = 0, statusAt = 0, turnStart = 0;
    std::vector<Tool> running;
    std::vector<std::pair<std::string, char>> plan;   // text, p / i / c
    std::string said, ask, recap;
    i64 saidTs = 0;
    bool thinking = false, turnOver = true;
    int steps = 0;                        // tools used since the last message
    std::deque<CodeEv> code;              // newest first
    std::deque<Canvas> art;               // newest first
    std::deque<CmdEv> cmds;               // newest first
    std::deque<TimeEv> time;              // newest first
    std::map<std::string, i64> scanned;   // folder -> last look
    std::set<std::string> toldFiles;      // changed files already shown for the running tool
    std::unordered_map<std::string, std::vector<std::string>> watchFor;   // tool id -> files it names
    i64 firstTs = 0;                      // oldest moment read so far
    std::string cd;
    bool primed = false;
};

struct Data {
    std::mutex mx;
    std::vector<std::unique_ptr<Sess>> ss;
    std::deque<MadeEv> made;              // newest first, all sessions
    std::string pcWho;                    // who has the PC now, empty = nobody
    i64 pcSince = 0;
    bool flagOn = false;
    // from settings.ini, all optional
    std::string busyPath, flagPath, flagText;
    bool typing = true;
    void settings(const std::string& file);
    u64 version = 0;
    u64 nextId = 1;
    std::string projects, tasks, liveDir; // Claude's folders

    // file contents seen lately, so that a change can be shown as before/after
    std::unordered_map<std::string, std::pair<std::string, i64>> snaps;
    std::deque<std::string> snapOrder;
    size_t snapBytes = 0;

    // Looks to do once the news is on screen (they may touch a slow drive).
    std::vector<std::function<void()>> later;
    void doLater();

    // Reading a disk can take seconds when it is busy, and the window must not
    // wait for that. So the lock, which the caller holds, is let go meanwhile.
    // This is safe because one single thread changes this data; the window
    // only opens and closes cards.
    template <class F> void io(F f) { mx.unlock(); f(); mx.lock(); }

    void init();
    void refreshLive();                                   // sessions\*.json
    void refreshPc();
    bool readNew(Sess& s, u64 firstBytes);                // appended lines
    void readOutputs(bool onlyVisible);                   // text of running commands
    void line(Sess& s, std::string_view l, bool live);
    Sess* byFile(const std::string& f);
    Sess* addFile(const std::string& f);
    void loadToday();                                     // list files changed today
    void addMade(Sess& s, const std::string& path, i64 notBefore, bool direct);
    Mood mood(const Sess& s) const;
    std::string sentence(const Sess& s, i64* since) const;
    std::string projectOf(const Sess& s) const;                // the folder it works in, by name
    std::vector<const Sess*> helpersOf(const Sess& s) const;   // helpers at work now
    int helpers(const Sess& s) const;

    void startTool(Sess& s, const J& b, i64 ts, bool live);
    void endTool(Sess& s, const std::string& id, bool err, const J& res, const J& content, i64 ts, bool live);
    void note(Sess& s, TimeEv e);
    void fileChanged(Sess& s, const std::string& path, i64 ts, int add, int del);
    CodeEv& pushCode(Sess& s, CodeEv e);
    void snapshot(const std::string& path);
    bool compare(Sess& s, const std::string& path, const std::string& tool, i64 ts, bool allowUnknown);
    void lookAround(Sess& s, const CmdEv& c, bool live);
    void scanFolder(Sess& s, const std::string& dir, i64 since, const std::string& tool, bool live);
};

std::vector<DiffLine> diffText(const std::string& a, const std::string& b, int& add, int& del, int context = 2);
std::string plainCommand(const std::string& raw);
MadeKind kindOf(const std::string& ext, bool& isMade);
bool isCodeExt(const std::string& ext);
std::string toWinPath(std::string p, const std::string& cd);
