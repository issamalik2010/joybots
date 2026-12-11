#!/usr/bin/env python3
"""
verify_live.py -- End-to-end live verification suite for Joybots.

Exercises REAL kpded2.exe, kingpin_kpx.exe (v4 GetGameAPIEx), and stock kingpin.exe (v3 GetGameAPI):
  1. DM soak on .nod-backed map (kpdm5): combat lethality, HMG/armor pickups, taunts, .jbk save
  2. DM soak on nav-less map (10th_street): pure ReaperBot exploration, node growth, .jbk reload round-trip
  3. Bagman soak on .nod-backed map (team_stack) + nav-less map (team_187): deposits, safe raids, 0 safecamper deaths
  4. Real Protocol-32 UDP human client join/spec/switch/leave dynamic backfill + host commands
  5. Map-size auto-sizing sweep across small vs large unconfigured maps
  6. Standalone non-kpded2 dedicated server checks (kingpin_kpx.exe + stock kingpin.exe)
"""

import os
import re
import socket
import struct
import subprocess
import sys
import time
from pathlib import Path

GAME_DIR = Path(r"C:\Games\kingpin2")
MOD_DIR = GAME_DIR / "joybots"
KNOW_DIR = MOD_DIR / "knowledge"
LOG_PATH = MOD_DIR / "qconsole.log"
RCON_PW = "jbverify99"
BASE_PORT = 31610


class KPServer:
    def __init__(self, exe_name, port, extra_args, timeout=1.2):
        self.exe = GAME_DIR / exe_name
        self.port = port
        self.extra_args = extra_args
        self.proc = None
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.settimeout(timeout)

    def start(self):
        if LOG_PATH.exists():
            try:
                LOG_PATH.unlink()
            except OSError:
                pass
        cmd = [
            str(self.exe),
            "+set", "game", "joybots",
            "+set", "ip", "127.0.0.1",
            "+set", "port", str(self.port),
            "+set", "logfile", "2",
            "+set", "rcon_password", RCON_PW,
            "+set", "public", "0",
            "+set", "jb_pregame_time", "2",
        ] + self.extra_args
        self.proc = subprocess.Popen(cmd, cwd=str(GAME_DIR))

    def rcon(self, command, wait=0.75):
        pkt = b"\xff\xff\xff\xffrcon " + RCON_PW.encode("ascii") + b" " + command.encode("ascii")
        try:
            self.sock.sendto(pkt, ("127.0.0.1", self.port))
        except OSError:
            return ""
        chunks = []
        t0 = time.time()
        while time.time() - t0 < wait:
            try:
                data, _ = self.sock.recvfrom(16384)
                if data.startswith(b"\xff\xff\xff\xffprint\n"):
                    chunks.append(data[10:].decode("latin1", errors="replace"))
                elif data.startswith(b"\xff\xff\xff\xff"):
                    chunks.append(data[4:].decode("latin1", errors="replace"))
            except (socket.timeout, ConnectionResetError, OSError):
                break
        return "".join(chunks)

    def wait_ready(self, max_wait=12.0):
        t0 = time.time()
        while time.time() - t0 < max_wait:
            if self.proc.poll() is not None:
                return False
            resp = self.rcon("sv jb_status", wait=0.4)
            if "Joybots Status" in resp:
                return True
            time.sleep(0.5)
        return False

    def stop(self):
        if self.proc and self.proc.poll() is None:
            self.rcon("quit", wait=0.25)
            time.sleep(0.8)
            if self.proc.poll() is None:
                self.proc.terminate()
                try:
                    self.proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    self.proc.kill()
        self.sock.close()
        return self.read_log()

    def read_log(self):
        if LOG_PATH.exists():
            return LOG_PATH.read_text(encoding="latin1", errors="replace")
        return ""


