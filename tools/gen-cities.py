#!/usr/bin/env python3
"""Generate the Time app's city table and world map (docs/apps/time.md).

Inputs (read as data only; downloaded once, never committed, never built in):
  ../reference/naturalearth/ne_10m_populated_places_simple.geojson
  ../reference/naturalearth/ne_50m_land.geojson
      Natural Earth, public domain (DECISIONS 2026-10-17, M6 scope).
  /usr/share/zoneinfo/zone.tab and the zones' TZif footers (POSIX strings).

Outputs (committed):
  components/hb_time/src/cities_table.cpp    ~500 cities + their zones
  components/hb_time/src/worldmap_table.cpp  720 x 360 land bitmap, 1 bit

A city's zone is the zone.tab zone of its own country nearest to it: exact for
one-zone countries, an approximation near zone borders in large ones (the
simple places file carries no zone; the full one is 19 MB). Names are ASCII
(the UI face is ASCII, DECISIONS 2026-10-17). Dialling codes come from the
DIAL table below (ITU country codes, facts written by hand).

    python3 -I tools/gen-cities.py [--src ../reference/naturalearth]
"""
import argparse
import json
import math
import os
import sys
import unicodedata

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
ZONEINFO = "/usr/share/zoneinfo"
MAP_W, MAP_H = 720, 360
TARGET = 520  # cities

# Zones a POSIX string cannot express (gen-zones.py leaves them out too).
SKIP_ZONES = {"Africa/Casablanca", "Africa/El_Aaiun"}

DIAL = {
    "AD": "376", "AE": "971", "AF": "93", "AG": "1", "AI": "1", "AL": "355", "AM": "374", "AO": "244",
    "AR": "54", "AS": "1", "AT": "43", "AU": "61", "AW": "297", "AZ": "994", "BA": "387", "BB": "1",
    "BD": "880", "BE": "32", "BF": "226", "BG": "359", "BH": "973", "BI": "257", "BJ": "229", "BM": "1",
    "BN": "673", "BO": "591", "BR": "55", "BS": "1", "BT": "975", "BW": "267", "BY": "375", "BZ": "501",
    "CA": "1", "CD": "243", "CF": "236", "CG": "242", "CH": "41", "CI": "225", "CK": "682", "CL": "56",
    "CM": "237", "CN": "86", "CO": "57", "CR": "506", "CU": "53", "CV": "238", "CW": "599", "CY": "357",
    "CZ": "420", "DE": "49", "DJ": "253", "DK": "45", "DM": "1", "DO": "1", "DZ": "213", "EC": "593",
    "EE": "372", "EG": "20", "ER": "291", "ES": "34", "ET": "251", "FI": "358", "FJ": "679", "FK": "500",
    "FM": "691", "FO": "298", "FR": "33", "GA": "241", "GB": "44", "GD": "1", "GE": "995", "GF": "594",
    "GH": "233", "GI": "350", "GL": "299", "GM": "220", "GN": "224", "GP": "590", "GQ": "240", "GR": "30",
    "GT": "502", "GU": "1", "GW": "245", "GY": "592", "HK": "852", "HN": "504", "HR": "385", "HT": "509",
    "HU": "36", "ID": "62", "IE": "353", "IL": "972", "IN": "91", "IQ": "964", "IR": "98", "IS": "354",
    "IT": "39", "JM": "1", "JO": "962", "JP": "81", "KE": "254", "KG": "996", "KH": "855", "KI": "686",
    "KM": "269", "KN": "1", "KP": "850", "KR": "82", "KW": "965", "KY": "1", "KZ": "7", "LA": "856",
    "LB": "961", "LC": "1", "LI": "423", "LK": "94", "LR": "231", "LS": "266", "LT": "370", "LU": "352",
    "LV": "371", "LY": "218", "MA": "212", "MC": "377", "MD": "373", "ME": "382", "MG": "261", "MH": "692",
    "MK": "389", "ML": "223", "MM": "95", "MN": "976", "MO": "853", "MP": "1", "MQ": "596", "MR": "222",
    "MT": "356", "MU": "230", "MV": "960", "MW": "265", "MX": "52", "MY": "60", "MZ": "258", "NA": "264",
    "NC": "687", "NE": "227", "NG": "234", "NI": "505", "NL": "31", "NO": "47", "NP": "977", "NR": "674",
    "NZ": "64", "OM": "968", "PA": "507", "PE": "51", "PF": "689", "PG": "675", "PH": "63", "PK": "92",
    "PL": "48", "PR": "1", "PS": "970", "PT": "351", "PW": "680", "PY": "595", "QA": "974", "RE": "262",
    "RO": "40", "RS": "381", "RU": "7", "RW": "250", "SA": "966", "SB": "677", "SC": "248", "SD": "249",
    "SE": "46", "SG": "65", "SI": "386", "SK": "421", "SL": "232", "SM": "378", "SN": "221", "SO": "252",
    "SR": "597", "SS": "211", "ST": "239", "SV": "503", "SY": "963", "SZ": "268", "TC": "1", "TD": "235",
    "TG": "228", "TH": "66", "TJ": "992", "TL": "670", "TM": "993", "TN": "216", "TO": "676", "TR": "90",
    "TT": "1", "TV": "688", "TW": "886", "TZ": "255", "UA": "380", "UG": "256", "US": "1", "UY": "598",
    "UZ": "998", "VA": "39", "VC": "1", "VE": "58", "VG": "1", "VI": "1", "VN": "84", "VU": "678",
    "WS": "685", "XK": "383", "YE": "967", "YT": "262", "ZA": "27", "ZM": "260", "ZW": "263",
}

