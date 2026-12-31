#!/usr/bin/env python3
"""AEMET weather warnings for one point, as JSON for a Home Assistant command_line sensor.

Usage: aemet_warnings.py <lat> <lon> [--coast-km 5] [--lang en|es] [--all]
       (--all also lists green "no warning" entries; --lang the language of AEMET's texts, default en)

Reads AEMET's public Spain-wide CAP bundle (no API key; about 100 KB, renewed every few minutes) and keeps the
warnings whose zone contains the point, in English or Spanish. Coastal warnings (wind and waves at sea) are issued for sea
zones, which a point on land is never inside, so those count when the sea zone is within --coast-km (default 5).
Prints:
  {"level": "none|yellow|orange|red", "summary": "Orange warning: wind, Thu 12:00–21:00", "zone": "Litoral sur de
   Barcelona", "event", "description", "instruction", "onset", "expires" (of the worst warning), "warnings": [...]}
"""
import io
import json
import math
import re
import sys
import tarfile
import urllib.request
import xml.etree.ElementTree as ET
from datetime import datetime

RSS = "https://www.aemet.es/documentos_d/eltiempo/prediccion/avisos/rss/CAP_AFAE_RSS.xml"
NS = {"c": "urn:oasis:names:tc:emergency:cap:1.2"}
LEVELS = {"verde": 0, "green": 0, "amarillo": 1, "yellow": 1, "naranja": 2, "orange": 2, "rojo": 3, "red": 3}
NAMES = ["none", "yellow", "orange", "red"]
# AEMET-Meteoalerta phenomena
PHENOMENA = {"VI": "wind", "CO": "coastal", "PR": "rain", "TO": "storms", "NE": "snow", "AT": "heat", "BT": "cold",
             "NI": "fog", "AL": "avalanches", "VS": "dust", "PO": "dust", "RM": "rissaga", "IN": "fire"}


def get(url):
    req = urllib.request.Request(url, headers={"User-Agent": "tessera-aemet"})
    with urllib.request.urlopen(req, timeout=30) as r:
        return r.read()


def inside(lat, lon, polygon):
    """Ray casting; CAP polygons are "lat,lon lat,lon …"."""
    pts = [tuple(map(float, p.split(","))) for p in polygon.split()]
    hit = False
    for (y1, x1), (y2, x2) in zip(pts, pts[1:] + pts[:1]):
        if (y1 > lat) != (y2 > lat) and lon < (x2 - x1) * (lat - y1) / (y2 - y1) + x1:
            hit = not hit
    return hit


def distance_km(lat, lon, polygon):
    """Distance from the point to the polygon's outline (flat approximation, fine for a few km)."""
    pts = [tuple(map(float, p.split(","))) for p in polygon.split()]
    ky, kx = 111.2, 111.2 * math.cos(math.radians(lat))
    best = float("inf")
    for (y1, x1), (y2, x2) in zip(pts, pts[1:] + pts[:1]):
        ax, ay, bx, by = (x1 - lon) * kx, (y1 - lat) * ky, (x2 - lon) * kx, (y2 - lat) * ky
        dx, dy = bx - ax, by - ay
        t = 0 if dx == dy == 0 else max(0.0, min(1.0, -(ax * dx + ay * dy) / (dx * dx + dy * dy)))
        best = min(best, math.hypot(ax + t * dx, ay + t * dy))
    return best


def param(info, name):
    for p in info.findall("c:parameter", NS):
        if p.findtext("c:valueName", "", NS) == name:
            return p.findtext("c:value", "", NS)
    return ""


def when(onset, expires):
    """"Thu 12:00–21:00", or "Thu 12:00 – Fri 09:00" across days (times as AEMET gives them, local)."""
    try:
        a, b = datetime.fromisoformat(onset), datetime.fromisoformat(expires)
    except ValueError:
        return ""
    if a.date() == b.date():
        return f"{a:%a %H:%M}–{b:%H:%M}"
    return f"{a:%a %H:%M} – {b:%a %H:%M}"


def main():
    lat, lon = float(sys.argv[1]), float(sys.argv[2])
    show_all = "--all" in sys.argv
    coast_km = float(sys.argv[sys.argv.index("--coast-km") + 1]) if "--coast-km" in sys.argv else 5.0
    lang = sys.argv[sys.argv.index("--lang") + 1] if "--lang" in sys.argv else "en"
    link = re.search(rb"https://[^<]+\.tar\.gz", get(RSS)).group(0).decode()
    out, zone = [], ""
    with tarfile.open(fileobj=io.BytesIO(get(link)), mode="r:gz") as tar:
        for member in tar.getmembers():
            if not member.isfile():
                continue
            # One malformed file costs only its own warning: the others still come.
            try:
                root = ET.fromstring(tar.extractfile(member).read())
            except (ET.ParseError, OSError, tarfile.TarError) as e:
                print(f"skipped {member.name}: {e}", file=sys.stderr)
                continue
            infos = root.findall("c:info", NS)
            info = next((i for i in infos if i.findtext("c:language", "", NS).startswith(lang)), infos[0] if infos else None)
            if info is None:
                continue
            level = LEVELS.get(param(info, "AEMET-Meteoalerta nivel").lower(), 0)
            code = info.findtext("c:eventCode/c:value", "", NS).split(";")[0]  # "VI;Vientos"
            for area in info.findall("c:area", NS):
                # An area without a polygon, or with one that does not read, is skipped alone.
                try:
                    polygons = [p.text for p in area.findall("c:polygon", NS) if p.text and p.text.strip()]
                    if not polygons:
                        continue
                    if any(inside(lat, lon, p) for p in polygons):
                        zone = zone or area.findtext("c:areaDesc", "", NS)
                    elif not (code == "CO" and min(distance_km(lat, lon, p) for p in polygons) <= coast_km):
                        continue
                except (ValueError, ZeroDivisionError) as e:
                    print(f"skipped an area of {member.name}: {e}", file=sys.stderr)
                    continue
                if level == 0 and not show_all:
                    continue
                onset, expires = info.findtext("c:onset", "", NS), info.findtext("c:expires", "", NS)
                out.append({
                    "level": NAMES[level],
                    "phenomenon": code,
                    "name": PHENOMENA.get(code, code.lower()),
                    "event": info.findtext("c:event", "", NS),
                    "description": (info.findtext("c:description", "", NS) or "").strip(),
                    "instruction": (info.findtext("c:instruction", "", NS) or "").strip(),
                    "probability": param(info, "AEMET-Meteoalerta probabilidad"),
                    "onset": onset,
                    "expires": expires,
                    "when": when(onset, expires),
                    "zone": area.findtext("c:areaDesc", "", NS),
                })
    out.sort(key=lambda w: (-NAMES.index(w["level"]), w["onset"]))
    result = {"level": "none", "summary": "", "zone": zone, "warnings": out}
    real = [w for w in out if w["level"] != "none"]
    if real:
        top = real[0]
        more = f" (+{len(real) - 1} more)" if len(real) > 1 else ""
        result.update({
            "level": top["level"],
            "summary": f"{top['level'].capitalize()} warning: {top['name']}, {top['when']}{more}",
            "event": top["event"], "description": top["description"], "instruction": top["instruction"],
            "onset": top["onset"], "expires": top["expires"],
        })
    print(json.dumps(result, ensure_ascii=False))


if __name__ == "__main__":
    main()
