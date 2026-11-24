#pragma once
#include <optional>
#include <string_view>

#include "../../src/nav/geo.hpp"
#include "../../src/nav/nav-types.hpp"

// Demo routes (§5 of the master prompt). Endpoints are OSM features picked
// from the Shikoku PBF by task 01 (scripts/find-pois.sh, reports/01-data.md);
// no online geocoder, no personal places. Chosen in task 05 with
// tools/routecmp so that each search condition visibly changes the route
// (comparison tables: reports/05-router.md).
struct Preset {
    std::string_view name;
    std::string_view desc;
    LatLon           from;
    LatLon           to;
    SearchOptions    options = {}; // initial search conditions (keys 1/2/3 toggle them)
    std::string_view to_name = {}; // shown on arrival
};

inline constexpr Preset presets[] = {
    // 松山市駅 (n3598694803) -> 道後温泉本館 (w235751036): 3.9 km of city turns
    {"city", "Matsuyama-shi sta. -> Dogo onsen honkan (city turns)", {33.835633, 132.761567}, {33.852064, 132.786433}, {}, "道後温泉本館"},
    // 松山市駅 -> JR 高知駅 (n11576325257): 154 km on the Matsuyama/Kochi expressways
    // with tolls, 120 km over R33 without (key 1)
    {"toll", "Matsuyama-shi sta. -> Kochi sta. (toll: expressway / no toll: R33)", {33.835633, 132.761567}, {33.567207, 133.543489}, {}, "JR 高知駅"},
    // JR 伊予西条駅 (n8599386263) -> 道の駅 天空の郷さんさん (a1251062182, 久万高原町):
    // expressway via Matsuyama normally; winding takes the mountain roads (黒森峠).
    // Starts with winding on (key 2 turns it off)
    {"winding", "Iyo-Saijo sta. -> Michi-no-eki Kuma (winding: mountain pass)", {33.912416, 133.187577}, {33.661507, 132.898321}, SearchOptions{.use_tolls = true, .winding = true, .wide = false}, "道の駅 天空の郷さんさん"},
    // 伊予鉄 三津駅 (n3634554436, Matsuyama) -> 余戸駅 (n3637536523): prefectural roads normally; wide takes
    // the multi-lane national road. Starts with wide on (key 3 turns it off)
    {"wide", "Mitsu sta. -> Yogo sta., Matsuyama (wide: multi-lane roads)", {33.863838, 132.719728}, {33.816035, 132.733663}, SearchOptions{.use_tolls = true, .winding = false, .wide = true}, "余戸駅"},
};

inline auto find_preset(const std::string_view name) -> std::optional<Preset> {
    for(const auto& p : presets) {
        if(p.name == name) {
            return p;
        }
    }
    return std::nullopt;
}