# Cities that must be in the table (the curated home-zone list's cities, by
# their Natural Earth ASCII name and country): Set as Home must find them.
MUST = {("Istanbul", "TR"), ("London", "GB"), ("Dublin", "IE"), ("Lisbon", "PT"), ("Madrid", "ES"),
        ("Paris", "FR"), ("Brussels", "BE"), ("Amsterdam", "NL"), ("Berlin", "DE"), ("Zurich", "CH"),
        ("Rome", "IT"), ("Vienna", "AT"), ("Prague", "CZ"), ("Warsaw", "PL"), ("Budapest", "HU"),
        ("Copenhagen", "DK"), ("Oslo", "NO"), ("Stockholm", "SE"), ("Helsinki", "FI"), ("Athens", "GR"),
        ("Bucharest", "RO"), ("Kyiv", "UA"), ("Moscow", "RU"), ("New York", "US"), ("Chicago", "US"),
        ("Denver", "US"), ("Los Angeles", "US"), ("Anchorage", "US"), ("Honolulu", "US"),
        ("Toronto", "CA"), ("Vancouver", "CA"), ("Mexico City", "MX"), ("Sao Paulo", "BR"),
        ("Buenos Aires", "AR"), ("Santiago", "CL"), ("Bogota", "CO"), ("Lima", "PE"), ("Cairo", "EG"),
        ("Lagos", "NG"), ("Nairobi", "KE"), ("Johannesburg", "ZA"), ("Dubai", "AE"), ("Tehran", "IR"),
        ("Karachi", "PK"), ("Delhi", "IN"), ("Mumbai", "IN"), ("Kolkata", "IN"), ("Kathmandu", "NP"),
        ("Dhaka", "BD"), ("Bangkok", "TH"), ("Singapore", "SG"), ("Jakarta", "ID"), ("Hong Kong", "HK"),
        ("Shanghai", "CN"), ("Beijing", "CN"), ("Taipei", "TW"), ("Seoul", "KR"), ("Tokyo", "JP"),
        ("Manila", "PH"), ("Perth", "AU"), ("Adelaide", "AU"), ("Brisbane", "AU"), ("Sydney", "AU"),
        ("Melbourne", "AU"), ("Auckland", "NZ"), ("Reykjavik", "IS"), ("Ankara", "TR"), ("Izmir", "TR")}


# English names where Natural Earth's ASCII name is the local one.
RENAME = {("Kobenhavn", "DK"): "Copenhagen", ("Kiev", "UA"): "Kyiv"}


def city_name(p):
    name = ascii_text(p.get("nameascii") or p.get("name"))
    return RENAME.get((name, p.get("iso_a2")), name)


def ascii_text(s):
    s = unicodedata.normalize("NFKD", s or "")
    return "".join(c for c in s if ord(c) < 128 and not unicodedata.combining(c)).strip()


def slug(name, iso):
    out = "".join(c.lower() if c.isalnum() else "-" for c in name)
    while "--" in out:
        out = out.replace("--", "-")
    return out.strip("-") + "-" + iso.lower()


