// meson test: share URL parsing (docs/nav-roadmap.md §4)
#include <cmath>
#include <cstdio>
#include <format>

#include "share-url.hpp"

namespace {
auto failures = 0;

auto check(const char* const url, const std::optional<LatLon> want) -> void {
    const auto got = coords_from_share_url(url);
    const auto ok  = got.has_value() == want.has_value() &&
                     (!got || (std::abs(got->lat - want->lat) < 1e-6 && std::abs(got->lon - want->lon) < 1e-6));
    if(!ok) {
        std::printf("FAIL %s -> %s\n", url, got ? std::format("{},{}", got->lat, got->lon).c_str() : "none");
        failures += 1;
    }
}
} // namespace

auto main() -> int {
    // dropped pin
    check("https://maps.google.com/?q=33.8521200,132.7863800&entry=gps&g_st=ic", LatLon{33.85212, 132.78638});
    // place / address: no coordinates (the shortcut's fallback is used)
    check("https://maps.google.com/?q=%E3%80%92790-0842+%E6%84%9B%E5%AA%9B%E7%9C%8C%E6%9D%BE%E5%B1%B1%E5%B8%82+%E9%81%93%E5%BE%8C%E6%B8%A9%E6%B3%89&ftid=0x0:0x1",
          std::nullopt);
    // route: the last geocode element is the destination (field1 varint first, then 2/3)
    check("https://maps.google.com/?geocode=FZhXBAIdSNXpBw%3D%3D;CAEV2IoEAh3MKOoH&saddr=33.839,132.765&daddr=%E9%81%93%E5%BE%8C&dirflg=d",
          LatLon{33.85212, 132.78638});
    check("https://maps.google.com/?daddr=33.5,133.25&dirflg=d", LatLon{33.5, 133.25});
    check("https://www.google.com/maps/place/x/@33.8521,132.7863,17z/data=abc", LatLon{33.8521, 132.7863});
    check("https://maps.google.com/?ll=33.1,132.2&z=10", LatLon{33.1, 132.2});
    check("https://maps.google.com/?q=999,1", std::nullopt);
    check("not a url", std::nullopt);
    if(url_decode("a%20b+c%E3%81%82") != "a b cあ") {
        std::printf("FAIL url_decode\n");
        failures += 1;
    }
    const auto place = [](const char* const url, const char* const name, const char* const addr) {
        const auto p = place_from_share_url(url);
        if(p.name != name || p.addr != addr) {
            std::printf("FAIL place %s -> '%s' '%s'\n", url, p.name.c_str(), p.addr.c_str());
            failures += 1;
        }
    };
    place("https://maps.google.com/?q=%E3%80%92790-0842+%E6%84%9B%E5%AA%9B%E7%9C%8C%E6%9D%BE%E5%B1%B1%E5%B8%82%E9%81%93%E5%BE%8C%E6%B9%AF%E4%B9%8B%E7%94%BA5-6+%E9%81%93%E5%BE%8C%E6%B8%A9%E6%B3%89%E6%9C%AC%E9%A4%A8&ftid=0x1",
          "道後温泉本館", "愛媛県松山市道後湯之町5-6");
    place("https://maps.google.com/?saddr=1,2&daddr=%E9%AB%98%E7%9F%A5%E5%9F%8E", "高知城", "");
    place("https://maps.google.com/?q=33.85,132.78", "", "");
    // a shop in a mall (a real share, 2026-11-24)
    place("https://www.google.com/maps?q=%E3%80%92791-0216+%E6%84%9B%E5%AA%9B%E7%9C%8C%E6%9D%B1%E6%B8%A9%E5%B8%82%E9%87%8E%E7%94%B0%EF%BC%93%E4%B8%81%E7%9B%AE1%E2%88%92%EF%BC%91%EF%BC%93+1%E9%9A%8E+%E3%83%95%E3%82%B8%E3%82%B0%E3%83%A9%E3%83%B3%E9%87%8D%E4%BF%A1+%E7%94%9F%E6%B4%BB%E9%A4%A8+%E7%9C%BC%E9%8F%A1%E5%B8%82%E5%A0%B4+%E3%83%95%E3%82%B8%E3%82%B0%E3%83%A9%E3%83%B3%E9%87%8D%E4%BF%A1%E5%BA%97&ftid=0x354fe87a6ed0b293:0xb2c0254f17407e49&entry=gps",
          "フジグラン重信 生活館 眼鏡市場 フジグラン重信店", "愛媛県東温市野田３丁目1−１３ 1階");
    std::printf("%s\n", failures == 0 ? "ok" : "failed");
    return failures == 0 ? 0 : 1;
}
