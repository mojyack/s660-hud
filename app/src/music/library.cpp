#include "library.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>

#include <nlohmann/json.hpp>
#include <sys/stat.h>

#include <turbojpeg.h>
#include <vorbis/vorbisfile.h>

#include "../core/colors.hpp"
#include "../core/log.hpp"

// helpers are static, not in an anonymous namespace: cutil's LOG_* / ensure
// parse the function name, and "{anonymous}::" breaks that (see app.cpp)
namespace music_scan {
struct Scanned {
    Track       track;
    std::string album, album_artist;
    int         year = 0;
    int         no   = 0; // track number (tag, else the file name's leading number), 0 = unknown
};

} // namespace music_scan
using music_scan::Scanned;

static auto tag(vorbis_comment* const vc, const char* const key) -> std::string {
    const auto* const v = vorbis_comment_query(vc, key, 0); // keys are case-insensitive
    return v != nullptr ? v : "";
}

// "-7.89 dB" + peak "0.98" -> linear gain that never clips the peak
static auto replay_gain(vorbis_comment* const vc, const char* const gain_key, const char* const peak_key) -> float {
    const auto g = tag(vc, gain_key);
    if(g.empty()) {
        return 1;
    }
    const auto peak = std::atof(tag(vc, peak_key).c_str());
    const auto lin  = std::pow(10.f, float(std::atof(g.c_str())) / 20);
    return peak > 0 ? std::min(lin, float(1 / peak)) : lin;
}

static auto read_track(const std::filesystem::path& path) -> std::optional<Scanned> {
    auto vf = OggVorbis_File();
    ensure(ov_fopen(path.c_str(), &vf) == 0, "not an ogg vorbis file: {}", path.string());
    auto  s          = Scanned();
    auto* vc         = ov_comment(&vf, -1);
    s.track.path     = path.string();
    s.track.title    = tag(vc, "TITLE");
    s.track.artist   = tag(vc, "ARTIST");
    s.track.duration = std::max(0.0, ov_time_total(&vf, -1));
    s.album          = tag(vc, "ALBUM");
    s.album_artist   = tag(vc, "ALBUMARTIST");
    if(s.album_artist.empty()) {
        s.album_artist = tag(vc, "ALBUM ARTIST");
    }
    auto no = tag(vc, "TRACKNUMBER");
    if(no.empty()) {
        no = tag(vc, "TRACK");
    }
    s.no             = std::atoi((no.empty() ? path.filename().string() : no).c_str());
    s.year           = std::atoi(tag(vc, "DATE").c_str());
    s.track.rg_track = replay_gain(vc, "REPLAYGAIN_TRACK_GAIN", "REPLAYGAIN_TRACK_PEAK");
    s.track.rg_album = replay_gain(vc, "REPLAYGAIN_ALBUM_GAIN", "REPLAYGAIN_ALBUM_PEAK");
    if(s.track.rg_album == 1) {
        s.track.rg_album = s.track.rg_track;
    }
    ov_clear(&vf);
    if(s.track.title.empty()) {
        s.track.title = path.stem().string();
    }
    return s;
}

// --- cover ---
namespace music_scan {
struct Image {
    int                  w = 0, h = 0, ch = 3;
    std::vector<uint8_t> px;

    auto at(const int x, const int y, const int c) const -> float {
        return px[(size_t(std::clamp(y, 0, h - 1)) * w + std::clamp(x, 0, w - 1)) * ch + c];
    }
    auto bilinear(const float x, const float y, const int c) const -> float {
        const auto x0 = int(std::floor(x)), y0 = int(std::floor(y));
        const auto fx = x - x0, fy = y - y0;
        return (at(x0, y0, c) * (1 - fx) + at(x0 + 1, y0, c) * fx) * (1 - fy) +
               (at(x0, y0 + 1, c) * (1 - fx) + at(x0 + 1, y0 + 1, c) * fx) * fy;
    }
};

} // namespace music_scan
using music_scan::Image;

