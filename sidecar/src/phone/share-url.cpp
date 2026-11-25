#include "share-url.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <vector>

#include "../util/trim.hpp"

namespace {
auto hex(const char c) -> int {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                                        : c >= 'A' && c <= 'F'   ? c - 'A' + 10
                                                                 : -1;
}

auto parse_double(std::string_view s) -> std::optional<double> {
    s = trim(s);
    if(!s.empty() && s.front() == '+') {
        s.remove_prefix(1);
    }
    auto v             = 0.0;
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if(ec != std::errc() || p != s.data() + s.size() || s.empty()) {
        return std::nullopt;
    }
    return v;
}

// standard or URL-safe alphabet, padding optional; nullopt on a bad character
auto base64_decode(const std::string_view s) -> std::optional<std::vector<uint8_t>> {
    auto out  = std::vector<uint8_t>();
    auto acc  = uint32_t(0);
    auto bits = 0;
    for(const auto c : s) {
        auto v = 0;
        if(c >= 'A' && c <= 'Z') {
            v = c - 'A';
        } else if(c >= 'a' && c <= 'z') {
            v = c - 'a' + 26;
        } else if(c >= '0' && c <= '9') {
            v = c - '0' + 52;
        } else if(c == '+' || c == '-') {
            v = 62;
        } else if(c == '/' || c == '_') {
            v = 63;
        } else if(c == '=') {
            break;
        } else {
            return std::nullopt;
        }
        acc = (acc << 6) | uint32_t(v);
        bits += 6;
        if(bits >= 8) {
            bits -= 8;
            out.push_back(uint8_t(acc >> bits));
        }
    }
    return out;
}

// top-level fields 2 and 3 as sfixed32 (wire type 5), / 1e6
auto geocode_latlon(const std::vector<uint8_t>& b) -> std::optional<LatLon> {
    auto       i      = size_t(0);
    const auto varint = [&](uint64_t& v) {
        v = 0;
        for(auto shift = 0; i < b.size() && shift < 64; shift += 7) {
            const auto c = b[i++];
            v |= uint64_t(c & 0x7f) << shift;
            if((c & 0x80) == 0) {
                return true;
            }
        }
        return false;
    };
    auto lat = std::optional<double>(), lon = std::optional<double>();
    while(i < b.size()) {
        auto tag = uint64_t(0);
        if(!varint(tag)) {
            return std::nullopt;
        }
        const auto field = tag >> 3;
        switch(tag & 7) {
        case 0: {
            auto v = uint64_t(0);
            if(!varint(v)) {
                return std::nullopt;
            }
        } break;
        case 1:
            i += 8;
            break;
        case 2: {
            auto len = uint64_t(0);
            if(!varint(len)) {
                return std::nullopt;
            }
            i += len;
        } break;
        case 5: {
            if(i + 4 > b.size()) {
                return std::nullopt;
            }
            const auto v = int32_t(uint32_t(b[i]) | uint32_t(b[i + 1]) << 8 | uint32_t(b[i + 2]) << 16 | uint32_t(b[i + 3]) << 24);
            i += 4;
            if(field == 2) {
                lat = v / 1e6;
            } else if(field == 3) {
                lon = v / 1e6;
            }
        } break;
        default:
            return std::nullopt;
        }
    }
    if(!lat || !lon || (*lat == 0 && *lon == 0)) {
        return std::nullopt;
    }
    return LatLon{*lat, *lon};
}
} // namespace

