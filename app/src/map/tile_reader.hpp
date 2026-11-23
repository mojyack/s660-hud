#pragma once
#include <cstdio>
#include <cstring>
#include <string>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "format.hpp"
#include "projection.hpp"

// Read side of the .nmap format. mmap()s the file and hands out pointers into
// the mapping; nothing is copied or parsed. SDL-free so the conversion tool and
// tests can use it too.

namespace nmap {

class TileReader {
  private:
    const uint8_t* base = nullptr;
    size_t         size = 0;
    int            fd   = -1;

    template <class T>
    auto at(const uint32_t byte_off) const -> const T* {
        return reinterpret_cast<const T*>(base + byte_off);
    }

  public:
    auto open(const std::string& path) -> bool {
        close();
        fd = ::open(path.c_str(), O_RDONLY);
        if(fd < 0) {
            return false;
        }
        struct stat st;
        if(fstat(fd, &st) != 0 || st.st_size < int64_t(sizeof(FileHeader))) {
            close();
            return false;
        }
        size       = size_t(st.st_size);
        auto* const m = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if(m == MAP_FAILED) {
            close();
            return false;
        }
        base = static_cast<const uint8_t*>(m);
        if(header().magic != kMagic || header().version != kVersion) {
            close();
            return false;
        }
        madvise(const_cast<void*>(reinterpret_cast<const void*>(base)), size, MADV_WILLNEED);
        return true;
    }

    auto close() -> void {
        if(base != nullptr) {
            munmap(const_cast<uint8_t*>(base), size);
            base = nullptr;
        }
        if(fd >= 0) {
            ::close(fd);
            fd = -1;
        }
    }

    ~TileReader() {
        close();
    }

    auto is_open() const -> bool {
        return base != nullptr;
    }

    auto header() const -> const FileHeader& {
        return *at<FileHeader>(0);
    }

    auto origin() const -> mapns::MercPt {
        return mapns::MercPt{header().origin_x, header().origin_y};
    }

    auto zoom_count() const -> uint32_t {
        return header().zoom_count;
    }

    auto zoom(const uint32_t i) const -> const ZoomHeader& {
        return at<ZoomHeader>(header().zoom_off)[i];
    }

    // pick the level whose [min_mpp, max_mpp) contains the ground m/px
    auto pick_zoom(const double ground_mpp) const -> uint32_t {
        const auto n = zoom_count();
        for(auto i = uint32_t(0); i < n; i += 1) {
            const auto& z = zoom(i);
            if(ground_mpp >= z.min_mpp && ground_mpp < z.max_mpp) {
                return i;
            }
        }
        return n > 0 ? n - 1 : 0;
    }

    // typed pool accessors for a zoom level
    auto points(const ZoomHeader& z) const -> const Point32* {
        return at<Point32>(z.pt_off);
    }
    auto tris(const ZoomHeader& z) const -> const Point32* {
        return at<Point32>(z.tri_off);
    }
    auto roads(const ZoomHeader& z) const -> const Road* {
        return at<Road>(z.road_off);
    }
    auto areas(const ZoomHeader& z) const -> const Area* {
        return at<Area>(z.area_off);
    }
    auto lines(const ZoomHeader& z) const -> const Line* {
        return at<Line>(z.line_off);
    }
    auto labels(const ZoomHeader& z) const -> const Label* {
        return at<Label>(z.label_off);
    }

    // resolve a name reference to a C string (empty if none)
    auto str(const uint32_t name_ref) const -> const char* {
        if(name_ref == 0xffffffffu) {
            return "";
        }
        return reinterpret_cast<const char*>(base + header().string_off + name_ref);
    }

    // convert a stored coordinate to mercator meters
    auto merc_x(const int32_t v) const -> double {
        return header().origin_x + v * kCoordUnit;
    }
    auto merc_y(const int32_t v) const -> double {
        return header().origin_y + v * kCoordUnit;
    }
};

} // namespace nmap
