// Drawings that Claude makes with the tools "draw" (flat) and "build" (3D).
// The tool server checks them, the window reads them from the session and shows them.
#pragma once
#include "mesh.h"

struct Shape {
    enum K : char { Line, Rect, Ellipse, Polygon, Polyline, Text } k = Line;
    float x = 0, y = 0, w = 0, h = 0, size = 28, thick = 3;
    std::vector<std::pair<float, float>> pts;
    std::string text;
    uint32_t color = 0, fill = 0;      // RRGGBB
    bool line = false, filled = false;
    i64 at = 0;                        // when it appears
};
struct Part {
    enum K : char { Box, Sphere, Cylinder, Cone } k = Box;
    V3 at3, size{1, 1, 1};
    float turn = 0, tilt = 0;          // degrees
    uint32_t color = 0xB0B4C0;
    i64 at = 0;
};
struct Canvas {
    u64 id = 0;
    i64 ts = 0;                        // last change
    std::string title;
    bool solid = false;                // 3D
    float w = 1000, h = 600;
    uint32_t bg = 0xFFFFFF;
    std::vector<Shape> shapes;
    std::vector<Part> parts;
    i64 done = 0;                      // when the last piece has appeared
    u64 version = 0;
};
// Adds what one tool call asks for. Returns false and says why when it makes no sense.
bool addArt(const J& in, Canvas& c, std::string& why, int& added);
// Is this call the start of a new drawing?
bool newArt(const J& in, const Canvas* last);
// The parts that have appeared by `now`; the size always counts all of them.
void partsMesh(const Canvas& c, i64 now, Mesh& out);
