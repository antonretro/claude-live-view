// Small checks: ClaudeLiveView.exe --test
#include "data.h"
#include <cstdio>

static int bad = 0;
static void check(bool ok, const char* what) { if (!ok) { bad++; printf("NOT OK  %s\n", what); } else printf("ok      %s\n", what); }

int selfTest() {
    if (_fileno(stdout) < 0) freopen("CONOUT$", "w", stdout);
    auto hidden = [](const char* s, const char* secret) { return !has(hideSecrets(s), secret); };
    auto same = [](const char* s) { return hideSecrets(s) == s; };
    // none of these are real
    check(hidden("key sk-ant-api03-AAAABBBBCCCCDDDDEEEE1111", "AAAABBBB"), "hides an API key");
    check(hidden("password = \"hunter2x\"", "hunter2x"), "hides a quoted password");
    check(hidden("DB_PASSWORD=hunter2xyz", "hunter2xyz"), "hides a password in a setting");
    check(hidden("{\"access_token\": \"abcd1234efgh\"}", "abcd1234efgh"), "hides a token in JSON");
    check(hidden("{\\\"password\\\": \\\"abcd1234efgh\\\"}", "abcd1234efgh"), "hides a password in quoted JSON");
    check(hidden("Authorization: Bearer abcdefgh12345678XYZ", "abcdefgh12345678XYZ"), "hides a bearer token");
    check(hidden("https://bob:pa55word@example.com/x", "pa55word"), "hides a password in an address");
    check(hidden("ghp_abcdefghijklmnopqrstuvwxyz0123456789", "abcdefghijkl"), "hides a GitHub token");
    check(hidden("curl --token abcdef123456", "abcdef123456"), "hides a token on the command line");
    check(hidden("-----BEGIN PRIVATE KEY-----\nMIIabc\n-----END PRIVATE KEY-----\n", "MIIabc"), "hides a private key");
    check(same("token = strtok(buf, \" \");"), "leaves normal code alone");
    check(same("int tokens = 5; auto secret = room.find(x);"), "leaves normal names alone");
    check(same("max_tokens: 128000"), "leaves token counts alone");
    int a, d;
    auto l = diffText("a\nb\nc\nd\ne\n", "a\nb\nX\nd\ne\n", a, d);
    check(a == 1 && d == 1 && l.size() == 6, "one changed line");
    l = diffText("", "a\nb\n", a, d);
    check(a == 2 && d == 0, "a new file");
    std::string big, big2;
    for (int i = 0; i < 3000; i++) { big += std::to_string(i) + "\n"; if (i % 100) big2 += std::to_string(i) + "\n"; if (i % 250 == 7) big2 += "new\n"; }
    l = diffText(big, big2, a, d);
    check(a == 12 && d == 30 && l.size() < 300, "many small changes in a long file");
    int plus = 0;
    for (auto& x : l) plus += x.k == '+' && x.t == "new";
    check(plus == 12, "the right lines are marked");
    check(toWinPath("/c/tmp/a.txt", "") == "C:\\tmp\\a.txt", "path from Git Bash");
    check(toWinPath("../x/b.txt", "C:\\one\\two") == "C:\\one\\x\\b.txt", "path with dots");
    check(plainCommand("cat > src/umbrella.inc <<'E'\nabc\nE") == "Writing umbrella.inc", "plain words for writing a file");
    check(plainCommand("cd x && cargo build --release") == "Building the program", "plain words for building");
    J j;
    check(parseJson("{\"a\":[1,2,{\"b\":\"x\\u00e9\\n\"}],\"c\":true}", j) && j["a"].at(2)["b"].str() == "x\xC3\xA9\n" && j["c"].yes(), "reads JSON");
    check(!parseJson("{\"a\":[1,2", j), "notices an unfinished line");
    printf(bad ? "%d checks failed\n" : "All checks passed\n", bad);
    fflush(stdout);
    return bad;
}
