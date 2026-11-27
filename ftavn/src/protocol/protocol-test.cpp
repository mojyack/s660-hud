// frame / message / RCN codecs against real frames (var/captures, 2026-11-22)
// and the spec examples
#include <cassert>
#include <cmath>
#include <print>
#include <string_view>

#include "frame.hpp"
#include "messages.hpp"
#include "rcn.hpp"

using namespace ftavn;

namespace {
auto hex(const std::string_view s) -> Bytes { return *from_hex(s); }

auto frame_of(const std::string_view s) -> Frame {
    auto r = decode_frame(hex(s));
    assert(std::holds_alternative<Frame>(r));
    return std::get<Frame>(std::move(r));
}

auto eq(const std::optional<double> v, const double want) -> bool {
    return v && std::abs(*v - want) < 1e-6;
}

// encode M with id, as a phone request (kind D, seq FFFF, dseq 255)
template <class M>
auto request(const M& m, const uint8_t id) -> std::string {
    return to_hex(
        encode_frame({.id = id, .cmd = M::cmd, .payload = encode_message(m)}));
}

auto test_frames() -> void {
    // spec §2.3
    assert(to_hex(hello_frame()) == "ff44ffff140000005a5a5a00000000006304"
                                    "0000");
    // HU's UNK(201, "ZZZ"): kind U, cmd "ACK"
    const auto u = frame_of("ff55ffff1800000041434bff00000000c95a5a5a0f070000");
    assert(u.kind == Kind::Unk && u.cmd == "ACK" && u.payload == hex("c95a5a5a"));
    // auto-ACK as session.py sends it
    assert(to_hex(ack_frame(2, 0)) ==
           "0241ffff1800000041434bff000000000000000027040000");
    // NACK(2) from the HU
    const auto n = frame_of("344e02000c00000090000000");
    assert(n.kind == Kind::Nack && n.seq == 2 && n.id == 0x34 && n.cmd.empty() &&
           n.payload.empty());
    assert(to_hex(encode_frame(n)) == "344e02000c00000090000000");
    assert(to_hex(nack_frame(0x34, NackCause::Format)) == "344e02000c00000090000000");
    // NACK(3) as ftavnd refuses CTR without a clock
    const auto r3 = frame_of(to_hex(nack_frame(0x12, NackCause::Rejected)));
    assert(r3.kind == Kind::Nack && r3.seq == 3 && r3.id == 0x12);
    // checksum mismatch
    auto bad = hex("0644ffff18000000564e4eff000000000000080059040000");
    bad[16] ^= 1;
    assert(std::holds_alternative<DecodeError>(decode_frame(bad)));

    // streaming: two frames split at odd places, then garbage
    auto dec  = FrameDecoder();
    auto both = hex("0644ffff18000000564e4eff000000000000080059040000"
                    "bd44ffff14000000435452ff00000000fb040000");
    dec.feed(BytesRef(both).first(5));
    assert(std::holds_alternative<FrameDecoder::NeedMore>(dec.next()));
    dec.feed(BytesRef(both).subspan(5, 30));
    auto r1 = dec.next();
    assert(std::get<FrameDecoder::Decoded>(r1).frame.cmd == "VNN");
    assert(std::holds_alternative<FrameDecoder::NeedMore>(dec.next()));
    dec.feed(BytesRef(both).subspan(35));
    assert(std::get<FrameDecoder::Decoded>(dec.next()).frame.cmd == "CTR");
    dec.feed(hex("0000ffff05000000"));
    assert(std::holds_alternative<DecodeError>(dec.next()) && dec.buf.empty());
}

auto test_tx_messages() -> void {
    // what proto/drive_logger.sh / hu_start.sh sent (byte for byte)
    assert(request(Pdi(), 2) ==
           "0244ffffa4000000504449ff00000000416472640e0000006a702e636f2e686f6e646"
           "12e733636300000000000000000000000000000000000000000000000000000000000"
           "000000000000000000000000000000000000000000000000000000000000000000000"
           "000000000000000000000000000000000000000000000000000000000000000000000"
           "00000000000000000000000000000501040005010400b00b0000");
    assert(request(Psn(), 0x02) ==
           "0244ffff9c00000050534eff000000006a702e636f2e686f6e64612e7336363000000"
           "000000000000000000000000000000000000000000000000000000000000000000000"
           "000000000000000000000000000000000000000000000000000000000000000000000"
           "000000000000000000000000000000000000000000000000000000000000000000000"
           "0000000000000005010405010400330a0000");
    assert(request(Cnr{.mode = 2, .interval = 1000, .type = 5}, 4) ==
           "0444ffff18000000434e52ff0000000002e8030532050000");
    assert(
        request(Csr{.mode = 0, .multiplier = 0, .interval = 0, .mask = 0}, 10) ==
        "0a44ffff1c000000435352ff0000000000000000000000004f040000");
    assert(request(Ctn{.time = "20261122225608"}, 4) ==
           "0444ffff2400000043544eff000000003230323631313232323235363038000015070"
           "000");

    // JSON -> payload through the registry (as the socket does)
    const auto* const cnr = find_message("CNR");
    assert(cnr != nullptr && cnr->dir == Dir::Tx && cnr->size == 4);
    assert(to_hex(*cnr->from_json(
               {{"mode", 2}, {"interval", 100}, {"type", 1}})) == "02640001");
    assert(to_hex(*cnr->from_json(nlohmann::json::object())) ==
           "02640005"); // defaults: RCN every 100 ms
    assert(!find_message("CSR")->from_json({{"mode", "x"}}));
    assert(find_message("XYZ") == nullptr);

    // every registered type round-trips its defaults
    for(const auto& t : message_types()) {
        const auto p = t.from_json(nlohmann::json::object());
        assert(p);
        assert(t.size < 0 || p->size() == size_t(t.size));
        assert(t.to_json(*p));
    }
}

auto test_rx_messages() -> void {
    const auto cdi = decode_message<Cdi>(
        frame_of("bb44ffff48000000434449ff00000000333931303054444a4a3131304d31303"
                 "13031303054444a4100000000000000000000000000000000050100011001e0"
                 "01000000008b0b0000")
            .payload);
    assert(cdi && cdi->part_no == "39100TDJJ110M1010100" &&
           cdi->e_code == "TDJA");
    assert((cdi->mw_version == Version{5, 1, 0}) && cdi->comm == 1 &&
           cdi->height == 272 && cdi->width == 480);

    const auto csi = decode_message<Csi>(
        frame_of("0744ffff48000000435349ff000000000000000000000000000000000000000"
                 "0000000000000000000000000000000000000000000000000000000000000ff"
                 "01000000006f050000")
            .payload);
    assert(csi && csi->drive_restriction == 0 && csi->ill == 0 &&
           csi->dimmer == 0xff && csi->image_state == 1);

    const auto vnn = decode_message<Vnn>(
        frame_of("0644ffff18000000564e4eff000000000000080059040000").payload);
    assert(vnn && vnn->speed == 0 && vnn->engine_speed == 800);

    const auto odn = decode_message<Odn>(
        frame_of(
            "8544ffff200000004f444eff000000003030303939353839000000006f060000")
            .payload);
    assert(odn && odn->odometer == "00099589");

    const auto csn = decode_message<Csn>(
        frame_of("0244ffff1800000043534eff000000000100000040040000").payload);
    assert(csn && csn->state == 1);
    assert(decode_message<Imr>(
        frame_of("bc44ffff14000000494d52ff00000000f9040000").payload));
    assert(!decode_message<Csn>(Bytes{1, 0, 0})); // wrong size

    // registry: RX payload -> JSON
    const auto j = find_message("VNN")->to_json(hex("00000800"));
    assert(j && (*j)["engine_speed"] == 800);
}

auto test_rcn() -> void {
    // 2026-11-22, 31 km/h in 3rd (also sidecar/src/vehicle/rcn-test.cpp)
    const auto p =
        hex("3030303030303030303239393639391800030000fc1d413e0830005700b81200421e"
            "1e1e1e60c21f00ef432ae78491caf801004191c20b43"
            "9142cd0d415100418d412e0c42000000000000000000000000000000000000000000"
            "00000a0080570041ca0187020041610700419c0041cf"
            "004102000000000b030000000000000000000000000000000000000000000000");
    auto r = *decode_rcn(p);
    assert(r.time_stamp == "000000000299699");
    assert(r.accel_pedal_position == 24 && r.engine_speed == 2110 &&
           r.speed == 31);
    assert(r.engine_intake_temperature == 48 && r.engine_water_temperature == 87);
    assert(eq(r.boost_pressure, 767.6) && eq(r.atmospheric_pressure, 770.705) &&
           eq(r.brake_pressure, 47.92));
    assert(eq(r.horizontal_gravity, 0.239) && eq(r.engine_shaft_torque, 50.4) &&
           eq(r.b_voltage, 14.1));
    assert(eq(r.speed_meter, 31.18) && eq(r.moment_fuel_consumption, 8.7));
    assert(r.binary_information == 0 && !r.select() && r.fuel_remaining == 11 &&
           r.calc_condition == 3);
    assert(eq(r.boost_kpa(), (767.6 - 770.705) * 0.133322));
    // the JSON keys of proto/rcn.py; 770705e-3 prints as 770.705
    const auto j = rcn_to_json(r);
    assert(j["engine_speed"] == 2110 && j["fuelRemaining"] == 11 &&
           j.dump().find("770.705,") != std::string::npos);
    // encode -> decode keeps every value
    const auto again = *decode_rcn(encode_rcn(r));
    for(const auto& [k, v] : rcn_to_json(again).items()) {
        assert(v.is_number_float()
                   ? std::abs(v.get<double>() - j[k].get<double>()) < 1e-9
                   : v == j[k]);
    }
    // a field of all 0xFF is "not provided"
    auto q = p;
    std::fill_n(q.begin() + 23, 2, 0xff);
    assert(!decode_rcn(q)->engine_speed &&
           rcn_to_json(*decode_rcn(q))["engine_speed"].is_null());
    assert(!decode_rcn(BytesRef(p).first(100)));
}

auto test_fragments() -> void {
    auto img = Img{.data = Bytes(100000)};
    for(auto i = size_t(0); i < img.data.size(); i += 1) {
        img.data[i] = uint8_t(i * 7);
    }
    const auto logical = encode_message(img);
    assert(logical.size() == 28 + 100000 + 4);
    const auto frags = fragment(logical, Img::header_size, max_frame);
    assert(frags.size() == 2 && frags[0].dseq == 0 && frags[1].dseq == 255);
    for(const auto& f : frags) {
        assert(f.payload.size() + frame_overhead <= max_frame);
        assert(
            std::equal(f.payload.begin(), f.payload.begin() + 28, logical.begin()));
    }
    auto ra = Reassembler{.header_size = Img::header_size};
    assert(ra.push(frags[0].payload, 0).value() == std::nullopt);
    const auto whole = ra.push(frags[1].payload, 255).value();
    assert(whole && *whole == logical);
    const auto back = decode_message<Img>(*whole);
    assert(back && back->data == img.data && back->w == 480 && back->h == 272);
    // corrupted data fails the checksum
    auto bad = logical;
    bad[40] ^= 1;
    assert(!decode_message<Img>(bad));
    // the checksum does not fit in the last data fragment: one extra
    // (session.py's rule)
    const auto room  = max_frame - 20 - 28;
    const auto exact = encode_message(Img{.data = Bytes(room)});
    const auto f2    = fragment(exact, Img::header_size, max_frame);
    assert(f2.size() == 2 && f2[1].payload.size() == 28 + 4);
    // small single frame
    const auto f1 = fragment(encode_message(Img{.data = Bytes(10)}),
                             Img::header_size, max_frame);
    assert(f1.size() == 1 && f1[0].dseq == 255 &&
           f1[0].payload.size() == 28 + 10 + 4);
    // out of order
    auto rb = Reassembler{.header_size = Img::header_size};
    assert(!rb.push(frags[1].payload, 3));
    // many small fragments (as the 1024 B test of spec §5); too many cannot be
    // numbered
    assert(fragment(logical, Img::header_size, 400).empty());
    const auto many = fragment(logical, Img::header_size, 1024);
    auto       rc   = Reassembler{.header_size = Img::header_size};
    auto       out  = std::optional<Bytes>();
    for(const auto& f : many) {
        out = rc.push(f.payload, f.dseq).value();
    }
    assert(out && *out == logical && many.size() == 103);
    // SND / SLR headers
    assert(to_hex(Snd{.id = 3, .data = {1, 2}}.header()) == "0300000002000000");
    assert(to_hex(Slr{.data = {1, 2, 3}}.header()) == "03000000");
}

auto test_text() -> void {
    // Shift-JIS text fields
    const auto lmn =
        encode_message(Lmn{.count = 2, .format = 1, .title = "目的地"});
    assert(lmn.size() == 44 &&
           to_hex(BytesRef(lmn).subspan(4, 6)) == "96da9349926e");
    assert(decode_message<Lmn>(lmn)->title == "目的地");
    const auto ltn =
        Ltn{.seq = 1, .restricted = {0, 9, 399}, .texts = {"一", "二"}};
    const auto p = encode_message(ltn);
    assert(p.size() == 1 + 50 + 1 + 72 && p[1] == 0x01 && p[2] == 0x02 &&
           p[50] == 0x80);
    const auto back = decode_message<Ltn>(p);
    assert(back && back->restricted == ltn.restricted &&
           back->texts == ltn.texts);
    const auto pdi = decode_message<Pdi>(encode_message(Pdi{.app_id = "テスト"}));
    assert(pdi && pdi->app_id == "テスト");
}
} // namespace

auto main() -> int {
    test_frames();
    test_tx_messages();
    test_rx_messages();
    test_rcn();
    test_fragments();
    test_text();
    std::println("protocol-test: ok");
    return 0;
}
