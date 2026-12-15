"""
bsp_geom.py -- Read-only Kingpin/Quake2 IBSP v38 geometry & entity helper.

Extracts:
  1. Exclusion AABBs for movement-tech / trick-jump mining:
     - trigger_push (jump pads)
     - trigger_teleport (teleporters)
     - func_plat / func_train (lifts & elevators)
     - CONTENTS_LADDER (0x20000000) brushes (from LUMP_BRUSHES/LUMP_BRUSHSIDES/LUMP_PLANES)
  2. Key item & objective positions (HMG, HMG cooling mod, heavy armor, safebags, cash spawns)
     for annotating extracted trick-jump targets.
  3. Exact BSP checksum / entity-string hash matching Joybots' runtime hash if needed.
"""

from __future__ import annotations

import glob
import math
import os
import re
import struct
from typing import Dict, List, Optional, Tuple

CONTENTS_LADDER = 0x20000000

LUMP_ENTITIES = 0
LUMP_PLANES = 1
LUMP_MODELS = 13
LUMP_BRUSHES = 14
LUMP_BRUSHSIDES = 15

DEFAULT_MAP_DIRS = [
    r"C:\Games\kingpin2\main\maps",
    r"C:\Games\kingpin2\joybots\maps",
]
DEFAULT_PAK_DIRS = [
    r"C:\Games\kingpin2\main",
]

# Box tuple: (kind, min_x, min_y, min_z, max_x, max_y, max_z)
BBox = Tuple[str, float, float, float, float, float, float]


def _brush_aabb(
    planes: List[Tuple[float, float, float, float]],
    brushsides: List[int],
    firstside: int,
    numsides: int,
) -> Optional[Tuple[float, float, float, float, float, float]]:
    """Compute tight world-space AABB for a convex BSP brush from its outward-facing planes."""
    if numsides < 4:
        return None
    minx = miny = minz = -1e9
    maxx = maxy = maxz = 1e9
    # Collect axial bounds first (exact for 99% of Q2/Kingpin ladders)
    brush_planes = []
    for s in range(firstside, firstside + numsides):
        if s < 0 or s >= len(brushsides):
            return None
        pi = brushsides[s]
        if pi < 0 or pi >= len(planes):
            return None
        nx, ny, nz, dist = planes[pi]
        brush_planes.append((nx, ny, nz, dist))
        if abs(nx) > 0.999 and abs(ny) < 1e-3 and abs(nz) < 1e-3:
            if nx > 0.0:
                maxx = min(maxx, dist)
            else:
                minx = max(minx, -dist)
        elif abs(ny) > 0.999 and abs(nx) < 1e-3 and abs(nz) < 1e-3:
            if ny > 0.0:
                maxy = min(maxy, dist)
            else:
                miny = max(miny, -dist)
        elif abs(nz) > 0.999 and abs(nx) < 1e-3 and abs(ny) < 1e-3:
            if nz > 0.0:
                maxz = min(maxz, dist)
            else:
                minz = max(minz, -dist)

    if minx > -1e8 and maxx < 1e8 and miny > -1e8 and maxy < 1e8 and minz > -1e8 and maxz < 1e8:
        if minx <= maxx and miny <= maxy and minz <= maxz:
            return (minx, miny, minz, maxx, maxy, maxz)

    # Fallback: intersect plane triplets for rotated brushes
    verts: List[Tuple[float, float, float]] = []
    n = len(brush_planes)
    if n > 24:
        return None
    for i in range(n):
        a1, b1, c1, d1 = brush_planes[i]
        for j in range(i + 1, n):
            a2, b2, c2, d2 = brush_planes[j]
            for k in range(j + 1, n):
                a3, b3, c3, d3 = brush_planes[k]
                det = (
                    a1 * (b2 * c3 - c2 * b3)
                    - b1 * (a2 * c3 - c2 * a3)
                    + c1 * (a2 * b3 - b2 * a3)
                )
                if abs(det) < 1e-5:
                    continue
                x = (
                    d1 * (b2 * c3 - c2 * b3)
                    - b1 * (d2 * c3 - c2 * d3)
                    + c1 * (d2 * b3 - b2 * d3)
                ) / det
                y = (
                    a1 * (d2 * c3 - c2 * d3)
                    - d1 * (a2 * c3 - c2 * a3)
                    + c1 * (a2 * d3 - d2 * a3)
                ) / det
                z = (
                    a1 * (b2 * d3 - d2 * b3)
                    - b1 * (a2 * d3 - d2 * a3)
                    + d1 * (a2 * b3 - b2 * a3)
                ) / det
                inside = True
                for pn, py, pz, pd in brush_planes:
                    if pn * x + py * y + pz * z > pd + 0.5:
                        inside = False
                        break
                if inside:
                    verts.append((x, y, z))
    if not verts:
        return None
    xs = [v[0] for v in verts]
    ys = [v[1] for v in verts]
    zs = [v[2] for v in verts]
    return (min(xs), min(ys), min(zs), max(xs), max(ys), max(zs))


