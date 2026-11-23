#pragma once
#include <optional>
#include <string_view>

#include "geo.hpp"

// Demo routes (§5 of the master prompt / task 03 §2). The coordinates here are
// ROUGH PLACEHOLDERS in Shikoku, good enough for the skeleton to run end to end;
// the master replaces them with points looked up from the Shikoku PBF (station /
// place names). No personal/home coordinates are used.
struct Preset {
    std::string_view name;
    std::string_view desc;
    LatLon           from;
    LatLon           to;
};

inline constexpr Preset presets[] = {
    // 松山市街 → 道後温泉（市街地の右左折が多い）
    {"city", "Matsuyama city -> Dogo onsen (city turns)", {33.8392, 132.7650}, {33.8517, 132.7866}},
    // 松山市内 → 高知市内（有料道路あり/なしで経路が変わる）
    {"toll", "Matsuyama -> Kochi (toll on/off differs)", {33.8392, 132.7650}, {33.5597, 133.5311}},
    // 西条 → 久万高原（山間部: ワインディング優先の例）
    {"winding", "Saijo -> Kumakogen (winding example)", {33.9192, 133.1810}, {33.6560, 132.9050}},
    // 高松市街（広い道優先で細道を避ける例）
    {"wide", "Takamatsu city (wide-road example)", {34.3401, 134.0466}, {34.3160, 134.0470}},
};

inline auto find_preset(const std::string_view name) -> std::optional<Preset> {
    for(const auto& p : presets) {
        if(p.name == name) {
            return p;
        }
    }
    return std::nullopt;
}
