#pragma once
#include <numbers>

// Plain geometry types for drawing, in logical canvas px (y down).
struct FPoint {
    float x, y;
};

struct FRect {
    float x, y, w, h;
};

struct Rect {
    int x, y, w, h;
};

struct FColor {
    float r, g, b, a;
};

// the renderer's vertex layout (uploaded as is)
struct Vertex {
    FPoint position;
    FColor color;
    FPoint tex_coord;
};

constexpr auto pi_f = std::numbers::pi_v<float>;
