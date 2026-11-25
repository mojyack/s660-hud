# .nmap map file format (version 2)

The map file written by `tools/maptile` and read by `src/map/tile-reader.hpp`
(`nmap::TileReader`) / drawn by `src/map/renderer.cpp` (`TileMap`).
The C++ definition is `src/map/format.hpp`; this document explains it.

## Design goals
- **mmap and use in place**: no parsing, no decompression, no pointers.
  Fixed-size packed records, little-endian, 64-bit byte offsets from the start
  of the file. The reader only validates offsets/counts against the file size.
- **Pre-processed**: geometry is projected (spherical Web Mercator, R = 6378137,
  `src/map/projection.hpp`), simplified per level (Douglas-Peucker), clipped to
  tiles, areas are triangulated (earcut) and clipped to the tile. A renderer
  visits only the tiles in view and transforms points with one affine per tile.
- One file per region (`data/map/japan.nmap`). Any extract works (a single
  region too); there is no region-specific constant in the format.

## Layout
```
FileHeader                         96 B, at offset 0
LevelHeader[level_count]           64 B each, at FileHeader.level_off
per level: TileEntry[rows*cols]    16 B each, at LevelHeader.index_off
tile blobs                         variable, 4-byte aligned
string blob                        at FileHeader.string_off, string_len bytes (last)
```

### FileHeader
| field | type | meaning |
|---|---|---|
| magic | u32 | `0x50414d4e` ("NMAP") |
| version | u32 | 2 |
| header_size | u32 | 96 |
| level_count | u32 | number of levels of detail |
| level_off | u64 | offset of `LevelHeader[level_count]` |
| string_off, string_len | u64 | string blob |
| minx, miny, maxx, maxy | f64 | data extent, mercator meters |
| reserved | u64[3] | 0 |

### LevelHeader
A level is used when the view's **ground** m/px (`MapView::zoom_mpp`) is in
`[min_mpp, max_mpp)`; the last level has `max_mpp = 1e9`. Levels are ordered
from the most detailed (0) to the coarsest.

| field | type | meaning |
|---|---|---|
| min_mpp, max_mpp | f32 | ground m/px range |
| tile_size | f64 | tile edge, mercator meters |
| grid_x0, grid_y0 | f64 | mercator x/y of column 0's west edge / row 0's south edge |
| cols, rows | u32 | grid size |
| index_off | u64 | `TileEntry[rows*cols]`, row-major, **row 0 = south** |
| tile_count | u32 | non-empty tiles (informational) |
| reserved | u32[3] | 0 |

Levels written by maptile 0.3 (`tools/maptile/src/main.cpp`, `levels`):

| level | ground m/px | tile (merc m) | DP tolerance (ground m) | content |
|---|---|---|---|---|
| 0 | 0–4 | 1024 | 0.5 | everything, incl. service roads, tertiary links |
| 1 | 4–6.5 | 4096 | 1.5 | + minor roads, trams, canals; no service roads |
| 2 | 6.5–10 | 8192 | 2.5 | as 1, but no residential / living_street / road, and unclassified only when ≥ 300 m long |
| 3 | 10–30 | 16384 | 5 | tertiary and up, rail, rivers (bridge/tunnel merged) |
| 4 | 30–120 | 65536 | 20 | secondary and up, rail, rivers |
| 5 | ≥120 | 262144 | 80 | motorway/trunk only, sea + big lakes, city labels |

Level 2 exists to keep vertex counts down: with every minor road, a city view
at 9.5 m/px held 165k vertices (Matsuyama); level 2 brings it to 48k, below
the 69k of level 1 at 6.4 m/px.

### TileEntry
| field | type | meaning |
|---|---|---|
| off | u64 | offset of the tile blob, 0 = empty tile |
| size | u32 | blob size in bytes |
| reserved | u32 | 0 |

### Tile blob
```
TileHeader { u32 area_count, line_count, label_count, pt_count }
AreaRec[area_count]     12 B
LineRec[line_count]     20 B
LabelRec[label_count]   12 B
Pt16[pt_count]          4 B  { i16 x, i16 y }
```
Coordinates are `int16` in `[0, 16384]` (`tile_extent`) relative to the tile's
south-west corner, **x east, y north**; one unit = `tile_size / 16384`
mercator meters (6 cm on level 0). Lines are split at tile edges (a line
crossing tiles appears once per tile, the pieces share their end points).

- **AreaRec** `{u8 kind, u8 pad[3], u32 first, u32 count}`: a triangle list
  `pt[first .. first+count)`, `count % 3 == 0`. `kind`: 0 = water (sea from
  the water polygons + lakes/reservoirs/riverbanks), 1 = park (reserved).
  Land is not stored: the renderer clears to the land colour and paints water.
- **LineRec** `{u8 kind, u8 flags, u8 lanes, u8 layer, u32 name, u32 ref, u32 first, u32 count}`:
  polyline `pt[first .. first+count)`, count ≥ 2. Sorted by kind in a tile.
  - kind (`LineKind`, also the draw order): 0 river, 1 rail, 2 service,
    3 minor (unclassified/residential/living_street/road), 4 tertiary,
    5 secondary, 6 primary, 7 trunk, 8 motorway.
  - flags: 1 oneway, 2 tunnel, 4 bridge, 8 toll, 16 link (`*_link` ramp).
  - lanes: 0 = unknown. layer: OSM `layer` + 8, clamped to 0..15.
  - name / ref: string offsets or `0xffffffff`.
- **LabelRec** `{u8 kind, u8 rank, i16 x, i16 y, u8 sub, u8 pad, u32 name}`:
  a point label (tile-local coordinates). kind: 0 city, 1 town, 2 village,
  3 suburb (suburb/quarter/neighbourhood), 4 station, 5 road_ref (route
  number shield), 6 road_name, 7 junction (named traffic signal; "交差点"
  suffix stripped; levels 0-1). rank: 0 = most important, placed first.
  sub: for road labels the `LineKind` of the road (shield colour), else 0.
  Road labels are generated by maptile along long roads (one per
  `label_step` ground meters); the renderer draws them horizontally.

### String blob
UTF-8, NUL-terminated strings, deduplicated, referenced by byte offset from
`string_off`. It is written last and ends with NUL; the reader checks that
byte to catch a truncated file.

## Versioning
Bump `nmap::version` on any incompatible change; the reader rejects other
versions (`TileMap::open` fails and the app falls back to the placeholder
grid). Rebuild with `scripts/build-maptiles.sh` (`FORCE=1` to force).
