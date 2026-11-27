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

// the cubic Bezier p0..p3 at t
inline auto cubic_at(const FPoint p0, const FPoint p1, const FPoint p2, const FPoint p3, const float t) -> FPoint {
    const auto u = 1 - t;
    return {u * u * u * p0.x + 3 * u * u * t * p1.x + 3 * u * t * t * p2.x + t * t * t * p3.x,
            u * u * u * p0.y + 3 * u * u * t * p1.y + 3 * u * t * t * p2.y + t * t * t * p3.y};
}
