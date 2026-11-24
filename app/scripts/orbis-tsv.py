#!/usr/bin/env python3
# orbis-tsv.py: make the enforcement-point TSV that s660-hud reads, from the Orbis Guide APK.
#
# Usage:
#   orbis-tsv.py <orbis-guide.apk> <output.tsv>
#
# The operator permits our use of its data on condition of no redistribution: keep the output out of git.
#
# Source: the APK's assets/tsv/tPointSensor.tsv (every point) and tPointInfo.tsv (details of the cameras).
# Each data row is obfuscated as base64, then every byte XOR 7 (k8.a0.e in the app).
#
# Output: UTF-8 TSV, one header line, one row per point. Enums keep the app's numbers:
#   key        point id
#   type       1 オービス  2 Nシステム  3 トンネル  4 ネズミ捕り  5 検問  6 移動式オービス
#   lat lon    WGS84 degrees
#   road       1 一般道  2 高速道
#   limit      speed limit km/h (0 = unknown)
#   system     (cameras) 1 R  2 H  3 L  4 LH  5 移動式車両  6 移動式小型  7 移動式中型  8 レーザー自立型
#              9 レーザー支柱型  10 半固定式;  (type 2) 2 = ETC camera, else N-system;  0 = none
#   camera     1 左側に設置  2 右側に設置  3 上に設置  0 = unknown
#   lane_type  1 全車線  2 一部車線;  lane_side  1 左側  2 右側;  lane_num  number of lanes (0 = unknown)
#   tunnel     1 トンネル内  2 トンネル出口  -1/0 = no
#   bearing1 angle1 icon1, bearing2 angle2 icon2
#              approach sectors (-1 = none; a point has one or two). The app warns while the bearing
#              FROM the point TO the car is within bearing±angle/2 (deg, 0 = north, clockwise) and the
#              distance is shrinking. icon = rotation of the map icon (deg).
#   following columns: only for type 1/6 (empty otherwise)
#   hint road_name  short location note, road name
#   dir_type   1 上り 2 下り 3 北 4 北東 5 東 6 南東 7 南 8 南西 9 西 10 北西 11 内回り 12 外回り;  dir_detail e.g. "沼津方面"
#   kilopost pref city address detail updated ("YYYY/MM/DD hh:mm:ss")
import base64, os, sys, zipfile

SENSOR = "strPointKey intPointType dobLatitude dobLongitude intRoadType intSpeedLimit intLaneType intLaneSide intLaneNum intSystemType intCameraPosition intEncounterType strOrbisKey intImageKey int1SensorKey int1Bearing int1Angle int1Direction int2SensorKey int2Bearing int2Angle int2Direction".split()
INFO = "strPointKey intPointType dobLatitude dobLongitude strHint strKilopost strPrefecturesName strCityName strAddress intRoadType strRoadName intDirectionType strDirectionDetail intSpeedLimit intLaneType intLaneSide intLaneNum intSystemType intCameraPosition strOtherDetail strUpdate intImageKey strYoutubeKey intSeekPosition".split()

OUT_SENSOR = [("key", "strPointKey"), ("type", "intPointType"), ("lat", "dobLatitude"), ("lon", "dobLongitude"),
              ("road", "intRoadType"), ("limit", "intSpeedLimit"), ("system", "intSystemType"), ("camera", "intCameraPosition"),
              ("lane_type", "intLaneType"), ("lane_side", "intLaneSide"), ("lane_num", "intLaneNum"), ("tunnel", "intEncounterType"),
              ("bearing1", "int1Bearing"), ("angle1", "int1Angle"), ("icon1", "int1Direction"),
              ("bearing2", "int2Bearing"), ("angle2", "int2Angle"), ("icon2", "int2Direction")]
OUT_INFO = [("hint", "strHint"), ("road_name", "strRoadName"), ("dir_type", "intDirectionType"), ("dir_detail", "strDirectionDetail"),
            ("kilopost", "strKilopost"), ("pref", "strPrefecturesName"), ("city", "strCityName"), ("address", "strAddress"),
            ("detail", "strOtherDetail"), ("updated", "strUpdate")]


def table(apk, name, cols):
    lines = apk.read(f"assets/tsv/{name}.tsv").split(b"\n")[1:] # line 1: a plain title
    for line in lines:
        line = line.strip()
        if not line:
            continue
        f = base64.b64decode(bytes(b ^ 7 for b in line)).decode("utf-8").split("\t")
        if not f[0]:
            continue
        assert len(f) == len(cols), f"{name}: {len(f)} fields, expected {len(cols)}"
        yield dict(zip(cols, f))


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: orbis-tsv.py <orbis-guide.apk> <output.tsv>")
    with zipfile.ZipFile(sys.argv[1]) as apk:
        sensor = list(table(apk, "tPointSensor", SENSOR))
        info = {r["strPointKey"]: r for r in table(apk, "tPointInfo", INFO)}
    missing = sum(1 for r in sensor if r["intPointType"] in ("1", "6") and r["strPointKey"] not in info)
    clean = lambda s: s.replace("\t", " ").replace("\r", " ").replace("\n", " ")
    tmp = sys.argv[2] + ".tmp"
    with open(tmp, "w", encoding="utf-8") as out:
        out.write("\t".join(k for k, _ in OUT_SENSOR + OUT_INFO) + "\n")
        for r in sensor:
            i = info.get(r["strPointKey"], {})
            out.write("\t".join([clean(r[c]) for _, c in OUT_SENSOR] + [clean(i.get(c, "")) for _, c in OUT_INFO]) + "\n")
    os.replace(tmp, sys.argv[2])
    print(f"{sys.argv[2]}: {len(sensor)} points ({len(info)} with details, {missing} cameras without details)")


if __name__ == "__main__":
    main()
