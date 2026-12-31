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
    std::string mcpAnswer(const std::string&);
    check(has(mcpAnswer("{\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\"}}"), "\"protocolVersion\":\"2025-06-18\""), "the tool server says hello");
    check(parseJson(mcpAnswer("{\"id\":\"a\",\"method\":\"tools/list\"}"), j) && j["result"]["tools"].size() == 2 && j["id"].str() == "a", "the tool server lists two tools");
    auto call = [](const char* n, const char* a) { return mcpAnswer(std::string("{\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"") + n + "\",\"arguments\":" + a + "}}"); };
    check(has(call("draw", "{\"shapes\":[{\"type\":\"circle\",\"x\":5,\"y\":5,\"r\":3,\"fill\":\"#fc0\"}]}"), "Drawn: 1 piece."), "draws a circle");
    check(has(call("draw", "{\"shapes\":[{\"type\":\"polygon\",\"points\":[[1,2]]}]}"), "isError"), "refuses a broken shape");
    check(has(call("build", "{\"parts\":[{\"type\":\"box\",\"w\":2},{\"type\":\"cone\"}]}"), "Built: 2 pieces."), "builds two parts");
    Canvas ball;
    std::string why;
    int k;
    check(parseJson("{\"parts\":[{\"type\":\"sphere\",\"w\":3}]}", j) && addArt(j, ball, why, k) && ball.parts[0].size.y == 3 && ball.parts[0].size.z == 3, "a ball with one size is round");
    check(parseJson("{\"clear\":true,\"parts\":[{\"type\":\"cone\",\"h\":4,\"tilt\":-90,\"turn\":-90}]}", j), "reads a lying cone");
    Canvas lying;
    Mesh lm;
    addArt(j, lying, why, k);
    partsMesh(lying, 0, lm);
    float tip = -9, wide = 0;
    for (auto& v : lm.v) { if (v.p.z > tip) tip = v.p.z; if (v.p.z < -1.9f) wide = std::max(wide, std::abs(v.p.x)); }
    check(tip > 1.9f && wide > 0.4f, "a cone with tilt -90 and turn -90 points to the front");
    check(mcpAnswer("{\"method\":\"notifications/initialized\"}").empty(), "stays quiet when no answer is wanted");
    printf(bad ? "%d checks failed\n" : "All checks passed\n", bad);
    fflush(stdout);
    return bad;
}
