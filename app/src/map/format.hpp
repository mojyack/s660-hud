#pragma once
#include <cstdint>

// On-disk format of the ".nmap" map file (version 2). Designed to be mmap'd and
// used in place: fixed-size little-endian records, 64-bit byte offsets from the
// start of the file, no pointers, no varints. Full description: FORMAT.md.
//
// Structure:
//   FileHeader
//   LevelHeader[level_count]        one per level of detail (selected by m/px)
//   per level: TileEntry[cols*rows] a regular grid in mercator meters
//   per non-empty tile: a tile blob (TileHeader + records + int16 points)
//   string blob                     NUL-terminated UTF-8, referenced by offset
//
// Coordinates inside a tile are int16 in [0, kTileExtent] relative to the
// tile's south-west corner (x east, y NORTH); one unit = tile_size/kTileExtent
// mercator meters. Geometry is pre-projected (spherical web mercator),
// pre-simplified per level and pre-clipped to tiles (lines are split at tile
// edges, area triangles are clipped to the tile), so a renderer only has to
// visit the tiles in view.

namespace nmap {

constexpr uint32_t magic       = 0x50414d4e; // "NMAP" little-endian
constexpr uint32_t version     = 2;
constexpr int32_t  tile_extent = 16384;      // tile edge in stored units
constexpr uint32_t no_string   = 0xffffffffu;

// ---- feature kinds ----
// Line kinds double as draw order (higher draws later / on top within a pass).
enum class LineKind : uint8_t {
    river = 0,   // waterway=river/canal centerline
    rail,        // railway=rail/light_rail/narrow_gauge/subway(above ground)
    service,     // highway=service
    minor,       // unclassified/residential/living_street/road
    tertiary,
    secondary,
    primary,
    trunk,
    motorway,
    count,
};

constexpr auto is_road(const LineKind k) -> bool {
    return k >= LineKind::service && k <= LineKind::motorway;
}

enum LineFlag : uint8_t {
    line_oneway = 1 << 0,
    line_tunnel = 1 << 1,
    line_bridge = 1 << 2,
    line_toll   = 1 << 3,
    line_link   = 1 << 4, // *_link (ramps)
};

enum class AreaKind : uint8_t {
    water = 0, // sea (water polygons) + lakes/reservoirs/riverbanks
    park,      // reserved (not generated in beta1)
    count,
};

enum class LabelKind : uint8_t {
    city = 0,
    town,
    village,
    suburb,       // suburb / quarter / neighbourhood
    station,
    road_ref,     // route number, drawn in a shield ("56")
    road_name,    // street / expressway name
    junction,     // named intersection (highway=traffic_signals + name), "交差点" suffix stripped
    count,
};

// ---- records (all little-endian, packed, 4-byte aligned sizes) ----
#pragma pack(push, 1)

struct FileHeader {
    uint32_t magic;        // nmap::magic
    uint32_t version;      // nmap::version
    uint32_t header_size;  // sizeof(FileHeader)
    uint32_t level_count;
    uint64_t level_off;    // -> LevelHeader[level_count]
    uint64_t string_off;   // -> string blob
    uint64_t string_len;
    double   minx, miny, maxx, maxy; // data extent, mercator meters
    uint64_t reserved[3];
};

// One level of detail, used when the view's ground m/px is in [min_mpp, max_mpp).
struct LevelHeader {
    float    min_mpp;
    float    max_mpp;      // last level: 1e9
    double   tile_size;    // mercator meters per tile edge
    double   grid_x0;      // mercator x of column 0's west edge
    double   grid_y0;      // mercator y of row 0's south edge
    uint32_t cols;
    uint32_t rows;
    uint64_t index_off;    // -> TileEntry[rows*cols], row-major, row 0 = south
    uint32_t tile_count;   // non-empty tiles (informational)
    uint32_t reserved[3];
};

struct TileEntry {
    uint64_t off;  // byte offset of the tile blob (0 = empty tile)
    uint32_t size; // blob size in bytes
    uint32_t reserved;
};

// tile blob = TileHeader, AreaRec[], LineRec[], LabelRec[], Pt16[]
struct TileHeader {
    uint32_t area_count;
    uint32_t line_count;
    uint32_t label_count;
    uint32_t pt_count;
};

// triangle list: pt[first .. first+count), count % 3 == 0
struct AreaRec {
    uint8_t  kind; // AreaKind
    uint8_t  pad[3];
    uint32_t first;
    uint32_t count;
};

// polyline pt[first .. first+count), count >= 2. Sorted by kind in a tile.
struct LineRec {
    uint8_t  kind;  // LineKind
    uint8_t  flags; // LineFlag bits
    uint8_t  lanes; // 0 = unknown
    uint8_t  layer; // OSM layer + 8 (8 = ground), clamped to 0..15
    uint32_t name;  // string offset or no_string
    uint32_t ref;   // string offset or no_string
    uint32_t first;
    uint32_t count;
};

struct LabelRec {
    uint8_t  kind; // LabelKind
    uint8_t  rank; // 0 = most important; renderer places low ranks first
    int16_t  x;
    int16_t  y;
    uint8_t  sub;  // road_ref / road_name: LineKind of the road; else 0
    uint8_t  pad;
    uint32_t name; // string offset
};

struct Pt16 {
    int16_t x;
    int16_t y;
};

#pragma pack(pop)

static_assert(sizeof(FileHeader) == 96);
static_assert(sizeof(LevelHeader) == 64);
static_assert(sizeof(TileEntry) == 16);
static_assert(sizeof(TileHeader) == 16);
static_assert(sizeof(AreaRec) == 12);
static_assert(sizeof(LineRec) == 20);
static_assert(sizeof(LabelRec) == 12);
static_assert(sizeof(Pt16) == 4);

} // namespace nmap
