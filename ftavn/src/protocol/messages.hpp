#pragma once
#include <array>
#include <expected>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "bytes.hpp"
#include "rcn.hpp"

// Typed FTAvn messages: every command of docs/protocol-spec.md §3 and §8.
// Each struct has the payload layout (`write` / `read`) and JSON fields
// (the names used on the daemon's socket). Text fields are UTF-8 here and
// Shift-JIS on the wire where the APK uses Shift-JIS.
//
// Fragmented messages (IMG, SND, SLR, spec §2.5) are held whole: the "logical
// payload" is header + data + u32 checksum of the data, i.e. what a single
// unfragmented frame would carry. `fragment` splits it into frame payloads.
namespace ftavn {
enum class Dir {
    Tx, // phone -> HU
    Rx, // HU -> phone
};

using Version = std::array<int, 3>;

// ---- session (spec §4) ----
struct Cdr { // 車載機情報要求
    static constexpr auto cmd = "CDR", name = "車載機情報要求";
    static constexpr auto dir  = Dir::Tx;
    static constexpr auto size = 0;
    auto                  write(Writer&) const -> void {}
    auto                  read(Reader&) -> void {}
};

struct Cdi { // 車載機情報応答
    static constexpr auto cmd = "CDI", name = "車載機情報応答";
    static constexpr auto dir  = Dir::Rx;
    static constexpr auto size = 52;
    std::string           part_no; // "39100TDJJ110M1010100"
    std::string           e_code;  // "TDJA"
    Version               mw_version = {};
    int                   comm       = 0; // 通信方式 (1 after entering smartphone mode)
    int                   height     = 0; // 272
    int                   width      = 0; // 480
    int                   hw         = 0; // HW有無
    auto                  write(Writer& w) const -> void;
    auto                  read(Reader& r) -> void;
};

struct Pdi { // 携帯電話情報通知
    static constexpr auto cmd = "PDI", name = "携帯電話情報通知";
    static constexpr auto dir         = Dir::Tx;
    static constexpr auto size        = 144;
    std::string           platform    = "Adrd";
    Version               os_version  = {14, 0, 0};
    std::string           app_id      = "jp.co.honda.s660"; // any string is accepted
    Version               app_version = {5, 1, 4};
    Version               mw_version  = {5, 1, 4};
    auto                  write(Writer& w) const -> void;
    auto                  read(Reader& r) -> void;
};

struct Psn { // 携帯アプリ状態変更通知
    static constexpr auto cmd = "PSN", name = "携帯アプリ状態変更通知";
    static constexpr auto dir         = Dir::Tx;
    static constexpr auto size        = 136;
    std::string           app_id      = "jp.co.honda.s660";
    int                   state       = 0; // 0 = start, 2 = resume (show), 1/3 = stop/suspend
    Version               app_version = {5, 1, 4};
    Version               mw_version  = {5, 1, 4};
    int                   comm        = 0;
    auto                  write(Writer& w) const -> void;
    auto                  read(Reader& r) -> void;
};

struct Csn { // AVNアプリ状態変更通知 (ACK it with 1 = phone app running)
    static constexpr auto cmd = "CSN", name = "AVNアプリ状態変更通知";
    static constexpr auto dir   = Dir::Rx;
    static constexpr auto size  = 4;
    int                   state = 0;
    auto                  write(Writer& w) const -> void { w.u8(state).zeros(3); }
    auto                  read(Reader& r) -> void { state = int(r.u8()), r.skip(3); }
};

struct Adr { // 音量調整用発話データ要求
    static constexpr auto cmd = "ADR", name = "音量調整用発話データ要求";
    static constexpr auto dir  = Dir::Rx;
    static constexpr auto size = 0;
    auto                  write(Writer&) const -> void {}
    auto                  read(Reader&) -> void {}
};

struct Con { // 接続確認
    static constexpr auto cmd = "CON", name = "接続確認";
    static constexpr auto dir  = Dir::Tx;
    static constexpr auto size = 0;
    auto                  write(Writer&) const -> void {}
    auto                  read(Reader&) -> void {}
};

struct Akr { // ACK応答要求
    static constexpr auto cmd = "AKR", name = "ACK応答要求";
    static constexpr auto dir  = Dir::Rx;
    static constexpr auto size = 0;
    auto                  write(Writer&) const -> void {}
    auto                  read(Reader&) -> void {}
};

struct Ctr { // 時刻情報要求
    static constexpr auto cmd = "CTR", name = "時刻情報要求";
    static constexpr auto dir  = Dir::Rx;
    static constexpr auto size = 0;
    auto                  write(Writer&) const -> void {}
    auto                  read(Reader&) -> void {}
};

struct Ctn { // 時刻情報通知
    static constexpr auto cmd = "CTN", name = "時刻情報通知";
    static constexpr auto dir  = Dir::Tx;
    static constexpr auto size = 16;
    std::string           time; // "YYYYMMDDhhmmss", local time (JST)
    auto                  write(Writer& w) const -> void { w.fixed(time, 14).zeros(2); }
    auto                  read(Reader& r) -> void { time = r.fixed(14), r.skip(2); }
};

// ---- image (spec §5) ----
struct Imr { // 画像転送要求
    static constexpr auto cmd = "IMR", name = "画像転送要求";
    static constexpr auto dir  = Dir::Rx;
    static constexpr auto size = 0;
    auto                  write(Writer&) const -> void {}
    auto                  read(Reader&) -> void {}
};

struct Img { // 画像表示要求 (fragmented; header 28 B)
    static constexpr auto cmd = "IMG", name = "画像表示要求";
    static constexpr auto dir  = Dir::Tx;
    static constexpr auto size = -1, header_size = 28;
    std::string           screen_id;    // 16 B Shift-JIS; "" works
    int                   x = 0, y = 0; // ignored by the HU (always centred)
    int                   w = 480, h = 272;
    Bytes                 data; // baseline JPEG
    auto                  header() const -> Bytes;
    auto                  write(Writer& w) const -> void;
    auto                  read(Reader& r) -> void;
};

struct Gtn { // 画像送信停止情報通知 (1: the HU shows
             // "通信エラーが発生しました")
    static constexpr auto cmd = "GTN", name = "画像送信停止情報通知";
    static constexpr auto dir   = Dir::Tx;
    static constexpr auto size  = 4;
    int                   value = 0;
    auto                  write(Writer& w) const -> void { w.u8(value).zeros(3); }
    auto                  read(Reader& r) -> void { value = int(r.u8()), r.skip(3); }
};

struct Pnt { // クリック座標通知 (this HU has no touch panel)
    static constexpr auto cmd = "PNT", name = "クリック座標通知";
    static constexpr auto dir  = Dir::Rx;
    static constexpr auto size = 24;
    std::string           screen_id;
    int                   press = 0; // 押下種別 (ACK value = beep type)
    int                   x = 0, y = 0;
    auto                  write(Writer& w) const -> void;
    auto                  read(Reader& r) -> void;
};

struct Hw1 { // HWコマンド1通知
    static constexpr auto cmd = "HW1", name = "HWコマンド1通知";
    static constexpr auto dir    = Dir::Rx;
    static constexpr auto size   = 12;
    std::array<int, 2>    kind   = {};
    std::array<int, 8>    params = {};
    auto                  write(Writer& w) const -> void;
    auto                  read(Reader& r) -> void;
};

// ---- vehicle data (spec §6, §7) ----
struct Cnr { // 車両CAN情報要求
    static constexpr auto cmd = "CNR", name = "車両CAN情報要求";
    static constexpr auto dir      = Dir::Tx;
    static constexpr auto size     = 4;
    int                   mode     = 2;   // 0 stop, 1 once, 2 periodic
    int                   interval = 100; // ms
    int                   type     = 5;   // 1 VNN, 2 VSN, 4 ODN, 5 RCN
    auto                  write(Writer& w) const -> void { w.u8(mode).u16(interval).u8(type); }
    auto                  read(Reader& r) -> void {
        mode = int(r.u8()), interval = int(r.u16()), type = int(r.u8());
    }
};

struct Vnn { // VSP/NE情報通知
    static constexpr auto cmd = "VNN", name = "VSP/NE情報通知";
    static constexpr auto dir          = Dir::Rx;
    static constexpr auto size         = 4;
    int                   speed        = 0; // km/h
    int                   engine_speed = 0; // rpm (100 rpm resolution)
    auto                  write(Writer& w) const -> void { w.u16(speed).u16(engine_speed / 100); }
    auto                  read(Reader& r) -> void {
        speed = int(r.u16()), engine_speed = int(r.u16()) * 100;
    }
};

struct Vsn { // CAN車両情報通知
    static constexpr auto cmd = "VSN", name = "CAN車両情報通知";
    static constexpr auto dir    = Dir::Rx;
    static constexpr auto size   = 4;
    int                   shift  = 0;
    int                   binary = 0; // signed
    auto                  write(Writer& w) const -> void {
        w.u8(shift).u8(unsigned(binary) & 0xff).zeros(2);
    }
    auto read(Reader& r) -> void {
        shift = int(r.u8()), binary = r.s8(), r.skip(2);
    }
};

struct Odn { // オドメーター値通知
    static constexpr auto cmd = "ODN", name = "オドメーター値通知";
    static constexpr auto dir  = Dir::Rx;
    static constexpr auto size = 12;
    std::string           odometer; // ASCII km, "00099589"
    auto                  write(Writer& w) const -> void { w.fixed(odometer, 8).zeros(4); }
    auto                  read(Reader& r) -> void { odometer = r.fixed(8), r.skip(4); }
};

struct RcnMsg { // 走行データ通知
    static constexpr auto cmd = "RCN", name = "走行データ通知";
    static constexpr auto dir  = Dir::Rx;
    static constexpr auto size = rcn_size;
    Rcn                   rcn;
    auto                  write(Writer& w) const -> void { w.bytes(encode_rcn(rcn)); }
    auto                  read(Reader& r) -> void;
};

struct Csr { // 車両情報要求
    static constexpr auto cmd = "CSR", name = "車両情報要求";
    static constexpr auto dir        = Dir::Tx;
    static constexpr auto size       = 8;
    int                   mode       = 2;
    int                   multiplier = 1;  // 0 = once
    int                   interval   = 10; // 100 ms units
    uint32_t              mask       = 0xffffffff;
    auto                  write(Writer& w) const -> void {
        w.u8(mode).u8(multiplier).u16(interval).u32(mask);
    }
    auto read(Reader& r) -> void {
        mode = int(r.u8()), multiplier = int(r.u8()), interval = int(r.u16()),
        mask = r.u32();
    }
};

struct Csi { // 車両情報通知
    static constexpr auto cmd = "CSI", name = "車両情報通知";
    static constexpr auto dir               = Dir::Rx;
    static constexpr auto size              = 52;
    uint32_t              mask              = 0;
    int                   drive_restriction = 0; // 走行規制 (1 while moving)
    int                   caution_sound     = 0;
    int                   reverse           = 0;
    int                   ill               = 0; // lights on
    int                   dimmer            = 0;
    int                   image_state       = 0; // 0 while the reverse camera is shown
    auto                  write(Writer& w) const -> void;
    auto                  read(Reader& r) -> void;
};

struct Odr { // オドメーター値要求
    static constexpr auto cmd = "ODR", name = "オドメーター値要求";
    static constexpr auto dir      = Dir::Tx;
    static constexpr auto size     = 8;
    int                   mode     = 1;
    int                   interval = 0;
    auto                  write(Writer& w) const -> void { w.u8(mode).u16(interval).zeros(5); }
    auto                  read(Reader& r) -> void {
        mode = int(r.u8()), interval = int(r.u16()), r.skip(5);
    }
};

// ---- sound (spec §8, untested) ----
struct Snd { // 音声データ (fragmented; header 8 B)
    static constexpr auto cmd = "SND", name = "音声データ通知(仮称)";
    static constexpr auto dir  = Dir::Tx;
    static constexpr auto size = -1, header_size = 8;
    int                   id = 0; // 音声データ識別ID
    Bytes                 data;
    auto                  header() const -> Bytes;
    auto                  write(Writer& w) const -> void;
    auto                  read(Reader& r) -> void;
};

struct Sck { // 音声データ確認
    static constexpr auto cmd = "SCK", name = "音声データ確認(仮称)";
    static constexpr auto dir  = Dir::Tx;
    static constexpr auto size = 4;
    int                   id   = 0;
    auto                  write(Writer& w) const -> void { w.u8(id).zeros(3); }
    auto                  read(Reader& r) -> void { id = int(r.u8()), r.skip(3); }
};

struct Ply { // 音声再生要求
    static constexpr auto cmd = "PLY", name = "音声再生要求(仮称)";
    static constexpr auto dir  = Dir::Tx;
    static constexpr auto size = 4;
    int                   id   = 0;
    int                   last = 0; // 最終音声フラグ
    auto                  write(Writer& w) const -> void { w.u8(id).u8(last).zeros(2); }
    auto                  read(Reader& r) -> void {
        id = int(r.u8()), last = int(r.u8()), r.skip(2);
    }
};

struct Ser { // 音声停止要求
    static constexpr auto cmd = "SER", name = "音声停止要求(仮称)";
    static constexpr auto dir  = Dir::Tx;
    static constexpr auto size = 0;
    auto                  write(Writer&) const -> void {}
    auto                  read(Reader&) -> void {}
};

struct Bep { // BEEP要求
    static constexpr auto cmd = "BEP", name = "BEEP要求(仮称)";
    static constexpr auto dir  = Dir::Tx;
    static constexpr auto size = 4;
    int                   tone = 0; // 音色種別
    auto                  write(Writer& w) const -> void { w.u8(tone).zeros(3); }
    auto                  read(Reader& r) -> void { tone = int(r.u8()), r.skip(3); }
};

struct Ssr { // 音声SEL要求
    static constexpr auto cmd = "SSR", name = "音声SEL要求(仮称)";
    static constexpr auto dir  = Dir::Tx;
    static constexpr auto size = 8;
    int                   sel  = 0; // SEL種別
    int                   sp1  = 0; // SP音声種別1
    int                   sp2  = 0;
    auto                  write(Writer& w) const -> void { w.u16(sel).u8(sp1).u8(sp2).zeros(4); }
    auto                  read(Reader& r) -> void {
        sel = int(r.u16()), sp1 = int(r.u8()), sp2 = int(r.u8()), r.skip(4);
    }
};

struct Ssn { // 音声SEL状態通知
    static constexpr auto cmd = "SSN", name = "音声SEL状態通知";
    static constexpr auto dir  = Dir::Rx;
    static constexpr auto size = 8;
    int                   sel  = 0;
    int                   info = 0; // 補足情報
    auto                  write(Writer& w) const -> void { w.u16(sel).u8(info).zeros(5); }
    auto                  read(Reader& r) -> void {
        sel = int(r.u16()), info = int(r.u8()), r.skip(5);
    }
};

struct Sen { // 音声再生終了通知
    static constexpr auto cmd = "SEN", name = "音声再生終了通知";
    static constexpr auto dir  = Dir::Rx;
    static constexpr auto size = 0;
    auto                  write(Writer&) const -> void {}
    auto                  read(Reader&) -> void {}
};

struct Asr { // 音量調整用発話要求
    static constexpr auto cmd = "ASR", name = "音量調整用発話要求";
    static constexpr auto dir  = Dir::Rx;
    static constexpr auto size = 0;
    auto                  write(Writer&) const -> void {}
    auto                  read(Reader&) -> void {}
};

// ---- destination and lists (spec §8, untested) ----
struct Slr { // 目的地設定要求 (fragmented; header 4 B)
    static constexpr auto cmd = "SLR", name = "目的地設定要求";
    static constexpr auto dir  = Dir::Tx;
    static constexpr auto size = -1, header_size = 4;
    Bytes                 data; // 目的地データ (format unknown)
    auto                  header() const -> Bytes;
    auto                  write(Writer& w) const -> void;
    auto                  read(Reader& r) -> void;
};

struct Lmn { // リスト表示要求
    static constexpr auto cmd = "LMN", name = "リスト表示要求(仮称)";
    static constexpr auto dir    = Dir::Tx;
    static constexpr auto size   = 44;
    int                   count  = 0; // リスト番号数
    int                   format = 0; // リストフォーマット
    std::string           title;      // 36 B Shift-JIS
    auto                  write(Writer& w) const -> void;
    auto                  read(Reader& r) -> void;
};

struct Ltn { // リストテキスト通知 (up to 400 items per message)
    static constexpr auto    cmd = "LTN", name = "リストテキスト通知(仮称)";
    static constexpr auto    dir       = Dir::Tx;
    static constexpr auto    size      = -1;
    static constexpr auto    max_items = 400;
    int                      seq       = 0; // 追番
    std::vector<int>         restricted;    // indices whose 規制 bit is set
    std::vector<std::string> texts;         // 36 B Shift-JIS each
    auto                     write(Writer& w) const -> void;
    auto                     read(Reader& r) -> void;
};

struct Len { // リスト表示終了
    static constexpr auto cmd = "LEN", name = "リスト表示終了(仮称)";
    static constexpr auto dir   = Dir::Tx;
    static constexpr auto size  = 4;
    int                   state = 0; // 完了状態
    auto                  write(Writer& w) const -> void { w.u8(state).zeros(3); }
    auto                  read(Reader& r) -> void { state = int(r.u8()), r.skip(3); }
};

struct Lnn { // リスト番号選択通知
    static constexpr auto cmd = "LNN", name = "リスト番号選択通知";
    static constexpr auto dir    = Dir::Rx;
    static constexpr auto size   = 4;
    int                   number = 0;
    auto                  write(Writer& w) const -> void { w.u16(number).zeros(2); }
    auto                  read(Reader& r) -> void { number = int(r.u16()), r.skip(2); }
};

// ---- JSON (field names of the socket protocol) ----
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Cdi, part_no, e_code,
                                                mw_version, comm, height, width,
                                                hw)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Pdi, platform, os_version,
                                                app_id, app_version, mw_version)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Psn, app_id, state, app_version,
                                                mw_version, comm)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Csn, state)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Ctn, time)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Gtn, value)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Pnt, screen_id, press, x, y)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Hw1, kind, params)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Cnr, mode, interval, type)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Vnn, speed, engine_speed)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Vsn, shift, binary)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Odn, odometer)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Csr, mode, multiplier, interval,
                                                mask)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Csi, mask, drive_restriction,
                                                caution_sound, reverse, ill,
                                                dimmer, image_state)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Odr, mode, interval)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Sck, id)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Ply, id, last)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Bep, tone)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Ssr, sel, sp1, sp2)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Ssn, sel, info)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Lmn, count, format, title)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Ltn, seq, restricted, texts)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Len, state)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Lnn, number)
