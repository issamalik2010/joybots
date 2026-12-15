# JoyBots Improvement Plan: Phase 1 (DM/Bagman Playstyle & Team Awareness) & Phase 2 (Crash Squad)

> **Status:** **Phase 1A Complete (Pending Checkpoint Review)** — Phase 1B (C Bot AI), Phase 1C (Movement Tech & Trick-Jumps), and Phase 2 (Crash Squad) held pending review. **DO NOT commit, push to GitHub, or deploy to VPS until approved.**
> **Repo:** `C:\Repos\kingpin-joybots` (`https://github.com/the-boiler-room/joybots`, `origin/main` = `01562f8`)
> **Local Playable Deploy:** `C:\Games\kingpin2\joybots`
> **Live VPS (hold until review):** `163.245.220.116` (`joybots_dm:31526`, `joybots_bm:31528`, managed by `KingpinWatchdog`)
> **Crash 0.6 Source Archive (uploaded for Phase 2):** `C:\Users\eayoc\.gemini\antigravity\brain\5c3865aa-1984-42a0-b2e1-6c021890e89d\.user_uploaded\media_1797279152123_c4a4d674.zip` (`crash06-source.zip`)

---

## 0. Current Baseline & Hard Invariants

### Already Completed Locally (Uncommitted, Held for Review)
- `tools/demo_miner/mine_demos.py` updated and synced locally to `C:\Games\kingpin2\joybots\personas\`:
  - **Spectator/AFK playtime separation:** Active playtime computed from gameplay event segments (`IDLE_GAP_SEC = 90s`, `EDGE_PAD_SEC = 25s`, `MIN_ACTIVE_SEC = 45s`, `MIN_FLASHES_NO_EVENTS = 15`); 0-event spectator matches contribute `0` to active matches/minutes; `chat_rate` normalized by `max(active, connected)` minutes.
  - **Strength-of-Schedule (SoS) opponent adjustment:** 15-iteration deterministic event-weighted Bradley-Terry pass (`SOS_PRIOR = 12.0`, `R` clamped `0.55..1.55`, active-pool event-weighted mean normalized to `1.00`), empirical DM/BM KPM & multikill normalization (`1.44x` / `1.47x`), victim-strength-scaled `adj_kpm`, and Empirical Bayes shrinkage toward `1.05` for low volume/opponent diversity.
  - **Alias merge:** `socratez` + `scrtz1` merged into `scrtz` (`KNOWN_NICKNAMES` updated).
  - **Pre-SoS comparison snapshot:** `C:\Users\eayoc\.gemini\antigravity\brain\5c3865aa-1984-42a0-b2e1-6c021890e89d\scratch\before_personas.json`.

### Hard Engineering Invariants
1. **KPX ABI Safety:** Never change `struct gclient_s` field layout (`kpx_pmove` offset for KPX v4 `GetGameAPIEx`); keep any new `edict_t` fields strictly at the end of `edict_s`.
2. **Dual Export & Legacy Compatibility:** Both MonkeyMod JoyBots and Crash JoyBots must export `GetGameAPI` (v3) and `GetGameAPIEx` (v4), running cleanly on `kpded2.exe`, `kingpin_kpx.exe`, and stock `kingpin.exe` while staying 100% compatible with legacy clients.
3. **No Bot Self-Mining (with Clean Mixed Human+Bot Support):** Include `C:\Games\kingpin2\demos` (24 fresh Dec 2026 matches with 7–15 real humans!) alongside `main\demos`, but strictly filter out bot players inside mixed matches:
   - Identify JoyBot handles by leading `+` or high-bit `0xAB` (`«`) **before** `normalize_handle()` runs, so `+TainT` can never strip its prefix and merge into real human `TainT`.
   - Never create personas from bot players, and exclude bot-involved kills/deaths (`attacker` or `victim` is a bot) from human K/D, KPM, and SoS skill ratings—while preserving all human-vs-human combat, human movement/crouch-taps, human Bagman deposits/steals, and human chat.
   - Only exclude pure bot-test folders (`joybots\demos`, `compbots\demos`, `compbots_39joytest\demos`, etc.) and any match segment with fewer than 2 real humans.
4. **No Hardcoded Player Names in C:** All personality differences (e.g., MrDamage's cash-chute discipline, SaintRat's camping + stealth raiding, Joyeuse's firefight crouch-tapping, Rossi's HMG lane slaying) must emerge purely from demo-mined `.jbp` parameters.
5. **Hold Push & VPS Deploy:** Do not push to GitHub or deploy to the VPS until after Phase verification tables and metrics are reviewed and approved.

---

## 1. Confirmed Decisions & Open Refinements

1. **Phase 1 DM/Bagman demo scope (CONFIRMED):** `C:\Games\kingpin2\main\demos` + `C:\Games\kingpin2\demos` (261 + 5 fresh Dec 2026 mixed human+bot files, strictly filtering out bot players and bot-involved frags; seasonal `xmas`/`halloween`/`easter`/`ebm1` folders deferred for now).
2. **Phase 2 Crash Squad repo layout (CONFIRMED):** Single unified JoyBots repository (`C:\Repos\kingpin-joybots`) sharing `bot/` directly—knows how to play DM, Bagman, and Crash Squad cleanly from one repo (producing MonkeyMod DM/Bagman DLL + Crash Squad 0.6 DLL).
3. **Skill rating calibration (RESEARCH-FIRST — NO ARBITRARY MULTIPLIER TWEAKS):** Instead of tweaking arbitrary hard multipliers like `0.10 -> 0.07` on `adj_kpm`, run an empirical calibration pass over the demo dataset in Phase 1 to separate **pure pairwise duel quality** (Bradley-Terry SoS win strength `R[p]`—who beats whom in direct fights, independent of role/tempo!) from **engagement pace/aggression** (`KPM`, which belongs in `aggression` and `bm_slay_drive` rather than penalizing patient anchors or rewarding soft-lobby pace), plus compare candidate formulations against known community ground truth before locking the `skill` formula.
4. **KPX Directives Handoff (READY FOR `kp KPX`):** Consolidated all 6 KPX directives (bidirectional pull-open doors, bot-free server browser counts, `crash` as primary Base Mod in Launcher, multi-map demo controls, auto-record/`serverrecord`, and general server-setting voting) into `docs/kpx_handoff.md` for pasting into your active `kp KPX` session (`conversation://5f218962-4524-4163-8fed-55ab9182f98a`).
5. **Go/no-go:** Continuing spec refinement—hold execution until explicitly approved.

---

## 2. Phase 1 — DM & Bagman Playstyle, Demo-Extractor Fixes & Team Awareness

### 2.1 Demo Extractor Fixes & Fresh Re-Extraction (`tools/demo_miner/dm2_extract.c`)
1. **Fix Kingpin crouch animation frame bug:**
   - `dm2_extract.c:808` currently checks `frame >= 135 && frame <= 172` (Quake 2 crouch frames, which in Kingpin `m_player.h` are standing Tommygun/Pistol run-strafe frames!).
   - Replace with Kingpin's actual crouch frames from `m_player.h`: **`307..373`** (`FRAME_tg_crch_rdy_01` through `FRAME_p_crch_walk_06`, excluding crouch deaths `374..385`).
2. **Separate firefight crouch-tapping from sustained crouch-holding:**
   - Track **overall crouch frames** (`307..373` for PVS; `PMF_DUCKED` for POV) -> measures sustained crouch-holding/camping.
   - Track **in-firefight crouch-shooting & crouch-taps**:
     - PVS: crouch-shoot frames (`334..339` `FRAME_crouch_shoot_01..06`, `363..367` `FRAME_p_crch_sht_01..05`) plus rising-edge crouch transitions (`!was_duck && is_duck`) within `±0.5s` of a muzzle flash.
     - POV: `PMF_DUCKED` frames and rising-edge duck-tap events occurring within `±0.5s` of firing.
   - Normalize combat crouch-taps against **active shooting/combat frames** (not whole-match running frames, where brief 0.2s mid-duel duck-taps get diluted to 2–3%).
3. **3D Map Zones, Verticality & Voice-Taunt Extraction (`dm2_extract.c`):**
   - Upgrade per-player spatial zone cells from 2D `(x, y)` to **3D `(x, y, z)`** (`256×256×128` buckets) and track each player's relative elevation distribution vs. the match's player-median `z` (for `high_ground_bias`).
   - Cache `CS_SOUNDS` in `dm2_extract.c` and count player voice-taunt / curse sounds (`SVC_SOUND` attached to player entity matching Kingpin player curse/taunt wavs) -> `voice_taunts` per player.
