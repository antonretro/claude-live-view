#include "mesh.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>

static const size_t MAXTRI = 1500000;

struct M4 { float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; };   // column order, as in glTF
static M4 mul(const M4& a, const M4& b) {
    M4 r;
    for (int c = 0; c < 4; c++) for (int i = 0; i < 4; i++) {
        float s = 0;
        for (int k = 0; k < 4; k++) s += a.m[k * 4 + i] * b.m[c * 4 + k];
        r.m[c * 4 + i] = s;
    }
    return r;
}
static V3 apply(const M4& a, V3 p) {
    return {a.m[0] * p.x + a.m[4] * p.y + a.m[8] * p.z + a.m[12], a.m[1] * p.x + a.m[5] * p.y + a.m[9] * p.z + a.m[13],
            a.m[2] * p.x + a.m[6] * p.y + a.m[10] * p.z + a.m[14]};
}
static M4 move(float x, float y, float z) { M4 r; r.m[12] = x; r.m[13] = y; r.m[14] = z; return r; }
static M4 turn(int axis, float deg) {
    M4 r;
    float a = deg * 3.14159265f / 180, c = cosf(a), s = sinf(a);
    int i = (axis + 1) % 3, j = (axis + 2) % 3;
    r.m[i * 4 + i] = c; r.m[j * 4 + j] = c;
    r.m[i * 4 + j] = s; r.m[j * 4 + i] = -s;
    return r;
}
static V3 sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

static std::string base64(std::string_view s) {
    std::string r;
    unsigned v = 0;
    int n = 0;
    for (char c : s) {
        int d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' || c == '-' ? 62 : c == '/' || c == '_' ? 63 : -1;
        if (d < 0) continue;
        v = v << 6 | d;
        if ((n += 6) >= 8) { n -= 8; r += (char)(v >> n); }
    }
    return r;
}
static bool uriData(const std::string& uri, const std::string& dir, std::string& out) {
    if (startsWith(uri, "data:")) {
        size_t c = uri.find(',');
        if (c == std::string::npos) return false;
        out = base64(std::string_view(uri).substr(c + 1));
        return true;
    }
    std::string p;
    for (size_t i = 0; i < uri.size(); i++) {
        if (uri[i] == '%' && i + 2 < uri.size()) { p += (char)strtol(uri.substr(i + 1, 2).c_str(), nullptr, 16); i += 2; }
        else p += uri[i];
    }
    // only files next to the model, never an address elsewhere
    if (has(p, ":") || startsWith(p, "/") || startsWith(p, "\\")) return false;
    return readWhole(dir + "\\" + p, 200u << 20, out);
}
static void tri(Mesh& m, int a, int b, int c, int mat) {
    if (m.triMat.size() >= MAXTRI) return;
    m.idx.push_back(a); m.idx.push_back(b); m.idx.push_back(c);
    m.triMat.push_back(mat);
}

// ------------------------------------------------------------------- glTF