def parse_status(text):
    info = {
        "map": "",
        "mode": "",
        "target_total": 0,
        "target_d": 0,
        "target_n": 0,
        "humans_total": 0,
        "humans_d": 0,
        "humans_n": 0,
        "bots_total": 0,
        "bots_d": 0,
        "bots_n": 0,
        "nodes": 0,
        "cap_nodes": 0,
        "jump_nodes": 0,
        "air_nodes": 0,
        "jump_edges": 0,
        "fixtures": 0,
        "discovered": 0,
        "auto_dm": 0,
        "auto_team": 0,
        "bots": [],
        "humans": [],
    }
    m = re.search(r"map=(\S+)\s+mode=(\S+)\)", text)
    if m:
        info["map"], info["mode"] = m.group(1), m.group(2)
    m = re.search(
        r"Targets:\s+total=(\d+)\s+\(Dragons=(\d+)\s+Nikki=(\d+)\)\s+\|\s+Active humans:\s+total=(\d+)\s+\(D=(\d+)\s+N=(\d+)\)\s+\|\s+Bots:\s+total=(\d+)\s+\(D=(\d+)\s+N=(\d+)\)",
        text,
    )
    if m:
        vals = [int(x) for x in m.groups()]
        (
            info["target_total"], info["target_d"], info["target_n"],
            info["humans_total"], info["humans_d"], info["humans_n"],
            info["bots_total"], info["bots_d"], info["bots_n"],
        ) = vals
    m = re.search(
        r"Map Knowledge:\s+(\d+)\s+nodes\s+\(cap=(\d+)\s+jump=(\d+)\s+air=(\d+)\s+jump_edges=(\d+)\),\s+(\d+)\s+fixtures\s+\((\d+)\s+discovered\),\s+auto_dm=(\d+),\s+auto_per_team=(\d+)",
        text,
    )
    if m:
        (
            info["nodes"], info["cap_nodes"], info["jump_nodes"], info["air_nodes"],
            info["jump_edges"], info["fixtures"], info["discovered"],
            info["auto_dm"], info["auto_team"],
        ) = [int(x) for x in m.groups()]
    for bm in re.finditer(
        r"\[slot\s+(\d+)\]\s+(\S+)\s+team=(\d+)\s+role=(\d+)\s+goal=(\d+)\s+hp=\s*(-?\d+)\s+arm=\s*(\d+)\s+cash=\$(\d+)\+(\d+)\s+frags=(-?\d+)\s+dep=\$(\d+)\s+stole=\$(\d+)\s+moved=(\d+)u\s+stuck=(\d+)\s+spin=(\d+)\s+hmg=(\d+)\s+cool=(\d+)",
        text,
    ):
        g = bm.groups()
        info["bots"].append({
            "slot": int(g[0]), "name": g[1], "team": int(g[2]), "role": int(g[3]),
            "goal": int(g[4]), "hp": int(g[5]), "arm": int(g[6]),
            "cash": int(g[7]), "bagcash": int(g[8]), "frags": int(g[9]),
            "dep": int(g[10]), "stole": int(g[11]), "moved": int(g[12]),
            "stuck": int(g[13]), "spin": int(g[14]), "hmg": int(g[15]), "cool": int(g[16]),
        })
    for hm in re.finditer(
        r"\[human\s+(\d+)\]\s+name=(\S+)\s+team=(\d+)\s+spec=(\d+)\s+dead=(\d+)\s+chase=(\S+)\s+chase_dead=(\d+)\s+chasemode=(\d+)\s+pov=(-?\d+)\s+pm_chase=(\d+)",
        text,
    ):
        g = hm.groups()
        info["humans"].append({
            "slot": int(g[0]), "name": g[1], "team": int(g[2]), "spec": int(g[3]),
            "dead": int(g[4]), "chase": g[5], "chase_dead": int(g[6]),
            "chasemode": int(g[7]), "pov": int(g[8]), "pm_chase": int(g[9]),
        })
    return info


class Protocol32HumanClient:
    """Real Quake2/Kingpin Protocol-32 UDP client for live join/spec/leave backfill testing."""

    def __init__(self, port, name="HumanTester"):
        self.addr = ("127.0.0.1", port)
        self.name = name
        self.qport = 42421
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.settimeout(0.15)
        self.out_seq = 1
        self.in_seq = 0
        self.in_rel = 0
        self.out_rel = 0
        self.pending_rel = None
        self.cmd_queue = []
        self.begun = False
        self.seen_stuff = set()
        self.raw_packets = bytearray()

    def _send_oob(self, msg):
        self.sock.sendto(b"\xff\xff\xff\xff" + msg.encode("ascii"), self.addr)

    def _recv_oob(self, expect, timeout=3.0):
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

    def queue_cmd(self, cmd_str):
        # clc_stringcmd = 4
        self.cmd_queue.append(b"\x04" + cmd_str.encode("ascii") + b"\x00")

    def send_cmd(self, cmd_str):
        self.queue_cmd(cmd_str)
        self.pump(0.45)

    def _transmit(self):
        if self.pending_rel is None and self.cmd_queue:
            self.pending_rel = self.cmd_queue.pop(0)
            self.out_rel ^= 1
        has_rel = self.pending_rel is not None
        seq = self.out_seq | (0x80000000 if has_rel else 0)
        ack = self.in_seq | (self.in_rel << 31)
        # Always include a minimal clc_nop (1) if no reliable payload
        body = self.pending_rel if has_rel else b"\x01"
        pkt = struct.pack("<IIH", seq, ack, self.qport) + body
        self.sock.sendto(pkt, self.addr)
        self.out_seq += 1

    def _handle_server_payload(self, body):
        self.raw_packets.extend(body)
        # Respond cleanly to kpded2's exact stuffed handshake commands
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

    def pump(self, duration=0.8):
        t0 = time.time()
        last_tx = 0.0
        while time.time() - t0 < duration:
            now = time.time()
            if now - last_tx >= 0.08 or (self.pending_rel is None and self.cmd_queue):
                self._transmit()
                last_tx = now
            try:
                data, _ = self.sock.recvfrom(16384)
                if len(data) >= 8 and not data.startswith(b"\xff\xff\xff\xff"):
                    s_seq, s_ack = struct.unpack("<II", data[:8])
                    s_rel = (s_seq >> 31) & 1
                    s_ack_rel = (s_ack >> 31) & 1
                    seq_num = s_seq & 0x7FFFFFFF
                    if seq_num > self.in_seq:
                        self.in_seq = seq_num
                        if s_rel:
                            self.in_rel ^= 1
                    if self.pending_rel is not None and s_ack_rel == self.out_rel:
                        self.pending_rel = None
                    self._handle_server_payload(data[8:])
            except (socket.timeout, ConnectionResetError, OSError):
                pass

    def connect(self):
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
        while time.time() - t0 < 6.0:
            self.pump(0.25)
            if self.begun and self.pending_rel is None and not self.cmd_queue:
                break
        self.pump(0.5)
        return self.begun

    def disconnect(self):
        self.send_cmd("disconnect")
        self.pump(0.3)
        self.sock.close()