static auto decode_jpeg(const std::string& path, const int min_side) -> Image {
    auto* const tj = tj3Init(TJINIT_DECOMPRESS);
    if(tj == nullptr) {
        return {};
    }
    auto img = Image();
    auto buf = std::vector<uint8_t>();
    if(auto f = std::unique_ptr<FILE, decltype(&fclose)>(fopen(path.c_str(), "rb"), &fclose)) {
        fseek(f.get(), 0, SEEK_END);
        buf.resize(size_t(std::max(0L, ftell(f.get()))));
        fseek(f.get(), 0, SEEK_SET);
        buf.resize(fread(buf.data(), 1, buf.size(), f.get()));
    }
    if(!buf.empty() && tj3DecompressHeader(tj, buf.data(), buf.size()) == 0) {
        const auto w = tj3Get(tj, TJPARAM_JPEGWIDTH), h = tj3Get(tj, TJPARAM_JPEGHEIGHT);
        // the smallest DCT scaling that keeps the short side >= min_side (fast for big covers)
        auto  n      = 0;
        auto* sf     = tj3GetScalingFactors(&n);
        auto  best   = tjscalingfactor{1, 1};
        auto  best_s = 1.0;
        for(auto i = 0; i < n; i += 1) {
            const auto s = double(sf[i].num) / sf[i].denom;
            if(s < best_s && TJSCALED(std::min(w, h), sf[i]) >= min_side) {
                best   = sf[i];
                best_s = s;
            }
        }
        tj3SetScalingFactor(tj, best);
        img.w = TJSCALED(w, best);
        img.h = TJSCALED(h, best);
        img.px.resize(size_t(img.w) * img.h * 3);
        if(tj3Decompress8(tj, buf.data(), buf.size(), img.px.data(), 0, TJPF_RGB) != 0) {
            LOG_WARN(logger, "cover {}: {}", path, tj3GetErrorStr(tj));
            img = Image();
        }
    }
    tj3Destroy(tj);
    return img;
}

// box blur along x and y (3 runs approximate a gaussian)
static auto box_blur(Image& img, const int r) -> void {
    auto tmp = std::vector<float>(img.px.size());
    for(auto pass = 0; pass < 2; pass += 1) {
        const auto horiz = pass == 0;
        const auto n = horiz ? img.w : img.h, m = horiz ? img.h : img.w;
        for(auto j = 0; j < m; j += 1) {
            for(auto i = 0; i < n; i += 1) {
                for(auto c = 0; c < img.ch; c += 1) {
                    auto sum = 0.f;
                    for(auto k = -r; k <= r; k += 1) {
                        const auto q = i + k;
                        sum += q < 0 || q >= n ? 0.f : (horiz ? img.at(q, j, c) : img.at(j, q, c)); // outside: transparent
                    }
                    const auto x = horiz ? i : j, y = horiz ? j : i;
                    tmp[(size_t(y) * img.w + x) * img.ch + c] = sum / (2 * r + 1);
                }
            }
        }
        for(auto i = size_t(0); i < tmp.size(); i += 1) {
            img.px[i] = uint8_t(std::lround(tmp[i]));
        }
    }
}