auto url_decode(const std::string_view s) -> std::string {
    auto out = std::string();
    for(auto i = size_t(0); i < s.size(); i += 1) {
        if(s[i] == '+') {
            out += ' ';
        } else if(s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) >= 0 && hex(s[i + 2]) >= 0) {
            out += char(hex(s[i + 1]) * 16 + hex(s[i + 2]));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

auto query_param(const std::string_view url, const std::string_view key) -> std::optional<std::string> {
    const auto q = url.find('?');
    if(q == std::string_view::npos) {
        return std::nullopt;
    }
    auto rest = url.substr(q + 1);
    rest      = rest.substr(0, rest.find('#'));
    while(!rest.empty()) {
        const auto amp  = rest.find('&');
        const auto pair = rest.substr(0, amp);
        const auto eq   = pair.find('=');
        if(pair.substr(0, eq) == key) {
            return eq == std::string_view::npos ? std::string() : url_decode(pair.substr(eq + 1));
        }
        rest = amp == std::string_view::npos ? std::string_view() : rest.substr(amp + 1);
    }
    return std::nullopt;
}

auto strict_latlon(const std::string_view s) -> std::optional<LatLon> {
    const auto comma = s.find(',');
    if(comma == std::string_view::npos) {
        return std::nullopt;
    }
    const auto lat = parse_double(s.substr(0, comma));
    const auto lon = parse_double(s.substr(comma + 1));
    if(!lat || !lon || std::abs(*lat) > 90 || std::abs(*lon) > 180) {
        return std::nullopt;
    }
    return LatLon{*lat, *lon};
}

auto coords_from_share_url(const std::string_view url) -> std::optional<LatLon> {
    if(const auto q = query_param(url, "q")) {
        if(const auto ll = strict_latlon(*q)) {
            return ll;
        }
    }
    if(const auto g = query_param(url, "geocode"); g && !g->empty()) {
        const auto last = std::string_view(*g).substr(g->rfind(';') == std::string::npos ? 0 : g->rfind(';') + 1);
        if(const auto bytes = base64_decode(last)) {
            if(const auto ll = geocode_latlon(*bytes)) {
                return ll;
            }
        }
    }
    if(const auto d = query_param(url, "daddr")) {
        if(const auto ll = strict_latlon(*d)) {
            return ll;
        }
    }
    // "/@lat,lon,15z" in the path (browser links)
    if(const auto at = url.find('@'); at != std::string_view::npos) {
        auto       s   = url.substr(at + 1);
        const auto c1  = s.find(',');
        const auto c2  = c1 == std::string_view::npos ? c1 : s.find_first_of(",/?", c1 + 1);
        const auto cut = c2 == std::string_view::npos ? s : s.substr(0, c2);
        if(const auto ll = strict_latlon(cut)) {
            return ll;
        }
    }
    if(const auto l = query_param(url, "ll")) {
        if(const auto ll = strict_latlon(*l)) {
            return ll;
        }
    }
    return std::nullopt;
}

auto place_from_share_url(const std::string_view url) -> SharePlace {
    auto text = query_param(url, "q");
    if(!text || text->empty()) {
        text = query_param(url, "daddr");
    }
    if(!text || strict_latlon(*text)) {
        return {};
    }
    // words, split at ASCII and ideographic spaces
    auto words = std::vector<std::string>();
    auto cur   = std::string();
    for(auto i = size_t(0); i <= text->size(); i += 1) {
        const auto ideo = text->compare(i, 3, "\u3000") == 0;
        if(i == text->size() || (*text)[i] == ' ' || ideo) {
            if(!cur.empty()) {
                words.push_back(std::move(cur));
                cur.clear();
            }
            i += ideo ? 2 : 0;
        } else {
            cur += (*text)[i];
        }
    }
    const auto postal = !words.empty() && words.front().starts_with("〒");
    if(postal) {
        words.erase(words.begin());
    }
    if(words.empty()) {
        return {};
    }
    if(words.size() == 1) {
        return postal ? SharePlace{words[0], words[0]} : SharePlace{words[0], ""};
    }
    // the address has no spaces, but a floor may follow it ("1階", "2F", "B1F")
    const auto floor = [](const std::string& w) {
        if(w.ends_with("階")) {
            return true;
        }
        auto d = std::string_view(w);
        if(d.starts_with('B')) {
            d.remove_prefix(1);
        }
        return d.size() >= 2 && d.back() == 'F' && std::ranges::all_of(d.substr(0, d.size() - 1), [](const char c) { return c >= '0' && c <= '9'; });
    };
    auto r = SharePlace{"", words[0]};
    auto i = size_t(1);
    for(; i + 1 < words.size() && floor(words[i]); i += 1) {
        r.addr += " " + words[i];
    }
    for(; i < words.size(); i += 1) {
        r.name += (r.name.empty() ? "" : " ") + words[i];
    }
    return r;
}