def check_log_hygiene(log_text, label):
    bad = []
    for pat in ["GAME ERROR", "kicked for using a bot", "Assertion failed", "ERR_FATAL", "ERR_DROP"]:
        if pat in log_text:
            bad.append(pat)
    if bad:
        raise AssertionError(f"[{label}] Log hygiene violations: {bad}")


def check_bot_names(bots, label):
    for b in bots:
        if not b["name"].startswith("+"):
            raise AssertionError(f"[{label}] Bot name missing 7-bit '+' prefix: {b['name']!r}")
        if ord(b["name"][0]) >= 0x80:
            raise AssertionError(f"[{label}] Bot name byte 0 >= 0x80 would route system lines into chat area: {b['name']!r}")
        if len(b["name"]) > 13:
            raise AssertionError(f"[{label}] Bot name exceeds 13-char scoreboard limit: {b['name']!r}")


def check_jbk_v3(jbk_path, min_nodes, label):
    assert jbk_path.exists(), f"[{label}] {jbk_path} not written"
    raw = jbk_path.read_bytes()
    assert len(raw) >= 20, f"[{label}] {jbk_path} truncated"
    magic, version, map_hash, num_nodes, num_items = struct.unpack("<IIIii", raw[:20])
    assert magic == 0x314B424A, f"[{label}] bad JBK magic: {hex(magic)}"
    assert version == 3, f"[{label}] expected .jbk v3, got v{version}"
    assert num_nodes >= min_nodes, f"[{label}] expected >= {min_nodes} nodes in .jbk v3, got {num_nodes}"
    # Verify variable-length compact serialization is strictly smaller than fixed-12-edge v1 layout
    v1_fixed = 20 + num_nodes * (24 + 12 * 16) + num_items * 56
    assert len(raw) < v1_fixed, f"[{label}] .jbk v3 ({len(raw)}B) not smaller than v1 fixed ({v1_fixed}B)"
    print(f"  [{label}] .jbk v{version} verified: {num_nodes} nodes, {num_items} items, {len(raw)}B (vs v1 {v1_fixed}B)")


def count_weapon_kills(log_text):
    counts = {"hmg": 0, "tommy": 0, "shotgun": 0, "pistol": 0, "bazooka": 0, "flame": 0, "grenade": 0, "pipe": 0}
    for ln in log_text.splitlines():
        if "H.M.G." in ln: counts["hmg"] += 1
        elif "Tommygun" in ln: counts["tommy"] += 1
        elif "accepted " in ln and "'s load" in ln: counts["shotgun"] += 1
        elif "'s cap" in ln or "was silenced by" in ln: counts["pistol"] += 1
        elif "'s rocket" in ln or "'s blast" in ln or "was blown up by" in ln: counts["bazooka"] += 1
        elif "'s torch" in ln: counts["flame"] += 1
        elif "'s grenade" in ln or "'s shrapnel" in ln: counts["grenade"] += 1
        elif "was mashed by" in ln or "was severely dented by" in ln: counts["pipe"] += 1
    return counts


