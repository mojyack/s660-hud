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
// tiles in view: water triangles and thick polylines (round joins/caps,
// casing) from GPU meshes built once per tile cell (the vertex shader sets
// the widths for the scale, the depth buffer the layer order), and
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
        uint64_t       key;    // level / column / row (meshes)
        int            cells;  // its mesh is split into cells x cells chunks (culled each)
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

    // A tile's lines and water as GPU meshes in tile units, drawn with one
    // affine per tile. The tile is divided into cells x cells cells (a level 1
    // tile is several screens wide); a cell is built when it first comes into
    // view and culled on its own. Vertices go into fixed-size GL buffers
    // ("blocks") that are reused after their tile is dropped: a new GL buffer
    // costs ~1 ms plus ~10 ms/MB of page faults on the first write (Zero 2W).
    struct MeshVert {
        int16_t ax, ay, bx, by;         // segment (a == b: a water triangle corner)
        uint8_t r, g, b, z;             // colour, layer (depth)
        uint8_t end, side, style, caps; // corner of the segment's quad, width index, butt ends (1 a, 2 b)
    };
    static constexpr auto block_verts = 4096; // per block (64 KiB); the shared index buffers cover one block
    struct MeshChunk {
        uint16_t block;
        uint16_t vfirst; // in the block
        uint16_t prims;
        bool     tris; // water triangles, else segment quads
    };
    struct MeshRef { // a water triangle (area | tri_bit, its first point) or a segment (line, its first point)
        uint32_t rec, pt;
    };
    static constexpr auto tri_bit = uint32_t(1) << 31;
    struct MeshCell {
        Box                    box{};                // bounds, tile units
        int                    first = 0, count = 0; // in TileMesh::refs
        bool                   built = false;
        std::vector<MeshChunk> chunks;
    };
    struct TileMesh {
        std::vector<MeshRef>  refs; // by cell
        std::vector<MeshCell> cells;
        std::vector<uint16_t> blocks;                   // owned
        int                   block_used = block_verts; // vertices used in blocks.back()
        uint64_t              used       = 0;           // draw count at the last use
    };
    std::unordered_map<uint64_t, TileMesh> meshes;
    std::vector<GLuint>                    blocks; // all blocks ever made
    std::vector<uint16_t>                  free_blocks;
    GLuint                                 quad_ibo = 0, tri_ibo = 0;
    uint64_t                               draw_no     = 0;
    std::array<int, 2>                     shown_level = {-1, -1}; // per slot: the level drawn last
    std::array<uint64_t, 2>                slot_draw   = {0, 0};   // per slot: draw_no of its last draw
    GLuint                                 prog        = 0;
    GLint                                  u_tx = -1, u_to = -1, u_st = -1, u_alpha = -1;
    std::vector<MeshVert>                  mverts; // build scratch
    std::vector<int>                       ref_cell;

    // per-frame scratch, reused (no per-frame allocation once warmed up)
    std::vector<VisTile>    vis;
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

    auto init_gl() -> bool;
    auto collect_tiles(const mapns::ViewTransform& vt, uint32_t lvl, int w, int h) -> void;
    auto mesh(const VisTile& v) -> TileMesh&;
    auto cell_visible(const VisTile& v, const Box& b) const -> bool;
    auto build_cell(const VisTile& v, TileMesh& m, MeshCell& c) -> void;
    auto prepare(uint64_t budget_ns) -> bool;
    auto evict() -> void;
    auto draw_meshes(const Renderer& r, double mpp) -> void;
    auto place_labels(int level, double mpp) -> void;
    auto render_labels(const Renderer& r) -> void;
};
