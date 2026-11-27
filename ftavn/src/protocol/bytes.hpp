#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// little-endian byte helpers shared by the frame and message codecs
namespace ftavn {
using Bytes    = std::vector<uint8_t>;
using BytesRef = std::span<const uint8_t>;

inline auto to_hex(const BytesRef b) -> std::string {
    constexpr auto digits = "0123456789abcdef";
    auto           s      = std::string(b.size() * 2, '0');
    for(auto i = size_t(0); i < b.size(); i += 1) {
        s[i * 2]     = digits[b[i] >> 4];
        s[i * 2 + 1] = digits[b[i] & 15];
    }
    return s;
}

// hex digits; spaces are ignored ("CNR 02 6400 05" style)
inline auto from_hex(const std::string_view s) -> std::optional<Bytes> {
    const auto nibble = [](const char c) -> int {
        return c >= '0' && c <= '9'   ? c - '0'
               : c >= 'a' && c <= 'f' ? c - 'a' + 10
               : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                      : -1;
    };
    auto out = Bytes();
    out.reserve(s.size() / 2);
    auto hi = -1;
    for(const auto c : s) {
        if(c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            continue;
        }
        const auto n = nibble(c);
        if(n < 0) {
            return std::nullopt;
        }
        if(hi < 0) {
            hi = n;
        } else {
            out.push_back(uint8_t(hi << 4 | n));
            hi = -1;
        }
    }
    if(hi >= 0) {
        return std::nullopt;
    }
    return out;
}

// u32 sum of all bytes (frame checksum, fragmented data checksum)
inline auto sum32(const BytesRef b) -> uint32_t {
    auto s = uint32_t(0);
    for(const auto x : b) {
        s += x;
    }
    return s;
}

// f(line) for each complete line in buf (without the '\n'); they are removed
// from buf, a partial last line stays (the socket protocol: JSON lines)
template <class F>
auto take_lines(std::string& buf, const F& f) -> void {
    auto pos = size_t(0);
    for(auto nl = buf.find('\n'); nl != std::string::npos; nl = buf.find('\n', pos)) {
        f(std::string_view(buf).substr(pos, nl - pos));
        pos = nl + 1;
    }
    buf.erase(0, pos);
}

struct Writer {
    Bytes& out;

    auto u8(const unsigned v) -> Writer& {
        out.push_back(uint8_t(v));
        return *this;
    }
    auto u16(const unsigned v) -> Writer& {
        return u8(v & 0xff).u8(v >> 8 & 0xff);
    }
    auto u32(const uint32_t v) -> Writer& {
        return u16(v & 0xffff).u16(v >> 16);
    }
    auto zeros(const size_t n) -> Writer& {
        out.insert(out.end(), n, 0);
        return *this;
    }
    auto bytes(const BytesRef b) -> Writer& {
        out.insert(out.end(), b.begin(), b.end());
        return *this;
    }
    // exactly n bytes: truncated or NUL-padded (no conversion)
    auto fixed(const std::string_view s, const size_t n) -> Writer& {
        const auto len = std::min(s.size(), n);
        out.insert(out.end(), s.begin(), s.begin() + len);
        return zeros(n - len);
    }
};

struct Reader {
    BytesRef data;
    size_t   pos = 0;
    bool     ok  = true; // false once a read ran past the end

    auto take(const size_t n) -> BytesRef {
        if(!ok || pos + n > data.size()) {
            ok = false;
            return {};
        }
        const auto r = data.subspan(pos, n);
        pos += n;
        return r;
    }
    auto u8() -> unsigned {
        const auto b = take(1);
        return b.empty() ? 0 : b[0];
    }
    auto s8() -> int { return int8_t(u8()); }
    auto u16() -> unsigned {
        const auto b = take(2);
        return b.empty() ? 0 : unsigned(b[0] | b[1] << 8);
    }
    auto u32() -> uint32_t {
        const auto b = take(4);
        return b.empty() ? 0
                         : uint32_t(b[0]) | uint32_t(b[1]) << 8 |
                               uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24;
    }
    auto skip(const size_t n) -> Reader& {
        take(n);
        return *this;
    }
    auto bytes(const size_t n) -> Bytes {
        const auto b = take(n);
        return Bytes(b.begin(), b.end());
    }
    auto rest() -> Bytes {
        return bytes(data.size() - std::min(pos, data.size()));
    }
    // n bytes, up to the first NUL (no conversion)
    auto fixed(const size_t n) -> std::string {
        const auto b   = take(n);
        auto       len = size_t(0);
        while(len < b.size() && b[len] != 0) {
            len += 1;
        }
        return std::string(b.begin(), b.begin() + len);
    }
};
} // namespace ftavn
