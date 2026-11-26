#pragma once
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include <GLES2/gl2.h>

#include "../colors.hpp"

// The GLES2 primitives the whole app draws with: colored (optionally textured)
// triangles in the 480x272 logical canvas, mapped onto the output framebuffer.
// Vertices (pos, color, uv) are uploaded from client memory.
// Works on the Zero 2W's VideoCore IV (GLES2 + OES_element_index_uint).

// the logical canvas everything is drawn in (= the HU panel's resolution)
constexpr auto canvas_w = 480;
constexpr auto canvas_h = 272;

struct Renderer {
    // logical canvas -> output mapping (set per frame by begin_frame)
    int   logical_w = 0, logical_h = 0;
    int   out_w = 0, out_h = 0;
    float vx = 0, vy = 0, vw = 0, vh = 0; // canvas rect in output px, top-left origin

    GLuint       program = 0;
    GLint        u_xf    = -1;
    GLint        u_alpha = -1;
    GLint        u_rgb   = -1;
    mutable bool rgb_on  = false;
    GLuint       white   = 0; // 1x1 opaque texture for untextured geometry
    GLuint       aa_tex  = 0; // aa_rect's edge ramps

    mutable std::optional<Rect> clip_rect; // logical px
    mutable float               alpha = 1; // multiplies every draw's opacity (fades); reset by begin_frame

    auto init(int logical_w, int logical_h) -> bool;
    auto deinit() -> void;
    // start a frame on an out_w x out_h framebuffer: stretch the canvas to it,
    // or fit it keeping the aspect ratio (centered, black around)
    auto begin_frame(int out_w, int out_h, bool stretch) -> void;
    // rgb: tex is an RGB image (upload_rgb), tinted by the vertex color
    auto geometry(const Vertex* v, int nv, const int* idx, int ni, GLuint tex = 0, bool rgb = false) const -> void;
    // (re)fill an RGB (or `format`) texture (created on first use), linear filtering, clamped
    auto upload_rgb(GLuint& tex, int w, int h, const uint8_t* px, GLenum format = GL_RGB) const -> void;
    auto clip(const Rect* rect) const -> void;
    auto set_alpha(float a) const -> void;
    // filled rect with box-filtered (antialiased) edges: moves smoothly at
    // fractional px, like text drawn with subpx (map labels)
    auto aa_rect(float x, float y, float w, float h, Color c) const -> void;
    // the current framebuffer (output px) as a PNG
    auto save_png(const std::string& path) const -> bool;
    // wait for the GPU to finish the frame (headless pacing / timing)
    auto finish() const -> void {
        glFinish();
    }

    auto clear(const Color c) const -> void {
        fill_rect(0, 0, float(logical_w), float(logical_h), c);
    }

    // filled quad with a vertical two-color gradient (c0 on p0/p1, c1 on p2/p3)
    auto quad(const FPoint p[4], const Color c0, const Color c1) const -> void {
        auto       v  = std::array<Vertex, 4>();
        const auto f0 = c0.fcolor();
        const auto f1 = c1.fcolor();
        for(auto i = 0; i < 4; i += 1) {
            v[i] = Vertex{p[i], i < 2 ? f0 : f1, {0, 0}};
        }
        static constexpr int idx[6] = {0, 1, 2, 0, 2, 3};
        geometry(v.data(), 4, idx, 6);
    }

    auto fill_rect(const float x, const float y, const float w, const float h, const Color c) const -> void {
        vgrad(x, y, w, h, c, c);
    }

    auto vgrad(const float x, const float y, const float w, const float h, const Color top, const Color bot) const -> void {
        const FPoint p[4] = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
        quad(p, top, bot);
    }

    // thick line as a quad, width `w` in logical px
    auto line(const float x0, const float y0, const float x1, const float y1, const float w, const Color c) const -> void {
        const auto dx = x1 - x0;
        const auto dy = y1 - y0;
        const auto l  = std::sqrt(dx * dx + dy * dy);
        if(l <= 0) {
            return;
        }
        const auto   nx   = -dy / l * w / 2;
        const auto   ny   = dx / l * w / 2;
        const FPoint p[4] = {{x0 + nx, y0 + ny}, {x1 + nx, y1 + ny}, {x1 - nx, y1 - ny}, {x0 - nx, y0 - ny}};
        quad(p, c, c);
    }

    // filled triangle (used for arrow heads, own-car marker)
    auto triangle(const FPoint a, const FPoint b, const FPoint c, const Color col) const -> void {
        const auto           fc     = col.fcolor();
        Vertex               v[3]   = {{a, fc, {0, 0}}, {b, fc, {0, 0}}, {c, fc, {0, 0}}};
        static constexpr int idx[3] = {0, 1, 2};
        geometry(v, 3, idx, 3);
    }

    // ring segment, angles in degrees, clockwise from +x (screen coords)
    auto arc(const float cx, const float cy, const float r0, const float r1, const float a0, const float a1, const Color c) const -> void {
        const auto n = int(std::fabs(a1 - a0) / 6.f) + 1;
        for(auto i = 0; i < n; i += 1) {
            const auto   t0   = (a0 + (a1 - a0) * i / n) * pi_f / 180.f;
            const auto   t1   = (a0 + (a1 - a0) * (i + 1) / n) * pi_f / 180.f;
            const FPoint p[4] = {
                {cx + r1 * std::cos(t0), cy + r1 * std::sin(t0)},
                {cx + r1 * std::cos(t1), cy + r1 * std::sin(t1)},
                {cx + r0 * std::cos(t1), cy + r0 * std::sin(t1)},
                {cx + r0 * std::cos(t0), cy + r0 * std::sin(t0)}};
            quad(p, c, c);
        }
    }
};

