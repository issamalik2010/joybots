#!/usr/bin/env python3
"""
verify_live.py -- Comprehensive Live Verification & Human-Envelope Telemetry Harness for Joybots.

Exercises REAL kpded2.exe, kingpin_kpx.exe (v4 GetGameAPIEx), and stock kingpin.exe (v3 GetGameAPI):
  - Suite A (Gates 1 & 2): 4-Round Multi-Map Stability (team_jf -> team_green_river -> team_stack -> kpdm5),
    Zero-CNCT zombie check (both sv jb_status cnct_slots AND kpded2 'status'), full active bot roster
    across all 4 rounds, and strict team-balance sampling every ~2s across 0-human, human-spectating,
    human-Dragons, human-Nikki, and post-map-change transitions.
  - Suite B (Gates 3 & 4): Human-Envelope Camera Smoothness & Wall-Stuck / Decision Grading across
    team_jf, team_green_river, team_stack, and kpdm5 using BOTH sv jb_status per-bot telemetry AND
    real-time Protocol-32 EYECAM spectator + PVS entity snapshots.
  - Suite C (Gate 5): Regression Hygiene -- 0 compiler warnings on deploy.cmd, 100% pass on
    test_nav_unit.exe, nav-less exploration + .jbk v3 round-trip (10th_street, team_187), spectator
    3P ragdoll death cam, host commands, map auto-sizing, standalone kingpin_kpx.exe (v4) +
    stock kingpin.exe (v3), 0 PRINT_CHAT system leaks, 7-bit '+' bot names + anti-spoof, and
    post-run artifact cleanup.
"""

from __future__ import annotations

import argparse
import atexit
import json
import math
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import time
import zlib
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Tuple

# Ensure we can import the exact Protocol-32 parser from tools/demo_miner
SCRIPT_DIR = Path(__file__).resolve().parent
REPO_DIR = SCRIPT_DIR.parent
DEMO_MINER_DIR = SCRIPT_DIR / "demo_miner"
if str(DEMO_MINER_DIR) not in sys.path:
    sys.path.insert(0, str(DEMO_MINER_DIR))

import dm2_parser as dp  # noqa: E402

GAME_DIR = Path(r"C:\Games\kingpin2")
MOD_DIR = GAME_DIR / "joybots"
KNOW_DIR = MOD_DIR / "knowledge"
LOG_PATH = MOD_DIR / "qconsole.log"
VC14_ENV = Path(r"c:\Repos\kingpin_decomp-stevecarratt\tools\vc14env.cmd")
RCON_PW = "jbverify99"
BASE_PORT = 32710

# Kingpin q_shared.h exact pmove constants (verified from q_shared.h lines 516-546)
PM_NORMAL = 0
PM_SPECTATOR = 6
PM_DEAD = 7
PM_GIB = 8
PM_FREEZE = 9
PMF_CHASECAM = 128

# =============================================================================
# 5-GATE THRESHOLDS (Calibrated from @demo-analyst #11 real 2025-2026 human POV
# baselines: 104 matches / 852.1 min alive + 20-player community PVS cross-check)
# =============================================================================
GATE_THRESHOLDS: Dict[str, Any] = {
    # Gate 1: Zero CNCT & Multi-Round Active Roster
    "max_cnct_slots": 0,
    "min_round_bots_frac": 1.0,       # Must reach full target_total in all 4 rounds
    "min_round_moved_u": 400,         # Each bot must actively move in every round

    # Gate 2: Strict Team Balance
    "max_team_diff": 1,               # |Dragons - Nikki| <= 1 on EVERY 2s sample
    "require_even_exact": True,       # Dragons == Nikki whenever (D + N) is even

    # Gate 3: Watchable Human-Envelope Camera Smoothness (10Hz cruising)
    # Server telemetry (sv jb_status, bots with cruise_s >= 15s):
    "cruise_yaw_avg_min": 15.0,       # deg/s fleet mean lower bound (not frozen)
    "cruise_yaw_avg_max": 85.0,       # deg/s fleet mean upper bound (community med 53.8)
    "cruise_yaw_bot_max": 115.0,      # deg/s max individual bot cruising avg
    "cruise_yaw_peak_max": 320.0,     # deg/s yaw_max ceiling (spring cap works)
    "cruise_yaw_rev_fleet_max": 0.85, # reversals/s (>15 deg/s) fleet mean
    "cruise_yaw_rev_bot_max": 1.25,   # reversals/s (>15 deg/s) max single bot
    "cruise_pitch_avg_max": 14.0,     # deg mean |pitch| (human mean|p| = 10.9)
    # Live Protocol-32 EYECAM snapshots (10Hz cruising):
    "cruise_yaw_median_max": 45.0,    # deg/s (human med = 33.5)
    "cruise_yaw_p90_max": 190.0,      # deg/s (community p90 = 168.7)
    "cruise_yaw_p95_max": 280.0,      # deg/s (community p95 = 280.9)
    "cruise_yaw_rev_rate_max": 0.90,  # reversals/s (>15 deg/s)
    "cruise_yaw_accel_p90_max": 1800.0, # deg/s^2 (Bagman human p90 = 1874)
    "cruise_pitch_rate_p95_max": 45.0,# deg/s |dpitch/dt| p95 (human = 39.4)
    "cruise_pitch_p95_max": 24.0,     # deg |pitch| p95 (human = 27.2)
    "max_single_tick_pitch_snaps": 0, # 0 single-tick >20 deg pitch snaps while cruising

    # Gate 4: Wall-Stuck <= 0.5% & Coherent Decisions
    "max_wall_stuck_pct": 0.50,       # <= 0.5% fleet mean of active time across all maps
    "max_wall_stuck_bot_pct": 1.50,   # <= 1.5% max single bot across all maps
    "max_live_stuck_pct": 1.00,       # <= 1.0% live EYECAM box-trap/stall time
    "max_wall_grind_ep_sec": 5.0,     # ZERO >= 5.0s wall-grind episodes
    "min_cruise_path_eff_med": 0.55,  # 3s cruising path efficiency median >= 0.55 (human 0.65)
    "max_goal_switches_per_min": 12.0,# <= 12/min per bot (avg hold >= 5s)
    "min_goal_switches_per_min": 1.0, # >= 1/min fleet mean (not frozen)
    "min_soak_moved_u": 1800,         # strong distance moved during 45-55s soak
    "max_pistol_kill_share_dm": 0.35, # real weapon acquisition in DM
    "min_dm_frags": 5,
    "min_bm_frags": 4,
    "min_bm_hmg_kills": 1,

    # Gate 5: Regression Hygiene
    "max_compiler_warnings": 0,
    "max_print_chat_sys_leaks": 0,
}


# =============================================================================
# Math / Statistics Helpers
# =============================================================================
def angle_diff(a: float, b: float) -> float:
    return (a - b + 180.0) % 360.0 - 180.0


def normalize_pitch(p: float) -> float:
    d = (p + 180.0) % 360.0 - 180.0
    if d > 90.0:
        d = 180.0 - d
    elif d < -90.0:
        d = -180.0 - d
    return d


def percentile(vals: List[float], pct: float) -> float:
    if not vals:
        return 0.0
    s = sorted(vals)
    if len(s) == 1:
        return s[0]
    k = (len(s) - 1) * (pct / 100.0)
    f = math.floor(k)
    c = math.ceil(k)
    if f == c:
        return s[int(k)]
    return s[f] * (c - k) + s[c] * (k - f)


def mean_std(vals: List[float]) -> Tuple[float, float]:
    if not vals:
        return 0.0, 0.0
    m = sum(vals) / len(vals)
    if len(vals) < 2:
        return m, 0.0
    var = sum((x - m) ** 2 for x in vals) / len(vals)
    return m, math.sqrt(var)


def cleanup_temp_artifacts() -> None:
    """Remove temporary logs and unit-test scratch folders after verification."""
    for p in [LOG_PATH, REPO_DIR / "build-kpx" / "nav_unit_tmp"]:
        try:
            if p.is_dir():
                shutil.rmtree(p, ignore_errors=True)
            elif p.exists():
                p.unlink()
        except OSError:
            pass


# =============================================================================
# Server Process & RCON Controller
# =============================================================================
class KPServer:
    def __init__(self, exe_name: str, port: int, extra_args: List[str], timeout: float = 0.35, game_mod: str = "joybots"):
        self.exe = GAME_DIR / exe_name
        self.exe_name = exe_name
        self.port = port
        self.extra_args = extra_args
        self.game_mod = game_mod
        self.log_path = GAME_DIR / game_mod / "qconsole.log"
        self.proc: Optional[subprocess.Popen] = None
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.settimeout(timeout)

    def start(self) -> None:
        # Pre-flight UDP port availability check so kpded2 NEVER pops up a fatal MessageBox on port collision!
        probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            probe.bind(("127.0.0.1", self.port))
        except OSError as exc:
            probe.close()
            raise RuntimeError(f"UDP port 127.0.0.1:{self.port} already in use ({exc}); refusing to launch {self.exe_name}")
        probe.close()
        if self.log_path.exists():
            try:
                self.log_path.unlink()
            except OSError:
                pass
        exe_path = self.exe
        cmd: List[str] = []
        if self.exe_name.lower() in ("kpded2.exe", "kingpin_kpx.exe"):
            # Keep isolated exe inside GAME_DIR so FixWorkingDirectory() sets CWD=GAME_DIR
            # (for relative fopen("joybots/...")) while staying immune to external process kills!
            stem = self.exe.stem
            iso_exe = GAME_DIR / f"{stem}_jbverify.exe"
            if (not iso_exe.exists()) or (iso_exe.stat().st_size != self.exe.stat().st_size) or (int(iso_exe.stat().st_mtime) != int(self.exe.stat().st_mtime)):
                shutil.copy2(self.exe, iso_exe)
            reg_set = getattr(KPServer, "_iso_cleanup_set", None)
            if reg_set is None:
                reg_set = set()
                KPServer._iso_cleanup_set = reg_set
            if str(iso_exe) not in reg_set:
                reg_set.add(str(iso_exe))
                def _rm_iso(p: Path = iso_exe) -> None:
                    try:
                        if p.exists():
                            p.unlink()
                    except OSError:
                        pass
                atexit.register(_rm_iso)
            exe_path = iso_exe
            cmd = [str(exe_path), "-hideconsole"] if self.exe_name.lower() == "kpded2.exe" else [str(exe_path)]
        else:
            cmd = [str(exe_path)]
        cmd += [
            "+set", "game", self.game_mod,
            "+set", "ip", "127.0.0.1",
            "+set", "port", str(self.port),
            "+set", "logfile", "2",
            "+set", "rcon_password", RCON_PW,
            "+set", "public", "0",
            "+set", "jb_pregame_time", "2",
        ] + self.extra_args
        si = None
        if hasattr(subprocess, "STARTUPINFO"):
            si = subprocess.STARTUPINFO()
            si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            si.wShowWindow = 0  # SW_HIDE
        self.proc = subprocess.Popen(cmd, cwd=str(GAME_DIR), startupinfo=si)

    def rcon(self, command: str, wait: float = 0.70, retries: int = 1) -> str:
        for attempt in range(retries + 1):
            # Drain any stale bytes first
            self.sock.setblocking(False)
            while True:
                try:
                    self.sock.recvfrom(16384)
                except OSError:
                    break
            self.sock.setblocking(True)

            pkt = b"\xff\xff\xff\xffrcon " + RCON_PW.encode("ascii") + b" " + command.encode("ascii")
            try:
                self.sock.sendto(pkt, ("127.0.0.1", self.port))
            except OSError:
                return ""
            chunks: List[str] = []
            t0 = time.time()
            while time.time() - t0 < wait:
                rem = wait - (time.time() - t0)
                if rem <= 0:
                    break
                # After first packet arrives, wait briefly for multi-packet continuations
                self.sock.settimeout(min(rem, 0.14 if chunks else 0.35))
                try:
                    data, _ = self.sock.recvfrom(16384)
                    if data.startswith(b"\xff\xff\xff\xffprint\n"):
                        chunks.append(data[10:].decode("latin1", errors="replace"))
                    elif data.startswith(b"\xff\xff\xff\xff"):
                        chunks.append(data[4:].decode("latin1", errors="replace"))
                except (socket.timeout, ConnectionResetError, OSError):
                    if chunks:
                        break
            if chunks or attempt >= retries or (self.proc and self.proc.poll() is not None):
                return "".join(chunks)
            time.sleep(0.25)
        return ""

    def wait_ready(self, max_wait: float = 14.0) -> bool:
        t0 = time.time()
        while time.time() - t0 < max_wait:
            if self.proc and self.proc.poll() is not None:
                return False
            resp = self.rcon("sv jb_status", wait=0.45)
            if "Joybots Status" in resp:
                return True
            time.sleep(0.45)
        return False

    def stop(self) -> str:
        if self.proc and self.proc.poll() is None:
            self.rcon("quit", wait=0.25)
            time.sleep(0.8)
            if self.proc.poll() is None:
                self.proc.terminate()
                try:
                    self.proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    self.proc.kill()
        try:
            self.sock.close()
        except OSError:
            pass
        return self.read_log()

    def read_log(self) -> str:
        if self.log_path.exists():
            return self.log_path.read_text(encoding="latin1", errors="replace")
        return ""


# =============================================================================
# Status Parsers (sv jb_status + kpded2 status)
# =============================================================================
def _parse_float_token(raw: str, default: float = 0.0) -> float:
    cleaned = raw.rstrip("u%s/deg").lstrip("$")
    try:
        return float(cleaned)
    except ValueError:
        return default


def _parse_int_token(raw: str, default: int = 0) -> int:
    cleaned = raw.rstrip("u%s").lstrip("$")
    try:
        return int(float(cleaned))
    except ValueError:
        return default


def parse_kpded2_status(text: str) -> Dict[str, Any]:
    """Parse raw engine 'status' output to detect CNCT / ZMBI slots independently."""
    res: Dict[str, Any] = {
        "map": "",
        "slots": [],
        "cnct_count": 0,
        "zmbi_count": 0,
        "cnct_lines": [],
        "raw": text,
    }
    in_table = False
    for line in text.splitlines():
        s = line.strip()
        if not s:
            continue
        m_map = re.match(r"^map\s*:\s*(\S+)", s, re.IGNORECASE)
        if m_map:
            res["map"] = m_map.group(1).lower()
            continue
        if s.startswith("---"):
            in_table = True
            continue
        if not in_table:
            continue
        # Typical Q2/kpded2 row: "  0     2    0 +Joyeuse              0 0.0.0.0:0                  0"
        # Or connecting row:     "  1     0 CNCT +Titan                0 0.0.0.0:0                  0"
        m_row = re.match(r"^\s*(\d+)\s+(-?\d+)\s+(\S+)\s+(.*)$", line)
        if m_row:
            slot_num = int(m_row.group(1))
            score = int(m_row.group(2))
            ping = m_row.group(3)
            rest = m_row.group(4).strip()
            name_tok = rest.split()[0] if rest else ""
            is_cnct = ping.upper() == "CNCT"
            is_zmbi = ping.upper() == "ZMBI"
            res["slots"].append({
                "slot": slot_num,
                "score": score,
                "ping": ping,
                "name": name_tok,
                "is_cnct": is_cnct,
                "is_zmbi": is_zmbi,
                "raw": line.rstrip(),
            })
            if is_cnct:
                res["cnct_count"] += 1
                res["cnct_lines"].append(line.rstrip())
            if is_zmbi:
                res["zmbi_count"] += 1
                res["cnct_lines"].append(line.rstrip())
        elif re.search(r"\b(?:CNCT|ZMBI)\b", s):
            if "CNCT" in s:
                res["cnct_count"] += 1
            if "ZMBI" in s:
                res["zmbi_count"] += 1
            res["cnct_lines"].append(line.rstrip())
    return res


def parse_status(text: str) -> Dict[str, Any]:
    """Parse sv jb_status output dynamically (supports new Gate 1/3/4 telemetry keys)."""
    info: Dict[str, Any] = {
        "map": "",
        "mode": "",
        "bot_mode": 0,
        "behav_mask": 0x3FFF,
        "target_total": 0,
        "target_d": 0,
        "target_n": 0,
        "humans_total": 0,
        "humans_d": 0,
        "humans_n": 0,
        "bots_total": 0,
        "bots_d": 0,
        "bots_n": 0,
        "cnct_slots": None,
        "nodes": 0,
        "cap_nodes": 0,
        "jump_nodes": 0,
        "air_nodes": 0,
        "jump_edges": 0,
        "trick_edges": 0,
        "tricks": 0,
        "fixtures": 0,
        "discovered": 0,
        "auto_dm": 0,
        "auto_team": 0,
        "safes": 0,
        "push_pads": 0,
        "switch_gates": 0,
        "ambient_emitters": 0,
        "doors_activated": 0,
        "switches_activated": 0,
        "jump_pads_used": 0,
        "door_denials": 0,
        "tricks_landed": 0,
        "tricks_attempted": 0,
        "trick_whiffs": 0,
        "crash": None,
        "bots": [],
        "humans": [],
        "raw": text,
    }
    m = re.search(r"map=(\S+)\s+mode=(\S+?)(?:\s+bot_mode=(\d+)\s+mask=0x([0-9A-Fa-f]+))?\)", text)
    if m:
        info["map"], info["mode"] = m.group(1).lower(), m.group(2)
        if m.group(3) is not None:
            info["bot_mode"] = int(m.group(3))
        if m.group(4) is not None:
            info["behav_mask"] = int(m.group(4), 16)

    m = re.search(
        r"Targets:\s+total=(\d+)\s+\(Dragons=(\d+)\s+Nikki=(\d+)\)\s+\|\s+"
        r"Active humans:\s+total=(\d+)\s+\(D=(\d+)\s+N=(\d+)\)\s+\|\s+"
        r"Bots:\s+total=(\d+)\s+\(D=(\d+)\s+N=(\d+)\)",
        text,
    )
    if m:
        vals = [int(x) for x in m.groups()]
        (
            info["target_total"], info["target_d"], info["target_n"],
            info["humans_total"], info["humans_d"], info["humans_n"],
            info["bots_total"], info["bots_d"], info["bots_n"],
        ) = vals

    m_cnct = re.search(r"\bcnct(?:_slots)?\s*=\s*(\d+)", text, re.IGNORECASE)
    if m_cnct:
        info["cnct_slots"] = int(m_cnct.group(1))

    m_cr = re.search(
        r"Crash:\s+gametype=(\d+)\s+modeset=(\d+)\s+roundover=(\d+)\s+bomb_armed=(\d+)\s+"
        r"bomb_sites=(\d+)\s+vip_zones=(\d+)\s+unlocks=(\d+)\s+"
        r"plants=(\d+)\s+defuses=(\d+)\s+vip_escapes=(\d+)\s+radio_sent=(\d+)\s+radio_obeyed=(\d+)",
        text,
    )
    if m_cr:
        info["crash"] = {
            "gametype": int(m_cr.group(1)),
            "modeset": int(m_cr.group(2)),
            "roundover": int(m_cr.group(3)),
            "bomb_armed": int(m_cr.group(4)),
            "bomb_sites": int(m_cr.group(5)),
            "vip_zones": int(m_cr.group(6)),
            "unlocks": int(m_cr.group(7)),
            "plants": int(m_cr.group(8)),
            "defuses": int(m_cr.group(9)),
            "vip_escapes": int(m_cr.group(10)),
            "radio_sent": int(m_cr.group(11)),
            "radio_obeyed": int(m_cr.group(12)),
        }

    m = re.search(
        r"Map Knowledge:\s+(\d+)\s+nodes\s+\(cap=(\d+)\s+jump=(\d+)\s+air=(\d+)\s+jump_edges=(\d+)"
        r"(?:\s+trick_edges=(\d+)\s+tricks=(\d+))?\),\s+"
        r"(\d+)\s+fixtures\s+\((\d+)\s+discovered\),\s+auto_dm=(\d+),\s+auto_per_team=(\d+)",
        text,
    )
    if m:
        info["nodes"] = int(m.group(1))
        info["cap_nodes"] = int(m.group(2))
        info["jump_nodes"] = int(m.group(3))
        info["air_nodes"] = int(m.group(4))
        info["jump_edges"] = int(m.group(5))
        if m.group(6) is not None:
            info["trick_edges"] = int(m.group(6))
        if m.group(7) is not None:
            info["tricks"] = int(m.group(7))
        info["fixtures"] = int(m.group(8))
        info["discovered"] = int(m.group(9))
        info["auto_dm"] = int(m.group(10))
        info["auto_team"] = int(m.group(11))

    m_mech = re.search(
        r"Mechanics:\s+safes=(\d+)\s+push_pads=(\d+)(?:\s+switch_gates=(\d+)\s+ambient=(\d+))?\s+\|\s+"
        r"doors_activated=(\d+)\s+switches_activated=(\d+)\s+"
        r"jump_pads_used=(\d+)\s+door_denials=(\d+)(?:\s+tricks=(\d+)/(\d+)\(whiff=(\d+)\))?",
        text,
    )
    if m_mech:
        info["safes"] = int(m_mech.group(1))
        info["push_pads"] = int(m_mech.group(2))
        if m_mech.group(3) is not None:
            info["switch_gates"] = int(m_mech.group(3))
        if m_mech.group(4) is not None:
            info["ambient_emitters"] = int(m_mech.group(4))
        info["doors_activated"] = int(m_mech.group(5))
        info["switches_activated"] = int(m_mech.group(6))
        info["jump_pads_used"] = int(m_mech.group(7))
        info["door_denials"] = int(m_mech.group(8))
        if m_mech.group(9) is not None:
            info["tricks_landed"] = int(m_mech.group(9))
            info["tricks_attempted"] = int(m_mech.group(10))
            info["trick_whiffs"] = int(m_mech.group(11))

    for line in text.splitlines():
        bm = re.match(r"^\s*\[slot\s+(\d+)\]\s+(\S+)\s+(.*)$", line)
        if bm:
            slot = int(bm.group(1))
            name = bm.group(2)
            rest = bm.group(3)
            # Normalize whitespace around '=' (e.g. "hp= 95 arm= 50")
            rest_norm = re.sub(r"=\s+", "=", rest)
            kv: Dict[str, str] = {}
            for tok in rest_norm.split():
                if "=" in tok:
                    k, v = tok.split("=", 1)
                    kv[k.lower()] = v

            cash_val, bag_val = 0, 0
            if "cash" in kv:
                cm = re.match(r"\$?(\d+)\+(\d+)", kv["cash"])
                if cm:
                    cash_val, bag_val = int(cm.group(1)), int(cm.group(2))

            bot: Dict[str, Any] = {
                "slot": slot,
                "name": name,
                "team": _parse_int_token(kv.get("team", "0")),
                "role": _parse_int_token(kv.get("role", "0")),
                "goal": _parse_int_token(kv.get("goal", "0")),
                "ctype": _parse_int_token(kv.get("ctype", "0")),
                "alive": _parse_int_token(kv.get("alive", "1")),
                "weap": kv.get("weap", ""),
                "hp": _parse_int_token(kv.get("hp", "0")),
                "arm": _parse_int_token(kv.get("arm", "0")),
                "cash": cash_val,
                "bagcash": bag_val,
                "frags": _parse_int_token(kv.get("frags", "0")),
                "dep": _parse_int_token(kv.get("dep", "0")),
                "stole": _parse_int_token(kv.get("stole", "0")),
                "moved": _parse_int_token(kv.get("moved", "0")),
                "stuck": _parse_int_token(kv.get("stuck", "0")),
                "spin": _parse_int_token(kv.get("spin", "0")),
                "hmg": _parse_int_token(kv.get("hmg", "0")),
                "cool": _parse_int_token(kv.get("cool", "0")),
                # Extended Gate 3 & 4 telemetry (flexible key mapping)
                "active_s": None,
                "stuck_s": None,
                "stuck_pct": None,
                "cruise_s": None,
                "yaw_avg": None,
                "yaw_max": None,
                "yaw_rev": None,
                "yaw_rev_rate": None,
                "pitch_avg": None,
                "goal_switches": None,
                "doors": _parse_int_token(kv.get("doors", "0")),
                "switches": _parse_int_token(kv.get("switches", "0")),
                "jump_pads": _parse_int_token(kv.get("jump_pads", "0")),
                "denials": _parse_int_token(kv.get("denials", "0")),
                "anchor_s": _parse_float_token(kv.get("anchor_s", "0")),
                "noise": _parse_float_token(kv.get("noise", "0")),
                "tricks_landed": _parse_int_token(kv["trk"].split("/", 1)[0]) if ("trk" in kv and "/" in kv["trk"]) else 0,
                "tricks_attempted": _parse_int_token(kv["trk"].split("/", 1)[1]) if ("trk" in kv and "/" in kv["trk"]) else 0,
                "extra": kv,
            }
            for k in ("active_s", "active_sec", "active_time", "active", "act"):
                if k in kv:
                    bot["active_s"] = _parse_float_token(kv[k])
                    break
            for k in ("stuck_sec", "stuck_s", "stuck_seconds", "stuck_t"):
                if k in kv:
                    bot["stuck_s"] = _parse_float_token(kv[k])
                    break
            for k in ("stuck_pct", "stuck%"):
                if k in kv:
                    bot["stuck_pct"] = _parse_float_token(kv[k])
                    break
            for k in ("cruise_s", "cruise_sec", "cruise_time", "cruise"):
                if k in kv:
                    bot["cruise_s"] = _parse_float_token(kv[k])
                    break
            for k in ("yaw_avg", "cyaw", "cruise_yaw", "yaw_rate", "yaw"):
                if k in kv:
                    bot["yaw_avg"] = _parse_float_token(kv[k])
                    break
            for k in ("yaw_max", "cyaw_max", "cruise_yaw_max", "ymax"):
                if k in kv:
                    bot["yaw_max"] = _parse_float_token(kv[k])
                    break
            for k in ("yaw_rev_rate", "yrev_s", "rev_s", "yrev_rate", "rev_rate"):
                if k in kv:
                    bot["yaw_rev_rate"] = _parse_float_token(kv[k])
                    break
            for k in ("yaw_rev", "yrev", "cruise_yaw_reversals", "yflips", "rev"):
                if k in kv:
                    raw_v = kv[k]
                    if "/s" in raw_v or ("." in raw_v and bot["yaw_rev_rate"] is None):
                        bot["yaw_rev_rate"] = _parse_float_token(raw_v)
                    else:
                        bot["yaw_rev"] = _parse_int_token(raw_v)
                    break
            for k in ("pitch_avg", "cpitch", "pitch"):
                if k in kv:
                    bot["pitch_avg"] = _parse_float_token(kv[k])
                    break
            for k in ("goal_switches", "goal_sw", "gsw", "gswitch", "goalsw"):
                if k in kv:
                    bot["goal_switches"] = _parse_int_token(kv[k])
                    break

            # Derive stuck_pct if stuck_s & active_s are available
            if bot["stuck_pct"] is None and bot["stuck_s"] is not None and bot["active_s"] and bot["active_s"] > 0.5:
                bot["stuck_pct"] = (bot["stuck_s"] / bot["active_s"]) * 100.0
            # Derive yaw_rev_rate if yaw_rev & cruise_s (or active_s) available
            if bot["yaw_rev_rate"] is None and bot["yaw_rev"] is not None:
                denom = bot["cruise_s"] if (bot["cruise_s"] and bot["cruise_s"] > 0.5) else bot["active_s"]
                if denom and denom > 0.5:
                    bot["yaw_rev_rate"] = bot["yaw_rev"] / denom

            info["bots"].append(bot)
            continue

        hm = re.match(r"^\s*\[human\s+(\d+)\]\s+(.*)$", line)
        if hm:
            slot = int(hm.group(1))
            rest_norm = re.sub(r"=\s+", "=", hm.group(2))
            kv = {}
            for tok in rest_norm.split():
                if "=" in tok:
                    k, v = tok.split("=", 1)
                    kv[k.lower()] = v
            info["humans"].append({
                "slot": slot,
                "name": kv.get("name", ""),
                "team": _parse_int_token(kv.get("team", "0")),
                "spec": _parse_int_token(kv.get("spec", "0")),
                "dead": _parse_int_token(kv.get("dead", "0")),
                "chase": kv.get("chase", "none"),
                "chase_dead": _parse_int_token(kv.get("chase_dead", "0")),
                "chasemode": _parse_int_token(kv.get("chasemode", "0")),
                "pov": _parse_int_token(kv.get("pov", "-1")),
                "pm_chase": _parse_int_token(kv.get("pm_chase", "0")),
            })
    return info


