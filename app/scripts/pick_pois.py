# pick_pois.py: select demo-route points from an osmium-exported GeoJSON.
# Input is untrusted OSM data; run with `python3 -I`. Pure stdlib, read-only.
#
# Usage: python3 -I pick_pois.py pois.geojson
#
# Prints grouped candidates (name, 6-decimal lat/lon, tags, OSM id) for the
# nav demo routes. Lines and areas are reduced to the average of their
# vertices (good enough for a station building or a michi-no-eki lot).
import json
import sys

TAG_KEYS = ("railway", "amenity", "tourism", "highway", "man_made", "building",
            "operator")


def rep_point(geom):
    t = geom.get("type")
    c = geom.get("coordinates")
    if t == "Point":
        return c[0], c[1]
    if t == "LineString":
        ring = c
    elif t == "Polygon":
        ring = c[0]
    elif t == "MultiPolygon":
        ring = c[0][0]
    else:
        return None
    if not ring:
        return None
    if t != "LineString" and len(ring) > 1 and ring[0] == ring[-1]:
        ring = ring[:-1]
    return (sum(p[0] for p in ring) / len(ring),
            sum(p[1] for p in ring) / len(ring))


def load(path):
    with open(path, encoding="utf-8") as f:
        data = json.load(f)
    pts = []
    for feat in data.get("features", []):
        rp = rep_point(feat.get("geometry") or {})
        if rp is None:
            continue
        props = feat.get("properties", {})
        name = props.get("name") or props.get("name:ja")
        if not name:
            continue
        pts.append((name, float(rp[0]), float(rp[1]), props, feat.get("id", "")))
    return pts


def show(row):
    name, lon, lat, props, fid = row
    tags = ["%s=%s" % (k, props[k]) for k in TAG_KEYS if props.get(k)]
    print("  %-24s %.6f, %.6f  %s [%s]" % (name, lat, lon, fid, ", ".join(tags)))


def in_bbox(lon, lat, bbox):
    w, s, e, n = bbox
    return w <= lon <= e and s <= lat <= n


def pick(pts, exact=(), contains=(), bbox=None, need=None):
    """exact: names equal to one of these; contains: substring match.
    need: dict of tag -> value (or tuple of values) that must match."""
    out = []
    seen = set()
    for row in pts:
        name, lon, lat, props, _ = row
        if bbox and not in_bbox(lon, lat, bbox):
            continue
        if not (name in exact or any(sub in name for sub in contains)):
            continue
        if need:
            ok = True
            for k, v in need.items():
                vals = v if isinstance(v, tuple) else (v,)
                if props.get(k) not in vals:
                    ok = False
            if not ok:
                continue
        key = (name, round(lon, 4), round(lat, 4))
        if key in seen:
            continue
        seen.add(key)
        out.append(row)
    out.sort(key=lambda r: (r[0], r[2], r[1]))
    return out


def section(title, rows):
    print("\n[%s]" % title)
    if not rows:
        print("  (none found)")
        return
    for row in rows:
        show(row)


MATSUYAMA = (132.70, 33.78, 132.85, 33.90)
KOCHI = (133.45, 33.53, 133.62, 33.60)
SAIJO = (133.05, 33.80, 133.30, 33.95)
KUMAKOGEN = (132.80, 33.45, 133.15, 33.75)
STATION = ("station", "halt", "tram_stop")


def main():
    pts = load(sys.argv[1])
    print("total named candidate features: %d" % len(pts))

    section("Matsuyama: stations (Iyotetsu 松山市, JR 松山, Dogo)", pick(
        pts, exact=("松山市", "松山", "道後温泉", "松山市駅前", "JR松山駅前",
                    "大街道", "古町", "勝山町", "県庁前", "市役所前", "南堀端",
                    "松山市駅", "松山駅"),
        bbox=MATSUYAMA, need={"railway": STATION}))
    section("Matsuyama: Dogo Onsen (bath / attraction)", pick(
        pts, contains=("道後温泉",), bbox=MATSUYAMA,
        need={"amenity": ("public_bath", None)}))
    section("Matsuyama: named signalized intersections (main ones)", pick(
        pts, contains=("大街道", "市駅", "南堀端", "上一万", "勝山", "平和通",
                       "千舟町", "宮西", "天山", "久米", "椿", "空港通",
                       "松山IC", "小坂", "立花", "末広", "本町"),
        bbox=MATSUYAMA, need={"highway": "traffic_signals"}))
    section("Matsuyama: motorway junctions", pick(
        pts, contains=("松山", "IC", "JCT"), bbox=(132.70, 33.75, 132.90, 33.90),
        need={"highway": "motorway_junction"}))

    section("Kochi: stations / landmarks", pick(
        pts, exact=("高知", "高知駅前", "はりまや橋", "高知城前", "県庁前",
                    "グランド通"),
        bbox=KOCHI))
    section("Kochi: motorway junctions", pick(
        pts, contains=("高知",), bbox=(133.40, 33.50, 133.70, 33.70),
        need={"highway": "motorway_junction"}))

    section("Saijo: stations / town hall / IC", pick(
        pts, contains=("伊予西条", "西条市役所", "いよ西条", "西条", "石鎚山"),
        bbox=SAIJO))
    section("Kumakogen: town hall / michi-no-eki / onsen", pick(
        pts, contains=("久万", "道の駅", "役場", "支所", "温泉", "みかわ",
                       "さんさん", "面河"),
        bbox=KUMAKOGEN))
    section("Saijo-Kumakogen mountains (R194 / Ishizuchi area)", pick(
        pts, contains=("道の駅", "温泉", "山の駅", "寒風", "石鎚", "面河"),
        bbox=(132.95, 33.60, 133.35, 33.90)))

    section("All michi-no-eki in region", pick(
        pts, contains=("道の駅",), need={"highway": ("services", "rest_area", None)}))


if __name__ == "__main__":
    main()
