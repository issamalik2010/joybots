"""
Exact Kingpin: Life of Crime Protocol-32 (and KPX) .dm2 demo binary parser.

Derived directly from C:\\Repos\\kingpin_decomp-stevecarratt\\src\\engine\\
(client/cl_parse.c, client/cl_ents.c, client/cl_fx.c, client/cl_tent.c,
qcommon/qcommon.h, game/q_shared.h).
"""

from __future__ import annotations

import math
import re
import struct
import zlib
from dataclasses import dataclass, field
from typing import Dict, List, Optional, Tuple

# Kingpin Protocol 32 constants
PROTOCOL_VERSION = 32
PROTOCOL_KPX = 114
MAX_STATS = 32
MAX_ITEMS = 256
MAX_MODEL_PARTS = 8
MAX_MODELPART_OBJECTS = 8
UPDATE_BACKUP = 16
UPDATE_MASK = UPDATE_BACKUP - 1

# Standard Protocol-32 configstring layout
CS_NAME = 0
CS_STATUSBAR = 7
CS_SERVER_VERSION = 29
CS_MAXCLIENTS = 30
CS_MAPCHECKSUM = 31
CS_MODELS = 32
MAX_MODELS = 256
CS_SOUNDS = CS_MODELS + MAX_MODELS          # 288
MAX_SOUNDS = 384
CS_IMAGES = CS_SOUNDS + MAX_SOUNDS          # 672
MAX_IMAGES = 256
CS_MODELSKINS = CS_IMAGES + MAX_IMAGES      # 928
CS_LIGHTS = CS_MODELSKINS + MAX_MODELS      # 1184
MAX_LIGHTSTYLES = 256
CS_ITEMS = CS_LIGHTS + MAX_LIGHTSTYLES      # 1440
CS_PLAYERSKINS = CS_ITEMS + MAX_ITEMS       # 1696
MAX_CLIENTS = 256
CS_LIGHTFLARES = CS_PLAYERSKINS + MAX_CLIENTS  # 1952

# svc_ops_e
SVC_BAD = 0
SVC_MUZZLEFLASH = 1
SVC_MUZZLEFLASH2 = 2
SVC_MUZZLEFLASH3 = 3
SVC_TEMP_ENTITY = 4
SVC_LAYOUT = 5
SVC_INVENTORY = 6
SVC_HUD = 7
SVC_NOP = 8
SVC_DISCONNECT = 9
SVC_RECONNECT = 10
SVC_SOUND = 11
SVC_PRINT = 12
SVC_STUFFTEXT = 13
SVC_SERVERDATA = 14
SVC_CONFIGSTRING = 15
SVC_SPAWNBASELINE = 16
SVC_CENTERPRINT = 17
SVC_DOWNLOAD = 18
SVC_PLAYERINFO = 19
SVC_PACKETENTITIES = 20
SVC_DELTAPACKETENTITIES = 21
SVC_FRAME = 22
SVC_CONFIGSTRING_POINTER = 23
SVC_PUSHDOWNLOAD = 24
SVC_CPACKET = 25
SVC_XDOWNLOAD = 26

# Entity delta flags (Kingpin Protocol 32)
U_ORIGIN1 = 1 << 0
U_ORIGIN2 = 1 << 1
U_ANGLE2 = 1 << 2
U_ANGLE3 = 1 << 3
U_FRAME8 = 1 << 4
U_ORIGIN_BYTE = 1 << 5
U_REMOVE = 1 << 6
U_MOREBITS1 = 1 << 7
U_NUMBER16 = 1 << 8
U_ORIGIN3 = 1 << 9
U_ANGLE1 = 1 << 10
U_MODEL = 1 << 11
U_RENDERFX8 = 1 << 12
U_EVENT = 1 << 13
U_EFFECTS8 = 1 << 14
U_MOREBITS2 = 1 << 15
U_SKIN8 = 1 << 16
U_FRAME16 = 1 << 17
U_RENDERFX16 = 1 << 18
U_EFFECTS16 = 1 << 19
U_SOUND16 = 1 << 20
U_MODEL3 = 1 << 21
U_MOREBITS3 = 1 << 23
U_OLDORIGIN = 1 << 24
U_SKIN16 = 1 << 25
U_SOUND = 1 << 26
U_SOLID = 1 << 27
U_NUMPARTS = 1 << 28
U_MODELPARTS = 1 << 29
U_MODELLIGHTING = 1 << 30
U_SCALE = 1 << 31

# Playerstate delta flags (Kingpin Protocol 32)
PS_M_TYPE = 1 << 0
PS_M_ORIGIN = 1 << 1
PS_M_VELOCITY = 1 << 2
PS_M_TIME = 1 << 3
PS_M_FLAGS = 1 << 4
PS_M_GRAVITY = 1 << 5
PS_M_DELTA_ANGLES = 1 << 6
PS_VIEWOFFSET = 1 << 8
PS_VIEWANGLES = 1 << 9
PS_KICKANGLES = 1 << 10
PS_BLEND = 1 << 11
PS_FOV = 1 << 12
PS_WEAPONINDEX = 1 << 13
PS_WEAPONFRAME = 1 << 14
PS_RDFLAGS = 1 << 15

# Sound flags
SND_VOLUME = 1 << 0
SND_ATTENUATION = 1 << 1
SND_POS = 1 << 2
SND_ENT = 1 << 3
SND_OFFSET = 1 << 4
SND_OFFSET_NEG = 1 << 5
SND_INDEX16 = 1 << 6
SND_ENT32 = 1 << 7

# Print levels
PRINT_LOW = 0
PRINT_MEDIUM = 1
PRINT_HIGH = 2
PRINT_CHAT = 3

# HUD stats
STAT_HEALTH = 1
STAT_AMMO = 3
STAT_ARMOR1 = 4
STAT_ARMOR2 = 5
STAT_ARMOR3 = 6
STAT_FRAGS = 14
STAT_CASH = 16
STAT_BAGCASH = 21
STAT_DEPOSITED = 22
STAT_BAG_CASH = 24
STAT_TEAM1_SCORE = 26
STAT_TEAM2_SCORE = 27

# pmove flags
PMF_DUCKED = 1
PMF_JUMP_HELD = 2
PMF_ON_GROUND = 4

# Muzzleflash weapon IDs
MZ_NAMES = {
    1: "tommy",
    2: "shotgun",
    7: "bazooka",
    8: "grenade",
    19: "pistol",
    20: "pipe",
    21: "pipe",
    22: "pistol",
    23: "pistol",
    24: "crowbar",
    25: "crowbar",
    26: "hmg",
    27: "hmg",
}

