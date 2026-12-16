# KPX Directives Handoff (from JoyBots Planning)

> **Target Session:** Paste into your active **`kp KPX`** session (`5f218962-4524-4163-8fed-55ab9182f98a`).
> **Context:** All 6 items below came out of JoyBots + community multiplayer review. None of `C:\Repos\kpx` has been edited by JoyBots.

---

## 1. Bidirectional Door Pull-Open (Hold `activate`)
Enhance `func_door_rotating` so **holding the `activate` key** opens a closed door in the **opposite direction** (pulling it toward the player instead of only swinging outward), whenever the door is **not** flagged one-way (`!self->style`), preventing grief door-blocking while keeping stock clients & normal tap-open 100% unchanged.

- **Verified client plumbing (`deps/kingpin/src/engine/client/cl_input.c`):** `IN_ActivateDown` already sends `clc_stringcmd "+activate"`, `CL_FinishMove` already holds `BUTTON_ACTIVATE` (`4`) in `usercmd_t.buttons` while held, and `CL_InputIdle` keeps packets flowing until release—so this can be implemented purely on the game-DLL side with **zero network protocol changes** (works even for stock/legacy clients!).
- **Game-DLL behavior (`deps/monkey-mod` `g_local.h`, `g_cmds.c`, `p_client.c`, `g_func.c` + `tools/kpx_game_overlay.py`):**
  - Non-door targets, one-way doors (`style != 0`), `DOOR_START_OPEN`, locked doors, and already-open doors trigger immediately on `+activate` as before.
  - Closed bidirectional rotating doors briefly distinguish **tap** (release `< ~220ms` -> push away as usual) vs. **hold** (`BUTTON_ACTIVATE` held `>= ~220ms` -> negate `moveinfo.end_angles` after the away-check to pull toward the player).
  - Keep `sizeof(edict_t)` and `struct gclient_s` ABI intact (new fields strictly at the end of `gclient_t`; use unused bits in `edict_t::activate_flags`).
  - Handle `door_blocked` safely when pulled open: reverse cleanly (`door_go_down`, even if `wait < 0`) with zero crush damage if the activator stands inside the swing arc.
- *(JoyBots will mirror the exact same game-DLL door logic once KPX lands it so MonkeyMod and JoyBots stay in lockstep.)*

---

## 2. Server Browser: Omit Bots from Player Counts Entirely
- Exclude JoyBots (`+` / high-bit `0xAB`-prefixed player names) completely from displayed server browser player counts so a server with 0 humans and 6 backfill bots shows **`0/16`** (only counting real humans), and active human lobbies naturally sort above empty bot-only lobbies.

---

## 3. KPX Launcher: Make `crash` Selectable as a Primary Base Mod
- Currently `crash` (`C:\Games\kingpin2\crash`) does not appear as a selectable primary **Base Mod (Game Rules)** in KPX Launcher, making it unclear/impossible to launch a local test Crash Squad game from the launcher.
- Allow `crash` (and any valid game-DLL mod folder containing `gamex86.dll` / `gamex86_kpx.dll`) to be selected cleanly as the primary Base Mod in KPX Launcher and launched with `+set game crash` (loading `gamex86_kpx.dll` or falling back gracefully to v3 `gamex86.dll`).

---

## 4. Multi-Map Demo Playback Controls (Map Picker, Next-Map Hotkey, Rewind, >16x Speed)
Upgrade `.dm2` demo playback in KPX with full navigation & speed controls:
- **Map jump menu:** Parse/index map segments in multi-map `.dm2` recordings and provide a menu to start playback directly from any specific map in the demo.
- **Next-map hotkey:** Bindable hotkey to jump straight to the next map segment in the demo.
- **Transport & speed controls:** Pause, slow-motion (`0.25x` / `0.5x`), **rewind**, and **fast-forward faster than `16x`** (e.g., `32x` / `64x` / instant seek).

---

