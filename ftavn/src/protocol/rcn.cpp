#include <algorithm>
#include <cmath>

#include <nlohmann/json.hpp>

#include "rcn.hpp"

namespace ftavn {
namespace {
auto missing(const BytesRef b) -> bool {
    return std::ranges::all_of(b, [](const uint8_t x) { return x == 0xff; });
}

auto le(const BytesRef b) -> uint64_t {
    auto v = uint64_t(0);
    for(auto i = int(b.size()) - 1; i >= 0; i -= 1) {
        v = v << 8 | b[size_t(i)];
    }
    return v;
}

// n bytes little-endian unsigned
auto dec_u(const BytesRef b) -> std::optional<int> {
    return missing(b) ? std::nullopt : std::optional(int(le(b)));
}

// first n-1 bytes LE = magnitude, last byte bit7 = sign
auto dec_s_int(const BytesRef b) -> std::optional<int> {
    if(missing(b)) {
        return std::nullopt;
    }
    const auto m = int(le(b.first(b.size() - 1)));
    return b.back() & 0x80 ? -m : m;
}

// first n-1 bytes LE = mantissa, last byte: bit7 sign, bit6 exponent sign,
// bit0-5 decimal exponent
auto dec_s_dec(const BytesRef b) -> std::optional<double> {
    if(missing(b)) {
        return std::nullopt;
    }
    const auto m    = double(le(b.first(b.size() - 1)));
    const auto last = b.back();
    const auto e    = last & 0x3f;
    // divide for negative exponents so 770705e-3 is the nearest double to 770.705
    const auto v = last & 0x40 ? m / std::pow(10.0, e) : m * std::pow(10.0, e);
    return last & 0x80 ? -v : v;
}

auto dec_ascii(const BytesRef b) -> std::optional<std::string> {
    if(missing(b)) {
        return std::nullopt;
    }
    const auto end = std::ranges::find(b, uint8_t(0));
    return std::string(b.begin(), end);
}

auto put_le(Bytes& out, const size_t off, const size_t n, uint64_t v) -> void {
    for(auto i = size_t(0); i < n; i += 1, v >>= 8) {
        out[off + i] = uint8_t(v);
    }
}

auto enc_u(Bytes& out, const size_t off, const size_t n, const int v) -> void {
    put_le(out, off, n, uint64_t(v));
}

auto enc_s_int(Bytes& out, const size_t off, const size_t n, const int v)
    -> void {
    put_le(out, off, n - 1, uint64_t(std::abs(v)));
    out[off + n - 1] = v < 0 ? 0x80 : 0;
}

// the most precise exponent (down to 10^-12) whose mantissa fits
auto enc_s_dec(Bytes& out, const size_t off, const size_t n, const double v)
    -> void {
    const auto limit = std::pow(2.0, 8.0 * double(n - 1));
    const auto a     = std::abs(v);
    auto       e     = -12;
    while(e < 63 && std::round(a / std::pow(10.0, e)) >= limit) {
        e += 1;
    }
    const auto m = uint64_t(std::round(a / std::pow(10.0, e)));
    put_le(out, off, n - 1, m);
    out[off + n - 1] =
        uint8_t((v < 0 ? 0x80 : 0) | (e < 0 ? 0x40 : 0) | (std::abs(e) & 0x3f));
}

auto enc_ascii(Bytes& out, const size_t off, const size_t n,
               const std::string& v) -> void {
    std::fill_n(out.begin() + off, n, 0);
    std::copy_n(v.begin(), std::min(n, v.size()), out.begin() + off);
}
} // namespace

auto decode_rcn(const BytesRef p) -> std::optional<Rcn> {
    if(p.size() != rcn_size) {
        return std::nullopt;
    }
    auto r = Rcn();
#define FTAVN_RCN_DECODE(m, key, off, size, dec) \
    r.m = dec_##dec(p.subspan(off, size));
    FTAVN_RCN_FIELDS(FTAVN_RCN_DECODE)
#undef FTAVN_RCN_DECODE
    r.reserved.assign(p.begin() + 121, p.end());
    return r;
}

auto encode_rcn(const Rcn& r) -> Bytes {
    auto out = Bytes(rcn_size, 0xff);
#define FTAVN_RCN_ENCODE(m, key, off, size, dec) \
    if(r.m) {                                    \
        enc_##dec(out, off, size, *r.m);         \
    }
    FTAVN_RCN_FIELDS(FTAVN_RCN_ENCODE)
#undef FTAVN_RCN_ENCODE
    std::fill(out.begin() + 121, out.end(), 0);
    std::copy_n(r.reserved.begin(), std::min(r.reserved.size(), size_t(23)),
                out.begin() + 121);
    return out;
}

auto rcn_to_json(const Rcn& r) -> nlohmann::json {
    auto j = nlohmann::json::object();
#define FTAVN_RCN_TO_JSON(m, key, off, size, dec) \
    j[key] = r.m ? nlohmann::json(*r.m) : nlohmann::json(nullptr);
    FTAVN_RCN_FIELDS(FTAVN_RCN_TO_JSON)
#undef FTAVN_RCN_TO_JSON
    j["reserved"] = to_hex(r.reserved);
    return j;
}

auto rcn_from_json(const nlohmann::json& j) -> Rcn {
    auto r = Rcn();
#define FTAVN_RCN_FROM_JSON(m, key, off, size, dec)                    \
    if(const auto it = j.find(key); it != j.end() && !it->is_null()) { \
        r.m = it->get<rcn_impl::dec>();                                \
    }
    FTAVN_RCN_FIELDS(FTAVN_RCN_FROM_JSON)
#undef FTAVN_RCN_FROM_JSON
    if(const auto it = j.find("reserved"); it != j.end() && it->is_string()) {
        r.reserved = from_hex(it->get<std::string>()).value_or(Bytes());
    }
    return r;
}
} // namespace ftavn