# Temp event enum values (from q_shared.h)
TE_GUNSHOT = 0
TE_GUNSHOT_VISIBLE = 1
TE_BLOOD = 2
TE_BLASTER = 3
TE_RAILTRAIL = 4
TE_SHOTGUN = 5
TE_EXPLOSION1 = 6
TE_EXPLOSION2 = 7
TE_ROCKET_EXPLOSION = 8
TE_GRENADE_EXPLOSION = 9
TE_METAL_SPARKS = 10
TE_SPARKS = 11
TE_SPLASH = 12
TE_BUBBLETRAIL = 13
TE_SCREEN_SPARKS = 14
TE_SHIELD_SPARKS = 15
TE_BULLET_SPARKS = 16
TE_LASER_SPARKS = 17
TE_PARASITE_ATTACK = 18
TE_ROCKET_EXPLOSION_WATER = 19
TE_GRENADE_EXPLOSION_WATER = 20
TE_MEDIC_CABLE_ATTACK = 21
TE_BFG_EXPLOSION = 22
TE_BFG_BIGEXPLOSION = 23
TE_BOSSTPORT = 24
TE_BFG_LASER = 25
TE_GRAPPLE_CABLE = 26
TE_WELDING_SPARKS = 27
TE_GREENBLOOD = 28
TE_BLUEHYPERBLASTER = 29
TE_PLASMA_EXPLOSION = 30
TE_TUNNEL_SPARKS = 31
TE_SFXFIRE = 32
TE_SFXSMOKE = 33
TE_SFXFIREGO = 34
TE_SUN_FLARE = 35
TE_GUN_FLARE = 36
TE_SNOW = 37
TE_RAIN = 38
TE_LIGHT_FLARE = 39
TE_BLOOD_DRIP = 40
TE_BLOOD_SPLAT = 41
TE_BLOOD_POOL = 42
TE_SURFACE_SPRITE_ENTITY = 43
TE_BURN_TO_A_CRISP = 44
TE_CONCUSSION_EXPLOSION = 45
TE_CONCUSSION_EXPLOSION_WATER = 46
TE_EXPLOSION1B = 47
TE_IMPACT = 48
TE_EXPLOSION1C = 49
TE_SFXSTEAM = 50
TE_SFXSMOKE2 = 51
TE_IMPACT_CONCUSSION = 52
TE_ART_BURN = 53
TE_FOG_BRUSH = 54
TE_GIBS = 55
TE_CONCUSSION_EXPLOSION_BIG = 56
TE_BARMACHINGUN = 57
TE_SFXFIRET = 58


class BitReader:
    __slots__ = ("data", "pos", "end")

    def __init__(self, data: bytes, pos: int = 0, end: Optional[int] = None):
        self.data = data
        self.pos = pos
        self.end = len(data) if end is None else end

    def remaining(self) -> int:
        return self.end - self.pos

    def read_byte(self) -> int:
        if self.pos >= self.end:
            return -1
        b = self.data[self.pos]
        self.pos += 1
        return b

    def read_char(self) -> int:
        if self.pos >= self.end:
            return -1
        v = struct.unpack_from("<b", self.data, self.pos)[0]
        self.pos += 1
        return v

    def read_short(self) -> int:
        if self.pos + 2 > self.end:
            self.pos = self.end
            return 0
        v = struct.unpack_from("<h", self.data, self.pos)[0]
        self.pos += 2
        return v

    def read_ushort(self) -> int:
        if self.pos + 2 > self.end:
            self.pos = self.end
            return 0
        v = struct.unpack_from("<H", self.data, self.pos)[0]
        self.pos += 2
        return v

    def read_long(self) -> int:
        if self.pos + 4 > self.end:
            self.pos = self.end
            return 0
        v = struct.unpack_from("<i", self.data, self.pos)[0]
        self.pos += 4
        return v

    def read_ulong(self) -> int:
        if self.pos + 4 > self.end:
            self.pos = self.end
            return 0
        v = struct.unpack_from("<I", self.data, self.pos)[0]
        self.pos += 4
        return v

    def read_coord(self, is_kpx: bool = False) -> float:
        if is_kpx:
            return self.read_long() * 0.125
        return self.read_short() * 0.125

    def read_pos(self, is_kpx: bool = False) -> Tuple[float, float, float]:
        return (
            self.read_coord(is_kpx),
            self.read_coord(is_kpx),
            self.read_coord(is_kpx),
        )

    def read_angle(self) -> float:
        return self.read_char() * (360.0 / 256.0)

    def read_angle16(self) -> float:
        return self.read_short() * (360.0 / 65536.0)

    def read_string(self) -> str:
        start = self.pos
        nul = self.data.find(b"\x00", start, self.end)
        if nul == -1:
            raw = self.data[start : self.end]
            self.pos = self.end
        else:
            raw = self.data[start:nul]
            self.pos = nul + 1
        # Strip high bit (Quake2/Kingpin colored console bytes) cleanly
        cleaned = bytes((b & 0x7F) if b >= 128 else b for b in raw)
        return cleaned.decode("latin1", errors="ignore")

    def skip(self, n: int) -> None:
        self.pos = min(self.end, self.pos + max(0, n))


@dataclass
class EntityState:
    number: int = 0
    origin: Tuple[float, float, float] = (0.0, 0.0, 0.0)
    angles: Tuple[float, float, float] = (0.0, 0.0, 0.0)
    frame: int = 0
    modelindex: int = 0
    skinnum: int = 0
    effects: int = 0
    renderfx: int = 0
    renderfx2: int = 0
    solid: int = 0
    event: int = 0
    weapon_model: int = 0

    def copy(self) -> "EntityState":
        return EntityState(
            number=self.number,
            origin=self.origin,
            angles=self.angles,
            frame=self.frame,
            modelindex=self.modelindex,
            skinnum=self.skinnum,
            effects=self.effects,
            renderfx=self.renderfx,
            renderfx2=self.renderfx2,
            solid=self.solid,
            event=self.event,
            weapon_model=self.weapon_model,
        )