// Collects filled triangles and draws them with one draw call
// (routes have hundreds of on-screen segments; one call per quad was the
// skeleton's way). Draw order within a batch is submission order; flush()
// between layers that must stack (casing, then fill).
struct GeomBatch {
    std::vector<Vertex> v;
    std::vector<int>    idx;

    auto empty() const -> bool {
        return v.empty();
    }

    auto tri(const FPoint a, const FPoint b, const FPoint c, const Color col) -> void {
        const auto fc   = col.fcolor();
        const auto base = int(v.size());
        v.push_back({a, fc, {0, 0}});
        v.push_back({b, fc, {0, 0}});
        v.push_back({c, fc, {0, 0}});
        idx.insert(idx.end(), {base, base + 1, base + 2});
    }

    auto quad(const FPoint a, const FPoint b, const FPoint c, const FPoint d, const Color col) -> void {
        const auto fc   = col.fcolor();
        const auto base = int(v.size());
        v.push_back({a, fc, {0, 0}});
        v.push_back({b, fc, {0, 0}});
        v.push_back({c, fc, {0, 0}});
        v.push_back({d, fc, {0, 0}});
        idx.insert(idx.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }

    auto rect(const float x, const float y, const float w, const float h, const Color col) -> void {
        quad({x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}, col);
    }

    // thick segment, width `w`
    auto line(const FPoint a, const FPoint b, const float w, const Color col) -> void {
        const auto dx = b.x - a.x;
        const auto dy = b.y - a.y;
        const auto l  = std::sqrt(dx * dx + dy * dy);
        if(l <= 1e-4f) {
            return;
        }
        const auto nx = -dy / l * w / 2;
        const auto ny = dx / l * w / 2;
        quad({a.x + nx, a.y + ny}, {b.x + nx, b.y + ny}, {b.x - nx, b.y - ny}, {a.x - nx, a.y - ny}, col);
    }

    auto disc(const FPoint c, const float r, const Color col, int segs = 0) -> void {
        if(segs <= 0) {
            segs = r > 6 ? 20 : r > 3 ? 12
                                      : 8;
        }
        const auto fc   = col.fcolor();
        const auto base = int(v.size());
        v.push_back({c, fc, {0, 0}});
        for(auto i = 0; i < segs; i += 1) {
            const auto a = i * 2 * pi_f / segs;
            v.push_back({{c.x + r * std::cos(a), c.y + r * std::sin(a)}, fc, {0, 0}});
        }
        for(auto i = 0; i < segs; i += 1) {
            idx.insert(idx.end(), {base, base + 1 + i, base + 1 + (i + 1) % segs});
        }
    }

    // ring between radii r0 < r1
    auto ring(const FPoint c, const float r0, const float r1, const Color col, const int segs = 24) -> void {
        for(auto i = 0; i < segs; i += 1) {
            const auto a0 = i * 2 * pi_f / segs;
            const auto a1 = (i + 1) * 2 * pi_f / segs;
            quad({c.x + r1 * std::cos(a0), c.y + r1 * std::sin(a0)}, {c.x + r1 * std::cos(a1), c.y + r1 * std::sin(a1)},
                 {c.x + r0 * std::cos(a1), c.y + r0 * std::sin(a1)}, {c.x + r0 * std::cos(a0), c.y + r0 * std::sin(a0)}, col);
        }
    }

    // polyline with round joins and caps
    auto polyline(const FPoint* const p, const size_t n, const float w, const Color col) -> void {
        for(auto i = size_t(0); i + 1 < n; i += 1) {
            line(p[i], p[i + 1], w, col);
        }
        if(w >= 2.5f) {
            for(auto i = size_t(0); i < n; i += 1) {
                disc(p[i], w / 2, col);
            }
        }
    }

    // rectangle with round corners (r <= 0: plain), as a fan; uv spans 0..1
    // over the rectangle (for images: flush with the texture)
    auto round_rect(const float x, const float y, const float w, const float h, const float r, const Color col) -> void {
        const auto fc   = col.fcolor();
        const auto base = int(v.size());
        const auto add  = [&](const float px, const float py) {
            v.push_back({{px, py}, fc, {(px - x) / w, (py - y) / h}});
        };
        add(x + w / 2, y + h / 2);
        if(r <= 0) {
            add(x, y), add(x + w, y), add(x + w, y + h), add(x, y + h);
        } else {
            constexpr auto segs  = 5;
            const FPoint   cs[4] = {{x + w - r, y + r}, {x + w - r, y + h - r}, {x + r, y + h - r}, {x + r, y + r}};
            for(auto c = 0; c < 4; c += 1) { // corners clockwise from top right
                for(auto i = 0; i <= segs; i += 1) {
                    const auto a = (c - 1 + float(i) / segs) * pi_f / 2;
                    add(cs[c].x + r * std::cos(a), cs[c].y + r * std::sin(a));
                }
            }
        }
        const auto n = int(v.size()) - base - 1;
        for(auto i = 0; i < n; i += 1) {
            idx.insert(idx.end(), {base, base + 1 + i, base + 1 + (i + 1) % n});
        }
    }

    auto flush(const Renderer& r, const GLuint tex = 0, const bool rgb = false) -> void {
        if(!v.empty()) {
            r.geometry(v.data(), int(v.size()), idx.data(), int(idx.size()), tex, rgb);
        }
        v.clear();
        idx.clear();
    }
};
