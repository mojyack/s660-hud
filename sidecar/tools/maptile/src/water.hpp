#pragma once
#include <cstdio>
#include <string>

#include <gdal.h>
#include <ogr_api.h>

#include "collector.hpp"

// Sea polygons: osmdata.openstreetmap.de "water-polygons-split-4326" (WGS84
// shapefile), ideally pre-clipped to the region with ogr2ogr -clipsrc (see
// scripts/build-maptiles.sh). Each polygon becomes a water area; the renderer
// paints the land colour as background and water on top, so a clipped extract
// needs no closed coastline.

namespace maptile {

namespace detail {
inline auto push_ogr_ring(Store& store, OGRGeometryH ring) -> RawRing {
    auto       r = RawRing{store.pts.size(), 0};
    const auto n = OGR_G_GetPointCount(ring);
    for(auto i = 0; i < n; i += 1) {
        const auto w = to_wpt(OGR_G_GetY(ring, i), OGR_G_GetX(ring, i));
        if(store.pts.size() > r.first && store.pts.back().x == w.x && store.pts.back().y == w.y) {
            continue;
        }
        store.pts.push_back(w);
    }
    r.count = uint32_t(store.pts.size() - r.first);
    return r;
}

inline auto push_ogr_polygon(Store& store, OGRGeometryH poly) -> void {
    const auto nrings     = OGR_G_GetGeometryCount(poly);
    const auto ring_first = store.rings.size();
    for(auto i = 0; i < nrings; i += 1) {
        const auto r = push_ogr_ring(store, OGR_G_GetGeometryRef(poly, i));
        if(r.count < 4) {
            store.pts.resize(r.first);
            if(i == 0) {
                return; // degenerate outer ring: drop the polygon
            }
            continue;
        }
        store.rings.push_back(r);
    }
    if(store.rings.size() > ring_first) {
        store.areas.push_back(RawArea{AreaKind::water, ring_first, uint32_t(store.rings.size() - ring_first)});
    }
}
} // namespace detail

// returns the number of polygons read, or -1 on error
inline auto read_water_polygons(Store& store, const std::string& path, const Rect* const lonlat_filter) -> long {
    GDALAllRegister();
    auto* const ds = GDALOpenEx(path.c_str(), GDAL_OF_VECTOR | GDAL_OF_READONLY, nullptr, nullptr, nullptr);
    if(ds == nullptr) {
        fprintf(stderr, "[maptile] cannot open water polygons %s\n", path.c_str());
        return -1;
    }
    auto* const layer = GDALDatasetGetLayer(ds, 0);
    if(layer == nullptr) {
        GDALClose(ds);
        return -1;
    }
    if(lonlat_filter != nullptr) {
        OGR_L_SetSpatialFilterRect(layer, lonlat_filter->minx, lonlat_filter->miny, lonlat_filter->maxx, lonlat_filter->maxy);
    }
    OGR_L_ResetReading(layer);
    auto count = 0l;
    while(auto* const f = OGR_L_GetNextFeature(layer)) {
        auto* const g = OGR_F_GetGeometryRef(f);
        if(g != nullptr) {
            const auto type = wkbFlatten(OGR_G_GetGeometryType(g));
            if(type == wkbPolygon) {
                detail::push_ogr_polygon(store, g);
                count += 1;
            } else if(type == wkbMultiPolygon || type == wkbGeometryCollection) {
                for(auto i = 0; i < OGR_G_GetGeometryCount(g); i += 1) {
                    auto* const p = OGR_G_GetGeometryRef(g, i);
                    if(wkbFlatten(OGR_G_GetGeometryType(p)) == wkbPolygon) {
                        detail::push_ogr_polygon(store, p);
                        count += 1;
                    }
                }
            }
        }
        OGR_F_Destroy(f);
    }
    GDALClose(ds);
    return count;
}

} // namespace maptile
