#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

#include "../../../src/map/renderer.hpp"

// mapview: render one 480x272 view of a .nmap file to PNG (offscreen video
// driver; SDL picks its default renderer, opengl/v3d on the Pi 5;
// SDL_RENDER_DRIVER=software forces the software one), optionally timing N frames.
//
//   mapview --map data/map/shikoku.nmap --center 33.836,132.763 --mpp 3
//           [--heading DEG] (heading-up; default north-up) [--anchor X,Y]
//           [--bench N] [--no-labels] --out out.png

namespace {
constexpr auto canvas_w = 480;
constexpr auto canvas_h = 272;

auto usage() -> int {
    fprintf(stderr, "usage: mapview --map FILE --center LAT,LON --mpp M [--heading DEG] [--anchor X,Y] [--bench N] [--no-labels] [--car] --out PNG\n");
    return 1;
}
} // namespace

auto main(const int argc, const char* const* const argv) -> int {
    auto map_path = std::string();
    auto out      = std::string();
    auto view     = MapView{LatLon{33.836, 132.763}, 0, 3.0, true};
    auto bench    = 0;
    auto labels   = true;
    auto car      = false;
    for(auto i = 1; i < argc; i += 1) {
        const auto a    = std::string(argv[i]);
        const auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if(a == "--map") {
            map_path = next();
        } else if(a == "--out") {
            out = next();
        } else if(a == "--center") {
            if(std::sscanf(next(), "%lf,%lf", &view.center.lat, &view.center.lon) != 2) {
                return usage();
            }
        } else if(a == "--mpp") {
            view.zoom_mpp = std::atof(next());
        } else if(a == "--heading") {
            view.heading_deg = std::atof(next());
            view.north_up    = false;
        } else if(a == "--anchor") {
            if(std::sscanf(next(), "%f,%f", &view.anchor_x, &view.anchor_y) != 2) {
                return usage();
            }
        } else if(a == "--bench") {
            bench = std::atoi(next());
        } else if(a == "--no-labels") {
            labels = false;
        } else if(a == "--car") {
            car = true;
        } else {
            return usage();
        }
    }
    if(map_path.empty() || (out.empty() && bench == 0) || view.zoom_mpp <= 0) {
        return usage();
    }

    if(std::getenv("SDL_VIDEO_DRIVER") == nullptr) {
        setenv("SDL_VIDEO_DRIVER", "offscreen", 1);
    }
    if(!SDL_Init(SDL_INIT_VIDEO) || !TTF_Init()) {
        fprintf(stderr, "SDL init: %s\n", SDL_GetError());
        return 2;
    }
    auto* window = (SDL_Window*)nullptr;
    auto* sdl    = (SDL_Renderer*)nullptr;
    if(!SDL_CreateWindowAndRenderer("mapview", canvas_w, canvas_h, 0, &window, &sdl)) {
        fprintf(stderr, "window: %s\n", SDL_GetError());
        return 2;
    }
    SDL_SetRenderDrawBlendMode(sdl, SDL_BLENDMODE_BLEND);
    auto renderer = Renderer(sdl);
    auto text     = TextCache();
    if(!text.init(sdl, "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc", "/usr/share/fonts/noto-cjk/NotoSansCJK-Bold.ttc")) {
        fprintf(stderr, "fonts: %s\n", SDL_GetError());
        return 2;
    }

    auto map = TileMap();
    if(!map.open(map_path)) {
        fprintf(stderr, "map: %s\n", map.err.c_str());
        return 2;
    }
    map.text             = &text;
    map.labels_on        = labels;
    map.new_label_budget = 0; // single frame: shape every label now

    const auto frame = [&]() {
        map.draw(renderer, view, canvas_w, canvas_h);
        if(car) {
            const auto p = map.project(view, canvas_w, canvas_h, view.center);
            renderer.fill_rect(p.x - 5, p.y - 5, 10, 10, Color{0, 0, 0});
            renderer.fill_rect(p.x - 3, p.y - 3, 6, 6, Color{60, 255, 110});
        }
        text.frame_end();
    };

    // warm-up frame (page faults, glyph cache) then the timed ones
    frame();
    SDL_FlushRenderer(sdl);
    if(bench > 0) {
        auto cpu_ns = uint64_t(0), cpu_max = uint64_t(0), total_ns = uint64_t(0);
        for(auto i = 0; i < bench; i += 1) {
            const auto t0 = SDL_GetTicksNS();
            frame();
            const auto t1 = SDL_GetTicksNS();
            SDL_FlushRenderer(sdl);
            {
                // 1x1 readback: waits until the GPU (or the software rasterizer) is done
                auto        rr = SDL_Rect{0, 0, 1, 1};
                auto* const s1 = SDL_RenderReadPixels(sdl, &rr);
                SDL_DestroySurface(s1);
            }
            const auto t2 = SDL_GetTicksNS();
            cpu_ns += t1 - t0;
            cpu_max = std::max(cpu_max, t1 - t0);
            total_ns += t2 - t0;
        }
        printf("bench %d frames: map draw (tessellate+submit) avg %.3f ms max %.3f ms; incl. rasterization (%s) avg %.3f ms\n",
               bench, cpu_ns / 1e6 / bench, cpu_max / 1e6, SDL_GetRendererName(sdl), total_ns / 1e6 / bench);
    }
    const auto& st = map.stats;
    printf("level %d tiles %d lines %d verts %lu labels %d draw %.3f ms\n", st.level, st.tiles, st.lines,
           (unsigned long)st.verts, st.labels, st.draw_ns / 1e6);

    if(!out.empty()) {
        frame();
        auto* const surf = SDL_RenderReadPixels(sdl, nullptr);
        if(surf == nullptr || !SDL_SavePNG(surf, out.c_str())) {
            fprintf(stderr, "save %s: %s\n", out.c_str(), SDL_GetError());
            return 3;
        }
        SDL_DestroySurface(surf);
    }
    text.deinit();
    SDL_DestroyRenderer(sdl);
    SDL_DestroyWindow(window);
    TTF_Quit();
    SDL_Quit();
    return 0;
}
