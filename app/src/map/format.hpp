#pragma once
#include <cstdint>

// On-disk format for the ".nmap" map tile file. Designed to be mmap'd and used
// without parsing: fixed-size little-endian records, all cross-references are
// byte offsets (for the top-level directory) or element indices into typed
// pools. The host (aarch64 / x86) is little-endian; the writer asserts that.
//
// Full layout and rationale: src/map/FORMAT.md.
//
// Coordinates: stored as int32 "units" relative to the file origin (mercator
// meters min-corner). One unit = kCoordUnit meters (0.1 m), so the whole of
// Japan fits in int32 with 0.1 m precision. Convert with:
//   merc = origin + value * kCoordUnit.

namespace nmap {

constexpr uint32_t kMagic     = 0x50414d4e; // 'N''M''A''P' little-endian
constexpr uint32_t kVersion   = 1;
constexpr double   kCoordUnit = 0.1; // meters per stored coordinate unit

// ---- categories ----
enum class RoadKind : uint8_t {
    motorway = 0,
    trunk,
    primary,
    secondary,
    tertiary,
    residential, // unclassified / residential / living_street
    service,
    count,
};

enum class RoadFlag : uint8_t {
    oneway = 1 << 0,
    tunnel = 1 << 1,
    bridge = 1 << 2,
    toll   = 1 << 3,
    link   = 1 << 4, // ramp / *_link
};

enum class AreaKind : uint8_t {
    land = 0,  // filled coastline rings (drawn over the sea-colored background)
    water = 1, // lakes, reservoirs, riverbanks
    count,
};

enum class LineKind : uint8_t {
    river = 0,
    rail  = 1,
    count,
};

enum class LabelKind : uint8_t {
    city = 0,
    town,
    village,
    suburb,
    station,
    count,
};

// ---- records (all little-endian, tightly packed) ----
#pragma pack(push, 1)

struct Point32 {
    int32_t x;
    int32_t y;
};

struct BBox32 {
    int32_t minx, miny, maxx, maxy;
};

struct FileHeader {
    uint32_t magic;       // kMagic
    uint32_t version;     // kVersion
    double   origin_x;    // mercator meters, min corner (x)
    double   origin_y;    // mercator meters, min corner (y)
    double   span_x;      // mercator extent
    double   span_y;
    uint32_t zoom_count;  // number of ZoomHeader records
    uint32_t zoom_off;    // byte offset to ZoomHeader[zoom_count]
    uint32_t string_off;  // byte offset to the string blob (NUL-separated utf8)
    uint32_t string_len;  // length of the string blob in bytes
    uint32_t reserved[2];
};

// One level of detail. Selected when the view's ground m/px is in [min_mpp, max_mpp).
struct ZoomHeader {
    float    min_mpp;
    float    max_mpp; // last level: large sentinel (1e9)

    uint32_t pt_off, pt_count;     // Point32 pool (road / line geometry)
    uint32_t tri_off, tri_count;   // Point32 pool (area triangles: 3 verts each)
    uint32_t road_off, road_count; // Road[]
    uint32_t area_off, area_count; // Area[]
    uint32_t line_off, line_count; // Line[]
    uint32_t label_off, label_count; // Label[]
};

struct Road {
    uint8_t  kind;      // RoadKind
    uint8_t  flags;     // RoadFlag bitmask
    uint16_t lanes;     // 0 = unknown
    uint32_t name_ref;  // byte offset into string blob, 0xFFFFFFFF = none
    uint32_t pt_first;  // first index into ZoomHeader.pt pool
    uint32_t pt_count;  // number of points
    BBox32   bbox;
};

struct Area {
    uint8_t  kind;      // AreaKind
    uint8_t  pad[3];
    uint32_t tri_first; // first index into ZoomHeader.tri pool
    uint32_t tri_count; // number of vertices (multiple of 3)
    BBox32   bbox;
};

struct Line {
    uint8_t  kind;      // LineKind
    uint8_t  flags;
    uint16_t pad;
    uint32_t name_ref;
    uint32_t pt_first;
    uint32_t pt_count;
    BBox32   bbox;
};

struct Label {
    uint8_t  kind;      // LabelKind
    uint8_t  rank;      // 0 = most important
    uint16_t pad;
    uint32_t name_ref;
    int32_t  x;
    int32_t  y;
};

#pragma pack(pop)

static_assert(sizeof(Point32) == 8);
static_assert(sizeof(FileHeader) == 64);
static_assert(sizeof(ZoomHeader) == 56);
static_assert(sizeof(Road) == 32);
static_assert(sizeof(Area) == 28);
static_assert(sizeof(Line) == 32);
static_assert(sizeof(Label) == 16);

} // namespace nmap