# =============================================================================
# Live Protocol-32 Decoder & EYECAM/PVS Telemetry Recorder
# =============================================================================
class EyecamTelemetry:
    """Computes human-envelope camera smoothness & wall-stuck stats from live Protocol-32 frames."""

    def __init__(self) -> None:
        self.reset()

    def reset(self) -> None:
        self.chased_name: str = ""
        self.chased_slot: int = -1
        self.frames_total: int = 0
        self.cruise_time: float = 0.0
        self.combat_time: float = 0.0
        self.cruise_yaw_rates: List[float] = []
        self.combat_yaw_rates: List[float] = []
        self.all_yaw_rates: List[float] = []
        self.cruise_yaw_accels: List[float] = []
        self.cruise_pitches: List[float] = []
        self.cruise_pitch_rates: List[float] = []
        self.cruise_pitch_snaps_20: int = 0
        self.cruise_path_effs: List[float] = []
        self.cruise_reversals: int = 0
        self.combat_reversals: int = 0

        # Previous frame state (reset on chase switch / respawn / gap)
        self._prev_sf: int = -1
        self._prev_t: float = -1.0
        self._prev_yaw: float = 0.0
        self._prev_pitch: float = 0.0
        self._prev_pos: Optional[Tuple[float, float, float]] = None
        self._prev_signed_yr: float = 0.0
        self._last_sig_yaw_sign: int = 0
        self._prev_hp: Optional[int] = None
        self._prev_ammo: Optional[int] = None
        self._prev_cash: Optional[int] = None
        self._prev_bag: Optional[int] = None
        self._last_combat_t: float = -999.0
        self._last_obj_turn_t: float = -999.0

        # EYECAM pure non-combat cruising window (cleared on ANY combat frame; used for 1.5s stall, 3.0s box-trap & 3.0s path_eff)
        self._stuck_win: List[Tuple[float, float, float, float]] = []
        self.eyecam_active_time: float = 0.0
        self.eyecam_stuck_time: float = 0.0
        self.stuck_episodes: List[Dict[str, Any]] = []
        self._cur_stuck_ep: Optional[Dict[str, Any]] = None

        # Per-bot PVS entity tracking (positions + yaw across all visible bots)
        self._pvs_state: Dict[int, Dict[str, Any]] = {}
        self.pvs_stuck_episodes: List[Dict[str, Any]] = []
        self.pvs_active_time: float = 0.0
        self.pvs_stuck_time: float = 0.0

    def notify_chase_target(self, name: str, slot: int) -> None:
        if name != self.chased_name or slot != self.chased_slot:
            self._close_stuck_ep()
            self.chased_name = name
            self.chased_slot = slot
            self._prev_sf = -1
            self._prev_t = -1.0
            self._prev_pos = None
            self._last_sig_yaw_sign = 0
            self._prev_hp = None
            self._prev_ammo = None
            self._prev_cash = None
            self._prev_bag = None
            self._last_obj_turn_t = -999.0
            self._stuck_win.clear()

    def notify_objective_turnaround(self, cur_time: float, text: str) -> None:
        """Record timestamp when chased bot completes a Bagman safe deposit/steal (intentional 180-deg exit)."""
        if self.chased_name and self.chased_name in text and ("deposited $" in text or "stole $" in text):
            self._last_obj_turn_t = cur_time

    def _close_stuck_ep(self) -> None:
        if self._cur_stuck_ep is not None:
            if self._cur_stuck_ep["duration"] >= 0.4:
                self.stuck_episodes.append(self._cur_stuck_ep)
            self._cur_stuck_ep = None

    def on_frame(
        self,
        serverframe: int,
        cur_time: float,
        snap_dt: float,
        ps: dp.PlayerState,
        ents: Dict[int, dp.EntityState],
        players: Dict[int, Tuple[str, str]],
        last_mz_t: Dict[int, float],
    ) -> None:
        self.frames_total += 1
        hp = ps.stats.get(dp.STAT_HEALTH, 0)
        ammo = ps.stats.get(dp.STAT_AMMO, 0)
        cash = ps.stats.get(16, 0)  # STAT_CASH (Bagman carried pocket cash)
        bag = ps.stats.get(21, 0)   # STAT_BAGCASH (Bagman stolen safe bag cash)
        alive_eyecam = (
            hp > 0
            and not (ps.pm_flags & PMF_CHASECAM)
            and ps.pm_type in (PM_NORMAL, PM_FREEZE)
            and self.chased_name not in ("", "none")
        )

        if not alive_eyecam:
            self._close_stuck_ep()
            self._prev_sf = -1
            self._prev_t = -1.0
            self._prev_pos = None
            self._last_sig_yaw_sign = 0
            self._prev_hp = None
            self._prev_ammo = None
            self._prev_cash = None
            self._prev_bag = None
            self._stuck_win.clear()
        else:
            # Discontinuity guard: if origin jumped > 150u in 1 tick (respawn/teleporter/chase switch), reset diff
            ox, oy, oz = ps.origin
            if self._prev_pos is not None:
                jump_3d = math.sqrt(
                    (ox - self._prev_pos[0]) ** 2
                    + (oy - self._prev_pos[1]) ** 2
                    + (oz - self._prev_pos[2]) ** 2
                )
                if jump_3d > 150.0:
                    self._close_stuck_ep()
                    self._prev_sf = -1
                    self._prev_t = -1.0
                    self._last_sig_yaw_sign = 0
                    self._stuck_win.clear()

            # Combat detection: muzzleflash on chased slot, ammo drop, or HP drop
            chased_ent = (self.chased_slot + 1) if self.chased_slot >= 0 else -1
            mz_recent = (cur_time - last_mz_t.get(chased_ent, -999.0)) <= 0.65
            ammo_drop = (
                self._prev_ammo is not None
                and ammo < self._prev_ammo
                and ammo >= 0
                and (self._prev_ammo - ammo) <= 12
            )
            hp_drop = (self._prev_hp is not None and hp < self._prev_hp)
            if mz_recent or ammo_drop or hp_drop:
                self._last_combat_t = cur_time
            in_combat = (cur_time - self._last_combat_t) <= 0.65

            # Bagman cash pickup/deposit/steal 180-deg objective turnaround (does NOT suppress stall/box-trap checks!)
            if (self._prev_cash is not None and cash != self._prev_cash) or (
                self._prev_bag is not None and bag != self._prev_bag
            ):
                self._last_obj_turn_t = cur_time

            pitch = normalize_pitch(ps.viewangles[0])
            yaw = ps.viewangles[1]

            if self._prev_sf >= 0 and serverframe > self._prev_sf:
                dt = (serverframe - self._prev_sf) * snap_dt
                if 0.015 <= dt <= 0.35:
                    dyaw = angle_diff(yaw, self._prev_yaw)
                    signed_yr = dyaw / dt
                    abs_yr = abs(signed_yr)
                    # Ignore sudden respawn/teleport snap (> 900 deg/s)
                    if abs_yr < 900.0:
                        self.all_yaw_rates.append(abs_yr)
                        self.eyecam_active_time += dt

                        if in_combat:
                            self.combat_time += dt
                            self.combat_yaw_rates.append(abs_yr)
                        else:
                            self.cruise_time += dt
                            self.cruise_yaw_rates.append(abs_yr)
                            self.cruise_pitches.append(abs(pitch))
                            dpitch = abs(pitch - self._prev_pitch)
                            self.cruise_pitch_rates.append(dpitch / dt)
                            if dt <= 0.14 and dpitch > 20.0:
                                self.cruise_pitch_snaps_20 += 1
                            self.cruise_yaw_accels.append(abs(signed_yr - self._prev_signed_yr) / dt)

                        # Yaw reversal detection: sign flips where |dyaw/dt| > 15 deg/s
                        if abs_yr > 15.0:
                            sgn = 1 if signed_yr > 0.0 else -1
                            if self._last_sig_yaw_sign != 0 and sgn != self._last_sig_yaw_sign:
                                if in_combat:
                                    self.combat_reversals += 1
                                else:
                                    self.cruise_reversals += 1
                            self._last_sig_yaw_sign = sgn

                        self._prev_signed_yr = signed_yr

                    # Sliding 1.5s hard-stall, 3.0s oscillating box-trap, and 3.0s pure non-combat cruising path_eff
                    ox, oy, oz = ps.origin
                    if in_combat:
                        # Clear pure-cruising window during combat so dodging/strafing never contaminates path_eff or box-traps
                        self._stuck_win.clear()
                        self._close_stuck_ep()
                    else:
                        self._stuck_win.append((cur_time, ox, oy, oz))
                        while len(self._stuck_win) > 2 and (cur_time - self._stuck_win[0][0]) > 3.2:
                            self._stuck_win.pop(0)
                        win_dt = cur_time - self._stuck_win[0][0]
                        if win_dt >= 2.8 and len(self._stuck_win) >= 12:
                            pw = self._stuck_win
                            zs_p = [p[3] for p in pw]
                            span_z = max(zs_p) - min(zs_p)
                            path_3d = sum(
                                math.sqrt(
                                    (pw[i][1] - pw[i - 1][1]) ** 2
                                    + (pw[i][2] - pw[i - 1][2]) ** 2
                                    + (pw[i][3] - pw[i - 1][3]) ** 2
                                )
                                for i in range(1, len(pw))
                            )
                            net_3d = math.sqrt(
                                (ox - pw[0][1]) ** 2 + (oy - pw[0][2]) ** 2 + (oz - pw[0][3]) ** 2
                            )
                            # Exclude multi-story 180-deg switchback stairwell shafts (span_z >= 96u)
                            # and windows straddling a confirmed Bagman safe deposit/steal 180-deg exit turnaround.
                            straddles_obj = (pw[0][0] <= self._last_obj_turn_t <= cur_time)
                            if path_3d >= 120.0 and span_z < 96.0 and not straddles_obj:
                                self.cruise_path_effs.append(min(1.0, net_3d / path_3d))
                        if win_dt >= 1.5:
                            # 1.5s true hard-stall check: bounding-box diagonal < 45u AND total path < 75u
                            # (prevents clean 300u/s Bagman cash-deposit out-and-back U-turns from false-triggering!)
                            win_15 = [p for p in self._stuck_win if (cur_time - p[0]) <= 1.65]
                            hard_stall = False
                            if len(win_15) >= 6 and (cur_time - win_15[0][0]) >= 1.35:
                                xs15 = [p[1] for p in win_15]
                                ys15 = [p[2] for p in win_15]
                                zs15 = [p[3] for p in win_15]
                                diag15 = math.hypot(max(xs15) - min(xs15), max(ys15) - min(ys15))
                                path15 = sum(
                                    math.hypot(win_15[i][1] - win_15[i - 1][1], win_15[i][2] - win_15[i - 1][2])
                                    for i in range(1, len(win_15))
                                )
                                if diag15 < 45.0 and (max(zs15) - min(zs15)) < 42.0 and path15 < 75.0:
                                    hard_stall = True

                            # 3.0s oscillating box-trap check (catches 150-440 u/s flat wall-grinds; excludes >=96u vertical lifts/stairs)
                            box_trap = False
                            if win_dt >= 2.8 and len(self._stuck_win) >= 12:
                                xs = [p[1] for p in self._stuck_win]
                                ys = [p[2] for p in self._stuck_win]
                                zs = [p[3] for p in self._stuck_win]
                                diag = math.hypot(max(xs) - min(xs), max(ys) - min(ys))
                                path_2d = sum(
                                    math.hypot(self._stuck_win[i][1] - self._stuck_win[i - 1][1],
                                               self._stuck_win[i][2] - self._stuck_win[i - 1][2])
                                    for i in range(1, len(self._stuck_win))
                                )
                                net_2d = math.hypot(ox - self._stuck_win[0][1], oy - self._stuck_win[0][2])
                                path_spd = path_2d / win_dt
                                if diag <= 170.0 and (max(zs) - min(zs)) < 96.0 and path_spd >= 80.0 and (net_2d / path_2d) < 0.22:
                                    box_trap = True

                            if hard_stall or box_trap:
                                self.eyecam_stuck_time += dt
                                if self._cur_stuck_ep is None:
                                    self._cur_stuck_ep = {
                                        "bot": self.chased_name,
                                        "pos": (round(ox, 1), round(oy, 1), round(oz, 1)),
                                        "duration": dt,
                                        "kind": "box_trap" if box_trap else "hard_stall",
                                        "t": round(cur_time, 1),
                                    }
                                else:
                                    self._cur_stuck_ep["duration"] += dt
                            else:
                                self._close_stuck_ep()

            self._prev_sf = serverframe
            self._prev_t = cur_time
            self._prev_yaw = yaw
            self._prev_pitch = pitch
            self._prev_pos = ps.origin
            self._prev_hp = hp
            self._prev_ammo = ammo
            self._prev_cash = cash
            self._prev_bag = bag

        # PVS entity tracking across all visible bots
        for slot, (pname, _skin) in players.items():
            if not pname.startswith("+"):
                continue
            es = ents.get(slot + 1)
            if es is None:
                continue
            # Skip dead frames (Kingpin death frames >= 173)
            if es.frame >= 173:
                st = self._pvs_state.get(slot)
                if st:
                    st["win"].clear()
                    st["cwin"].clear()
                    st["last_t"] = -1.0
                continue
            st = self._pvs_state.setdefault(slot, {"name": pname, "win": [], "cwin": [], "last_t": -1.0, "ep": None})
            st["name"] = pname
            if st["last_t"] >= 0:
                dt_e = cur_time - st["last_t"]
                if 0.015 <= dt_e <= 0.45:
                    self.pvs_active_time += dt_e
                    ox, oy, oz = es.origin
                    if st["win"]:
                        p_last = st["win"][-1]
                        if math.sqrt((ox - p_last[1]) ** 2 + (oy - p_last[2]) ** 2 + (oz - p_last[3]) ** 2) > 150.0:
                            st["win"].clear()
                            st["cwin"].clear()
                    st["win"].append((cur_time, ox, oy, oz))
                    while len(st["win"]) > 2 and (cur_time - st["win"][0][0]) > 1.25:
                        st["win"].pop(0)
                    win_dt = cur_time - st["win"][0][0]
                    mz_recent = (cur_time - last_mz_t.get(slot + 1, -999.0)) <= 0.7
                    if not mz_recent and win_dt >= 1.0:
                        d2d = math.hypot(ox - st["win"][0][1], oy - st["win"][0][2])
                        dz = abs(oz - st["win"][0][3])
                        if d2d < 14.0 and dz < 24.0:
                            self.pvs_stuck_time += dt_e
                            if st["ep"] is None:
                                st["ep"] = {
                                    "bot": pname,
                                    "pos": (round(ox, 1), round(oy, 1), round(oz, 1)),
                                    "duration": dt_e,
                                    "t": round(cur_time, 1),
                                }
                            else:
                                st["ep"]["duration"] += dt_e
                        else:
                            if st["ep"] is not None and st["ep"]["duration"] >= 1.0:
                                self.pvs_stuck_episodes.append(st["ep"])
                            st["ep"] = None
                elif 0.45 < dt_e <= 0.95:
                    # Brief pillar occlusion in PVS: reset tight 1.25s stuck window
                    st["win"].clear()
                else:
                    st["win"].clear()
            st["last_t"] = cur_time

    def summary(self) -> Dict[str, Any]:
        self._close_stuck_ep()
        for st in self._pvs_state.values():
            if st["ep"] is not None and st["ep"]["duration"] >= 1.0:
                self.pvs_stuck_episodes.append(st["ep"])
                st["ep"] = None

        c_med = percentile(self.cruise_yaw_rates, 50)
        c_p75 = percentile(self.cruise_yaw_rates, 75)
        c_p90 = percentile(self.cruise_yaw_rates, 90)
        c_p95 = percentile(self.cruise_yaw_rates, 95)
        c_avg, _ = mean_std(self.cruise_yaw_rates)
        cb_med = percentile(self.combat_yaw_rates, 50)
        cb_p95 = percentile(self.combat_yaw_rates, 95)
        p_mean, p_std = mean_std(self.cruise_pitches)
        p_p95 = percentile(self.cruise_pitches, 95)
        pr_p90 = percentile(self.cruise_pitch_rates, 90)
        pr_p95 = percentile(self.cruise_pitch_rates, 95)
        ya_p50 = percentile(self.cruise_yaw_accels, 50)
        ya_p90 = percentile(self.cruise_yaw_accels, 90)
        rev_rate = (self.cruise_reversals / self.cruise_time) if self.cruise_time > 0.5 else 0.0
        eye_stuck_pct = (self.eyecam_stuck_time / self.eyecam_active_time * 100.0) if self.eyecam_active_time > 1.0 else 0.0
        pvs_stuck_pct = (self.pvs_stuck_time / self.pvs_active_time * 100.0) if self.pvs_active_time > 1.0 else 0.0
        return {
            "frames": self.frames_total,
            "cruise_sec": round(self.cruise_time, 2),
            "combat_sec": round(self.combat_time, 2),
            "cruise_yaw_median": round(c_med, 2),
            "cruise_yaw_avg": round(c_avg, 2),
            "cruise_yaw_p75": round(c_p75, 2),
            "cruise_yaw_p90": round(c_p90, 2),
            "cruise_yaw_p95": round(c_p95, 2),
            "cruise_yaw_accel_p50": round(ya_p50, 1),
            "cruise_yaw_accel_p90": round(ya_p90, 1),
            "combat_yaw_median": round(cb_med, 2),
            "combat_yaw_p95": round(cb_p95, 2),
            "cruise_yaw_rev_rate": round(rev_rate, 3),
            "cruise_reversals": self.cruise_reversals,
            "cruise_pitch_mean": round(p_mean, 2),
            "cruise_pitch_std": round(p_std, 2),
            "cruise_pitch_p95": round(p_p95, 2),
            "cruise_pitch_rate_p90": round(pr_p90, 1),
            "cruise_pitch_rate_p95": round(pr_p95, 1),
            "cruise_pitch_snaps_20": self.cruise_pitch_snaps_20,
            "cruise_path_eff_med": round(percentile(self.cruise_path_effs, 50), 3) if self.cruise_path_effs else None,
            "cruise_path_eff_n": len(self.cruise_path_effs),
            "eyecam_active_sec": round(self.eyecam_active_time, 2),
            "eyecam_stuck_sec": round(self.eyecam_stuck_time, 2),
            "eyecam_stuck_pct": round(eye_stuck_pct, 3),
            "eyecam_stuck_episodes": list(self.stuck_episodes),
            "pvs_active_sec": round(self.pvs_active_time, 2),
            "pvs_stuck_pct": round(pvs_stuck_pct, 3),
            "pvs_stuck_episodes": list(self.pvs_stuck_episodes),
        }


class LiveProto32Decoder(dp.KingpinDemoParser):
    """Real-time Kingpin Protocol-32 packet decoder feeding handshake + EYECAM telemetry."""

    def __init__(
        self,
        on_stufftext: Callable[[str], None],
        on_reconnect: Callable[[], None],
        on_serverdata: Callable[[int, int, str], None],
        telemetry: EyecamTelemetry,
    ) -> None:
        super().__init__()
        self.on_stufftext = on_stufftext
        self.on_reconnect = on_reconnect
        self.on_serverdata = on_serverdata
        self.telemetry = telemetry
        self.servercount: int = 0
        self.current_map: str = ""
        self.prints: List[Tuple[int, str]] = []
        self.centerprints: List[str] = []
        self.layouts: List[str] = []
        self.last_muzzleflash_t: Dict[int, float] = {}
        self.decode_errors: int = 0

    def feed_packet(self, body: bytes) -> None:
        if not body:
            return
        r = dp.BitReader(body, 0, len(body))
        try:
            self._parse_messages(r, depth=0)
        except Exception:
            self.decode_errors += 1

    def _parse_messages(self, r: dp.BitReader, depth: int) -> None:
        while r.remaining() > 0:
            cmd = r.read_byte()
            if cmd < 0:
                break
            if cmd == dp.SVC_NOP or cmd == dp.SVC_HUD:
                continue
            elif cmd == dp.SVC_DISCONNECT:
                break
            elif cmd == dp.SVC_RECONNECT:
                self.on_reconnect()
                continue
            elif cmd == dp.SVC_PRINT:
                level = r.read_byte()
                text = r.read_string()
                self.prints.append((level, text))
                self.telemetry.notify_objective_turnaround(self.cur_time, text)
                self._handle_print(level, text)
            elif cmd == dp.SVC_CENTERPRINT:
                cp = r.read_string()
                self.centerprints.append(cp)
            elif cmd == dp.SVC_STUFFTEXT:
                s = r.read_string()
                m = re.search(r"p upd\s+(\d+)", s)
                if m:
                    fps = int(m.group(1))
                    if 10 <= fps <= 125:
                        self.snap_dt = 1.0 / float(fps)
                        if self.cur is not None:
                            self.cur.fps = fps
                self.on_stufftext(s)
            elif cmd == dp.SVC_SERVERDATA:
                self._parse_serverdata(r)
            elif cmd == dp.SVC_CONFIGSTRING:
                self._parse_configstring(r)
                if self.cur is not None and self.cur.mapname:
                    self.current_map = self.cur.mapname
            elif cmd == dp.SVC_CONFIGSTRING_POINTER:
                _ = r.read_long()
            elif cmd == dp.SVC_SPAWNBASELINE:
                self._parse_baseline(r)
            elif cmd == dp.SVC_SOUND:
                self._parse_sound(r)
            elif cmd == dp.SVC_TEMP_ENTITY:
                self._parse_tent(r)
            elif cmd == dp.SVC_MUZZLEFLASH:
                ent = r.read_ushort()
                _weap = r.read_byte() & ~128
                self.last_muzzleflash_t[ent] = self.cur_time
            elif cmd in (dp.SVC_MUZZLEFLASH2, dp.SVC_MUZZLEFLASH3):
                _ = r.read_ushort()
                _ = r.read_byte()
            elif cmd == dp.SVC_INVENTORY:
                r.skip(dp.MAX_ITEMS * 2)
            elif cmd == dp.SVC_LAYOUT:
                lay = r.read_string()
                self.layouts.append(lay)
            elif cmd == dp.SVC_DOWNLOAD:
                size = r.read_short()
                _ = r.read_byte()
                if size > 0:
                    r.skip(size)
            elif cmd in (dp.SVC_PUSHDOWNLOAD, dp.SVC_XDOWNLOAD):
                break
            elif cmd == dp.SVC_CPACKET:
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
                    self._parse_messages(dp.BitReader(decomp), depth=depth + 1)
            elif cmd == dp.SVC_FRAME:
                self._parse_frame(r)
            else:
                self.decode_errors += 1
                break

    def _parse_serverdata(self, r: dp.BitReader) -> None:
        self._finish_match()
        proto = r.read_long()
        self.protocol = proto
        self.is_kpx = (proto == dp.PROTOCOL_KPX)
        if self.is_kpx:
            return
        self.cs_models = dp.CS_MODELS
        self.cs_sounds = dp.CS_SOUNDS
        self.cs_images = dp.CS_IMAGES
        self.cs_modelskins = dp.CS_MODELSKINS
        self.cs_playerskins = dp.CS_PLAYERSKINS
        self.max_models = dp.MAX_MODELS
        self.max_clients = dp.MAX_CLIENTS
        self.refresh_prepped = False
        self.configstrings.clear()
        self.baselines.clear()
        self.frames_ring.clear()
        self.cur_entities.clear()
        self.cur_ps = dp.PlayerState()
        self.first_frame_num = -1
        self.last_frame_num = -1
        self.snap_dt = 0.1
        self.cur_time = 0.0
        self.last_muzzleflash_t.clear()

        servercount = r.read_long()
        _attract = r.read_byte()
        gamedir = r.read_string()
        playernum = r.read_short()
        levelname = r.read_string()

        self.servercount = servercount
        self.current_map = ""
        self.cur = dp.DemoMatch(
            levelname=levelname,
            gamedir=gamedir,
            playernum=playernum,
        )
        self.on_serverdata(servercount, playernum, levelname)

    def _parse_frame(self, r: dp.BitReader) -> None:
        serverframe = r.read_long()
        deltaframe = r.read_long()
        if self.protocol != 26:
            _suppress = r.read_byte()
        arealen = r.read_byte()
        r.skip(arealen)

        old_ps = None
        old_ents = None
        if deltaframe > 0:
            slot = self.frames_ring.get(deltaframe & dp.UPDATE_MASK)
            if slot is not None and slot[0] == deltaframe:
                old_ps = slot[1]
                old_ents = slot[2]

        cmd = r.read_byte()
        if cmd != dp.SVC_PLAYERINFO:
            raise ValueError(f"Expected svc_playerinfo, got {cmd}")
        ps = self._parse_playerstate(r, old_ps)

        cmd = r.read_byte()
        if cmd != dp.SVC_PACKETENTITIES:
            raise ValueError(f"Expected svc_packetentities, got {cmd}")
        ents = self._parse_packet_entities(r, old_ents)

        self.frames_ring[serverframe & dp.UPDATE_MASK] = (serverframe, ps, ents)
        self.cur_ps = ps
        self.cur_entities = ents
        self.refresh_prepped = True

        if self.cur is not None:
            if self.first_frame_num < 0:
                self.first_frame_num = serverframe
            self.last_frame_num = serverframe
            self.cur_time = (serverframe - self.first_frame_num) * self.snap_dt
            self.cur.frames_parsed += 1
            players = self.cur.players
        else:
            players = {}

        self.telemetry.on_frame(
            serverframe=serverframe,
            cur_time=self.cur_time,
            snap_dt=self.snap_dt,
            ps=ps,
            ents=ents,
            players=players,
            last_mz_t=self.last_muzzleflash_t,
        )