def parse_bsp_geometry(buf: bytes) -> Dict[str, object]:
    """Parse exclusion volumes and key items from an IBSP v38 buffer."""
    out: Dict[str, object] = {
        "exclusions": [],  # List[BBox]
        "items": [],       # List[Tuple[str, float, float, float]]
        "counts": {"push": 0, "teleport": 0, "lift": 0, "ladder": 0},
    }
    if len(buf) < 8 + 19 * 8 or buf[:4] != b"IBSP":
        return out

    lumps = [struct.unpack_from("<II", buf, 8 + i * 8) for i in range(19)]
    ent_ofs, ent_len = lumps[LUMP_ENTITIES]
    pl_ofs, pl_len = lumps[LUMP_PLANES]
    mod_ofs, mod_len = lumps[LUMP_MODELS]
    br_ofs, br_len = lumps[LUMP_BRUSHES]
    bs_ofs, bs_len = lumps[LUMP_BRUSHSIDES]

    if ent_ofs + ent_len > len(buf):
        return out

    # Submodels
    models: List[Tuple[Tuple[float, float, float], Tuple[float, float, float]]] = []
    if mod_ofs + mod_len <= len(buf):
        for off in range(mod_ofs, mod_ofs + mod_len, 48):
            vals = struct.unpack_from("<9f3i", buf, off)
            models.append(((vals[0], vals[1], vals[2]), (vals[3], vals[4], vals[5])))

    exclusions: List[BBox] = []
    items: List[Tuple[str, float, float, float]] = []
    counts = {"push": 0, "teleport": 0, "lift": 0, "ladder": 0}

    # Parse entity lump
    ent_text = buf[ent_ofs:ent_ofs + ent_len].decode("latin-1", errors="ignore")
    entities: List[Dict[str, str]] = []
    path_corners: Dict[str, Tuple[float, float, float]] = {}
    for blk in re.findall(r"\{([^}]*)\}", ent_text):
        kv = dict(re.findall(r'"([^"]+)"\s+"([^"]*)"', blk))
        if not kv:
            continue
        entities.append(kv)
        if kv.get("classname", "").lower() == "path_corner" and "targetname" in kv and "origin" in kv:
            try:
                px, py, pz = [float(v) for v in kv["origin"].split()[:3]]
                path_corners[kv["targetname"].lower()] = (px, py, pz)
            except Exception:
                pass

    for kv in entities:
        cls = kv.get("classname", "").lower()
        mod_str = kv.get("model", "")
        mi = -1
        if mod_str.startswith("*"):
            try:
                mi = int(mod_str[1:])
            except ValueError:
                mi = -1
        orig = (0.0, 0.0, 0.0)
        if "origin" in kv:
            try:
                ox, oy, oz = [float(v) for v in kv["origin"].split()[:3]]
                orig = (ox, oy, oz)
            except Exception:
                pass

        if cls == "trigger_push" and 0 <= mi < len(models):
            mn, mx = models[mi]
            exclusions.append((
                "push",
                mn[0] + orig[0] - 34.0, mn[1] + orig[1] - 34.0, mn[2] + orig[2] - 28.0,
                mx[0] + orig[0] + 34.0, mx[1] + orig[1] + 34.0, mx[2] + orig[2] + 40.0,
            ))
            counts["push"] += 1
        elif cls in ("trigger_teleport", "misc_teleporter") and 0 <= mi < len(models):
            mn, mx = models[mi]
            exclusions.append((
                "teleport",
                mn[0] + orig[0] - 36.0, mn[1] + orig[1] - 36.0, mn[2] + orig[2] - 28.0,
                mx[0] + orig[0] + 36.0, mx[1] + orig[1] + 36.0, mx[2] + orig[2] + 40.0,
            ))
            counts["teleport"] += 1
        elif cls == "misc_teleporter" and "origin" in kv:
            ox, oy, oz = orig
            exclusions.append(("teleport", ox - 44.0, oy - 44.0, oz - 32.0, ox + 44.0, oy + 44.0, oz + 56.0))
            counts["teleport"] += 1
        elif cls in ("func_plat", "func_train", "func_elevator") and 0 <= mi < len(models):
            mn, mx = models[mi]
            height = 0.0
            if "height" in kv:
                try:
                    height = float(kv["height"])
                except ValueError:
                    height = 0.0
            if height <= 0.0:
                height = max(128.0, (mx[2] - mn[2]) * 2.0)
            z0 = mn[2] + orig[2] - height
            z1 = mx[2] + orig[2] + height
            exclusions.append((
                "lift",
                mn[0] + orig[0] - 28.0, mn[1] + orig[1] - 28.0, z0,
                mx[0] + orig[0] + 28.0, mx[1] + orig[1] + 28.0, z1,
            ))
            counts["lift"] += 1

        # Key items for trick-jump annotation
        ikind = None
        if cls == "weapon_heavymachinegun":
            ikind = "hmg"
        elif cls == "item_hmg_cool" or "cooling" in cls:
            ikind = "cooling"
        elif cls in ("item_armor_jacket_heavy", "item_armor_helmet_heavy", "item_armor_legs_heavy") or ("armor" in cls and "heavy" in cls):
            ikind = "armor"
        elif cls == "weapon_bazooka":
            ikind = "bazooka"
        elif cls == "weapon_tommygun":
            ikind = "tommy"
        elif cls == "weapon_shotgun":
            ikind = "shotgun"
        elif cls == "dm_safebag":
            ikind = "safebag"
        elif cls == "dm_cashspawn":
            ikind = "cashspawn"
        if ikind and "origin" in kv:
            items.append((ikind, orig[0], orig[1], orig[2]))

    # Parse CONTENTS_LADDER brushes from BSP lumps
    if (
        pl_ofs + pl_len <= len(buf)
        and br_ofs + br_len <= len(buf)
        and bs_ofs + bs_len <= len(buf)
        and pl_len >= 20
        and br_len >= 12
        and bs_len >= 4
    ):
        planes: List[Tuple[float, float, float, float]] = []
        for off in range(pl_ofs, pl_ofs + pl_len, 20):
            nx, ny, nz, dist, _ptype = struct.unpack_from("<4fI", buf, off)
            planes.append((nx, ny, nz, dist))
        brushsides: List[int] = []
        for off in range(bs_ofs, bs_ofs + bs_len, 4):
            pnum, _ti = struct.unpack_from("<Hh", buf, off)
            brushsides.append(pnum)
        for off in range(br_ofs, br_ofs + br_len, 12):
            fside, nsides, contents = struct.unpack_from("<3i", buf, off)
            if contents & CONTENTS_LADDER:
                bb = _brush_aabb(planes, brushsides, fside, nsides)
                if bb:
                    exclusions.append((
                        "ladder",
                        bb[0] - 28.0, bb[1] - 28.0, bb[2] - 20.0,
                        bb[3] + 28.0, bb[4] + 28.0, bb[5] + 32.0,
                    ))
                    counts["ladder"] += 1

    out["exclusions"] = exclusions
    out["items"] = items
    out["counts"] = counts
    return out


