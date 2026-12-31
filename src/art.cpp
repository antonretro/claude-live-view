#include "art.h"
#include <algorithm>
#include <cmath>

static const size_t MOST = 5000;

static bool colour(const J& v, uint32_t& c) {
    static const std::pair<const char*, uint32_t> N[] = {
        {"black", 0x000000}, {"white", 0xFFFFFF}, {"gray", 0x808080}, {"grey", 0x808080}, {"red", 0xE03C3C}, {"orange", 0xF28C28}, {"yellow", 0xF5CF3D}, {"green", 0x3FA65A},
        {"blue", 0x3C78D8}, {"purple", 0x8A56C9}, {"pink", 0xEE82A8}, {"brown", 0x8B5A33}, {"cyan", 0x3CBCC8}};
    std::string s = lower(trim(v.str()));
    for (auto& [n, x] : N) if (s == n) { c = x; return true; }
    if (s.size() == 4 && s[0] == '#') s = {'#', s[1], s[1], s[2], s[2], s[3], s[3]};
    if (s.size() != 7 || s[0] != '#' || s.find_first_not_of("0123456789abcdef", 1) != std::string::npos) return false;
    c = (uint32_t)strtoul(s.c_str() + 1, nullptr, 16);
    return true;
}
static float num(const J& v, float d) { double x = v.num(d); return std::isfinite(x) ? (float)std::clamp(x, -1e6, 1e6) : d; }

bool newArt(const J& in, const Canvas* last) {
    const std::string& t = in["title"].str();
    return !last || in["clear"].yes() || last->solid != (in["parts"].size() > 0) || (!t.empty() && oneLine(t, 80) != last->title);
}

bool addArt(const J& in, Canvas& c, std::string& why, int& added) {
    added = 0;
    if (!in["title"].str().empty()) c.title = hideSecrets(oneLine(in["title"].str(), 80));
    const J &sh = in["shapes"], &pt = in["parts"];
    if (!sh.size() && !pt.size()) { why = "There is nothing to draw: give a list of shapes or parts."; return false; }
    if (c.shapes.size() + c.parts.size() + sh.size() + pt.size() > MOST) { why = "This drawing is full. Start a new one with clear."; return false; }
    if (in["width"].is(J::Num)) c.w = std::clamp(num(in["width"], 1000), 50.f, 10000.f);
    if (in["height"].is(J::Num)) c.h = std::clamp(num(in["height"], 600), 50.f, 10000.f);
    if (in["background"].is(J::Str) && !colour(in["background"], c.bg)) { why = "The background must be a colour such as #ffcc00."; return false; }
    std::vector<Shape> ns;
    std::vector<Part> np;
    for (size_t i = 0; i < sh.size(); i++) {
        const J& j = sh.at(i);
        const std::string& t = j["type"].str();
        std::string here = "Shape " + std::to_string(i + 1) + ": ";
        Shape s;
        if (t == "line" || t == "polyline") s.k = t == "line" ? Shape::Line : Shape::Polyline;
        else if (t == "polygon") s.k = Shape::Polygon;
        else if (t == "rect") s.k = Shape::Rect;
        else if (t == "circle" || t == "ellipse") s.k = Shape::Ellipse;
        else if (t == "text") s.k = Shape::Text;
        else { why = here + "unknown type. Use line, polyline, polygon, rect, circle, ellipse or text."; return false; }
        s.x = num(j["x"], 0); s.y = num(j["y"], 0); s.w = num(j["w"], 0); s.h = num(j["h"], 0);
        if (t == "circle") s.w = s.h = num(j["r"], 0) * 2;           // x, y is the middle
        s.thick = std::clamp(num(j["thickness"], 3), 0.2f, 200.f);
        s.size = std::clamp(num(j["size"], 28), 4.f, 400.f);
        for (size_t k = 0; k < j["points"].size() && k < 4000; k++) {
            const J& p = j["points"].at(k);
            if (p.size() != 2) { why = here + "every point is a pair such as [10, 20]."; return false; }
            s.pts.push_back({num(p.at(0), 0), num(p.at(1), 0)});
        }
        if (s.k == Shape::Line || s.k == Shape::Polyline || s.k == Shape::Polygon) {
            if (s.pts.size() < (s.k == Shape::Polygon ? 3u : 2u)) { why = here + "it needs more points."; return false; }
        } else if (s.k == Shape::Text) {
            s.text = hideSecrets(cutUtf8(j["text"].str(), 500));
            if (s.text.empty()) { why = here + "the text is empty."; return false; }
        } else if (s.w <= 0 || s.h <= 0) { why = here + (t == "circle" ? "it needs r." : "it needs w and h."); return false; }
        s.line = j["color"].is(J::Str);
        s.filled = j["fill"].is(J::Str);
        if ((s.line && !colour(j["color"], s.color)) || (s.filled && !colour(j["fill"], s.fill))) { why = here + "a colour looks like #ffcc00 or red."; return false; }
        if (!s.line && !s.filled) s.line = true;
        ns.push_back(std::move(s));
    }
    for (size_t i = 0; i < pt.size(); i++) {
        const J& j = pt.at(i);
        const std::string& t = j["type"].str();
        std::string here = "Part " + std::to_string(i + 1) + ": ";
        Part p;
        if (t == "box") p.k = Part::Box;
        else if (t == "sphere") p.k = Part::Sphere;
        else if (t == "cylinder") p.k = Part::Cylinder;
        else if (t == "cone") p.k = Part::Cone;
        else { why = here + "unknown type. Use box, sphere, cylinder or cone."; return false; }
        p.at3 = {num(j["x"], 0), num(j["y"], 0), num(j["z"], 0)};
        p.size = {num(j["w"], 1), num(j["h"], p.k == Part::Sphere ? num(j["w"], 1) : 1), num(j["d"], num(j["w"], 1))};
        if (p.size.x <= 0 || p.size.y <= 0 || p.size.z <= 0) { why = here + "w, h and d must be above 0."; return false; }
        p.turn = num(j["turn"], 0); p.tilt = num(j["tilt"], 0);
        if (j["color"].is(J::Str) && !colour(j["color"], p.color)) { why = here + "a colour looks like #ffcc00 or red."; return false; }
        np.push_back(p);
    }
    added = (int)(ns.size() + np.size());
    c.solid = !np.empty();
    for (auto& s : ns) c.shapes.push_back(std::move(s));
    for (auto& p : np) c.parts.push_back(p);
    c.version++;
    return true;
}