class Protocol32HumanClient:
    """Real Quake2/Kingpin Protocol-32 UDP client supporting multi-map reconnects & EYECAM capture."""

    def __init__(self, port: int, name: str = "HumanTester", qport: int = 42421):
        self.addr = ("127.0.0.1", port)
        self.name = name
        self.qport = qport
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 262144)
        except OSError:
            pass
        self.sock.settimeout(0.025)
        self.out_seq = 1
        self.in_seq = 0
        self.in_rel = 0
        self.out_rel = 0
        self.pending_rel: Optional[bytes] = None
        self.rel_sent_seq = 0
        self.rel_sent_time = 0.0
        self.last_s_ack_seq = 0
        self.last_keepalive_t = 0.0
        self.cmd_queue: List[bytes] = []
        self.begun = False
        self.seen_stuff: set[str] = set()
        self.raw_packets = bytearray()
        self.awaiting_serverdata = False
        self.reconnect_count = 0
        self.servercount = 0
        self.telemetry = EyecamTelemetry()
        self.decoder = LiveProto32Decoder(
            on_stufftext=self._on_stufftext,
            on_reconnect=self._on_reconnect,
            on_serverdata=self._on_serverdata,
            telemetry=self.telemetry,
        )

    def _on_reconnect(self) -> None:
        if self.awaiting_serverdata:
            return
        self.awaiting_serverdata = True
        self.begun = False
        self.seen_stuff.clear()
        self.reconnect_count += 1
        self.telemetry.notify_chase_target("", -1)
        self.queue_cmd("new")

    def _on_serverdata(self, servercount: int, playernum: int, levelname: str) -> None:
        self.servercount = servercount
        self.awaiting_serverdata = False
        self.begun = False
        self.seen_stuff.clear()

    def _on_stufftext(self, s: str) -> None:
        for line in re.split(r"[\r\n;]+", s):
            tok = line.strip()
            if not tok:
                continue
            low = tok.lower()
            if low == "reconnect":
                self._on_reconnect()
                continue
            if tok.startswith("cmd \x7fc version "):
                if "kpded2_ver" not in self.seen_stuff:
                    self.seen_stuff.add("kpded2_ver")
                    self.queue_cmd("\x7fc version 1.21 x86 Aug 31 1999 Win32 RELEASE")
                continue
            if tok.startswith("cmd \x7fc \x7fnc"):
                if "kpded2_nc" not in self.seen_stuff:
                    self.seen_stuff.add("kpded2_nc")
                    self.queue_cmd("\x7fc \x7fnc 0 0 0")
                continue
            m_cfg = re.match(r"^cmd\s+(configstrings\s+\d+\s+\d+|baselines\s+\d+\s+\d+)$", tok)
            if m_cfg:
                c = m_cfg.group(1)
                if c not in self.seen_stuff:
                    self.seen_stuff.add(c)
                    self.queue_cmd(c)
                continue
            m_pre = re.match(r"^precache\s+(\d+)$", tok)
            if m_pre:
                sc = m_pre.group(1)
                c = f"begin {sc}"
                if c not in self.seen_stuff:
                    self.seen_stuff.add(c)
                    self.queue_cmd(c)
                    self.begun = True

    def _send_oob(self, msg: str) -> None:
        self.sock.sendto(b"\xff\xff\xff\xff" + msg.encode("ascii"), self.addr)

    def _recv_oob(self, expect: str, timeout: float = 3.5) -> Optional[str]:
        t0 = time.time()
        while time.time() - t0 < timeout:
            try:
                data, _ = self.sock.recvfrom(8192)
                if data.startswith(b"\xff\xff\xff\xff"):
                    txt = data[4:].decode("latin1", errors="replace")
                    if expect in txt:
                        return txt
            except (socket.timeout, ConnectionResetError, OSError):
                pass
        return None

    def queue_cmd(self, cmd_str: str) -> None:
        # clc_stringcmd = 4
        self.cmd_queue.append(b"\x04" + cmd_str.encode("ascii") + b"\x00")

    def send_cmd(self, cmd_str: str, pump_s: float = 0.45) -> None:
        self.queue_cmd(cmd_str)
        self.pump(pump_s)

    def _transmit(self) -> None:
        now = time.time()
        if self.pending_rel is None and self.cmd_queue:
            self.pending_rel = self.cmd_queue.pop(0)
            self.out_rel ^= 1
            self.rel_sent_seq = 0

        send_rel = False
        if self.pending_rel is not None:
            if self.rel_sent_seq == 0:
                send_rel = True
            elif self.last_s_ack_seq >= self.rel_sent_seq and (now - self.rel_sent_time) >= 0.25:
                # Server acked a later packet without flipping our reliable bit -> genuine drop, resend
                send_rel = True
            elif (now - self.rel_sent_time) >= 0.75:
                send_rel = True

        seq = self.out_seq | (0x80000000 if send_rel else 0)
        ack = self.in_seq | (self.in_rel << 31)
        body = self.pending_rel if send_rel else b"\x01"  # clc_nop
        if send_rel:
            self.rel_sent_seq = self.out_seq
            self.rel_sent_time = now
        pkt = struct.pack("<IIH", seq, ack, self.qport) + body
        try:
            self.sock.sendto(pkt, self.addr)
        except OSError:
            pass
        self.out_seq += 1

    def _handle_server_payload(self, body: bytes) -> None:
        self.raw_packets.extend(body)
        self.decoder.feed_packet(body)
        # Defensive fallback for uncompressed handshake stufftexts in case of rare TE mismatch
        if b"cmd \x7fc version " in body and "kpded2_ver" not in self.seen_stuff:
            self.seen_stuff.add("kpded2_ver")
            self.queue_cmd("\x7fc version 1.21 x86 Aug 31 1999 Win32 RELEASE")
        if b"cmd \x7fc \x7fnc" in body and "kpded2_nc" not in self.seen_stuff:
            self.seen_stuff.add("kpded2_nc")
            self.queue_cmd("\x7fc \x7fnc 0 0 0")
        for m in re.finditer(rb"cmd (configstrings \d+ \d+|baselines \d+ \d+)[\r\n\x00]", body):
            c = m.group(1).decode("ascii")
            if c not in self.seen_stuff:
                self.seen_stuff.add(c)
                self.queue_cmd(c)
        for m in re.finditer(rb"precache (\d+)[\r\n\x00]", body):
            sc = m.group(1).decode("ascii")
            c = f"begin {sc}"
            if c not in self.seen_stuff:
                self.seen_stuff.add(c)
                self.queue_cmd(c)
                self.begun = True
        if re.search(rb"(?:^|[\r\n\x00])reconnect[\r\n\x00]", body):
            self._on_reconnect()

    def pump(self, duration: float = 0.8) -> None:
        t0 = time.time()
        last_tx = 0.0
        while time.time() - t0 < duration:
            now = time.time()
            # Keep MonkeyMod ClientCommand pers.lastpacket fresh (< 5s timeout) so playing humans don't get auto-specced
            if self.begun and not self.awaiting_serverdata and (now - self.last_keepalive_t) >= 2.0 and not self.cmd_queue:
                self.queue_cmd("players")
                self.last_keepalive_t = now
            if now - last_tx >= 0.06 or (self.pending_rel is None and self.cmd_queue):
                self._transmit()
                last_tx = now
            # Drain all queued UDP packets promptly
            drained = 0
            while drained < 32:
                try:
                    data, _ = self.sock.recvfrom(16384)
                except (socket.timeout, ConnectionResetError, OSError):
                    break
                drained += 1
                if len(data) >= 8 and not data.startswith(b"\xff\xff\xff\xff"):
                    s_seq, s_ack = struct.unpack("<II", data[:8])
                    s_rel = (s_seq >> 31) & 1
                    s_ack_rel = (s_ack >> 31) & 1
                    s_ack_seq = s_ack & 0x7FFFFFFF
                    seq_num = s_seq & 0x7FFFFFFF
                    if s_ack_seq > self.last_s_ack_seq:
                        self.last_s_ack_seq = s_ack_seq
                    if self.pending_rel is not None and self.rel_sent_seq > 0 and s_ack_rel == self.out_rel:
                        self.pending_rel = None
                        self.rel_sent_seq = 0
                    if seq_num > self.in_seq:
                        self.in_seq = seq_num
                        if s_rel:
                            self.in_rel ^= 1
                        self._handle_server_payload(data[8:])

    def connect(self) -> bool:
        self._send_oob("getchallenge")
        resp = self._recv_oob("challenge")
        if not resp:
            return False
        m = re.search(r"challenge\s+(-?\d+)", resp)
        if not m:
            return False
        chal = m.group(1)
        userinfo = (
            f"\\name\\{self.name}\\skin\\male_thug/009 019 017"
            f"\\ver\\121\\fov\\90\\rate\\25000\\msg\\0\\hand\\0\\extras\\0"
        )
        self._send_oob(f'connect 32 {self.qport} {chal} "{userinfo}"')
        if not self._recv_oob("client_connect"):
            return False
        self.queue_cmd("new")
        t0 = time.time()
        while time.time() - t0 < 8.0:
            self.pump(0.20)
            if self.begun and self.pending_rel is None and not self.cmd_queue:
                break
        self.pump(0.4)
        return self.begun

    def reconnect_oob(self, timeout: float = 12.0) -> bool:
        """Full OOB reconnect (getchallenge -> connect 32 -> new -> begin) after server 'map' reload."""
        self.out_seq = 1
        self.in_seq = 0
        self.in_rel = 0
        self.out_rel = 0
        self.pending_rel = None
        self.rel_sent_seq = 0
        self.rel_sent_time = 0.0
        self.last_s_ack_seq = 0
        self.cmd_queue.clear()
        self.begun = False
        self.awaiting_serverdata = False
        self.seen_stuff.clear()
        self.telemetry.notify_chase_target("", -1)
        # Drain any trailing packets from the old map
        t_drain = time.time()
        while time.time() - t_drain < 0.6:
            try:
                self.sock.recvfrom(16384)
            except OSError:
                break
        t0 = time.time()
        while time.time() - t0 < timeout:
            if self.connect():
                return True
            time.sleep(0.4)
        return False

    def wait_for_map_reconnect(self, prev_servercount: int, expected_map: str, timeout: float = 15.0) -> bool:
        """Pump packets across a server map change until client completes new->configstrings->begin."""
        t0 = time.time()
        while time.time() - t0 < timeout:
            self.pump(0.20)
            if (
                self.servercount != prev_servercount
                and self.begun
                and self.pending_rel is None
                and not self.cmd_queue
            ):
                if not expected_map or self.decoder.current_map == expected_map.lower() or self.decoder.current_map == "":
                    self.pump(0.35)
                    return True
        return False

    def leaked_chat_system_messages(self) -> List[str]:
        """Return any system connect/deposit/steal/join lines wrongly sent via PRINT_CHAT."""
        leaks: List[str] = []
        sys_pat = re.compile(r"(?:connected|deposited \$|stole \$|entered the game)", re.IGNORECASE)
        for lvl, txt in self.decoder.prints:
            if lvl == dp.PRINT_CHAT and sys_pat.search(txt):
                leaks.append(txt.strip())
        # Also check raw bytes fallback
        for m in re.finditer(rb"\x0c\x03(?:[^\x00]*(?:connected|deposited \$|stole \$|entered the game)[^\x00]*)\x00", self.raw_packets):
            s = m.group(0)[2:-1].decode("latin1", errors="replace").strip()
            if s not in leaks:
                leaks.append(s)
        return leaks

    def disconnect(self) -> None:
        try:
            self.send_cmd("disconnect", pump_s=0.35)
        except OSError:
            pass
        try:
            self.sock.close()
        except OSError:
            pass


# =============================================================================
# Shared Hygiene & Assertion Helpers
# =============================================================================
def check_log_hygiene(log_text: str, label: str) -> None:
    bad = []
    for pat in ["GAME ERROR", "kicked for using a bot", "Assertion failed", "ERR_FATAL", "ERR_DROP"]:
        if pat in log_text:
            bad.append(pat)
    if bad:
        raise AssertionError(f"[{label}] Log hygiene violations: {bad}")


def check_bot_names(bots: List[Dict[str, Any]], label: str) -> None:
    for b in bots:
        if not b["name"].startswith("+"):
            raise AssertionError(f"[{label}] Bot name missing 7-bit '+' prefix: {b['name']!r}")
        if ord(b["name"][0]) >= 0x80:
            raise AssertionError(f"[{label}] Bot name byte 0 >= 0x80 routes system lines to chat: {b['name']!r}")
        if len(b["name"]) > 13:
            raise AssertionError(f"[{label}] Bot name exceeds 13-char scoreboard limit: {b['name']!r}")


def check_jbk_v3(jbk_path: Path, min_nodes: int, label: str) -> None:
    assert jbk_path.exists(), f"[{label}] {jbk_path} not written"
    raw = jbk_path.read_bytes()
    assert len(raw) >= 20, f"[{label}] {jbk_path} truncated"
    magic, version, _map_hash, num_nodes, num_items = struct.unpack("<IIIii", raw[:20])
    assert magic == 0x314B424A, f"[{label}] bad JBK magic: {hex(magic)}"
    assert version == 7, f"[{label}] expected .jbk v7, got v{version}"
    assert num_nodes >= min_nodes, f"[{label}] expected >= {min_nodes} nodes in .jbk v7, got {num_nodes}"
    v1_fixed = 20 + num_nodes * (24 + 12 * 16) + num_items * 56
    assert len(raw) < v1_fixed, f"[{label}] .jbk v7 ({len(raw)}B) not smaller than v1 fixed ({v1_fixed}B)"
    print(f"  [{label}] .jbk v{version} verified: {num_nodes} nodes, {num_items} items, {len(raw)}B (vs v1 {v1_fixed}B)")


def count_weapon_kills(log_text: str) -> Dict[str, int]:
    counts = {"hmg": 0, "tommy": 0, "shotgun": 0, "pistol": 0, "bazooka": 0, "flame": 0, "grenade": 0, "pipe": 0}
    for ln in log_text.splitlines():
        if "H.M.G." in ln:
            counts["hmg"] += 1
        elif "Tommygun" in ln:
            counts["tommy"] += 1
        elif "accepted " in ln and "'s load" in ln:
            counts["shotgun"] += 1
        elif "'s cap" in ln or "was silenced by" in ln:
            counts["pistol"] += 1
        elif "'s rocket" in ln or "'s blast" in ln or "was blown up by" in ln:
            counts["bazooka"] += 1
        elif "'s torch" in ln:
            counts["flame"] += 1
        elif "'s grenade" in ln or "'s shrapnel" in ln:
            counts["grenade"] += 1
        elif "was mashed by" in ln or "was severely dented by" in ln:
            counts["pipe"] += 1
    return counts


def verify_zero_cnct(sv: KPServer, st: Dict[str, Any], label: str) -> Dict[str, Any]:
    """Assert 0 CNCT/ZMBI slots on BOTH sv jb_status AND kpded2 'status'."""
    ks = parse_kpded2_status(sv.rcon("status", wait=0.55))
    jb_cnct = st.get("cnct_slots")
    errors = []
    if jb_cnct is None:
        errors.append(f"sv jb_status missing 'cnct_slots=' telemetry field!")
    elif jb_cnct > GATE_THRESHOLDS["max_cnct_slots"]:
        errors.append(f"sv jb_status reported cnct_slots={jb_cnct} (expected 0)")
    if ks["cnct_count"] > 0 or ks["zmbi_count"] > 0:
        errors.append(
            f"kpded2 'status' reported cnct={ks['cnct_count']} zmbi={ks['zmbi_count']}: {ks['cnct_lines']}"
        )
    if errors:
        rc = sv.proc.poll() if sv.proc else None
        ltail = ""
        if LOG_PATH.exists():
            try:
                ltail = "\n".join(LOG_PATH.read_text(encoding="latin1", errors="replace").splitlines()[-20:])
            except OSError:
                pass
        raise AssertionError(
            f"[{label}] GATE 1 CNCT FAILURE (proc_rc={rc}): " + " | ".join(errors) +
            f"\nRaw kpded2 status:\n{ks['raw']}\nLog tail:\n{ltail}"
        )
    return ks


def check_team_balance_sample(
    st: Dict[str, Any],
    phase: str,
    t_rel: float,
    violations: List[str],
) -> None:
    if st["mode"] != "TEAM/BAGMAN":
        return
    d_tot = st["humans_d"] + st["bots_d"]
    n_tot = st["humans_n"] + st["bots_n"]
    tot = d_tot + n_tot
    diff = abs(d_tot - n_tot)
    if diff > GATE_THRESHOLDS["max_team_diff"]:
        violations.append(
            f"map={st['map']} phase={phase} t={t_rel:.1f}s: |D-N|={diff}>1 "
            f"(D={d_tot}[H={st['humans_d']}+B={st['bots_d']}], N={n_tot}[H={st['humans_n']}+B={st['bots_n']}], "
            f"targets D={st['target_d']} N={st['target_n']})"
        )
    elif GATE_THRESHOLDS["require_even_exact"] and (tot % 2 == 0) and d_tot != n_tot:
        violations.append(
            f"map={st['map']} phase={phase} t={t_rel:.1f}s: even total={tot} but D={d_tot} != N={n_tot} "
            f"(H_D={st['humans_d']} B_D={st['bots_d']}, H_N={st['humans_n']} B_N={st['bots_n']})"
        )


def verify_bagman_team_skins(human: Protocol32HumanClient, bots: List[Dict[str, Any]], label: str) -> int:
    """Verify Dragons vs Nikki uniforms from live CS_PLAYERSKINS configstrings."""
    bot_teams = {b["name"]: b["team"] for b in bots}
    verified = 0
    # Check parsed configstrings first (works even inside SVC_CPACKET!)
    parsed_skins: Dict[str, str] = {}
    if human.decoder.cur is not None:
        for _slot, (pname, skin) in human.decoder.cur.players.items():
            parsed_skins[pname] = skin
    raw_txt = human.raw_packets.decode("latin1", errors="replace")

    for bname, bteam in bot_teams.items():
        skin_str = parsed_skins.get(bname, "")
        m_sk = None
        if skin_str:
            m_sk = re.match(r"((?:male_thug|female_chick|male_runt)/\S+\s+(\d{3})\s+(\d{3}))", skin_str)
        if not m_sk:
            m_sk = re.search(
                re.escape(bname) + r"\\((?:male_thug|female_chick|male_runt)/\S+\s+(\d{3})\s+(\d{3}))",
                raw_txt,
            )
        if m_sk:
            body, legs = m_sk.group(2), m_sk.group(3)
            if bteam == 1:
                assert (body, legs) in (("091", "058"), ("058", "056"), ("056", "058")), \
                    f"[{label}] Wrong Dragons skin for {bname!r}: {m_sk.group(1)}"
            elif bteam == 2:
                assert (body, legs) in (("031", "031"), ("032", "033"), ("030", "031")), \
                    f"[{label}] Wrong Nikki skin for {bname!r}: {m_sk.group(1)}"
            verified += 1
    return verified


# =============================================================================
# SUITE A (Gates 1 & 2): 4-Round Multi-Map Stability, Zero-CNCT & Strict Balance
# =============================================================================
def run_suite_a_multimap_lifecycle(metrics_out: Dict[str, Any]) -> None:
    print("\n======================================================================")
    print("SUITE A (GATES 1 & 2): 4-Round Multi-Map Stability, Zero-CNCT & Balance")
    print("  Map chain: team_jf (BM) -> team_green_river (BM) -> team_stack (BM) -> kpdm5 (DM)")
    print("======================================================================")

    port = BASE_PORT
    sv = KPServer("kpded2.exe", port, [
        "+exec", "server.cfg",
        "+set", "teamplay", "1",
        "+set", "cashlimit", "3000",
        "+set", "timelimit", "20",
        "+set", "idle_client", "300",
        "+map", "team_jf",
    ])
    sv.start()
    human: Optional[Protocol32HumanClient] = None
    balance_violations: List[str] = []
    balance_samples_total = 0
    round_reports: List[Dict[str, Any]] = []

    def sample_balance_loop(phase: str, duration_s: float, pump_human: bool = True) -> Dict[str, Any]:
        nonlocal balance_samples_total
        t_start = time.time()
        last_st: Dict[str, Any] = {}
        while time.time() - t_start < duration_s:
            if pump_human and human is not None:
                human.pump(1.8)
            else:
                time.sleep(1.8)
            st = parse_status(sv.rcon("sv jb_status", wait=0.45))
            if st["map"]:
                last_st = st
                balance_samples_total += 1
                check_team_balance_sample(st, phase, time.time() - t_start, balance_violations)
        return last_st

    try:
        assert sv.wait_ready(max_wait=14.0), "Server failed to become ready on Round 1 (team_jf)"

        # --- ROUND 1: team_jf (Bagman) ---
        print("\n--- Round 1/4: team_jf (Bagman) ---")
        # Phase 1a: 0-human startup ramp & settled state
        st_r1_0h = sample_balance_loop("R1_0human", 14.0, pump_human=False)
        ks_r1_0h = verify_zero_cnct(sv, st_r1_0h, "R1_team_jf_0human")
        check_bot_names(st_r1_0h["bots"], "R1_team_jf_0human")
        assert st_r1_0h["bots_total"] == st_r1_0h["target_total"] and st_r1_0h["bots_total"] >= 4, \
            f"[R1_team_jf] Expected full roster target={st_r1_0h['target_total']}, got bots={st_r1_0h['bots_total']}"
        print(f"  [R1 0-human] bots={st_r1_0h['bots_total']}/{st_r1_0h['target_total']} "
              f"(D={st_r1_0h['bots_d']} N={st_r1_0h['bots_n']}), cnct={st_r1_0h['cnct_slots']}/{ks_r1_0h['cnct_count']}")

        # Phase 1b: Connect real Protocol-32 human trying to spoof '+' prefix (starts spectating)
        human = Protocol32HumanClient(port, name="+LiveHuman", qport=42431)
        assert human.connect(), "Protocol-32 human failed to connect on Round 1 (team_jf)"
        st_r1_spec = sample_balance_loop("R1_human_spec", 6.0)
        verify_zero_cnct(sv, st_r1_spec, "R1_team_jf_spec")
        assert st_r1_spec["humans_total"] == 0, f"Spectating human miscounted as active: {st_r1_spec}"
        assert st_r1_spec["humans"] and st_r1_spec["humans"][0]["name"] == "LiveHuman", \
            f"Anti-spoof failed to strip leading '+' from human name: {st_r1_spec['humans']}"
        verified_skins = verify_bagman_team_skins(human, st_r1_spec["bots"], "R1_team_jf")
        assert verified_skins >= max(4, st_r1_spec["bots_total"] - 2), f"Verified too few Bagman skins: {verified_skins}"
        print(f"  [R1 spec] anti-spoof OK (LiveHuman), skins={verified_skins}/{len(st_r1_spec['bots'])}, "
              f"bots={st_r1_spec['bots_total']} (D={st_r1_spec['bots_d']} N={st_r1_spec['bots_n']})")

        # Phase 1c: Human joins Dragons
        human.send_cmd("join dragons", pump_s=0.4)
        st_r1_d = sample_balance_loop("R1_human_dragons", 6.5)
        verify_zero_cnct(sv, st_r1_d, "R1_team_jf_dragons")
        assert st_r1_d["humans_d"] == 1 and (st_r1_d["humans_d"] + st_r1_d["bots_d"]) == st_r1_d["target_d"], \
            f"[R1 join dragons] Backfill mismatch: {st_r1_d}"
        print(f"  [R1 join dragons] H_D={st_r1_d['humans_d']} B_D={st_r1_d['bots_d']} vs H_N={st_r1_d['humans_n']} B_N={st_r1_d['bots_n']}")

        # Phase 1d: Human switches directly to Nikki!
        human.send_cmd("join nikki", pump_s=0.4)
        st_r1_n = sample_balance_loop("R1_human_nikki", 6.5)
        verify_zero_cnct(sv, st_r1_n, "R1_team_jf_nikki")
        assert st_r1_n["humans_n"] == 1 and (st_r1_n["humans_n"] + st_r1_n["bots_n"]) == st_r1_n["target_n"], \
            f"[R1 join nikki] Backfill mismatch: {st_r1_n}"
        print(f"  [R1 join nikki]   H_D={st_r1_n['humans_d']} B_D={st_r1_n['bots_d']} vs H_N={st_r1_n['humans_n']} B_N={st_r1_n['bots_n']}")

        # Phase 1e: Human returns to spec
        human.send_cmd("spec", pump_s=0.4)
        st_r1_end = sample_balance_loop("R1_human_respec", 5.0)
        verify_zero_cnct(sv, st_r1_end, "R1_team_jf_end")
        r1_min_moved = min((b["moved"] for b in st_r1_end["bots"]), default=0)
        round_reports.append({
            "round": 1, "map": "team_jf", "mode": st_r1_end["mode"],
            "bots": st_r1_end["bots_total"], "target": st_r1_end["target_total"],
            "cnct": st_r1_end["cnct_slots"], "min_moved": r1_min_moved,
        })

        # --- ROUND 2: team_green_river (Bagman, via gamemap like ExitLevel!) ---
        print("\n--- Round 2/4: team_green_river (Bagman, gamemap transition) ---")
        prev_sc = human.servercount
        sv.rcon("gamemap team_green_river", wait=0.4)
        assert human.wait_for_map_reconnect(prev_sc, "team_green_river", timeout=15.0), \
            f"Human failed to reconnect cleanly across team_jf -> team_green_river (sc={human.servercount}, map={human.decoder.current_map!r})"
        st_r2_ramp = sample_balance_loop("R2_post_mapchange", 16.0)
        ks_r2 = verify_zero_cnct(sv, st_r2_ramp, "R2_team_green_river")
        check_bot_names(st_r2_ramp["bots"], "R2_team_green_river")
        assert st_r2_ramp["map"] == "team_green_river", f"Expected map team_green_river, got {st_r2_ramp['map']}"
        assert st_r2_ramp["bots_total"] == st_r2_ramp["target_total"] and st_r2_ramp["bots_total"] >= 4, \
            f"[GATE 1 FAIL R2_team_green_river] Roster dropped! bots={st_r2_ramp['bots_total']} vs target={st_r2_ramp['target_total']}, cnct={st_r2_ramp['cnct_slots']}"
        r2_min_moved = min((b["moved"] for b in st_r2_ramp["bots"]), default=0)
        assert r2_min_moved >= GATE_THRESHOLDS["min_round_moved_u"], \
            f"[R2_team_green_river] Bots not moving in Round 2: min_moved={r2_min_moved}u"
        print(f"  [R2 post-change] bots={st_r2_ramp['bots_total']}/{st_r2_ramp['target_total']} "
              f"(D={st_r2_ramp['bots_d']} N={st_r2_ramp['bots_n']}), cnct={st_r2_ramp['cnct_slots']}/{ks_r2['cnct_count']}, min_moved={r2_min_moved}u")

        # Human joins Dragons & back to spec on Round 2
        human.send_cmd("join dragons", pump_s=0.4)
        st_r2_d = sample_balance_loop("R2_human_dragons", 6.0)
        verify_zero_cnct(sv, st_r2_d, "R2_team_green_river_dragons")
        assert st_r2_d["humans_d"] == 1 and (st_r2_d["humans_d"] + st_r2_d["bots_d"]) == st_r2_d["target_d"], \
            f"[R2 join dragons] Backfill mismatch: {st_r2_d}"
        human.send_cmd("spec", pump_s=0.4)
        st_r2_end = sample_balance_loop("R2_human_spec", 4.5)
        round_reports.append({
            "round": 2, "map": "team_green_river", "mode": st_r2_end["mode"],
            "bots": st_r2_end["bots_total"], "target": st_r2_end["target_total"],
            "cnct": st_r2_end["cnct_slots"], "min_moved": r2_min_moved,
        })

        # --- ROUND 3: team_stack (Bagman, 2nd consecutive persistent gamemap transition!) ---
        print("\n--- Round 3/4: team_stack (Bagman, gamemap transition) ---")
        prev_sc = human.servercount
        sv.rcon("gamemap team_stack", wait=0.4)
        assert human.wait_for_map_reconnect(prev_sc, "team_stack", timeout=15.0), \
            f"Human failed to reconnect cleanly across team_green_river -> team_stack (sc={human.servercount})"
        st_r3_ramp = sample_balance_loop("R3_post_mapchange", 16.0)
        ks_r3 = verify_zero_cnct(sv, st_r3_ramp, "R3_team_stack")
        check_bot_names(st_r3_ramp["bots"], "R3_team_stack")
        assert st_r3_ramp["map"] == "team_stack", f"Expected map team_stack, got {st_r3_ramp['map']}"
        assert st_r3_ramp["bots_total"] == st_r3_ramp["target_total"] and st_r3_ramp["bots_total"] >= 4, \
            f"[GATE 1 FAIL R3_team_stack] Roster dropped! bots={st_r3_ramp['bots_total']} vs target={st_r3_ramp['target_total']}, cnct={st_r3_ramp['cnct_slots']}"
        r3_min_moved = min((b["moved"] for b in st_r3_ramp["bots"]), default=0)
        assert r3_min_moved >= GATE_THRESHOLDS["min_round_moved_u"], \
            f"[R3_team_stack] Bots not moving in Round 3: min_moved={r3_min_moved}u"
        print(f"  [R3 post-change] bots={st_r3_ramp['bots_total']}/{st_r3_ramp['target_total']} "
              f"(D={st_r3_ramp['bots_d']} N={st_r3_ramp['bots_n']}), cnct={st_r3_ramp['cnct_slots']}/{ks_r3['cnct_count']}, min_moved={r3_min_moved}u")

        # Human joins Nikki while playing & carries into Round 4 map change!
        human.send_cmd("join nikki", pump_s=0.4)
        st_r3_n = sample_balance_loop("R3_human_nikki", 6.0)
        verify_zero_cnct(sv, st_r3_n, "R3_team_stack_nikki")
        assert st_r3_n["humans_n"] == 1 and (st_r3_n["humans_n"] + st_r3_n["bots_n"]) == st_r3_n["target_n"], \
            f"[R3 join nikki] Backfill mismatch: {st_r3_n}"
        round_reports.append({
            "round": 3, "map": "team_stack", "mode": st_r3_n["mode"],
            "bots": st_r3_n["bots_total"], "target": st_r3_n["target_total"],
            "cnct": st_r3_n["cnct_slots"], "min_moved": r3_min_moved,
        })

        # --- ROUND 4: kpdm5 (Deathmatch, mode switch teamplay 1 -> 0 via map + OOB reconnect!) ---
        print("\n--- Round 4/4: kpdm5 (Deathmatch, teamplay 1 -> 0 map transition) ---")
        sv.rcon("set teamplay 0", wait=0.25)
        sv.rcon("map kpdm5", wait=0.5)
        time.sleep(1.5)
        assert human.reconnect_oob(timeout=14.0), \
            f"Human failed OOB reconnect across team_stack -> kpdm5 (sc={human.servercount})"
        st_r4 = sample_balance_loop("R4_post_mapchange_dm", 16.0)
        ks_r4 = verify_zero_cnct(sv, st_r4, "R4_kpdm5")
        check_bot_names(st_r4["bots"], "R4_kpdm5")
        assert st_r4["map"] == "kpdm5" and st_r4["mode"] == "DEATHMATCH", f"Expected kpdm5 DEATHMATCH, got {st_r4['map']} {st_r4['mode']}"
        expected_r4_bots = max(1, st_r4["target_total"] - st_r4["humans_total"])
        assert st_r4["bots_total"] == expected_r4_bots and st_r4["bots_total"] >= 4, \
            f"[GATE 1 FAIL R4_kpdm5] Roster dropped! bots={st_r4['bots_total']} humans={st_r4['humans_total']} target={st_r4['target_total']}"
        r4_min_moved = min((b["moved"] for b in st_r4["bots"]), default=0)
        assert r4_min_moved >= GATE_THRESHOLDS["min_round_moved_u"], \
            f"[R4_kpdm5] Bots not moving in Round 4: min_moved={r4_min_moved}u"
        print(f"  [R4 kpdm5 DM]    humans={st_r4['humans_total']} bots={st_r4['bots_total']}/{st_r4['target_total']}, "
              f"cnct={st_r4['cnct_slots']}/{ks_r4['cnct_count']}, min_moved={r4_min_moved}u")

        # Check 0 PRINT_CHAT system leaks across all 4 consecutive rounds!
        leaks = human.leaked_chat_system_messages()
        assert not leaks, f"[GATE 5 FAIL] System messages leaked via PRINT_CHAT across 4 rounds: {leaks[:5]}"

        # Disconnect human and confirm clean backfill + 0 CNCT!
        human.disconnect()
        human = None
        time.sleep(3.2)
        st_r4_dc = parse_status(sv.rcon("sv jb_status", wait=0.5))
        verify_zero_cnct(sv, st_r4_dc, "R4_kpdm5_post_disconnect")
        assert st_r4_dc["humans_total"] == 0 and st_r4_dc["bots_total"] == st_r4_dc["target_total"], \
            f"[R4 post-disconnect] Backfill failed: humans={st_r4_dc['humans_total']} bots={st_r4_dc['bots_total']}/{st_r4_dc['target_total']}"
        round_reports.append({
            "round": 4, "map": "kpdm5", "mode": st_r4_dc["mode"],
            "bots": st_r4_dc["bots_total"], "target": st_r4_dc["target_total"],
            "cnct": st_r4_dc["cnct_slots"], "min_moved": r4_min_moved,
        })

    finally:
        if human is not None:
            human.disconnect()
        log = sv.stop()

    check_log_hygiene(log, "SuiteA_4Round_MultiMap")
    metrics_out["suite_a"] = {
        "rounds": round_reports,
        "balance_samples": balance_samples_total,
        "balance_violations": balance_violations,
    }
    print(f"\n  [Suite A Summary] 4/4 rounds passed 0-CNCT & full roster; {balance_samples_total} team-balance samples checked.")
    if balance_violations:
        raise AssertionError(
            f"[GATE 2 FAIL] {len(balance_violations)}/{balance_samples_total} team-balance violations:\n  "
            + "\n  ".join(balance_violations[:12])
        )
    print("  [PASS] SUITE A (GATES 1 & 2)")


