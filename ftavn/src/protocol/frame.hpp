#pragma once
#include <string>
#include <string_view>
#include <variant>

#include "bytes.hpp"

// FTAvn frame layer (docs/protocol-spec.md §2)
//   [1]ID [1]kind [2]seq [4]totalLen | [3]cmd [1]dseq [4]value [N]payload |
//   [4]checksum
// NACK has no cmd/dseq/value (12 bytes + payload, normally none).
namespace ftavn {
enum class Kind : uint8_t {
    Data = 'D',
    Ack  = 'A',
    Nack = 'N',
    Unk  = 'U',
};

constexpr auto frame_overhead = size_t(20); // header 16 + checksum 4 (D/A/U)
constexpr auto max_frame      = size_t(
    65535); // HU NACKs (and may desync on) anything longer: never send more
constexpr auto max_rx_frame = size_t(1048576);
constexpr auto dseq_single  = uint8_t(255); // unfragmented, or the last fragment
constexpr auto seq_none     = uint16_t(0xffff);

struct Frame {
    uint8_t     id    = 0;
    Kind        kind  = Kind::Data;
    uint16_t    seq   = seq_none; // NACK: the cause
    std::string cmd   = {};       // 3 ASCII chars ("" for NACK)
    uint8_t     dseq  = dseq_single;
    uint32_t    value = 0;
    Bytes       payload;

    // the command, "NACK" for a NACK
    auto name() const -> std::string { return kind == Kind::Nack ? "NACK" : cmd; }
    // ACK: the result value, UNK: the reason
    auto reply_value() const -> int { return payload.empty() ? 0 : payload[0]; }
    // UNK: the command it names
    auto unk_cmd() const -> std::string {
        return payload.size() >= 4 ? std::string(payload.begin() + 1, payload.begin() + 4) : "";
    }
};

auto encode_frame(const Frame& f) -> Bytes;
// the fixed hello: FF 44 FF FF 14 00 00 00 "ZZZ" 00 00000000 63040000
auto hello_frame() -> Bytes;
// ACK with result value v (payload [1]v [3]0), replying to frame `id`
auto ack_frame(uint8_t id, uint8_t v) -> Bytes;
// UNK with a reason and the command it names (payload [1]reason [3]cmd)
auto unk_frame(uint8_t id, uint8_t reason, std::string_view cmd) -> Bytes;

// NACK causes (seq of a NACK frame)
enum class NackCause : uint16_t {
    Checksum = 1,
    Format   = 2,
    Rejected = 3,
    Order    = 4,
};
// NACK with a cause, replying to frame `id` (12 B: no cmd / dseq / value)
auto nack_frame(uint8_t id, NackCause cause) -> Bytes;

struct DecodeError {
    std::string message;
    Bytes       dropped; // the bytes that were thrown away
};

// incremental decoder for the bulk byte stream. As proto/session.py: on a bad
// frame (length out of range, checksum mismatch) the whole buffer is dropped.
struct FrameDecoder {
    struct NeedMore {};
    struct Decoded {
        Frame frame;
        Bytes raw; // the whole frame as received
    };
    using Result = std::variant<NeedMore, Decoded, DecodeError>;

    Bytes buf;

    auto feed(BytesRef data) -> void;
    auto next() -> Result;
};

// one complete frame (exact length), as the log's "hex"
auto decode_frame(BytesRef raw) -> std::variant<Frame, DecodeError>;
} // namespace ftavn