// the cache: one [path, mtime_ns, size, title, artist, duration, album,
// album_artist, no, year, rg_track, rg_album] per file. Opening every .ogg
// takes ~9 ms on the Zero 2W (ov_open seeks around to find the length), so
// 2000 files would take ~18 s at every start; a stat per file is enough when
// nothing changed.
static auto file_key(const std::string& path) -> std::pair<int64_t, int64_t> {
    struct stat st;
    if(stat(path.c_str(), &st) != 0) {
        return {-1, -1};
    }
    return {int64_t(st.st_mtim.tv_sec) * 1'000'000'000 + st.st_mtim.tv_nsec, int64_t(st.st_size)};
}

static auto load_cache(const std::string& cache) -> std::map<std::string, std::pair<std::pair<int64_t, int64_t>, Scanned>> {
    auto ret = std::map<std::string, std::pair<std::pair<int64_t, int64_t>, Scanned>>();
    auto f   = std::ifstream(cache);
    if(!f) {
        return ret;
    }
    try {
        for(const auto& e : nlohmann::json::parse(f)) {
            auto s = Scanned{
                .track = {
                    .path     = e[0].get<std::string>(),
                    .title    = e[3].get<std::string>(),
                    .artist   = e[4].get<std::string>(),
                    .duration = e[5].get<double>(),
                    .rg_track = e[10].get<float>(),
                    .rg_album = e[11].get<float>(),
                },
                .album        = e[6].get<std::string>(),
                .album_artist = e[7].get<std::string>(),
                .year         = e[9].get<int>(),
                .no           = e[8].get<int>(),
            };
            auto path = s.track.path; // not s.track.path itself: the pair below moves s first
            ret.emplace(std::move(path), std::pair(std::pair(e[1].get<int64_t>(), e[2].get<int64_t>()), std::move(s)));
        }
    } catch(const std::exception& ex) {
        LOG_WARN(logger, "music cache {}: {}, rescanning", cache, ex.what());
        ret.clear();
    }
    return ret;
}

static auto save_cache(const std::string& cache, const std::vector<std::pair<std::pair<int64_t, int64_t>, const Scanned*>>& all) -> void {
    auto j = nlohmann::json::array();
    for(const auto& [k, s] : all) {
        j.push_back({s->track.path, k.first, k.second, s->track.title, s->track.artist, s->track.duration, s->album, s->album_artist, s->no, s->year, s->track.rg_track, s->track.rg_album});
    }
    const auto tmp = cache + ".tmp";
    auto       ec  = std::error_code();
    if(auto f = std::ofstream(tmp); !(f << j.dump() && f.flush()) || (f.close(), std::filesystem::rename(tmp, cache, ec), ec)) {
        LOG_WARN(logger, "music cache {}: cannot write", cache);
    }
}

auto scan_library(const std::string& root, const std::string& cache) -> Library {
    namespace fs      = std::filesystem;
    const auto t0     = std::chrono::steady_clock::now();
    auto       cached = cache.empty() ? decltype(load_cache("")){} : load_cache(cache);
    auto       by_dir = std::map<std::string, std::vector<Scanned>>();
    auto       keys   = std::map<std::string, std::pair<int64_t, int64_t>>();
    auto       ec     = std::error_code();
    auto       misses = 0;
    for(auto it = fs::recursive_directory_iterator(root, fs::directory_options::follow_directory_symlink, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if(it->path().extension() != ".ogg") {
            continue;
        }
        const auto path = it->path().string();
        const auto key  = file_key(path);
        auto       s    = std::optional<Scanned>();
        if(const auto c = cached.find(path); c != cached.end() && c->second.first == key) {
            s = std::move(c->second.second);
        } else {
            misses += 1;
            s = read_track(it->path());
        }
        if(s) {
            keys[path] = key;
            by_dir[it->path().parent_path().string()].push_back(std::move(*s));
        }
    }
    if(!cache.empty() && (misses > 0 || keys.size() != cached.size())) {
        auto all = std::vector<std::pair<std::pair<int64_t, int64_t>, const Scanned*>>();
        for(const auto& [dir, ts] : by_dir) {
            for(const auto& t : ts) {
                all.emplace_back(keys[t.track.path], &t);
            }
        }
        save_cache(cache, all);
    }
    if(ec) {
        LOG_WARN(logger, "music {}: {}", root, ec.message());
    }
    auto lib = Library();
    for(auto& [dir, ts] : by_dir) {
        std::ranges::sort(ts, [](const Scanned& a, const Scanned& b) { return std::pair(a.no, a.track.path) < std::pair(b.no, b.track.path); });
        auto& al  = lib.albums.emplace_back();
        al.dir    = dir;
        al.name   = !ts[0].album.empty() ? ts[0].album : fs::path(dir).filename().string();
        al.artist = !ts[0].album_artist.empty() ? ts[0].album_artist : ts[0].track.artist;
        al.year   = ts[0].year != 0 ? ts[0].year : std::atoi(fs::path(dir).filename().c_str());
        al.first  = int(lib.tracks.size());
        al.count  = int(ts.size());
        for(auto& s : ts) {
            s.track.album = int(lib.albums.size() - 1);
            s.track.no    = int(&s - ts.data()) + 1;
            lib.tracks.push_back(std::move(s.track));
        }
    }
    LOG_INFO(logger, "music {}: {} albums, {} tracks, {} read ({} ms)", root, lib.albums.size(), lib.tracks.size(), misses,
             std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    return lib;
}

auto load_cover(const std::string& album_dir) -> Cover {
    constexpr auto size = Cover::art_size;
    const auto     t0   = std::chrono::steady_clock::now();
    auto           src  = decode_jpeg(album_dir + "/cover.jpg", size);
    if(src.px.empty()) {
        return {};
    }
    auto cover = Cover{.ok = true};
    // center crop to a square (music-hu.md), resampled to art_size
    const auto side = std::min(src.w, src.h);
    const auto ox = (src.w - side) / 2.f, oy = (src.h - side) / 2.f;
    const auto k = float(side) / size;
    cover.art.resize(size_t(size) * size * 3);
    for(auto y = 0; y < size; y += 1) {
        for(auto x = 0; x < size; x += 1) {
            for(auto c = 0; c < 3; c += 1) {
                cover.art[(size_t(y) * size + x) * 3 + c] = uint8_t(src.bilinear(ox + (x + .5f) * k - .5f, oy + (y + .5f) * k - .5f, c));
            }
        }
    }

    // background (the mock: the art scaled to 520x520 at (-20,-150), gaussian
    // blur sd 22, opacity .75 over the bg gradient, then #020308 at .55).
    // Blurred small: 64 px art (+8 px transparent margin) with alpha, so the
    // blur fades out past the art's edges as in the mock.
    constexpr auto art_px = 64, pad = 8, bw = art_px + 2 * pad;
    auto           blur = Image{.w = bw, .h = bw, .ch = 4, .px = std::vector<uint8_t>(size_t(bw) * bw * 4)};
    const auto     step = size / art_px;
    for(auto y = 0; y < art_px; y += 1) {
        for(auto x = 0; x < art_px; x += 1) {
            for(auto c = 0; c < 3; c += 1) {
                auto sum = 0;
                for(auto j = 0; j < step; j += 1) {
                    for(auto i = 0; i < step; i += 1) {
                        sum += cover.art[(size_t(y * step + j) * size + x * step + i) * 3 + c];
                    }
                }
                blur.px[(size_t(y + pad) * bw + x + pad) * 4 + c] = uint8_t(sum / (step * step));
            }
            blur.px[(size_t(y + pad) * bw + x + pad) * 4 + 3] = 255;
        }
    }
    // sd 22 of 520 px = 2.7 px at 64; three box runs of radius 2 give sd 2.4
    for(auto i = 0; i < 3; i += 1) {
        box_blur(blur, 2);
    }
    cover.bg.resize(size_t(Cover::bg_w) * Cover::bg_h * 3);
    const auto bg0 = colors::bg0, bg1 = colors::bg1;
    for(auto y = 0; y < Cover::bg_h; y += 1) {
        const auto sy   = (y + .5f) * 272 / Cover::bg_h;
        const auto grad = mix(bg0, bg1, sy / 272);
        for(auto x = 0; x < Cover::bg_w; x += 1) {
            const auto sx = (x + .5f) * 480 / Cover::bg_w;
            // canvas -> blur image px (art 520 px wide at (-20, -150))
            const auto u = (sx + 20) / 520 * art_px + pad - .5f, v = (sy + 150) / 520 * art_px + pad - .5f;
            const auto a = blur.bilinear(u, v, 3) / 255 * .75f;
            for(auto c = 0; c < 3; c += 1) {
                const auto g                                    = float(c == 0 ? grad.r : c == 1 ? grad.g
                                                                                                 : grad.b);
                const auto d                                    = float(c == 0 ? bg1.r : c == 1 ? bg1.g
                                                                                                : bg1.b);
                const auto img                                  = blur.bilinear(u, v, c) * .75f; // premultiplied (transparent margin is 0)
                cover.bg[(size_t(y) * Cover::bg_w + x) * 3 + c] = uint8_t(std::clamp((g * (1 - a) + img) * .45f + d * .55f, 0.f, 255.f));
            }
        }
    }
    LOG_INFO(logger, "cover {}: {} ms", album_dir, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    return cover;
}