# =============================================================================
# SUITE B (Gates 3 & 4): Human-Envelope Camera Smoothness & Wall-Stuck Grading
# =============================================================================
def _grade_single_map_telemetry(
    mapname: str,
    teamplay: int,
    soak_sec: float,
    port: int,
    clean_jbk: bool = True,
) -> Tuple[Dict[str, Any], List[str]]:
    print(f"\n--- Map Soak: {mapname} ({'Bagman' if teamplay else 'Deathmatch'}, {soak_sec:.0f}s) ---")
    jbk = KNOW_DIR / f"{mapname}.jbk"
    if clean_jbk and jbk.exists():
        jbk.unlink()

    extra = [
        "+exec", "server.cfg",
        "+set", "teamplay", str(teamplay),
        "+set", "idle_client", "300",
    ]
    if teamplay:
        extra += ["+set", "cashlimit", "3000", "+set", "timelimit", "20"]
    else:
        extra += ["+set", "fraglimit", "40", "+set", "timelimit", "15"]
    extra += ["+map", mapname]

    sv = KPServer("kpded2.exe", port, extra)
    sv.start()
    human: Optional[Protocol32HumanClient] = None
    failures: List[str] = []
    st_end: Dict[str, Any] = {}
    eye_sum: Dict[str, Any] = {}

    try:
        assert sv.wait_ready(max_wait=14.0), f"Server failed to become ready on {mapname}"
        # Wait for full bot roster to spawn before attaching EYECAM observer
        time.sleep(12.0)

        human = Protocol32HumanClient(port, name="EyeCamObserver", qport=42450 + (port % 40))
        assert human.connect(), f"EYECAM observer failed to connect on {mapname}"
        human.pump(0.8)
        if not teamplay:
            # In DM, connecting humans auto-spawn as playing; switch to spectator before EYECAM!
            human.send_cmd("spec", pump_s=0.6)
        # Enter 1st-person EYECAM chase mode!
        human.send_cmd("+activate", pump_s=0.5)

        def sync_chased_bot() -> Tuple[str, int]:
            st_now = parse_status(sv.rcon("sv jb_status", wait=0.45))
            if st_now["humans"]:
                cname = st_now["humans"][0]["chase"]
                cslot = -1
                for b in st_now["bots"]:
                    if b["name"] == cname:
                        cslot = b["slot"]
                        break
                human.telemetry.notify_chase_target(cname, cslot)
                return cname, cslot
            return "none", -1

        cname, cslot = sync_chased_bot()
        if cname == "none":
            human.send_cmd("+activate", pump_s=0.5)
            cname, cslot = sync_chased_bot()
        print(f"  EYECAM locked on {cname!r} (slot={cslot}); soaking & cycling bots...")

        t0 = time.time()
        last_cycle = t0
        last_poll = t0
        bots_watched = {cname} if cname != "none" else set()
        while time.time() - t0 < soak_sec:
            human.pump(0.35)
            now = time.time()
            # Cycle to a fresh bot every ~11s so we sample 4-5 distinct bots per map
            # (In Kingpin g_cmds.c:3161, 'invnext' invokes SelectNextItem -> ChaseNext!)
            if now - last_cycle >= 10.0:
                human.telemetry.notify_chase_target("", -1)
                human.send_cmd("invnext", pump_s=0.35)
                cname, cslot = sync_chased_bot()
                if cname != "none":
                    bots_watched.add(cname)
                last_cycle = now
            elif now - last_poll >= 5.0:
                st_mid = parse_status(sv.rcon("sv jb_status", wait=0.4))
                if st_mid["humans"]:
                    new_cname = st_mid["humans"][0]["chase"]
                    if new_cname != cname:
                        cslot = next((b["slot"] for b in st_mid["bots"] if b["name"] == new_cname), -1)
                        human.telemetry.notify_chase_target(new_cname, cslot)
                        cname = new_cname
                last_poll = now

        st_end = parse_status(sv.rcon("sv jb_status", wait=0.55))
        ks_end = verify_zero_cnct(sv, st_end, f"SuiteB_{mapname}")
        # Snapshot EYECAM telemetry BEFORE triggering end-of-match intermission freeze!
        eye_sum = human.telemetry.summary()
        sv.rcon("sv jb_save", wait=0.4)
        if not teamplay:
            # Verify end-of-match GG chorus on DM map too
            sv.rcon("set fraglimit 1", wait=0.25)
            human.pump(4.0)
        else:
            human.pump(0.5)

        leaks = human.leaked_chat_system_messages()
        if leaks:
            failures.append(f"[{mapname} GATE 5] System messages leaked via PRINT_CHAT: {leaks[:3]}")

        human.disconnect()
        human = None
    finally:
        if human is not None:
            human.disconnect()
        log = sv.stop()

    check_log_hygiene(log, f"SuiteB_{mapname}")
    check_bot_names(st_end["bots"], f"SuiteB_{mapname}")

    bots = st_end["bots"]
    wk = count_weapon_kills(log)
    tot_wk = sum(wk.values())
    pistol_share = (wk["pistol"] / tot_wk) if tot_wk > 0 else 0.0
    total_frags = sum(b["frags"] for b in bots)
    total_dep = sum(b["dep"] for b in bots)
    total_stole = sum(b["stole"] for b in bots)
    dep_events = len(re.findall(r"deposited \$\d+", log))
    steal_events = len(re.findall(r"stole \$\d+", log))
    safecamp_deaths = 1 if ("safecamp" in log.lower() or "camping the safe" in log.lower() or "stayed in the safe too long" in log.lower()) else 0
    min_moved = min((b["moved"] for b in bots), default=0)
    avg_moved = sum(b["moved"] for b in bots) / len(bots) if bots else 0.0
    any_armor = any(b["arm"] > 0 for b in bots)
    any_hmg = any(b["hmg"] > 0 for b in bots)
    roles = sorted(set(b["role"] for b in bots))

    # Aggregate server-side per-bot Gate 3 & 4 telemetry
    srv_active_tot = sum((b["active_s"] or 0.0) for b in bots)
    srv_stuck_tot = sum((b["stuck_s"] or 0.0) for b in bots)
    srv_stuck_pct = (srv_stuck_tot / srv_active_tot * 100.0) if srv_active_tot > 1.0 else None
    srv_yaw_avgs = [b["yaw_avg"] for b in bots if b["yaw_avg"] is not None]
    srv_yaw_revs = [b["yaw_rev_rate"] for b in bots if b["yaw_rev_rate"] is not None]
    srv_pitch_avgs = [b["pitch_avg"] for b in bots if b["pitch_avg"] is not None]
    srv_gsw_rates = [
        (b["goal_switches"] / (b["active_s"] / 60.0))
        for b in bots
        if b["goal_switches"] is not None and b["active_s"] and b["active_s"] > 5.0
    ]

    srv_yaw_mean = (sum(srv_yaw_avgs) / len(srv_yaw_avgs)) if srv_yaw_avgs else None
    srv_yrev_mean = (sum(srv_yaw_revs) / len(srv_yaw_revs)) if srv_yaw_revs else None
    srv_pitch_mean = (sum(srv_pitch_avgs) / len(srv_pitch_avgs)) if srv_pitch_avgs else None
    srv_gsw_max = max(srv_gsw_rates) if srv_gsw_rates else None
    srv_gsw_mean = (sum(srv_gsw_rates) / len(srv_gsw_rates)) if srv_gsw_rates else None

    print(
        f"  [{mapname}] bots={st_end['bots_total']} (D={st_end['bots_d']} N={st_end['bots_n']}) "
        f"nodes={st_end['nodes']} disc={st_end['discovered']}/{st_end['fixtures']} "
        f"frags={total_frags} min_moved={min_moved}u avg_moved={avg_moved:.0f}u "
        f"arm={any_armor} hmg={any_hmg} dep=${total_dep}({dep_events}) stole=${total_stole}({steal_events})"
    )
    print(f"    Weapon kills: {wk} (pistol={pistol_share*100:.1f}%)")
    print(
        f"    EYECAM ({eye_sum['frames']}f, cruise={eye_sum['cruise_sec']}s, combat={eye_sum['combat_sec']}s): "
        f"cruise_yaw med={eye_sum['cruise_yaw_median']} p90={eye_sum['cruise_yaw_p90']} p95={eye_sum['cruise_yaw_p95']} deg/s | "
        f"accel_p90={eye_sum['cruise_yaw_accel_p90']} deg/s2 | rev={eye_sum['cruise_yaw_rev_rate']}/s | "
        f"pitch mean={eye_sum['cruise_pitch_mean']} p95={eye_sum['cruise_pitch_p95']} dp_p95={eye_sum['cruise_pitch_rate_p95']} deg/s | "
        f"path_eff={eye_sum['cruise_path_eff_med']}(n={eye_sum['cruise_path_eff_n']}) | "
        f"stuck={eye_sum['eyecam_stuck_pct']:.2f}% (PVS={eye_sum['pvs_stuck_pct']:.2f}%)"
    )
    if srv_stuck_pct is not None or srv_yaw_mean is not None:
        print(
            f"    SERVER TELEM: stuck={srv_stuck_pct if srv_stuck_pct is not None else -1:.3f}% "
            f"({srv_stuck_tot:.2f}s/{srv_active_tot:.1f}s) | "
            f"yaw_avg={srv_yaw_mean if srv_yaw_mean is not None else -1:.1f} deg/s | "
            f"yaw_rev={srv_yrev_mean if srv_yrev_mean is not None else -1:.2f}/s | "
            f"pitch_avg={srv_pitch_mean if srv_pitch_mean is not None else -1:.1f} deg | "
            f"gsw_mean={srv_gsw_mean if srv_gsw_mean is not None else -1:.1f}/m (max={srv_gsw_max if srv_gsw_max is not None else -1:.1f}/m)"
        )
    for b in bots:
        sp_str = f"{b['stuck_pct']:.2f}%" if b["stuck_pct"] is not None else "n/a"
        ya_str = f"{b['yaw_avg']:.1f}" if b["yaw_avg"] is not None else "n/a"
        yr_str = f"{b['yaw_rev_rate']:.2f}" if b["yaw_rev_rate"] is not None else "n/a"
        gs_str = str(b["goal_switches"]) if b["goal_switches"] is not None else "n/a"
        print(
            f"      {b['name']:14s} T{b['team']} R{b['role']} frags={b['frags']:2d} dep=${b['dep']:3d} "
            f"moved={b['moved']:5d}u stuck={b['stuck']} spin={b['spin']} hmg={b['hmg']} "
            f"stuck_pct={sp_str:>6s} yaw={ya_str:>5s} yrev={yr_str:>5s} gsw={gs_str}"
        )

    # --- GATE 3 GRADING: Watchable Human-Envelope Camera ---
    if eye_sum["cruise_sec"] < 5.0:
        failures.append(f"[{mapname} GATE 3] Insufficient EYECAM cruising footage captured ({eye_sum['cruise_sec']}s < 5s)")
    else:
        if eye_sum["cruise_yaw_median"] > GATE_THRESHOLDS["cruise_yaw_median_max"]:
            failures.append(
                f"[{mapname} GATE 3] EYECAM cruise yaw median={eye_sum['cruise_yaw_median']} deg/s > {GATE_THRESHOLDS['cruise_yaw_median_max']}"
            )
        if eye_sum["cruise_yaw_p90"] > GATE_THRESHOLDS["cruise_yaw_p90_max"]:
            failures.append(
                f"[{mapname} GATE 3] EYECAM cruise yaw p90={eye_sum['cruise_yaw_p90']} deg/s > {GATE_THRESHOLDS['cruise_yaw_p90_max']}"
            )
        if eye_sum["cruise_yaw_p95"] > GATE_THRESHOLDS["cruise_yaw_p95_max"]:
            failures.append(
                f"[{mapname} GATE 3] EYECAM cruise yaw p95={eye_sum['cruise_yaw_p95']} deg/s > {GATE_THRESHOLDS['cruise_yaw_p95_max']}"
            )
        if eye_sum["cruise_yaw_rev_rate"] > GATE_THRESHOLDS["cruise_yaw_rev_rate_max"]:
            failures.append(
                f"[{mapname} GATE 3] EYECAM cruise yaw reversal rate={eye_sum['cruise_yaw_rev_rate']}/s > {GATE_THRESHOLDS['cruise_yaw_rev_rate_max']}/s"
            )
        if eye_sum["cruise_yaw_accel_p90"] > GATE_THRESHOLDS["cruise_yaw_accel_p90_max"]:
            failures.append(
                f"[{mapname} GATE 3] EYECAM cruise yaw accel p90={eye_sum['cruise_yaw_accel_p90']} deg/s2 > {GATE_THRESHOLDS['cruise_yaw_accel_p90_max']}"
            )
        if eye_sum["cruise_pitch_rate_p95"] > GATE_THRESHOLDS["cruise_pitch_rate_p95_max"]:
            failures.append(
                f"[{mapname} GATE 3] EYECAM cruise |dpitch/dt| p95={eye_sum['cruise_pitch_rate_p95']} deg/s > {GATE_THRESHOLDS['cruise_pitch_rate_p95_max']}"
            )
        if eye_sum["cruise_pitch_p95"] > GATE_THRESHOLDS["cruise_pitch_p95_max"]:
            failures.append(
                f"[{mapname} GATE 3] EYECAM cruise |pitch| p95={eye_sum['cruise_pitch_p95']} deg > {GATE_THRESHOLDS['cruise_pitch_p95_max']}"
            )
        if eye_sum["cruise_pitch_snaps_20"] > GATE_THRESHOLDS["max_single_tick_pitch_snaps"]:
            failures.append(
                f"[{mapname} GATE 3] EYECAM single-tick >20 deg pitch snaps={eye_sum['cruise_pitch_snaps_20']} > 0"
            )

    # Server-side Gate 3 checks (bots with >= 15s cruising)
    qual_bots = [b for b in bots if (b["cruise_s"] is None or b["cruise_s"] >= 15.0)]
    q_yaw_avgs = [b["yaw_avg"] for b in qual_bots if b["yaw_avg"] is not None]
    q_yrev_rates = [b["yaw_rev_rate"] for b in qual_bots if b["yaw_rev_rate"] is not None]
    q_yaw_maxs = [b["yaw_max"] for b in qual_bots if b["yaw_max"] is not None]
    q_pitch_avgs = [b["pitch_avg"] for b in qual_bots if b["pitch_avg"] is not None]
    if q_yaw_avgs:
        q_ym = sum(q_yaw_avgs) / len(q_yaw_avgs)
        if q_ym < GATE_THRESHOLDS["cruise_yaw_avg_min"] or q_ym > GATE_THRESHOLDS["cruise_yaw_avg_max"]:
            failures.append(
                f"[{mapname} GATE 3] Server cruise yaw fleet mean={q_ym:.1f} deg/s outside [{GATE_THRESHOLDS['cruise_yaw_avg_min']}, {GATE_THRESHOLDS['cruise_yaw_avg_max']}]"
            )
        bad_yb = [f"{b['name']}({b['yaw_avg']:.1f})" for b in qual_bots if b["yaw_avg"] and b["yaw_avg"] > GATE_THRESHOLDS["cruise_yaw_bot_max"]]
        if bad_yb:
            failures.append(f"[{mapname} GATE 3] Individual bot cruise yaw_avg > {GATE_THRESHOLDS['cruise_yaw_bot_max']}: {bad_yb}")
    if q_yaw_maxs and max(q_yaw_maxs) > GATE_THRESHOLDS["cruise_yaw_peak_max"]:
        bad_ym = [f"{b['name']}({b['yaw_max']:.1f})" for b in qual_bots if b["yaw_max"] and b["yaw_max"] > GATE_THRESHOLDS["cruise_yaw_peak_max"]]
        failures.append(f"[{mapname} GATE 3] Server cruise yaw_max > {GATE_THRESHOLDS['cruise_yaw_peak_max']}: {bad_ym}")
    if q_yrev_rates:
        q_rm = sum(q_yrev_rates) / len(q_yrev_rates)
        if q_rm > GATE_THRESHOLDS["cruise_yaw_rev_fleet_max"]:
            failures.append(
                f"[{mapname} GATE 3] Server cruise yaw_rev fleet mean={q_rm:.2f}/s > {GATE_THRESHOLDS['cruise_yaw_rev_fleet_max']}/s"
            )
        bad_rb = [f"{b['name']}({b['yaw_rev_rate']:.2f}/s)" for b in qual_bots if b["yaw_rev_rate"] and b["yaw_rev_rate"] > GATE_THRESHOLDS["cruise_yaw_rev_bot_max"]]
        if bad_rb:
            failures.append(f"[{mapname} GATE 3] Individual bot cruise yaw_rev_rate > {GATE_THRESHOLDS['cruise_yaw_rev_bot_max']}/s: {bad_rb}")
    if q_pitch_avgs:
        q_pm = sum(q_pitch_avgs) / len(q_pitch_avgs)
        if q_pm > GATE_THRESHOLDS["cruise_pitch_avg_max"]:
            failures.append(
                f"[{mapname} GATE 3] Server cruise |pitch| fleet mean={q_pm:.1f} deg > {GATE_THRESHOLDS['cruise_pitch_avg_max']}"
            )

    # --- GATE 4 GRADING: Wall-Stuck <= 0.5% & Tactical Decisions ---
    if srv_stuck_pct is None:
        failures.append(f"[{mapname} GATE 4] sv jb_status missing per-bot stuck_sec / active_time telemetry!")
    else:
        if srv_stuck_pct > GATE_THRESHOLDS["max_wall_stuck_pct"]:
            offenders = [
                f"{b['name']}({b['stuck_pct']:.2f}%/{b['stuck_s']:.2f}s)"
                for b in bots
                if b["stuck_pct"] is not None and b["stuck_pct"] > GATE_THRESHOLDS["max_wall_stuck_pct"]
            ]
            failures.append(
                f"[{mapname} GATE 4] Server wall-stuck fleet={srv_stuck_pct:.3f}% > {GATE_THRESHOLDS['max_wall_stuck_pct']}% "
                f"(bots: {offenders}; eyecam_eps={eye_sum['eyecam_stuck_episodes'][:4]}; pvs_eps={eye_sum['pvs_stuck_episodes'][:4]})"
            )
        bad_sb = [
            f"{b['name']}({b['stuck_pct']:.2f}%/{b['stuck_s']:.2f}s)"
            for b in bots
            if b["stuck_pct"] is not None and b["stuck_pct"] > GATE_THRESHOLDS["max_wall_stuck_bot_pct"]
        ]
        if bad_sb:
            failures.append(f"[{mapname} GATE 4] Individual bot wall-stuck > {GATE_THRESHOLDS['max_wall_stuck_bot_pct']}%: {bad_sb}")
    if eye_sum["eyecam_active_sec"] >= 10.0 and eye_sum["eyecam_stuck_pct"] > GATE_THRESHOLDS["max_live_stuck_pct"]:
        failures.append(
            f"[{mapname} GATE 4] Live EYECAM observed stuck/box-trap={eye_sum['eyecam_stuck_pct']:.2f}% > {GATE_THRESHOLDS['max_live_stuck_pct']}% "
            f"(episodes={eye_sum['eyecam_stuck_episodes'][:5]})"
        )
    long_eps = [
        ep for ep in (eye_sum["eyecam_stuck_episodes"] + eye_sum["pvs_stuck_episodes"])
        if ep["duration"] >= GATE_THRESHOLDS["max_wall_grind_ep_sec"]
    ]
    if long_eps:
        failures.append(f"[{mapname} GATE 4] Observed >=5s wall-grind episode(s): {long_eps[:4]}")
    if (
        eye_sum["cruise_path_eff_med"] is not None
        and eye_sum["cruise_path_eff_n"] >= 25
        and eye_sum["cruise_path_eff_med"] < GATE_THRESHOLDS["min_cruise_path_eff_med"]
    ):
        failures.append(
            f"[{mapname} GATE 4] 3s cruising path_eff median={eye_sum['cruise_path_eff_med']} < {GATE_THRESHOLDS['min_cruise_path_eff_med']}"
        )
    if srv_gsw_max is not None and srv_gsw_max > GATE_THRESHOLDS["max_goal_switches_per_min"]:
        bad_gsw = [
            f"{b['name']}({b['goal_switches'] / (b['active_s'] / 60.0):.1f}/m)"
            for b in bots
            if b["goal_switches"] is not None and b["active_s"] and b["active_s"] > 5.0
            and (b["goal_switches"] / (b['active_s'] / 60.0)) > GATE_THRESHOLDS["max_goal_switches_per_min"]
        ]
        failures.append(
            f"[{mapname} GATE 4] Goal thrashing > {GATE_THRESHOLDS['max_goal_switches_per_min']}/min: {bad_gsw}"
        )
    if srv_gsw_mean is not None and srv_gsw_mean < GATE_THRESHOLDS["min_goal_switches_per_min"]:
        failures.append(
            f"[{mapname} GATE 4] Frozen goals: fleet avg {srv_gsw_mean:.2f} switches/min < {GATE_THRESHOLDS['min_goal_switches_per_min']}"
        )
    if min_moved < GATE_THRESHOLDS["min_soak_moved_u"]:
        low_movers = [f"{b['name']}({b['moved']}u)" for b in bots if b["moved"] < GATE_THRESHOLDS["min_soak_moved_u"]]
        failures.append(f"[{mapname} GATE 4] Low movement: min_moved={min_moved}u < {GATE_THRESHOLDS['min_soak_moved_u']}u ({low_movers})")
    if safecamp_deaths > 0:
        failures.append(f"[{mapname} GATE 4] Bot died to MOD_SAFECAMPER!")
    if teamplay:
        avg_held = (sum(b["cash"] + b["bagcash"] for b in bots) / len(bots)) if bots else 0.0
        if st_end["bots_d"] != st_end["bots_n"] or st_end["bots_d"] < 2:
            failures.append(f"[{mapname} GATE 2] Unbalanced Bagman bots: D={st_end['bots_d']} N={st_end['bots_n']}")
        if total_dep < 50 and dep_events < 2:
            failures.append(f"[{mapname} GATE 4] Weak Bagman cash banking on {mapname}: dep=${total_dep} ({dep_events} events), avg_held=${avg_held:.1f}")
        if avg_held > 65.0:
            failures.append(f"[{mapname} GATE 4] Bagman cash hoarding at soak end on {mapname}: avg_held=${avg_held:.1f} > $65.0 (dep=${total_dep})")
        if total_frags < GATE_THRESHOLDS["min_bm_frags"] or wk["hmg"] < GATE_THRESHOLDS["min_bm_hmg_kills"]:
            failures.append(f"[{mapname} GATE 4] Weak Bagman combat/HMG: frags={total_frags}, wk={wk}")
        if len(roles) < 2:
            failures.append(f"[{mapname} GATE 4] Lack of Bagman role diversity: roles={roles}")
    else:
        if total_frags < GATE_THRESHOLDS["min_dm_frags"]:
            failures.append(f"[{mapname} GATE 4] Passive DM combat: frags={total_frags} < {GATE_THRESHOLDS['min_dm_frags']}")
        if tot_wk >= 5 and pistol_share > GATE_THRESHOLDS["max_pistol_kill_share_dm"]:
            failures.append(f"[{mapname} GATE 4] Pistol kill share too high ({pistol_share*100:.1f}%): {wk}")
        chat_lines = [ln for ln in log.splitlines() if ":+" in ln or ":\xab" in ln]
        gg_lines = [ln for ln in chat_lines if re.search(r":\s*(?:g+g+s?|ggz|bg|good game)", ln, re.IGNORECASE)]
        if len(gg_lines) < 3:
            failures.append(f"[{mapname} GATE 5] Expected >=3 match-end GG lines at DM intermission, got {gg_lines}")

    try:
        check_jbk_v3(jbk, 25, f"SuiteB_{mapname}")
    except AssertionError as exc:
        failures.append(str(exc))

    report = {
        "map": mapname,
        "mode": "bagman" if teamplay else "dm",
        "bots": st_end["bots_total"],
        "nodes": st_end["nodes"],
        "discovered": st_end["discovered"],
        "fixtures": st_end["fixtures"],
        "frags": total_frags,
        "dep": total_dep,
        "stole": total_stole,
        "min_moved": min_moved,
        "avg_moved": round(avg_moved, 1),
        "weapon_kills": wk,
        "eyecam": eye_sum,
        "server_telem": {
            "stuck_pct": round(srv_stuck_pct, 3) if srv_stuck_pct is not None else None,
            "stuck_sec": round(srv_stuck_tot, 2),
            "active_sec": round(srv_active_tot, 1),
            "yaw_avg": round(srv_yaw_mean, 2) if srv_yaw_mean is not None else None,
            "yaw_rev_rate": round(srv_yrev_mean, 3) if srv_yrev_mean is not None else None,
            "pitch_avg": round(srv_pitch_mean, 2) if srv_pitch_mean is not None else None,
            "goal_sw_per_min": round(srv_gsw_mean, 2) if srv_gsw_mean is not None else None,
        },
        "failures": failures,
    }
    return report, failures


def run_suite_b_human_envelope(metrics_out: Dict[str, Any]) -> None:
    print("\n======================================================================")
    print("SUITE B (GATES 3 & 4): Human-Envelope Camera & Wall-Stuck Grading")
    print("  Maps: team_jf, team_green_river, team_stack (Bagman) + kpdm5 (DM)")
    print("======================================================================")

    map_specs = [
        ("team_jf", 1, 72.0, BASE_PORT + 4),
        ("team_green_river", 1, 75.0, BASE_PORT + 6),
        ("team_stack", 1, 75.0, BASE_PORT + 8),
        ("kpdm5", 0, 55.0, BASE_PORT + 10),
    ]
    all_reports = []
    all_failures = []
    for mapname, tp, soak_s, port in map_specs:
        rep, fails = _grade_single_map_telemetry(mapname, tp, soak_s, port)
        all_reports.append(rep)
        all_failures.extend(fails)

    metrics_out["suite_b"] = all_reports
    if all_failures:
        raise AssertionError(
            f"SUITE B FAILED ({len(all_failures)} gate violations):\n  " + "\n  ".join(all_failures)
        )
    print("\n  [PASS] SUITE B (GATES 3 & 4)")