@dataclass
class PlayerState:
    pm_type: int = 0
    origin: Tuple[float, float, float] = (0.0, 0.0, 0.0)
    velocity: Tuple[float, float, float] = (0.0, 0.0, 0.0)
    pm_flags: int = 0
    viewoffset_z: float = 22.0
    viewangles: Tuple[float, float, float] = (0.0, 0.0, 0.0)
    gunindex: int = 0
    gunframe: int = 0
    stats: Dict[int, int] = field(default_factory=dict)

    def copy(self) -> "PlayerState":
        return PlayerState(
            pm_type=self.pm_type,
            origin=self.origin,
            velocity=self.velocity,
            pm_flags=self.pm_flags,
            viewoffset_z=self.viewoffset_z,
            viewangles=self.viewangles,
            gunindex=self.gunindex,
            gunframe=self.gunframe,
            stats=dict(self.stats),
        )


@dataclass
class DemoMatch:
    """One map/round segment inside a .dm2 file (demos can span multiple map changes)."""
    mapname: str = ""
    levelname: str = ""
    gamedir: str = ""
    mode: str = "deathmatch"  # "bagman", "deathmatch", "hitmen", "other"
    fps: int = 10
    playernum: int = -1
    duration_sec: float = 0.0
    frames_parsed: int = 0
    parse_errors: int = 0

    # slot (0..maxclients-1) -> (name, skin_str)
    players: Dict[int, Tuple[str, str]] = field(default_factory=dict)
    # all observed player skins per name (e.g. team switches)
    player_skins_seen: Dict[str, List[str]] = field(default_factory=dict)

    # Global parsed events: (time_sec, type, dict)
    events: List[Tuple[float, str, dict]] = field(default_factory=list)
    # Chat messages: (time_sec, speaker, text)
    chats: List[Tuple[float, str, str]] = field(default_factory=list)

    # POV player telemetry summaries (only populated for the recorder / playernum)
    pov_name: str = ""
    pov_samples: int = 0
    pov_speeds: List[float] = field(default_factory=list)
    pov_yaw_rates: List[float] = field(default_factory=list)
    pov_pitch_vals: List[float] = field(default_factory=list)
    pov_duck_frames: int = 0
    pov_air_frames: int = 0
    pov_jump_events: int = 0
    pov_strafe_reversals: int = 0
    pov_low_hp_retreat_samples: int = 0
    pov_low_hp_fight_samples: int = 0
    pov_cash_at_fire: List[int] = field(default_factory=list)

    # Per-player PVS spatial & combat telemetry keyed by raw player name
    # name -> dict of counters/lists
    pvs_stats: Dict[str, dict] = field(default_factory=dict)


# Obituary patterns from MonkeyMod p_client.c (exact strings!)
KILL_PATTERNS = [
    (re.compile(r"^(.+?) was maimed by (.+?)'s H\.M\.G\.?$"), "hmg"),
    (re.compile(r"^(.+?) bows to (.+?)'s Tommygun\.?$"), "tommy"),
    (re.compile(r"^(.+?) accepted (.+?)'s load\.?$"), "shotgun"),
    (re.compile(r"^(.+?) was busted by (.+?)'s cap\.?$"), "pistol"),
    (re.compile(r"^(.+?) was silenced by (.+?)\.?$"), "pistol"),
    (re.compile(r"^(.+?) was minced by (.+?)'s rocket\.?$"), "bazooka"),
    (re.compile(r"^(.+?) couldn't escape (.+?)'s blast\.?$"), "bazooka"),
    (re.compile(r"^(.+?) roasted in (.+?)'s torch\.?$"), "flamethrower"),
    (re.compile(r"^(.+?) fumbled (.+?)'s grenade\.?$"), "grenade"),
    (re.compile(r"^(.+?) was mortally wounded by (.+?)'s shrapnel\.?$"), "grenade"),
    (re.compile(r"^(.+?) was mashed by (.+?)\.?$"), "pipe"),
    (re.compile(r"^(.+?) was severely dented by (.+?)\.?$"), "crowbar"),
    (re.compile(r"^(.+?) was blown up by (.+?)\.?$"), "barrel"),
    (re.compile(r"^(.+?) couldn't co-exist with (.+?)\.?$"), "telefrag"),
]

SUICIDE_SUFFIXES = [
    ("blew himself up.", "bazooka"),
    ("blew herself up.", "bazooka"),
    ("blew itself up.", "bazooka"),
    ("tripped on his own grenade.", "grenade"),
    ("tripped on her own grenade.", "grenade"),
    ("tripped on its own grenade.", "grenade"),
    ("roasted himself.", "flamethrower"),
    ("roasted herself.", "flamethrower"),
    ("roasted itself.", "flamethrower"),
    ("stayed in the safe too long.", "safecamper"),
    ("cratered.", "fall"),
    ("was squished.", "crush"),
    ("sank like a rock.", "water"),
    ("melted.", "slime"),
    ("does a back flip into the lava.", "lava"),
    ("tried to put the pin back in.", "grenade"),
    ("was in the wrong place.", "hurt"),
    ("was electrocuted.", "electric"),
    ("suicided.", "suicide"),
    ("killed himself.", "suicide"),
    ("killed herself.", "suicide"),
]

RE_DEPOSIT = re.compile(r"^(.+?) deposited \$(\d+)\.?$")
RE_STOLE = re.compile(r"^(.+?) stole \$(\d+) from (.+?)'s safe!?$")
RE_ENTERED = re.compile(r"^(.+?) entered the game\.?$")
RE_JOINED = re.compile(r"^(.+?) joined (.+?)\.?$")
RE_CHAT_COLON = re.compile(r"^\(?([^:]{1,20})\)?:\s*(.+)$")


def _angle_diff(a: float, b: float) -> float:
    d = (a - b + 180.0) % 360.0 - 180.0
    return d


def _ensure_pvs_bucket(match: DemoMatch, name: str) -> dict:
    b = match.pvs_stats.get(name)
    if b is None:
        b = {
            "samples": 0,
            "air_samples": 0,
            "duck_samples": 0,
            "speed_sum": 0.0,
            "speed_n": 0,
            "muzzle_flashes": {},       # weapon -> count
            "burst_gaps": [],           # seconds between flashes
            "engage_dists": {},         # weapon -> list[float] (capped)
            "zone_cells": {},           # (cx, cy) -> count
            "last_flash_t": -999.0,
            "last_pos": None,
            "last_t": -999.0,
            "last_z_vel": 0.0,
            "jump_count": 0,
        }
        match.pvs_stats[name] = b
    return b


