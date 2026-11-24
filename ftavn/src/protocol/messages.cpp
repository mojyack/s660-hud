#include <format>

#include "frame.hpp"
#include "messages.hpp"
#include "sjis.hpp"

namespace ftavn {
namespace {
auto put_version(Writer& w, const Version& v) -> void {
    w.u8(v[0]).u8(v[1]).u8(v[2]);
}

auto get_version(Reader& r) -> Version {
    auto v = Version();
    for(auto& x : v) {
        x = int(r.u8());
    }
    return v;
}

auto put_sjis(Writer& w, const std::string& utf8, const size_t n) -> void {
    w.fixed(utf8_to_sjis(utf8), n);
}

auto get_sjis(Reader& r, const size_t n) -> std::string {
    return sjis_to_utf8(r.fixed(n));
}

auto hex_field(const nlohmann::json& j, const char* const key) -> Bytes {
    const auto it = j.find(key);
    if(it == j.end()) {
        return {};
    }
    auto b = from_hex(it->get<std::string>());
    if(!b) {
        throw std::runtime_error(std::format("{}: not hex", key));
    }
    return std::move(*b);
}

// fragmented: header + data + u32 checksum of the data
auto write_fragmented(Writer& w, const Bytes& header, const Bytes& data)
    -> void {
    w.bytes(header).bytes(data).u32(sum32(data));
}

// the data part of a logical payload, after the header; checks the size and the
// checksum
auto read_fragmented(Reader& r, const size_t header_rest,
                     const size_t data_size) -> Bytes {
    (void)header_rest;
    auto data = r.bytes(data_size);
    if(r.ok && r.u32() != sum32(data)) {
        r.ok = false;
    }
    return data;
}
} // namespace

auto Cdi::write(Writer& w) const -> void {
    w.fixed(part_no, 20).fixed(e_code, 20);
    put_version(w, mw_version);
    w.u8(comm).u16(height).u16(width).u16(hw).zeros(2);
}

auto Cdi::read(Reader& r) -> void {
    part_no    = r.fixed(20);
    e_code     = r.fixed(20);
    mw_version = get_version(r);
    comm       = int(r.u8());
    height     = int(r.u16());
    width      = int(r.u16());
    hw         = int(r.u16());
    r.skip(2);
}

auto Pdi::write(Writer& w) const -> void {
    w.fixed(platform, 4);
    put_version(w, os_version);
    w.zeros(1);
    put_sjis(w, app_id, 128);
    put_version(w, app_version);
    w.zeros(1);
    put_version(w, mw_version);
    w.zeros(1);
}

auto Pdi::read(Reader& r) -> void {
    platform   = r.fixed(4);
    os_version = get_version(r);
    r.skip(1);
    app_id      = get_sjis(r, 128);
    app_version = get_version(r);
    r.skip(1);
    mw_version = get_version(r);
    r.skip(1);
}

auto Psn::write(Writer& w) const -> void {
    put_sjis(w, app_id, 128);
    w.u8(state);
    put_version(w, app_version);
    put_version(w, mw_version);
    w.u8(comm);
}

auto Psn::read(Reader& r) -> void {
    app_id      = get_sjis(r, 128);
    state       = int(r.u8());
    app_version = get_version(r);
    mw_version  = get_version(r);
    comm        = int(r.u8());
}

auto Img::header() const -> Bytes {
    auto out = Bytes();
    auto wr  = Writer{out};
    put_sjis(wr, screen_id, 16);
    wr.u32(uint32_t(data.size())).u16(x).u16(y).u16(w).u16(h);
    return out;
}

auto Img::write(Writer& wr) const -> void {
    write_fragmented(wr, header(), data);
}

auto Img::read(Reader& r) -> void {
    screen_id       = get_sjis(r, 16);
    const auto size = r.u32();
    x               = int(r.u16());
    y               = int(r.u16());
    w               = int(r.u16());
    h               = int(r.u16());
    data            = read_fragmented(r, 0, size);
}

auto Pnt::write(Writer& w) const -> void {
    put_sjis(w, screen_id, 16);
    w.u8(press).zeros(3).u16(x).u16(y);
}

auto Pnt::read(Reader& r) -> void {
    screen_id = get_sjis(r, 16);
    press     = int(r.u8());
    r.skip(3);
    x = int(r.u16());
    y = int(r.u16());
}

auto Hw1::write(Writer& w) const -> void {
    w.u8(kind[0]).u8(kind[1]).zeros(2);
    for(const auto p : params) {
        w.u8(p);
    }
}

auto Hw1::read(Reader& r) -> void {
    kind[0] = int(r.u8());
    kind[1] = int(r.u8());
    r.skip(2);
    for(auto& p : params) {
        p = int(r.u8());
    }
}

auto RcnMsg::read(Reader& r) -> void {
    const auto b = r.take(rcn_size);
    if(r.ok) {
        rcn = *decode_rcn(b);
    }
}

auto Csi::write(Writer& w) const -> void {
    w.u32(mask).u8(drive_restriction).u8(caution_sound).zeros(38);
    w.u8(reverse).u8(ill).u8(dimmer).u8(image_state).zeros(4);
}

auto Csi::read(Reader& r) -> void {
    mask              = r.u32();
    drive_restriction = int(r.u8());
    caution_sound     = int(r.u8());
    r.skip(38);
    reverse     = int(r.u8());
    ill         = int(r.u8());
    dimmer      = int(r.u8());
    image_state = int(r.u8());
    r.skip(4);
}

auto Snd::header() const -> Bytes {
    auto out = Bytes();
    Writer{out}.u8(id).zeros(3).u32(uint32_t(data.size()));
    return out;
}

auto Snd::write(Writer& w) const -> void {
    write_fragmented(w, header(), data);
}

auto Snd::read(Reader& r) -> void {
    id = int(r.u8());
    r.skip(3);
    const auto size = r.u32();
    data            = read_fragmented(r, 0, size);
}

auto Slr::header() const -> Bytes {
    auto out = Bytes();
    Writer{out}.u32(uint32_t(data.size()));
    return out;
}

auto Slr::write(Writer& w) const -> void {
    write_fragmented(w, header(), data);
}

auto Slr::read(Reader& r) -> void {
    const auto size = r.u32();
    data            = read_fragmented(r, 0, size);
}

auto Lmn::write(Writer& w) const -> void {
    w.u16(count).u16(format);
    put_sjis(w, title, 36);
    w.zeros(4);
}

auto Lmn::read(Reader& r) -> void {
    count  = int(r.u16());
    format = int(r.u16());
    title  = get_sjis(r, 36);
    r.skip(4);
}

auto Ltn::write(Writer& w) const -> void {
    w.u8(seq);
    auto bits = std::array<uint8_t, max_items / 8>();
    for(const auto i : restricted) {
        if(i >= 0 && i < max_items) {
            bits[size_t(i / 8)] |= uint8_t(1 << (i % 8)); // LSB = index 0 (APK a0)
        }
    }
    w.bytes(bits).zeros(1);
    for(const auto& t : texts) {
        put_sjis(w, t, 36);
    }
}

auto Ltn::read(Reader& r) -> void {
    seq             = int(r.u8());
    const auto bits = r.take(max_items / 8);
    for(auto i = 0; r.ok && i < max_items; i += 1) {
        if(bits[size_t(i / 8)] >> (i % 8) & 1) {
            restricted.push_back(i);
        }
    }
    r.skip(1);
    while(r.ok && r.data.size() - r.pos >= 36) {
        texts.push_back(get_sjis(r, 36));
    }
    if(r.ok && r.pos != r.data.size()) {
        r.ok = false;
    }
}

auto to_json(nlohmann::json& j, const Img& m) -> void {
    j = {{"screen_id", m.screen_id},
         {"x", m.x},
         {"y", m.y},
         {"w", m.w},
         {"h", m.h},
         {"size", m.data.size()}};
}

auto from_json(const nlohmann::json& j, Img& m) -> void {
    m.screen_id = j.value("screen_id", "");
    m.x         = j.value("x", 0);
    m.y         = j.value("y", 0);
    m.w         = j.value("w", 480);
    m.h         = j.value("h", 272);
    m.data      = j.contains("jpeg") ? hex_field(j, "jpeg") : hex_field(j, "data");
}

auto to_json(nlohmann::json& j, const Snd& m) -> void {
    j = {{"id", m.id}, {"data", to_hex(m.data)}};
}

auto from_json(const nlohmann::json& j, Snd& m) -> void {
    m.id   = j.value("id", 0);
    m.data = hex_field(j, "data");
}

auto to_json(nlohmann::json& j, const Slr& m) -> void {
    j = {{"data", to_hex(m.data)}};
}

auto from_json(const nlohmann::json& j, Slr& m) -> void {
    m.data = hex_field(j, "data");
}

auto to_json(nlohmann::json& j, const RcnMsg& m) -> void {
    j = rcn_to_json(m.rcn);
}

auto from_json(const nlohmann::json& j, RcnMsg& m) -> void {
    m.rcn = rcn_from_json(j);
}

auto fragment(const BytesRef logical, const size_t header_size,
              const size_t max_frame_len) -> std::vector<Fragment> {
    // logical = header + data + checksum(4)
    const auto header = logical.first(header_size);
    const auto data =
        logical.subspan(header_size, logical.size() - header_size - 4);
    const auto tail = logical.last(4);
    const auto room =
        max_frame_len - 20 - header_size; // 20 = frame header + checksum
    auto chunks = std::vector<BytesRef>();
    for(auto pos = size_t(0); pos < data.size(); pos += room) {
        chunks.push_back(data.subspan(pos, std::min(room, data.size() - pos)));
    }
    if(chunks.empty() || chunks.back().size() + 4 > room) {
        chunks.push_back({}); // the checksum does not fit: an extra last fragment
    }
    auto out = std::vector<Fragment>();
    if(chunks.size() > 256) {
        return out; // dseq 0..254 and 255 (last): no more fragments can be numbered
    }
    for(auto i = size_t(0); i < chunks.size(); i += 1) {
        const auto last = i + 1 == chunks.size();
        auto       p    = Bytes(header.begin(), header.end());
        p.insert(p.end(), chunks[i].begin(), chunks[i].end());
        if(last) {
            p.insert(p.end(), tail.begin(), tail.end());
        }
        out.push_back({std::move(p), last ? dseq_single : uint8_t(i)});
    }
    return out;
}

auto Reassembler::push(const BytesRef payload, const uint8_t dseq)
    -> std::expected<std::optional<Bytes>, std::string> {
    if(payload.size() < header_size) {
        return std::unexpected("fragment shorter than its header");
    }
    if(dseq == 0) {
        data.clear();
        next_dseq = 0;
    }
    if(dseq != dseq_single && dseq != next_dseq) {
        auto e = std::format("fragment {} out of order (expected {})", int(dseq),
                             next_dseq);
        data.clear();
        next_dseq = 0;
        return std::unexpected(std::move(e));
    }
    header.assign(payload.begin(), payload.begin() + header_size);
    data.insert(data.end(), payload.begin() + header_size, payload.end());
    if(dseq != dseq_single) {
        next_dseq += 1;
        return std::nullopt;
    }
    auto whole = header;
    whole.insert(whole.end(), data.begin(), data.end());
    data.clear();
    next_dseq = 0;
    return whole;
}

namespace {
template <class M>
auto header_size_of() -> size_t {
    if constexpr(requires { M::header_size; }) {
        return M::header_size;
    } else {
        return 0;
    }
}

template <class M>
auto type_of() -> MessageType {
    return MessageType{
        .cmd         = M::cmd,
        .name        = M::name,
        .dir         = M::dir,
        .size        = M::size,
        .header_size = header_size_of<M>(),
        .to_json     = [](const BytesRef payload) -> std::optional<nlohmann::json> {
            const auto m = decode_message<M>(payload);
            if(!m) {
                return std::nullopt;
            }
            return nlohmann::json(*m);
        },
        .from_json = [](const nlohmann::json& fields)
            -> std::expected<Bytes, std::string> {
            try {
                return encode_message(fields.get<M>());
            } catch(const std::exception& e) {
                return std::unexpected(std::string(e.what()));
            }
        },
    };
}

const auto types = std::array{
    type_of<Cdr>(),
    type_of<Cdi>(),
    type_of<Pdi>(),
    type_of<Psn>(),
    type_of<Csn>(),
    type_of<Adr>(),
    type_of<Con>(),
    type_of<Akr>(),
    type_of<Ctr>(),
    type_of<Ctn>(),
    type_of<Imr>(),
    type_of<Img>(),
    type_of<Gtn>(),
    type_of<Pnt>(),
    type_of<Hw1>(),
    type_of<Cnr>(),
    type_of<Vnn>(),
    type_of<Vsn>(),
    type_of<Odn>(),
    type_of<RcnMsg>(),
    type_of<Csr>(),
    type_of<Csi>(),
    type_of<Odr>(),
    type_of<Snd>(),
    type_of<Sck>(),
    type_of<Ply>(),
    type_of<Ser>(),
    type_of<Bep>(),
    type_of<Ssr>(),
    type_of<Ssn>(),
    type_of<Sen>(),
    type_of<Asr>(),
    type_of<Slr>(),
    type_of<Lmn>(),
    type_of<Ltn>(),
    type_of<Len>(),
    type_of<Lnn>(),
};
} // namespace

auto message_types() -> std::span<const MessageType> { return types; }

auto find_message(const std::string_view cmd) -> const MessageType* {
    for(const auto& t : types) {
        if(t.cmd == cmd) {
            return &t;
        }
    }
    return nullptr;
}
} // namespace ftavn