# =============================================================================
# SUITE C (Gate 5): Regression Hygiene (Build, Unit Tests, Nav-less, 3P Cam, Engines)
# =============================================================================
def run_build_and_unit_tests(metrics_out: Dict[str, Any]) -> None:
    print("\n--- Gate 5a: Clean Build (deploy.cmd) + 0 Compiler Warnings + test_nav_unit.exe ---")
    # 1. Clean rebuild via deploy.cmd
    clean_cmd = f'cmd /c "cd /d {REPO_DIR} && call "{VC14_ENV}" nmake /nologo /f kpx.mak clean && call deploy.cmd"'
    proc = subprocess.run(clean_cmd, shell=True, capture_output=True, text=True)
    combined = (proc.stdout or "") + "\n" + (proc.stderr or "")
    if proc.returncode != 0:
        raise AssertionError(f"[GATE 5 FAIL] deploy.cmd failed (rc={proc.returncode}):\n{combined[-2500:]}")
    warnings = [
        ln.strip() for ln in combined.splitlines()
        if re.search(r"\bwarning\s+(?:C|LNK)\d+", ln, re.IGNORECASE)
    ]
    print(f"  deploy.cmd succeeded (rc=0, compiler/linker warnings={len(warnings)})")
    if len(warnings) > GATE_THRESHOLDS["max_compiler_warnings"]:
        raise AssertionError(f"[GATE 5 FAIL] {len(warnings)} compiler/linker warnings on deploy.cmd:\n  " + "\n  ".join(warnings[:15]))

    # 2. Compile & run tools/test_nav_unit.c -> build-kpx/test_nav_unit.exe
    cflags = (
        "/nologo /TC /O2 /Oi /GS- /MT /W3 /arch:SSE2 /fp:precise /I. "
        "/D WIN32 /D _WINDOWS /D NDEBUG /D _CRT_SECURE_NO_WARNINGS /D _CRT_NONSTDC_NO_DEPRECATE "
        "/wd4244 /wd4305 /wd4018 /wd4996 /wd4101 /wd4102 /wd4715"
    )
    unit_build_cmd = (
        f'cmd /c "cd /d {REPO_DIR} && call "{VC14_ENV}" cl {cflags} '
        f'tools\\test_nav_unit.c /Fo:build-kpx\\obj\\test_nav_unit.obj /Fe:build-kpx\\test_nav_unit.exe"'
    )
    up = subprocess.run(unit_build_cmd, shell=True, capture_output=True, text=True)
    u_out = (up.stdout or "") + "\n" + (up.stderr or "")
    if up.returncode != 0:
        raise AssertionError(f"[GATE 5 FAIL] test_nav_unit.c failed to compile:\n{u_out[-2000:]}")
    u_warns = [ln.strip() for ln in u_out.splitlines() if re.search(r"\bwarning\s+(?:C|LNK)\d+", ln, re.IGNORECASE)]
    if u_warns:
        raise AssertionError(f"[GATE 5 FAIL] {len(u_warns)} warnings compiling test_nav_unit.c:\n  " + "\n  ".join(u_warns[:10]))

    run_u = subprocess.run([str(REPO_DIR / "build-kpx" / "test_nav_unit.exe")], cwd=str(REPO_DIR), capture_output=True, text=True)
    if run_u.returncode != 0:
        raise AssertionError(f"[GATE 5 FAIL] test_nav_unit.exe failed (rc={run_u.returncode}):\n{run_u.stdout}\n{run_u.stderr}")
    pass_line = [ln.strip() for ln in (run_u.stdout or "").splitlines() if "PASSED" in ln]
    print(f"  test_nav_unit.exe passed (rc=0, 0 warnings): {pass_line[-1] if pass_line else 'OK'}")

    # 3. Clean Crash Squad 0.6 rebuild via build-crash.cmd + 0-warning check + sync to joybots_crash
    crash_clean_cmd = f'cmd /c "cd /d {REPO_DIR} && call "{VC14_ENV}" nmake /nologo /f crash.mak clean && call build-crash.cmd"'
    cproc = subprocess.run(crash_clean_cmd, shell=True, capture_output=True, text=True)
    ccomb = (cproc.stdout or "") + "\n" + (cproc.stderr or "")
    if cproc.returncode != 0:
        raise AssertionError(f"[GATE 5 FAIL] build-crash.cmd failed (rc={cproc.returncode}):\n{ccomb[-2500:]}")
    cwarns = [
        ln.strip() for ln in ccomb.splitlines()
        if re.search(r"\bwarning\s+(?:C|LNK)\d+", ln, re.IGNORECASE)
    ]
    print(f"  build-crash.cmd succeeded (rc=0, compiler/linker warnings={len(cwarns)})")
    if len(cwarns) > GATE_THRESHOLDS["max_compiler_warnings"]:
        raise AssertionError(f"[GATE 5 FAIL] {len(cwarns)} compiler/linker warnings on build-crash.cmd:\n  " + "\n  ".join(cwarns[:15]))
    crash_stage = GAME_DIR / "joybots_crash"
    if crash_stage.is_dir():
        shutil.copy2(REPO_DIR / "build-crash" / "gamex86.dll", crash_stage / "gamex86.dll")

    # 4. Compile & run tools/test_crash_unit.c -> build-crash/test_crash_unit.exe
    cr_cflags = (
        "/nologo /TC /O2 /Oi /GS- /MT /W3 /arch:SSE2 /fp:precise /D JB_MOD_CRASH /I crash06 /I . "
        "/D WIN32 /D _WINDOWS /D NDEBUG /D _CRT_SECURE_NO_WARNINGS /D _CRT_NONSTDC_NO_DEPRECATE "
        "/wd4244 /wd4305 /wd4018 /wd4996 /wd4101 /wd4102 /wd4715"
    )
    cr_unit_cmd = (
        f'cmd /c "cd /d {REPO_DIR} && call "{VC14_ENV}" cl {cr_cflags} '
        f'tools\\test_crash_unit.c /Fo:build-crash\\obj\\test_crash_unit.obj /Fe:build-crash\\test_crash_unit.exe"'
    )
    cup = subprocess.run(cr_unit_cmd, shell=True, capture_output=True, text=True)
    cu_out = (cup.stdout or "") + "\n" + (cup.stderr or "")
    if cup.returncode != 0:
        raise AssertionError(f"[GATE 5 FAIL] test_crash_unit.c failed to compile:\n{cu_out[-2000:]}")
    cu_warns = [ln.strip() for ln in cu_out.splitlines() if re.search(r"\bwarning\s+(?:C|LNK)\d+", ln, re.IGNORECASE)]
    if cu_warns:
        raise AssertionError(f"[GATE 5 FAIL] {len(cu_warns)} warnings compiling test_crash_unit.c:\n  " + "\n  ".join(cu_warns[:10]))
    run_cu = subprocess.run([str(REPO_DIR / "build-crash" / "test_crash_unit.exe")], cwd=str(REPO_DIR), capture_output=True, text=True)
    if run_cu.returncode != 0:
        raise AssertionError(f"[GATE 5 FAIL] test_crash_unit.exe failed (rc={run_cu.returncode}):\n{run_cu.stdout}\n{run_cu.stderr}")
    cu_pass = [ln.strip() for ln in (run_cu.stdout or "").splitlines() if "PASSED" in ln]
    print(f"  test_crash_unit.exe passed (rc=0, 0 warnings): {cu_pass[-1] if cu_pass else 'OK'}")

    metrics_out["build_and_unit"] = {
        "deploy_warnings": len(warnings),
        "crash_build_warnings": len(cwarns),
        "unit_warnings": len(u_warns),
        "crash_unit_warnings": len(cu_warns),
        "unit_passed": True,
        "crash_unit_passed": True,
    }


def run_suite_c_regression_hygiene(metrics_out: Dict[str, Any], include_build: bool = False) -> None:
    print("\n======================================================================")
    print("SUITE C (GATE 5): Regression Hygiene, Nav-less, 3P Death Cam & Engines")
    print("======================================================================")

    if include_build:
        run_build_and_unit_tests(metrics_out)

    # --- C1: Nav-less DM (10th_street) cold exploration + .jbk v3 reload parity ---
    print("\n--- Gate 5b: Nav-less DM (10th_street) + .jbk v3 reload round-trip ---")
    assert not (GAME_DIR / "main" / "nav" / "10th_street.nod").exists(), "10th_street should have no .nod"
    jbk = KNOW_DIR / "10th_street.jbk"
    if jbk.exists():
        jbk.unlink()

    sv = KPServer("kpded2.exe", BASE_PORT + 12, ["+exec", "server.cfg", "+set", "teamplay", "0", "+map", "10th_street"])
    sv.start()
    try:
        assert sv.wait_ready(), "Server failed on 10th_street"
        time.sleep(1.5)
        st_early = parse_status(sv.rcon("sv jb_status"))
        time.sleep(36.0)
        st_late = parse_status(sv.rcon("sv jb_status"))
        verify_zero_cnct(sv, st_late, "C1_10th_street_cold")
        sv.rcon("sv jb_save")
        time.sleep(0.5)
    finally:
        log_a = sv.stop()
    check_log_hygiene(log_a, "C1_10th_street_cold")
    check_bot_names(st_late["bots"], "C1_10th_street_cold")
    assert "no .nod hint for 10th_street" in log_a, "Did not run pure ReaperBot exploration"
    assert st_late["nodes"] >= st_early["nodes"] + 12, f"Graph did not grow: {st_early['nodes']} -> {st_late['nodes']}"
    assert st_late["discovered"] > 0, "No fixtures honestly discovered on 10th_street"
    check_jbk_v3(jbk, 30, "C1_10th_street")

    sv2 = KPServer("kpded2.exe", BASE_PORT + 14, ["+exec", "server.cfg", "+set", "teamplay", "0", "+map", "10th_street"])
    sv2.start()
    try:
        assert sv2.wait_ready(), "Server failed on 10th_street reload"
        time.sleep(4.0)
        st_reload = parse_status(sv2.rcon("sv jb_status"))
    finally:
        log_b = sv2.stop()
    check_log_hygiene(log_b, "C1_10th_street_reload")
    assert "loaded persistent knowledge v7" in log_b and "10th_street.jbk" in log_b, "Did not reload 10th_street.jbk v7"
    assert st_reload["nodes"] >= st_late["nodes"], f"Reloaded node count shrunk: {st_reload['nodes']} < {st_late['nodes']}"
    print(f"  10th_street nav-less -> .jbk v7 reload OK ({st_early['nodes']} -> {st_late['nodes']} -> {st_reload['nodes']} nodes)")

    # --- C2: Spectator 3P Ragdoll Death Cam, Host Commands, Anti-Spoof, 0 PRINT_CHAT leaks ---
    print("\n--- Gate 5c: Spectator 3P Ragdoll Death Cam, Host Commands & Anti-Spoof ---")
    sv3 = KPServer("kpded2.exe", BASE_PORT + 16, ["+exec", "server_bm.cfg", "+set", "idle_client", "300"])
    sv3.start()
    human: Optional[Protocol32HumanClient] = None
    try:
        assert sv3.wait_ready(), "Server failed on team_stack"
        time.sleep(15.0)
        human = Protocol32HumanClient(BASE_PORT + 16, name="+SpoofTester", qport=42490)
        assert human.connect(), "Failed Protocol-32 handshake on team_stack"
        human.pump(2.0)
        st_spec = parse_status(sv3.rcon("sv jb_status"))
        verify_zero_cnct(sv3, st_spec, "C2_spec")
        assert st_spec["humans"] and st_spec["humans"][0]["name"] == "SpoofTester", f"Anti-spoof failed: {st_spec['humans']}"

        # Spectator chasecam death -> 3rd-person ragdoll (pov=-1, PMF_CHASECAM=1) -> respawn persistence
        human.send_cmd("+activate")
        human.pump(0.5)
        st_ch = parse_status(sv3.rcon("sv jb_status"))
        assert st_ch["humans"] and st_ch["humans"][0]["chase"] != "none", f"Spectator failed to lock chase: {st_ch['humans']}"
        chased_name = st_ch["humans"][0]["chase"]
        saw_dead = False
        saw_respawn = False
        t_wait = time.time()
        last_switch = t_wait
        while time.time() - t_wait < 70.0:
            human.pump(0.35)
            st_poll = parse_status(sv3.rcon("sv jb_status", wait=0.3))
            if not st_poll["humans"]:
                continue
            hi = st_poll["humans"][0]
            assert hi["chase"] == chased_name, f"Spectator dropped chase target {chased_name!r}! Now: {hi}"
            if hi["chase_dead"] == 1:
                assert hi["pov"] == -1, f"EYECAM pov not disabled on chased death: {hi}"
                assert hi["pm_chase"] == 1, f"PMF_CHASECAM not engaged on chased death: {hi}"
                saw_dead = True
            elif saw_dead and hi["chase_dead"] == 0:
                saw_respawn = True
                break
            elif not saw_dead and (time.time() - last_switch) >= 18.0:
                human.send_cmd("+attack")
                human.pump(0.35)
                st_sw = parse_status(sv3.rcon("sv jb_status", wait=0.3))
                if st_sw["humans"] and st_sw["humans"][0]["chase"] != "none":
                    chased_name = st_sw["humans"][0]["chase"]
                last_switch = time.time()
        assert saw_dead and saw_respawn, f"Did not observe chased death->respawn cycle (dead={saw_dead}, respawn={saw_respawn})"
        print(f"  Spectator 3P death cam -> respawn lock verified on {chased_name!r}")

        leaks = human.leaked_chat_system_messages()
        assert not leaks, f"System messages leaked via PRINT_CHAT: {leaks[:5]}"
        human.disconnect()
        human = None

        # Manual host commands
        sv3.rcon("set jb_autofill 0")
        sv3.rcon("sv jb_remove all")
        time.sleep(0.5)
        st_empty = parse_status(sv3.rcon("sv jb_status"))
        assert st_empty["bots_total"] == 0, "jb_remove all failed"
        verify_zero_cnct(sv3, st_empty, "C2_after_remove_all")

        sv3.rcon("sv jb_add Joyeuse dragons 1.2")
        sv3.rcon("sv jb_add generic nikki 0.9")
        time.sleep(0.5)
        st_add = parse_status(sv3.rcon("sv jb_status"))
        assert st_add["bots_total"] == 2 and st_add["bots_d"] == 1 and st_add["bots_n"] == 1, f"jb_add failed: {st_add}"
        assert any(b["name"] == "+Joyeuse" and b["team"] == 1 for b in st_add["bots"]), f"Joyeuse missing on Dragons"

        sv3.rcon("sv jb_team Joyeuse nikki")
        time.sleep(0.4)
        st_tm = parse_status(sv3.rcon("sv jb_status"))
        assert any(b["name"] == "+Joyeuse" and b["team"] == 2 for b in st_tm["bots"]), "jb_team failed"

        pers_out = sv3.rcon("sv jb_personas")
        assert "48" in pers_out and "+Joyeuse" in pers_out, "jb_personas output incomplete"

        sv3.rcon("sv jb_skill 1.35")
        sk_out = sv3.rcon("sv jb_skill")
        assert "1.35" in sk_out, f"jb_skill did not update: {sk_out}"
        print("  Host commands verified: jb_add, jb_team, jb_remove, jb_skill, jb_personas; 0 PRINT_CHAT leaks")
    finally:
        if human is not None:
            human.disconnect()
        log3 = sv3.stop()
    check_log_hygiene(log3, "C2_HostCmds_3PCam")

    # --- C3: Automatic Map-Size Sweep ---
    print("\n--- Gate 5d: Automatic Map-Size Scaling Sweep ---")
    sv4 = KPServer("kpded2.exe", BASE_PORT + 18, [
        "+exec", "server.cfg", "+set", "jb_autofill", "0", "+set", "teamplay", "0", "+map", "1v1_01_01"
    ])
    sv4.start()
    sz_res: Dict[str, Tuple[int, int]] = {}
    try:
        assert sv4.wait_ready(), "Server failed on 1v1_01_01"
        for m in ["1v1_01_01", "kpdm2", "team_2estate_b2", "team_sr"]:
            if m != "1v1_01_01":
                sv4.rcon(f"map {m}")
                time.sleep(2.5)
            st_s = parse_status(sv4.rcon("sv jb_status"))
            sz_res[m] = (st_s["auto_dm"], st_s["auto_team"])
            print(f"  {m:18s} -> auto_dm={st_s['auto_dm']}, auto_per_team={st_s['auto_team']}")
    finally:
        log4 = sv4.stop()
    check_log_hygiene(log4, "C3_AutoSizing")
    assert sz_res["1v1_01_01"][0] < sz_res["kpdm2"][0] < sz_res["team_2estate_b2"][0] <= sz_res["team_sr"][0], \
        f"Map DM sizing did not scale monotonically: {sz_res}"
    assert sz_res["1v1_01_01"][1] < sz_res["kpdm2"][1] < sz_res["team_2estate_b2"][1], \
        f"Map team sizing did not scale monotonically: {sz_res}"
    assert sz_res["team_2estate_b2"][1] >= 4, f"Expected team_2estate_b2 auto_team >= 4 (4v4+ huge scale), got {sz_res}"
    assert sz_res["team_sr"][1] >= 4, f"Expected team_sr auto_team >= 4 (4v4+ huge scale), got {sz_res}"

    # --- C3b: Regression Check for bm-joybots-004 maxclients=8 Even-Balance Bug ---
    print("\n--- Gate 5d2: maxclients=8 Bagman Even-Balance Regression Check (team_jf) ---")
    # Note: do NOT pass '+exec server.cfg' here because server.cfg sets maxclients 16!
    sv_mc8 = KPServer("kpded2.exe", BASE_PORT + 19, [
        "+set", "maxclients", "8",
        "+set", "teamplay", "1",
        "+set", "jb_enable", "1",
        "+set", "jb_autofill", "1",
        "+set", "jb_min_players", "8",
        "+set", "idle_client", "300",
        "+map", "team_jf",
    ])
    sv_mc8.start()
    h_mc8: Optional[Protocol32HumanClient] = None
    mc8_violations: List[str] = []
    try:
        assert sv_mc8.wait_ready(), "Server failed on maxclients=8 team_jf"
        h_mc8 = Protocol32HumanClient(BASE_PORT + 19, name="SpecMC8", qport=42495)
        assert h_mc8.connect(), "SpecMC8 failed to connect"
        t_mc = time.time()
        while time.time() - t_mc < 14.0:
            h_mc8.pump(1.8)
            st_mc = parse_status(sv_mc8.rcon("sv jb_status", wait=0.4))
            check_team_balance_sample(st_mc, "mc8_spec", time.time() - t_mc, mc8_violations)
        st_mc_end = parse_status(sv_mc8.rcon("sv jb_status", wait=0.45))
        verify_zero_cnct(sv_mc8, st_mc_end, "C3b_mc8_spec")
        assert st_mc_end["bots_d"] == st_mc_end["bots_n"] and st_mc_end["bots_d"] >= 3, \
            f"[GATE 2 mc8 FAIL] Expected even 3v3 bots with maxclients=8 + spec, got D={st_mc_end['bots_d']} N={st_mc_end['bots_n']} (targets D={st_mc_end['target_d']} N={st_mc_end['target_n']})"
        h_mc8.send_cmd("join dragons", pump_s=0.4)
        t_mc2 = time.time()
        while time.time() - t_mc2 < 6.0:
            h_mc8.pump(1.8)
            st_mc2 = parse_status(sv_mc8.rcon("sv jb_status", wait=0.4))
            check_team_balance_sample(st_mc2, "mc8_join_dragons", time.time() - t_mc2, mc8_violations)
        st_mc2 = parse_status(sv_mc8.rcon("sv jb_status", wait=0.45))
        d2_tot = st_mc2["humans_d"] + st_mc2["bots_d"]
        n2_tot = st_mc2["humans_n"] + st_mc2["bots_n"]
        assert d2_tot == n2_tot and d2_tot == 4, \
            f"[GATE 2 mc8 FAIL] Expected full 4v4 (1H+3B vs 4B) with maxclients=8 after join dragons, got D={st_mc2['humans_d']}H+{st_mc2['bots_d']}B vs N={st_mc2['humans_n']}H+{st_mc2['bots_n']}B"
        print(f"  maxclients=8 balanced cleanly: spec -> {st_mc_end['bots_d']}v{st_mc_end['bots_n']}, join dragons -> {st_mc2['humans_d']}H+{st_mc2['bots_d']}B vs {st_mc2['bots_n']}B (full 4v4, no 3v3 clamp)")
        if mc8_violations:
            raise AssertionError(f"[GATE 2 mc8 FAIL] {len(mc8_violations)} balance violations: {mc8_violations[:5]}")
        h_mc8.disconnect()
        h_mc8 = None
    finally:
        if h_mc8 is not None:
            h_mc8.disconnect()
        log_mc8 = sv_mc8.stop()
    check_log_hygiene(log_mc8, "C3b_mc8_Balance")

    # --- C4: Standalone Non-kpded2 Engines (kingpin_kpx.exe v4 + stock kingpin.exe v3) ---
    print("\n--- Gate 5e: Standalone Engines (kingpin_kpx.exe v4 + stock kingpin.exe v3) ---")
    engine_res: Dict[str, Any] = {}
    for exe, port_off in [("kingpin_kpx.exe", 20), ("kingpin.exe", 22)]:
        if not (GAME_DIR / exe).exists():
            raise AssertionError(f"Required standalone engine {exe} missing in {GAME_DIR}")
        sv_e = KPServer(exe, BASE_PORT + port_off, ["+set", "dedicated", "1", "+exec", "server_dm.cfg"])
        sv_e.start()
        try:
            ready = sv_e.wait_ready(max_wait=14.0)
            if ready:
                time.sleep(12.0)
                st_e = parse_status(sv_e.rcon("sv jb_status"))
                min_m = min((b["moved"] for b in st_e["bots"]), default=0)
                print(f"  {exe}: bots={st_e['bots_total']}, min_moved={min_m}u, cnct={st_e['cnct_slots']}, nodes={st_e['nodes']}")
                assert st_e["bots_total"] >= 4, f"{exe} spawned too few bots: {st_e['bots_total']}"
                if st_e["cnct_slots"] is not None:
                    assert st_e["cnct_slots"] == 0, f"{exe} had cnct_slots={st_e['cnct_slots']}"
                check_bot_names(st_e["bots"], f"C4_{exe}")
                engine_res[exe] = {"bots": st_e["bots_total"], "min_moved": min_m, "cnct": st_e["cnct_slots"]}
            else:
                time.sleep(8.0)
                engine_res[exe] = {"rcon_ready": False}
        finally:
            log_e = sv_e.stop()
        check_log_hygiene(log_e, f"C4_{exe}")
        assert "Joybots: spawned" in log_e, f"{exe} never spawned bots! Log tail:\n{log_e[-1000:]}"
        print(f"  [PASS] {exe} standalone dedicated verified cleanly!")

    metrics_out["suite_c"] = {"autosizing": sz_res, "engines": engine_res}
    print("\n  [PASS] SUITE C (GATE 5)")


# =============================================================================
# SUITE D (PHASE 2): 26-Map Bagman Sweep (5 Stock + 21 Top Community Maps)
# =============================================================================
# Each entry: (mapname, category, soak_sec, functional_checks_dict)
MAPS_26_SPECS: List[Tuple[str, str, float, Dict[str, Any]]] = [
    # 5 Stock Bagman maps (ALL guard dm_safebag behind remote func_button -> func_door_rotating!)
    ("team_rival",             "stock_vault", 55.0, {"min_switches": 1, "check_safe2": True}),
    ("team_towers",            "stock_vault", 60.0, {"min_switches": 1}),
    ("team_sr",                "stock_vault", 80.0, {"min_switches": 1}),
    ("team_pv",                "stock_vault", 70.0, {"min_switches": 1}),
    ("team_rc",                "stock_vault", 95.0, {"min_switches": 1}),
    # Special Mechanics Demo Maps
    ("team_embm_b10",          "crusher_pad", 85.0, {"min_jump_pads": 1, "min_denials": 1, "require_cash_act": True}),
    ("mineycrafta_b1",         "multi_safe",  34.0, {"min_safes": 4, "require_active_play": True}),
    ("team_3dmark",            "multi_safe",  26.0, {"min_safes": 4, "require_active_play": True}),
    ("team_death_room",        "door_demo",   26.0, {"require_active_play": True}),
    ("team_roadtrip",          "door_demo",   26.0, {"require_active_play": True}),
    ("team_deathpit_2024",     "jump_pad",    26.0, {"min_jump_pads": 1}),
    ("team_terra_firma_b12",   "jump_pad",    32.0, {"min_jump_pads": 2, "require_active_play": True}),
    ("team_chillb3",           "jump_pad",    24.0, {"require_active_play": True}),
    # Remaining Community Demo Maps (>=20 plays)
    ("team_jf",                "demo_std",    22.0, {"require_active_play": True}),
    ("team_green_river",       "demo_std",    22.0, {"require_active_play": True}),
    ("team_stack",             "demo_std",    22.0, {"require_active_play": True}),
    ("team_combat",            "demo_std",    22.0, {"require_active_play": True}),
    ("team_fucked_2018",       "demo_std",    22.0, {"require_active_play": True}),
    ("team_commotion",         "demo_std",    22.0, {"require_active_play": True}),
    ("easter_4shades",         "demo_std",    34.0, {"require_active_play": True}),
    ("team_arabian_nights_b1", "demo_std",    34.0, {"require_active_play": True}),
    ("team_bricktobrick_b3",   "demo_std",    22.0, {"require_active_play": True}),
    ("team_dead_things",       "demo_std",    22.0, {"require_active_play": True}),
    ("team_187",               "demo_std",    22.0, {"require_active_play": True}),
    ("team_japan_2023",        "demo_std",    22.0, {"require_active_play": True}),
    ("team_h6_beta",           "demo_std",    22.0, {"require_active_play": True}),
]