void partsMesh(const Canvas& c, i64 now, Mesh& m) {
    m = Mesh{};
    V3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    const float PI = 3.14159265f;
    for (auto& p : c.parts) {
        float a = p.turn * PI / 180, b = p.tilt * PI / 180, ca = cosf(a), sa = sinf(a), cb = cosf(b), sb = sinf(b);
        bool seen = now >= p.at;
        int first = (int)m.v.size(), mat = (int)m.mats.size();
        if (seen) m.mats.push_back({-1, (p.color >> 16 & 255) / 255.f, (p.color >> 8 & 255) / 255.f, (p.color & 255) / 255.f, 1});
        auto put = [&](float x, float y, float z) {      // -0.5 .. 0.5
            x *= p.size.x; y *= p.size.y; z *= p.size.z;
            float x1 = x * cb - y * sb, y1 = x * sb + y * cb;
            V3 q{x1 * ca + z * sa + p.at3.x, y1 + p.at3.y, -x1 * sa + z * ca + p.at3.z};
            lo = {std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)};
            hi = {std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)};
            Vtx v;
            v.p = q;
            if (seen) m.v.push_back(v);
        };
        auto tri = [&](int i, int j, int k) { if (seen) { for (int q : {i, j, k}) m.idx.push_back(first + q); m.triMat.push_back(mat); } };
        auto quad = [&](int i, int j, int k, int l) { tri(i, j, k); tri(i, k, l); };
        if (p.k == Part::Box) {
            for (int i = 0; i < 8; i++) put(i & 1 ? .5f : -.5f, i & 2 ? .5f : -.5f, i & 4 ? .5f : -.5f);
            quad(0, 2, 3, 1); quad(4, 5, 7, 6); quad(0, 1, 5, 4); quad(2, 6, 7, 3); quad(0, 4, 6, 2); quad(1, 3, 7, 5);
        } else {
            const int n = 24, rings = p.k == Part::Sphere ? 12 : 1;
            for (int r = 0; r <= rings; r++) for (int i = 0; i < n; i++) {
                float t = 2 * PI * i / n, y = (float)r / rings - .5f, w = .5f;
                if (p.k == Part::Sphere) { float u = PI * r / rings; y = -cosf(u) * .5f; w = sinf(u) * .5f; }
                else if (p.k == Part::Cone && r) w = 0;
                put(cosf(t) * w, y, sinf(t) * w);
            }
            for (int r = 0; r < rings; r++) for (int i = 0; i < n; i++) quad(r * n + i, (r + 1) * n + i, (r + 1) * n + (i + 1) % n, r * n + (i + 1) % n);
            if (p.k != Part::Sphere) for (int i = 1; i + 1 < n; i++) { tri(0, i, i + 1); if (p.k == Part::Cylinder) tri(n, n + i + 1, n + i); }
        }
    }
    m.mid = {(lo.x + hi.x) / 2, (lo.y + hi.y) / 2, (lo.z + hi.z) / 2};
    float x = hi.x - lo.x, y = hi.y - lo.y, z = hi.z - lo.z;
    m.radius = std::max(1e-6f, sqrtf(x * x + y * y + z * z) / 2);
}