// empty messages
template <class M>
    requires(M::size == 0)
auto to_json(nlohmann::json& j, const M&) -> void {
    j = nlohmann::json::object();
}
template <class M>
    requires(M::size == 0)
auto from_json(const nlohmann::json&, M&) -> void {}
// binary data as hex ("data"; IMG also takes "jpeg")
auto to_json(nlohmann::json& j, const Img& m) -> void;
auto from_json(const nlohmann::json& j, Img& m) -> void;
auto to_json(nlohmann::json& j, const Snd& m) -> void;
auto from_json(const nlohmann::json& j, Snd& m) -> void;
auto to_json(nlohmann::json& j, const Slr& m) -> void;
auto from_json(const nlohmann::json& j, Slr& m) -> void;
auto to_json(nlohmann::json& j, const RcnMsg& m) -> void;
auto from_json(const nlohmann::json& j, RcnMsg& m) -> void;

// ---- typed encode / decode ----
template <class M>
auto encode_message(const M& m) -> Bytes {
    auto out = Bytes();
    auto w   = Writer{out};
    m.write(w);
    return out;
}

// nullopt when the payload is too short (or the wrong size for a fixed-size
// message)
template <class M>
auto decode_message(const BytesRef payload) -> std::optional<M> {
    if(M::size >= 0 && payload.size() != size_t(M::size)) {
        return std::nullopt;
    }
    auto m = M();
    auto r = Reader{payload};
    m.read(r);
    if(!r.ok) {
        return std::nullopt;
    }
    return m;
}

