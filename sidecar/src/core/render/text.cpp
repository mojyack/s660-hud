#include <algorithm>
#include <climits>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

#include "../idle-io.hpp"
#include "../log.hpp"
#include "text.hpp"

namespace {
// decode one UTF-8 sequence at s[i], advancing i (invalid bytes -> U+FFFD)
auto next_cp(const std::string_view s, size_t& i) -> char32_t {
    const auto c = uint8_t(s[i]);
    const auto n = c < 0x80 ? 0 : (c & 0xe0) == 0xc0 ? 1
                              : (c & 0xf0) == 0xe0   ? 2
                              : (c & 0xf8) == 0xf0   ? 3
                                                     : -1;
    if(n < 0 || i + n >= s.size()) {
        i += 1;
        return n == 0 ? c : U'\uFFFD';
    }
    auto cp = char32_t(n == 0 ? c : c & (0x3f >> n));
    for(auto k = 1; k <= n; k += 1) {
        cp = (cp << 6) | (uint8_t(s[i + k]) & 0x3f);
    }
    i += n + 1;
    return cp;
}

auto key(const FontSize size, const char32_t cp) -> uint64_t {
    return uint64_t(size) << 32 | cp;
}
} // namespace

auto TextCache::init(const Renderer& r, const char* const regular, const char* const bold, const std::span<const unsigned char> hud) -> bool {
    return open(regular, bold, hud) && init_gl(r);
}

auto TextCache::open(const char* const regular, const char* const bold, const std::span<const unsigned char> hud) -> bool {
    ensure(FT_Init_FreeType(&ft) == 0);
    paths = {regular, bold};
    struct Spec {
        const char* path;
        int         px;
    };
    const Spec specs[size_t(FontSize::count)] = {{regular, 13}, {regular, 15}, {regular, 20}, {bold, 28}, {bold, 36}, {bold, 20}, {bold, 12}, {bold, 16}, {nullptr, 116}, {nullptr, 62}, {nullptr, 24}, {nullptr, 17}, {nullptr, 14}, {nullptr, 22}}; // nullptr: hud
    for(auto i = size_t(0); i < fonts.size(); i += 1) {
        auto& f = fonts[i];
        if(specs[i].path == nullptr) {
            ensure(FT_New_Memory_Face(ft, hud.data(), FT_Long(hud.size()), 0, &f.face) == 0, "hud font");
        } else {
            ensure(FT_New_Face(ft, specs[i].path, 0, &f.face) == 0, "font {}", specs[i].path);
        }
        ensure(FT_Set_Pixel_Sizes(f.face, 0, specs[i].px) == 0);
        const auto& m = f.face->size->metrics;
        f.ascent      = int((m.ascender + 63) >> 6);
        f.height      = f.ascent + int((-m.descender + 63) >> 6);
    }
    return true;
}

auto TextCache::init_gl(const Renderer& r) -> bool {
    renderer = &r;
    glGenTextures(1, &atlas);
    glBindTexture(GL_TEXTURE_2D, atlas);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, atlas_size, atlas_size, 0, GL_ALPHA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    clear_atlas();
    return true;
}

// a glyph whose outline is not in the page cache yet costs ~3 ms on the
// Zero 2W (SD reads scattered over a 20 MB .ttc) instead of 0.1 ms, so a
// new song title dropped frames. Read both files into the page cache in
// the background (1.7 s; POSIX_FADV_WILLNEED alone reads only 512 KB per call).
// Called after the first frame: on a cold boot these 40 MB of reads compete
// with loading the GL driver and delayed the first frame by ~1.6 s.
// ponytail: the page cache may drop them under memory pressure;
// FT_New_Memory_Face (+40 MB RSS) if that shows up as jank.
auto TextCache::prefetch() const -> void {
    std::thread([paths = paths] {
        idle_io();
        for(const auto& path : paths) {
            if(const auto fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC); fd >= 0) {
                const auto size = lseek(fd, 0, SEEK_END);
                for(auto off = off_t(0); off < size; off += 1 << 19) {
                    posix_fadvise(fd, off, 1 << 19, POSIX_FADV_WILLNEED);
                }
                close(fd);
            }
        }
    }).detach();
}

auto TextCache::deinit() -> void {
    for(auto& f : fonts) {
        if(f.face != nullptr) {
            FT_Done_Face(f.face);
            f.face = nullptr;
        }
    }
    if(ft != nullptr) {
        FT_Done_FreeType(ft);
        ft = nullptr;
    }
    if(atlas != 0) {
        glDeleteTextures(1, &atlas);
        atlas = 0;
    }
}