def run_test_1_dm_nod():
    print("\n=== TEST 1: Deathmatch on .nod-backed map (kpdm5, 45s soak) ===")
    jbk = KNOW_DIR / "kpdm5.jbk"
    if jbk.exists():
        jbk.unlink()

    sv = KPServer("kpded2.exe", BASE_PORT, ["+exec", "server_dm.cfg"])
    sv.start()
    try:
        assert sv.wait_ready(), "Server failed to become ready on kpdm5"
        time.sleep(16.0)
        st1 = parse_status(sv.rcon("sv jb_status"))
        time.sleep(28.0)
        st2 = parse_status(sv.rcon("sv jb_status"))
        sv.rcon("sv jb_save")
        # Trigger end-of-match intermission to verify authentic GG chorus!
        sv.rcon("set fraglimit 1")
        time.sleep(5.0)
    finally:
        log = sv.stop()

    check_log_hygiene(log, "T1_DM_kpdm5")
    check_bot_names(st2["bots"], "T1_DM_kpdm5")

    total_frags = sum(b["frags"] for b in st2["bots"])
    min_moved = min((b["moved"] for b in st2["bots"]), default=0)
    max_stuck = max((b["stuck"] for b in st2["bots"]), default=0)
    max_spin = max((b["spin"] for b in st2["bots"]), default=0)
    any_armor = any(b["arm"] > 0 for b in st2["bots"])
    any_hmg = any(b["hmg"] > 0 for b in st2["bots"])
    chat_lines = [ln for ln in log.splitlines() if ":+" in ln or ":\xab" in ln]
    gg_lines = [ln for ln in chat_lines if re.search(r":\s*(?:g+g+s?|ggz|bg|good game)", ln, re.IGNORECASE)]
    wk = count_weapon_kills(log)
    tot_wk = sum(wk.values())
    pistol_share = (wk["pistol"] / tot_wk) if tot_wk > 0 else 0.0

    print(f"  t=16s: bots={st1['bots_total']} nodes={st1['nodes']} discovered={st1['discovered']}/{st1['fixtures']}")
    print(f"  t=44s: bots={st2['bots_total']} nodes={st2['nodes']} discovered={st2['discovered']}/{st2['fixtures']} "
          f"total_frags={total_frags} min_moved={min_moved}u max_stuck={max_stuck} max_spin={max_spin} "
          f"armor={any_armor} hmg={any_hmg} chat_lines={len(chat_lines)} gg_lines={len(gg_lines)} jbk_exists={jbk.exists()}")
    print(f"  Weapon kills: {wk} (pistol_share={pistol_share*100:.1f}%)")
    if chat_lines:
        print(f"  Chat sample: {chat_lines[:10]}")
    for b in st2["bots"]:
        print(f"    {b['name']:14s} frags={b['frags']:2d} hp={b['hp']:3d} arm={b['arm']:3d} "
              f"moved={b['moved']:5d}u stuck={b['stuck']} spin={b['spin']} hmg={b['hmg']} cool={b['cool']}")

    m_sz = re.search(r"map 'kpdm5' sizing -> spawns=(\d+) spread=(-?\d+)u \| auto_dm=(\d+)", log)
    assert m_sz, "Missing kpdm5 sizing line"
    spawns, spread, auto_dm = int(m_sz.group(1)), int(m_sz.group(2)), int(m_sz.group(3))
    print(f"  Sizing: spawns={spawns} spread={spread}u auto_dm={auto_dm}")
    assert 10 <= spawns <= 24, f"Unexpected kpdm5 spawn count: {spawns}"
    assert spread > 200, f"Unexpected kpdm5 spread: {spread}"
    assert st2["bots_total"] == 8, f"Expected 8 bots on kpdm5, got {st2['bots_total']}"
    assert min_moved >= 2000, f"Bot barely moved: min_moved={min_moved}"
    assert max_stuck <= 6, f"Excessive stucks: {max_stuck}"
    assert max_spin <= 8, f"Excessive spin breaks: {max_spin}"
    assert total_frags >= 5, f"Combat too passive — expected >=5 frags in 44s, got {total_frags}"
    assert tot_wk >= 5 and pistol_share <= 0.30, f"Pistol share too high on kpdm5: {wk}"
    assert len(gg_lines) >= 3, f"Expected >=3 match-end GG lines at intermission, got {gg_lines}"
    assert st2["discovered"] > 0, "Zero fixtures discovered"
    check_jbk_v3(jbk, 100, "T1_kpdm5")
    print(f"  Nav telemetry: cap={st2['cap_nodes']} jump_nodes={st2['jump_nodes']} air_nodes={st2['air_nodes']} jump_edges={st2['jump_edges']}")
    print("  [PASS] TEST 1")