// split a fragmented message's logical payload (header + data + checksum) into
// frame payloads; the last one gets dseq 255, the others 0, 1, 2, ...
// (as APK i/t.java: every fragment repeats the header). Each frame stays <=
// max_frame_len. Empty when more than 256 fragments would be needed.
struct Fragment {
    Bytes   payload;
    uint8_t dseq;
};
auto fragment(BytesRef logical, size_t header_size, size_t max_frame_len)
    -> std::vector<Fragment>;

// joins received fragments back into the logical payload
struct Reassembler {
    size_t header_size = 0;
    Bytes  header;
    Bytes  data;
    int    next_dseq = 0;

    // nullopt while incomplete. Restarts on dseq 0; an out-of-order fragment is
    // an error.
    auto push(BytesRef payload, uint8_t dseq)
        -> std::expected<std::optional<Bytes>, std::string>;
};

// ---- the registry (by command name) ----
struct MessageType {
    std::string_view cmd;
    std::string_view name;
    Dir              dir;
    int              size;        // -1 = variable
    size_t           header_size; // fragmented: per-fragment header; 0 = not fragmented
    // payload -> JSON fields (nullopt: does not parse)
    auto (*to_json)(BytesRef payload) -> std::optional<nlohmann::json>;
    // JSON fields -> payload (the logical payload for fragmented messages)
    auto (*from_json)(const nlohmann::json& fields)
        -> std::expected<Bytes, std::string>;
};

auto message_types() -> std::span<const MessageType>;
auto find_message(std::string_view cmd) -> const MessageType*;
} // namespace ftavn
