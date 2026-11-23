#pragma once
#include <array>
#include <string>
#include <string_view>
#include <unordered_map>

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

#include "../colors.hpp"

// Text drawing on top of SDL3_ttf's renderer text engine. Strings are cached as
// TTF_Text objects keyed by (font, string) so hot labels are not re-shaped every
// frame (TTF_CreateText is expensive). Call frame_end() once per frame: entries
// not drawn for `keep_frames` frames are evicted, so transient strings (changing
// numbers) don't pile up, while map labels that blink out for a moment (lost a
// collision test, scrolled off and back) don't pay the shaping + glyph upload
// again (that was the cause of > 33 ms frames).
enum class FontSize {
    xs, // 13px  - minor labels (>= the 12px floor of §2-8)
    sm, // 15px
    md, // 20px
    lg, // 28px bold - names / distances in the enlarged panel
    xl, // 36px bold - countdown distance in the enlarged panel
    count,
};

enum class Align {
    left,
    center,
    right,
};

struct TextCache {
    struct Entry {
        TTF_Text* text;
        uint64_t  used; // frame number of the last use
    };
    static constexpr auto keep_frames = uint64_t(150); // ~5 s at 30 fps
    static constexpr auto max_entries = size_t(1500);  // hard cap (then: drop everything idle this frame)
    uint64_t              frame       = 1;

    TTF_TextEngine*                                engine = nullptr;
    std::array<TTF_Font*, size_t(FontSize::count)> fonts{};
    std::unordered_map<std::string, Entry>         cache;

    auto key(const FontSize size, const std::string_view s) const -> std::string {
        return std::to_string(int(size)) + "\x1f" + std::string(s);
    }

    auto get(const FontSize size, const std::string_view s) -> TTF_Text* {
        const auto k  = key(size, s);
        const auto it = cache.find(k);
        if(it != cache.end()) {
            it->second.used = frame;
            return it->second.text;
        }
        auto* const t = TTF_CreateText(engine, fonts[size_t(size)], s.data(), s.size());
        if(t == nullptr) {
            return nullptr;
        }
        cache.emplace(k, Entry{t, frame});
        return t;
    }

    auto init(SDL_Renderer* const r, const char* const regular, const char* const bold) -> bool {
        engine = TTF_CreateRendererTextEngine(r);
        if(engine == nullptr) {
            return false;
        }
        struct Spec {
            const char* path;
            float       size;
        };
        const Spec specs[size_t(FontSize::count)] = {
            {regular, 13}, {regular, 15}, {regular, 20}, {bold, 28}, {bold, 36}};
        for(auto i = size_t(0); i < fonts.size(); i += 1) {
            fonts[i] = TTF_OpenFont(specs[i].path, specs[i].size);
            if(fonts[i] == nullptr) {
                return false;
            }
            TTF_SetFontHinting(fonts[i], TTF_HINTING_LIGHT);
        }
        return true;
    }

    // measure a string's pixel size (shapes via the cache)
    auto measure(const FontSize size, const std::string_view s, int* const w, int* const h) -> void {
        auto* const t = get(size, s);
        if(t != nullptr) {
            TTF_GetTextSize(t, w, h);
        } else {
            *w = 0;
            *h = 0;
        }
    }

    // `s` as is if it is at most `max_w` px wide, else cut at a character
    // boundary with "…" appended (measured with TTF_MeasureString: no TTF_Text
    // is created for the candidates)
    auto fit(const FontSize size, const std::string& s, const int max_w) const -> std::string {
        auto* const f   = fonts[size_t(size)];
        auto        w   = 0;
        auto        len = size_t(0);
        if(f == nullptr || !TTF_MeasureString(f, s.data(), s.size(), max_w, &w, &len) || len >= s.size()) {
            return s;
        }
        auto ell_w = 0;
        auto ell_l = size_t(0);
        TTF_MeasureString(f, "…", 0, 0, &ell_w, &ell_l);
        if(!TTF_MeasureString(f, s.data(), s.size(), std::max(0, max_w - ell_w), &w, &len)) {
            return s;
        }
        while(len > 0 && (static_cast<unsigned char>(s[len]) & 0xc0) == 0x80) {
            len -= 1; // never split a UTF-8 sequence
        }
        return s.substr(0, len) + "…";
    }

    // pixel width without creating a cached TTF_Text
    auto width(const FontSize size, const std::string_view s) const -> int {
        auto w = 0, h = 0;
        if(fonts[size_t(size)] == nullptr || !TTF_GetStringSize(fonts[size_t(size)], s.data(), s.size(), &w, &h)) {
            return 0;
        }
        return w;
    }

    // draw `s`; x is the anchor per `align`, y is the top of the text box
    auto draw(const FontSize size, const std::string_view s, const float x, const float y, const Align align, const Color c) -> void {
        auto* const t = get(size, s);
        if(t == nullptr) {
            return;
        }
        auto w = 0;
        auto h = 0;
        TTF_GetTextSize(t, &w, &h);
        TTF_SetTextColor(t, c.r, c.g, c.b, c.a);
        const auto dx = align == Align::center ? w / 2.f : align == Align::right ? float(w)
                                                                                 : 0.f;
        TTF_DrawRendererText(t, x - dx, y);
    }

    // evict strings not drawn for a while
    auto frame_end() -> void {
        const auto full = cache.size() > max_entries;
        for(auto it = cache.begin(); it != cache.end();) {
            const auto idle = frame - it->second.used;
            if(idle > keep_frames || (full && idle > 0)) {
                TTF_DestroyText(it->second.text);
                it = cache.erase(it);
            } else {
                ++it;
            }
        }
        frame += 1;
    }

    auto deinit() -> void {
        for(auto& [k, e] : cache) {
            TTF_DestroyText(e.text);
        }
        cache.clear();
        for(auto* const f : fonts) {
            if(f != nullptr) {
                TTF_CloseFont(f);
            }
        }
        if(engine != nullptr) {
            TTF_DestroyRendererTextEngine(engine);
        }
    }
};