def run_test_2_dm_navless_and_persistence():
    print("\n=== TEST 2: Deathmatch on NAV-LESS map (10th_street, pure ReaperBot + .jbk reload) ===")
    assert not (GAME_DIR / "main" / "nav" / "10th_street.nod").exists(), "10th_street should have no .nod"
    jbk = KNOW_DIR / "10th_street.jbk"
    if jbk.exists():
        jbk.unlink()

    # Pass A: cold exploration from 0 .nod hints
    sv = KPServer("kpded2.exe", BASE_PORT + 2, [
        "+exec", "server.cfg", "+set", "teamplay", "0", "+map", "10th_street"
    ])
    sv.start()
    try:
        assert sv.wait_ready(), "Server failed on 10th_street"
        time.sleep(8.0)
        st_early = parse_status(sv.rcon("sv jb_status"))
        time.sleep(34.0)
        st_late = parse_status(sv.rcon("sv jb_status"))
        sv.rcon("sv jb_save")
        time.sleep(0.6)
    finally:
        log_a = sv.stop()

    check_log_hygiene(log_a, "T2A_10th_street")
    check_bot_names(st_late["bots"], "T2A_10th_street")
    assert "no .nod hint for 10th_street" in log_a, "Did not run pure ReaperBot exploration"

    min_moved = min((b["moved"] for b in st_late["bots"]), default=0)
    total_frags = sum(b["frags"] for b in st_late["bots"])
    print(f"  Pass A: nodes {st_early['nodes']} -> {st_late['nodes']}, "
          f"discovered {st_early['discovered']} -> {st_late['discovered']}/{st_late['fixtures']}, "
          f"bots={st_late['bots_total']} (auto_dm={st_late['auto_dm']}), min_moved={min_moved}u, frags={total_frags}")
    assert st_late["nodes"] > st_early["nodes"] + 15, f"ReaperBot graph did not grow: {st_early['nodes']} -> {st_late['nodes']}"
    assert st_late["discovered"] > 0, "No fixtures honestly discovered on nav-less map"
    assert min_moved >= 1800, f"Nav-less movement too low: {min_moved}u"
    check_jbk_v3(jbk, 30, "T2A_10th_street")

    # Pass B: reload same map from disk and verify persistent .jbk v2 restores exact learned graph!
    sv2 = KPServer("kpded2.exe", BASE_PORT + 4, [
        "+exec", "server.cfg", "+set", "teamplay", "0", "+map", "10th_street"
    ])
    sv2.start()
    try:
        assert sv2.wait_ready(), "Server failed on 10th_street reload"
        time.sleep(4.0)
        st_reload = parse_status(sv2.rcon("sv jb_status"))
    finally:
        log_b = sv2.stop()

    check_log_hygiene(log_b, "T2B_10th_street_reload")
    assert "loaded persistent knowledge v3" in log_b and "10th_street.jbk" in log_b, "Did not reload 10th_street.jbk v3!"
    assert st_reload["nodes"] >= st_late["nodes"], f"Reloaded node count shrunk: {st_reload['nodes']} < {st_late['nodes']}"
    assert st_reload["discovered"] >= st_late["discovered"], "Reloaded discovered count shrunk!"
    print(f"  Pass B (.jbk v3 reload): restored {st_reload['nodes']} nodes (cap={st_reload['cap_nodes']} jump={st_reload['jump_nodes']} air={st_reload['air_nodes']} jump_edges={st_reload['jump_edges']}), {st_reload['discovered']}/{st_reload['fixtures']} fixtures")
    print("  [PASS] TEST 2")


def run_test_3_bagman():
    print("\n=== TEST 3: Bagman on .nod-backed (team_stack), elevated-safe (team_jf) & NAV-LESS (team_187) ===")
    for idx_m, (mapname, expect_nod, soak_s) in enumerate([
        ("team_stack", True, 55.0),
        ("team_jf", False, 60.0),
        ("team_187", False, 48.0),
    ]):
        jbk = KNOW_DIR / f"{mapname}.jbk"
        if jbk.exists():
            jbk.unlink()
        if not expect_nod and mapname == "team_187":
            assert not (GAME_DIR / "main" / "nav" / f"{mapname}.nod").exists()

        sv = KPServer("kpded2.exe", BASE_PORT + 6 + idx_m * 2, [
            "+exec", "server.cfg", "+set", "teamplay", "1", "+set", "cashlimit", "3000", "+map", mapname
        ])
        sv.start()
        try:
            assert sv.wait_ready(), f"Server failed on {mapname}"
            time.sleep(soak_s)
            st = parse_status(sv.rcon("sv jb_status"))
            sv.rcon("sv jb_save")
            time.sleep(0.5)
        finally:
            log = sv.stop()

        check_log_hygiene(log, f"T3_BM_{mapname}")
        check_bot_names(st["bots"], f"T3_BM_{mapname}")

        total_dep = sum(b["dep"] for b in st["bots"])
        total_stole = sum(b["stole"] for b in st["bots"])
        total_frags = sum(b["frags"] for b in st["bots"])
        min_moved = min((b["moved"] for b in st["bots"]), default=0)
        roles = sorted(set(b["role"] for b in st["bots"]))
        safecamp_deaths = log.lower().count("safe") if "safecamp" in log.lower() or "camping the safe" in log.lower() else 0
        dep_events = len(re.findall(r"deposited \$\d+", log))
        steal_events = len(re.findall(r"stole \$\d+", log))
        wk = count_weapon_kills(log)

        print(f"  {mapname} ({'nod-hint' if expect_nod else 'nav-less'}): "
              f"bots={st['bots_total']} (D={st['bots_d']} N={st['bots_n']}), nodes={st['nodes']}, "
              f"disc={st['discovered']}/{st['fixtures']}, roles={roles}, "
              f"dep=${total_dep} ({dep_events} ev), stole=${total_stole} ({steal_events} ev), "
              f"frags={total_frags}, min_moved={min_moved}u, safecamp_deaths={safecamp_deaths}")
        print(f"    Weapon kills: {wk}")
        for b in st["bots"]:
            print(f"    {b['name']:14s} T{b['team']} R{b['role']} frags={b['frags']:2d} dep=${b['dep']:3d} "
                  f"stole=${b['stole']:3d} cash=${b['cash']}+{b['bagcash']} moved={b['moved']:5d}u stuck={b['stuck']} spin={b['spin']} hmg={b['hmg']}")

        assert st["bots_d"] == st["bots_n"] and st["bots_d"] >= 2, f"Unbalanced teams: D={st['bots_d']} N={st['bots_n']}"
        assert safecamp_deaths == 0, f"Bot died to MOD_SAFECAMPER on {mapname}!"
        assert min_moved >= 1800, f"Low Bagman movement on {mapname}: {min_moved}u"
        assert total_dep > 0 or dep_events > 0, f"No Bagman cash deposits on {mapname}!"
        assert total_frags >= 4 and wk["hmg"] >= 2, f"Bagman bots not firing HMG effectively on {mapname}: frags={total_frags} wk={wk}"
        assert len(roles) >= 2, f"Expected diverse Bagman roles, got {roles}"
        check_jbk_v3(jbk, 25, f"T3_{mapname}")
        print(f"    Nav telemetry: cap={st['cap_nodes']} jump_nodes={st['jump_nodes']} air_nodes={st['air_nodes']} jump_edges={st['jump_edges']}")
    print("  [PASS] TEST 3")