auto TextCache::clear_atlas() -> void {
    glyphs.clear();
    pen_x = 1;
    pen_y = 1;
    row_h = 0;
    // texels outside any glyph must be transparent (linear filtering samples
    // the 1px gaps)
    glBindTexture(GL_TEXTURE_2D, atlas);
    const auto zero = std::vector<uint8_t>(size_t(atlas_size) * atlas_size);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, atlas_size, atlas_size, GL_ALPHA, GL_UNSIGNED_BYTE, zero.data());
}

auto TextCache::glyph(const FontSize size, const char32_t cp) -> const Glyph* {
    const auto k = key(size, cp);
    if(const auto it = glyphs.find(k); it != glyphs.end()) {
        return &it->second;
    }
    const auto face = fonts[size_t(size)].face;
    if(FT_Load_Char(face, cp, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT) != 0) {
        return &glyphs.emplace(k, Glyph{}).first->second; // nothing to draw, no advance
    }
    const auto& bm = face->glyph->bitmap;
    const auto  w  = int(bm.width);
    const auto  h  = int(bm.rows);
    if(pen_x + w + 1 > atlas_size) {
        pen_x = 1;
        pen_y += row_h + 1;
        row_h = 0;
    }
    if(pen_y + h + 1 > atlas_size) {
        return nullptr;
    }
    if(w > 0 && h > 0) {
        auto rows = std::vector<uint8_t>(size_t(w) * h);
        for(auto y = 0; y < h; y += 1) {
            std::copy_n(bm.buffer + y * bm.pitch, w, rows.begin() + y * w);
        }
        glBindTexture(GL_TEXTURE_2D, atlas);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, pen_x, pen_y, w, h, GL_ALPHA, GL_UNSIGNED_BYTE, rows.data());
    }
    constexpr auto s = 1.f / atlas_size;
    const auto     g = Glyph{
        .u0      = pen_x * s,
        .v0      = pen_y * s,
        .u1      = (pen_x + w) * s,
        .v1      = (pen_y + h) * s,
        .w       = w,
        .h       = h,
        .left    = face->glyph->bitmap_left,
        .top     = face->glyph->bitmap_top,
        .advance = int((face->glyph->advance.x + 32) >> 6),
    };
    pen_x += w + 1;
    row_h = std::max(row_h, h);
    return &glyphs.emplace(k, g).first->second;
}

auto TextCache::width(const FontSize size, const std::string_view s) -> int {
    auto w = 0;
    for(auto i = size_t(0); i < s.size();) {
        auto g = glyph(size, next_cp(s, i));
        if(g == nullptr) {
            clear_atlas();
            return width(size, s);
        }
        w += g->advance;
    }
    return w;
}

auto TextCache::ink_rows(const FontSize size, const std::string_view s) -> std::pair<int, int> {
    width(size, s); // every glyph in the atlas
    const auto asc = fonts[size_t(size)].ascent;
    auto       top = INT_MAX, bottom = INT_MIN;
    for(auto i = size_t(0); i < s.size();) {
        const auto& g = *glyph(size, next_cp(s, i));
        if(g.h > 0) {
            top    = std::min(top, asc - g.top);
            bottom = std::max(bottom, asc - g.top + g.h);
        }
    }
    return top <= bottom ? std::pair{top, bottom} : std::pair{0, fonts[size_t(size)].height};
}

auto TextCache::measure(const FontSize size, const std::string_view s, int* const w, int* const h) -> void {
    *w = width(size, s);
    *h = fonts[size_t(size)].height;
}

auto TextCache::fit(const FontSize size, const std::string& s, const int max_w) -> std::string {
    if(width(size, s) <= max_w) {
        return s;
    }
    const auto avail = max_w - width(size, "…");
    auto       w     = 0;
    auto       cut   = size_t(0);
    for(auto i = size_t(0); i < s.size();) {
        const auto g = glyph(size, next_cp(s, i));
        if(g == nullptr || (w += g->advance) > avail) {
            break;
        }
        cut = i;
    }
    return s.substr(0, cut) + "…";
}