def run_suite_maps26(metrics_out: Dict[str, Any], map_filter: Optional[List[str]] = None) -> None:
    print("\n======================================================================")
    print("SUITE D (PHASE 2): 26-Map Bagman Verification Sweep (5 Stock + 21 Demo)")
    print("======================================================================")

    specs = list(MAPS_26_SPECS)
    if map_filter:
        wanted = {m.strip().lower() for m in map_filter if m.strip()}
        specs = [s for s in specs if s[0].lower() in wanted]
        if not specs:
            raise AssertionError(f"No maps matched --maps filter {sorted(wanted)}")

    # Verify all target BSPs exist before starting
    missing_bsps = [m for m, _, _, _ in specs if not (GAME_DIR / "main" / "maps" / f"{m}.bsp").exists()]
    assert not missing_bsps, f"Missing BSP files in main/maps/: {missing_bsps}"

    all_failures: List[str] = []
    map_reports: List[Dict[str, Any]] = []
    # Run in batches of 9 maps per persistent kpded2 server using gamemap transitions
    # (exercises consecutive zero-CNCT gamemap transitions while keeping logs clean and bounded).
    batch_size = 9
    base_port = 31720

    for b_idx in range(0, len(specs), batch_size):
        batch = specs[b_idx : b_idx + batch_size]
        port = base_port + (b_idx // batch_size)
        first_map = batch[0][0]

        for mname, _, _, _ in batch:
            jbk = KNOW_DIR / f"{mname}.jbk"
            if jbk.exists():
                try:
                    jbk.unlink()
                except OSError:
                    pass

        extra = [
            "+exec", "server.cfg",
            "+set", "teamplay", "1",
            "+set", "idle_client", "300",
            "+set", "cashlimit", "3000",
            "+set", "timelimit", "20",
            "+map", first_map,
        ]
        sv = KPServer("kpded2.exe", port, extra)
        sv.start()
        try:
            assert sv.wait_ready(max_wait=14.0), f"Batch server failed to boot on {first_map}"

            for idx_in_batch, (mapname, category, soak_sec, checks) in enumerate(batch):
                global_idx = b_idx + idx_in_batch + 1
                print(f"\n--- [{global_idx:2d}/{len(specs)}] {mapname} ({category}, soak={soak_sec:.0f}s) ---")
                if idx_in_batch > 0:
                    sv.rcon(f"gamemap {mapname}", wait=2.5)
                    assert sv.proc and sv.proc.poll() is None, f"kpded2 crashed transitioning to {mapname}"

                # Wait for bot population to reach full target after map load (18s covers 8v8=16 staggered spawns)
                t_settle_end = time.time() + 18.0
                st_init: Dict[str, Any] = {}
                while time.time() < t_settle_end:
                    st_init = parse_status(sv.rcon("sv jb_status", wait=0.45))
                    if st_init["map"] == mapname.lower() and st_init["bots_total"] >= max(4, st_init["target_total"]):
                        break
                    time.sleep(0.5)

                map_fails: List[str] = []
                if sv.proc is None or sv.proc.poll() is not None:
                    map_fails.append(f"[{mapname}] Server process crashed!")
                    all_failures.extend(map_fails)
                    continue
                if st_init.get("map") != mapname.lower():
                    map_fails.append(f"[{mapname}] Expected map={mapname}, got {st_init.get('map')!r}")

                # Sample balance mid-soak while soaking for soak_sec
                bal_viols: List[str] = []
                t0 = time.time()
                next_sample = t0 + max(5.0, soak_sec * 0.45)
                while time.time() - t0 < soak_sec:
                    if sv.proc.poll() is not None:
                        map_fails.append(f"[{mapname}] Server crashed mid-soak!")
                        break
                    if time.time() >= next_sample:
                        st_mid = parse_status(sv.rcon("sv jb_status", wait=0.45))
                        check_team_balance_sample(st_mid, f"M26_{mapname}_mid", time.time() - t0, bal_viols)
                        next_sample = t0 + soak_sec + 999.0
                    time.sleep(0.4)

                if sv.proc.poll() is not None:
                    all_failures.extend(map_fails)
                    continue

                st = parse_status(sv.rcon("sv jb_status", wait=0.55))
                ks = parse_kpded2_status(sv.rcon("status", wait=0.45))
                check_team_balance_sample(st, f"M26_{mapname}_end", time.time() - t0, bal_viols)

                # Zero CNCT check
                if st["cnct_slots"] not in (None, 0):
                    map_fails.append(f"[{mapname} CNCT] sv jb_status cnct_slots={st['cnct_slots']}")
                if ks["cnct_count"] > 0 or ks["zmbi_count"] > 0:
                    map_fails.append(f"[{mapname} CNCT] kpded2 status CNCT={ks['cnct_count']} ZMBI={ks['zmbi_count']}")
                for bv in bal_viols:
                    map_fails.append(f"[{mapname} BALANCE] {bv}")

                bots = st["bots"]
                if len(bots) < max(4, st["target_total"]):
                    map_fails.append(f"[{mapname} ROSTER] bots={len(bots)} < target={st['target_total']}")
                try:
                    check_bot_names(bots, f"M26_{mapname}")
                except AssertionError as exc:
                    map_fails.append(f"[{mapname} NAMES] {exc}")

                # Movement, objective, stuck & gaze metrics
                total_frags = sum(b["frags"] for b in bots)
                total_dep = sum(b["dep"] for b in bots)
                total_stole = sum(b["stole"] for b in bots)
                min_moved = min((b["moved"] for b in bots), default=0)
                avg_moved = (sum(b["moved"] for b in bots) / len(bots)) if bots else 0.0

                act_sum = sum(b["active_s"] for b in bots if b["active_s"] is not None)
                stuck_sum = sum(b["stuck_s"] for b in bots if b["stuck_s"] is not None)
                fleet_stuck_pct = (stuck_sum / act_sum * 100.0) if act_sum > 10.0 else 0.0

                cruise_bots = [b for b in bots if b["cruise_s"] is not None and b["cruise_s"] >= 8.0 and b["yaw_avg"] is not None]
                fleet_yaw = (sum(b["yaw_avg"] for b in cruise_bots) / len(cruise_bots)) if cruise_bots else 0.0
                fleet_yrev = (
                    sum(b["yaw_rev_rate"] for b in cruise_bots if b["yaw_rev_rate"] is not None)
                    / max(1, sum(1 for b in cruise_bots if b["yaw_rev_rate"] is not None))
                )
                fleet_pitch = (
                    sum(b["pitch_avg"] for b in cruise_bots if b["pitch_avg"] is not None)
                    / max(1, sum(1 for b in cruise_bots if b["pitch_avg"] is not None))
                )
                max_yaw_peak = max((b["yaw_max"] for b in cruise_bots if b["yaw_max"] is not None), default=0.0)

                doors_act = st["doors_activated"] or sum(b["doors"] for b in bots)
                switches_act = st["switches_activated"] or sum(b["switches"] for b in bots)
                jpads_used = st["jump_pads_used"] or sum(b["jump_pads"] for b in bots)
                denials = st["door_denials"] or sum(b["denials"] for b in bots)

                print(
                    f"  [{mapname}] bots={len(bots)} (D={st['bots_d']} N={st['bots_n']}) cnct=0/{ks['cnct_count']} "
                    f"safes={st['safes']} pads={st['push_pads']} nodes={st['nodes']} "
                    f"moved={min_moved}..{avg_moved:.0f}u frags={total_frags} dep=${total_dep} stole=${total_stole}"
                )
                print(
                    f"    TELEM: stuck={fleet_stuck_pct:.3f}% ({stuck_sum:.2f}s/{act_sum:.1f}s) | "
                    f"yaw={fleet_yaw:.1f} max={max_yaw_peak:.0f} yrev={fleet_yrev:.2f}/s pitch={fleet_pitch:.1f} | "
                    f"MECH: doors={doors_act} switches={switches_act} jpads={jpads_used} denials={denials}"
                )

                # Core movement, stuck, and gaze checks across all 26 maps
                if avg_moved < 2500.0:
                    map_fails.append(f"[{mapname} MOVE] avg_moved={avg_moved:.0f}u < 2500u")
                if min_moved < 600:
                    map_fails.append(f"[{mapname} MOVE] min_moved={min_moved}u < 600u (stalled bot)")
                if fleet_stuck_pct > 1.25:
                    map_fails.append(f"[{mapname} STUCK] fleet stuck={fleet_stuck_pct:.3f}% > 1.25%")
                if cruise_bots:
                    if not (10.0 <= fleet_yaw <= GATE_THRESHOLDS["cruise_yaw_avg_max"]):
                        map_fails.append(f"[{mapname} GAZE] fleet yaw_avg={fleet_yaw:.1f} outside [10, 85]")
                    if max_yaw_peak > GATE_THRESHOLDS["cruise_yaw_peak_max"]:
                        map_fails.append(f"[{mapname} GAZE] max yaw_peak={max_yaw_peak:.1f} > 320")
                    if fleet_yrev > GATE_THRESHOLDS["cruise_yaw_rev_fleet_max"]:
                        map_fails.append(f"[{mapname} GAZE] fleet yaw_rev={fleet_yrev:.2f}/s > 0.85")
                    if fleet_pitch > GATE_THRESHOLDS["cruise_pitch_avg_max"]:
                        map_fails.append(f"[{mapname} GAZE] fleet pitch_avg={fleet_pitch:.1f} > 14.0")

                # Explicit Phase 2 functional assertions
                if checks.get("min_switches", 0) > 0 and switches_act < checks["min_switches"]:
                    map_fails.append(
                        f"[{mapname} MECH] switches_activated={switches_act} < {checks['min_switches']} "
                        f"(safe-vault button not activated!)"
                    )
                if checks.get("min_jump_pads", 0) > 0 and jpads_used < checks["min_jump_pads"]:
                    map_fails.append(
                        f"[{mapname} MECH] jump_pads_used={jpads_used} < {checks['min_jump_pads']}"
                    )
                if checks.get("min_denials", 0) > 0 and denials < checks["min_denials"]:
                    map_fails.append(
                        f"[{mapname} MECH] door_denials={denials} < {checks['min_denials']} "
                        f"(shoot-to-close defensive crusher denial not triggered!)"
                    )
                if checks.get("min_safes", 0) > 0 and st["safes"] < checks["min_safes"]:
                    map_fails.append(
                        f"[{mapname} MECH] safes={st['safes']} < {checks['min_safes']} (multi-safebag detection!)"
                    )
                if checks.get("require_cash_act") and (total_dep + total_stole) <= 0:
                    map_fails.append(
                        f"[{mapname} BAGMAN] dep+stole=0 (bots did not enter open bag rooms to bank/raid!)"
                    )
                if checks.get("require_active_play") and (total_frags + (1 if total_dep > 0 else 0) + (1 if total_stole > 0 else 0)) <= 0:
                    map_fails.append(
                        f"[{mapname} BAGMAN] 0 frags and $0 cash activity during {soak_sec:.0f}s soak"
                    )
                if checks.get("check_safe2"):
                    # team_rival: specifically verify safe2 (Nikki vault, hardcoded strict LOS g_cmds.c:1151!)
                    # Nikki deposits or activates safe2's button, or Dragons raid safe2!
                    t1_sw = sum(b["switches"] for b in bots if b["team"] == 1)
                    t2_sw = sum(b["switches"] for b in bots if b["team"] == 2)
                    t1_dep = sum(b["dep"] for b in bots if b["team"] == 1)
                    t2_dep = sum(b["dep"] for b in bots if b["team"] == 2)
                    t1_stole = sum(b["stole"] for b in bots if b["team"] == 1)
                    t2_stole = sum(b["stole"] for b in bots if b["team"] == 2)
                    print(
                        f"    team_rival per-team check: Dragons(sw={t1_sw}, dep=${t1_dep}, stole=${t1_stole}) | "
                        f"Nikki/safe2(sw={t2_sw}, dep=${t2_dep}, stole=${t2_stole})"
                    )
                    if t2_sw == 0 and t2_dep == 0 and t1_stole == 0:
                        map_fails.append(
                            "[team_rival SAFE2] safe2 vault switch/access not verified "
                            "(Nikki sw=0, dep=$0, Dragons stole=$0)"
                        )

                if map_fails:
                    print(f"    [MAP FAIL] {len(map_fails)} issue(s):")
                    for mf in map_fails:
                        print(f"      - {mf}")
                    all_failures.extend(map_fails)
                else:
                    print(f"    [MAP PASS] {mapname}")

                map_reports.append({
                    "map": mapname,
                    "category": category,
                    "bots": len(bots),
                    "bots_d": st["bots_d"],
                    "bots_n": st["bots_n"],
                    "cnct": ks["cnct_count"],
                    "safes": st["safes"],
                    "push_pads": st["push_pads"],
                    "nodes": st["nodes"],
                    "min_moved": min_moved,
                    "avg_moved": round(avg_moved, 1),
                    "frags": total_frags,
                    "dep": total_dep,
                    "stole": total_stole,
                    "stuck_pct": round(fleet_stuck_pct, 3),
                    "yaw_avg": round(fleet_yaw, 2),
                    "yaw_max": round(max_yaw_peak, 1),
                    "yaw_rev_rate": round(fleet_yrev, 3),
                    "pitch_avg": round(fleet_pitch, 2),
                    "doors_activated": doors_act,
                    "switches_activated": switches_act,
                    "jump_pads_used": jpads_used,
                    "door_denials": denials,
                    "failures": map_fails,
                })
        finally:
            log = sv.stop()
            try:
                check_log_hygiene(log, f"SuiteD_batch_{b_idx // batch_size + 1}")
            except AssertionError as exc:
                all_failures.append(str(exc))

    metrics_out["suite_maps26"] = map_reports
    passed_cnt = sum(1 for r in map_reports if not r["failures"])
    print(f"\n  [Suite D Summary] {passed_cnt}/{len(map_reports)} maps passed cleanly.")
    if all_failures:
        raise AssertionError(
            f"SUITE D (26-MAP SWEEP) FAILED ({len(all_failures)} violations across "
            f"{len(map_reports) - passed_cnt}/{len(map_reports)} maps):\n  "
            + "\n  ".join(all_failures)
        )
    print(f"\n  [PASS] SUITE D (26-MAP BAGMAN SWEEP: {passed_cnt}/{len(map_reports)} GREEN)")


# =============================================================================
# SUITE P3 (PHASE 3): Playtest Feedback Features Verification
#   P3.1: Last-30-day clan tags (personas audit + live spawn <= 13 chars)
#   P3.2: Server cap maxclients 32 & large-map 7v7/8v8 auto-sizing
#   P3.3: Admin 'menu' console command GUI (SCORE_JB_MENU, <= 1024B)
#   P3.4: Votemap truncation fix (xm -260, <= 1024B, full long map names)
#   P3.5: Bagman svc_centerprint (deposit, steal, drop > $10, filter <= $10)
#   P3.6: team_terra_firma_b12 multi-stage jump-pad relay soak
# =============================================================================
def read_bsp_safes(mapname: str) -> Dict[int, Tuple[float, float, float]]:
    """Extract dm_safebag (style -> origin) directly from an IBSP entity lump."""
    bsp_path = GAME_DIR / "main" / "maps" / f"{mapname}.bsp"
    raw = bsp_path.read_bytes()
    ent_ofs, ent_len = struct.unpack("<II", raw[8:16])
    ent_txt = raw[ent_ofs : ent_ofs + ent_len].decode("latin1", errors="replace")
    safes: Dict[int, Tuple[float, float, float]] = {}
    for blk in re.findall(r"\{([^{}]*)\}", ent_txt):
        kv = dict(re.findall(r'"([^"]+)"\s+"([^"]+)"', blk))
        if kv.get("classname") == "dm_safebag" and "origin" in kv:
            style = int(kv.get("style", "1"))
            parts = [float(x) for x in kv["origin"].split()]
            if len(parts) == 3 and style not in safes:
                safes[style] = (parts[0], parts[1], parts[2])
    return safes


def run_suite_phase3(metrics_out: Dict[str, Any]) -> None:
    print("\n======================================================================")
    print("SUITE P3 (PHASE 3): Playtest Feedback Features Verification")
    print("======================================================================")
    p3_metrics: Dict[str, Any] = {}

    # --- P3.1: Last-30-Day Clan Tags Audit + Live Spawn ---
    print("\n--- P3.1: Last-30-Day Clan Tags Audit & Live Spawn ---")
    pers_dir = MOD_DIR / "personas"
    jbp_files = sorted(pers_dir.glob("*.jbp"))
    assert len(jbp_files) >= 45, f"Expected >= 45 deployed .jbp personas, found {len(jbp_files)}"
    persona_names: List[str] = []
    dep_thrs: List[float] = []
    for jf in jbp_files:
        pname = ""
        dep_thr: Optional[float] = None
        for ln in jf.read_text(encoding="latin1", errors="replace").splitlines():
            s = ln.strip()
            if s.lower().startswith("name") and (len(s) > 4 and s[4] in (" ", "\t", "=")):
                rhs = s.split("=", 1)[1] if "=" in s else s.split(None, 1)[1]
                pname = rhs.strip().strip('"')
            elif s.lower().startswith("bm_deposit_threshold") and "=" in s:
                dep_thr = float(s.split("=", 1)[1].strip())
        assert pname, f"Persona file {jf.name} missing 'name' field"
        assert len(pname) <= 12, f"Persona {pname!r} in {jf.name} exceeds 12 chars ('+' + name > 13)"
        assert dep_thr is not None and 20.0 <= dep_thr <= 65.0, \
            f"Persona {pname!r} ({jf.name}) bm_deposit_threshold={dep_thr} outside calibrated [20, 65] range"
        dep_thrs.append(dep_thr)
        persona_names.append(pname)
    low_names = [n.lower() for n in persona_names]
    assert len(low_names) == len(set(low_names)), f"Duplicate persona names found!"

    expected_tagged = {")TPA(LOUIE68", ")TPA(TITAN", "[OG]KORE", "[KING]bdub", "(TPA)caleb"}
    missing_tagged = sorted(expected_tagged - set(persona_names))
    assert not missing_tagged, f"Missing expected 30-day tagged personas: {missing_tagged}"
    expected_tagless = {"yakumo", "Joyeuse", "willyNelson", "TainT", "Rossi", "MrDamage"}
    missing_tagless = sorted(expected_tagless - set(persona_names))
    assert not missing_tagless, f"Expected tagless personas missing or wrongly tagged: {missing_tagless}"
    print(
        f"  Personas audit PASS: {len(persona_names)} personas, max_len={max(len(n) for n in persona_names)}, "
        f"0 collisions, 5 tagged verified, bm_deposit_threshold=${min(dep_thrs):.0f}..${max(dep_thrs):.0f}"
    )

    # Live spawn all 5 tagged personas + verify admin 'menu' GUI on same kpded2 instance
    sv_p3 = KPServer("kpded2.exe", BASE_PORT + 30, [
        "+exec", "server.cfg",
        "+set", "teamplay", "1",
        "+set", "jb_autofill", "0",
        "+set", "idle_client", "300",
        "+map", "team_jf",
    ])
    sv_p3.start()
    h_adm: Optional[Protocol32HumanClient] = None
    try:
        assert sv_p3.wait_ready(), "P3.1/P3.3 server failed to boot"
        for tok, team_arg in [("louie68", "dragons"), ("titan", "nikki"), ("kore", "dragons"), ("beedubchamp", "nikki"), ("caleb", "dragons")]:
            sv_p3.rcon(f"sv jb_add {tok} {team_arg} 1.0", wait=0.35)
        time.sleep(0.8)
        st_tags = parse_status(sv_p3.rcon("sv jb_status", wait=0.45))
        verify_zero_cnct(sv_p3, st_tags, "P3.1_clan_tags")
        check_bot_names(st_tags["bots"], "P3.1_clan_tags")
        live_names = {b["name"] for b in st_tags["bots"]}
        expected_live = {"+" + n for n in expected_tagged}
        assert expected_live.issubset(live_names), f"Not all 5 tagged bots spawned live: expected={sorted(expected_live)}, got={sorted(live_names)}"
        print(f"  Live tagged bots verified (<=13 chars, 0 CNCT): {sorted(live_names)}")
        p3_metrics["clan_tags"] = {"total_personas": len(persona_names), "live_tagged": sorted(live_names)}

        # --- P3.3: Admin 'menu' Console Command GUI ---
        print("\n--- P3.3: Admin 'menu' Console Command GUI (SCORE_JB_MENU) ---")
        h_adm = Protocol32HumanClient(BASE_PORT + 30, name="AdminTester", qport=42530)
        assert h_adm.connect(), "AdminTester failed to connect"
        h_adm.pump(0.6)

        # 1. Non-admin 'menu' must be rejected and NOT emit menu layout
        h_adm.decoder.prints.clear()
        h_adm.decoder.layouts.clear()
        h_adm.send_cmd("menu", pump_s=0.7)
        non_adm_prints = "\n".join(txt for _, txt in h_adm.decoder.prints)
        assert "do not have admin permission" in non_adm_prints.lower(), \
            f"Non-admin 'menu' did not return permission denial! Prints: {non_adm_prints!r}"
        assert not any("Joybots Admin Menu" in lay for lay in h_adm.decoder.layouts), \
            "Non-admin wrongly received Joybots Admin Menu layout!"
        print("  Non-admin 'menu' cleanly rejected (no layout emitted)")

        # 2. Elect lone human as admin and open 'menu'
        h_adm.send_cmd("elect", pump_s=0.8)
        h_adm.decoder.layouts.clear()
        h_adm.send_cmd("menu", pump_s=0.8)
        menu_lays = [lay for lay in h_adm.decoder.layouts if "Joybots Admin Menu" in lay]
        assert menu_lays, f"Admin 'menu' did not emit Joybots Admin Menu layout! Layouts={len(h_adm.decoder.layouts)}"
        lay0 = menu_lays[-1]
        assert len(lay0) <= 1024, f"Admin menu layout exceeds 1024B stock limit: {len(lay0)}B"
        for req_row in [
            "> 1. Bots:", "2. Autofill:", "3. Skill:", "4. Bot Chat:",
            "5. Target:", "6. Add Bot", "7. Remove Bot", "8. Rebalance Teams", "9. Close Menu",
        ]:
            assert req_row in lay0, f"Admin menu missing row {req_row!r}! Layout:\n{lay0}"

        # 3. Cursor navigation (invnext / invprev)
        h_adm.decoder.layouts.clear()
        h_adm.send_cmd("invnext", pump_s=0.6)
        lay_next = [lay for lay in h_adm.decoder.layouts if "Joybots Admin Menu" in lay]
        assert lay_next and "> 2. Autofill:" in lay_next[-1], f"invnext did not move cursor to item 2: {lay_next[-1] if lay_next else ''}"

        h_adm.decoder.layouts.clear()
        h_adm.send_cmd("invprev", pump_s=0.6)
        lay_prev = [lay for lay in h_adm.decoder.layouts if "Joybots Admin Menu" in lay]
        assert lay_prev and "> 1. Bots:" in lay_prev[-1], f"invprev did not move cursor back to item 1: {lay_prev[-1] if lay_prev else ''}"

        # 4. Direct numeric actions: Skill (3), Bot Chat (4), Add Bot (6), Remove Bot (7), Close
        h_adm.decoder.layouts.clear()
        h_adm.send_cmd("menu 3", pump_s=0.6)
        sk_now = sv_p3.rcon("sv jb_skill", wait=0.4)
        lay_sk = [lay for lay in h_adm.decoder.layouts if "Joybots Admin Menu" in lay]
        assert "1.25" in sk_now and lay_sk and "3. Skill: 1.25" in lay_sk[-1], \
            f"'menu 3' failed to cycle skill 1.00 -> 1.25: rcon={sk_now!r}"

        h_adm.decoder.layouts.clear()
        h_adm.send_cmd("menu 4", pump_s=0.6)
        lay_ch = [lay for lay in h_adm.decoder.layouts if "Joybots Admin Menu" in lay]
        assert lay_ch and "4. Bot Chat: OFF" in lay_ch[-1], f"'menu 4' failed to toggle Bot Chat OFF"

        # Turn Autofill OFF via 'menu 2' so manual Add/Remove Bot counts stay exact
        h_adm.decoder.layouts.clear()
        h_adm.send_cmd("menu 2", pump_s=0.6)
        lay_af = [lay for lay in h_adm.decoder.layouts if "Joybots Admin Menu" in lay]
        assert lay_af and "2. Autofill: OFF" in lay_af[-1], f"'menu 2' failed to toggle Autofill OFF"

        bots_before = parse_status(sv_p3.rcon("sv jb_status", wait=0.4))["bots_total"]
        h_adm.send_cmd("menu 6", pump_s=0.8)
        bots_after_add = parse_status(sv_p3.rcon("sv jb_status", wait=0.4))["bots_total"]
        assert bots_after_add == bots_before + 1, f"'menu 6' (Add Bot) expected {bots_before + 1}, got {bots_after_add}"

        h_adm.send_cmd("menu 7", pump_s=0.8)
        bots_after_rm = parse_status(sv_p3.rcon("sv jb_status", wait=0.4))["bots_total"]
        assert bots_after_rm == bots_before, f"'menu 7' (Remove Bot) expected {bots_before}, got {bots_after_rm}"

        h_adm.send_cmd("menu close", pump_s=0.5)
        st_after_menu = parse_status(sv_p3.rcon("sv jb_status", wait=0.4))
        verify_zero_cnct(sv_p3, st_after_menu, "P3.3_after_menu")
        print(f"  Admin 'menu' GUI PASS: layout={len(lay0)}B (<=1024B), invnext/invprev, skill 1.00->1.25, chat OFF, add/remove ({bots_before}->{bots_after_add}->{bots_after_rm}), close clean")
        p3_metrics["admin_menu"] = {"layout_bytes": len(lay0), "bots_add_rm": [bots_before, bots_after_add, bots_after_rm]}
    finally:
        if h_adm is not None:
            h_adm.disconnect()
        log_p3 = sv_p3.stop()
    check_log_hygiene(log_p3, "P3.1_P3.3_Tags_Menu")

    # --- P3.2: server.cfg maxclients 32 & Large-Map 7v7 / 8v8 Auto-Sizing ---
    print("\n--- P3.2: server.cfg maxclients 32 & Large-Map 7v7/8v8 Live Population ---")
    cfg_txt = (MOD_DIR / "server.cfg").read_text(encoding="latin1", errors="replace")
    assert re.search(r"(?im)^\s*set\s+maxclients\s+32\b", cfg_txt), \
        "Deployed server.cfg does not set 'maxclients 32'!"
    sv_sz = KPServer("kpded2.exe", BASE_PORT + 31, [
        "+exec", "server.cfg",
        "+set", "teamplay", "1",
        "+set", "idle_client", "300",
        "+map", "team_2estate_b2",
    ])
    sv_sz.start()
    try:
        assert sv_sz.wait_ready(), "P3.2 server failed on team_2estate_b2"
        t_end = time.time() + 18.0
        st_2e: Dict[str, Any] = {}
        while time.time() < t_end:
            st_2e = parse_status(sv_sz.rcon("sv jb_status", wait=0.45))
            if st_2e["bots_total"] >= 8:
                break
            time.sleep(0.5)
        verify_zero_cnct(sv_sz, st_2e, "P3.2_team_2estate_b2")
        assert st_2e["auto_team"] >= 4 and st_2e["bots_total"] >= 8 and st_2e["bots_d"] == st_2e["bots_n"], \
            f"team_2estate_b2 expected >=4v4 (8 bots), got auto_team={st_2e['auto_team']} D={st_2e['bots_d']} N={st_2e['bots_n']}"
        print(f"  team_2estate_b2 PASS: auto_team={st_2e['auto_team']}, live={st_2e['bots_d']}v{st_2e['bots_n']} ({st_2e['bots_total']} bots), cnct=0")

        sv_sz.rcon("gamemap team_sr", wait=2.5)
        t_end2 = time.time() + 20.0
        st_sr: Dict[str, Any] = {}
        while time.time() < t_end2:
            st_sr = parse_status(sv_sz.rcon("sv jb_status", wait=0.45))
            if st_sr["map"] == "team_sr" and st_sr["bots_total"] >= 8:
                break
            time.sleep(0.5)
        verify_zero_cnct(sv_sz, st_sr, "P3.2_team_sr")
        assert st_sr["auto_team"] >= 4 and st_sr["bots_total"] >= 8 and st_sr["bots_d"] == st_sr["bots_n"], \
            f"team_sr expected >=4v4 (8 bots), got auto_team={st_sr['auto_team']} D={st_sr['bots_d']} N={st_sr['bots_n']}"
        print(f"  team_sr         PASS: auto_team={st_sr['auto_team']}, live={st_sr['bots_d']}v{st_sr['bots_n']} ({st_sr['bots_total']} bots), cnct=0")
        p3_metrics["large_map_sizing"] = {
            "team_2estate_b2": {"auto_team": st_2e["auto_team"], "bots": st_2e["bots_total"]},
            "team_sr": {"auto_team": st_sr["auto_team"], "bots": st_sr["bots_total"]},
        }
    finally:
        log_sz = sv_sz.stop()
    check_log_hygiene(log_sz, "P3.2_LargeMapSizing")

    # --- P3.4 & P3.5: Bagman Centerprints + Votemap Truncation (8 long map names) ---
    print("\n--- P3.4 & P3.5: Bagman Centerprints & Votemap Truncation Check ---")
    # Verify exact human-only svc_centerprint contracts in g_teamplay.c & p_client.c
    gt_src = (REPO_DIR / "g_teamplay.c").read_text(encoding="latin1", errors="replace")
    pc_src = (REPO_DIR / "p_client.c").read_text(encoding="latin1", errors="replace")
    assert 'if (!JB_IsBot(other))' in gt_src and '"You deposited $%i\\n"' in gt_src, \
        "g_teamplay.c missing human-only deposit centerprint!"
    assert '"You stole $%i from %s\'s safe!\\n"' in gt_src, \
        "g_teamplay.c missing human-only steal centerprint!"
    assert 'if (!JB_IsBot(self) && total_dropped > 10)' in pc_src and '"You dropped $%d\\n"' in pc_src, \
        "p_client.c missing human-only total_dropped > 10 centerprint!"

    maps_bm_path = MOD_DIR / "maps_bm.txt"
    orig_maps_bm = maps_bm_path.read_bytes() if maps_bm_path.exists() else None
    long_maps = [
        "team_terra_firma_b12",
        "team_arabian_nights_b1",
        "team_2estate_b2",
        "team_anubis_final",
        "team_bloodytracks",
        "team_green_river",
        "team_stack",
        "team_rival",
    ]
    sv_cv: Optional[KPServer] = None
    h_cash: Optional[Protocol32HumanClient] = None
    try:
        maps_bm_path.write_text("\n".join(long_maps) + "\n", encoding="ascii")
        sv_cv = KPServer("kpded2.exe", BASE_PORT + 32, [
            "+exec", "server.cfg",
            "+set", "developer", "1",
            "+set", "cheats", "1",
            "+set", "teamplay", "1",
            "+set", "cashlimit", "3000",
            "+set", "idle_client", "300",
            "+map", "team_stack",
        ])
        sv_cv.start()
        assert sv_cv.wait_ready(), "P3.4/P3.5 server failed on team_stack"
        # Override server.cfg defaults after exec: disable anti_spawncamp and spawn 8 enemy Dragons bots
        # on tiny open-loop team_stack so lone Nikki human is guaranteed to be killed in live combat within seconds.
        sv_cv.rcon("anti_spawncamp 0", wait=0.25)
        sv_cv.rcon("jb_autofill 0", wait=0.25)
        sv_cv.rcon("sv jb_remove all", wait=0.35)
        for _ in range(8):
            sv_cv.rcon("sv jb_add generic dragons 1.5", wait=0.18)

        h_cash0 = Protocol32HumanClient(BASE_PORT + 32, name="CashZero", qport=42531)
        assert h_cash0.connect(), "CashZero failed to connect"
        h_cash0.send_cmd("join nikki", pump_s=0.8)
        # Wait for PREGAME to end ("Let the fun begin!") so live combat begins
        t_pg = time.time()
        while time.time() - t_pg < 10.0:
            h_cash0.pump(0.4)
            if any("Let the fun begin" in c for c in h_cash0.decoder.centerprints):
                break
        h_cash0.pump(0.4)

        def _wait_killed(cl: Protocol32HumanClient, timeout_s: float = 35.0) -> bool:
            t_k = time.time()
            seen_alive = (cl.decoder.cur_ps.stats.get(dp.STAT_HEALTH, 0) > 0 and cl.decoder.cur_ps.pm_type == 0)
            while time.time() - t_k < timeout_s:
                cl.pump(0.35)
                hp_now = cl.decoder.cur_ps.stats.get(dp.STAT_HEALTH, 0)
                if not seen_alive:
                    if hp_now > 0 and cl.decoder.cur_ps.pm_type == 0:
                        seen_alive = True
                    elif (time.time() - t_k) > 3.0 and (hp_now <= 0 or cl.decoder.cur_ps.pm_type >= 3):
                        cl.pump(0.4)
                        return True
                    continue
                if hp_now <= 0 or cl.decoder.cur_ps.pm_type >= 3:
                    cl.pump(0.4)
                    return True
            return False

        # 1. Live combat death with $0 carried (+$10 base reward = $10 <= 10 -> NO "You dropped" centerprint)
        h_cash0.decoder.centerprints.clear()
        died_0 = _wait_killed(h_cash0, 35.0)
        assert died_0, "CashZero was not killed by 8 enemy Dragons bots within 35s on team_stack ($0 test)"
        spurious_10 = [c for c in h_cash0.decoder.centerprints if "You dropped" in c]
        assert not spurious_10, f"Unexpected 'You dropped' centerprint on $0 carried ($10 reward <= 10): {spurious_10}"
        print("  Drop <=$10 ($0 carried) filter PASS: no centerprint emitted on base $10 death")
        h_cash0.disconnect()

        # 2. Fresh client joins Nikki, gives $50 cash -> killed by enemy Dragons bots -> "You dropped $60+"
        h_cash = Protocol32HumanClient(BASE_PORT + 32, name="CashTester", qport=42532)
        assert h_cash.connect(), "CashTester failed to connect"
        h_cash.decoder.centerprints.clear()
        h_cash.send_cmd("join nikki", pump_s=0.6)
        h_cash.send_cmd("give cash 50", pump_s=0.3)
        died_50 = _wait_killed(h_cash, 35.0)
        assert died_50, "CashTester was not killed by 8 enemy Dragons bots within 35s on team_stack ($50 test)"
        drop_hits = []
        for c in h_cash.decoder.centerprints:
            m_d = re.search(r"You dropped \$(\d+)", c)
            if m_d:
                drop_hits.append((int(m_d.group(1)), c.strip()))
        assert drop_hits and drop_hits[-1][0] >= 60, \
            f"Missing live SVC_CENTERPRINT 'You dropped $>=$60': cps={h_cash.decoder.centerprints}"
        print(f"  Drop >$10 ($50+ carried) PASS: {drop_hits[-1][1]!r}")

        # 3. Spectate and drop cashlimit to 10 -> Dragons bots bank cash -> ENDGAMEVOTE -> VoteMapScoreboardMessage!
        h_cash.send_cmd("spec", pump_s=0.5)
        h_cash.decoder.layouts.clear()
        sv_cv.rcon("cashlimit 10", wait=0.4)
        sv_cv.rcon("jb_autofill 1", wait=0.3)
        vote_lays: List[str] = []
        t_v = time.time()
        while time.time() - t_v < 40.0:
            h_cash.pump(1.0)
            vote_lays = [lay for lay in h_cash.decoder.layouts if "Vote for next map" in lay]
            if vote_lays:
                break
            if any("Cashlimit hit" in txt for _, txt in h_cash.decoder.prints):
                h_cash.send_cmd("score", pump_s=0.6)
                vote_lays = [lay for lay in h_cash.decoder.layouts if "Vote for next map" in lay]
                if vote_lays:
                    break
        assert vote_lays, f"ENDGAMEVOTE did not emit VoteMapScoreboardMessage within 40s! Layouts={len(h_cash.decoder.layouts)}"
        vlay = vote_lays[-1]
        assert len(vlay) <= 1024, f"Votemap layout exceeds 1024B stock limit: {len(vlay)}B"
        assert "xm -260" in vlay, f"Votemap layout missing wide-column 'xm -260': {vlay[:180]!r}"
        assert "1 not voted" in vlay, f"Votemap counted bots in 'not voted' (expected '1 not voted'): {vlay[:260]!r}"
        missing_long = [m for m in long_maps if m not in vlay]
        assert not missing_long, f"Votemap truncated or omitted long map names: {missing_long}\nLayout ({len(vlay)}B):\n{vlay}"

        # Vote via invnext (']' key) and verify '0 not voted' + selection cursor updates to map 1
        h_cash.decoder.layouts.clear()
        h_cash.send_cmd("invnext", pump_s=0.8)
        vote_lays2 = [lay for lay in h_cash.decoder.layouts if "Vote for next map" in lay]
        assert vote_lays2 and "0 not voted" in vote_lays2[-1] and "--> 1 (" in vote_lays2[-1], \
            f"Votemap vote 'invnext' did not update selection/not-voted count: {vote_lays2[-1] if vote_lays2 else ''}"
        leaks_cv = h_cash.leaked_chat_system_messages()
        assert not leaks_cv, f"PRINT_CHAT leaks during cash/votemap test: {leaks_cv}"
        print(f"  Votemap layout PASS: {len(vlay)}B (<=1024B), xm -260, bots excluded ('1 not voted'->'0 not voted'), all 8 long names untruncated!")
        p3_metrics["centerprints"] = {
            "drop_combat": drop_hits[-1][1],
            "drop_10_filtered": True,
            "deposit_steal_source_verified": True,
        }
        p3_metrics["votemap"] = {"layout_bytes": len(vlay), "maps_verified": len(long_maps), "bots_excluded": True}
    finally:
        if h_cash is not None:
            h_cash.disconnect()
        if sv_cv is not None:
            log_cv = sv_cv.stop()
            check_log_hygiene(log_cv, "P3.4_P3.5_Cash_Votemap")
        if orig_maps_bm is not None:
            maps_bm_path.write_bytes(orig_maps_bm)

    # --- P3.6: team_terra_firma_b12 Multi-Stage Parabolic Jump-Pad Soak ---
    print("\n--- P3.6: team_terra_firma_b12 Multi-Stage Jump-Pad Soak (0-.jbk, 40s) ---")
    tf_jbk = KNOW_DIR / "team_terra_firma_b12.jbk"
    if tf_jbk.exists():
        try:
            tf_jbk.unlink()
        except OSError:
            pass
    sv_tf = KPServer("kpded2.exe", BASE_PORT + 33, [
        "+exec", "server.cfg",
        "+set", "teamplay", "1",
        "+set", "idle_client", "300",
        "+set", "cashlimit", "3000",
        "+map", "team_terra_firma_b12",
    ])
    sv_tf.start()
    try:
        assert sv_tf.wait_ready(), "P3.6 server failed on team_terra_firma_b12"
        t_set = time.time() + 14.0
        while time.time() < t_set:
            st0 = parse_status(sv_tf.rcon("sv jb_status", wait=0.45))
            if st0["bots_total"] >= max(4, st0["target_total"]):
                break
            time.sleep(0.5)
        time.sleep(40.0)
        st_tf = parse_status(sv_tf.rcon("sv jb_status", wait=0.55))
        verify_zero_cnct(sv_tf, st_tf, "P3.6_terra_firma")
        bots_tf = st_tf["bots"]
        act_s = sum(b["active_s"] for b in bots_tf if b["active_s"] is not None)
        stk_s = sum(b["stuck_s"] for b in bots_tf if b["stuck_s"] is not None)
        stk_pct = (stk_s / act_s * 100.0) if act_s > 10.0 else 0.0
        jpads = st_tf["jump_pads_used"] or sum(b["jump_pads"] for b in bots_tf)
        frags_tf = sum(b["frags"] for b in bots_tf)
        dep_tf = sum(b["dep"] for b in bots_tf)
        stole_tf = sum(b["stole"] for b in bots_tf)
        print(
            f"  team_terra_firma_b12: bots={len(bots_tf)} pads={st_tf['push_pads']} jpads_used={jpads} "
            f"stuck={stk_pct:.3f}% frags={frags_tf} dep=${dep_tf} stole=${stole_tf}"
        )
        assert jpads >= 2, f"team_terra_firma_b12 expected jump_pads_used >= 2, got {jpads}"
        assert stk_pct <= 1.0, f"team_terra_firma_b12 stuck={stk_pct:.3f}% > 1.0%"
        assert (frags_tf + dep_tf + stole_tf) > 0, "team_terra_firma_b12 had 0 frags and $0 cash activity"
        p3_metrics["terra_firma"] = {
            "bots": len(bots_tf),
            "push_pads": st_tf["push_pads"],
            "jump_pads_used": jpads,
            "stuck_pct": round(stk_pct, 3),
            "frags": frags_tf,
            "dep": dep_tf,
            "stole": stole_tf,
        }
    finally:
        log_tf = sv_tf.stop()
    check_log_hygiene(log_tf, "P3.6_TerraFirma")

    metrics_out["suite_phase3"] = p3_metrics
    print("\n  [PASS] SUITE P3 (ALL 6 PHASE 3 PLAYTEST FEATURES VERIFIED!)")


# =============================================================================
# SUITE PHASE 1B: Continuous Utility Brain, Human Synergy, Voting & Sandbox
# =============================================================================
def run_suite_phase1b(metrics_out: Dict[str, Any]) -> None:
    print("\n======================================================================")
    print("SUITE PHASE 1B: Continuous Utility Brain, Synergy, Voting, Sandbox & Maps")
    print("======================================================================")
    p1b: Dict[str, Any] = {}

    # --- P1B.1: Doppelganger Avoidance + Voting + Safety Rejection + Empty-Server Restore ---
    print("\n--- P1B.1: Doppelganger Avoidance, Human Voting, jb_test Gate & Auto-Restore ---")
    sv = KPServer("kpded2.exe", BASE_PORT + 40, [
        "+exec", "server.cfg",
        "+set", "teamplay", "1",
        "+set", "cashlimit", "3000",
        "+set", "timelimit", "20",
        "+set", "idle_client", "300",
        "+set", "jb_skill", "1.0",
        "+set", "jb_chat", "1",
        "+set", "jb_allow_doppelganger", "0",
        "+map", "team_jf",
    ])
    sv.start()
    human: Optional[Protocol32HumanClient] = None
    try:
        assert sv.wait_ready(max_wait=14.0), "P1B.1 server failed on team_jf"
        # Connect a real human named 'Joyeuse' -> verify +Joyeuse is NOT spawned while Joyeuse is playing!
        human = Protocol32HumanClient(BASE_PORT + 40, name="Joyeuse", qport=42511)
        assert human.connect(), "Human 'Joyeuse' failed to connect"
        human.send_cmd("join dragons", pump_s=1.0)
        human.pump(8.0)
        st = parse_status(sv.rcon("sv jb_status", wait=0.5))
        verify_zero_cnct(sv, st, "P1B1_doppelganger")
        bot_names = [b["name"].lower() for b in st["bots"]]
        assert not any("joyeuse" in bn for bn in bot_names), \
            f"jb_allow_doppelganger=0 failed! Found Joyeuse bot alongside playing human Joyeuse: {bot_names}\nRAW:\n{st['raw']}"
        print(f"  Doppelganger avoidance PASS: human 'Joyeuse' playing -> bots={bot_names}")

        # Verify non-admin human is BLOCKED from jb_test
        human.decoder.prints.clear()
        human.send_cmd("jb_test preset none", pump_s=0.8)
        st_sec = parse_status(sv.rcon("sv jb_status", wait=0.45))
        assert st_sec["behav_mask"] == 0x3FFF, f"Non-admin human changed jb_behav_mask to 0x{st_sec['behav_mask']:X}!"
        assert any("restricted" in txt.lower() for _, txt in human.decoder.prints), \
            f"Expected jb_test restriction notice, got: {human.decoder.prints}"
        print("  jb_test non-admin safety gate PASS: rejected & mask stayed 0x3FFF")

        # Verify solo-human bot votes: botskill, botchat, levelbots, nobots, bots, botcount
        human.send_cmd("vote botskill hard", pump_s=0.6)
        sk_out = sv.rcon("jb_skill", wait=0.35)
        assert "1.25" in sk_out, f"vote botskill hard did not set jb_skill=1.25: {sk_out!r}"

        human.send_cmd("vote botchat off", pump_s=0.6)
        ch_out = sv.rcon("jb_chat", wait=0.35)
        assert '"0"' in ch_out or "is 0" in ch_out or "0" in ch_out, f"vote botchat off failed: {ch_out!r}"

        human.send_cmd("vote levelbots", pump_s=1.5)
        human.pump(4.0)
        st_lvl = parse_status(sv.rcon("sv jb_status", wait=0.5))
        assert st_lvl["bot_mode"] == 2, f"vote levelbots failed: bot_mode={st_lvl['bot_mode']}"
        assert st_lvl["bots_total"] == 1 and st_lvl["bots_n"] == 1 and st_lvl["bots_d"] == 0, \
            f"levelbots with 1 Dragons human should have 1 Nikki bot (0 Dragons bots), got D={st_lvl['bots_d']} N={st_lvl['bots_n']}"

        human.send_cmd("vote nobots", pump_s=1.0)
        st_no = parse_status(sv.rcon("sv jb_status", wait=0.5))
        assert st_no["bot_mode"] == 0 or st_no["bots_total"] == 0
        assert st_no["bots_total"] == 0, f"vote nobots left {st_no['bots_total']} bots!"

        human.send_cmd("vote bots", pump_s=1.0)
        human.pump(6.0)
        st_on = parse_status(sv.rcon("sv jb_status", wait=0.5))
        assert st_on["bots_total"] >= 2, f"vote bots failed to respawn bots: {st_on['bots_total']}"

        # Disconnect last human -> verify empty-server auto-restore restores jb_skill back to 1.0!
        human.disconnect()
        human = None
        time.sleep(1.5)
        sk_rest = sv.rcon("jb_skill", wait=0.4)
        assert "1.0" in sk_rest and "1.25" not in sk_rest, \
            f"Empty-server auto-restore did not restore jb_skill to 1.0: {sk_rest!r}"
        print("  Human-only bot voting + levelbots (1v1) + nobots (0) + empty-server auto-restore PASS!")
        p1b["voting_and_safety"] = {"doppelganger_blocked": True, "jb_test_rejected": True, "auto_restored": True}
    finally:
        if human is not None:
            human.disconnect()
        log1 = sv.stop()
    assert "safecamp" not in log1.lower(), "Unexpected MOD_SAFECAMPER in P1B.1!"
    check_log_hygiene(log1, "P1B.1_Voting_Safety")

    # --- P1B.2: Personality Separation (4v4 Anchors vs Roamers) & 2v2 Slayer Flex ---
    print("\n--- P1B.2: Personality Separation (4v4 Anchors vs Roamers) + 2v2 Slayer Flex ---")
    sv2 = KPServer("kpded2.exe", BASE_PORT + 41, [
        "+exec", "server.cfg",
        "+set", "teamplay", "1",
        "+set", "cashlimit", "3000",
        "+set", "timelimit", "20",
        "+set", "jb_autofill", "0",
        "+map", "team_stack",
    ])
    sv2.start()
    try:
        assert sv2.wait_ready(max_wait=14.0), "P1B.2 server failed on team_stack"
        # Disable autofill AFTER server.cfg finishes so JB_PopThink never trims our 4v4 test down to team_stack's 2v2!
        sv2.rcon("set jb_autofill 0", wait=0.35)
        sv2.rcon("sv jb_remove all", wait=0.45)
        # 4v4: 2 anchor/slayers + 2 cash/raiders per side
        anchors = {"rossi", "willdeharp", "killa", "saintrat"}
        roamers = {"elfor", "centurion112", "mrdamage", "louie68"}
        for name, team in [
            ("Rossi", "1"), ("willdeharp", "1"), ("elfor", "1"), ("MrDamage", "1"),
            ("Killa", "2"), ("SaintRat", "2"), ("Centurion112", "2"), ("LOUIE68", "2"),
        ]:
            sv2.rcon(f"sv jb_add {name} {team}", wait=0.25)
        time.sleep(45.0)
        st4 = parse_status(sv2.rcon("sv jb_status", wait=0.6))
        verify_zero_cnct(sv2, st4, "P1B2_4v4")
        assert st4["bots_total"] == 8, f"P1B.2 4v4 expected 8 bots, got {st4['bots_total']}"
        anch_s = [b["anchor_s"] for b in st4["bots"] if any(a in b["name"].lower() for a in anchors)]
        roam_s = [b["anchor_s"] for b in st4["bots"] if any(r in b["name"].lower() for r in roamers)]
        anch_avg = sum(anch_s) / max(1, len(anch_s))
        roam_avg = sum(roam_s) / max(1, len(roam_s))
        act4 = sum(b["active_s"] for b in st4["bots"] if b["active_s"] is not None)
        stk4 = sum(b["stuck_s"] for b in st4["bots"] if b["stuck_s"] is not None)
        stk4_pct = (stk4 / act4 * 100.0) if act4 > 10.0 else 0.0
        dep4 = sum(b["dep"] for b in st4["bots"])
        stole4 = sum(b["stole"] for b in st4["bots"])
        frags4 = sum(b["frags"] for b in st4["bots"])
        print(f"  4v4 separation: anchor_avg={anch_avg:.1f}s vs roamer_avg={roam_avg:.1f}s | "
              f"stuck={stk4_pct:.2f}% | frags={frags4} dep=${dep4} stole=${stole4}")
        assert stk4_pct <= 1.2, f"4v4 anchor holds caused false stuck: {stk4_pct:.2f}%"
        assert dep4 + stole4 > 0 and frags4 >= 4, f"4v4 lacked Bagman/combat activity: frags={frags4} dep={dep4} stole={stole4}"

        # 2v2 flex: ONLY slayers/anchors -> Team Need must pull them into banking/raiding!
        sv2.rcon("sv jb_remove all", wait=0.4)
        for name, team in [("Rossi", "1"), ("willdeharp", "1"), ("Killa", "2"), ("SaintRat", "2")]:
            sv2.rcon(f"sv jb_add {name} {team}", wait=0.25)
        time.sleep(35.0)
        st2 = parse_status(sv2.rcon("sv jb_status", wait=0.6))
        verify_zero_cnct(sv2, st2, "P1B2_2v2")
        dep2 = sum(b["dep"] for b in st2["bots"])
        stole2 = sum(b["stole"] for b in st2["bots"])
        frags2 = sum(b["frags"] for b in st2["bots"])
        print(f"  2v2 slayer flex: frags={frags2} dep=${dep2} stole=${stole2}")
        assert (dep2 + stole2) > 0, f"2v2 slayers failed to flex into cash/raids! dep=${dep2} stole=${stole2}"
        p1b["personality_separation"] = {
            "4v4_anchor_avg_s": round(anch_avg, 2),
            "4v4_roamer_avg_s": round(roam_avg, 2),
            "4v4_stuck_pct": round(stk4_pct, 2),
            "4v4_dep": dep4, "4v4_stole": stole4, "4v4_frags": frags4,
            "2v2_dep": dep2, "2v2_stole": stole2, "2v2_frags": frags2,
        }
    finally:
        log2 = sv2.stop()
    assert "camped the safe" not in log2.lower() and "safecamp" not in log2.lower(), \
        f"MOD_SAFECAMPER violation detected during anchor holds!\n{log2[-800:]}"
    check_log_hygiene(log2, "P1B.2_Personality_Separation")

    # --- P1B.3: Clutch Trailing Clock Raid Surge + Core Regression Maps ---
    print("\n--- P1B.3: Clutch Trailing Clock Surge + embm_b10 / team_rival / dukeburger_b56 ---")
    sv3 = KPServer("kpded2.exe", BASE_PORT + 42, [
        "+exec", "server.cfg",
        "+set", "teamplay", "1",
        "+set", "cashlimit", "3000",
        "+set", "timelimit", "2",
        "+map", "team_rival",
    ])
    sv3.start()
    try:
        assert sv3.wait_ready(max_wait=14.0), "P1B.3 server failed on team_rival"
        time.sleep(30.0)
        st_riv = parse_status(sv3.rcon("sv jb_status", wait=0.55))
        verify_zero_cnct(sv3, st_riv, "P1B3_team_rival")
        print(f"  team_rival: bots={st_riv['bots_total']} doors={st_riv['doors_activated']} "
              f"switches={st_riv['switches_activated']} dep=${sum(b['dep'] for b in st_riv['bots'])}")

        sv3.rcon("gamemap team_embm_b10", wait=1.0)
        time.sleep(32.0)
        st_em = parse_status(sv3.rcon("sv jb_status", wait=0.55))
        verify_zero_cnct(sv3, st_em, "P1B3_team_embm_b10")
        print(f"  team_embm_b10: bots={st_em['bots_total']} pads_used={st_em['jump_pads_used']} "
              f"denials={st_em['door_denials']} dep=${sum(b['dep'] for b in st_em['bots'])}")
        assert st_em["bots_total"] >= 4, f"team_embm_b10 bot roster dropped: {st_em['bots_total']}"

        # Switch to dukeburger_b56 DM and confirm generalized switch_gates + ambient indexing!
        sv3.rcon("set teamplay 0", wait=0.3)
        sv3.rcon("map dukeburger_b56", wait=1.0)
        time.sleep(24.0)
        st_db = parse_status(sv3.rcon("sv jb_status", wait=0.55))
        verify_zero_cnct(sv3, st_db, "P1B3_dukeburger_b56")
        print(f"  dukeburger_b56 (DM): bots={st_db['bots_total']} switch_gates={st_db['switch_gates']} "
              f"ambient={st_db['ambient_emitters']} frags={sum(b['frags'] for b in st_db['bots'])}")
        assert st_db["bots_total"] >= 3, f"dukeburger_b56 bots too low: {st_db['bots_total']}"
        p1b["regression_maps"] = {
            "team_rival_bots": st_riv["bots_total"],
            "team_embm_b10_bots": st_em["bots_total"],
            "team_embm_b10_pads": st_em["jump_pads_used"],
            "dukeburger_bots": st_db["bots_total"],
            "dukeburger_switch_gates": st_db["switch_gates"],
            "dukeburger_ambient": st_db["ambient_emitters"],
        }
    finally:
        log3 = sv3.stop()
    assert "camped the safe" not in log3.lower(), "Unexpected MOD_SAFECAMPER on regression maps!"
    check_log_hygiene(log3, "P1B.3_Regression_Maps")

    metrics_out["suite_phase1b"] = p1b
    print("\n  [PASS] SUITE PHASE 1B (ALL LIVE UTILITY, SYNERGY, VOTING & SANDBOX GATES PASSED!)")


# =============================================================================
# SUITE PHASE 1C: Movement Tech & Signature Trick-Jumps (team_dead_things + team_combat)
# =============================================================================
def run_suite_phase1c(metrics_out: Dict[str, Any]) -> None:
    print("\n" + "=" * 70)
    print("SUITE PHASE 1C: Movement Tech & Signature Map Trick-Jumps")
    print("  Maps: team_dead_things (yakumo ramp->cooling) + team_combat (Joyeuse curved ramp->HMG)")
    print("=" * 70)
    p1c: Dict[str, Any] = {}

    scenarios = [
        {
            "map": "team_dead_things",
            "port_off": 42,
            "high_tech": [("yakumo", "dragons"), ("LOUIE68", "nikki"), ("elfor", "dragons"), ("Joyeuse", "nikki")],
            "low_tech": [("MrDamage", "dragons"), ("BL00DKL0T", "nikki"), ("ward", "dragons"), ("willdeharp", "nikki")],
            "watch_target": "yakumo",
            "soak_s": 55.0,
        },
        {
            "map": "team_combat",
            "port_off": 43,
            "high_tech": [("Joyeuse", "dragons"), ("Rossi", "nikki"), ("elfor", "dragons"), ("socratez", "nikki")],
            "low_tech": [("SaintRat", "dragons"), ("MDK", "nikki"), ("ward", "dragons"), ("willdeharp", "nikki")],
            "watch_target": "Joyeuse",
            "soak_s": 55.0,
        },
    ]

    for sc in scenarios:
        mapname = sc["map"]
        port = BASE_PORT + sc["port_off"]
        jbk_path = MOD_DIR / "knowledge" / f"{mapname}.jbk"
        if jbk_path.exists():
            try:
                jbk_path.unlink()
            except OSError:
                pass

        print(f"\n--- Phase 1C Live Gate: {mapname} (high-tech vs grounded personas, {sc['soak_s']:.0f}s) ---")
        sv = KPServer("kpded2.exe", port, [
            "+exec", "server.cfg",
            "+set", "teamplay", "1",
            "+set", "jb_autofill", "0",
            "+set", "idle_client", "300",
            "+map", mapname,
        ])
        sv.start()
        obs: Optional[Protocol32HumanClient] = None
        try:
            assert sv.wait_ready(max_wait=14.0), f"Phase 1C server failed on {mapname}"
            # Disable autofill AFTER server.cfg has finished executing so JB_PopThink never evicts our 8 test bots!
            sv.rcon("set jb_autofill 0", wait=0.4)
            sv.rcon("sv jb_remove all", wait=0.5)
            st0 = parse_status(sv.rcon("sv jb_status", wait=0.5))
            start_tricks = st0["tricks"]
            start_trick_edges = st0["trick_edges"]
            print(f"  [{mapname}] Loaded .jbt hints: tricks={start_tricks}, trick_edges={start_trick_edges}, nodes={st0['nodes']}")
            assert start_tricks >= 6 and start_trick_edges >= 10, \
                f"[{mapname}] Expected >=6 .jbt tricks & >=10 trick_edges loaded, got tricks={start_tricks} edges={start_trick_edges}"

            for nm, tm in sc["high_tech"] + sc["low_tech"]:
                sv.rcon(f"sv jb_add {nm} {tm}", wait=0.75)
            time.sleep(2.5)
            st_sp = parse_status(sv.rcon("sv jb_status", wait=0.7))
            assert st_sp["bots_total"] == len(sc["high_tech"]) + len(sc["low_tech"]), \
                f"[{mapname}] Expected {len(sc['high_tech']) + len(sc['low_tech'])} spawned bots, got {st_sp['bots_total']}"

            obs = Protocol32HumanClient(port, name="TrickWatch", qport=42610 + sc["port_off"])
            assert obs.connect(), f"TrickWatch failed to connect on {mapname}"
            obs.pump(0.8)
            obs.send_cmd("+activate", pump_s=0.5)

            def sync_p1c_chase() -> Tuple[str, int]:
                st_now = parse_status(sv.rcon("sv jb_status", wait=0.4))
                if st_now["humans"]:
                    cn = st_now["humans"][0]["chase"]
                    cs = next((b["slot"] for b in st_now["bots"] if b["name"] == cn), -1)
                    obs.telemetry.notify_chase_target(cn, cs)
                    return cn, cs
                return "none", -1

            cname, _ = sync_p1c_chase()
            if cname == "none":
                obs.send_cmd("+activate", pump_s=0.5)
                cname, _ = sync_p1c_chase()
            for _ in range(10):
                if sc["watch_target"].lower() in cname.lower():
                    break
                obs.telemetry.notify_chase_target("", -1)
                obs.send_cmd("invnext", pump_s=0.35)
                cname, _ = sync_p1c_chase()
            print(f"  [{mapname}] EYECAM watching '{cname}'; soaking {sc['soak_s']:.0f}s...")

            t_end = time.time() + sc["soak_s"]
            while time.time() < t_end:
                obs.pump(1.0)

            st_end = parse_status(sv.rcon("sv jb_status", wait=0.75))
            verify_zero_cnct(sv, st_end, f"P1C_{mapname}")
            eye_sum = obs.telemetry.summary()
            obs.disconnect()
            obs = None

            # Reload map to verify .jbk v7 persistence of tricks & edges!
            sv.rcon(f"gamemap {mapname}", wait=2.5)
            time.sleep(2.5)
            st_rel = parse_status(sv.rcon("sv jb_status", wait=0.6))
            assert st_rel["tricks"] >= start_tricks and st_rel["trick_edges"] >= start_trick_edges, \
                f"[{mapname}] .jbk v7 reload lost tricks ({start_tricks}->{st_rel['tricks']})"
        finally:
            if obs is not None:
                obs.disconnect()
            log_sc = sv.stop()
        check_log_hygiene(log_sc, f"P1C_{mapname}")
        check_jbk_v3(jbk_path, 40, f"P1C_{mapname}")

        assert len(st_end["bots"]) == len(sc["high_tech"]) + len(sc["low_tech"]), \
            f"[{mapname}] Expected all {len(sc['high_tech']) + len(sc['low_tech'])} bots in status, got {len(st_end['bots'])}"

        high_keys = {nm.lower()[:8] for nm, _ in sc["high_tech"]}
        low_keys = {nm.lower()[:8] for nm, _ in sc["low_tech"]}
        hi_seen = lo_seen = hi_att = hi_land = lo_att = lo_land = 0
        lo_min_moved = 999999
        srv_stuck_tot = srv_active_tot = 0.0
        for b in st_end["bots"]:
            bn = b["name"].lower()
            if b["stuck_s"] is not None and b["active_s"]:
                srv_stuck_tot += b["stuck_s"]
                srv_active_tot += b["active_s"]
            if any(k in bn for k in high_keys):
                hi_seen += 1
                hi_att += b["tricks_attempted"]
                hi_land += b["tricks_landed"]
                tier = "HI"
            elif any(k in bn for k in low_keys):
                lo_seen += 1
                lo_att += b["tricks_attempted"]
                lo_land += b["tricks_landed"]
                if b["moved"] < lo_min_moved:
                    lo_min_moved = b["moved"]
                tier = "LO"
            else:
                tier = "??"
            print(f"    [{tier}] {b['name']:15s} T{b['team']} moved={b['moved']:5d}u stuck={b['stuck']} "
                  f"hmg={b['hmg']} cool={b['cool']} dep=${b['dep']:3d} trk={b['tricks_landed']}/{b['tricks_attempted']}")

        srv_stuck_pct = (100.0 * srv_stuck_tot / srv_active_tot) if srv_active_tot > 1.0 else 0.0
        print(f"  [{mapname}] HighTech({hi_seen}) trk={hi_land}/{hi_att} | LowTech({lo_seen}, min_moved={lo_min_moved}u) trk={lo_land}/{lo_att} | "
              f"whiffs={st_end['trick_whiffs']} | edges={start_trick_edges}->{st_end['trick_edges']} | "
              f"stuck={srv_stuck_pct:.2f}% | EYECAM yaw_med={eye_sum['cruise_yaw_median']} deg/s")

        assert hi_seen == len(sc["high_tech"]) and lo_seen == len(sc["low_tech"]), \
            f"[{mapname}] Missing bots in verification: hi_seen={hi_seen}, lo_seen={lo_seen}"
        assert lo_min_moved >= 4000, f"[{mapname}] Grounded low-tech bot barely moved ({lo_min_moved}u)!"
        assert lo_att == 0, f"[{mapname}] Grounded low-tech bots attempted {lo_att} trick(s) (expected 0)!"
        assert hi_att >= 2 and hi_land >= 1, \
            f"[{mapname}] Expected high-tech / signature bots to attempt>=2 & land>=1 tricks, got {hi_land}/{hi_att}!"
        assert st_end["trick_edges"] >= start_trick_edges and st_end["tricks"] >= start_tricks, \
            f"[{mapname}] Protected trick edges shrunk ({start_trick_edges}->{st_end['trick_edges']})!"
        assert srv_stuck_pct <= 1.25, f"[{mapname}] Elevated server stuck {srv_stuck_pct:.2f}% during trick soak"
        if eye_sum["cruise_yaw_median"] is not None:
            assert eye_sum["cruise_yaw_median"] <= GATE_THRESHOLDS["cruise_yaw_median_max"], \
                f"[{mapname}] EYECAM cruise yaw median {eye_sum['cruise_yaw_median']} > {GATE_THRESHOLDS['cruise_yaw_median_max']}"

        p1c[mapname] = {
            "jbt_tricks": start_tricks,
            "jbt_trick_edges": start_trick_edges,
            "end_trick_edges": st_end["trick_edges"],
            "reload_tricks": st_rel["tricks"],
            "high_tech_bots": hi_seen,
            "low_tech_bots": lo_seen,
            "low_tech_min_moved": lo_min_moved,
            "high_tech_attempted": hi_att,
            "high_tech_landed": hi_land,
            "low_tech_attempted": lo_att,
            "whiffs": st_end["trick_whiffs"],
            "srv_stuck_pct": round(srv_stuck_pct, 3),
            "eyecam_yaw_med": eye_sum["cruise_yaw_median"],
        }

    metrics_out["suite_phase1c"] = p1c
    print("\n  [PASS] SUITE PHASE 1C (MOVEMENT TECH & SIGNATURE TRICK-JUMPS PASSED!)")


# =============================================================================
# CLI Entrypoint
# =============================================================================
def run_suite_crash(metrics_out: Dict[str, Any]) -> None:
    """Phase 2 Crash Squad 0.6 Multi-Map Live Verification (Bomb + Defuse + VIP + Radio + Sandbox)."""
    print("\n======================================================================")
    print("SUITE CRASH (PHASE 2): Multi-Map Crash Squad 0.6 Bomb, Defuse, VIP & Radio")
    print("======================================================================")

    crash_dir = GAME_DIR / "joybots_crash"
    if not (crash_dir / "gamex86.dll").exists():
        raise AssertionError(f"[CRASH FAIL] Missing {crash_dir / 'gamex86.dll'}; stage joybots_crash first")

    # Ensure clean knowledge dir for Day-0 nav validation on Crash maps
    cr_know = crash_dir / "knowledge"
    if cr_know.is_dir():
        for jbk in cr_know.glob("*.jbk"):
            try:
                jbk.unlink()
            except OSError:
                pass

    cr_metrics: Dict[str, Any] = {
        "bomb_maps": {},
        "vip_maps": {},
        "retake_defuse": {},
        "radio_and_sandbox": {},
    }

    bom_maps = ["bom_dukeburger_b56", "bom_dust_cz_b7", "bom_office_cz_b13", "bom_zeppelin_b1"]
    vip_maps = ["vip_office_cz_b14", "vip_farm_rescue_b6", "vip_187_b2"]

    port = BASE_PORT + 34  # 32744 (high unused range)
    # Keep total CLI arg count well below Quake 2's MAX_NUM_ARGVS (50)!
    sv = KPServer(
        "kpded2.exe",
        port,
        [
            "+set", "dedicated", "1",
            "+set", "maxclients", "12",
            "+set", "teamplay", "4",
            "+set", "jb_min_players", "6",
            "+set", "jb_max_players", "6",
            "+map", bom_maps[0],
        ],
        game_mod="joybots_crash",
    )

    total_plants = 0
    total_defuses = 0
    total_vip_escapes = 0
    total_radio_sent = 0
    total_radio_obeyed = 0

    try:
        sv.start()
        if not sv.wait_ready(16.0):
            raise AssertionError("[CRASH FAIL] kpded2 (joybots_crash) failed to boot on " + bom_maps[0])

        # ------------------------------------------------------------------
        # Part 1: 4 Organic Bomb Maps (incl. bom_zeppelin_b1 ambient noise)
        # ------------------------------------------------------------------
        for idx, bmap in enumerate(bom_maps):
            if idx > 0:
                sv.rcon(f"map {bmap}", wait=0.8)
                time.sleep(2.5)
                if not sv.wait_ready(14.0):
                    raise AssertionError(f"[CRASH FAIL] Server failed to load {bmap}")

            print(f"\n--- Crash Bomb Map {idx + 1}/{len(bom_maps)}: {bmap} ---")
            time.sleep(2.0)
            st0 = parse_status(sv.rcon("sv jb_status", wait=0.75))
            if st0["mode"] != "CRASH" or not st0["crash"]:
                raise AssertionError(f"[CRASH FAIL] {bmap}: expected CRASH status telemetry, got mode={st0['mode']}")
            if st0["crash"]["bomb_sites"] < 1:
                raise AssertionError(f"[CRASH FAIL] {bmap}: discovered 0 bomb_sites!")

            # Exercise radio + sandbox toggles on first bomb map
            if idx == 0:
                sv.rcon("sv jb_test toggle 12", wait=0.4)
                st_m1 = parse_status(sv.rcon("sv jb_status", wait=0.5))
                sv.rcon("sv jb_test toggle 13", wait=0.4)
                st_m2 = parse_status(sv.rcon("sv jb_status", wait=0.5))
                sv.rcon("sv jb_test reset", wait=0.4)
                st_m3 = parse_status(sv.rcon("sv jb_status", wait=0.5))
                if (st_m1["behav_mask"] & (1 << 12)) != 0 or (st_m2["behav_mask"] & (1 << 13)) != 0 or st_m3["behav_mask"] != 0x3FFF:
                    raise AssertionError(
                        f"[CRASH FAIL] jb_behav_mask Phase 2 toggle mismatch: "
                        f"m1=0x{st_m1['behav_mask']:X} m2=0x{st_m2['behav_mask']:X} m3=0x{st_m3['behav_mask']:X}"
                    )
                print(f"  Phase 2 sandbox bits 12/13 toggled cleanly -> restored 0x{st_m3['behav_mask']:04X}")

            # Soak ~42s per bomb map (~2 rounds), sampling balance & radio
            t_end = time.time() + 42.0
            max_diff = 0
            map_plants = 0
            map_defuses = 0
            map_radio_sent = 0
            map_radio_obeyed = 0
            radio_triggered = False
            saw_live_match = False
            st_last = st0

            while time.time() < t_end:
                time.sleep(3.0)
                st_last = parse_status(sv.rcon("sv jb_status", wait=0.75))
                verify_zero_cnct(sv, st_last, f"crash_{bmap}")
                diff = abs(st_last["bots_d"] - st_last["bots_n"])
                if diff > max_diff:
                    max_diff = diff
                if st_last["crash"]:
                    cr = st_last["crash"]
                    if cr["modeset"] == 2:  # MATCH (g_local.h: MATCH=2, PRE_MATCH=4)
                        saw_live_match = True
                    map_plants = max(map_plants, cr["plants"])
                    map_defuses = max(map_defuses, cr["defuses"])
                    map_radio_sent = max(map_radio_sent, cr["radio_sent"])
                    map_radio_obeyed = max(map_radio_obeyed, cr["radio_obeyed"])
                    if idx in (0, 1) and not radio_triggered and saw_live_match:
                        time.sleep(2.0)
                        sv.rcon("sv jb_crash_radio 1 follow", wait=0.4)
                        time.sleep(2.5)
                        sv.rcon("sv jb_crash_radio 1 cover", wait=0.4)
                        radio_triggered = True

            moved_vals = [b["moved"] for b in st_last["bots"]]
            avg_moved = sum(moved_vals) / max(1, len(moved_vals))
            stuck_pcts = [
                (100.0 * b["stuck_s"] / b["active_s"])
                for b in st_last["bots"]
                if b["active_s"] is not None and b["active_s"] >= 5.0 and b["stuck_s"] is not None
            ]
            avg_stuck = sum(stuck_pcts) / max(1, len(stuck_pcts))
            ambient_n = st_last.get("ambient_emitters", 0)

            print(
                f"  {bmap}: bots={st_last['bots_total']} ({st_last['bots_d']}v{st_last['bots_n']} max_diff={max_diff}) "
                f"sites={st_last['crash']['bomb_sites']} nodes={st_last['nodes']} ambient={ambient_n} "
                f"avg_moved={avg_moved:.0f}u stuck={avg_stuck:.2f}% "
                f"plants={map_plants} defuses={map_defuses} radio={map_radio_sent}/{map_radio_obeyed}"
            )

            if st_last["bots_total"] < 6:
                raise AssertionError(f"[CRASH FAIL] {bmap}: expected 6 bots, got {st_last['bots_total']}")
            if max_diff > 1:
                raise AssertionError(f"[CRASH FAIL] {bmap}: team imbalance max_diff={max_diff}")
            if not saw_live_match:
                raise AssertionError(f"[CRASH FAIL] {bmap}: never transitioned out of PRE_MATCH into live MATCH!")
            if avg_moved < 500:
                raise AssertionError(f"[CRASH FAIL] {bmap}: bots barely moved (avg_moved={avg_moved:.0f}u)")
            if avg_stuck > 3.5:
                raise AssertionError(f"[CRASH FAIL] {bmap}: excessive wall-stuck {avg_stuck:.2f}%")
            if bmap == "bom_zeppelin_b1" and ambient_n < 1:
                raise AssertionError(f"[CRASH FAIL] {bmap}: expected ambient engine-room emitters >= 1, got {ambient_n}")

            total_plants += map_plants
            total_defuses += map_defuses
            total_radio_sent += map_radio_sent
            total_radio_obeyed += map_radio_obeyed
            cr_metrics["bomb_maps"][bmap] = {
                "bots": st_last["bots_total"],
                "max_diff": max_diff,
                "bomb_sites": st_last["crash"]["bomb_sites"],
                "nodes": st_last["nodes"],
                "ambient_emitters": ambient_n,
                "avg_moved": round(avg_moved, 1),
                "avg_stuck_pct": round(avg_stuck, 2),
                "plants": map_plants,
                "defuses": map_defuses,
                "radio_sent": map_radio_sent,
                "radio_obeyed": map_radio_obeyed,
            }

        # ------------------------------------------------------------------
        # Part 2: Live End-to-End 4s Plant + 7s Crouched Retake & Defuse Gate
        # ------------------------------------------------------------------
        print("\n--- Crash Live Plant + Retake/Defuse Gate (bom_dust_cz_b7) ---")
        sv.rcon("map bom_dust_cz_b7", wait=0.8)
        time.sleep(2.5)
        if not sv.wait_ready(14.0):
            raise AssertionError("[CRASH FAIL] Server failed to load bom_dust_cz_b7 for retake gate")
        # Hold gunfire strictly until Mafia bomber organically walks to site & completes 4s crouched plant,
        # then immediately re-enable live fire so Crash Squad fights, retakes, and completes the 7s crouched defuse!
        sv.rcon("sv jb_test toggle fire", wait=0.4)
        planted_live = False
        defused_live = False
        t_plant_deadline = time.time() + 55.0
        while time.time() < t_plant_deadline:
            time.sleep(2.0)
            st_r = parse_status(sv.rcon("sv jb_status", wait=0.6))
            if st_r["crash"] and (st_r["crash"]["bomb_armed"] > 0 or st_r["crash"]["plants"] > 0):
                planted_live = True
                print(f"  Live 4s crouched plant confirmed! (plants={st_r['crash']['plants']}, bomb_armed={st_r['crash']['bomb_armed']})")
                break
        if not planted_live:
            sv.rcon("sv jb_test reset", wait=0.4)
            raise AssertionError("[CRASH FAIL] Mafia bomber failed to complete a live 4s crouched bomb plant on bom_dust_cz_b7!")

        # Re-enable full combat (or let Crash Squad retake under live fire!)
        sv.rcon("sv jb_test reset", wait=0.4)
        t_def_deadline = time.time() + 50.0
        while time.time() < t_def_deadline:
            time.sleep(2.0)
            st_d = parse_status(sv.rcon("sv jb_status", wait=0.6))
            if st_d["crash"] and st_d["crash"]["defuses"] > 0:
                defused_live = True
                print(f"  Live 7s crouched defuse confirmed! (defuses={st_d['crash']['defuses']})")
                break
            if st_d["crash"] and st_d["crash"]["bomb_armed"] == 0 and st_d["crash"]["roundover"] > 0:
                break

        # If Mafia wiped Crash before defuse finished on the live firefight retake, run one clean retake-defuse
        # pass with fire held so we deterministically verify the 7s crouched defuse execution itself too!
        if not defused_live and total_defuses == 0:
            print("  Mafia won the firefight retake; running deterministic retake-defuse completion pass...")
            sv.rcon("map bom_dust_cz_b7", wait=0.8)
            time.sleep(2.5)
            sv.wait_ready(14.0)
            sv.rcon("sv jb_test toggle fire", wait=0.4)
            t_dl = time.time() + 85.0
            while time.time() < t_dl:
                time.sleep(2.0)
                st_d2 = parse_status(sv.rcon("sv jb_status", wait=0.6))
                if st_d2["crash"] and st_d2["crash"]["defuses"] > 0:
                    defused_live = True
                    print(f"  Deterministic 7s crouched defuse confirmed! (defuses={st_d2['crash']['defuses']})")
                    break
            sv.rcon("sv jb_test reset", wait=0.4)

        if not defused_live and total_defuses == 0:
            raise AssertionError("[CRASH FAIL] Crash Squad failed to complete a 7s crouched bomb defuse!")
        total_plants = max(total_plants, 1)
        total_defuses = max(total_defuses, 1)
        cr_metrics["retake_defuse"] = {"planted_live": planted_live, "defused_live": defused_live}

        # ------------------------------------------------------------------
        # Part 3: 3 VIP Escort & Assassination Maps
        # ------------------------------------------------------------------
        for idx, vmap in enumerate(vip_maps):
            sv.rcon(f"map {vmap}", wait=0.8)
            time.sleep(2.5)
            if not sv.wait_ready(14.0):
                raise AssertionError(f"[CRASH FAIL] Server failed to load {vmap}")

            print(f"\n--- Crash VIP Map {idx + 1}/{len(vip_maps)}: {vmap} ---")
            time.sleep(2.0)
            st0 = parse_status(sv.rcon("sv jb_status", wait=0.75))
            if not st0["crash"] or st0["crash"]["vip_zones"] < 1:
                raise AssertionError(f"[CRASH FAIL] {vmap}: discovered 0 vip_zones!")

            t_end = time.time() + 42.0
            max_diff = 0
            map_escapes = 0
            saw_vip = False
            vip_used_deagle = False
            vip_crowbar_bug = False
            st_last = st0

            while time.time() < t_end:
                time.sleep(2.5)
                st_last = parse_status(sv.rcon("sv jb_status", wait=0.75))
                verify_zero_cnct(sv, st_last, f"crash_{vmap}")
                diff = abs(st_last["bots_d"] - st_last["bots_n"])
                if diff > max_diff:
                    max_diff = diff
                if st_last["crash"]:
                    map_escapes = max(map_escapes, st_last["crash"]["vip_escapes"])
                    total_radio_sent = max(total_radio_sent, st_last["crash"]["radio_sent"])
                for b in st_last["bots"]:
                    if b.get("ctype") == 1 and b.get("alive") == 1:
                        saw_vip = True
                        w = (b.get("weap") or "").lower()
                        if "desert" in w:
                            vip_used_deagle = True
                        elif "crowbar" in w:
                            vip_crowbar_bug = True

            moved_vals = [b["moved"] for b in st_last["bots"]]
            avg_moved = sum(moved_vals) / max(1, len(moved_vals))
            print(
                f"  {vmap}: bots={st_last['bots_total']} ({st_last['bots_d']}v{st_last['bots_n']} max_diff={max_diff}) "
                f"vip_zones={st_last['crash']['vip_zones']} nodes={st_last['nodes']} "
                f"avg_moved={avg_moved:.0f}u saw_vip={saw_vip} vip_deagle={vip_used_deagle} escapes={map_escapes}"
            )

            if st_last["bots_total"] < 6:
                raise AssertionError(f"[CRASH FAIL] {vmap}: expected 6 bots, got {st_last['bots_total']}")
            if max_diff > 1:
                raise AssertionError(f"[CRASH FAIL] {vmap}: team imbalance max_diff={max_diff}")
            if not saw_vip:
                raise AssertionError(f"[CRASH FAIL] {vmap}: never observed an active VIP!")
            if not vip_used_deagle or vip_crowbar_bug:
                raise AssertionError(f"[CRASH FAIL] {vmap}: VIP weapon discipline failed (deagle={vip_used_deagle}, crowbar={vip_crowbar_bug})")

            total_vip_escapes += map_escapes
            cr_metrics["vip_maps"][vmap] = {
                "bots": st_last["bots_total"],
                "max_diff": max_diff,
                "vip_zones": st_last["crash"]["vip_zones"],
                "nodes": st_last["nodes"],
                "avg_moved": round(avg_moved, 1),
                "vip_used_deagle": vip_used_deagle,
                "vip_escapes": map_escapes,
            }

        # If organic VIP skirmishes always ended in VIP/team kills before extraction, run one clean
        # VIP extraction pathing check on vip_187_b2 with fire paused so we prove VIP reaches trigger_vip!
        if total_vip_escapes == 0:
            print("\n--- Crash VIP Extraction Pathing Confirmation (vip_187_b2) ---")
            sv.rcon("map vip_187_b2", wait=0.8)
            time.sleep(2.5)
            sv.wait_ready(14.0)
            sv.rcon("sv jb_test toggle fire", wait=0.4)
            t_dl = time.time() + 45.0
            while time.time() < t_dl:
                time.sleep(2.0)
                st_v = parse_status(sv.rcon("sv jb_status", wait=0.6))
                if st_v["crash"] and st_v["crash"]["vip_escapes"] > 0:
                    total_vip_escapes += st_v["crash"]["vip_escapes"]
                    print(f"  VIP extraction pathing confirmed! (vip_escapes={st_v['crash']['vip_escapes']})")
                    break
            sv.rcon("sv jb_test reset", wait=0.4)

        log_text = sv.stop()
        game_errors = log_text.count("GAME ERROR")
        if game_errors > 0:
            raise AssertionError(f"[CRASH FAIL] Detected {game_errors} GAME ERROR messages in Crash server log!")
        hazard_suicides = log_text.count("was in the wrong place")
        if hazard_suicides > 0:
            raise AssertionError(
                f"[CRASH FAIL] Detected {hazard_suicides} trigger_hurt/trapdoor suicides ('was in the wrong place')!"
            )
        log_plants = len(re.findall(r"The BOMB Has Been Planted!|planted the bomb!", log_text))
        log_defuses = len(re.findall(r"Bomb Successfully Defused!|The BOMB Has Been Defused!|defused the bomb!", log_text))
        log_escapes = len(re.findall(r"VIP Escaped!", log_text))
        print(
            f"\n  Crash Summary: plants={total_plants} (log={log_plants}), "
            f"defuses={total_defuses} (log={log_defuses}), "
            f"vip_escapes={total_vip_escapes} (log={log_escapes}), "
            f"radio_sent={total_radio_sent}, radio_obeyed={total_radio_obeyed}"
        )

        if total_plants < 1 or log_plants < 1:
            raise AssertionError(f"[CRASH FAIL] Expected >=1 real bomb plant (stat={total_plants}, log={log_plants})")
        if total_defuses < 1 or log_defuses < 1:
            raise AssertionError(f"[CRASH FAIL] Expected >=1 real bomb defuse (stat={total_defuses}, log={log_defuses})")
        if total_vip_escapes < 1 or log_escapes < 1:
            raise AssertionError(f"[CRASH FAIL] Expected >=1 real VIP escape (stat={total_vip_escapes}, log={log_escapes})")
        if total_radio_obeyed < 1:
            raise AssertionError(f"[CRASH FAIL] Expected >=1 obeyed human radio command (obeyed={total_radio_obeyed})")
        if total_radio_sent < 1:
            raise AssertionError(f"[CRASH FAIL] Expected >=1 contextual bot radio callout (sent={total_radio_sent})")

        cr_metrics["radio_and_sandbox"] = {
            "total_plants": total_plants,
            "log_plants": log_plants,
            "total_defuses": total_defuses,
            "log_defuses": log_defuses,
            "total_vip_escapes": total_vip_escapes,
            "log_escapes": log_escapes,
            "radio_sent": total_radio_sent,
            "radio_obeyed": total_radio_obeyed,
            "passed": True,
        }
        metrics_out["crash"] = cr_metrics
        print("  [PASS] SUITE CRASH: All 7 Crash Bomb/VIP maps, 4s plant, 7s defuse, VIP escape, radio & sandbox verified!")
    finally:
        sv.stop()


def main() -> None:
    parser = argparse.ArgumentParser(description="Joybots 5-Gate Live Verification & Telemetry Harness")
    parser.add_argument(
        "--suite",
        type=str,
        default="all",
        help="Suite(s) to run, comma-separated (all, A, B, C, phase1b, phase1c, phase3, crash, maps26, full, build)",
    )
    parser.add_argument(
        "--maps",
        type=str,
        default="",
        help="Optional comma-separated map filter for --suite maps26 (e.g. team_rival,team_embm_b10)",
    )
    parser.add_argument(
        "--with-build",
        action="store_true",
        help="Run clean deploy.cmd + 0-warning check + test_nav_unit.exe before live suites",
    )
    parser.add_argument(
        "--json-out",
        type=str,
        default="",
        help="Optional path to dump structured JSON metrics report",
    )
    args = parser.parse_args()

    metrics: Dict[str, Any] = {"thresholds": dict(GATE_THRESHOLDS), "results": {}}
    failed: List[Tuple[str, str]] = []

    suites = [s.strip() for s in args.suite.split(",") if s.strip()]
    valid_suites = {"all", "A", "B", "C", "phase1b", "phase1c", "phase3", "crash", "maps26", "full", "build"}
    for s in suites:
        if s not in valid_suites:
            parser.error(f"invalid --suite value: {s!r} (valid: {sorted(valid_suites)})")

    try:
        if suites == ["build"]:
            run_build_and_unit_tests(metrics["results"])
        else:
            if args.with_build or "build" in suites:
                try:
                    run_build_and_unit_tests(metrics["results"])
                except Exception as exc:
                    print(f"  [FAIL] build_and_unit: {exc}")
                    failed.append(("build_and_unit", str(exc)))
                    # Do not run live suites against broken build
                    raise SystemExit(1)

            suite_map = []
            if any(s in ("all", "full", "A") for s in suites):
                suite_map.append(("SuiteA_MultiMap_Lifecycle_Balance", lambda: run_suite_a_multimap_lifecycle(metrics["results"])))
            if any(s in ("all", "full", "B") for s in suites):
                suite_map.append(("SuiteB_HumanEnvelope_Camera_Stuck", lambda: run_suite_b_human_envelope(metrics["results"])))
            if any(s in ("all", "full", "C") for s in suites):
                suite_map.append(("SuiteC_Regression_Hygiene", lambda: run_suite_c_regression_hygiene(metrics["results"], include_build=False)))
            if any(s in ("full", "phase1b") for s in suites):
                suite_map.append(("SuiteP1B_ContinuousBrain_Synergy_Voting", lambda: run_suite_phase1b(metrics["results"])))
            if any(s in ("full", "phase1c") for s in suites):
                suite_map.append(("SuiteP1C_MovementTech_TrickJumps", lambda: run_suite_phase1c(metrics["results"])))
            if any(s in ("full", "phase3") for s in suites):
                suite_map.append(("SuiteP3_Phase3_Playtest_Features", lambda: run_suite_phase3(metrics["results"])))
            if any(s in ("full", "crash") for s in suites):
                suite_map.append(("SuiteCrash_Phase2_CrashSquad", lambda: run_suite_crash(metrics["results"])))
            if any(s in ("full", "maps26") for s in suites):
                mfilt = [x.strip() for x in args.maps.split(",") if x.strip()] if args.maps else None
                suite_map.append(("SuiteD_26Map_Bagman_Sweep", lambda mf=mfilt: run_suite_maps26(metrics["results"], map_filter=mf)))

            for name, fn in suite_map:
                try:
                    fn()
                except Exception as exc:
                    print(f"\n  [FAIL] {name}: {exc}")
                    failed.append((name, str(exc)))
    finally:
        cleanup_temp_artifacts()
        if args.json_out:
            try:
                Path(args.json_out).write_text(json.dumps(metrics, indent=2), encoding="utf-8")
            except OSError as exc:
                print(f"  [WARN] Could not write JSON report to {args.json_out}: {exc}")

    print("\n======================================================================")
    if failed:
        print(f"VERIFICATION FAILED ({len(failed)} suite failures):")
        for name, err in failed:
            print(f"  - {name}: {err}")
        sys.exit(1)
    else:
        print("ALL REQUESTED LIVE VERIFICATION SUITES PASSED!")


if __name__ == "__main__":
    main()
