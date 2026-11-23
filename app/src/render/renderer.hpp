#pragma once
#include <array>
#include <cmath>

#include <SDL3/SDL.h>

#include "../colors.hpp"

// Thin wrapper over SDL_Renderer with the GLES2-safe primitives the whole app
// draws with (filled quads via SDL_RenderGeometry, like host/hud/hud.c). Keeping
// to SDL_RenderGeometry / SDL_RenderFillRect means this stays portable down to
// the Zero 2W (GLES2) target.
class Renderer {
  private:
    SDL_Renderer* r;

  public:
    Renderer(SDL_Renderer* const renderer)
        : r(renderer) {}

    auto sdl() const -> SDL_Renderer* {
        return r;
    }

    auto clip(const SDL_Rect* const rect) const -> void {
        SDL_SetRenderClipRect(r, rect);
    }

    // filled quad with a vertical two-color gradient (c0 on p0/p1, c1 on p2/p3)
    auto quad(const SDL_FPoint p[4], const Color c0, const Color c1) const -> void {
        auto       v   = std::array<SDL_Vertex, 4>();
        const auto f0  = c0.fcolor();
        const auto f1  = c1.fcolor();
        for(auto i = 0; i < 4; i += 1) {
            v[i] = SDL_Vertex{p[i], i < 2 ? f0 : f1, {0, 0}};
        }
        static constexpr int idx[6] = {0, 1, 2, 0, 2, 3};
        SDL_RenderGeometry(r, nullptr, v.data(), 4, idx, 6);
    }

    auto fill_rect(const float x, const float y, const float w, const float h, const Color c) const -> void {
        SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
        const auto rect = SDL_FRect{x, y, w, h};
        SDL_RenderFillRect(r, &rect);
    }

    auto vgrad(const float x, const float y, const float w, const float h, const Color top, const Color bot) const -> void {
        const SDL_FPoint p[4] = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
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
        const auto nx       = -dy / l * w / 2;
        const auto ny       = dx / l * w / 2;
        const SDL_FPoint p[4] = {{x0 + nx, y0 + ny}, {x1 + nx, y1 + ny}, {x1 - nx, y1 - ny}, {x0 - nx, y0 - ny}};
        quad(p, c, c);
    }

    // filled triangle (used for arrow heads, own-car marker)
    auto triangle(const SDL_FPoint a, const SDL_FPoint b, const SDL_FPoint c, const Color col) const -> void {
        const auto     fc    = col.fcolor();
        SDL_Vertex     v[3]  = {{a, fc, {0, 0}}, {b, fc, {0, 0}}, {c, fc, {0, 0}}};
        static constexpr int idx[3] = {0, 1, 2};
        SDL_RenderGeometry(r, nullptr, v, 3, idx, 3);
    }

    // ring segment, angles in degrees, clockwise from +x (screen coords)
    auto arc(const float cx, const float cy, const float r0, const float r1, const float a0, const float a1, const Color c) const -> void {
        const auto n = int(std::fabs(a1 - a0) / 6.f) + 1;
        for(auto i = 0; i < n; i += 1) {
            const auto t0 = (a0 + (a1 - a0) * i / n) * SDL_PI_F / 180.f;
            const auto t1 = (a0 + (a1 - a0) * (i + 1) / n) * SDL_PI_F / 180.f;
            const SDL_FPoint p[4] = {
                {cx + r1 * std::cos(t0), cy + r1 * std::sin(t0)},
                {cx + r1 * std::cos(t1), cy + r1 * std::sin(t1)},
                {cx + r0 * std::cos(t1), cy + r0 * std::sin(t1)},
                {cx + r0 * std::cos(t0), cy + r0 * std::sin(t0)}};
            quad(p, c, c);
        }
    }
};