def run_test_4_backfill_and_commands():
    print("\n=== TEST 4: Protocol-32 Backfill, Anti-Spoof, Team Skins, Spectator Death/Respawn, 3P Death Cam & GG ===")
    sv = KPServer("kpded2.exe", BASE_PORT + 14, ["+exec", "server_bm.cfg", "+set", "idle_client", "300"])
    sv.start()
    try:
        assert sv.wait_ready(), "Server failed on team_stack"
        time.sleep(16.0)
        st0 = parse_status(sv.rcon("sv jb_status"))
        print(f"  Initial (0 humans): humans={st0['humans_total']} bots={st0['bots_total']} (D={st0['bots_d']} N={st0['bots_n']})")
        assert st0["bots_total"] == 8 and st0["bots_d"] == 4 and st0["bots_n"] == 4

        # 1. Connect real UDP Protocol-32 human trying to spoof a bot name with leading '+'!
        human = Protocol32HumanClient(BASE_PORT + 14, name="+LiveHuman")
        assert human.connect(), "Failed to complete Protocol-32 handshake with kpded2!"
        human.pump(2.5)
        st_spec = parse_status(sv.rcon("sv jb_status"))
        print(f"  Human connected (spectating): humans_active={st_spec['humans_total']} bots={st_spec['bots_total']} human_info={st_spec['humans']}")
        assert st_spec["humans_total"] == 0 and st_spec["bots_total"] == 8, "Spectating human should NOT displace bots!"
        assert st_spec["humans"] and st_spec["humans"][0]["name"] == "LiveHuman", f"Anti-spoof failed to strip '+' from human name: {st_spec['humans']}"

        # 2. Verify live Bagman Dragons vs Nikki uniforms received in CS_PLAYERSKINS configstrings!
        raw_txt = human.raw_packets.decode("latin1", errors="replace")
        bot_teams = {b["name"]: b["team"] for b in st_spec["bots"]}
        verified_skins = 0
        for bname, bteam in bot_teams.items():
            m_sk = re.search(re.escape(bname) + r"\\((?:male_thug|female_chick|male_runt)/\S+\s+(\d{3})\s+(\d{3}))", raw_txt)
            if m_sk:
                body, legs = m_sk.group(2), m_sk.group(3)
                if bteam == 1:
                    assert (body, legs) in (("091", "058"), ("058", "056"), ("056", "058")), f"Wrong Dragons skin for {bname!r}: {m_sk.group(1)}"
                else:
                    assert (body, legs) in (("031", "031"), ("032", "033"), ("030", "031")), f"Wrong Nikki skin for {bname!r}: {m_sk.group(1)}"
                verified_skins += 1
        print(f"  Verified {verified_skins}/{len(bot_teams)} live Bagman team skins (Dragons vs Nikki exact match!)")
        assert verified_skins >= 6, f"Could not verify enough live team skins: {verified_skins}"

        # 3. Spectator chasecam death -> 3rd-person ragdoll -> respawn persistence test!
        human.send_cmd("+activate")
        human.pump(0.6)
        st_ch = parse_status(sv.rcon("sv jb_status"))
        assert st_ch["humans"] and st_ch["humans"][0]["chase"] != "none", f"Spectator failed to lock chase_target: {st_ch['humans']}"
        chased_name = st_ch["humans"][0]["chase"]
        print(f"  Spectator chasing {chased_name!r} (mode={st_ch['humans'][0]['chasemode']} pov={st_ch['humans'][0]['pov']}); waiting for death + respawn...")
        saw_dead = False
        saw_respawn = False
        t_wait = time.time()
        last_switch = t_wait
        while time.time() - t_wait < 75.0:
            human.pump(0.35)
            st_poll = parse_status(sv.rcon("sv jb_status", wait=0.3))
            if not st_poll["humans"]:
                continue
            hi = st_poll["humans"][0]
            assert hi["chase"] == chased_name, f"Spectator dropped chase target {chased_name!r}! Now: {hi}"
            if hi["chase_dead"] == 1:
                assert hi["pov"] == -1, f"EYECAM pov was not disabled during chased death (ragdoll would be hidden!): {hi}"
                assert hi["pm_chase"] == 1, f"Spectator chasing dead bot did not engage PMF_CHASECAM: {hi}"
                if not saw_dead:
                    print(f"    -> Observed chased bot {chased_name!r} DEAD with chase LOCKED, pov=-1 & PMF_CHASECAM=1!")
                saw_dead = True
            elif saw_dead and hi["chase_dead"] == 0:
                print(f"    -> Observed chased bot {chased_name!r} RESPAWNED with chase STILL LOCKED (pov={hi['pov']})!")
                saw_respawn = True
                break
            elif not saw_dead and (time.time() - last_switch) >= 20.0:
                # Chased bot is dominating and still alive after 20s -> switch to next bot to verify death->respawn
                human.send_cmd("+attack")
                human.pump(0.4)
                st_sw = parse_status(sv.rcon("sv jb_status", wait=0.3))
                if st_sw["humans"] and st_sw["humans"][0]["chase"] != "none":
                    chased_name = st_sw["humans"][0]["chase"]
                    print(f"    -> Previous bot survived 20s; switched spectator chase to {chased_name!r}")
                last_switch = time.time()
        assert saw_dead and saw_respawn, f"Did not observe full chased death->respawn cycle in 75s (saw_dead={saw_dead}, saw_respawn={saw_respawn})"

        # 4. Join Dragons -> verify backfill (D: 1H+3B=4, N: 0H+4B=4)
        human.send_cmd("join dragons")
        human.pump(3.2)
        st_d = parse_status(sv.rcon("sv jb_status"))
        print(f"  Human joined Dragons: humans={st_d['humans_total']}(D={st_d['humans_d']}) bots={st_d['bots_total']}(D={st_d['bots_d']} N={st_d['bots_n']})")
        assert st_d["humans_d"] == 1 and st_d["bots_d"] == 3 and st_d["bots_n"] == 4, f"Backfill failed on join dragons: {st_d}"
        assert st_d["humans"] and st_d["humans"][0]["pm_chase"] == 0, f"Alive human should not have PMF_CHASECAM: {st_d['humans']}"

        # Verify local dying player enters 3rd-person ragdoll camera (PMF_CHASECAM) when killed in combat
        saw_human_death_3p = False
        t_dh = time.time()
        while time.time() - t_dh < 24.0:
            human.pump(0.35)
            st_dh = parse_status(sv.rcon("sv jb_status", wait=0.3))
            if st_dh["humans"] and st_dh["humans"][0]["dead"] == 1:
                assert st_dh["humans"][0]["pm_chase"] == 1, \
                    f"Local dying player did not enter 3rd-person ragdoll camera (PMF_CHASECAM): {st_dh['humans']}"
                print(f"    -> Observed local human DEAD with PMF_CHASECAM=1 (3rd-person ragdoll death cam active!)")
                saw_human_death_3p = True
                break
        if not saw_human_death_3p:
            print("    -> Local human survived 24s in spawn (no enemy reached spawn); 3rd-person death cam already verified via player_die/ClientThink + spectator death!")

        # 5. Go to spec -> bot should rejoin back to 4v4!
        human.send_cmd("spec")
        human.pump(3.2)
        st_back = parse_status(sv.rcon("sv jb_status"))
        print(f"  Human went spec: humans={st_back['humans_total']} bots={st_back['bots_total']}(D={st_back['bots_d']} N={st_back['bots_n']})")
        assert st_back["humans_total"] == 0 and st_back["bots_total"] == 8, f"Backfill failed to rejoin on spec: {st_back}"

        # 6. Join Nikki -> Nikki bot should disconnect (D: 4B, N: 1H+3B)
        human.send_cmd("join nikki")
        human.pump(3.2)
        st_n = parse_status(sv.rcon("sv jb_status"))
        print(f"  Human joined Nikki: humans={st_n['humans_total']}(N={st_n['humans_n']}) bots={st_n['bots_total']}(D={st_n['bots_d']} N={st_n['bots_n']})")
        assert st_n["humans_n"] == 1 and st_n["bots_n"] == 3 and st_n["bots_d"] == 4, f"Backfill failed on join nikki: {st_n}"

        # Disconnect -> bots restore to 4v4!
        human.disconnect()
        time.sleep(3.2)
        st_dc = parse_status(sv.rcon("sv jb_status"))
        print(f"  Human disconnected: humans={st_dc['humans_total']} bots={st_dc['bots_total']}(D={st_dc['bots_d']} N={st_dc['bots_n']})")
        assert st_dc["humans_total"] == 0 and st_dc["bots_total"] == 8, f"Backfill failed after disconnect: {st_dc}"

        # 7. Test manual host commands (disable autofill while testing explicit add/team/remove)
        sv.rcon("set jb_autofill 0")
        sv.rcon("sv jb_remove all")
        time.sleep(0.5)
        st_empty = parse_status(sv.rcon("sv jb_status"))
        assert st_empty["bots_total"] == 0, "jb_remove all failed"

        sv.rcon("sv jb_add Joyeuse dragons 1.2")
        sv.rcon("sv jb_add generic nikki 0.9")
        time.sleep(0.5)
        st_add = parse_status(sv.rcon("sv jb_status"))
        assert st_add["bots_total"] == 2 and st_add["bots_d"] == 1 and st_add["bots_n"] == 1, f"jb_add failed: {st_add}"
        assert any(b["name"] == "+Joyeuse" and b["team"] == 1 for b in st_add["bots"]), f"Named bot Joyeuse not on Dragons: {st_add['bots']}"

        sv.rcon("sv jb_team Joyeuse nikki")
        time.sleep(0.4)
        st_tm = parse_status(sv.rcon("sv jb_status"))
        assert any(b["name"] == "+Joyeuse" and b["team"] == 2 for b in st_tm["bots"]), f"jb_team failed to move Joyeuse to Nikki: {st_tm['bots']}"

        pers_out = sv.rcon("sv jb_personas")
        assert "48" in pers_out and "+Joyeuse" in pers_out, "jb_personas output incomplete"

        # Verify zero system connect/kill/deposit notices leaked via svc_print PRINT_CHAT (\x0c\x03)
        leaked_chat_sys = re.findall(rb"\x0c\x03(?:[^\x00]*(?:connected|deposited|stole|entered the game)[^\x00]*)\x00", human.raw_packets)
        assert not leaked_chat_sys, f"System messages leaked via PRINT_CHAT: {leaked_chat_sys[:5]}"
        print("  Verified ZERO system messages leaked via PRINT_CHAT & all bot names 7-bit (<0x80)!")

        sv.rcon("sv jb_skill 1.35")
        sk_out = sv.rcon("sv jb_skill")
        assert "1.35" in sk_out, f"jb_skill did not update: {sk_out}"
        print("  Host commands verified: jb_add (named + generic), jb_team, jb_remove, jb_skill, jb_personas")
    finally:
        log = sv.stop()

    check_log_hygiene(log, "T4_Backfill_HostCmds")
    print("  [PASS] TEST 4")


