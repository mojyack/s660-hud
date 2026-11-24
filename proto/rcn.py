"""RCN (走行データ通知, 144 B) decoder — spec §4, mirrors jp.co.fujitsu.ten.i.i."""

# (name, size, kind, lo, hi)   kind: a=ascii u=unsigned i=s_int d=s_dec
FIELDS = [
    ("time_stamp", 15, "a", 0, 0),
    ("accel_pedal_position", 1, "u", 0, 100),
    ("shift_stage", 1, "u", 0, 15),
    ("steering_angle", 3, "i", -725, 725),
    ("boost_pressure", 3, "d", 0.0, 6553.5),
    ("engine_speed", 2, "u", 0, 15000),
    ("engine_intake_temperature", 2, "i", -40, 150),
    ("engine_water_temperature", 2, "i", -40, 150),
    ("brake_pressure", 4, "d", 0.0, 19623.24),
    ("wheel_speed_fr", 1, "u", 0, 250),
    ("wheel_speed_fl", 1, "u", 0, 250),
    ("wheel_speed_rr", 1, "u", 0, 250),
    ("wheel_speed_rl", 1, "u", 0, 250),
    ("vertical_gravity", 2, "d", -24.5, 24.5),
    ("speed", 2, "u", 0, 250),
    ("horizontal_gravity", 2, "d", -24.5, 24.5),
    ("yaw_rate", 5, "d", -125.0, 124.7558594),
    ("engine_shaft_torque", 4, "d", -6553.6, 6553.4),
    ("atmospheric_pressure", 4, "d", 91.4, 776.1),
    ("odometer", 2, "d", 0.0, 2.55),
    ("fuel_consumption", 3, "d", 0.0, 6553.5),
    ("outside_temperature", 3, "d", -89.6, 321.1),
    ("b_voltage", 2, "d", 0.0, 16.2),
    ("speed_meter", 3, "d", 0.0, 655.35),
    ("engine_rotational_speed_meter", 3, "u", 0, 65535),
    ("vin", 20, "a", 0, 0),
    ("steering_angle_angular_velocity", 3, "i", -32768, 32767),
    ("moment_fuel_consumption", 3, "d", 0.0, 204.7),
    ("travelable_distance", 2, "u", 0, 2045),
    ("trip_a", 4, "d", 0.0, 9999.9),
    ("trip_b", 4, "d", 0.0, 9999.9),
    ("average_fuel_consumption_a", 3, "d", 0.0, 204.5),
    ("average_fuel_consumption_b", 3, "d", 0.0, 204.5),
    ("hl_switch", 1, "u", 0, 255),
    ("cvt_shift", 2, "u", 0, 65535),
    ("binary_information", 2, "u", 0, 65535),
    ("fuelRemaining", 1, "u", 0, 105),
    ("calcCondition", 1, "u", 0, 3),
    ("reserved", 23, "r", 0, 0),
]
INVALID = None  # all bytes 0xFF
OUT_OF_RANGE = "OOR"


def _field(b, kind, lo, hi):
    if kind == "r":
        return b.hex()
    if all(x == 0xFF for x in b):
        return INVALID
    if kind == "a":
        return b.split(b"\0")[0].decode("ascii", "replace")
    if kind == "u":
        v = int.from_bytes(b, "little")
    else:
        mant = int.from_bytes(b[:-1], "little")
        last = b[-1]
        sign = -1 if last & 0x80 else 1
        if kind == "i":
            if last & 0x7F:
                return "BADEXP"
            v = mant * sign
        else:
            e = last & 0x3F
            if last & 0x40:
                e = -e
            v = round(mant * sign * 10.0 ** e, max(0, -e))
    return v if lo <= v <= hi else (OUT_OF_RANGE, v)


def decode(p: bytes) -> dict:
    assert len(p) == 144, len(p)
    out, off = {}, 0
    for name, n, kind, lo, hi in FIELDS:
        out[name] = _field(p[off:off + n], kind, lo, hi)
        off += n
    return out


assert sum(f[1] for f in FIELDS) == 144
