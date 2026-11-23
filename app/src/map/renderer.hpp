#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "../map_renderer.hpp" // MapRenderer interface + MapView
#include "../render/renderer.hpp"
#include "../render/text.hpp"
#include "projection.hpp"
#include "tile_reader.hpp"

// TileMap: the real map layer. mmap()s a .nmap file (FORMAT.md) and draws the
// tiles in view with SDL_RenderGeometry only (GLES2-safe): water triangles,
// thick polylines tessellated on the CPU (round joins/caps, casing), and
// upright, collision-checked labels through the app's TextCache.
//
// Usage:
//   auto map = std::make_unique<TileMap>();
//   if(!map->open(path)) { log(map->error()); fallback }
//   map->set_text(&text);           // labels (optional; skipped when null)
//   map->draw(renderer, view, w, h); // every frame; clip rect is honoured
//   map->project(view, w, h, latlon) // same transform, for overlays
class TileMap final : public MapRenderer {
  public:
    struct FrameStats {
        int      level   = 0;
        int      tiles   = 0;
        int      lines   = 0;
        uint64_t verts   = 0;
        int      labels  = 0;
        uint64_t draw_ns = 0;
    };

    auto open(const std::string& path) -> bool;
    auto error() const -> const std::string& {
        return err;
    }
    auto is_open() const -> bool {
        return reader.is_open();
    }
    auto set_text(TextCache* const t) -> void {
        text = t;
    }
    auto set_labels(const bool on) -> void {
        labels_on = on;
    }
    auto stats() const -> const FrameStats& {
        return last;
    }
    // data extent (lat/lon of the south-west / north-east corners)
    auto extent_sw() const -> LatLon;
    auto extent_ne() const -> LatLon;

    auto draw(const Renderer& r, const MapView& view, int w, int h) -> void override;
    auto project(const MapView& view, int w, int h, LatLon p) const -> SDL_FPoint override;

    static auto transform(const MapView& view, int w, int h) -> mapns::ViewTransform;

  private:
    // a visible tile with its tile-units -> screen affine transform
    struct VisTile {
        nmap::TileView t;
        float          ox, oy;   // screen position of tile-local (0,0)
        float          xx, xy;   // screen delta per tile unit of x
        float          yx, yy;   // screen delta per tile unit of y
    };
    struct Candidate {
        const char*     str;
        float           x, y;
        nmap::LabelKind kind;
        uint8_t         rank;
        uint8_t         sub;
        uint32_t        name;
    };
    struct Box {
        float x0, y0, x1, y1;
    };
    struct PlacedName {
        uint32_t name;
        float    x, y;
    };

    nmap::TileReader reader;
    std::string      err;
    TextCache*       text      = nullptr;
    bool             labels_on = true;
    FrameStats       last;

    // per-frame scratch, reused (no per-frame allocation once warmed up)
    std::vector<VisTile>    vis;
    std::vector<SDL_Vertex> vbuf;
    std::vector<int>        ibuf;
    std::vector<SDL_FPoint> pts;
    std::vector<Candidate>  cands;
    std::vector<Box>        placed;
    std::vector<PlacedName> names;
    float                   clip_x0 = 0, clip_y0 = 0, clip_x1 = 0, clip_y1 = 0; // cull rect (screen + margin)

    auto flush(const Renderer& r) -> void;
    auto disc(SDL_FPoint c, float radius, SDL_FColor col) -> void;
    auto stroke(const SDL_FPoint* p, size_t n, float half, SDL_FColor col, bool caps) -> void;
    auto project_line(const VisTile& v, const nmap::LineRec& l) -> size_t;
    auto draw_lines_pass(const Renderer& r, int pass, double mpp) -> void;
    auto draw_labels(const Renderer& r, int level) -> void;
};
