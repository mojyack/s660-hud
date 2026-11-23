#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "format.hpp"

// Read side of the .nmap format: mmap()s the file and hands out pointers into
// the mapping. Nothing is copied or parsed; pages are faulted in on demand, so
// only the tiles actually drawn occupy RAM. SDL-free (used by the tools too).

namespace nmap {

struct TileView {
    const TileHeader* hdr    = nullptr;
    const AreaRec*    areas  = nullptr;
    const LineRec*    lines  = nullptr;
    const LabelRec*   labels = nullptr;
    const Pt16*       pts    = nullptr;

    auto empty() const -> bool {
        return hdr == nullptr;
    }
};

class TileReader {
  private:
    const uint8_t* base = nullptr;
    size_t         size = 0;

    template <class T>
    auto at(const uint64_t off) const -> const T* {
        return reinterpret_cast<const T*>(base + off);
    }

    auto valid(const uint64_t off, const uint64_t len) const -> bool {
        return off <= size && len <= size - off;
    }

  public:
    // returns an error message, or empty on success
    auto open(const std::string& path) -> std::string {
        close();
        const auto fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if(fd < 0) {
            return "cannot open " + path;
        }
        struct stat st;
        if(fstat(fd, &st) != 0 || st.st_size < off_t(sizeof(FileHeader))) {
            ::close(fd);
            return "too small: " + path;
        }
        auto* const m = mmap(nullptr, size_t(st.st_size), PROT_READ, MAP_SHARED, fd, 0);
        ::close(fd);
        if(m == MAP_FAILED) {
            return "mmap failed: " + path;
        }
        base = static_cast<const uint8_t*>(m);
        size = size_t(st.st_size);

        const auto& h = header();
        if(h.magic != magic || h.version != version || h.header_size != sizeof(FileHeader)) {
            close();
            return "bad magic/version: " + path;
        }
        if(!valid(h.level_off, uint64_t(h.level_count) * sizeof(LevelHeader)) || !valid(h.string_off, h.string_len)) {
            close();
            return "truncated header: " + path;
        }
        for(auto i = uint32_t(0); i < h.level_count; i += 1) {
            const auto& l = level(i);
            if(!valid(l.index_off, uint64_t(l.cols) * l.rows * sizeof(TileEntry))) {
                close();
                return "truncated tile index: " + path;
            }
        }
        // the string blob is written last and ends with a NUL (catches truncated files)
        if(h.string_len > 0 && base[h.string_off + h.string_len - 1] != 0) {
            close();
            return "corrupt string blob: " + path;
        }
        return {};
    }

    auto close() -> void {
        if(base != nullptr) {
            munmap(const_cast<uint8_t*>(base), size);
            base = nullptr;
            size = 0;
        }
    }

    TileReader() = default;
    TileReader(const TileReader&) = delete;
    auto operator=(const TileReader&) -> TileReader& = delete;
    ~TileReader() {
        close();
    }

    auto is_open() const -> bool {
        return base != nullptr;
    }

    auto file_size() const -> size_t {
        return size;
    }

    auto header() const -> const FileHeader& {
        return *at<FileHeader>(0);
    }

    auto level_count() const -> uint32_t {
        return header().level_count;
    }

    auto level(const uint32_t i) const -> const LevelHeader& {
        return at<LevelHeader>(header().level_off)[i];
    }

    // the level whose [min_mpp, max_mpp) contains the ground m/px
    auto pick_level(const double ground_mpp) const -> uint32_t {
        const auto n = level_count();
        for(auto i = uint32_t(0); i < n; i += 1) {
            if(ground_mpp < level(i).max_mpp) {
                return i;
            }
        }
        return n > 0 ? n - 1 : 0;
    }

    // tile (col,row) of a level; empty view when out of range or empty
    auto tile(const LevelHeader& l, const int64_t col, const int64_t row) const -> TileView {
        if(col < 0 || row < 0 || col >= l.cols || row >= l.rows) {
            return {};
        }
        const auto& e = at<TileEntry>(l.index_off)[row * l.cols + col];
        if(e.off == 0 || !valid(e.off, e.size) || e.size < sizeof(TileHeader)) {
            return {};
        }
        auto v   = TileView();
        v.hdr    = at<TileHeader>(e.off);
        auto off = e.off + sizeof(TileHeader);
        v.areas  = at<AreaRec>(off);
        off += uint64_t(v.hdr->area_count) * sizeof(AreaRec);
        v.lines = at<LineRec>(off);
        off += uint64_t(v.hdr->line_count) * sizeof(LineRec);
        v.labels = at<LabelRec>(off);
        off += uint64_t(v.hdr->label_count) * sizeof(LabelRec);
        v.pts = at<Pt16>(off);
        off += uint64_t(v.hdr->pt_count) * sizeof(Pt16);
        if(off > e.off + e.size) {
            return {}; // inconsistent counts; never trust them past the blob
        }
        return v;
    }

    // NUL-terminated string (empty for no_string)
    auto str(const uint32_t ref) const -> const char* {
        if(ref == no_string || ref >= header().string_len) {
            return "";
        }
        return at<char>(header().string_off + ref);
    }
};

} // namespace nmap