class BspGeomIndex:
    """Lazy-cached index of Kingpin BSP exclusion boxes and key items across maps/ and pak*.pak."""

    def __init__(
        self,
        map_dirs: Optional[List[str]] = None,
        pak_dirs: Optional[List[str]] = None,
    ) -> None:
        self.map_dirs = map_dirs if map_dirs is not None else list(DEFAULT_MAP_DIRS)
        self.pak_dirs = pak_dirs if pak_dirs is not None else list(DEFAULT_PAK_DIRS)
        self._file_map: Dict[str, str] = {}
        self._pak_map: Dict[str, Tuple[str, int, int]] = {}
        self._cache: Dict[str, Dict[str, object]] = {}
        self._scan()

    def _scan(self) -> None:
        for mdir in self.map_dirs:
            if not os.path.isdir(mdir):
                continue
            for p in glob.glob(os.path.join(mdir, "*.bsp")):
                mn = os.path.splitext(os.path.basename(p))[0].lower()
                if mn not in self._file_map:
                    self._file_map[mn] = p
        for pdir in self.pak_dirs:
            if not os.path.isdir(pdir):
                continue
            for pk in sorted(glob.glob(os.path.join(pdir, "pak*.pak"))):
                try:
                    with open(pk, "rb") as f:
                        hdr = f.read(12)
                        if hdr[:4] != b"PACK":
                            continue
                        d_ofs, d_len = struct.unpack("<II", hdr[4:12])
                        f.seek(d_ofs)
                        for _ in range(d_len // 64):
                            ent = f.read(64)
                            nm = ent[:56].split(b"\x00", 1)[0].decode("latin-1", errors="ignore").lower()
                            if nm.startswith("maps/") and nm.endswith(".bsp"):
                                mn = os.path.splitext(os.path.basename(nm))[0]
                                if mn not in self._file_map and mn not in self._pak_map:
                                    fofs, flen = struct.unpack("<II", ent[56:64])
                                    self._pak_map[mn] = (pk, fofs, flen)
                except OSError:
                    pass

    def get(self, mapname: str) -> Dict[str, object]:
        mn = (mapname or "").strip().lower()
        if mn in self._cache:
            return self._cache[mn]
        raw: Optional[bytes] = None
        if mn in self._file_map:
            try:
                with open(self._file_map[mn], "rb") as f:
                    raw = f.read()
            except OSError:
                raw = None
        elif mn in self._pak_map:
            pk, fofs, flen = self._pak_map[mn]
            try:
                with open(pk, "rb") as f:
                    f.seek(fofs)
                    raw = f.read(flen)
            except OSError:
                raw = None
        info = parse_bsp_geometry(raw) if raw else {"exclusions": [], "items": [], "counts": {"push": 0, "teleport": 0, "lift": 0, "ladder": 0}}
        self._cache[mn] = info
        return info

    def point_excluded(self, mapname: str, x: float, y: float, z: float, kinds: Optional[Tuple[str, ...]] = None) -> Optional[str]:
        excls: List[BBox] = self.get(mapname)["exclusions"]  # type: ignore[assignment]
        for kind, x0, y0, z0, x1, y1, z1 in excls:
            if kinds and kind not in kinds:
                continue
            if x0 <= x <= x1 and y0 <= y <= y1 and z0 <= z <= z1:
                return kind
        return None

    def arc_excluded(
        self,
        mapname: str,
        takeoff: Tuple[float, float, float],
        apex: Tuple[float, float, float],
        land: Tuple[float, float, float],
    ) -> Optional[str]:
        """Return exclusion kind if takeoff, mid-arc, apex, or landing touches a jump pad, teleporter, lift, or ladder."""
        # Sample 5 points along takeoff -> apex -> land
        pts = [
            takeoff,
            ((takeoff[0] + apex[0]) * 0.5, (takeoff[1] + apex[1]) * 0.5, (takeoff[2] + apex[2]) * 0.5),
            apex,
            ((apex[0] + land[0]) * 0.5, (apex[1] + land[1]) * 0.5, (apex[2] + land[2]) * 0.5),
            land,
        ]
        for x, y, z in pts:
            hit = self.point_excluded(mapname, x, y, z)
            if hit:
                return hit
        return None

    def nearest_item_label(self, mapname: str, x: float, y: float, z: float, max_dist: float = 200.0) -> str:
        items: List[Tuple[str, float, float, float]] = self.get(mapname)["items"]  # type: ignore[assignment]
        best_d = max_dist
        best_lbl = ""
        for kind, ix, iy, iz in items:
            d = math.sqrt((x - ix) ** 2 + (y - iy) ** 2 + (z - iz) ** 2)
            if d < best_d:
                best_d = d
                best_lbl = kind
        return best_lbl


if __name__ == "__main__":
    idx = BspGeomIndex()
    for m in ["team_dead_things", "team_combat", "team_terra_firma_b12", "team_embm_b10", "team_stack"]:
        info = idx.get(m)
        print(f"=== {m}: counts={info['counts']} items={len(info['items'])} ===")
        for it in info["items"]:  # type: ignore[index]
            if it[0] in ("hmg", "cooling", "armor"):
                print(f"  item {it[0]:10s} @ ({it[1]:.0f}, {it[2]:.0f}, {it[3]:.0f})")
        for ex in info["exclusions"][:6]:  # type: ignore[index]
            print(f"  excl {ex[0]:10s} ({ex[1]:.0f},{ex[2]:.0f},{ex[3]:.0f})..({ex[4]:.0f},{ex[5]:.0f},{ex[6]:.0f})")
