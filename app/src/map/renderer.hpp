#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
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
    // max. strings shaped for the first time per draw() (each costs a glyph
    // upload; the rest appear over the next frames). <= 0 = unlimited (used by
    // tools/mapview, which renders a single frame).
    // which label memory the next draw() uses (0: main map, 1: panel)
    auto set_label_slot(const int s) -> void {
        slot = s == 0 ? 0 : 1;
    }
    auto set_new_label_budget(const int n) -> void {
        new_label_budget = n;
    }
    // screen rects (logical px) where no label is placed: the UI draws over
    // them (status strip, info band, enlarge panel). Applies to later draw()s.
    auto set_label_mask(const std::vector<SDL_FRect>& rects) -> void {
        mask = rects;
    }
    // a screen polyline (the route overlay) no label may cover, with its half
    // width; empty = none. Applies to later draw()s.
    auto set_label_avoid(const std::vector<SDL_FPoint>& polyline, const float half_width) -> void {
        avoid = polyline;
        avoid_hw = half_width;
    }
    // text of the nearest label of `kind` within `radius_m` (ground) of `p`,
    // looked up in the most detailed level; "" if none. Used for 交差点名
    // (LabelKind::junction) when the route has no junction name.
    auto nearest_label(nmap::LabelKind kind, LatLon p, double radius_m) const -> std::string;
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
        uintptr_t       id;     // address of the LabelRec in the mmap: stable across frames
        bool            sticky; // placed in the previous frame of this slot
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
    // label text size memo, keyed by (font << 32 | string offset). Measuring
    // through TextCache creates a TTF_Text that is evicted again at frame_end
    // if the label loses the collision test, so without this every candidate
    // was re-shaped each frame (and many at once when the view jumped).
    struct TextSize {
        int16_t w, h;
    };
    std::unordered_map<uint64_t, TextSize> sizes;
    // labels chosen by place_labels(), drawn after the geometry
    struct QueuedLabel {
        const char*     str;
        float           x, y;
        FontSize        font;
        Color           col;
        nmap::LabelKind kind;
        uint8_t         sub;
        int16_t         tw, th;
    };
    std::vector<QueuedLabel> queue;
    int                      new_label_budget = 6;
    // labels placed in the previous frame, per slot (0: main map, 1: enlarge
    // panel; both are drawn by this one TileMap). Keeping them in place stops
    // equal-priority labels (the same route number on many road pieces) from
    // swapping every frame.
    std::array<std::vector<uintptr_t>, 2> prev_ids;
    std::vector<uintptr_t>                cur_ids;
    int                                   slot = 0;
    std::vector<SDL_FRect>   mask;
    std::vector<SDL_FPoint>  avoid;
    float                    avoid_hw = 0;
    float                   clip_x0 = 0, clip_y0 = 0, clip_x1 = 0, clip_y1 = 0; // cull rect (screen + margin)

    auto flush(const Renderer& r) -> void;
    auto disc(SDL_FPoint c, float radius, SDL_FColor col) -> void;
    auto stroke(const SDL_FPoint* p, size_t n, float half, SDL_FColor col, bool caps) -> void;
    auto project_line(const VisTile& v, const nmap::LineRec& l) -> size_t;
    auto draw_lines_pass(const Renderer& r, int pass, double mpp) -> void;
    auto place_labels(int level, double mpp) -> void;
    auto render_labels(const Renderer& r) -> void;
};