auto TextCache::draw(const FontSize size, const std::string_view s, const float x, const float y, const Align align, const Color c, const bool subpx) -> void {
    const auto w    = width(size, s); // also makes sure every glyph is in the atlas
    const auto dx   = align == Align::center ? w / 2.f : align == Align::right ? float(w)
                                                                               : 0.f;
    const auto fc   = c.fcolor();
    auto       pen  = x - dx;
    const auto base = y + float(fonts[size_t(size)].ascent);
    auto       v    = std::vector<Vertex>();
    auto       idx  = std::vector<int>();
    for(auto i = size_t(0); i < s.size();) {
        const auto& g = *glyph(size, next_cp(s, i));
        if(g.w > 0) {
            // subpx: whole px relative to the origin, which keeps its fraction;
            // the quad grows by half a texel into the atlas' transparent gap
            // so the edge pixels get their filtered ramp
            const auto ox = subpx ? x - std::round(x) : 0.f;
            const auto oy = subpx ? y - std::round(y) : 0.f;
            const auto e  = subpx ? .5f : 0.f;
            const auto et = e / float(atlas_size);
            const auto x0 = std::round(pen - ox) + ox + g.left - e;
            const auto y0 = std::round(base - oy) + oy - g.top - e;
            const auto x1 = x0 + g.w + e * 2;
            const auto y1 = y0 + g.h + e * 2;
            const auto n  = int(v.size());
            v.push_back({{x0, y0}, fc, {g.u0 - et, g.v0 - et}});
            v.push_back({{x1, y0}, fc, {g.u1 + et, g.v0 - et}});
            v.push_back({{x1, y1}, fc, {g.u1 + et, g.v1 + et}});
            v.push_back({{x0, y1}, fc, {g.u0 - et, g.v1 + et}});
            idx.insert(idx.end(), {n, n + 1, n + 2, n, n + 2, n + 3});
        }
        pen += g.advance;
    }
    renderer->geometry(v.data(), int(v.size()), idx.data(), int(idx.size()), atlas);
}

auto TextCache::draw_scaled(const FontSize size, const std::string_view s, const float x, const float base_y, const float scale, const Align align, const Color c) -> void {
    if(scale == 1) {
        draw(size, s, x, base_y - float(fonts[size_t(size)].ascent), align, c);
        return;
    }
    const auto w   = width(size, s) * scale;
    const auto dx  = align == Align::center ? w / 2.f : align == Align::right ? w
                                                                              : 0.f;
    const auto fc  = c.fcolor();
    auto       pen = x - dx;
    Vertex     v[4 * 8];
    int        idx[6 * 8];
    auto       nv = 0, ni = 0;
    for(auto i = size_t(0); i < s.size();) {
        const auto& g = *glyph(size, next_cp(s, i));
        if(g.w > 0 && nv < 4 * 8) {
            const auto x0 = pen + g.left * scale;
            const auto y0 = base_y - g.top * scale;
            const auto x1 = x0 + g.w * scale;
            const auto y1 = y0 + g.h * scale;
            v[nv]         = {{x0, y0}, fc, {g.u0, g.v0}};
            v[nv + 1]     = {{x1, y0}, fc, {g.u1, g.v0}};
            v[nv + 2]     = {{x1, y1}, fc, {g.u1, g.v1}};
            v[nv + 3]     = {{x0, y1}, fc, {g.u0, g.v1}};
            for(const auto k : {0, 1, 2, 0, 2, 3}) {
                idx[ni++] = nv + k;
            }
            nv += 4;
        }
        pen += g.advance * scale;
    }
    renderer->geometry(v, nv, idx, ni, atlas);
}

auto TextCache::draw_ink_centered(const FontSize size, const std::string_view s, const float cx, const float cy, const Color c) -> void {
    // ink columns as draw() places them, from a pen starting at 0
    width(size, s); // every glyph in the atlas
    auto left = INT_MAX, right = INT_MIN, pen = 0;
    for(auto i = size_t(0); i < s.size();) {
        const auto& g = *glyph(size, next_cp(s, i));
        if(g.w > 0) {
            left  = std::min(left, pen + g.left);
            right = std::max(right, pen + g.left + g.w);
        }
        pen += g.advance;
    }
    if(left > right) {
        return;
    }
    const auto [top, bottom] = ink_rows(size, s);
    draw(size, s, std::round(cx - (left + right) / 2.f), std::round(cy - (top + bottom) / 2.f), Align::left, c);
}

auto TextCache::draw_centered(const FontSize size, const std::string_view s, const float cx, const float cy, const Color c, const bool subpx) -> void {
    auto       i = size_t(0);
    const auto g = glyph(size, next_cp(s, i));
    if(g == nullptr) {
        return;
    }
    // subpx: laid out around the rounded centre, then moved by its fraction
    const auto fx = subpx ? cx - std::round(cx) : 0.f;
    const auto fy = subpx ? cy - std::round(cy) : 0.f;
    const auto x  = std::round(cx - fx - g->w / 2.f) - g->left + fx;
    const auto y  = std::round(cy - fy - g->h / 2.f) + g->top - fonts[size_t(size)].ascent + fy;
    draw(size, s.substr(0, i), x, y, Align::left, c, subpx);
}
