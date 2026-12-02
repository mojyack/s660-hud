#pragma once
#include <cmath>
#include <initializer_list>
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
    // compile + link; attribs get locations 0, 1, ... in order. 0 on failure (logged)
    static auto make_program(const char* vs_src, const char* fs_src, std::initializer_list<const char*> attribs) -> GLuint;
    auto        deinit() -> void;
    // start a frame on an out_w x out_h framebuffer: stretch the canvas to it,
    // or fit it keeping the aspect ratio (centered, black around)
    auto begin_frame(int out_w, int out_h, bool stretch) -> void;
    // rgb: tex is an RGB image (upload), tinted by the vertex color
    auto geometry(const Vertex* v, int nv, const int* idx, int ni, GLuint tex = 0, bool rgb = false) const -> void;
    // (re)fill an RGB (or `format`) texture (created on first use), linear filtering, clamped
    static auto upload(GLuint& tex, int w, int h, const uint8_t* px, GLenum format = GL_RGB) -> void;
    auto        clip(const Rect* rect) const -> void;
    auto        set_alpha(float a) const -> void;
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

    auto fill_rect(const float x, const float y, const float w, const float h, const Color c) const -> void {
        vgrad(x, y, w, h, c, c);
    }

    // filled rect with a vertical two-color gradient
    auto vgrad(const float x, const float y, const float w, const float h, const Color top, const Color bot) const -> void {
        const auto           t      = top.fcolor();
        const auto           b      = bot.fcolor();
        const Vertex         v[4]   = {{{x, y}, t, {0, 0}}, {{x + w, y}, t, {0, 0}}, {{x + w, y + h}, b, {0, 0}}, {{x, y + h}, b, {0, 0}}};
        static constexpr int idx[6] = {0, 1, 2, 0, 2, 3};
        geometry(v, 4, idx, 6);
    }
};

// Collects filled triangles and draws them with one draw call
// (routes have hundreds of on-screen segments; one call per quad was the
// skeleton's way). Draw order within a batch is submission order; flush()
// between layers that must stack (casing, then fill).
struct GeomBatch {
    std::vector<Vertex> v;
    std::vector<int>    idx;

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

    // textured quad: uv (u0, v0) at (x, y) .. (u1, v1) at (x + w, y + h)
    auto sprite(const float x, const float y, const float w, const float h, const Color col, const float u0 = 0, const float v0 = 0,
                const float u1 = 1, const float v1 = 1) -> void {
        const auto fc   = col.fcolor();
        const auto base = int(v.size());
        v.push_back({{x, y}, fc, {u0, v0}});
        v.push_back({{x + w, y}, fc, {u1, v0}});
        v.push_back({{x + w, y + h}, fc, {u1, v1}});
        v.push_back({{x, y + h}, fc, {u0, v1}});
        idx.insert(idx.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }

    // thick segment with round caps
    auto stroke(const FPoint a, const FPoint b, const float w, const Color col) -> void {
        line(a, b, w, col);
        disc(a, w / 2, col, 8);
        disc(b, w / 2, col, 8);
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

    // band between radii r0 < r1 over angles a0..a1 (degrees, clockwise from +x), in n pieces
    auto arc(const FPoint c, const float r0, const float r1, const float a0, const float a1, const Color col, const int n) -> void {
        for(auto i = 0; i < n; i += 1) {
            const auto t0 = (a0 + (a1 - a0) * i / n) * pi_f / 180;
            const auto t1 = (a0 + (a1 - a0) * (i + 1) / n) * pi_f / 180;
            quad({c.x + r1 * std::cos(t0), c.y + r1 * std::sin(t0)}, {c.x + r1 * std::cos(t1), c.y + r1 * std::sin(t1)},
                 {c.x + r0 * std::cos(t1), c.y + r0 * std::sin(t1)}, {c.x + r0 * std::cos(t0), c.y + r0 * std::sin(t0)}, col);
        }
    }

    // ring between radii r0 < r1
    auto ring(const FPoint c, const float r0, const float r1, const Color col, const int segs = 24) -> void {
        arc(c, r0, r1, 0, 360, col, segs);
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
