#include <format>

#include "frame.hpp"

namespace ftavn {
auto encode_frame(const Frame& f) -> Bytes {
    auto out = Bytes();
    out.reserve(f.payload.size() + frame_overhead);
    auto w = Writer{out};
    w.u8(f.id).u8(uint8_t(f.kind)).u16(f.seq).u32(0); // length patched below
    if(f.kind != Kind::Nack) {
        w.fixed(f.cmd, 3).u8(f.dseq).u32(f.value);
    }
    w.bytes(f.payload);
    const auto total = uint32_t(out.size() + 4);
    for(auto i = 0; i < 4; i += 1) {
        out[4 + i] = uint8_t(total >> (8 * i));
    }
    w.u32(sum32(out));
    return out;
}

auto hello_frame() -> Bytes {
    return encode_frame({.id    = 0xff,
                         .kind  = Kind::Data,
                         .seq   = seq_none,
                         .cmd   = "ZZZ",
                         .dseq  = 0,
                         .value = 0});
}

auto ack_frame(const uint8_t id, const uint8_t v) -> Bytes {
    return encode_frame(
        {.id = id, .kind = Kind::Ack, .cmd = "ACK", .payload = {v, 0, 0, 0}});
}

auto unk_frame(const uint8_t id, const uint8_t reason, const std::string_view cmd) -> Bytes {
    auto p = Bytes{reason};
    Writer{p}.fixed(cmd, 3);
    return encode_frame({.id = id, .kind = Kind::Unk, .cmd = "ACK", .payload = std::move(p)});
}

auto nack_frame(const uint8_t id, const NackCause cause) -> Bytes {
    return encode_frame({.id = id, .kind = Kind::Nack, .seq = uint16_t(cause)});
}

namespace {
auto parse(const BytesRef raw) -> Frame {
    auto r = Reader{raw};
    auto f = Frame();
    f.id   = uint8_t(r.u8());
    f.kind = Kind(r.u8());
    f.seq  = uint16_t(r.u16());
    r.skip(4);
    if(f.kind == Kind::Nack) {
        f.payload.assign(raw.begin() + 8, raw.end() - 4);
    } else {
        f.cmd   = r.fixed(3);
        f.dseq  = uint8_t(r.u8());
        f.value = r.u32();
        if(raw.size() >= frame_overhead) {
            f.payload.assign(raw.begin() + 16, raw.end() - 4);
        }
    }
    return f;
}

auto check(const BytesRef raw, const size_t total) -> std::string {
    if(total < 12 || total > max_rx_frame) {
        return std::format("bad totalLen {}", total);
    }
    auto r = Reader{raw.subspan(total - 4, 4)};
    if(sum32(raw.first(total - 4)) != r.u32()) {
        return "checksum mismatch";
    }
    const auto kind = raw[1];
    if(kind != 'N' && total < frame_overhead) {
        return std::format("short frame {} kind {:c}", total, char(kind));
    }
    return {};
}

auto total_len(const BytesRef b) -> size_t {
    return Reader{b.subspan(4, 4)}.u32();
}
} // namespace

auto FrameDecoder::feed(const BytesRef data) -> void {
    buf.insert(buf.end(), data.begin(), data.end());
}

auto FrameDecoder::next() -> Result {
    if(buf.size() < 8) {
        return NeedMore{};
    }
    const auto total = total_len(buf);
    if(total >= 12 && total <= max_rx_frame && buf.size() < total) {
        return NeedMore{};
    }
    if(auto msg = check(buf, total); !msg.empty()) {
        auto e = DecodeError{std::move(msg), std::move(buf)};
        buf.clear();
        return e;
    }
    auto d = Decoded{parse(BytesRef(buf).first(total)),
                     Bytes(buf.begin(), buf.begin() + total)};
    buf.erase(buf.begin(), buf.begin() + total);
    return d;
}

auto decode_frame(const BytesRef raw) -> std::variant<Frame, DecodeError> {
    if(raw.size() < 12 || total_len(raw) != raw.size()) {
        return DecodeError{"length mismatch", Bytes(raw.begin(), raw.end())};
    }
    if(auto msg = check(raw, raw.size()); !msg.empty()) {
        return DecodeError{std::move(msg), Bytes(raw.begin(), raw.end())};
    }
    return parse(raw);
}
} // namespace ftavn