def c_str(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def posix(iana):
    with open(os.path.join(ZONEINFO, iana), "rb") as f:
        data = f.read()
    if not data.startswith(b"TZif") or data[4:5] < b"2":
        return None
    footer = data.rstrip(b"\n").rsplit(b"\n", 1)[-1].decode("ascii")
    return footer or None


def iso6709(s):
    """'+404251-0740023' -> (lat, lon) in degrees."""
    for i in range(1, len(s)):
        if s[i] in "+-":
            a, b = s[:i], s[i:]
            break

    def deg(t, dlen):
        sign = -1 if t[0] == "-" else 1
        t = t[1:]
        d = int(t[:dlen])
        m = int(t[dlen:dlen + 2])
        sec = int(t[dlen + 2:dlen + 4]) if len(t) > dlen + 2 else 0
        return sign * (d + m / 60 + sec / 3600)

    return deg(a, 2), deg(b, 3)


def load_zone_tab():
    zones = {}
    with open(os.path.join(ZONEINFO, "zone.tab")) as f:
        for line in f:
            if line.startswith("#") or not line.strip():
                continue
            parts = line.rstrip("\n").split("\t")
            iso, coords, iana = parts[0], parts[1], parts[2]
            if iana in SKIP_ZONES:
                continue
            p = posix(iana)
            if p is None:
                continue
            lat, lon = iso6709(coords)
            zones.setdefault(iso, []).append((iana, lat, lon, p))
    return zones


def distance(a_lat, a_lon, b_lat, b_lon):
    p1, p2 = math.radians(a_lat), math.radians(b_lat)
    dl = math.radians(b_lon - a_lon)
    c = math.sin(p1) * math.sin(p2) + math.cos(p1) * math.cos(p2) * math.cos(dl)
    return math.acos(max(-1.0, min(1.0, c)))


def pick_cities(places, zones):
    by_pop = sorted(places, key=lambda f: -(f["properties"].get("pop_max") or 0))
    chosen, seen = [], set()

    def add(f):
        p = f["properties"]
        iso = p.get("iso_a2") or ""
        name = city_name(p)
        if not name or iso not in zones or iso not in DIAL:
            return False
        key = (name, iso)
        if key in seen:
            return False
        seen.add(key)
        chosen.append(f)
        return True

    must_left = set(MUST)
    for f in places:  # the must-haves, by name and country
        p = f["properties"]
        key = (city_name(p), p.get("iso_a2"))
        if key in must_left and add(f):
            must_left.discard(key)
    for f in places:  # every national capital
        if f["properties"].get("adm0cap") == 1:
            add(f)
    for f in by_pop:  # then the largest
        if len(chosen) >= TARGET:
            break
        add(f)
    if must_left:
        print("gen-cities: not found:", sorted(must_left), file=sys.stderr)
    return chosen


def rasterize(land):
    """Even-odd scanline fill of every ring, equirectangular, pixel centres."""
    rows = [[] for _ in range(MAP_H)]
    rings = []
    for feat in land["features"]:
        g = feat["geometry"]
        polys = g["coordinates"] if g["type"] == "MultiPolygon" else [g["coordinates"]]
        for poly in polys:
            rings.extend(poly)
    for ring in rings:
        pts = [((lon + 180.0) / 360.0 * MAP_W, (90.0 - lat) / 180.0 * MAP_H) for lon, lat in ring]
        for i in range(len(pts) - 1):
            (x1, y1), (x2, y2) = pts[i], pts[i + 1]
            if y1 == y2:
                continue
            if y1 > y2:
                x1, y1, x2, y2 = x2, y2, x1, y1
            y = math.ceil(y1 - 0.5)
            while y + 0.5 < y2:
                if 0 <= y < MAP_H and y + 0.5 >= y1:
                    rows[y].append(x1 + (y + 0.5 - y1) * (x2 - x1) / (y2 - y1))
                y += 1
    bits = bytearray(MAP_W * MAP_H // 8)
    for y, xs in enumerate(rows):
        xs.sort()
        for k in range(0, len(xs) - 1, 2):
            a = max(0, math.ceil(xs[k] - 0.5))
            b = min(MAP_W - 1, math.floor(xs[k + 1] - 0.5))
            for x in range(a, b + 1):
                bits[y * (MAP_W // 8) + x // 8] |= 0x80 >> (x % 8)
    return bits


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default=os.path.join(ROOT, "..", "reference", "naturalearth"))
    a = ap.parse_args()
    with open(os.path.join(a.src, "ne_10m_populated_places_simple.geojson")) as f:
        places = json.load(f)["features"]
    with open(os.path.join(a.src, "ne_50m_land.geojson")) as f:
        land = json.load(f)

    zones = load_zone_tab()
    cities = pick_cities(places, zones)
    rows, zone_index, zone_list = [], {}, []
    for f in cities:
        p = f["properties"]
        iso = p["iso_a2"]
        lat, lon = float(p["latitude"]), float(p["longitude"])
        iana, _, _, px = min(zones[iso], key=lambda z: distance(lat, lon, z[1], z[2]))
        if iana not in zone_index:
            zone_index[iana] = len(zone_list)
            zone_list.append((iana, px))
        name = city_name(p)
        country = ascii_text(p.get("adm0name")) or iso
        rows.append((name, country, slug(name, iso), iso, round(lat * 100), round(lon * 100),
                     zone_index[iana], DIAL[iso], int(p.get("pop_max") or 0)))
    rows.sort(key=lambda r: (r[0].lower(), r[1]))  # by name: the finder's prefix search
    slugs = [r[2] for r in rows]
    if len(set(slugs)) != len(slugs):
        sys.exit("gen-cities: duplicate slugs")

    tz_ver = ""
    try:
        with open(os.path.join(ZONEINFO, "tzdata.zi")) as f:
            tz_ver = f.readline().strip().lstrip("# ")
    except OSError:
        pass
    out = os.path.join(ROOT, "components", "hb_time", "src", "cities_table.cpp")
    with open(out, "w") as f:
        f.write("// GENERATED by tools/gen-cities.py from Natural Earth (public domain) and\n")
        f.write(f"// tzdata ({tz_ver or 'host'}) — do not edit. Pure (tests/ compiles it).\n\n")
        f.write('#include "hb_cities.h"\n\nnamespace hb::time {\n\n')
        f.write("// The cities' zones, as Zone records (region, label, IANA, POSIX): the zone\n")
        f.write("// lookup spans kZones and these (hb_zones.h).\n")
        f.write("const Zone kCityZones[] = {\n")
        for iana, px in zone_list:
            region = iana.split("/")[0]
            label = iana.split("/")[-1].replace("_", " ")
            f.write(f"    {{{c_str(region)}, {c_str(label)}, {c_str(iana)}, {c_str(px)}}},\n")
        f.write("};\nconst int kCityZoneCount = %d;\n\n" % len(zone_list))
        f.write("// Sorted by name. lat/lon in hundredths of a degree; pop = population.\n")
        f.write("const City kCities[] = {\n")
        for name, country, sl, iso, lat, lon, zi, dial, pop in rows:
            f.write(f"    {{{c_str(name)}, {c_str(country)}, {c_str(sl)}, {c_str(iso)}, {lat}, {lon}, {zi}, "
                    f"{c_str(dial)}, {pop}}},\n")
        f.write("};\nconst int kCityCount = %d;\n\n}  // namespace hb::time\n" % len(rows))
    print(f"gen-cities: {len(rows)} cities, {len(zone_list)} zones -> {out}")

    bits = rasterize(land)
    out = os.path.join(ROOT, "components", "hb_time", "src", "worldmap_table.cpp")
    with open(out, "w") as f:
        f.write("// GENERATED by tools/gen-cities.py from Natural Earth ne_50m_land (public\n")
        f.write("// domain) — do not edit. 720 x 360 equirectangular, 1 bit per pixel, MSB\n")
        f.write("// first, rows top (90 N) to bottom; set = land.\n\n")
        f.write('#include "hb_cities.h"\n\nnamespace hb::time {\n\n')
        f.write("const uint8_t kWorldMap[kMapW * kMapH / 8] = {\n")
        for i in range(0, len(bits), 24):
            f.write("    " + ", ".join(f"0x{b:02x}" for b in bits[i:i + 24]) + ",\n")
        f.write("};\n\n}  // namespace hb::time\n")
    land_px = sum(bin(b).count("1") for b in bits)
    print(f"gen-cities: map {MAP_W}x{MAP_H}, land {100 * land_px / (MAP_W * MAP_H):.1f}% -> {out}")


if __name__ == "__main__":
    main()
