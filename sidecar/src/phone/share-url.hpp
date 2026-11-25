#pragma once
#include <optional>
#include <string>
#include <string_view>

#include "../nav/geo.hpp"

// percent-decoding, '+' -> ' ' (query strings)
auto url_decode(std::string_view s) -> std::string;

// value of `key` in the query part of `url` (decoded), if present
auto query_param(std::string_view url, std::string_view key) -> std::optional<std::string>;

// "lat,lon" with nothing else around it (spaces allowed), in range
auto strict_latlon(std::string_view s) -> std::optional<LatLon>;

// coordinates in an (expanded) Google Maps share URL, docs/nav-roadmap.md §4:
// q=lat,lon -> the last geocode= element (base64 protobuf: field 2/3 =
// lat/lon x 1e6, sfixed32) -> daddr=lat,lon -> @lat,lon -> ll=lat,lon.
// nullopt when the URL has none (a place / address share): use the fallback.
auto coords_from_share_url(std::string_view url) -> std::optional<LatLon>;

// name and address from q= / daddr= ("〒790-0842 愛媛県松山市道後湯之町5-6 道後温泉本館"):
// the postal code is dropped, the last word is the name, the rest the address.
// Empty when the URL has no such text (or it is coordinates).
struct SharePlace {
    std::string name, addr;
};
auto place_from_share_url(std::string_view url) -> SharePlace;