static void loadGltf(Mesh& m, const std::string& path, bool glb) {
    std::string file, bin;
    if (!readWhole(path, 160u << 20, file)) { m.error = "This model is too big to show here."; return; }
    J j;
    if (glb) {
        if (file.size() < 20 || memcmp(file.data(), "glTF", 4)) { m.error = "This file is not finished yet."; return; }
        size_t p = 12;
        std::string_view js;
        while (p + 8 <= file.size()) {
            uint32_t n, t;
            memcpy(&n, &file[p], 4);
            memcpy(&t, &file[p + 4], 4);
            if (p + 8 + (size_t)n > file.size()) break;
            if (t == 0x4E4F534A) js = std::string_view(file).substr(p + 8, n);
            else if (t == 0x004E4942 && bin.empty()) bin = file.substr(p + 8, n);
            p += 8 + n;
        }
        if (!parseJson(js, j, true)) { m.error = "This file is not finished yet."; return; }
    } else if (!parseJson(file, j, true)) { m.error = "This file is not finished yet."; return; }
    for (auto& e : j["extensionsRequired"].a) if (has(e.str(), "draco") || has(e.str(), "meshopt")) { m.error = "This model is packed in a way that cannot be shown here."; return; }
    std::string dir = parentDir(path);
    std::vector<std::string> bufs;
    for (auto& b : j["buffers"].a) {
        std::string d;
        if (b["uri"].is(J::Str)) uriData(b["uri"].str(), dir, d); else d = bin;
        bufs.push_back(std::move(d));
    }
    auto view = [&](int i) -> std::string_view {
        const J& v = j["bufferViews"].at(i);
        size_t b = (size_t)v["buffer"].num(), o = (size_t)v["byteOffset"].num(), n = (size_t)v["byteLength"].num();
        if (b >= bufs.size() || o > bufs[b].size() || n > bufs[b].size() - o) return {};
        return std::string_view(bufs[b]).substr(o, n);
    };
    auto read = [&](const J& acc, int want, std::vector<float>& out) {
        out.clear();
        size_t n = (size_t)acc["count"].num();
        const std::string& ty = acc["type"].str();
        int nc = ty == "SCALAR" ? 1 : ty == "VEC2" ? 2 : ty == "VEC3" ? 3 : ty == "VEC4" ? 4 : ty == "MAT4" ? 16 : 0;
        int ct = (int)acc["componentType"].num(), sz = ct == 5126 || ct == 5125 ? 4 : ct == 5122 || ct == 5123 ? 2 : 1;
        if (!nc || !n || n > 20000000 || !acc["bufferView"].is(J::Num)) return 0;
        std::string_view d = view((int)acc["bufferView"].num());
        size_t st = (size_t)j["bufferViews"].at((size_t)acc["bufferView"].num())["byteStride"].num();
        if (!st) st = nc * sz;
        size_t o = (size_t)acc["byteOffset"].num();
        if (d.size() < o + (n - 1) * st + nc * sz) return 0;
        bool norm = acc["normalized"].yes();
        int c = std::min(nc, want);
        out.resize(n * want, want == 4 ? 1.f : 0.f);
        for (size_t i = 0; i < n; i++) for (int k = 0; k < c; k++) {
            const char* p = d.data() + o + i * st + k * sz;
            float f = 0;
            switch (ct) {
            case 5126: memcpy(&f, p, 4); break;
            case 5125: { uint32_t v; memcpy(&v, p, 4); f = (float)v; break; }
            case 5123: { uint16_t v; memcpy(&v, p, 2); f = norm ? v / 65535.f : v; break; }
            case 5122: { int16_t v; memcpy(&v, p, 2); f = norm ? v / 32767.f : v; break; }
            case 5121: f = norm ? (uint8_t)*p / 255.f : (uint8_t)*p; break;
            case 5120: f = norm ? (int8_t)*p / 127.f : (int8_t)*p; break;
            }
            out[i * want + k] = f;
        }
        return nc;
    };
    for (auto& im : j["images"].a) {
        Image t;
        if (im["bufferView"].is(J::Num)) { auto d = view((int)im["bufferView"].num()); decodeImage(d.data(), d.size(), 1024, t); }
        else { std::string d; if (uriData(im["uri"].str(), dir, d)) decodeImage(d.data(), d.size(), 1024, t); }
        m.tex.push_back(std::move(t));
    }
    for (auto& mt : j["materials"].a) {
        Mat q;
        const J& pbr = mt["pbrMetallicRoughness"];
        q.r = q.g = q.b = 1;
        const J& f = pbr["baseColorFactor"];
        if (f.size() >= 3) { q.r = sqrtf((float)f.at(0).num()); q.g = sqrtf((float)f.at(1).num()); q.b = sqrtf((float)f.at(2).num()); q.a = (float)f.at(3).num(1); }
        const J& e = mt["emissiveFactor"];
        if (e.size() >= 3 && q.r + q.g + q.b < 0.1f) { q.r = (float)e.at(0).num(); q.g = (float)e.at(1).num(); q.b = (float)e.at(2).num(); }
        if (pbr["baseColorTexture"]["index"].is(J::Num)) {
            const J& t = j["textures"].at((size_t)pbr["baseColorTexture"]["index"].num());
            const J& src = t["source"].is(J::Num) ? t["source"] : t["extensions"]["EXT_texture_webp"]["source"];
            if (src.is(J::Num) && src.num() < m.tex.size()) q.tex = (int)src.num();
        }
        m.mats.push_back(q);
    }
    m.mats.push_back(Mat{});
    int noMat = (int)m.mats.size() - 1;

    const auto& nodes = j["nodes"].a;
    std::vector<M4> world(nodes.size());
    std::vector<char> seen(nodes.size(), 0);
    std::vector<int> order;
    std::function<void(int, const M4&, int)> walk = [&](int i, const M4& up, int depth) {
        if (i < 0 || i >= (int)nodes.size() || seen[i] || depth > 200) return;
        seen[i] = 1;
        const J& n = nodes[i];
        M4 l;
        if (n["matrix"].size() == 16) for (int k = 0; k < 16; k++) l.m[k] = (float)n["matrix"].at(k).num();
        else {
            const J &t = n["translation"], &r = n["rotation"], &s = n["scale"];
            float x = (float)r.at(0).num(), y = (float)r.at(1).num(), z = (float)r.at(2).num(), w = (float)r.at(3).num(1);
            float sx = (float)s.at(0).num(1), sy = (float)s.at(1).num(1), sz = (float)s.at(2).num(1);
            float q[16] = {(1 - 2 * (y * y + z * z)) * sx, 2 * (x * y + z * w) * sx, 2 * (x * z - y * w) * sx, 0,
                           2 * (x * y - z * w) * sy, (1 - 2 * (x * x + z * z)) * sy, 2 * (y * z + x * w) * sy, 0,
                           2 * (x * z + y * w) * sz, 2 * (y * z - x * w) * sz, (1 - 2 * (x * x + y * y)) * sz, 0,
                           (float)t.at(0).num(), (float)t.at(1).num(), (float)t.at(2).num(), 1};
            memcpy(l.m, q, sizeof q);
        }
        world[i] = mul(up, l);
        order.push_back(i);
        for (auto& c : n["children"].a) walk((int)c.num(), world[i], depth + 1);
    };
    const J& sc = j["scenes"].at((size_t)j["scene"].num());
    for (auto& r : sc["nodes"].a) walk((int)r.num(), M4(), 0);
    if (order.empty()) for (size_t i = 0; i < nodes.size(); i++) walk((int)i, M4(), 0);

    std::vector<float> pos, uv, col, jn, wt, ib;
    for (int ni : order) {
        const J& n = nodes[ni];
        if (!n["mesh"].is(J::Num)) continue;
        std::vector<M4> bones;
        if (n["skin"].is(J::Num)) {
            const J& sk = j["skins"].at((size_t)n["skin"].num());
            read(j["accessors"].at((size_t)sk["inverseBindMatrices"].num()), 16, ib);
            for (size_t k = 0; k < sk["joints"].size(); k++) {
                M4 inv;
                if (sk["inverseBindMatrices"].is(J::Num) && ib.size() >= (k + 1) * 16) memcpy(inv.m, &ib[k * 16], 64);
                size_t jt = (size_t)sk["joints"].at(k).num();
                bones.push_back(jt < world.size() ? mul(world[jt], inv) : inv);
            }
        }
        for (auto& pr : j["meshes"].at((size_t)n["mesh"].num())["primitives"].a) {
            int mode = (int)pr["mode"].num(4);
            if (mode < 4) continue;
            const J& at = pr["attributes"];
            if (!at["POSITION"].is(J::Num)) continue;
            auto acc = [&](const char* k) -> const J& { return at[k].is(J::Num) ? j["accessors"].at((size_t)at[k].num()) : at["-"]; };
            if (!read(acc("POSITION"), 3, pos)) continue;
            size_t cnt = pos.size() / 3;
            int hasUv = read(acc("TEXCOORD_0"), 2, uv), hasCol = read(acc("COLOR_0"), 4, col);
            int hasJ = bones.empty() ? 0 : read(acc("JOINTS_0"), 4, jn), hasW = bones.empty() ? 0 : read(acc("WEIGHTS_0"), 4, wt);
            int base = (int)m.v.size();
            for (size_t i = 0; i < cnt; i++) {
                Vtx x;
                V3 p{pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2]};
                if (hasJ && hasW && jn.size() >= (i + 1) * 4 && wt.size() >= (i + 1) * 4) {
                    V3 s;
                    float tot = 0;
                    for (int k = 0; k < 4; k++) {
                        float w = wt[i * 4 + k];
                        size_t b = (size_t)jn[i * 4 + k];
                        if (w <= 0 || b >= bones.size()) continue;
                        V3 q = apply(bones[b], p);
                        s.x += q.x * w; s.y += q.y * w; s.z += q.z * w; tot += w;
                    }
                    x.p = tot > 0 ? V3{s.x / tot, s.y / tot, s.z / tot} : apply(world[ni], p);
                } else x.p = apply(world[ni], p);
                if (hasUv && uv.size() >= (i + 1) * 2) { x.u = uv[i * 2]; x.v = uv[i * 2 + 1]; }
                if (hasCol && col.size() >= (i + 1) * 4) {
                    auto b = [&](int k) { return (uint32_t)(sqrtf(std::clamp(col[i * 4 + k], 0.f, 1.f)) * 255); };
                    x.col = 0xFF000000u | b(0) << 16 | b(1) << 8 | b(2);
                }
                m.v.push_back(x);
            }
            int mat = pr["material"].is(J::Num) && pr["material"].num() < noMat ? (int)pr["material"].num() : noMat;
            std::vector<int> ix;
            if (pr["indices"].is(J::Num)) {
                std::vector<float> f;
                // floats are exact up to 16 million, more than any model here has
                read(j["accessors"].at((size_t)pr["indices"].num()), 1, f);
                for (float q : f) ix.push_back((size_t)q < cnt ? (int)q : 0);
            } else for (size_t i = 0; i < cnt; i++) ix.push_back((int)i);
            if (mode == 4) for (size_t i = 0; i + 2 < ix.size(); i += 3) tri(m, base + ix[i], base + ix[i + 1], base + ix[i + 2], mat);
            else for (size_t i = 2; i < ix.size(); i++) tri(m, base + (mode == 6 ? ix[0] : ix[i - 2]), base + ix[i - 1], base + ix[i], mat);
        }
    }
}

