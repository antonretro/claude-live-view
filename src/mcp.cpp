// The tool server for Claude (MCP over standard input and output).
// It only checks what Claude wants to draw and answers. It opens no file and no
// connection: the window reads the drawing from the session, like all the rest.
#include "art.h"

static std::string quoted(const std::string& s) {
    std::string r = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { r += '\\'; r += (char)c; }
        else if (c < 32) { char b[8]; snprintf(b, 8, "\\u%04x", c); r += b; }
        else r += (char)c;
    }
    return r + "\"";
}
static const char* TOOLS = R"J([
{"name":"draw","description":"Draw on a page that the user watches live in the Claude Live View window. Shapes appear one after another in the order given. Call it several times with a few shapes each, back to front, so that the user can see the drawing grow. The page is 1000 wide and 600 high unless you say otherwise; 0,0 is the top left.",
"inputSchema":{"type":"object","properties":{
"title":{"type":"string","description":"Short name of the drawing. Another title starts a new drawing; the same title or none adds to the last one."},
"clear":{"type":"boolean","description":"Start with an empty page"},
"width":{"type":"number"},"height":{"type":"number"},"background":{"type":"string","description":"Colour of the page, such as #ffffff"},
"shapes":{"type":"array","items":{"type":"object","properties":{
"type":{"type":"string","enum":["line","polyline","polygon","rect","circle","ellipse","text"]},
"x":{"type":"number","description":"Left side; for a circle the middle"},"y":{"type":"number","description":"Top; for a circle the middle"},
"w":{"type":"number"},"h":{"type":"number"},"r":{"type":"number","description":"Radius of a circle"},
"points":{"type":"array","description":"For line, polyline and polygon: [[x,y],[x,y]]","items":{"type":"array","items":{"type":"number"}}},
"text":{"type":"string"},"size":{"type":"number","description":"Height of the text"},
"color":{"type":"string","description":"Colour of the line or text, such as #202020"},"fill":{"type":"string","description":"Colour inside"},"thickness":{"type":"number"}},
"required":["type"]}}},"required":["shapes"]}},
{"name":"build","description":"Build a 3D model from simple parts while the user watches it live in the Claude Live View window and can turn it. Parts appear one after another in the order given. Call it several times with a few parts each, from the ground up. y is up; x, y, z is the middle of a part. Parts should touch or overlap a little. A cone points up; tilt 90 points it to -x, tilt -90 to +x, and turn then swings it around: tilt -90 with turn -90 points to +z, the front.",
"inputSchema":{"type":"object","properties":{
"title":{"type":"string","description":"Short name of the model. Another title starts a new one; the same title or none adds to the last one."},
"clear":{"type":"boolean","description":"Start with nothing"},
"parts":{"type":"array","items":{"type":"object","properties":{
"type":{"type":"string","enum":["box","sphere","cylinder","cone"]},
"x":{"type":"number"},"y":{"type":"number"},"z":{"type":"number"},
"w":{"type":"number","description":"Width"},"h":{"type":"number","description":"Height. A sphere is round when only w is given."},"d":{"type":"number","description":"Depth, the same as the width if left out"},
"turn":{"type":"number","description":"Degrees around the upright axis"},"tilt":{"type":"number","description":"Degrees leaning to the side"},
"color":{"type":"string","description":"Such as #c04030"}},"required":["type"]}}},"required":["parts"]}}])J";

// The answer to one line, or nothing for a message that wants none.
std::string mcpAnswer(const std::string& line) {
    J j;
    auto fail = [](const std::string& id, int code, const char* why) { return "{\"jsonrpc\":\"2.0\",\"id\":" + id + ",\"error\":{\"code\":" + std::to_string(code) + ",\"message\":" + quoted(why) + "}}"; };
    if (!parseJson(line, j) || !j.is(J::Obj)) return fail("null", -32700, "This is not JSON.");
    const J& i = j["id"];
    if (!i) return "";
    char n[40];
    snprintf(n, 40, "%.0f", i.num());
    std::string id = i.is(J::Str) ? quoted(i.str()) : i.is(J::Num) ? n : "null";
    auto ok = [&](const std::string& r) { return "{\"jsonrpc\":\"2.0\",\"id\":" + id + ",\"result\":" + r + "}"; };
    const std::string& m = j["method"].str();
    if (m == "initialize") {
        std::string v = j["params"]["protocolVersion"].str();
        return ok("{\"protocolVersion\":" + quoted(v.empty() ? "2025-06-18" : v) + ",\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"live-view\",\"version\":\"1.0\"}}");
    }
    if (m == "ping") return ok("{}");
    if (m == "tools/list") {
        std::string t;
        for (const char* p = TOOLS; *p; p++) if (*p != '\n') t += *p;
        return ok("{\"tools\":" + t + "}");
    }
    if (m == "tools/call") {
        const std::string& name = j["params"]["name"].str();
        const J& in = j["params"]["arguments"];
        if (name != "draw" && name != "build") return fail(id, -32602, "There is no such tool.");
        Canvas c;
        std::string why;
        int k = 0;
        bool good = in[name == "draw" ? "shapes" : "parts"].size() && !in[name == "draw" ? "parts" : "shapes"].size() && addArt(in, c, why, k);
        if (!good && why.empty()) why = name == "draw" ? "Give a list of shapes." : "Give a list of parts.";
        std::string say = good ? (name == "draw" ? "Drawn: " : "Built: ") + std::to_string(k) + (k == 1 ? " piece." : " pieces.") : why + " Nothing was drawn.";
        return ok("{\"content\":[{\"type\":\"text\",\"text\":" + quoted(say) + "}]" + (good ? "}" : ",\"isError\":true}"));
    }
    return fail(id, -32601, "This is not supported.");
}

#ifdef MCP_MAIN
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    std::string buf;
    char b[16384];
    DWORD n;
    while (ReadFile(in, b, sizeof b, &n, nullptr) && n) {
        buf.append(b, n);
        if (buf.size() > (32u << 20)) return 1;
        size_t from = 0, e;
        for (; (e = buf.find('\n', from)) != std::string::npos; from = e + 1) {
            std::string l = trim(std::string_view(buf).substr(from, e - from));
            if (l.empty()) continue;
            std::string a = mcpAnswer(l);
            if (a.empty()) continue;
            a += '\n';
            for (size_t at = 0; at < a.size();) { DWORD w; if (!WriteFile(out, a.data() + at, (DWORD)(a.size() - at), &w, nullptr)) return 0; at += w; }
        }
        buf.erase(0, from);
    }
    return 0;
}
#endif
