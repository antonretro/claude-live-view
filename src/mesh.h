// 3D models: loading (.glb .gltf .obj .stl .bbmodel) and drawing them into a
// picture with the processor. Nothing runs unless a new view is asked for.
#pragma once
#include "util.h"
#include <memory>

struct Image { int w = 0, h = 0; std::vector<uint32_t> px; };   // BGRA, premultiplied
bool decodeImage(const void* data, size_t n, int maxSide, Image& out);   // in media.cpp

struct V3 { float x = 0, y = 0, z = 0; };
struct Vtx { V3 p; float u = 0, v = 0; uint32_t col = 0xFFFFFFFF; };
struct Mat { int tex = -1; float r = 0.8f, g = 0.8f, b = 0.8f, a = 1; };
struct Mesh {
    std::vector<Vtx> v;
    std::vector<int> idx;        // three per triangle
    std::vector<int> triMat;     // one per triangle
    std::vector<Mat> mats;
    std::vector<Image> tex;
    V3 mid;
    float radius = 1;
    std::string error;
};
std::shared_ptr<Mesh> loadMesh(const std::string& path);
void drawMesh(const Mesh& m, int w, int h, float yaw, float pitch, float zoom, bool fine, Image& out);