4. **Fresh re-extraction:** Bump cache schema version and re-run `dm2_extract.exe` across all eligible demos (~25s across 12 CPU threads) so all new crouch, 3D-zone, elevation, and voice-taunt fields are extracted in a single clean pass.

### 2.2 Demo Miner Recalibration & Continuous Bagman Affinities (`tools/demo_miner/mine_demos.py`)
1. **Sharper recency weighting:**
   - Current `180`-day half-life (`0.08` floor) lets the 1,352 older matches (>6m) outweigh the 248 recent matches (0–6m) by `~1.34x`.
   - Tighten to **`75–90`-day half-life** with **`0.025` floor** across playstyle, crouch/movement habits, weapon preferences, skill, and SoS rankings so the last 6 months carry ~65%+ of total weight (and last 90 days weigh heaviest) while earlier regulars retain valid profiles.
2. **Fix POV-only `low_fight_ratio` bias:**
   - Remove the uncentered `0.35 * low_fight_ratio` blend from `aggression` (which only affected `+Joyeuse` because 100% of POV demos are Joyeuse's, pulling aggression from `0.67` down to `0.54`).
   - Keep `aggression` apples-to-apples from active engagement pace across all players; optionally let POV `low_fight_ratio` gently inform `retreat_hp` only.
3. **Nuanced, Research-Backed Skill Rating, Mode Split & Per-Weapon Mastery (No Arbitrary Multipliers):**
   - Keep `skill` focused on **combat lethality** (aim/reaction/duel mechanics) so high-ping/cash-first players (like `MrDamage`) feel authentic in 1v1 duels while winning games through high `bm_cash_drive`.
   - Before locking the `skill` formula, run an empirical comparison across the archive testing **decoupled pairwise duel strength** (Bradley-Terry SoS `R[p]`—measuring how often a player wins head-to-head fights weighted by opponent quality, independent of how many fights/min their role chooses to take) vs. multi-kill conversion / survival efficiency vs. current `KPM`-blended `skill`—moving raw engagement tempo (`KPM`) cleanly into `aggression` & `bm_slay_drive` where it belongs, and presenting the exact empirical comparison table for review.
   - **Separate `dm_skill` vs. `bm_skill`** (Empirical-Bayes shrunk toward overall `skill` when a player has low volume in one mode) plus **subtle per-weapon mastery** (e.g., stronger projectile lead for dedicated Bazooka/Grenade specialists vs. tighter hitscan tracking for HMG specialists, derived from actual demo weapon performance).
4. **3-Way Bagman Deposit Split (fixes defender `$200` bag-return skew):**
   - Currently `deposit_total` mixes loose pickups, safe heists, and `$200+` dropped-bag returns (40–56% of defenders' deposit totals: `TuRNiP` 56.0%, `Rossi` 51.4%, `SaintRat` 50.5%, `killa` 46.2%, `hudson` 45.5%).
   - Split cleanly into three counters:
     - **`pickup_deposit_total`** (`!is_post_steal && amt <= 150`, since `MAX_CASH_PLAYER = 150`) -> drives `bm_cash_drive`, `kills_per_$100_pickup` inside `bm_slay_drive`, and keeps `bm_deposit_threshold` / `bm_deposit_greedy` pure.
     - **`heist_deposit_total`** (`is_post_steal`, deposit within `<= 45s` of own safe steal) -> combined with `steals_per_10m` to drive `bm_raid_drive`.
     - **`recovery_deposits` + `raider_intercept_kills`** (`!is_post_steal && amt > 150`, plus killing an enemy whose `active_steal_t` was within `<= 25s`) -> provides a genuine, empirical defender signal for `bm_safe_defense` and `bm_anchor_bias`.
5. **Stealth Raiding (`bm_raid_stealth`, `0.0..1.0`):**
   - Mined from quiet-raid share (`0` kills within `[-15s, +20s]` of a safe steal) and low pre-steal kills/steal (`PreK/S`), regularized with Empirical Bayes for small steal counts.
   - Empirical separation verified across 1,638 Bagman matches: `MrDamage` 53.0%, `SaintRat` 45.8%, `Centurion112` 42.7% vs. `Joyeuse` 12.6%, `)TPA(TITAN` 7.8%, `Rossi` 6.3%.
6. **4 Normalized Continuous Bagman Affinities (`0.0..1.0`) in `.jbp` & `docs/persona_report.md`:**
   - `bm_cash_drive`: pure pickup `$/10m` + low `kills/$100_pickup` (`MrDamage`, `willyNelson`, `LOUIE68`, `TainT`, `willdeharp`, `ItzSlayR`).
   - `bm_raid_drive`: active `steals/10m` + heist `$/10m` (`Centurion112`, `elfor`, `[OG]KORE`, `)TPA(TITAN`, `Joyeuse`).
   - `bm_slay_drive`: `kills/$100_pickup` + HMG share + SoS `adj_kd` (`Rossi`, `scrtz`, `willdeharp`, `TuRNiP`, `hudson`).
   - `bm_anchor_bias`: per-match top-2 zone cell concentration (verified empirically for PVS neutrality), slower `move_pace`, true Kingpin crouch-hold rate, defender bag-recovery/intercept rate, and lower raid frequency (`SaintRat`, `killa`, `ItzSlayR`, `willdeharp`, `Rossi` vs. roamers `elfor`, `LOUIE68`, `Joyeuse`, `)TPA(TITAN`).
7. **Demo-Mined Target Focus, Bag-Carrier Hunting, Chasing & Revenge Tendencies:**
   - **Personal rivalry / target preference (`rival_target = <slug> <lift>`):** From `pair_kills_raw[(a, v)]` normalized against co-occurrence and overall kill/death shares (observed/expected lift ratio), identify pairs of players who disproportionately focus/hunt each other—applying a mild, non-suicidal target-selection tie-break bonus (`+15–25%`) when multiple enemies are visible.
   - **Bag-holder prioritization (`bm_carrier_focus`, `0.0..1.0`):** Using `active_steal_t` (`<= 35s` post-steal), measure each player's share of kills on active stolen-bag carriers relative to lobby baseline—scaling combat target-selection priority toward enemies carrying `bagcash > 0` (or heavy cash).
   - **Bag-thief & single-target chasing (`bm_thief_chase`, `chase_bias`, `0.0..1.0`):**
     - `bm_thief_chase`: ratio of kills on an escaping bag thief `6–30s` *after* the steal (cross-map pursuit) vs. instant `< 4s` at-safe kills—scaling how far/hard the bot pursues an escaping thief (`JB_GOAL_BM_INTERCEPT`).
     - `chase_bias`: measured from repeat-victim follow-up kills, high-speed off-zone pursuit kills, and POV post-LOS pursuit persistence—controlling how long `JB_GOAL_HUNT` stays committed chasing a fleeing single target around corners (`4–7s` for persistent chasers like `Joyeuse` vs. `~1.5s` for lane anchors like `SaintRat`).
   - **Revenge drive (`revenge_drive`, `0.0..1.0`):** Using `killed_by_in_match`, measure the fraction of a player's next 1–2 kills (within `45s` of respawning) that land specifically on the player who just killed them, normalized against random chance (`1 / enemy_team_size`)—scaling short-term post-respawn hunt/focus priority on `last_killer_ent`.
8. **Demo-Verified Item Affinity & Spotting Checks (Data-Gated, No Unverified Guesses):**
   - **BSP × Demo Item Habit Mining (`item_camp_bias` & `item_route_bias`):** Cross-reference each player's 3D demo positions/dwell against installed BSP item coordinates (`weapon_heavymachinegun`, HMG Cooling Mod, Heavy Armor) to empirically measure two distinct habits per player:
     - `item_camp_bias`: active lingering/camping on Heavy Armor & HMG Cooling Mod spawns (e.g., testing TITAN's armor/cooling camping -> drives early pre-rotation / spawn timing when confirmed).
     - `item_route_bias`: passively routing past Armor & Cooling Mod areas while roaming "just in case" they are up (e.g., Joyeuse's subconscious pathing bias).
     - Only wire these behaviors in C according to the real empirical signals measured from the archive.
   - **Empirical Stationary-Target Spotting Verification:** Measure in the demos whether stationary, crouched, non-firing targets have a real spotting/first-shot latency advantage over moving or firing targets; only enable a stationary-target spotting delay in `jb_combat.c` if confirmed by demo data, calibrated directly to the measured delta.
9. **New `.jbp` fields (with clean defaults in `generic_profile.jbp`):**
   - `dm_skill`, `bm_skill`, per-weapon mastery scalars (`m_hmg`, `m_rocket`, `m_grenade`, `m_shotgun`, `m_tommy`), `bm_cash_drive`, `bm_raid_drive`, `bm_slay_drive`, `bm_anchor_bias`, `bm_raid_stealth`, `bm_carrier_focus`, `bm_thief_chase`, `chase_bias`, `revenge_drive`, `rival_target = <slug> <weight>`, `crouch_tap_rate` (alongside fixed `crouch_rate`), `high_ground_bias` (relative vertical elevation preference across maps), `rearm_discipline` (fresh-spawn armor/HMG restacking tendency derived from survival-per-life, `adj_kd`, and HMG share), `item_camp_bias`, `item_route_bias` (demo+BSP verified), `voice_taunt_rate` (Kingpin curse/taunt bind usage per 10m), `nickname` (mined short community name), and **3D `map_zone = <map> <x> <y> <z> <weight>`** expanded from top 6 maps to **top 20–24 maps** per player. Keep spec-cleaned `bm_deposit_threshold`, `bm_deposit_greedy`, `bm_carrier_caution`, `bm_safe_defense`.

### 2.3 Continuous Utility Brain, Human-Teammate Awareness & Combat (`bot/jb_bot.h`, `jb_persona.c`, `jb_brain.c`, `jb_combat.c`, `jb_main.c`, `jb_population.c`)
1. **Replace fixed `bm_role` jobs with continuous utility:**
   - Remove `JB_BrainUpdateBagmanRole()` and all hard `JB_ROLE_SLAYER/RUNNER/RAIDER/DEFENDER` lockouts.
   - Parse the new `.jbp` fields in `jb_persona.c` (with clean fallback derivation from legacy `bm_role_*` keys if an older `.jbp` is loaded, plus a forward-compatible `movement_tech` field defaulting to `0.25f` for Phase 1C).
   - Score every Bagman goal continuously as:
     `(Live Team Need + Match Urgency) * (Personal Playstyle Affinity) * (Local Distance / Reachability / Teammate Deconfliction)`
     with subtle per-bot decision jitter (`±6–8%`) and existing `goal_lock_until` hysteresis.
   - Structure team-sitrep and goal-scoring helpers cleanly so Phase 2 Crash goals plug into the same architecture.
2. **Live Team & Human-Teammate Sitrep (`jb_team_sitrep_t`):**
   - Scan **all alive teammates (humans AND bots)** from live world state (`origin`, `velocity`, `currentcash`, `bagcash`, weapons):
     - `team_size`, `mates_with_hmg`,
     - `mates_at_cash` (bots targeting cash drop OR humans working near one without a bag),
     - `mates_raiding` (bots targeting enemy safe OR humans pushing near enemy safe),
     - `mates_guarding_safe` (bots anchoring/defending near home safe OR armed humans holding near home safe without a bag),
     - `friendly_carrier` (any alive teammate—especially a human—carrying `bagcash >= 80` heading home).
   - Small-team adaptation (`<= 3v3` or `0` coverage): rising team need naturally pulls even slayers/anchors into cash running and raiding.
   - Larger-team deconfliction (`4v4+`): when humans/teammates already cover cash and raids, slayers/anchors naturally settle into HMG control and lane overwatch.
   - Preserve existing map-specific deconfliction guards (`team_pv` `<= 2–3` bots on cash/vault choke; `team_embm_b10` max `1` bot/team on crusher overlook).
3. **Anti-Body-Block Escort (`JB_GOAL_BM_ESCORT`):**
   - Nearby armed bot briefly screens/clears **ahead or on a flank (`220–420u`)** around a friendly carrier running a `$80–$200` bag home.
   - Explicitly yield / step clear when `< 140u` from a human carrier so bots never clog doorways or stairs.
4. **Dynamic Match-State & Clock Urgency:**
   - Wire live `team_cash[my_team]`, `team_cash[enemy_team]`, `cashlimit->value`, `timelimit->value`, and `level.time`:
     - **Match-point / buzzer-beater banking:** If `team_cash[my_team] + total_cash >= cashlimit` (`cashlimit > 0`) or `time_remaining <= 45s` and banking flips/ties a close game -> spike `JB_GOAL_BM_DEPOSIT` to top priority for *every* personality.
     - **Broke-team cash push:** When both safes `< $100`, boost cash-drop priority across the team.
     - **Score-deficit & clutch-clock raid surge:** Scale `JB_GOAL_BM_RAID_SAFE` smoothly with enemy safe cash and score deficit (`enemy - my`). When **trailing with `<= 90s` left** OR **enemy safe `>= 72%` of `cashlimit`**, trigger a team-wide desperation raid surge across *all* personalities while suppressing passive anchoring and optional side-looting.
     - **Late-lead vault protection:** When leading comfortably late (`lead >= 150` with `<= 90s` left, or `team_cash[my_team] >= 75%` of `cashlimit`), boost safe overwatch and raider interception while dialing down reckless deep raids.
     - **Any-bot safe interception:** Remove `DEFENDER`-only gate on `JB_GOAL_BM_INTERCEPT`—any armed bot (not carrying a big bag) evaluates cutting off an escaping raider based on distance, `bm_safe_defense`, and game-deciding value of the stolen bag.
5. **Bounded, Safe-Camper-Safe Overwatch / Anchoring (`JB_GOAL_BM_ANCHOR`):**
   - Replaces "disable `JB_GOAL_MAP_ZONE` within 520u".
   - Activates when armed (especially HMG), `hp >= 55`, carrying below-threshold cash, NOT in clutch-deficit desperation, and either `team_size >= 3` or protecting a rich safe.
   - Picks a mined favorite `map_zone` vantage node or high-sightline choke/safe-approach node **strictly outside MonkeyMod's `MOD_SAFECAMPER` radius** (preserving `team_embm_b10` crusher overlook with max 1/team).
   - Holds for a bounded **`4–9s` window** (scaled by `bm_anchor_bias`; keeps first-person spectating engaging and zero camper penalties), with subtle peek/micro-strafe adjustments and smooth choke scanning (`JB_GAZE_ALERT`), pausing `stuck_accum` during intentional holds.
   - Breaks hold immediately on safe alarms, low HP, teammates dying/leaving objectives uncovered, nearby HMG/cash drops, or timer expiry.
   - In pure Deathmatch, Bagman urgency stays off while `bm_anchor_bias` gently tunes area-control vs. map-wide roaming.
6. **Combat, Perception & Human-Likeness Realism (`bot/jb_combat.c`, `bot/jb_brain.c`, `bot/jb_nav.c`, `bot/jb_main.c`):**
   - **Stealth-raid fire discipline (`bm_raid_stealth`):** While on `JB_GOAL_BM_RAID_SAFE`, high-stealth raiders who haven't been hit recently (`> 1.5s`) hold fire on mid/long-range enemies who haven't spotted them—opening fire only if damaged, confronted close (`< 340u`), or blocked right at the enemy safe.
   - **Firefight crouch-tapping (`crouch_tap_rate`) vs. crouch-holding (`crouch_rate`):** Trigger quick `0.18–0.35s` mid-duel duck-taps during direct hitscan firefights scaled by `crouch_tap_rate` (with natural cooldown to prevent erratic bobbing), separately from longer `0.55–1.0s` crouch-holds scaled by `crouch_rate`.
   - **Realistic human mouse tracking physics:** Replace stepped 0.32s random aim jumps with smooth **strafe-reversal tracking lag** (`0.14–0.24s` catch-up scaled by `skill` when an enemy flips strafe direction), subtle **flick overshoot & settle** on wide snaps, and a brief **`0.18–0.32s` target-switch pause** when one enemy dies before snapping cleanly to a second enemy.
   - **Corner-banking grenades, active grenade avoidance & weapon choreography:**
     - High-explosive personas (`Joyeuse`, `TITAN`, `Rossi`, `MrDamage`) bank grenades / splash rockets around doorframes when `enemy_lost_time < 1.2s` or a contested safe/cash chute has a fresh threat cue (instead of only shooting with direct LOS).
     - **Active enemy grenade evasion:** Detect visible/nearby live enemy grenades, molotovs, and concussion projectiles (`<= 260u`) and immediately inject an away-from-blast evasion vector or duck behind nearby solid cover.
     - **Proactive out-of-combat reloading & emergency dry-clip quick-swap:** Top off partial clips (`< 45%` full) when safe behind cover / out of active sightlines; when the active clip hits `0` mid-duel against a close threat (`< 420u`), skilled personas immediately quick-swap to a loaded backup weapon instead of standing through a 2-second reload (executed *before* reload starts on stock rules, or mid-reload when server `sv_reload_cancel 1` is enabled—never violating server weapon-switch rules!).
     - **Post-damage cover duck-and-repeek:** After taking `>= 45` burst damage in `< 0.5s`, duck behind a nearby wall/doorframe (`<= 96u`) briefly to reload or rotate rather than strafing exposed in the open until dead.
     - **Wounded/reloading push instinct:** When an aggressive persona hears a nearby reload click or has just chunked an enemy below `~40 HP`, boost push/finish bias rather than passively backing off.
     - **Smart loose-cash cleanup & full-pocket awareness:** Quickly sidestep to scoop dropped bills or a `$200` bag within `~300u` when pocket room exists, and never detour toward loose bills when `currentcash` is already capped at `$150`.
   - **Breakable glass/vents, interactive switches/force-fields & hazard hygiene (Must-Have):**
     - **Breakables (`func_explosive`):** Shoot or pipe low-HP breakable windows, vents, and grates blocking a nav route or shielding a visible enemy behind intact glass.
     - **Generalized door & switch/force-field activation:** Extend `Cmd_Activate_f` / button-target linking beyond safe doors so **any** blocking `func_door`, `func_door_rotating`, `func_wall` / `func_wall_use`, or laser/force-field (e.g., `dukeburger`'s kitchen force-field button!) is automatically traced via `targetname` to its `func_button` / trigger and cleanly activated/deactivated by bots—while ensuring bots step back slightly rather than standing dead-center blocking outward-opening Kingpin doors.
     - **Hazard avoidance:** Respect `CONTENTS_LAVA`, `CONTENTS_SLIME`, `trigger_hurt` / `trigger_hurt_fire` / `trigger_hurt_electric`, and swim up cleanly when `waterlevel == 3`.
   - **Anti-clumping & complementary crossfires:**
     - When a teammate is already moving ahead in the same corridor (`< 160u`) or holding the same doorway angle, apply mild lane-spacing / alternate-route bias and offset watch angles to form natural crossfires instead of stacking single-file into grenades.
   - **Honest rear stealth + volume-masked acoustic awareness (+ data-gated stationary spotting):**
     - Remove the magic `260u` rear auto-spot for quiet/crouched players behind a bot's FOV so stealth flanking and `+SaintRat` quiet raids genuinely work.
     - Apply stationary/crouched non-firing spotting delay **only if empirically confirmed** by the Phase 1 demo check, calibrated directly to the measured latency delta.
     - Model **source loudness vs. live ambient noise (combat + map environment) & attentional load**:
       - Loudness tiers: explosions/HMG/Bazooka (`1.0`) > Shotgun/Tommy (`0.85`) > jump-pad/door/item pickup (`0.55`) > running footsteps/jump-land (`0.35`) >> crouched/slow walk (`0.05`, effectively silent).
       - Track a live per-bot `local_noise_level` combining:
         1. **Combat noise:** decaying floor raised by nearby gunfire, explosions, and active combat focus.
         2. **Environmental map ambient noise:** continuous distance-attenuated noise sampled at the bot's position from active looping sound emitters in the map (`target_speaker` loops, `ent->s.sound != 0` machinery/engine rooms, `props_steam_machine`, moving `func_rotating`/`func_train`/`func_plat` motors—weighted by emitter `volume`/`attenuation`).
       - **In intense firefights or loud map areas** (e.g., `bom_zeppelin_b1`'s engine room, roaring generators, waterfalls): elevated combat or environmental noise masks quiet footsteps/pickups behind the bot (only loud gunshots/explosions/damage cut through).
       - **In quiet hallways, 1v1 duels, low alive-player counts, or Crash Squad rounds away from loud machinery:** low noise floor + elevated listening sensitivity (`~1.5x`) lets bots hear running footsteps, jump landings, doors, and pickups around corners/behind them and execute a smooth glance-turn (`JB_GAZE_ALERT`) to pre-aim the sound.
   - **Movement tempo, verticality & tactical habits:**
     - **Corridor travel hops:** Fast, high-jump personas chain clean travel hops down clear flat straightaways (`>= 260u` clearance); slow/grounded personas (`SaintRat`, `MrDamage`) keep a steady stride.
     - **3D `map_zone` & `high_ground_bias`:** Anchors and roamers use true 3D vertical spots on multi-story maps and prefer balconies/upper decks according to `high_ground_bias` even on unmined maps.
     - **Fresh-spawn `rearm_discipline` & demo-verified item timing/routing:** High-discipline stackers (`Rossi`, `willdeharp`, `hudson`, `killa`) take an extra few seconds off spawn to prioritize Heavy Armor + HMG/Cooling, while scrappy brawlers (`elfor`, `TITAN`, `Centurion112`, `LOUIE68`) push back into the fight faster with Shotgun/Tommy. Apply `item_camp_bias` (early pre-rotation to Armor/HMG Cooling) and `item_route_bias` (passively sweeping through Armor/Cooling corridors en route) per persona as confirmed by the BSP × demo check.
     - **Alternate raid/escape routing & anti-feed death memory:** Avoid repeatedly re-entering the same defended safe doorway or escaping straight back through pursuing defenders when an alternate route exists; remember `last_death_pos` for ~8–12s and penalize blindly re-entering that exact killzone unless urgently defending/raiding a safe.
     - **Self-healing long-term `.jbk` graph pruning (`bot/jb_nav.c`):** Track lightweight per-edge pass/fail counters in `.jbk` and automatically prune learned jump/drop/door edges that repeatedly fail (`fails >= 4 && fails > 2 * passes`) so long-running VPS maps continuously get cleaner over weeks of live play.
   - **Target selection, chasing, revenge & voice taunts:**
     - **Personal rivalries (`rival_target`), bag-holder focus (`bm_carrier_focus`), chasing (`chase_bias` / `bm_thief_chase`) & revenge (`revenge_drive`):** Wire all four demo-mined tendencies directly into `JB_CombatSelectTarget` and `JB_GOAL_HUNT` / `JB_GOAL_BM_INTERCEPT` (mild rival tie-break bonus, scaled bag-carrier focus, persona-calibrated post-LOS chase duration and cross-map thief pursuit, and post-respawn revenge hunt priority on `last_killer_ent`).
     - Trigger authentic Kingpin character voice/curse taunts scaled by demo-mined `voice_taunt_rate` (quiet players stay silent).
7. **Skill-Balanced Team Assignment & 3-Tier Doppelganger Avoidance (`bot/jb_population.c`):**
   - **Skill-balanced bot selection:** When spawning backfill bots into teamplay (Bagman or Crash), pick persona skill tiers that balance team average combat strength (factoring in live human performance too) rather than only matching headcount, preventing accidental stacked-bot stomps.
   - **Doppelganger avoidance (`jb_allow_doppelganger`, default `0` = OFF):**
     - When `jb_allow_doppelganger == 0`, pick named bot personas using a strict 3-tier fallback pool:
       1. **Tier 1 (Preferred):** Personas whose human counterpart is **not connected at all** (neither actively playing nor spectating).
       2. **Tier 2 (Fallback):** Personas whose human counterpart is currently in **spectator only**.
       3. **Tier 3 (Last resort):** Any remaining persona only if the server still needs slots.
     - When a real human enters active play while `jb_allow_doppelganger == 0` and their bot counterpart is currently active, prioritize disconnecting that bot first when backfilling down (or swap on next respawn if Tier 1 personas exist). Setting `jb_allow_doppelganger 1` re-enables full mirror matches ("existential crisis mode").
8. **Bot Debug & Test Sandbox (`jb_test`, `jb_behav_mask`, `botinfo` + KPX F4 Sub-Menu):**
   - **Strict safety gate:** Accessible only to local/listen hosts, authenticated server admins, or when `sv_cheats 1` / `jb_debug_menu 1` is set (completely hidden and rejected for normal players on public VPS servers).
   - **Behavior checkboxes (`jb_behav_mask`) + 1-click presets (`Enable All`, `Disable All`, `Peaceful Showcase`):** 12 orthogonal toggles controlling Movement/Nav, Combat Firing, Target Humans (ignore humans while still fighting bots), Aiming/Looking, Dodging/Strafing/Crouch-Tap, Jump Pads/Ledges, Doors/Buttons/Breakables, Item Looting, Bagman Cash/Safe Raiding, Anchoring/Overwatch, Acoustic Hearing, and Bot Chat/Voice Taunts (plus Phase 2 Crash Bomb/VIP toggles).
   - **Target selector (`All Bots` | `Crosshair / Spectated Bot` | Team | Individual Bot):** Defaults to the bot under your crosshair or currently spectated.
   - **One-click QA & puppet commands (`cmd jb_test do <target> <action> [arg]`):**
     - *Animations & combat:* `reload` (drops 1 round if full so reload always plays while running!), `giveweap <name>` (all DM/BM + Phase 2 Crash weapons), `crouch`, `jump`, `fire_burst`, `grenade`, `voice_taunt`, `pace <normal|run|strafe|walk|follow_me>`.
     - *Bagman / Crash QA:* `givebag` (`$200` stolen bag + run home to inspect cash particles safely!), `givecash` (`$100`), `raid_safe`, `go_cash` (plus Phase 2: `make_vip`, `give_bomb`, `plant`, `defuse`).
     - *Ragdoll / placement QA:* `kill <bullet|shotgun|rocket>` (test ragdolls on stairs/corners on demand), `hurt <amt>`, `tp_here` (teleport bot `120u` in front of you).
     - *Live telemetry:* `hud <0|1>` (`botinfo` / `jb_debug 1` compact spectate readout: current goal, top utility scores, active affinities, ambient noise floor, path node count).
   - **KPX F4 wire contract:** Server syncs `\x7fp vbotdbg <allowed> <mask_hex> <hud_on>` to KPX clients; KPX renders the `Bot Debug / Test` F4 screen (checkboxes + preset buttons + target picker + command buttons) sending plain `cmd jb_test ...` commands—so everything also works via keybinds (`bind F7 "jb_test do crosshair reload"`) and legacy console!

### 2.4 Deep Situational Chat & Context-Tagged Taunts (`mine_demos.py`, `jb_bot.h`, `jb_persona.c`, `jb_main.c`)
Auditing all 48 personas' current non-`gg` taunts against the actual demo print timelines exposed two clear gaps: (1) false-positive scrapes leaking into buckets (e.g., `"kneecap stole bob vylan's vibe"` and `"drag graffiti near bag has collision"` in `taunt_raided`, `"teams are good"` / `"teams r ok"` in `taunt_teams`, intermission pun `"nice willy she said"` in `taunt_rival_death`), and (2) genuinely situational lines firing on triggers that are far too broad (e.g., `"joy fu and ur nades"` firing on HMG deaths, `"haha 4"` firing on double kills, `"nice spot joy"` firing on open-room deaths, `"god damn louie"` firing on an ordinary 2nd death, `"yoink achieved"` firing on loose-cash deposits).

1. **Strict Demo-Context Audit & Pruning (`mine_demos.py`):**
   - Enforce **"when in doubt, OMIT"** for every non-`gg` / non-`join` line, and emit a complete **curated chat audit table** in `docs/persona_report.md` showing every kept line and its exact condition tag for quick human inspection.
   - **Fix `taunt_teams` polarity:** Exclude positive/reassuring lines (`teams are good`, `teams r ok`, jokes, meta comments) so `taunt_teams` contains strictly real team-imbalance complaints (`um teams`, `even up`, `unstack`, `fix the teams`, `stacked`).
   - **Replace loose `taunt_raided` / `taunt_deposit` keyword scraping:** Stop matching generic words like `mine`, `bag`, `stole`, `safe` inside unrelated chatter. Only keep unmistakable Bagman reactions within `<= 6s` of a steal/heist-deposit, and omit un-triggerable one-offs (skin jokes like `"lol MrD your skin"`, map-bug reports, wrong-base jokes, intermission puns, multi-player in-jokes like `"Hudders hax >>>>> Socs hax"`).
   - **Capture real disbelief/melted reactions** (including `ya ok` / `yeah ok`, which Louie says 10 times in the archive when losing/getting melted) strictly gated under `[melted]`.
   - **Keep `taunt_gg` and `taunt_join` intact** (post-game `gg` lines are already accurately context-gated).

2. **Generalized `{name}` Directed Taunts & Natural Nickname Extraction (`mine_demos.py`, `jb_persona.c`):**
   - Instead of locking directed lines to only the single player originally addressed in a demo (e.g. TITAN only ever saying `"fuck you kore"` to `[OG]KORE`), generalize verified name-agnostic directed lines into `{name}` templates (`taunt_directed_death`, `taunt_directed_kill`) so bots can address **any** opponent in the match—including random human players who join the server:
     - e.g. TITAN: `[dominated] fuck you {name}`, `[dominated] fuck off {name}`, `lol {name}`
     - e.g. elfor: `[ambush_camp] nice spot {name}`, `[nice_shot] nice {name}`, `ow {name}`
     - e.g. LOUIE68: `[nice_shot] n1 {name}`, `[dominated] dam {name}`, `[bag_robbed] thats mine {name} lol`
     - e.g. Joyeuse: `[dominated] god damn {name}`; centurion112: `[nice_shot] nice shot {name}`, `[dominated] damn {name} you on fire tonight`; yakumo: `[dominated] leave me alone {name}`
   - Never templatize name-specific puns or multi-player in-jokes (`"nice willy she said"`, `"Hudders hax >>>>> Socs hax"`, skin jokes)—omit those instead.
   - **Mined `nickname` field for known regulars (`.jbp`):** Mine each regular's actual community nickname(s) from chat mentions (e.g., `Joyeuse -> joy`, `LOUIE68 -> lou`, `willdeharp -> will`, `elfor -> elf`, `scrtz -> soc`, `Centurion112 -> cent`, `MrDamage -> mr d`, `Cleopatra -> cleo`, `beedubchamp -> bdub`, `willyNelson -> willy`, `hudson -> hud`, `yakumo -> yak`) and store in `.jbp` so bots call regulars by what players actually call them.
   - **Automatic short-nickname generator for ANY player (`JB_MakeShortNickname()` in C):** When addressing any player without a mined persona nickname (especially human players on public servers), automatically derive a casual, human-sounding short nickname:
     1. Strip bot prefix (`+` / `0xAB`) and clan tags (`(...)`, `[...]`, `{...}`, `<...>`, `)TAG(`, `]TAG[`, `=TAG=`, `*...*`, `TAG//`, `TAG|`, `TAG^`, `TAG.`, `TAG:`).
     2. Strip decorative wrappers (`xX_`/`_Xx`, punctuation) and trailing numbers (`420`, `69`, `99`, `2024`).
     3. Split on separators & camelCase boundaries and drop trivial filler prefixes (`my`, `the`, `its`, `itz`, `im`, `real`, `da`) when followed by a meatier core token (e.g., `)TPX(myAZZZ420` -> `my` + `AZZZ` -> `AZZZ`).
     4. Collapse 3+ consecutive repeated letters down to 2 and lowercase (`AZZZ` -> `azz`).
     5. **Syllable-coda shortening for long flat handles (`len >= 7`):** For long lowercase/concatenated handles with no camelCase or separators, shorten cleanly at the first natural syllable coda (3–5 chars, keeping doubled consonants or a trailing `y` intact—e.g., `willdeharp -> will`, `centurion -> cent`, `cleopatra -> cleo`, `blackice -> black`, `terminator -> term`), while leaving already-short handles (`<= 6` chars like `rossi`, `titan`, `steve`, `azz`) intact.
     6. Safety guard: if stripping leaves `< 2` usable letters (e.g. symbol-only handles like `^_^`), skip directed `{name}` taunts cleanly instead of emitting broken text.

3. **Condition-Tagged `.jbp` Format & Live Predicate Matching (`jb_bot.h`, `jb_persona.c`, `jb_main.c`):**
   - Give every taunt and rival-taunt entry a lightweight `uint16_t cond_mask` (backward-compatible optional `[tag]` prefix in `.jbp`, defaulting to `JB_TC_ANY = 0`):
     - `[weap_grenade]` / `[weap_flame]` / `[weap_rocket]` / `[weap_shotgun]` — requires exact `mod` weapon match (e.g. `kore: "joy fu and ur nades"` only on grenade kill; `louie: "dam elf just flames today"` only on flamethrower kill; miner omits weapon-named lines if the demo kill wasn't with that weapon).
     - `[ambush_camp]` — requires killer stationary/crouched/anchored (`speed < 75 u/s` for `>= 2.0s` tracked via a tiny rolling per-client motion buffer for both humans and bots) OR killing the bot from outside its front FOV before the bot returned fire (e.g. `elfor: "nice spot joy"`, `"camper"`, `"nice jump scare"`).
     - `[dominated]` — requires killer to be actively dominating the bot/match (killed bot `>= 3` times this match, OR `>= 2` times within `45s`, OR killer leading / on a `>= 4` streak — e.g. `joyeuse: "god damn louie"`, `titan: "fuck you joy"`, `yakumo: "leave me alone elf"`, `centurion: "damn elf you on fire tonight"`).
     - `[melted]` — requires one-sided/fast death (bot dealt `< 30` damage to killer recently via a lightweight per-slot damage tracker, OR `< 0.7s` TTK / 1-shot burst, OR bot/team is trailing badly — e.g. `louie: "ya ok"`, `"how?!"`, `"bs"`, `"bullshit"`, `"wtf"`).
     - `[nice_shot]` — requires a genuinely impressive kill (clean medium/long-range `>= 420u`, mid-air kill, or fast clean headshot/finish — e.g. `"ns"`, `"n1"`, `"nice shot Lou"`).
     - `[close_surprise]` — requires point-blank surprise kill (`< 180u` / rapid turn — e.g. `joyeuse: "sorry you spooked me"`, `"oops"`). Omit ambiguous `"sorry"` teamkill apologies.
     - `[mk3]` / `[mk4]` — requires exact `3+` or `4+` rapid multikills (e.g. `titan: "haha 4"` only on a true 4-kill burst, never on a double kill).
     - `[heist_deposit]` — requires depositing a stolen enemy bag (`bagcash >= 100`), never loose pickup cash (e.g. `saintrat: "yoink achieved"`).
     - `[bag_robbed]` — requires dying while carrying a `$200` bag (`bagcash >= 100`, e.g. `louie: "thats mine rossi lol"`).
     - `[revenge_kill]` — requires killing an opponent who had previously killed the bot `>= 2` times this match (e.g. `louie: "got yua {name} lol"`, `"denied"`).
   - **Strict gating, typing-when-safe realism & social replies in C:**
     - A tagged taunt **never** fires unless EVERY bit in its `cond_mask` is satisfied by the live event; prefer matching tagged lines over generic untagged lines.
     - **Typing-when-safe delay:** Defer non-`gg` chat until the bot is dead/respawning or briefly out of active gunplay (never typing a multi-word sentence while actively firing an HMG mid-strafe).
     - **Human greeting replies:** When a human joins and says `"hi"` / `"hey"` / `"yo"`, 1–2 friendly bots who haven't greeted yet reply with their real `taunt_join` line staggered over `1.0–3.0s`.

### 2.5 Robust Player Bot-Voting & KPX F4 Vote-Menu Coordination (`bot/jb_population.c`, `g_cmds.c`, `tourney.c` + KPX Session Handoff)
KPX already ships an F4 `VMENU_BOTS` ("VOTE: BOT MODE") screen in `C:\Repos\kpx\deps\kingpin\src\engine\client\cl_vote.c` (currently sending `cmd vote bots`, `cmd vote nobots`, `cmd vote levelbots`), while JoyBots currently only handles `vote yes` / `vote no` and admin-only `menu`. Adding a full, human-only bot-voting system in JoyBots and coordinating with the KPX session (`20720a41-a3ae-48d9-8d94-6180f2ef770d`) upgrades both legacy and KPX players cleanly:

1. **JoyBots Server-Side Bot Votes (Works for BOTH KPX and Legacy Clients):**
   - Implement human-only voting (bots never vote or inflate thresholds; solo human passes immediately) hooked cleanly into `Cmd_Vote_f` / `CheckVote` (and shared with Phase 2 Crash Squad):
     - **Bot Mode:** `vote bots` (On / Auto-Fill), `vote nobots` (Off — remove all bots), `vote levelbots` (Level Teams only — 0 bots when teams are even, 1 bot to balance odd humans).
     - **Bot Difficulty:** `vote botskill <easy|casual|normal|hard|brutal|0.50..2.00>` (presets: `0.65`, `0.85`, `1.00`, `1.20`, `1.45`; updates `jb_skill` live).
     - **Bot Chat:** `vote botchat <on|off>` (toggles `jb_chat` live).
     - **Bot Count / Target Players:** `vote morebots` (`+2` teamplay / `+1` DM), `vote lessbots` (`-2` teamplay / `-1` DM), `vote botcount <N|default>` (adjusts active map target within safe `[0..maxclients]` bounds or restores map default).
   - **Auto-restore defaults on empty server:** When the last human disconnects, automatically restore the server's default bot mode, `jb_skill`, `jb_chat`, and map-default player target (preventing late-night votes from sticking a public server in `nobots` or extreme settings, matching KPX's existing reset messages).
   - **Legacy-safe vote broadcasts & KPX live-state sync:** Emit standard MonkeyMod `PRINT_CHAT` vote start/progress/pass/fail lines so legacy clients vote with `vote yes` / `vote no` and KPX's lower-left slide-in vote HUD (`F1 Yes / F2 No / F3 Abstain`) works automatically; expose live bot config state (`mode`, `skill`, `chat`, `target`, `active_bots`) over KPX's safe sync channel (never leaking unknown stufftext to legacy clients).

2. **KPX Client & Launcher Coordination (`docs/kpx_handoff.md` -> `conversation://5f218962-4524-4163-8fed-55ab9182f98a`, No Silent Edits to `C:\Repos\kpx`):**
   - Full spec consolidated in `docs/kpx_handoff.md` covering all 6 KPX items:
     1. **Bidirectional pull-open doors** (hold `activate` >= ~220ms opens non-one-way `func_door_rotating` toward player via existing `BUTTON_ACTIVATE`, zero wire change).
     2. **Omit bots from server browser player counts entirely** (show only real humans).
     3. **Make `crash` selectable as a primary Base Mod in KPX Launcher** for local Crash testing.
     4. **Enhanced multi-map demo playback controls** (map picker menu, next-map hotkey, pause/slow-mo, rewind, fast-forward `> 16x`).
     5. **Auto-record demos** (optional client auto-record default OFF in Options menu + server `serverrecord` default ON).
     6. **General server-setting voting** (vote on any safe server cvar with security blocklist, complementing the in-depth F4 bot config menu already prompted in `kp KPX`).

### 2.6 Phase 1 Verification Gates (Before Any GitHub Push or VPS Deploy)
1. Re-extract demos with fixed `dm2_extract.exe`, re-run `mine_demos.py`, verify `0` audit errors, and inspect updated `docs/persona_report.md` + before/after metrics for Top 25 and signature players (`Joyeuse`, `MrDamage`, `SaintRat`, `Rossi`, `scrtz`, `)TPA(TITAN`, `willdeharp`, `killa`, `hudson`, `elfor`, `Centurion112`).
2. Build `gamex86.dll` (`build-kpx.cmd`, `/TC /O2 /W3`) with **0 warnings**, sync `gamex86.dll` + `personas/` to `C:\Games\kingpin2\joybots\`.
3. Run unit tests (`tools/test_nav_unit.exe`), adding unit coverage for `jb_team_sitrep_t`, match-state/clock urgency, continuous affinity scoring, stealth-raid fire hold, crouch-tap vs. hold, `cond_mask` taunt gating, and `JB_MakeShortNickname()` (`)TPX(myAZZZ420 -> azz`, `willdeharp -> will`, `centurion -> cent`, `cleopatra -> cleo`, `)TPA(LOUIE68 -> lou`, `[OG]KORE -> kore`, symbol-only safety skip).
4. Run extended live verification in `tools/verify_live.py` on `kpded2.exe`:
   - Human + bot synergy (deconfliction around human working cash/raids + non-blocking escort of human bag carrier).
   - Clutch trailing clock (`timelimit` near 0 + trailing -> team-wide raid surge including slayers).
   - Late-lead vault defense (leading late -> tighter overwatch & raider intercepts).
   - Personality separation (`4v4+` vs `2v2`: `+Rossi`/`+willdeharp`/`+killa`/`+SaintRat` anchor HMG lanes more in `4v4+` than `+elfor`/`+Centurion112`, `+MrDamage` prioritizes cash drops, `+SaintRat` infiltrates quietly, all still flex in `2v2`).
   - Zero regressions: `0` `MOD_SAFECAMPER` deaths, `0` false stuck recoveries during anchor holds, clean play across `team_embm_b10`, `team_rival`, `team_pv`, `team_stack`, `team_jf`, `team_green_river`, and `kpdm5`, plus live end-to-end checks of all `vote bots/nobots/levelbots/botskill/botchat/morebots/lessbots/botcount` commands and auto-restore when all humans leave.
5. Present full verification summary and persona tables for review before proceeding to Phase 1C or pushing to GitHub / deploying to VPS.

---

### 2.7 Phase 1C — Movement Tech & Physics Trick-Jump System
Allows movement specialists (like `+)TPA(yakumo` and `+Joyeuse`) to naturally execute Kingpin's Quake 2 ramp jumps, curved/spinning ramp jumps, double-jumps, and strafe-jump shortcuts (such as launching off the ramp to grab the HMG Cooling Mod on `team_dead_things`, or Joyeuse's spinning ramp jump onto the HMG ledge on `team_combat`) while grounded players stick to standard stair/corridor routes.

1. **Mine per-player `movement_tech` (`0.0..1.0`) (`tools/demo_miner/dm2_extract.c` + `mine_demos.py`):**
   - Cross-reference installed BSP entity data (`trigger_push` jump pads, `trigger_teleport` teleporters, and climbable ladder brush volumes) so assisted launches, teleports, and ladder climbs are **strictly excluded** from trick-jump detection.
   - At full demo frame rate (both POV and PVS player trajectories), measure three genuine Q2/Kingpin movement-tech signals per active minute:
     - **Strafe / circle-jump overspeed bursts:** sustained horizontal speed `spd > 315 u/s` on flat/airborne sequences outside jump-pad zones.
     - **High-vertical & curved ramp / double-jump arcs:** airborne upward velocity `vz > 300 u/s` or single-jump/two-tap net vertical climb `dz > 52u` (exceeding a standard single flat jump's `~45u` peak), including curved/spinning ramp jumps (`perp2d >= 28u` or launch-to-landing heading bend `>= 50°`).
     - **Long gap / shortcut jumps:** horizontal airborne displacement `d2d > 210u` from takeoff to landing without `trigger_push` assistance.
   - Normalize and export `movement_tech` (`0.0..1.0`, Empirical-Bayes regularized for small sample counts) in every `.jbp` profile (and report it in `docs/persona_report.md`, verifying clear separation between movement specialists like `yakumo` and grounded players).

2. **Offline `.dm2` Trick-Jump Arc Seeding & Per-Player Signature Tricks (Optional Per-Map Trick Hints):**
   - Extract recurring human trick-jump arcs across the demo archive (`runup_pos -> takeoff_pos -> apex -> landing_pos`, `launch_speed`, `launch_vz`, and trick subtype: `ramp` / `curved_ramp` / `double` / `strafe`), clustering repeated human trajectories per map (starting with signature maps such as `team_dead_things` and `team_combat`).
   - Record **which canonical players performed each map trick** (`performed_by` slug list + counts on each `.jbt` trick entry) so specific personas receive an extra A* preference bonus for their own real signature map tricks (e.g., `+Joyeuse` on `team_combat`'s spinning ramp→HMG jump, `+)TPA(yakumo` on `team_dead_things`'s ramp→cooling jump).
   - Emit lightweight optional per-map hint files (`tricks/<map>.jbt`, or seed directly into `.jbk` on map load when valid against the current BSP hash) so high-`movement_tech` bots know real community shortcuts on day 1 without waiting for live human demonstration—while remaining 100% optional for mappers.

3. **Live Trick-Edge Learning, Protection & Physics Execution (`bot/jb_bot.h`, `bot/jb_nav.c`):**
   - **Graph representation:** Add `JB_EDGE_TRICK` with trick subtype (`JB_TRICK_RAMP`, `JB_TRICK_CURVED_RAMP`, `JB_TRICK_DOUBLE`, `JB_TRICK_STRAFE`) storing `runup_pos`, `launch_yaw`, `launch_speed`, `launch_vz`, and optional signature performer hash/slug mask (persisted cleanly in `.jbk`). Mark human-recorded and demo-seeded trick edges as **protected** (`JB_EDGE_PROTECTED`) so failed bot attempts never prune real shortcuts out of `.jbk`.
   - **Live recording (`JB_NavRecordActor`):**
     - Maintain a short position ring buffer so when a human/bot executes a high-speed, high-vertical, or curved trick jump, JoyBots captures the **run-up anchor** (`~160–240u` behind takeoff), takeoff velocity & `vz`, apex, landing, and quick two-tap **double-jump chains** (`<= 0.65s` between ground/lip taps).
     - **Curved / spinning ramp-jump bend waypoints:** Save a `JB_NODE_AIR` mid-air bend waypoint for trick jumps whenever the trajectory curves significantly (**`perp2d >= 28u`** off the straight chord **OR** launch-to-landing heading bend **`>= 50°`**), not only when `MASK_SOLID` blocks the straight chord (`jb_nav.c:4420`), so 90°–180° spinning ramp-to-ledge wraps (like `team_combat`'s HMG jump) are faithfully preserved.
   - **Physics execution (`JB_NavSteer`):**
     - Lift the current `185 u/s` `req_spd` clamp (`jb_nav.c:6120`) for `JB_EDGE_TRICK`: route to `runup_pos` first, align cleanly along `launch_yaw`, and accelerate to full run-up speed (`>= 280–300 u/s`, applying Q2 circle/strafe-accel yaw sweep when clearance allows) instead of attempting a jump from a standstill.
     - Support Kingpin's Quake 2 `PM_CatagorizePosition` (`vz <= 180`) + `PM_CheckJump` (`vz += 270`) **ramp-boost** physics (time jump trigger on the sloped takeoff brush while carrying forward speed) and **intermediate-lip double-jumps** (explicitly release `BUTTON_JUMP` mid-air before contact and immediately re-tap on the step/lip touch by bypassing the `0.35s` `jump_cooldown` while executing an active `JB_TRICK_DOUBLE` edge).
     - **Curved / spinning air-strafe execution:** During curved/spin trick arcs, sweep the bot's view yaw smoothly *with* the air-strafe curve (`vel_yaw -> target_yaw` through `JB_NODE_AIR -> landing_pos`) rather than snapping straight at the landing, keeping Q2 `PM_AirAccelerate` turning tight and 1st-person spectating smooth and watchable.
     - Enforce a strict **`1–2` attempt cap** per bot with a **`15s` per-bot taboo cooldown** on that trick edge so any whiff falls back immediately and smoothly to the normal non-trick route with zero stuck loops.

4. **Persona-Gated A* Pathfinding & Live Verification Gate:**
   - **A* edge weighting (`jb_nav.c`):** Gate and weight `JB_EDGE_TRICK` by the bot's `p->movement_tech` **plus** a signature-trick bonus when the bot's persona is listed in that trick's `performed_by` set:
     - Low-tech / grounded bots (`movement_tech < 0.35` and not a signature performer): treat `JB_EDGE_TRICK` as forbidden / prohibitively expensive so they reliably take normal stairs and corridors.
     - Mid-tech bots (`0.35..0.65`): use easier strafe/ramp shortcuts only when they save meaningful travel time.
     - High-tech movement specialists (`>= 0.65`, e.g., `+)TPA(yakumo`) and signature performers (`+Joyeuse` on `team_combat`'s spinning ramp→HMG jump): actively route through their ramp, curved/spinning ramp, double-jump, and strafe-jump shortcuts when chasing items or flanking.
   - **Phase 1C Verification Gates (`tools/test_nav_unit.exe` + `tools/verify_live.py`):**
     - Verify `movement_tech` separation in `docs/persona_report.md` (`yakumo` clearly separated from grounded players) and verify extracted `.jbt` arcs + `performed_by` attribution on `team_dead_things` and `team_combat`.
     - Unit tests for `JB_EDGE_TRICK` serialization/protection, `JB_NODE_AIR` curved-arc trigger (`perp2d >= 28u` / bend `>= 50°`), persona-gated + signature-trick A* cost/exclusion, double-jump cooldown bypass, and attempt-cap + `15s` taboo fallback.
     - Live `kpded2.exe` verification gate on **`team_dead_things`** and **`team_combat`** confirming: (a) high-`movement_tech` / signature bots cleanly execute the ramp-to-cooling-mod jump on `team_dead_things` and the curved/spinning ramp-to-HMG jump on `team_combat` from a full run-up with smooth spectate-safe yaw sweeping, (b) low-`movement_tech` bots take the standard stairs route, (c) whiffed attempts recover immediately onto the normal route with `0` stuck loops, and (d) human-recorded/seeded trick edges survive failed bot attempts without getting pruned.

---

## 3. Phase 2 — Crash Squad 0.6 JoyBots (Bomb + VIP + Crash DM)

### 3.1 Native Source Integration & Shared Bot Core
- **Source available:** `crash06-source.zip` (105 files: `crashmod.h`, `crash_main.c`, `crash_gameplay.c`, `crash_cmds.c`, `crash_hud.c`, `crash_radio.c`, `unlagged.c`, full Quake2/Kingpin game DLL sources).
- **Shared-core architecture:** Factor JoyBots' `bot/` AI (nav/exploration, smooth gaze, combat aiming/movement, persona loader, population backfill, bot voting, continuous utility framework) behind a thin game-adapter header (`jb_adapter.h`) with ~20–25 hooks:
  - Team ID (`1 = Crash Squad`, `2 = Crenshaw Mafia`), alive/round active state (`ent->playing_ingame`), game type (`level.crash_gametype`: `BOMB_MAP`, `VIP_MAP`, DM), role flags (`ent->crashType`: `CRASH_VIP`, `CRASH_BOMBHOLDER`, `CRASH_NORMAL`).
  - Objective entity queries (`trigger_bomb`, `trigger_vip`, dropped/planted bomb entity, `trigger_unlock` doors).
  - Weapon/ammo/loadout selection, scope toggle (`Cmd_usescope_f`), radio commands (`crash_radio.c`), and round-reset hooks (`RestartGame` / `SpawnPlayers`).
- **Dual build output:** Compile the exact same `bot/` brain into:
  1. MonkeyMod JoyBots (`joybots/gamex86.dll` — DM + Bagman)
  2. Crash Squad JoyBots (`crash` / `joybots_crash` `gamex86.dll` — Bomb + VIP + Crash DM), adding KPX `GetGameAPIEx` v4 dual-export so Crash + JoyBots runs natively on `kpded2.exe`, `kingpin_kpx.exe` (including ragdolls & KPX HUD/robot icon), and stock `kingpin.exe` with 100% legacy Crash client & PAK compatibility.

### 3.2 Dedicated Crash Demo Mining (`cr_*` Persona Section)
- **Dataset:** 119 Crash demos (`C:\Games\kingpin2\crash\demos` 116, `crash_xmas\demos` 2, `crash_classic\demos` 1; ~541 MB through Dec 2026) covering 44+ `bom_*` and `vip_*` maps.
- **Strict mode isolation:** Never mix Crash demos into DM or Bagman stats (Crash is round-based one-life, uses anti-lag hitscan—which changes high-ping player performance—and has custom weapons).
- **Extractor updates (`dm2_extract.c` & `mine_demos.py`):**
  - Inspect Crash `p_weapon.c` / `g_combat.c` for exact Crash muzzleflash IDs, kill message patterns, and weapon names (`desert`, `m4a1`, `shotgun`, `tommy`, `hmg`, `dragunov`, `awsm`, `msg90`, `grenade`, `molotov`, `concussion`).
  - Parse Crash round events (`Round N has started, X has the bomb`, `X Dropped The Bomb!`, `The BOMB Has Been Planted!`, `The BOMB Has Been Defused!`, `VIP Escaped`, `VIP Killed`, round wins).
- **Dedicated `cr_*` fields emitted in each `.jbp`:**
  - `cr_skill`: separate Crash SoS skill rating (reflecting anti-lag gunplay and round-based survival).
  - `cr_aggression` / `cr_patience`: early-round rush vs. angle-holding and round-survival rate.
  - `cr_w_*`: Crash weapon/loadout preferences.
  - `cr_plant_drive`, `cr_defuse_drive`: objective vs. cover/support affinities.
  - **Demo-mined per-player VIP behavior (`cr_vip_caution`, `cr_vip_pace`, `cr_vip_aggression`):** Mined specifically from rounds where each player was actually assigned VIP on `vip_*` maps (measuring their real spawn pacing, escort proximity, survival duration, and Deagle combat vs. pure escape style—no one-size-fits-all hardcoded VIP script).
  - `cr_map_zone`: favorite holds/lanes on `bom_*` and `vip_*` maps.
  - Crash-only contextual taunts (`taunt_cr_plant`, `taunt_cr_defuse`, `taunt_cr_vip`, `taunt_cr_roundwin`) using the same `cond_mask` situational engine from Section 2.4, kept strictly separate from Bagman/DM taunts.

### 3.3 Round-Based Crash Squad Tactical AI
1. **One-Life Round Discipline & Loadout:**
   - Choose starting weapon loadout matching the persona's `cr_w_*` weights; drop/pick up upgraded weapons when appropriate.
   - Value HP and crossfire trading far more than in DM/Bagman (no suicidal solo dives into multiple enemies).
   - Stay completely inactive/silent as a player while dead (`!ent->playing_ingame`), and cleanly reset goals/paths/threat timers at every round start (`RestartGame`/`SpawnPlayers`).
   - Support sniper scoping (`awsm`, `msg90`, `dragunov`) cleanly at long sightlines without sending bogus client `stufftext` commands to bots.
   - Safe grenade/molotov/concussion throws (never damage through closed doors, never self-burn, avoid throwing into teammates).
   - Handle Crash map mechanics (`trigger_unlock` locked doors, destructible grates/windows, explosive props, round-reset lifts/doors).
   - **Acoustic stealth & sound-whoring in Crash:** Inherits the volume-masked hearing engine (combat + map ambient emitters) from Phase 1 automatically—in quiet corridors/sites, bots naturally shift into high-sensitivity listening mode (hearing running footsteps, jump landings, door unlocks, and bomb/defuse cues while staying blind to crouch-walkers), while loud ambient rooms like `bom_zeppelin_b1`'s engine room naturally mask footsteps just like on a human's headphones!
2. **Bomb Scenario (`BOMB_MAP`, `trigger_bomb`):**
   - **Crenshaw Mafia (`team == 2`):**
     - Bomb carrier (`CRASH_BOMBHOLDER`) moves behind entry fraggers toward an open/selected `trigger_bomb` site, equips `weapon_bomb`, and **holds crouch (`PMF_DUCKED`) + attack for the full 4-second plant** while teammates watch incoming chokes.
     - Dropped bomb triggers immediate high-priority recovery by the nearest healthy Mafia teammate.
     - Post-plant: team shifts to **after-plant crossfire & defuse denial** around the planted bomb (listening for crouch/defuse cues and peeking to interrupt instead of roaming aimlessly).
   - **Crash Squad (`team == 1`):**
     - Pre-plant: split coverage across bomb sites and mid via the same continuous **Team Need × Persona Affinity** model (`cr_aggression` roamers vs. site anchors).
     - Rotate immediately on teammate sightings, radio alerts, or `"The BOMB Has Been Planted!"` (60s fuse timer).
     - Post-plant retake: clear/trade site defenders and coordinate **1 defuser + cover teammates**—defuser equips `defuse` kit and **holds crouch (`PMF_DUCKED`) continuously for the full 7-second defuse** while alive teammates screen approach lanes (including low-fuse "stick the defuse" discipline).
3. **VIP Scenario (`VIP_MAP`, `trigger_vip`):**
   - **The VIP (`CRASH_VIP` — weak, crap loadout aside from Deagle; playstyle aligned to demos):**
     - Force **Desert Eagle (`desert`)** as primary weapon (ignore weak filler weapons unless Deagle is empty).
     - Drive VIP survival posture, spawn pacing, escort spacing, and Deagle engagement willingness from each persona's **demo-mined VIP stats** (`cr_vip_caution`, `cr_vip_pace`, `cr_vip_aggression`, with community VIP median fallback)—cautious VIPs shadow escorts at safe spacing (`180–320u`), reroute if point escorts drop, and only fire the Deagle defensively in cover, while bolder VIPs reflect how that actual player plays VIP rounds in the demos (still respecting the VIP's weak HP/loadout).
   - **Crash Squad Escorts (`team == 1`):**
     - Track the live VIP (**human or bot**) in `jb_team_sitrep_t`; assign point scouts ahead toward `trigger_vip` plus flank/rear guards; peel immediately whenever the VIP takes damage or spots an enemy.
   - **Crenshaw Mafia Assassins (`team == 2`):**
     - Hold extraction chokes and ambush corridors; heavily prioritize targeting the VIP over escorts whenever LOS is clear.
4. **Crash Radio Synergy (`crash_radio.c`):**
   - Bots emit contextual radio messages (`radio_icenemy`, `radio_cover`, `radio_follow`, `radio_clear`) on sensible cooldowns.
   - Bots actively **listen and respond to human teammates' radio calls** (e.g., human VIP or bomber hitting `radio_follow` or `radio_cover` immediately pulls nearby bots to escort/screen).

### 3.4 Phase 2 Verification Gates
1. Clean 32-bit x86 build of both DLLs (`0` warnings, dual `GetGameAPI` + `GetGameAPIEx` exports).
2. Unit tests for Crash adapter, 4s crouched plant / 7s crouched defuse state machine, VIP Deagle-only survival rules, and Crash team sitrep.
3. Live `kpded2.exe` automated verification suite (`tools/verify_live.py --crash`) across top `bom_*` and `vip_*` maps (e.g., `bom_dukeburger_b56`, `bom_dust_cz_b7`, `bom_office_cz_b13`, `bom_italy_b2`, `vip_office_cz_b14`, `vip_farm_rescue_b6`, `vip_downtown_b`):
   - `0` crashes, `0` CNCT zombies across rounds and map changes, strict team balance + dynamic human join/spec/leave backfill.
   - Verified end-to-end bomb plants (crouched 4s), bomb defuses (crouched 7s), post-plant defense, and VIP Deagle-only escorted escapes.
   - Verified bots respond to human VIP/bomber radio commands and never body-block the VIP in doorways.
   - Zero regressions on DM/Bagman JoyBots DLL.
4. Review before GitHub push and any VPS deployment (including whether to enable JoyBots on the live Crash VPS server `31513` or a dedicated Crash + JoyBots server).