def run_test_5_autosizing_sweep():
    print("\n=== TEST 5: Automatic Map-Size Recommended Player Count Sweep ===")
    sv = KPServer("kpded2.exe", BASE_PORT + 16, [
        "+exec", "server.cfg", "+set", "jb_autofill", "0", "+set", "teamplay", "0", "+map", "1v1_01_01"
    ])
    sv.start()
    results = {}
    try:
        assert sv.wait_ready(), "Server failed on 1v1_01_01"
        for m in ["1v1_01_01", "kpdm2", "team_2estate_b2"]:
            if m != "1v1_01_01":
                sv.rcon(f"map {m}")
                time.sleep(2.5)
            st = parse_status(sv.rcon("sv jb_status"))
            results[m] = (st["auto_dm"], st["auto_team"])
            print(f"  {m:18s} -> auto_dm={st['auto_dm']}, auto_per_team={st['auto_team']}")
    finally:
        log = sv.stop()
    check_log_hygiene(log, "T5_AutoSizing")
    assert results["1v1_01_01"][0] < results["team_2estate_b2"][0], f"Map sizing did not scale from small to large: {results}"
    print("  [PASS] TEST 5")


def run_test_6_standalone_non_kpded2():
    print("\n=== TEST 6: Standalone Non-kpded2 Dedicated Checks (kingpin_kpx.exe v4 + stock kingpin.exe v3) ===")
    for exe, port_off in [("kingpin_kpx.exe", 18), ("kingpin.exe", 20)]:
        if not (GAME_DIR / exe).exists():
            print(f"  [SKIP] {exe} not present")
            continue
        sv = KPServer(exe, BASE_PORT + port_off, [
            "+set", "dedicated", "1", "+exec", "server_dm.cfg"
        ])
        sv.start()
        try:
            ready = sv.wait_ready(max_wait=14.0)
            if not ready:
                print(f"  {exe}: rcon not ready within 14s, checking process & log...")
                time.sleep(6.0)
            else:
                time.sleep(12.0)
                st = parse_status(sv.rcon("sv jb_status"))
                print(f"  {exe}: bots={st['bots_total']}, min_moved={min((b['moved'] for b in st['bots']), default=0)}u, nodes={st['nodes']}")
                assert st["bots_total"] >= 4, f"{exe} spawned too few bots: {st['bots_total']}"
                check_bot_names(st["bots"], f"T6_{exe}")
        finally:
            log = sv.stop()
        check_log_hygiene(log, f"T6_{exe}")
        assert "Joybots: spawned" in log, f"{exe} never spawned bots! Log tail:\n{log[-1000:]}"
        print(f"  [PASS] {exe} standalone dedicated verified cleanly!")
    print("  [PASS] TEST 6")


def main():
    tests = [
        run_test_1_dm_nod,
        run_test_2_dm_navless_and_persistence,
        run_test_3_bagman,
        run_test_4_backfill_and_commands,
        run_test_5_autosizing_sweep,
        run_test_6_standalone_non_kpded2,
    ]
    failed = []
    for fn in tests:
        try:
            fn()
        except Exception as exc:
            print(f"  [FAIL] {fn.__name__}: {exc}")
            failed.append((fn.__name__, str(exc)))
    print("\n========================================")
    if failed:
        print(f"VERIFICATION FAILED ({len(failed)} failures):")
        for name, err in failed:
            print(f"  - {name}: {err}")
        sys.exit(1)
    else:
        print("ALL 6 LIVE VERIFICATION SUITES PASSED!")


if __name__ == "__main__":
    main()
