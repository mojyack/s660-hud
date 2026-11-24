"""FTAvn frame codec (see docs/protocol-spec.md §2)."""
import struct

HDR = struct.Struct("<BcHI")      # ID, kind, seq, totalLen
CMD = struct.Struct("<3sBI")      # cmd, dseq, value


def checksum(b: bytes) -> int:
    return sum(b) & 0xFFFFFFFF


def encode(cmd: bytes, payload: bytes = b"", *, ident=0, kind=b"D", seq=0, dseq=0, value=0) -> bytes:
    if kind == b"N":  # NACK: no cmd/dseq/value
        body = payload
    else:
        body = CMD.pack(cmd, dseq, value) + payload
    total = HDR.size + len(body) + 4
    frame = HDR.pack(ident, kind, seq, total) + body
    return frame + struct.pack("<I", checksum(frame))


def hello() -> bytes:
    return encode(b"ZZZ", ident=0xFF, seq=0xFFFF)


def decode(buf: bytes):
    """Returns (frame_dict, rest) or (None, buf) if incomplete. Raises ValueError on bad frame."""
    if len(buf) < HDR.size:
        return None, buf
    ident, kind, seq, total = HDR.unpack_from(buf)
    if not 12 <= total <= 1048576:
        raise ValueError(f"bad totalLen {total}")
    if len(buf) < total:
        return None, buf
    frame, rest = buf[:total], buf[total:]
    (csum,) = struct.unpack_from("<I", frame, total - 4)
    if checksum(frame[:-4]) != csum:
        raise ValueError("checksum mismatch")
    d = dict(id=ident, kind=kind, seq=seq, len=total, raw=frame)
    if kind == b"N":
        d.update(cmd=b"NACK", payload=frame[8:-4])
    else:
        cmd, dseq, value = CMD.unpack_from(frame, 8)
        d.update(cmd=cmd, dseq=dseq, value=value, payload=frame[16:-4])
    return d, rest


assert hello() == bytes.fromhex("FF44FFFF140000005A5A5A00000000006304 0000".replace(" ", ""))
