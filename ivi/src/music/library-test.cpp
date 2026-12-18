// checks the library cache: an unchanged file comes from the cache without being
// opened, a changed one is read again (here: fails, it is not a real .ogg)
#include <cassert>
#include <filesystem>
#include <format>
#include <fstream>

#include <nlohmann/json.hpp>
#include <sys/stat.h>
#include <unistd.h>

#include "library.hpp"

auto main() -> int {
    namespace fs   = std::filesystem;
    const auto dir = fs::temp_directory_path() / std::format("s660-library-test-{}", getpid());
    const auto ogg = (dir / "Artist" / "2001 Album" / "01 x.ogg").string();
    const auto db  = (dir / "cache.json").string();
    fs::create_directories(fs::path(ogg).parent_path());
    std::ofstream(ogg) << "not an ogg";

    struct stat st;
    assert(stat(ogg.c_str(), &st) == 0);
    const auto mtime = int64_t(st.st_mtim.tv_sec) * 1'000'000'000 + st.st_mtim.tv_nsec;
    std::ofstream(db) << nlohmann::json::array({{ogg, mtime, int64_t(st.st_size), "Title", "Artist", 12.5, "Album", "AA", 3, 2001, 0.5, 0.25}}).dump();

    auto lib = scan_library(dir.string(), db);
    assert(lib.tracks.size() == 1 && lib.albums.size() == 1);
    const auto& t = lib.tracks[0];
    assert(t.path == ogg && t.title == "Title" && t.artist == "Artist" && t.duration == 12.5 && t.rg_track == 0.5f && t.rg_album == 0.25f);
    assert(lib.albums[0].name == "Album" && lib.albums[0].artist == "AA" && lib.albums[0].year == 2001);

    std::ofstream(ogg, std::ios::app) << "!"; // size changed: read again
    lib = scan_library(dir.string(), db);
    assert(lib.tracks.empty());
    assert(nlohmann::json::parse(std::ifstream(db)).empty()); // and dropped from the cache

    fs::remove_all(dir);
    return 0;
}