// -------------------------------------------------------------- obj and stl

static void loadObj(Mesh& m, const std::string& path) {
    std::string t;
    if (!readWhole(path, 120u << 20, t)) { m.error = "This model is too big to show here."; return; }
    std::vector<V3> p;
    std::vector<uint32_t> pc;
    std::vector<std::pair<float, float>> uv;
    std::map<std::string, int> mats;
    std::string dir = parentDir(path);
    m.mats.push_back(Mat{});
    int cur = 0;
    auto lib = [&](const std::string& f) {
        std::string q;
        if (!uriData(f, dir, q)) return;
        Mat* c = nullptr;
        size_t i = 0;
        while (i < q.size()) {
            size_t e = std::min(q.find('\n', i), q.size());
            std::string l = trim(q.substr(i, e - i));
            i = e + 1;
            if (startsWith(l, "newmtl ")) { mats[trim(l.substr(7))] = (int)m.mats.size(); m.mats.push_back(Mat{}); c = &m.mats.back(); }
            else if (c && startsWith(l, "Kd ")) sscanf(l.c_str() + 3, "%f %f %f", &c->r, &c->g, &c->b);
            else if (c && startsWith(l, "map_Kd ")) {
                Image im;
                std::string d;
                if (uriData(trim(l.substr(7)), dir, d) && decodeImage(d.data(), d.size(), 1024, im)) { c->tex = (int)m.tex.size(); c->r = c->g = c->b = 1; m.tex.push_back(std::move(im)); }
            }
        }
    };
    size_t i = 0;
    while (i < t.size()) {
        size_t e = std::min(t.find('\n', i), t.size());
        t[std::min(e, t.size() - 1)] = 0;
        const char* s = t.c_str() + i;
        i = e + 1;
        while (*s == ' ' || *s == '\t') s++;
        if (s[0] == 'v' && s[1] == ' ') {
            V3 a;
            float r, g, b;
            int n = sscanf(s + 2, "%f %f %f %f %f %f", &a.x, &a.y, &a.z, &r, &g, &b);
            p.push_back(a);
            auto by = [](float f) { return (uint32_t)(std::clamp(f, 0.f, 1.f) * 255); };
            pc.push_back(n == 6 ? 0xFF000000u | by(r) << 16 | by(g) << 8 | by(b) : 0xFFFFFFFFu);
        } else if (s[0] == 'v' && s[1] == 't') { float a = 0, b = 0; sscanf(s + 2, "%f %f", &a, &b); uv.push_back({a, 1 - b}); }
        else if (s[0] == 'f' && s[1] == ' ') {
            s += 2;
            int first = -1, prev = -1;
            while (*s) {
                char* q;
                long a = strtol(s, &q, 10), b = 0;
                if (q == s) break;
                if (*q == '/') { char* z; b = strtol(q + 1, &z, 10); q = z; if (*q == '/') { strtol(q + 1, &z, 10); q = z; } }
                s = q;
                while (*s && *s != ' ' && *s != '\t') s++;
                while (*s == ' ' || *s == '\t' || *s == '\r') s++;
                if (a < 0) a += (long)p.size() + 1;
                if (b < 0) b += (long)uv.size() + 1;
                if (a < 1 || a > (long)p.size()) continue;
                Vtx x;
                x.p = p[a - 1]; x.col = pc[a - 1];
                if (b >= 1 && b <= (long)uv.size()) { x.u = uv[b - 1].first; x.v = uv[b - 1].second; }
                m.v.push_back(x);
                int id = (int)m.v.size() - 1;
                if (first < 0) first = id; else { if (prev != first) tri(m, first, prev, id, cur); }
                prev = id;
            }
        } else if (!strncmp(s, "usemtl ", 7)) { auto it = mats.find(trim(s + 7)); cur = it == mats.end() ? 0 : it->second; }
        else if (!strncmp(s, "mtllib ", 7)) lib(trim(s + 7));
    }
}
static void loadStl(Mesh& m, const std::string& path) {
    std::string t;
    if (!readWhole(path, 120u << 20, t)) { m.error = "This model is too big to show here."; return; }
    m.mats.push_back(Mat{});
    uint32_t n = 0;
    if (t.size() > 84) memcpy(&n, &t[80], 4);
    auto add = [&](V3 a) { Vtx x; x.p = {a.x, a.z, -a.y}; m.v.push_back(x); };
    if (n && t.size() == 84 + (size_t)n * 50) {
        for (uint32_t i = 0; i < n; i++) for (int k = 0; k < 3; k++) { V3 a; memcpy(&a, &t[84 + (size_t)i * 50 + 12 + k * 12], 12); add(a); }
    } else {
        size_t i = 0;
        while ((i = t.find("vertex", i)) != std::string::npos) { V3 a; i += 6; sscanf(t.c_str() + i, "%f %f %f", &a.x, &a.y, &a.z); add(a); }
    }
    for (int i = 0; i + 2 < (int)m.v.size(); i += 3) tri(m, i, i + 1, i + 2, 0);
}

