#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "../../core/render/renderer.hpp"
#include "../../core/render/text.hpp"
#include "../map-renderer.hpp" // MapRenderer interface + MapView
#include "projection.hpp"
#include "tile-reader.hpp"

// TileMap: the real map layer. mmap()s a .nmap file (FORMAT.md) and draws the
// tiles in view with the app's GLES2 Renderer: water triangles,
// thick polylines tessellated on the CPU (round joins/caps, casing), and
// upright, collision-checked labels through the app's TextCache.
//
// Usage:
//   auto map = std::make_unique<TileMap>();
//   if(!map->open(path)) { log(map->err); fallback }
//   map->text = &text;           // labels (optional; skipped when null)
//   map->draw(renderer, view, w, h); // every frame; clip rect is honoured
//   map->project(view, w, h, latlon) // same transform, for overlays
struct TileMap final : MapRenderer {
    struct FrameStats {
        int      level   = 0;
        int      tiles   = 0;
        int      lines   = 0;
        uint64_t verts   = 0;
        int      labels  = 0;
        uint64_t draw_ns = 0;
    };

    auto open(const std::string& path) -> bool;
    // text of the nearest label of `kind` within `radius_m` (ground) of `p`,
    // looked up in the most detailed level; "" if none. Used for 交差点名
    // (LabelKind::junction) when the route has no junction name.
    auto nearest_label(nmap::LabelKind kind, LatLon p, double radius_m) const -> std::string;
    // data extent (lat/lon of the south-west / north-east corners)
    auto extent_sw() const -> LatLon;
    auto extent_ne() const -> LatLon;

    auto draw(const Renderer& r, const MapView& view, int w, int h) -> void override;
    auto project(const MapView& view, int w, int h, LatLon p) const -> FPoint override;

    static auto transform(const MapView& view, int w, int h) -> mapns::ViewTransform;

    // a visible tile with its tile-units -> screen affine transform
    struct VisTile {
        nmap::TileView t;
        float          ox, oy; // screen position of tile-local (0,0)
        float          xx, xy; // screen delta per tile unit of x
        float          yx, yy; // screen delta per tile unit of y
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
        float           fade;   // its opacity in the previous frame of this slot (0 = not shown)
        bool            fading; // only fading out (no longer a candidate at this scale)
        bool            shown;  // queued this frame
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
    FrameStats       stats; // of the last draw()

    // per-frame scratch, reused (no per-frame allocation once warmed up)
    std::vector<VisTile>    vis;
    std::vector<Vertex>     vbuf;
    std::vector<int>        ibuf;
    std::vector<FPoint>     pts;
    std::vector<Candidate>  cands;
    std::vector<Box>        placed;
    std::vector<PlacedName> names;
    // label text size memo, keyed by (font << 32 | string offset), so a
    // candidate is measured (its glyphs rasterized) once, not every frame.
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
        float           alpha;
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
    // labels fade in when placed and out when dropped (a dropped one is drawn
    // where it is until it has faded, without reserving its box)
    struct LabelFade {
        uintptr_t id;
        float     a;
    };
    std::array<std::vector<LabelFade>, 2> fades; // per slot, sorted by id
    std::vector<LabelFade>                cur_fades;
    float                                 label_dt   = 0; // real frame time, set by the app every frame
    static constexpr auto                 label_fade = 0.25f;
    std::vector<FRect>                    mask;
    std::vector<FPoint>                   avoid;
    float                                 avoid_hw = 0;
    float                                 clip_x0 = 0, clip_y0 = 0, clip_x1 = 0, clip_y1 = 0; // cull rect (screen + margin)

    auto flush(const Renderer& r) -> void;
    auto disc(FPoint c, float radius, FColor col) -> void;
    auto stroke(const FPoint* p, size_t n, float half, FColor col, bool caps) -> void;
    auto project_line(const VisTile& v, const nmap::LineRec& l) -> size_t;
    auto draw_lines_pass(const Renderer& r, int pass, double mpp) -> void;
    auto place_labels(int level, double mpp) -> void;
    auto render_labels(const Renderer& r) -> void;
};
