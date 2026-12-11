# Joybots — Self-Learning, Demo-Personalized Kingpin Multiplayer Bots

Joybots is a standalone **Kingpin: Life of Crime** multiplayer mod (built on dual-ABI KPX MonkeyMod 2.0) featuring **ReaperBot-inspired self-learning bots** that require **zero navmeshes**, remember maps persistently across matches, and play with **hyper-personalized behavioral profiles & real taunts** mined from community `.dm2` demos.

## Key Features

- **Zero-Navmesh ReaperBot Exploration & Persistent Learning:** Bots explore maps dynamically using multi-ray context feelers, decoupled look vs. move steering, smooth `dt`-independent rotation (zero spinning in place), and progressive stuck recovery. Both bots and real human players record verified movement trails into persistent `joybots/knowledge/<map>.jbk` files (auto-invalidated if map entities/layout change).
- **Optional `.nod` Soft Hints:** Existing `main/nav/*.nod` files are loaded strictly as read-only, wall/stair-validated soft guidelines and overridden/pruned automatically if traversal fails — never required for mappers.
- **Honest Item Discovery & Kingpin Utility AI:** No wallhack omniscience. Bots discover items by line of sight, track respawn timers, and prioritize **HMG**, **HMG cooling mod**, **Heavy Armor**, and **Health (when needed)** plus weapons and ammo.
- **Distinct Deathmatch vs. Bagman AI:**
  - *Deathmatch:* Item timing, map control, gunfire third-partying, frag hunting, and per-map favorite zones.
  - *Bagman:* Balanced team roles (Cash Runner, Safe Raider, Safe Defender/Interceptor, Map-Control Slayer), floor-projected ceiling cash drops, automatic crouching to scoop resting `$10` bills, persona-specific deposit thresholds, safe-raid alarm response, and `MOD_SAFECAMPER`-compliant safe perimeter defense.
- **48 Demo-Mined Community Personas + Generic Bots:** Mined from 1,727 real Kingpin matches (recency-weighted toward 2025–2026) with alias/clan-tag merging, separate DM/Bagman weapon & movement signatures, and context-triggered authentic chat/taunts. Review all merges and profiles in [docs/persona_report.md](docs/persona_report.md).
- **Unspoofable Hambloch-Safe Bot Naming:** Every bot name is prefixed with raw byte `0xAB` (`'+' | 0x80`, configurable via `jb_name_prefix`, verified 0 collisions across all demo names, fitting MonkeyMod's 13-character scoreboard limit) — rendering as a gold `+` in KPX console/chat, bright-white `+` in stock Kingpin, crisp `+` on the scoreboard, and stripped automatically from any human name so real players cannot spoof bots or pollute Hambloch stats.
- **Per-Map Configs, Auto-Sizing & Dynamic Backfill:** Set DM or per-team player counts in `joybots/maps/<map>.cfg` (or leave unconfigured for automatic map-size-based recommendations). Bots automatically disconnect when real humans enter active play and rejoin when humans leave or enter spectator.
- **Multi-Engine Dual-ABI Compatibility:** 32-bit x86 `gamex86.dll` exporting both `GetGameAPI` (v3) and `GetGameAPIEx` (v4). Runs on `kpded2.exe`, `kingpin_kpx.exe`, and stock `kingpin.exe`.

## Quick Start

Deploy or launch from `C:\Games\kingpin2\joybots`:

- **Dedicated Bagman (`kpded2.exe`):** `Run_Joybots_Bagman_kpded2.bat`
- **Dedicated Deathmatch (`kpded2.exe`):** `Run_Joybots_DM_kpded2.bat`
- **Local Listen Server (`kingpin_kpx.exe`):** `Run_Joybots_Listen_KPX.bat`
- **Local Listen Server (stock `kingpin.exe`):** `Run_Joybots_Listen_Stock.bat`

## Host Commands (`sv` / `rcon`)

| Command | Description |
| --- | --- |
| `sv jb_add <name\|generic> [dragons\|nikki] [skill_mult]` | Spawn a specific named persona or a generic community bot |
| `sv jb_remove <name\|generic\|one\|all>` | Disconnect matching bot(s) |
| `sv jb_team <botname> <dragons\|nikki>` | Move a bot to Dragons or Nikki's Boyz |
| `sv jb_skill <0.3..3.0>` | Adjust global bot difficulty multiplier |
| `sv jb_status` | Print live targets, human/bot counts, learned nodes/fixtures, and per-bot telemetry |
| `sv jb_personas` | List all loaded demo-mined personas |
| `sv jb_save` | Immediately persist learned map knowledge to `joybots/knowledge/<map>.jbk` |

## Cvars

- `jb_enable` (`1`) — Enable/disable Joybots.
- `jb_skill` (`1.0`) — Global skill multiplier (`0.3`–`3.0`).
- `jb_autofill` (`1`) — Enable dynamic human join/spec/leave backfill.
- `jb_min_players` (`0`) / `jb_max_players` (`0`) — Optional global population clamps (`0` = use map config / auto-sizing).
- `jb_name_prefix` (`"0xAB"`) — Unspoofable Hambloch-safe prefix byte (`0xAB` = gold `+` in KPX console/chat, `+` on scoreboard) before every bot name; human attempts to use this prefix are stripped automatically.
- `jb_chat` (`1`) — Toggle authentic persona taunts/chat.
- `jb_save_knowledge` (`1`) — Persist learned map graphs to `knowledge/<map>.jbk`.
- `jb_use_nod_hints` (`1`) — Allow read-only `main/nav/*.nod` soft hints when no `.jbk` exists.
- `jb_pregame_time` (`5`) — Pregame warmup seconds (`0` keeps stock MonkeyMod 35s).

## Building & Re-Mining

- **Build & deploy:** `deploy.cmd` (builds 32-bit `build-kpx\gamex86.dll` via `build-kpx.cmd` and deploys to `C:\Games\kingpin2\joybots`).
- **Re-mine demos:** `python tools\demo_miner\mine_demos.py` (uses compiled C Protocol-32 extractor `tools\demo_miner\dm2_extract.c`).
- **Live automated verification:** `python tools\verify_live.py` (tests `kpded2.exe`, `kingpin_kpx.exe`, and stock `kingpin.exe` end-to-end).
