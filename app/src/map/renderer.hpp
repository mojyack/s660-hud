#pragma once
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "../map_renderer.hpp" // MapRenderer interface + MapView (task 03)
#include "../render/renderer.hpp"
#include "../render/text.hpp"
#include "projection.hpp"
#include "tile_reader.hpp"

// TileMap: the real map layer. Reads an mmap'd .nmap file and draws it onto the
// 480x272 logical canvas, implementing task 03's MapRenderer interface so the
// app can swap it in for PlaceholderMap.
//
// Labels need a text engine, which the base draw() signature does not carry, so
// the app hands one in once via set_text(); if none is set, labels are skipped
// (geometry still draws, e.g. in the PNG tool before fonts are wired).
class TileMap final : public MapRenderer {
  public:
    auto open(const std::string& path) -> bool;
    auto is_open() const -> bool {
        return reader.is_open();
    }
    auto set_text(TextCache* const t) -> void {
        text = t;
    }

    // MapRenderer interface
    auto draw(const Renderer& r, const MapView& view, int w, int h) -> void override;

  private:
    nmap::TileReader reader;
    TextCache*       text = nullptr;

    // per-frame scratch (reused to avoid reallocating every frame)
    std::vector<SDL_Vertex> vbuf;
    std::vector<int>        ibuf;

    struct PlacedLabel {
        float minx, miny, maxx, maxy;
    };
    std::vector<PlacedLabel> placed;

    // batching helpers (defined in renderer.cpp)
    auto flush(const Renderer& r) -> void;
    auto add_quad(const SDL_FPoint p[4], SDL_FColor c) -> void;
    auto add_tri(SDL_FPoint a, SDL_FPoint b, SDL_FPoint cc, SDL_FColor c) -> void;
    auto thick_seg(const SDL_FPoint& a, const SDL_FPoint& b, float half, SDL_FColor c) -> void;

    auto draw_areas(const Renderer& r, const nmap::ZoomHeader& z, const mapns::ViewTransform& t,
                    const mapns::MercRect& vis, int kind, SDL_FColor col) -> void;
    auto draw_roads(const Renderer& r, const nmap::ZoomHeader& z, const mapns::ViewTransform& t,
                    const mapns::MercRect& vis, bool casing) -> void;
    auto draw_lines(const Renderer& r, const nmap::ZoomHeader& z, const mapns::ViewTransform& t,
                    const mapns::MercRect& vis) -> void;
    auto draw_labels(const Renderer& r, const nmap::ZoomHeader& z, const mapns::ViewTransform& t,
                     const mapns::MercRect& vis, int w, int h) -> void;
};