## 5. Auto-Record Demos (Client Option + Server `serverrecord`)
- **Client-side auto-record (default OFF):** Add an optional toggle in the in-game Options menu to automatically record per-map/match demos cleanly (with a rolling cap so disk usage stays bounded).
- **Server-side `serverrecord` (default ON):** Add a server option (default ON) to automatically run `serverrecord` so dedicated/hosted servers automatically capture server-side recordings.

---

## 6. General Server-Setting Voting (Complementing F4 Bot Config Menu)
- Alongside the in-depth F4 **Vote: Bots** menu already requested in `kp KPX`, expand KPX voting so players can call votes to change **any** safe server setting/cvar (e.g. `timelimit`, `cashlimit`, `fraglimit`, `dmflags`, `sv_gravity`, `sv_reload_cancel`, bot cvars `jb_*`, etc.)—with a clean security guard/blocklist preventing votes on sensitive or dangerous server cvars (`rcon_password`, `password`, `admin_code`, `gamedir`, `port`, file paths, etc.).
- *(For JoyBots server-side compatibility, JoyBots will support `vote bots`, `vote nobots`, `vote levelbots`, `vote botskill <val>`, `vote botchat <on|off>`, `vote morebots`, `vote lessbots`, `vote botcount <N|default>` plus standard MonkeyMod `PRINT_CHAT` vote broadcasts so both KPX F4 HUD and legacy clients work cleanly.)*

---