// -------------------------------------------------------------- Blockbench

static void loadBb(Mesh& m, const std::string& path) {
    std::string t;
    J j;
    if (!readWhole(path, 80u << 20, t) || !parseJson(t, j, true)) { m.error = "This file is not finished yet."; return; }
    float rw = (float)j["resolution"]["width"].num(16), rh = (float)j["resolution"]["height"].num(16);
    std::vector<std::pair<float, float>> tsz;
    for (auto& x : j["textures"].a) {
        Image im;
        std::string d;
        if (uriData(x["source"].str(), parentDir(path), d)) decodeImage(d.data(), d.size(), 2048, im);
        tsz.push_back({(float)x["uv_width"].num(rw), (float)x["uv_height"].num(rh)});
        Mat q;
        q.tex = (int)m.tex.size();
        q.r = q.g = q.b = 1;
        m.tex.push_back(std::move(im));
        m.mats.push_back(q);
    }
    int none = (int)m.mats.size();
    m.mats.push_back(Mat{});
    std::map<std::string, const J*> el, grp;
    for (auto& e : j["elements"].a) el[e["uuid"].str()] = &e;
    for (auto& g : j["groups"].a) grp[g["uuid"].str()] = &g;
    auto rot = [](const J& o, const J& r) {
        float x = (float)o.at(0).num(), y = (float)o.at(1).num(), z = (float)o.at(2).num();
        M4 q = move(x, y, z);
        q = mul(q, turn(2, (float)r.at(2).num()));
        q = mul(q, turn(1, (float)r.at(1).num()));
        q = mul(q, turn(0, (float)r.at(0).num()));
        return mul(q, move(-x, -y, -z));
    };
    auto element = [&](const J& e, const M4& up) {
        if (e["visibility"].is(J::Bool) && !e["visibility"].yes()) return;
        auto matOf = [&](const J& f) { return f["texture"].is(J::Num) && f["texture"].num() >= 0 && f["texture"].num() < none ? (int)f["texture"].num() : none; };
        if (e["type"].str() == "mesh") {
            const J& o = e["origin"];
            M4 w = mul(up, mul(rot(o, e["rotation"]), move((float)o.at(0).num(), (float)o.at(1).num(), (float)o.at(2).num())));
            for (auto& kv : e["faces"].o) {
                const J& f = kv.second;
                int mt = matOf(f);
                std::vector<int> id;
                for (auto& k : f["vertices"].a) {
                    const J& p = e["vertices"][k.str().c_str()];
                    const J& u = f["uv"][k.str().c_str()];
                    Vtx x;
                    x.p = apply(w, {(float)p.at(0).num(), (float)p.at(1).num(), (float)p.at(2).num()});
                    if (mt < none) { x.u = (float)u.at(0).num() / tsz[mt].first; x.v = (float)u.at(1).num() / tsz[mt].second; }
                    m.v.push_back(x);
                    id.push_back((int)m.v.size() - 1);
                }
                if (id.size() >= 3) tri(m, id[0], id[1], id[2], mt);
                if (id.size() == 4) {
                    // corners are not always stored in order: use the shorter split
                    tri(m, id[0], id[2], id[3], mt);
                    V3 a = m.v[id[0]].p, b = m.v[id[1]].p, c = m.v[id[2]].p, d = m.v[id[3]].p;
                    V3 n1 = cross(sub(b, a), sub(c, a)), n2 = cross(sub(c, a), sub(d, a));
                    if (n1.x * n2.x + n1.y * n2.y + n1.z * n2.z < 0) tri(m, id[1], id[2], id[3], mt);
                }
            }
            return;
        }
        if (e["from"].size() < 3 || e["to"].size() < 3) return;
        M4 w = mul(up, rot(e["origin"], e["rotation"]));
        float g = (float)e["inflate"].num();
        float x1 = (float)e["from"].at(0).num() - g, y1 = (float)e["from"].at(1).num() - g, z1 = (float)e["from"].at(2).num() - g;
        float x2 = (float)e["to"].at(0).num() + g, y2 = (float)e["to"].at(1).num() + g, z2 = (float)e["to"].at(2).num() + g;
        struct F { const char* n; V3 c[4]; } fs[6] = {   // top left, top right, bottom right, bottom left
            {"north", {{x2, y2, z1}, {x1, y2, z1}, {x1, y1, z1}, {x2, y1, z1}}}, {"south", {{x1, y2, z2}, {x2, y2, z2}, {x2, y1, z2}, {x1, y1, z2}}},
            {"east", {{x2, y2, z2}, {x2, y2, z1}, {x2, y1, z1}, {x2, y1, z2}}},  {"west", {{x1, y2, z1}, {x1, y2, z2}, {x1, y1, z2}, {x1, y1, z1}}},
            {"up", {{x1, y2, z1}, {x2, y2, z1}, {x2, y2, z2}, {x1, y2, z2}}},    {"down", {{x1, y1, z2}, {x2, y1, z2}, {x2, y1, z1}, {x1, y1, z1}}}};
        for (auto& f : fs) {
            const J& q = e["faces"][f.n];
            if (!q || q["texture"].is(J::Null)) continue;
            int mt = matOf(q);
            float tw = mt < none ? tsz[mt].first : 1, th = mt < none ? tsz[mt].second : 1;
            float u1 = (float)q["uv"].at(0).num() / tw, v1 = (float)q["uv"].at(1).num() / th, u2 = (float)q["uv"].at(2).num() / tw, v2 = (float)q["uv"].at(3).num() / th;
            float U[4] = {u1, u2, u2, u1}, V[4] = {v1, v1, v2, v2};
            int r = ((int)q["rotation"].num() / 90) & 3, b = (int)m.v.size();
            for (int k = 0; k < 4; k++) {
                Vtx x;
                x.p = apply(w, f.c[k]);
                x.u = U[(k + 4 - r) & 3]; x.v = V[(k + 4 - r) & 3];
                m.v.push_back(x);
            }
            tri(m, b, b + 1, b + 2, mt);
            tri(m, b, b + 2, b + 3, mt);
        }
    };
    std::map<std::string, bool> used;
    std::function<void(const J&, const M4&, int)> walk = [&](const J& n, const M4& up, int d) {
        if (d > 60) return;
        if (n.is(J::Str)) { auto it = el.find(n.str()); if (it != el.end()) { used[n.str()] = true; element(*it->second, up); } return; }
        const J* g = &n;
        auto it = grp.find(n["uuid"].str());
        if (!n["origin"] && it != grp.end()) g = it->second;
        M4 w = mul(up, rot((*g)["origin"], (*g)["rotation"]));
        for (auto& c : n["children"].a) walk(c, w, d + 1);
    };
    for (auto& n : j["outliner"].a) walk(n, M4(), 0);
    if (used.empty()) for (auto& e : j["elements"].a) element(e, M4());
}

