#pragma once
#include <cstdint>
#include <string>
#include <vector>

// The music library, read from the .ogg files' own tags (Vorbis comments).
// An album is a directory holding .ogg files (so each disc of a multi-disc
// set is its own album), with an optional cover.jpg next to them.
struct Track {
    std::string path;
    std::string title;
    std::string artist;
    double      duration = 0;               // s
    int         album    = 0;               // index into Library::albums
    int         no       = 0;               // track number in the album (1-based)
    float       rg_track = 1, rg_album = 1; // ReplayGain as linear gain, limited by the peak (1: no tags)
};

struct Album {
    std::string dir;
    std::string name;
    std::string artist;               // ALBUMARTIST, else the first track's ARTIST (groups the "artist" range)
    int         year  = 0;            // DATE tag, else the directory name's leading year; 0 = unknown
    int         first = 0, count = 0; // its tracks: Library::tracks[first, first + count), in track order
};

struct Library {
    std::vector<Track> tracks; // album by album, albums in path order (artist dir, then date-prefixed album dir)
    std::vector<Album> albums;

    // the track's artist, else its album's
    auto artist(const Track& t) const -> const std::string& {
        return t.artist.empty() ? albums[size_t(t.album)].artist : t.artist;
    }
    // "artist — album"
    auto byline(const Track& t) const -> std::string {
        return artist(t) + " — " + albums[size_t(t.album)].name;
    }
};

// walk `root` and read every .ogg's tags and length (~8 ms per file on the
// Zero 2W). With `cache` (a JSON file, rewritten when something changed), only
// files that are new or whose mtime / size changed are read.
auto scan_library(const std::string& root, const std::string& cache = "") -> Library;

// a cover ready for upload: the image center-cropped to a square, and the
// screen background (the blurred cover, already composited, see music-hu.md)
struct Cover {
    static constexpr auto art_size = 256;
    static constexpr auto bg_w = 120, bg_h = 68; // a quarter of the canvas, stretched with linear filtering

    bool                 ok = false; // no / unreadable cover.jpg
    std::vector<uint8_t> art;        // RGB art_size^2
    std::vector<uint8_t> bg;         // RGB bg_w x bg_h
};

auto load_cover(const std::string& album_dir) -> Cover;
