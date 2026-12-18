#pragma once
#include <array>
#include <cmath>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

#include <ft2build.h>
#include FT_FREETYPE_H

#include "renderer.hpp"

// Text drawing with FreeType and one GL_ALPHA glyph atlas. Japanese needs no
// shaping, so a string is laid out by summing glyph advances (no HarfBuzz).
// Glyphs are rasterized on first use; when the atlas is full it is cleared and
// refilled from the glyphs still in use (each draw() is its own draw call, so
// earlier strings of the frame are unaffected).
enum class FontSize {
    xs,  // 13px  - minor labels (>= the 12px floor of §2-8)
    sm,  // 15px
    md,  // 20px
    lg,  // 28px bold - names / distances in the enlarged panel
    xl,  // 36px bold - countdown distance in the enlarged panel
    mdb, // 20px bold - the music screen's track number
    xsb, // 12px bold - letters in map icons (取 / 検 / N)
    smb, // 16px bold - 3-digit speed-limit signs
    // the HUD's own font (Oxanium Bold; its digits are 0.9x Noto's, so sizes are 1.11x)
    hud_gear,  // 116px - the gear (drawn scaled for the drum / Select ON)
    hud_boost, // 62px - the boost value
    hud_g,     // 24px - the G value
    hud_kw,    // 17px - the power chart header
    hud_xs,    // 14px - units and labels
    hud_tile,  // 22px - tile values
    count,
};

enum class Align {
    left,
    center,
    right,
};

struct TextCache {
    struct Glyph {
        float u0, v0, u1, v1;
        int   w, h;      // bitmap size
        int   left, top; // bitmap offset from the pen position (top: up from the baseline)
        int   advance;
    };
    struct Font {
        FT_Face face   = nullptr;
        int     px     = 0; // nominal size
        int     ascent = 0; // px above the baseline
        int     height = 0; // ascent + descent: the text box height
    };
    static constexpr auto atlas_size = 2048; // VideoCore IV max texture size

    const Renderer*                           renderer = nullptr;
    FT_Library                                ft       = nullptr;
    std::array<std::string, 2>                paths; // regular, bold
    std::array<Font, size_t(FontSize::count)> fonts;
    std::unordered_map<uint64_t, Glyph>       glyphs; // (size << 32 | codepoint)
    GLuint                                    atlas = 0;
    int                                       pen_x = 0, pen_y = 0, row_h = 0; // shelf packer
    GeomBatch                                 batch;

    // hud: the HUD's font file in memory (must outlive the cache)
    auto init(const Renderer& r, const char* regular, const char* bold, std::span<const unsigned char> hud) -> bool; // open() + init_gl()
    auto open(const char* regular, const char* bold, std::span<const unsigned char> hud) -> bool;                    // FreeType only: any thread
    auto init_gl(const Renderer& r) -> bool;                                                                         // the atlas: the GL thread
    // reads the font files into the page cache in the background
    auto prefetch() const -> void;
    auto deinit() -> void;

    // nullptr when the atlas is full
    auto glyph(FontSize size, char32_t cp) -> const Glyph*;
    auto clear_atlas() -> void;

    // `s` as is if it is at most `max_w` px wide, else cut at a character
    // boundary with "…" appended
    auto fit(FontSize size, const std::string& s, int max_w) -> std::string;
    auto width(FontSize size, std::string_view s) -> int;
    // rows that have ink, from the top of the text box: [first, last + 1)
    // (for centring text on its visible shape rather than on the font box)
    auto ink_rows(FontSize size, std::string_view s) -> std::pair<int, int>;
    // draw `s`; x is the anchor per `align`, y is the top of the text box.
    // The glyphs go on whole px, or with subpx at (x, y)'s fraction, filtered
    // (moves smoothly with the map, slightly soft at a fraction)
    auto draw(FontSize size, std::string_view s, float x, float y, Align align, Color c, bool subpx = false) -> void;
    // draw `s` scaled by `scale`; x is the anchor per `align`, base_y the baseline
    auto draw_scaled(FontSize size, std::string_view s, float x, float base_y, float scale, Align align, Color c) -> void;
    auto ascent(const FontSize size) const -> int {
        return fonts[size_t(size)].ascent;
    }
    auto height(const FontSize size) const -> int {
        return fonts[size_t(size)].height;
    }
    auto px(const FontSize size) const -> int {
        return fonts[size_t(size)].px;
    }
    // the top y that centres `size` on cy (the text box is 1.45 em tall, the
    // glyphs' visual centre ~0.74 em below its top: Noto CJK)
    auto center_top(const FontSize size, const float cy) const -> float {
        return std::round(cy - px(size) * 0.74f);
    }
    // the top y that centres the ink of `s` (not the font box) on cy: one-line
    // labels in pills, where the estimate of center_top() shows by a pixel
    auto ink_top(const FontSize size, const std::string_view s, const float cy) -> float {
        const auto [top, bottom] = ink_rows(size, s);
        return std::floor(cy - (top + bottom) / 2.f); // half a px up on a tie: kana carry their weight low
    }
    // draw `s` with its ink box (not the advance / line box) centred on (cx, cy)
    // (numerals in a round sign)
    auto draw_ink_centered(FontSize size, std::string_view s, float cx, float cy, Color c) -> void;
    // draw the first character of `s` with its ink box centred on (cx, cy)
    // (for symbols like ♪ that sit off-centre in the font box)
    auto draw_centered(FontSize size, std::string_view s, float cx, float cy, Color c, bool subpx = false) -> void;
};
