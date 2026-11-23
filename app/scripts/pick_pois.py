# pick_pois.py: select demo-route points from an osmium-exported GeoJSON.
# Input is untrusted OSM data; run with `python3 -I`. Pure stdlib, read-only.
#
# Prints grouped candidates (name + 6-decimal lat/lon) for the nav demo routes:
#   - Matsuyama city stations / landmarks  (city, wide presets)
#   - Kochi city landmarks                 (toll preset far end)
#   - Saijo / Kumakogen mountain points    (winding preset)
import json
import sys


def load(path):
    with open(path, encoding="utf-8") as f:
        data = json.load(f)
    pts = []
    for feat in data.get("features", []):
        geom = feat.get("geometry") or {}
        if geom.get("type") != "Point":
            continue
        lon, lat = geom["coordinates"][0], geom["coordinates"][1]
        props = feat.get("properties", {})
        name = props.get("name") or props.get("name:ja")
        if not name:
            continue
        pts.append((name, float(lon), float(lat), props))
    return pts


def show(name, lon, lat, props):
    tags = []
    for k in ("railway", "amenity", "tourism", "highway", "man_made"):
        if props.get(k):
            tags.append("%s=%s" % (k, props[k]))
    ref = props.get("ref")
    if ref:
        tags.append("ref=%s" % ref)
    extra = ("  [" + ", ".join(tags) + "]") if tags else ""
    print("  %-22s %.6f, %.6f%s" % (name, lat, lon, extra))


def in_bbox(lon, lat, w, s, e, n):
    return w <= lon <= e and s <= lat <= n


def pick(pts, substrings, bbox=None, limit=None):
    out = []
    seen = set()
    for name, lon, lat, props in pts:
        if bbox and not in_bbox(lon, lat, *bbox):
            continue
        if any(sub in name for sub in substrings):
            key = (name, round(lon, 5), round(lat, 5))
            if key in seen:
                continue
            seen.add(key)
            out.append((name, lon, lat, props))
    out.sort(key=lambda t: t[0])
    if limit:
        out = out[:limit]
    return out


def section(title, rows):
    print("\n[%s]" % title)
    if not rows:
        print("  (none found)")
        return
    for name, lon, lat, props in rows:
        show(name, lon, lat, props)


def main():
    path = sys.argv[1]
    pts = load(path)
    print("total named candidate points: %d" % len(pts))

    # Matsuyama city: Iyotetsu stations & central landmarks (city / wide route).
    matsuyama = pick(pts, [
        "松山市駅", "松山駅", "道後温泉", "大街道", "勝山", "県庁前",
        "古町", "JR松山", "市役所前",
    ], bbox=(132.70, 33.78, 132.82, 33.90))
    section("Matsuyama city (stations / landmarks)", matsuyama)

    # Kochi city: far end of the toll route.
    kochi = pick(pts, [
        "高知駅", "はりまや橋", "高知城", "県庁前", "グランド通",
    ], bbox=(133.45, 33.53, 133.60, 33.60))
    section("Kochi city (toll-route far end)", kochi)

    # Saijo / Kumakogen mountainous area: winding route endpoints.
    # Michi-no-eki, town halls, stations in the inland mountains.
    mtn_box = (132.80, 33.50, 133.35, 33.95)
    mtn = pick(pts, ["道の駅", "役場", "支所", "駅", "温泉"], bbox=mtn_box)
    section("Saijo / Kumakogen mountains (winding-route points)", mtn)

    # All michi-no-eki region-wide (handy reference).
    michi = pick(pts, ["道の駅"])
    section("All michi-no-eki in region", michi)


if __name__ == "__main__":
    main()
