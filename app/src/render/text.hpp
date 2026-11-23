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
// frame (TTF_CreateText is expensive). Call frame_end() once per frame to evict
// entries that were not used this frame, so transient strings (changing numbers)
// don't leak.
enum class FontSize {
    xs,  // 13px  - minor labels (>= the 12px floor of §2-8)
    sm,  // 15px
    md,  // 20px
    lg,  // 28px  - big distance readout in the enlarged panel
    count,
};

enum class Align {
    left,
    center,
    right,
};

class TextCache {
  private:
    struct Entry {
        TTF_Text* text;
        bool      used;
    };

    TTF_TextEngine*                       engine = nullptr;
    std::array<TTF_Font*, size_t(FontSize::count)> fonts{};
    std::unordered_map<std::string, Entry> cache;

    auto key(const FontSize size, const std::string_view s) const -> std::string {
        return std::to_string(int(size)) + "\x1f" + std::string(s);
    }

    auto get(const FontSize size, const std::string_view s) -> TTF_Text* {
        const auto k  = key(size, s);
        const auto it = cache.find(k);
        if(it != cache.end()) {
            it->second.used = true;
            return it->second.text;
        }
        auto* const t = TTF_CreateText(engine, fonts[size_t(size)], s.data(), s.size());
        if(t == nullptr) {
            return nullptr;
        }
        cache.emplace(k, Entry{t, true});
        return t;
    }

  public:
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
            {regular, 13}, {regular, 15}, {regular, 20}, {bold, 28}};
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
        const auto dx = align == Align::center ? w / 2.f : align == Align::right ? float(w) : 0.f;
        TTF_DrawRendererText(t, x - dx, y);
    }

    // evict strings not drawn this frame
    auto frame_end() -> void {
        for(auto it = cache.begin(); it != cache.end();) {
            if(!it->second.used) {
                TTF_DestroyText(it->second.text);
                it = cache.erase(it);
            } else {
                it->second.used = false;
                ++it;
            }
        }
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