std::shared_ptr<Mesh> loadMesh(const std::string& path) {
    auto m = std::make_shared<Mesh>();
    std::string e = extOf(path);
    if (e == "glb") loadGltf(*m, path, true);
    else if (e == "gltf") loadGltf(*m, path, false);
    else if (e == "obj") loadObj(*m, path);
    else if (e == "stl") loadStl(*m, path);
    else if (e == "bbmodel") loadBb(*m, path);
    else m->error = e == "blend" ? "Blender project. It can only be opened in Blender." : "This kind of model cannot be shown here.";
    if (m->error.empty() && m->triMat.empty()) m->error = "There is no shape in this file.";
    if (!m->error.empty()) return m;
    V3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (int i : m->idx) {
        V3 p = m->v[i].p;
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    m->mid = {(lo.x + hi.x) / 2, (lo.y + hi.y) / 2, (lo.z + hi.z) / 2};
    V3 d = sub(hi, lo);
    m->radius = std::max(1e-6f, sqrtf(d.x * d.x + d.y * d.y + d.z * d.z) / 2);
    return m;
}

// ------------------------------------------------------------------ drawing

void drawMesh(const Mesh& m, int W0, int H0, float yaw, float pitch, float zoom, bool fine, Image& out) {
    int ss = fine ? 2 : 1, w = W0 * ss, h = H0 * ss;
    std::vector<uint32_t> px((size_t)w * h, 0);
    std::vector<float> zb((size_t)w * h, 1e30f);
    float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch);
    float dist = 3.4f, scale = std::min(w, h) * 0.5f * dist * 0.92f * zoom;
    struct S { float x, y, z; };
    std::vector<S> sc(m.v.size());
    for (size_t i = 0; i < m.v.size(); i++) {
        V3 p = sub(m.v[i].p, m.mid);
        float k = 1 / m.radius;
        p.x *= k; p.y *= k; p.z *= k;
        float x = p.x * cy + p.z * sy, z = -p.x * sy + p.z * cy;
        float y = p.y * cp - z * sp;
        z = p.y * sp + z * cp;
        float d = dist - z;
        sc[i] = d > 0.05f ? S{w * 0.5f + x * scale / d, h * 0.5f - y * scale / d, d} : S{0, 0, -1};
    }
    for (int pass = 0; pass < 2; pass++) for (size_t t = 0; t < m.triMat.size(); t++) {
        const Mat& mt = m.mats[m.triMat[t]];
        bool glass = mt.a < 0.99f && mt.tex < 0;
        if (glass != (pass == 1)) continue;
        int i0 = m.idx[t * 3], i1 = m.idx[t * 3 + 1], i2 = m.idx[t * 3 + 2];
        S a = sc[i0], b = sc[i1], c = sc[i2];
        if (a.z < 0 || b.z < 0 || c.z < 0) continue;
        float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (area == 0) continue;
        int x0 = std::max(0, (int)floorf(std::min({a.x, b.x, c.x}))), x1 = std::min(w - 1, (int)ceilf(std::max({a.x, b.x, c.x})));
        int y0 = std::max(0, (int)floorf(std::min({a.y, b.y, c.y}))), y1 = std::min(h - 1, (int)ceilf(std::max({a.y, b.y, c.y})));
        if (x0 > x1 || y0 > y1) continue;
        // light: from the upper left in front of the viewer, both sides lit
        V3 n = cross(sub(m.v[i1].p, m.v[i0].p), sub(m.v[i2].p, m.v[i0].p));
        float l = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z);
        if (l <= 0) continue;
        float nx = (n.x * cy + n.z * sy) / l, nz0 = (-n.x * sy + n.z * cy) / l, ny = (n.y / l) * cp - nz0 * sp, nz = (n.y / l) * sp + nz0 * cp;
        if (nz < 0) { nx = -nx; ny = -ny; nz = -nz; }
        float li = 0.42f + 0.62f * std::max(0.f, -0.42f * nx + 0.62f * ny + 0.66f * nz);
        const Image* tx = mt.tex >= 0 && mt.tex < (int)m.tex.size() && m.tex[mt.tex].w ? &m.tex[mt.tex] : nullptr;
        const Vtx &A = m.v[i0], &B = m.v[i1], &C = m.v[i2];
        bool vc = (A.col & B.col & C.col) != 0xFFFFFFFFu;
        float inv = 1 / area, za = 1 / a.z, zbv = 1 / b.z, zc = 1 / c.z;
        for (int y = y0; y <= y1; y++) {
            float py = y + 0.5f;
            for (int x = x0; x <= x1; x++) {
                float qx = x + 0.5f;
                float w0 = ((b.x - qx) * (c.y - py) - (b.y - py) * (c.x - qx)) * inv;
                float w1 = ((c.x - qx) * (a.y - py) - (c.y - py) * (a.x - qx)) * inv;
                float w2 = 1 - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                float iz = w0 * za + w1 * zbv + w2 * zc, z = 1 / iz;
                size_t o = (size_t)y * w + x;
                if (z >= zb[o]) continue;
                float r = mt.r, g = mt.g, bl = mt.b, k0 = w0 * za * z, k1 = w1 * zbv * z, k2 = w2 * zc * z;
                if (tx) {
                    float u = A.u * k0 + B.u * k1 + C.u * k2, v = A.v * k0 + B.v * k1 + C.v * k2;
                    u -= floorf(u); v -= floorf(v);
                    uint32_t p = tx->px[(size_t)std::min(tx->h - 1, (int)(v * tx->h)) * tx->w + std::min(tx->w - 1, (int)(u * tx->w))];
                    if ((p >> 24) < 100) continue;
                    r *= ((p >> 16) & 255) / 255.f; g *= ((p >> 8) & 255) / 255.f; bl *= (p & 255) / 255.f;
                }
                if (vc) {
                    auto ch = [&](int s) { return (((A.col >> s) & 255) * k0 + ((B.col >> s) & 255) * k1 + ((C.col >> s) & 255) * k2) / 255.f; };
                    r *= ch(16); g *= ch(8); bl *= ch(0);
                }
                auto by = [&](float f) { return (uint32_t)std::min(255.f, f * li * 255.f); };
                uint32_t q = 0xFF000000u | by(r) << 16 | by(g) << 8 | by(bl);
                if (glass) {
                    uint32_t d = px[o];
                    float al = std::max(0.15f, mt.a);
                    auto mx = [&](int s) { return (uint32_t)(((q >> s) & 255) * al + ((d >> s) & 255) * (1 - al)) << s; };
                    px[o] = mx(24) | mx(16) | mx(8) | mx(0);
                } else { px[o] = q; zb[o] = z; }
            }
        }
    }
    out.w = W0; out.h = H0;
    if (ss == 1) { out.px = std::move(px); return; }
    out.px.assign((size_t)W0 * H0, 0);
    for (int y = 0; y < H0; y++) for (int x = 0; x < W0; x++) {
        const uint32_t *p = &px[(size_t)y * 2 * w + x * 2], *q = p + w;
        uint32_t r = 0;
        for (int s = 0; s < 32; s += 8) r |= ((((p[0] >> s) & 255) + ((p[1] >> s) & 255) + ((q[0] >> s) & 255) + ((q[1] >> s) & 255) + 2) / 4) << s;
        out.px[(size_t)y * W0 + x] = r;
    }
}