## 7. Server-Configurable Weapon Switching While Reloading (`sv_reload_cancel`)
- Allow players to cancel an in-progress reload by switching weapons (`Use_Weapon` / `ChangeWeapon` in `deps/monkey-mod/p_weapon.c` and `g_cmds.c`) whenever enabled by server setting (e.g., `sv_reload_cancel 1`, default `0` for strict retail/stock parity, votable via Item #6 above).
- Ensure cancelling a reload cleanly restores weapon state (`WEAPON_DROPPING`) without corrupting clip counts, reserve ammo, or firing cooldowns. *(JoyBots will mirror the exact same cvar and rule.)*

---

## 8. F4 "Bot Debug / Test" Sandbox Sub-Menu (Admin / Local Host / Cheats Only)
Add a dedicated **`Bot Debug / Test`** screen to KPX's F4 menu (`cl_vote.c`) for testing bot AI, weapon/reload animations, cash drop particles, doors, and ragdolls without fighting bots off:

- **Visibility / Safety Gate:** Only shown in F4 when the server sends `\x7fp vbotdbg <allowed> <mask_hex> <hud_on>` with `allowed == 1` (JoyBots only enables this for local/listen hosts, authenticated admins, or `sv_cheats 1` / `jb_debug_menu 1`—never exposed to ordinary players on public servers).
- **UI Layout (Thin KPX Client -> Sends Plain `cmd jb_test ...` Commands):**
  1. **Quick Presets row:** `[Enable All]` (`cmd jb_test preset all`), `[Disable All]` (`cmd jb_test preset none`), `[Peaceful Showcase]` (`cmd jb_test preset showcase` — movement, cash/bags, and doors ON; firing & attacking OFF).
  2. **12 Behavior Checkboxes** (bound directly to `<mask_hex>` bits, sending `cmd jb_test toggle <bit>`):
     - `0`: Movement & Nav | `1`: Combat Firing | `2`: Target Humans (ignore humans, still fight bots) | `3`: Aiming & Looking
     - `4`: Dodge / Strafe / Crouch-Tap | `5`: Jump Pads & Ledges | `6`: Doors / Buttons / Breakables | `7`: Item Looting
     - `8`: Bagman Cash & Safe Raiding | `9`: Anchoring / Overwatch | `10`: Acoustic Hearing | `11`: Chat & Voice Taunts
     - *(Phase 2 Crash adds bit `12`: Bomb Plant/Defuse, bit `13`: VIP Escort/Escape.)*
  3. **Target Selector:** Cycles `Crosshair / Spectated Bot` (default), `All Bots`, `Team 1`, `Team 2`.
  4. **One-Click Test Action Buttons** (sending `cmd jb_test do <target> <action> [arg]`):
     - **Animations & Combat:** `Reload` (drops 1 round if full so reload-while-running always plays), `Next Weapon` / weapon picker (`Pipe`, `Pistol`, `Shotgun`, `Tommy`, `HMG`, `Cooling HMG`, `Bazooka`, `Grenade`, `Flame`), `Crouch Toggle`, `Jump`, `Fire Burst`, `Throw Grenade`, `Voice Taunt`, `Pace` (`Normal` / `Run` / `Strafe` / `Walk` / `Follow Me`).
     - **Bagman / Economy QA:** `Give $200 Bag` (runs home dropping cash particles!), `Give $100 Cash`, `Force Raid Safe`, `Go To Cash Drop`.
     - **Ragdoll & Placement QA:** `Kill (Bullet)` / `Kill (Shotgun)` / `Kill (Rocket)`, `Hurt -50 HP`, `Teleport Here` (`120u` ahead of you).
     - **Telemetry Toggle:** `[x] Bot Debug HUD` (`cmd jb_test hud <0|1>`).
- **Why this wire contract is super clean:** KPX doesn't need any JoyBots gameplay logic—it just renders the checkboxes/buttons from `\x7fp vbotdbg` and dispatches `cmd jb_test ...` strings, while every action also works directly from console or keybinds (`bind F7 "jb_test do crosshair reload"`).

---

## 9. F4 Vote Menu Polish: `"Bot settings"` Arrow, Click Debounce & Searchable `"Add Specific Bot"`
1. **Top-level `"Bot settings"` label + submenu arrow:**
   - Rename the F4 top-level bots entry from `"Bots & Mode"` to `"Bot settings"` (keeping `[Off|On|Level Teams]`) with a right-aligned `>` arrow denoting a submenu.
   - Update `"Bot Mode: On (Auto-Fill)"` subtext from "minimum-viable player counts" to "recommended player counts" (JoyBots restored full recommended match sizing now that `"Level Teams"` exists).
2. **Click debounce (`~250ms`) in `CL_Vote_HandleClick()`:**
   - Track `last_click_ms` via `cls.realtime` (reset to `0` on `CL_Vote_OpenMenu()`), ignoring clicks within `250ms` of the prior accepted click so an accidental double-click on a top-level menu row cannot bleed through onto an overlapping button in the newly opened submenu (e.g., accidentally triggering `"Reset Bot Count (Default)"`).
3. **Searchable `"Add Specific Bot"` submenu (`VMENU_ADDBOT`):**
   - Add an `"Add Specific Bot"` row (with `>` arrow) inside `VMENU_BOTS` opening a searchable bot picker matching the Change Map live search/filter bar, Clear button, and scrollable list UX.
   - **Live JoyBots server wire contract (already implemented & verified in `gamex86.dll`):**
     - Client sends `cmd jb_botlist\n` when connected to a JoyBots server (with fallback scanning local `personas/*.jbp` if needed).
     - Server replies with `\x7fp vbl0` (begin/clear), batched `\x7fp vblb <slug>\t<display_name>\t<info>|...` lines, and `\x7fp vbl1` (end). Includes personas marked `auto_spawn = 0` (such as `socratez`) so players can still explicitly summon them.
     - Clicking a bot sends `cmd vote addbot <slug>\n`. JoyBots spawns the bot pinned and broadcasts `"<player> has requested adding bot +<name>. Please vote YES or NO"` (ensure `KP_Vote_ParseLegacyPrint` recognizes `"<player> has requested <action>. Please vote YES or NO"` too).
4. **Human-gated `sv_autorecord` (already applied in `deps/kingpin` & `deps/kpded2`):**
   - `SV_CountHumanClients()` + `SV_AutoRecordCheckHumans()` in `sv_ccmds.c` / `sv_user.c` / `sv_main.c` ensures automatic `serverrecord` only runs when `>= 1` real human player is connected (starts on human join, stops cleanly on last human leave; never records empty bot-only training matches).