class KingpinDemoParser:
    def __init__(self) -> None:
        self.matches: List[DemoMatch] = []
        self.cur: Optional[DemoMatch] = None
        self.protocol: int = PROTOCOL_VERSION
        self.is_kpx: bool = False
        self.cs_models = CS_MODELS
        self.cs_sounds = CS_SOUNDS
        self.cs_images = CS_IMAGES
        self.cs_modelskins = CS_MODELSKINS
        self.cs_playerskins = CS_PLAYERSKINS
        self.max_models = MAX_MODELS
        self.max_clients = MAX_CLIENTS
        self.refresh_prepped = False

        self.configstrings: Dict[int, str] = {}
        self.baselines: Dict[int, EntityState] = {}
        self.frames_ring: Dict[int, Tuple[int, PlayerState, Dict[int, EntityState]]] = {}
        self.cur_entities: Dict[int, EntityState] = {}
        self.cur_ps: PlayerState = PlayerState()
        self.cur_time: float = 0.0
        self.first_frame_num: int = -1
        self.last_frame_num: int = -1
        self.snap_dt: float = 0.1

        # POV kinematics previous state
        self._prev_pov_t: float = -1.0
        self._prev_pov_yaw: float = 0.0
        self._prev_pov_vel: Tuple[float, float, float] = (0.0, 0.0, 0.0)
        self._prev_pov_side: float = 0.0
        self._prev_pov_on_ground: bool = True
        self._last_pov_fire_t: float = -99.0

    def _finish_match(self) -> None:
        if self.cur is not None:
            if self.first_frame_num >= 0 and self.last_frame_num >= self.first_frame_num:
                self.cur.duration_sec = (self.last_frame_num - self.first_frame_num) * self.snap_dt
            if self.cur.playernum >= 0 and self.cur.playernum in self.cur.players:
                self.cur.pov_name = self.cur.players[self.cur.playernum][0]
            # Finalize mode classification
            sb = self.configstrings.get(CS_STATUSBAR, "").lower()
            has_bm_events = any(ev[1] in ("deposit", "steal") for ev in self.cur.events)
            has_hook_sound = any("hook" in v.lower() for k, v in self.configstrings.items() if k >= self.cs_sounds and k < self.cs_sounds + 384)
            if "bagcash" in sb or "ca$h" in sb or has_bm_events:
                self.cur.mode = "bagman"
            elif has_hook_sound or "hitmen" in self.cur.gamedir.lower():
                self.cur.mode = "hitmen"
            elif "frags" in sb or self.cur.frames_parsed > 0:
                self.cur.mode = "deathmatch"
            self.matches.append(self.cur)
            self.cur = None

    def parse_file(self, path: str) -> List[DemoMatch]:
        with open(path, "rb") as f:
            raw = f.read()
        pos = 0
        total = len(raw)
        while pos + 4 <= total:
            msglen = struct.unpack_from("<i", raw, pos)[0]
            pos += 4
            if msglen == 0:
                continue
            if msglen < 0 or pos + msglen > total:
                break
            pkt = BitReader(raw, pos, pos + msglen)
            pos += msglen
            try:
                self._parse_messages(pkt, depth=0)
            except Exception:
                if self.cur is not None:
                    self.cur.parse_errors += 1
        self._finish_match()
        return self.matches

    def _parse_messages(self, r: BitReader, depth: int) -> None:
        while r.remaining() > 0:
            cmd = r.read_byte()
            if cmd < 0:
                break
            if cmd == SVC_NOP:
                continue
            elif cmd == SVC_HUD:
                continue
            elif cmd == SVC_DISCONNECT:
                self._finish_match()
                break
            elif cmd == SVC_RECONNECT:
                self._finish_match()
                continue
            elif cmd == SVC_PRINT:
                level = r.read_byte()
                text = r.read_string()
                self._handle_print(level, text)
            elif cmd == SVC_CENTERPRINT:
                _ = r.read_string()
            elif cmd == SVC_STUFFTEXT:
                s = r.read_string()
                # Detect MH patch / kpded2 40 FPS update rate ("\x7fp upd 40 1")
                m = re.search(r"p upd\s+(\d+)", s)
                if m and self.cur is not None:
                    fps = int(m.group(1))
                    if 10 <= fps <= 125:
                        self.cur.fps = fps
                        self.snap_dt = 1.0 / float(fps)
            elif cmd == SVC_SERVERDATA:
                self._parse_serverdata(r)
            elif cmd == SVC_CONFIGSTRING:
                self._parse_configstring(r)
            elif cmd == SVC_CONFIGSTRING_POINTER:
                _ = r.read_long()
            elif cmd == SVC_SPAWNBASELINE:
                self._parse_baseline(r)
            elif cmd == SVC_SOUND:
                self._parse_sound(r)
            elif cmd == SVC_TEMP_ENTITY:
                self._parse_tent(r)
            elif cmd == SVC_MUZZLEFLASH:
                self._parse_muzzleflash(r)
            elif cmd == SVC_MUZZLEFLASH2:
                _ = r.read_ushort()
                _ = r.read_byte()
            elif cmd == SVC_MUZZLEFLASH3:
                _ = r.read_ushort()
                _ = r.read_byte()
            elif cmd == SVC_INVENTORY:
                r.skip(MAX_ITEMS * 2)
            elif cmd == SVC_LAYOUT:
                _ = r.read_string()
            elif cmd == SVC_DOWNLOAD:
                size = r.read_short()
                _ = r.read_byte()
                if size > 0:
                    r.skip(size)
            elif cmd == SVC_PUSHDOWNLOAD:
                # rare in demos (CL_WriteDemoMessage strips downloads); skip safely
                break
            elif cmd == SVC_XDOWNLOAD:
                break
            elif cmd == SVC_CPACKET:
                clen = r.read_ushort() if self.is_kpx else r.read_short()
                if clen <= 0 or clen > r.remaining() or depth > 1:
                    break
                comp = r.data[r.pos : r.pos + clen]
                r.skip(clen)
                decomp = None
                for wb in (-15, 15):
                    try:
                        decomp = zlib.decompress(comp, wb)
                        break
                    except zlib.error:
                        continue
                if decomp:
                    self._parse_messages(BitReader(decomp), depth=depth + 1)
            elif cmd == SVC_FRAME:
                self._parse_frame(r)
            else:
                if self.cur is not None:
                    self.cur.parse_errors += 1
                break

    def _parse_serverdata(self, r: BitReader) -> None:
        self._finish_match()
        proto = r.read_long()
        self.protocol = proto
        self.is_kpx = (proto == PROTOCOL_KPX)
        if self.is_kpx:
            # Skip KPX caps struct (read from kpx_proto.h if ever needed)
            # Standard archived demos are protocol 32.
            return
        self.cs_models = CS_MODELS
        self.cs_sounds = CS_SOUNDS
        self.cs_images = CS_IMAGES
        self.cs_modelskins = CS_MODELSKINS
        self.cs_playerskins = CS_PLAYERSKINS
        self.max_models = MAX_MODELS
        self.max_clients = MAX_CLIENTS
        self.refresh_prepped = False
        self.configstrings.clear()
        self.baselines.clear()
        self.frames_ring.clear()
        self.cur_entities.clear()
        self.cur_ps = PlayerState()
        self.first_frame_num = -1
        self.last_frame_num = -1
        self.snap_dt = 0.1
        self.cur_time = 0.0
        self._prev_pov_t = -1.0

        _servercount = r.read_long()
        _attract = r.read_byte()
        gamedir = r.read_string()
        playernum = r.read_short()
        levelname = r.read_string()

        self.cur = DemoMatch(
            levelname=levelname,
            gamedir=gamedir,
            playernum=playernum,
        )

    def _parse_configstring(self, r: BitReader) -> None:
        idx = r.read_ushort()
        s = r.read_string()
        self.configstrings[idx] = s
        if self.refresh_prepped and self.cs_modelskins <= idx < self.cs_modelskins + self.max_models:
            # Kingpin quirk in CL_UpdateConfigString: extra byte when refresh_prepped!
            _ = r.read_byte()
        if self.cur is None:
            return
        if idx == self.cs_models + 1 and s.startswith("maps/"):
            m = s[5:]
            if m.endswith(".bsp"):
                m = m[:-4]
            self.cur.mapname = m.lower()
        elif self.cs_playerskins <= idx < self.cs_playerskins + self.max_clients:
            slot = idx - self.cs_playerskins
            if "\\" in s:
                name, skin = s.split("\\", 1)
                name = name.strip()
                skin = skin.strip()
                if name:
                    self.cur.players[slot] = (name, skin)
                    lst = self.cur.player_skins_seen.setdefault(name, [])
                    if skin and skin not in lst:
                        lst.append(skin)
            elif not s:
                self.cur.players.pop(slot, None)

    def _parse_entity_bits(self, r: BitReader) -> Tuple[int, int]:
        total = r.read_byte()
        if total < 0:
            return 0, 0
        if total & U_MOREBITS1:
            total |= r.read_byte() << 8
        if total & U_MOREBITS2:
            total |= r.read_byte() << 16
        if total & U_MOREBITS3:
            total |= r.read_byte() << 24
        if total & U_NUMBER16:
            num = r.read_ushort()
        else:
            num = r.read_byte()
        return num, total

    def _parse_delta_entity(self, r: BitReader, old: EntityState, num: int, bits: int) -> EntityState:
        to = old.copy()
        to.number = num
        kpx = self.is_kpx

        if bits & U_MODEL:
            to.modelindex = r.read_ushort() if kpx else r.read_byte()
        if bits & U_NUMPARTS:
            _ = r.read_byte()
        if bits & U_MODELPARTS:
            partmask = r.read_byte()
            for i in range(MAX_MODEL_PARTS):
                if not (partmask & (1 << i)):
                    continue
                submask = r.read_byte()
                if submask & 1:
                    mi = r.read_ushort() if kpx else r.read_byte()
                    if i == 3:
                        to.weapon_model = mi
                if submask & 2:
                    _ = r.read_byte()
                if submask & 4:
                    skinmask = r.read_byte()
                    for j in range(MAX_MODELPART_OBJECTS):
                        if skinmask & (1 << j):
                            _ = r.read_byte()
        if bits & U_MODEL3:
            to.weapon_model = r.read_ushort() if kpx else r.read_byte()

        if bits & U_FRAME8:
            to.frame = r.read_byte()
        if bits & U_FRAME16:
            to.frame = r.read_short()

        if (bits & U_SKIN8) and (bits & U_SKIN16):
            to.skinnum = r.read_long()
        elif bits & U_SKIN8:
            to.skinnum = r.read_byte()
        elif bits & U_SKIN16:
            to.skinnum = r.read_short()

        ef_mask = bits & (U_EFFECTS8 | U_EFFECTS16)
        if ef_mask == (U_EFFECTS8 | U_EFFECTS16):
            to.effects = r.read_long()
        elif bits & U_EFFECTS8:
            to.effects = r.read_byte()
        elif bits & U_EFFECTS16:
            to.effects = r.read_short()

        rf_mask = bits & (U_RENDERFX8 | U_RENDERFX16)
        if rf_mask == (U_RENDERFX8 | U_RENDERFX16):
            to.renderfx = r.read_long()
            to.renderfx2 = r.read_long()
        elif bits & U_RENDERFX8:
            to.renderfx = r.read_byte()
            to.renderfx2 = r.read_byte()
        elif bits & U_RENDERFX16:
            to.renderfx = r.read_short()
            to.renderfx2 = r.read_short()

        ox, oy, oz = to.origin
        if bits & U_ORIGIN_BYTE:
            if bits & U_ORIGIN1:
                ox = old.origin[0] + (r.read_byte() - 128) * 0.25
            if bits & U_ORIGIN2:
                oy = old.origin[1] + (r.read_byte() - 128) * 0.25
            if bits & U_ORIGIN3:
                oz = old.origin[2] + (r.read_byte() - 128) * 0.25
        else:
            if bits & U_ORIGIN1:
                ox = r.read_coord(kpx)
            if bits & U_ORIGIN2:
                oy = r.read_coord(kpx)
            if bits & U_ORIGIN3:
                oz = r.read_coord(kpx)
        to.origin = (ox, oy, oz)

        ax, ay, az = to.angles
        if bits & U_ANGLE1:
            ax = r.read_angle()
        if bits & U_ANGLE2:
            ay = r.read_angle()
        if bits & U_ANGLE3:
            az = r.read_angle()
        to.angles = (ax, ay, az)

        if bits & U_OLDORIGIN:
            _ = r.read_pos(kpx)
        if bits & U_SOUND:
            _ = r.read_byte()
        if bits & U_SOUND16:
            _ = r.read_ushort()
        if bits & U_EVENT:
            to.event = r.read_byte()
        else:
            to.event = 0
        if bits & U_SOLID:
            to.solid = r.read_short()
        if bits & U_SCALE:
            _ = r.read_byte()
        if bits & U_MODELLIGHTING:
            if kpx:
                cnt = r.read_byte()
                r.skip(cnt * 2)
            else:
                _ = r.read_long()
        return to

    def _parse_baseline(self, r: BitReader) -> None:
        num, bits = self._parse_entity_bits(r)
        if num > 0:
            self.baselines[num] = self._parse_delta_entity(r, EntityState(), num, bits)

    def _parse_sound(self, r: BitReader) -> None:
        flags = r.read_byte()
        if flags & SND_INDEX16:
            _ = r.read_ushort()
        else:
            _ = r.read_byte()
        if flags & SND_VOLUME:
            _ = r.read_byte()
        if flags & SND_ATTENUATION:
            _ = r.read_byte()
        if flags & SND_OFFSET:
            _ = r.read_byte()
        elif flags & SND_OFFSET_NEG:
            _ = r.read_byte()
        if flags & SND_ENT:
            if flags & SND_ENT32:
                _ = r.read_long()
            else:
                _ = r.read_ushort()
        if flags & SND_POS:
            _ = r.read_pos(self.is_kpx)

    def _parse_muzzleflash(self, r: BitReader) -> None:
        ent = r.read_ushort()
        weapon = r.read_byte() & ~128
        if self.cur is None:
            return
        wname = MZ_NAMES.get(weapon)
        if not wname:
            return
        slot = ent - 1
        if slot == self.cur.playernum:
            self._last_pov_fire_t = self.cur_time
            cash = self.cur_ps.stats.get(STAT_CASH, 0) + self.cur_ps.stats.get(STAT_BAGCASH, 0)
            if len(self.cur.pov_cash_at_fire) < 4000:
                self.cur.pov_cash_at_fire.append(cash)
        if slot in self.cur.players:
            pname = self.cur.players[slot][0]
            b = _ensure_pvs_bucket(self.cur, pname)
            b["muzzle_flashes"][wname] = b["muzzle_flashes"].get(wname, 0) + 1
            dt = self.cur_time - b["last_flash_t"]
            if 0.01 < dt < 2.5 and len(b["burst_gaps"]) < 1000:
                b["burst_gaps"].append(dt)
            b["last_flash_t"] = self.cur_time

            # Estimate engagement distance to nearest other visible player in frame
            pe = self.cur_entities.get(ent)
            if pe is not None:
                best_d = 99999.0
                for other_slot in self.cur.players:
                    if other_slot == slot:
                        continue
                    oe = self.cur_entities.get(other_slot + 1)
                    if oe is not None:
                        dx = oe.origin[0] - pe.origin[0]
                        dy = oe.origin[1] - pe.origin[1]
                        dz = oe.origin[2] - pe.origin[2]
                        d = math.sqrt(dx * dx + dy * dy + dz * dz)
                        if 16.0 < d < best_d:
                            best_d = d
                # Also check POV player if different
                if slot != self.cur.playernum and self.cur.playernum >= 0:
                    dx = self.cur_ps.origin[0] - pe.origin[0]
                    dy = self.cur_ps.origin[1] - pe.origin[1]
                    dz = self.cur_ps.origin[2] - pe.origin[2]
                    d = math.sqrt(dx * dx + dy * dy + dz * dz)
                    if 16.0 < d < best_d:
                        best_d = d
                if 20.0 < best_d < 3200.0:
                    dlist = b["engage_dists"].setdefault(wname, [])
                    if len(dlist) < 400:
                        dlist.append(best_d)

    def _parse_tent(self, r: BitReader) -> None:
        t = r.read_byte()
        kpx = self.is_kpx
        pos_bytes = 12 if kpx else 6

        if t in (TE_GUNSHOT, TE_GUNSHOT_VISIBLE, TE_SPARKS, TE_BULLET_SPARKS,
                 TE_IMPACT, TE_IMPACT_CONCUSSION, TE_SCREEN_SPARKS, TE_SHIELD_SPARKS,
                 TE_SHOTGUN, TE_METAL_SPARKS, TE_BLOOD_POOL, TE_BLASTER,
                 TE_BLUEHYPERBLASTER, TE_GREENBLOOD):
            r.skip(pos_bytes + 1)  # pos + dir
        elif t == TE_BLOOD:
            r.skip(pos_bytes + 1)  # pos + cnt
        elif t in (TE_EXPLOSION2, TE_GRENADE_EXPLOSION, TE_GRENADE_EXPLOSION_WATER,
                   TE_PLASMA_EXPLOSION, TE_BURN_TO_A_CRISP, TE_ROCKET_EXPLOSION,
                   TE_ROCKET_EXPLOSION_WATER, TE_BFG_EXPLOSION, TE_BFG_BIGEXPLOSION,
                   TE_BOSSTPORT):
            r.skip(pos_bytes)
        elif t in (TE_EXPLOSION1, TE_EXPLOSION1B, TE_EXPLOSION1C):
            r.skip(pos_bytes + 1 + 2)  # pos + dir + cnt + r
        elif t in (TE_CONCUSSION_EXPLOSION, TE_CONCUSSION_EXPLOSION_WATER,
                   TE_CONCUSSION_EXPLOSION_BIG):
            r.skip(pos_bytes + 1 + 1)  # pos + dir + cnt
        elif t in (TE_SPLASH, TE_LASER_SPARKS, TE_WELDING_SPARKS, TE_TUNNEL_SPARKS):
            r.skip(1 + pos_bytes + 1 + 1)  # cnt + pos + dir + r
        elif t == TE_RAILTRAIL:
            r.skip(pos_bytes * 2 + 1)  # pos + pos2 + dir
        elif t in (TE_BUBBLETRAIL, TE_FOG_BRUSH, TE_BFG_LASER):
            r.skip(pos_bytes * 2)
        elif t in (TE_PARASITE_ATTACK, TE_MEDIC_CABLE_ATTACK):
            r.skip(2 + pos_bytes * 2)
        elif t == TE_GRAPPLE_CABLE:
            r.skip(2 + pos_bytes * 3)
        elif t == TE_GIBS:
            r.skip(pos_bytes + 1 + 4)  # pos + dir + 4 bytes
        elif t == TE_SFXFIRE or t == TE_SFXFIRET or t == TE_SFXSMOKE:
            r.skip(pos_bytes + 2)
        elif t == TE_SFXFIREGO:
            r.skip(pos_bytes + 1)
        elif t == TE_SFXSMOKE2:
            r.skip(pos_bytes * 2 + 4)
        elif t == TE_SFXSTEAM:
            r.skip(pos_bytes + 1 + 5)
        elif t == TE_SURFACE_SPRITE_ENTITY:
            r.skip(3 + pos_bytes + 2)
        elif t == TE_ART_BURN:
            r.skip(pos_bytes + 2 + 4)
        elif t == TE_SNOW:
            r.skip(pos_bytes + 8)
        elif t == TE_RAIN:
            r.skip(pos_bytes + 10)
        elif t in (TE_BLOOD_DRIP, TE_BLOOD_SPLAT):
            pass
        else:
            raise ValueError(f"Unknown TE type {t}")

    def _parse_playerstate(self, r: BitReader, old_ps: Optional[PlayerState]) -> PlayerState:
        ps = old_ps.copy() if old_ps is not None else PlayerState()
        kpx = self.is_kpx
        flags = r.read_ushort()

        if flags & PS_M_TYPE:
            ps.pm_type = r.read_byte()
        if flags & PS_M_ORIGIN:
            if kpx:
                ps.origin = (r.read_long() * 0.125, r.read_long() * 0.125, r.read_long() * 0.125)
            else:
                ps.origin = (r.read_short() * 0.125, r.read_short() * 0.125, r.read_short() * 0.125)
        if flags & PS_M_VELOCITY:
            if kpx:
                ps.velocity = (r.read_long() * 0.125, r.read_long() * 0.125, r.read_long() * 0.125)
            else:
                ps.velocity = (r.read_short() * 0.125, r.read_short() * 0.125, r.read_short() * 0.125)
        if flags & PS_M_TIME:
            _ = r.read_byte()
        if flags & PS_M_FLAGS:
            ps.pm_flags = r.read_byte()
        if flags & PS_M_GRAVITY:
            _ = r.read_short()
        if flags & PS_M_DELTA_ANGLES:
            r.skip(6)

        if flags & PS_VIEWOFFSET:
            _ = r.read_char()
            _ = r.read_char()
            ps.viewoffset_z = r.read_angle16()
        if flags & PS_VIEWANGLES:
            ps.viewangles = (r.read_angle16(), r.read_angle16(), r.read_angle16())
        if flags & PS_KICKANGLES:
            r.skip(3)
        if flags & PS_WEAPONINDEX:
            ps.gunindex = r.read_ushort() if kpx else r.read_byte()
            partbits = r.read_byte()
            for i in range(MAX_MODEL_PARTS):
                if not (partbits & (1 << i)):
                    continue
                subbits = r.read_byte()
                if subbits & 1:
                    _ = r.read_ushort() if kpx else r.read_byte()
                if subbits & 2:
                    _ = r.read_byte()
                if subbits & 4:
                    objbits = r.read_byte()
                    for j in range(MAX_MODELPART_OBJECTS):
                        if objbits & (1 << j):
                            _ = r.read_byte()
        if flags & PS_WEAPONFRAME:
            ps.gunframe = r.read_ushort() if kpx else r.read_byte()
            r.skip(6)
        if flags & PS_BLEND:
            r.skip(4)
        if flags & PS_FOV:
            _ = r.read_byte()
        if flags & PS_RDFLAGS:
            _ = r.read_byte()

        statbits = r.read_ulong()
        for i in range(MAX_STATS):
            if statbits & (1 << i):
                ps.stats[i] = r.read_short()
        return ps

    def _parse_packet_entities(self, r: BitReader, old_ents: Optional[Dict[int, EntityState]]) -> Dict[int, EntityState]:
        new_ents: Dict[int, EntityState] = {}
        old_sorted = sorted(old_ents.keys()) if old_ents else []
        old_idx = 0
        n_old = len(old_sorted)
        oldnum = old_sorted[0] if n_old > 0 else 0x7FFFFFFF

        while r.remaining() > 0:
            newnum, bits = self._parse_entity_bits(r)
            if newnum == 0:
                break
            while oldnum < newnum:
                new_ents[oldnum] = old_ents[oldnum].copy()
                old_idx += 1
                oldnum = old_sorted[old_idx] if old_idx < n_old else 0x7FFFFFFF
            if bits & U_REMOVE:
                if oldnum == newnum:
                    old_idx += 1
                    oldnum = old_sorted[old_idx] if old_idx < n_old else 0x7FFFFFFF
                continue
            if oldnum == newnum:
                new_ents[newnum] = self._parse_delta_entity(r, old_ents[oldnum], newnum, bits)
                old_idx += 1
                oldnum = old_sorted[old_idx] if old_idx < n_old else 0x7FFFFFFF
            else:
                base = self.baselines.get(newnum, EntityState())
                new_ents[newnum] = self._parse_delta_entity(r, base, newnum, bits)

        while old_idx < n_old:
            k = old_sorted[old_idx]
            new_ents[k] = old_ents[k].copy()
            old_idx += 1
        return new_ents

    def _parse_frame(self, r: BitReader) -> None:
        serverframe = r.read_long()
        deltaframe = r.read_long()
        if self.protocol != 26:
            _suppress = r.read_byte()
        arealen = r.read_byte()
        r.skip(arealen)

        old_ps = None
        old_ents = None
        if deltaframe > 0:
            slot = self.frames_ring.get(deltaframe & UPDATE_MASK)
            if slot is not None and slot[0] == deltaframe:
                old_ps = slot[1]
                old_ents = slot[2]

        cmd = r.read_byte()
        if cmd != SVC_PLAYERINFO:
            raise ValueError(f"Expected svc_playerinfo, got {cmd}")
        ps = self._parse_playerstate(r, old_ps)

        cmd = r.read_byte()
        if cmd != SVC_PACKETENTITIES:
            raise ValueError(f"Expected svc_packetentities, got {cmd}")
        ents = self._parse_packet_entities(r, old_ents)

        self.frames_ring[serverframe & UPDATE_MASK] = (serverframe, ps, ents)
        self.cur_ps = ps
        self.cur_entities = ents
        self.refresh_prepped = True

        if self.cur is None:
            return
        if self.first_frame_num < 0:
            self.first_frame_num = serverframe
        self.last_frame_num = serverframe
        self.cur_time = (serverframe - self.first_frame_num) * self.snap_dt
        self.cur.frames_parsed += 1

        self._sample_frame_telemetry(ps, ents)

    def _sample_frame_telemetry(self, ps: PlayerState, ents: Dict[int, EntityState]) -> None:
        m = self.cur
        if m is None:
            return
        # Sample POV telemetry (downsample to ~10 Hz if 40 Hz to keep lists compact)
        dt_pov = self.cur_time - self._prev_pov_t
        if dt_pov >= 0.08 or self._prev_pov_t < 0:
            hp = ps.stats.get(STAT_HEALTH, 100)
            if ps.pm_type == 0 and hp > 0:  # PM_NORMAL and alive
                vx, vy, vz = ps.velocity
                spd = math.hypot(vx, vy)
                m.pov_samples += 1
                if len(m.pov_speeds) < 6000:
                    m.pov_speeds.append(spd)
                pitch, yaw, _ = ps.viewangles
                if len(m.pov_pitch_vals) < 6000:
                    m.pov_pitch_vals.append(pitch)
                if self._prev_pov_t >= 0 and 0.02 <= dt_pov <= 0.5:
                    dyaw = abs(_angle_diff(yaw, self._prev_pov_yaw)) / dt_pov
                    if dyaw < 1200.0 and len(m.pov_yaw_rates) < 6000:
                        m.pov_yaw_rates.append(dyaw)
                    # Lateral strafe reversal detection
                    rad = math.radians(yaw)
                    rx, ry = math.sin(rad), -math.cos(rad)
                    side_v = vx * rx + vy * ry
                    if abs(side_v) > 80.0 and abs(self._prev_pov_side) > 80.0 and (side_v * self._prev_pov_side) < 0:
                        m.pov_strafe_reversals += 1
                    if abs(side_v) > 50.0:
                        self._prev_pov_side = side_v
                if ps.pm_flags & PMF_DUCKED:
                    m.pov_duck_frames += 1
                on_ground = bool(ps.pm_flags & PMF_ON_GROUND)
                if not on_ground:
                    m.pov_air_frames += 1
                if self._prev_pov_on_ground and not on_ground and vz > 140.0:
                    m.pov_jump_events += 1
                self._prev_pov_on_ground = on_ground
                if hp < 45:
                    if (self.cur_time - self._last_pov_fire_t) < 0.6:
                        m.pov_low_hp_fight_samples += 1
                    else:
                        m.pov_low_hp_retreat_samples += 1
                # Also record POV zone cell
                if m.playernum in m.players:
                    pname = m.players[m.playernum][0]
                    b = _ensure_pvs_bucket(m, pname)
                    cell = (int(ps.origin[0] // 256), int(ps.origin[1] // 256))
                    b["zone_cells"][cell] = b["zone_cells"].get(cell, 0) + 1
                self._prev_pov_yaw = yaw
                self._prev_pov_vel = ps.velocity
            self._prev_pov_t = self.cur_time

        # Sample other visible players (throttled to every ~0.2s per player)
        for slot, (pname, _skin) in m.players.items():
            if slot == m.playernum:
                continue
            es = ents.get(slot + 1)
            if es is None:
                continue
            b = _ensure_pvs_bucket(m, pname)
            dt = self.cur_time - b["last_t"]
            if dt < 0.18:
                continue
            b["samples"] += 1
            cell = (int(es.origin[0] // 256), int(es.origin[1] // 256))
            b["zone_cells"][cell] = b["zone_cells"].get(cell, 0) + 1
            if b["last_pos"] is not None and 0.15 <= dt <= 0.6:
                dx = es.origin[0] - b["last_pos"][0]
                dy = es.origin[1] - b["last_pos"][1]
                dz = es.origin[2] - b["last_pos"][2]
                spd = math.hypot(dx, dy) / dt
                vz = dz / dt
                if spd < 650.0:
                    b["speed_sum"] += spd
                    b["speed_n"] += 1
                if vz > 110.0 and b["last_z_vel"] <= 40.0:
                    b["jump_count"] += 1
                if abs(vz) > 70.0:
                    b["air_samples"] += 1
                b["last_z_vel"] = vz
            # Kingpin crouch animation frames are typically in 135..172 (m_player.h FRAME_crstnd01..crpain)
            if 135 <= es.frame <= 172:
                b["duck_samples"] += 1
            b["last_pos"] = es.origin
            b["last_t"] = self.cur_time

    def _handle_print(self, level: int, text: str) -> None:
        if self.cur is None or not text:
            return
        for raw_line in text.splitlines():
            line = raw_line.strip()
            if not line:
                continue
            if level == PRINT_CHAT:
                # Chat messages in Kingpin often start with ':' in raw stream or "Name: msg" / "(Name): msg"
                if line.startswith(":"):
                    line = line[1:].strip()
                m = RE_CHAT_COLON.match(line)
                if m:
                    speaker = m.group(1).strip()
                    msg = m.group(2).strip()
                    if speaker and msg:
                        self.cur.chats.append((self.cur_time, speaker, msg))
                continue

            # Bagman cash deposit / safe steal
            md = RE_DEPOSIT.match(line)
            if md:
                self.cur.events.append((self.cur_time, "deposit", {
                    "player": md.group(1).strip(),
                    "amount": int(md.group(2)),
                }))
                continue
            ms = RE_STOLE.match(line)
            if ms:
                self.cur.events.append((self.cur_time, "steal", {
                    "player": ms.group(1).strip(),
                    "amount": int(ms.group(2)),
                    "victim_team": ms.group(3).strip(),
                }))
                continue

            # Kill obituaries
            matched_kill = False
            for pat, weap in KILL_PATTERNS:
                mk = pat.match(line)
                if mk:
                    self.cur.events.append((self.cur_time, "kill", {
                        "victim": mk.group(1).strip(),
                        "attacker": mk.group(2).strip(),
                        "weapon": weap,
                    }))
                    matched_kill = True
                    break
            if matched_kill:
                continue

            # Suicides
            matched_sui = False
            for suf, cause in SUICIDE_SUFFIXES:
                if line.endswith(" " + suf):
                    victim = line[: -(len(suf) + 1)].strip()
                    if victim:
                        self.cur.events.append((self.cur_time, "suicide", {
                            "victim": victim,
                            "cause": cause,
                        }))
                        matched_sui = True
                        break
            if matched_sui:
                continue

            me = RE_ENTERED.match(line)
            if me:
                self.cur.events.append((self.cur_time, "enter", {"player": me.group(1).strip()}))
                continue


def parse_demo(path: str) -> List[DemoMatch]:
    return KingpinDemoParser().parse_file(path)
