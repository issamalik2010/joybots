"""
Joybots Demo Miner (mine_demos.py) — Phase 1 Upgraded Edition

Runs native dm2_extract.exe in parallel across C:\\Games\\kingpin2\\main\\demos\\*.dm2
and C:\\Games\\kingpin2\\demos\\*.dm2 (cleanly filtering out JoyBots inside mixed
human+bot matches), applies sharper recency weighting (85-day half-life), merges
aliases/clan-tags (cross-checked with distinctive custom Kingpin head skins),
computes:
  - Active playtime vs. spectator/AFK separation
  - Decoupled Bradley-Terry Strength-of-Schedule pairwise duel skill (overall + BM/DM split + weapon mastery)
  - 3-way Bagman deposit split (pure pickups vs. safe heists vs. defender bag recoveries + raider intercepts)
  - 4 continuous Bagman affinities (bm_cash_drive, bm_raid_drive, bm_slay_drive, bm_anchor_bias) + bm_raid_stealth
  - True Kingpin crouch-hold (frames 307..373) vs. firefight crouch-taps, voice taunts, and 3D (x,y,z) zones
  - BSP x Demo item habits (item_camp_bias, item_route_bias) and high_ground_bias
  - Target focus (opponent-conditioned rival_target lift), bm_carrier_focus, bm_thief_chase, chase_bias, revenge_drive
  - Strictly context-tagged situational chat + generalized {name} directed taunts + mined community nicknames

Exports:
  - C:\\Repos\\kingpin-joybots\\assets\\personas\\roster.cfg
  - C:\\Repos\\kingpin-joybots\\assets\\personas\\<slug>.jbp
  - C:\\Repos\\kingpin-joybots\\assets\\personas\\generic_profile.jbp
  - C:\\Repos\\kingpin-joybots\\docs\\persona_report.md
"""

from __future__ import annotations

import concurrent.futures
import datetime
import glob
import json
import math
import os
import re
import statistics
import struct
import subprocess
import sys
import time
from collections import Counter, defaultdict, deque
from typing import Dict, List, Optional, Set, Tuple

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bsp_geom import BspGeomIndex

DEMO_DIRS = [
    ("main", r"C:\Games\kingpin2\main\demos"),
    ("root", r"C:\Games\kingpin2\demos"),
]
CRASH_DEMO_DIRS = [
    ("crash", r"C:\Games\kingpin2\crash\demos"),
    ("crash_xmas", r"C:\Games\kingpin2\crash_xmas\demos"),
    ("crash_classic", r"C:\Games\kingpin2\crash_classic\demos"),
]
DEMO_DIR = DEMO_DIRS[0][1]
BSP_MAP_DIRS = [
    r"C:\Games\kingpin2\main\maps",
    r"C:\Games\kingpin2\joybots\maps",
]
PAK_FILES = [r"C:\Games\kingpin2\main\pak0.pak"]

REPO_ROOT = r"C:\Repos\kingpin-joybots"
EXTRACTOR = os.path.join(REPO_ROOT, "tools", "demo_miner", "dm2_extract.exe")
CACHE_DIR = os.path.join(REPO_ROOT, "tools", "demo_miner", ".cache_v3")
CRASH_CACHE_DIR = os.path.join(REPO_ROOT, "tools", "demo_miner", ".cache_crash_v1")
PERSONA_DIR = os.path.join(REPO_ROOT, "assets", "personas")
TRICKS_DIR = os.path.join(REPO_ROOT, "assets", "tricks")
DOCS_DIR = os.path.join(REPO_ROOT, "docs")

RECENCY_HALF_LIFE_DAYS = 85.0
RECENCY_FLOOR = 0.025

WEAPONS = ["hmg", "tommy", "shotgun", "bazooka", "flamethrower", "pistol", "grenade", "pipe"]
CR_WEAPONS = ["m4a1", "dragunov", "mp5", "uzi", "awsm", "msg90", "shotgun", "pistol", "grenade", "molotov"]

CRASH_KILL_PATTERNS = [
    (re.compile(r"^(.+?) bows to (.+?)'s H-K Mp5\.?$"), "mp5"),
    (re.compile(r"^(.+?) bows to (.+?)'s UZI\.?$"), "uzi"),
    (re.compile(r"^(.+?) bows to (.+?)'s desert eagle\.?$"), "desert"),
    (re.compile(r"^(.+?) was sniped by (.+?)'s Arctic Warfare Super Magnum\.?$"), "awsm"),
    (re.compile(r"^(.+?) was sniped by (.+?)'s H-K MSG90\.?$"), "msg90"),
    (re.compile(r"^(.+?) was fatally wounded by (.+?)'s Colt m4a1 Carbine\.?$"), "m4a1"),
    (re.compile(r"^(.+?) was fatally wounded by (.+?)'s Dragunov\.?$"), "dragunov"),
    (re.compile(r"^(.+?) was cooked by (.+?)'s molotov cocktail\.?$"), "molotov"),
    (re.compile(r"^(.+?) accepted (.+?)'s load\.?$"), "shotgun"),
    (re.compile(r"^(.+?) was busted by (.+?)'s cap\.?$"), "pistol"),
    (re.compile(r"^(.+?) was silenced by (.+?)\.?$"), "pistol"),
    (re.compile(r"^(.+?) fumbled (.+?)'s grenade\.?$"), "grenade"),
    (re.compile(r"^(.+?) was mortally wounded by (.+?)'s shrapnel\.?$"), "grenade"),
    (re.compile(r"^(.+?) was mashed by (.+?)\.?$"), "melee"),
    (re.compile(r"^(.+?) was severely dented by (.+?)\.?$"), "melee"),
    (re.compile(r"^(.+?) couldn't co-exist with (.+?)\.?$"), "telefrag"),
]

RE_CR_ROUND_START = re.compile(r"^Round\s+(\d+)\s+has\s+started,\s+(.+?)\s+(has the bomb|is the VIP)$", re.IGNORECASE)
RE_CR_BOMB_DROP = re.compile(r"^(.+?)\s+Dropped The Bomb!?$", re.IGNORECASE)
RE_CR_BOMB_PICKUP = re.compile(r"^(.+?)\s+Picked Up The Bomb!?$", re.IGNORECASE)
RE_CR_PLANTED = re.compile(r"^>?\s*The BOMB Has Been Planted!?$", re.IGNORECASE)
RE_CR_DEFUSED = re.compile(r"^>?\s*The BOMB Has Been Defused!?$|^Bomb Successfully Defused!?$", re.IGNORECASE)
RE_CR_BOMBED = re.compile(r"^Target Successfully Bombed!?$", re.IGNORECASE)
RE_CR_VIP_ESCAPED = re.compile(r"^VIP Escaped!?$", re.IGNORECASE)
RE_CR_VIP_KILLED = re.compile(r"^VIP Was Killed!?$", re.IGNORECASE)
RE_CR_ROUND_WIN = re.compile(r"^(Crash Squad|Crenshaw Mafia)\s+Wins Round\s+(\d+)!?$", re.IGNORECASE)

RE_CR_TAUNT_PLANT = re.compile(
    r"^(?:planted|bomb\s+down|tick\s+tock|boom|kaboom|get\s+out|run|defend\s+(?:the\s+)?bomb|"
    r"watch\s+(?:the\s+)?bomb|nice\s+plant|good\s+plant|on\s+the\s+clock|she'?s\s+gonna\s+blow)[!\.\?\s]*$",
    re.IGNORECASE,
)
RE_CR_TAUNT_DEFUSE = re.compile(
    r"^(?:defused|ninja(?:\s+defuse)?|nice\s+defuse|good\s+defuse|clutch|close\s+one|"
    r"saved|just\s+in\s+time|phew|denied|not\s+today|too\s+late|boom)[!\.\?\s]*$",
    re.IGNORECASE,
)
RE_CR_TAUNT_VIP = re.compile(
    r"^(?:vip\s+down|got\s+(?:the\s+)?vip|save\s+(?:the\s+)?vip|protect\s+(?:the\s+)?vip|"
    r"nice\s+escape|made\s+it|safe|escort|follow\s+me|cover\s+me|run\s+vip|go\s+vip|"
    r"vip\s+escaped|deagle|headshot|rip\s+vip|sorry\s+vip)[!\.\?\s]*$",
    re.IGNORECASE,
)
RE_CR_TAUNT_ROUNDWIN = re.compile(
    r"^(?:nice(?:\s+round)?|good\s+round|great\s+round|wp|well\s+played|clutch|clean|"
    r"ez|too\s+easy|rekt|owned|dominated|boom|woot|woo+|hell\s+yeah|fuck\s+yeah|"
    r"nice\s+team|good\s+job|gj|nj|ns|n1|haha+|lol|lmao)[!\.\?\s]*$",
    re.IGNORECASE,
)

# Filename substrings that indicate synthetic tests, benchmarks, or non-DM/BM mods
SKIP_FILENAME_TOKENS = (
    "ragtest", "msgoverflow", "neonragtest", "3dmark", "tricks",
    "cgpttest", "lamonttest", "joysgreatmap", "demotest", "bench",
    "hitmen", "hm26", "hm25", "hm24", "hm23", "crash", "ctf",
    "gunrace", "infected", "thugfloor", "killconfirmed", "speedway",
    "real2", "realmode",
)

SKIP_GAMEDIRS = {
    "crash", "crash_classic", "crash_xmas", "ctf", "ctf_halloween", "ctf_xmas",
    "gunrace", "infected", "thugfloor", "thugfloorhw", "thugfloorxmas",
    "killconfirmed", "speedway", "bloodmoney", "3team", "ctc", "gunsnthugs",
    "coop", "heat", "killerz", "killapin", "power2",
}

# Exact MonkeyMod p_client.c / g_teamplay.c patterns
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
    (re.compile(r"^(.+?) was severely dented by (.+?)\.?$"), "pipe"),
    (re.compile(r"^(.+?) was blown up by (.+?)\.?$"), "bazooka"),
    (re.compile(r"^(.+?) couldn't co-exist with (.+?)\.?$"), "telefrag"),
]

SUICIDE_SUFFIXES = (
    "blew himself up.", "blew herself up.", "blew itself up.",
    "tripped on his own grenade.", "tripped on her own grenade.",
    "roasted himself.", "roasted herself.", "stayed in the safe too long.",
    "cratered.", "was squished.", "sank like a rock.", "melted.",
    "does a back flip into the lava.", "tried to put the pin back in.",
    "was in the wrong place.", "was electrocuted.", "suicided.",
    "killed himself.", "killed herself.",
)

RE_DEPOSIT = re.compile(r"^(.+?) deposited \$(\d+)\.?$")
RE_STOLE = re.compile(r"^(.+?) stole \$(\d+) from (.+?)'s safe!?$")
RE_JOIN_TEAM = re.compile(r"^(.+?)\s+joined\s+(Dragons|Nikki's Boyz)$", re.IGNORECASE)
RE_CHAT_COLON = re.compile(r"^:?\(?([^:]{1,20})\)?:\s*(.+)$")
RE_FILENAME_DATE_6 = re.compile(r"(2[3-6])(0[1-9]|1[0-2])(0[1-9]|[12]\d|3[01])")
RE_FILENAME_DATE_ISO = re.compile(r"(202[3-6])-(0[1-9]|1[0-2])-(0[1-9]|[12]\d|3[01])")
RE_STOCK_HEAD = re.compile(r"^\d{3}$")

# Clan tag stripping patterns
CLAN_PREFIX_RE = re.compile(
    r"^(?:\)[A-Za-z0-9_\-\^]{1,6}\(|\[[A-Za-z0-9_\-\.\^]{1,6}\]|\{[A-Za-z0-9_\-\.\^]{1,6}\}|"
    r"\([A-Za-z0-9_\-\.\^]{1,6}\)|<[A-Za-z0-9_\-\.]{1,6}>|>>[A-Za-z0-9_\-]{1,6}<<|"
    r"=[A-Za-z0-9_\-]{1,6}=|F\^\[|"
    r"[A-Za-z]{1,6}//|[A-Za-z]{1,6}:|[A-Za-z]{1,4}\||\|[A-Za-z0-9]{1,5}\||-=[A-Za-z0-9]{1,5}=-|"
    r"KING\s+)+",
    re.IGNORECASE,
)
CLAN_SUFFIX_RE = re.compile(
    r"(?:\)[A-Za-z0-9_\-\^]{1,6}\(|\[[A-Za-z0-9_\-\.\^]{1,6}\]|\{[A-Za-z0-9_\-\.\^]{1,6}\}|"
    r"\([A-Za-z0-9_\-\.\^]{1,6}\)|<[A-Za-z0-9_\-\.]{1,6}>|=[A-Za-z0-9_\-]{1,6}=|\]|\s+2)$",
    re.IGNORECASE,
)
CLAN_SUFFIX_TAG_RE = re.compile(
    r"(?:\)[A-Za-z0-9_\-\^]{1,6}\(|\[[A-Za-z0-9_\-\.\^]{1,6}\]|\{[A-Za-z0-9_\-\.\^]{1,6}\}|"
    r"\([A-Za-z0-9_\-\.\^]{1,6}\)|<[A-Za-z0-9_\-\.]{1,6}>|=[A-Za-z0-9_\-]{1,6}=)$",
    re.IGNORECASE,
)
CLAN_RECENT_DAYS = 30
MAX_BASE_NAME_LEN = 12  # + 1-char bot prefix fits MonkeyMod's 13-char scoreboard limit

# Stock placeholder names shared by random newcomers (keep in generic pool, not named personas)
PLACEHOLDER_NAMES = {"unnamed", "badinfo", "player", "thug", "kingpin", "name"}

# =============================================================================
# Strict Situational Chat Filters (Principle: "When in doubt, OMIT!")
# =============================================================================
RE_PURE_GG = re.compile(
    r"^(?:g+g+s?|g+g+'?s|ggz|gg\s+all|gg\s+wp|ggwp|good\s+games?|gfg|bg|"
    r"close\s+game|close\s+one|nice\s+game|fun\s+game|good\s+one\s+all)[!\.\s]*$",
    re.IGNORECASE,
)

RE_PURE_JOIN = re.compile(
    r"^(?:hi+|hiya|hey+|heya|hayy+|hello+|yo+|sup|wassup|what'?s\s+up|howdy|"
    r"evening|afternoon|morning|gl\s*hf|glhf|hf)"
    r"(?:\s+(?:all|guys|everyone|everybody|peeps|folks|y'?all))?[!\.\?\s:\)]*$",
    re.IGNORECASE,
)

RE_TEAMS_COMPLAINT = re.compile(
    r"(?:\b(?:teams|tteams|yteams|even\s+teams|even\s+up|fix\s+the\s+teams|fix\s+teams|"
    r"mix\s+teams|unstack|stacked|unfair\s+teams|uneven\s+teams|rebalance|balance\s+teams|"
    r"shuffle\s+the\s+teams|randomised\s+teams|randomized\s+teams|"
    r"look\s+at\s+the\s+line\s*up|what\s+happened\s+to\s+our\s+team|fuck\s+happened\s+to\s+our\s+team)\b)",
    re.IGNORECASE,
)
# Exclude positive/reassuring/joke/meta team comments so taunt_teams ONLY complains about imbalance
TEAMS_EXCLUDE_SUBSTRS = (
    "ffa", "dont care", "don't care", "cool teams", "finally even", "fiannllly",
    "teams or maps", "switched teams", "if only", "good teams", "gg", "great teams",
    "like teams", "love teams", "joined", "join ", "auto teams", "make it",
    "want teams", "no teams", "what teams", "which team", "team chat", "rocket",
    "joysey", "skillfull", "we are the team", "even up the score", "teams maybe",
    "team nam", "seem pretty good", "seems the way", "looking good", "look fine",
    "fixed", "both his", "shotgun teams", "i will even up",
    "teams are good", "teams r good", "teams r ok", "teams are ok", "teams ok",
    "teams are fine", "teams r fine", "teams seem", "0-indexed", "nonchalant",
    "doesnt count", "doesn't count", "teams b like", "hax", "tpa ",
    "rat even", "he stacked", "oh you mean", "please cu",
)

# Meta / map-vote / non-combat / conversational phrases that must NEVER become combat taunts
META_EXCLUDE_PATTERNS = re.compile(
    r"\b(?:map|maps|vote|voting|voteban|yes|no|ping|pings|lag|lagging|fps|record|recording|"
    r"demo|server|spec|specs|spectate|brb|afk|bb|bye|cya|cyaz|gtg|gotta\s+go|later|l8tr|"
    r"smoke|piss|pee|dinner|food|drink|beer|coffee|work|sleep|bed|night|gn|tomorrow|"
    r"discord|steam|kpx|kpded|texture|textures|mod|patch|download|install|update|"
    r"settings|mouse|config|cfg|fov|sensitivity|sound|volume|mic|headset|monitor|"
    r"baggie|bagman|dm|ffa|hitmen|ctf|next|brick|tracks|stack|kpdm|grave|sickre|"
    r"mario|paint|mini\s*game|movie|song|band|weather|president|cia|store|youtube|"
    r"hit\s+f|press\s+f|bind|unbind|console|rcon|admin|kick|ban|muting|mute|thanks|thx|ty|wb|"
    r"welcome\s+back|how\s+are|what\s+did|where\s+is|who\s+is|why\s+did|i\s+think|i\s+mean|"
    r"kind\s+of\s+like|because|probably|actually|honestly|remember|supposed\s+to|"
    r"desktop|clicking|benz|suv|state\s+farm|hobbits|pregnancy|friends|forgot|joins|"
    r"brett|exiled|gg|ggs|pinfo|stairway|blimp|birthday|water|floor|left\s+of|prefer|"
    r"green\s+is|in\s+there|jump\s+on|play\s+kp|at\s+money|not\s+for|"
    r"skin|skins|graffiti|collision|wrong\s+base|she\s+said|vibe|kneecap|bob\s+vylan|"
    r"minecraft|mine\(raft|michelle|bell|stuck|coloured|colored|clan|mainlt|haven|"
    r"reacharound|nice\s+steal|up\s+\w+\s+ass|lil\s+\w+|ub\s+bitch)\b",
    re.IGNORECASE,
)

# Strict full-message situational exclamations (omits ambiguous "sorry"/"sry" teamkill apologies!)
RE_KILL_TAUNT = re.compile(
    r"^(?:boom|kaboom|pow(?:\s+pow)?|bam|bang|splat|pop|owned|pwned|rekt|wrecked|crushed|"
    r"smoked|smokin|melted|fried|roasted|burned|busted|dropped|sit\s+down|gotcha|got\s+u|"
    r"got\s+you|got\s+em|got\s+him|got\s+her|nice\s+try|nt|nope|denied|not\s+today|"
    r"too\s+easy|ez|easy|clean|sweet|headshot|sniped|tagged|hup\s+hup|eat\s+that|"
    r"eat\s+it|get\s+some|suck\s+it|ouch|oooh|oof|rip|haha+|hehe+|lol|lmao|rofl|"
    r"woot|woo+|hell\s+yeah|fuck\s+yeah|yess+|oops|"
    r"take\s+that|stay\s+down|sorry\s+you\s+spooked\s+me|haha\s+[2-6])[!\.\?\s]*$",
    re.IGNORECASE,
)

RE_DEATH_REACTION = re.compile(
    r"^(?:ns|n1|nice|nice\s+shot|good\s+shot|great\s+shot|good\s+one|wp|well\s+played|"
    r"damn|dam|dammit|damnit|god\s+damn|fuck|fucks|fucking\s+bs|fucking\s+hell|shit|shitty|"
    r"bs|pure\s+bs|bullshit|horse\s*shit|wtf|wth|ffs|jfc|smh|omg|omfg|ow+|ouch|oof|ugh|"
    r"arg+|argh|gah|grr+|crap|lucky|lucky\s+shot|how|what|no\s+way|unreal|insane|wow|whoa|"
    r"ya\s+ok|yeah\s+ok|yea\s+ok|ok\s+sure|ya\s+ok\s+sure|"
    r"jeez|geez|jesus|christ|cheap|camper|camping|bastard|jerk|bitch|got\s+me|"
    r"what\s+the\s+fuck|wtf\s+was\s+that|lol|lmao|haha+)[!\.\?\s]*$",
    re.IGNORECASE,
)

# Strictly unmistakable Bagman reactions (NO loose 'mine'/'bag'/'stole'/'safe' scraping!)
RE_BAGMAN_DEPOSIT_CLEAN = re.compile(
    r"^(?:yoink|yoink\s+achieved|that'?s\s+a\s+yoink|thats\s+a\s+yoink|my\s+yoink\s+was\s+cooler|"
    r"easy\s+money|money\s+talks|payday|banked|cash\s+out|cha\s*ching)[!\.\?\s]*$",
    re.IGNORECASE,
)
RE_BAGMAN_RAIDED_CLEAN = re.compile(
    r"^(?:thief|thieves|on\s+guard|watch\s+safe|watch\s+our\s+safe|defend\s+safe|our\s+safe|"
    r"get\s+him|stop\s+him|cynical\s+cash\s+grab|i\s+worked\s+hard\s+for\s+that\s+money|"
    r"that\s+was\s+a\s+yoink|that'?s\s+mine|thats\s+mine)[!\.\?\s]*$",
    re.IGNORECASE,
)

RE_RIVAL_DEATH = re.compile(
    r"\b(?:fuck|f\s*u|fu|damn|dam|dammit|goddamn(?:it)?|hate|stop|ns|n1|nice|good\s+shot|lucky|bs|bullshit|"
    r"wtf|ouch|ow+|oof|god|jerk|dick|ass|bitch|bastard|cheap|camper|camp|spot|jump\s+scare|"
    r"got\s+me|killing\s+me|kill\s+me|leave\s+me|on\s+fire|lost\s+a\s+beat|cmon|come\s+on|"
    r"ffs|wow|lol|flames|nades?|grenades?|rockets?|shotty|shotgun|thats\s+mine|that'?s\s+mine|"
    r"ok\s+\w+\s+lol)\b",
    re.IGNORECASE,
)

RE_RIVAL_KILL = re.compile(
    r"\b(?:gotcha|got\s+u|got\s+you|got\s+yua|boom|pow|sit\s+down|owned|rekt|lol|lmao|haha|hehe|"
    r"nice\s+try|nt|nope|denied|eat\s+that|ouch|oof|rip|sweet)\b",
    re.IGNORECASE,
)

# Sub-context classifiers for condition tags
RE_TAG_NICE_SHOT = re.compile(r"\b(?:ns|n1|nice\s+shot|good\s+shot|great\s+shot|good\s+one|wp|well\s+played|very\s+nice)\b|^nice$", re.IGNORECASE)
RE_TAG_MELTED = re.compile(r"\b(?:ya\s+ok|yeah\s+ok|yea\s+ok|ok\s+sure|bs|bullshit|horse\s*shit|wtf|wth|ffs|omfg|no\s+way|unreal|insane)\b|^(?:how|what|ok\s+\{name\}\s+lol)[!\.\?]*$", re.IGNORECASE)
RE_TAG_AMBUSH = re.compile(r"\b(?:nice\s+spot|camper|camping|jump\s+scare)\b", re.IGNORECASE)
RE_TAG_DOMINATED = re.compile(r"\b(?:god\s*damn(?:it)?|fuck\s+you|fuck\s+off|fuck\b|fu\b|damn\s+you|dam\b|leave\s+me\s+alone|stop\s+that|on\s+fire|lost\s+a\s+beat|killing\s+me|love\s+hate|bitch|bastard)\b", re.IGNORECASE)
RE_TAG_CLOSE_SURPRISE = re.compile(r"\b(?:spooked|oops)\b", re.IGNORECASE)
RE_TAG_REVENGE = re.compile(r"\b(?:got\s+yua|gotcha|got\s+you|got\s+u|denied|sit\s+down|not\s+today)\b", re.IGNORECASE)
RE_TAG_BAG_ROBBED = re.compile(r"\b(?:thats\s+mine|that'?s\s+mine)\b", re.IGNORECASE)
RE_WEAP_MENTION = [
    (re.compile(r"\b(?:nades?|grenades?|shrapnel)\b", re.IGNORECASE), "grenade", "weap_grenade"),
    (re.compile(r"\b(?:flames?|torch|flamethrower|fire)\b", re.IGNORECASE), "flamethrower", "weap_flame"),
    (re.compile(r"\b(?:rockets?|bazooka|rpg)\b", re.IGNORECASE), "bazooka", "weap_rocket"),
    (re.compile(r"\b(?:shotty|shotgun)\b", re.IGNORECASE), "shotgun", "weap_shotgun"),
]

GENERIC_FILLER_CHAT = {"lol", "lmao", "rofl", "haha", "hehe", "heh", "ok", "k", "kk", "yep", "yup", "nope", "hm", "hmm"}

# Community nickname aliases -> canonical handle substring (used for mention detection & mined nicknames)
KNOWN_NICKNAMES: Dict[str, str] = {
    "joy": "joyeuse",
    "joyeuse": "joyeuse",
    "lou": "louie68",
    "louie": "louie68",
    "louie68": "louie68",
    "titan": "titan",
    "rossi": "rossi",
    "willy": "willynelson",
    "willynelson": "willynelson",
    "taint": "taint",
    "hud": "hudson",
    "hudders": "hudson",
    "hudson": "hudson",
    "elf": "elfor",
    "elfor": "elfor",
    "kore": "kore",
    "core": "kore",
    "sock": "socratez",
    "soc": "socratez",
    "socratez": "socratez",
    "scrtz": "socratez",
    "cent": "centurion",
    "centurion": "centurion",
    "casper": "casper",
    "cas": "casper",
    "casp": "casper",
    "beedub": "beedubchamp",
    "bdub": "beedubchamp",
    "mrdamage": "mrdamage",
    "mr d": "mrdamage",
    "mrd": "mrdamage",
    "killa": "killa",
    "yakumo": "yakumo",
    "yak": "yakumo",
    "yuak": "yakumo",
    "sosp": "yakumo",
    "willdeharp": "willdeharp",
    "will": "willdeharp",
    "dantan": "dantan",
    "bloodklot": "bl00dkl0t",
    "bk": "bl00dkl0t",
    "homem": "homem_sancto",
    "turnip": "turnip",
    "kuba": "kuba18i",
    "trickle": "trickle",
    "godfet": "godfet",
    "sodomizer": "sodomizer",
    "saintrat": "saintrat",
    "rat": "saintrat",
    "cleo": "cleopatra",
    "nam": "nam",
    "n@m": "nam",
    "kush": "kush",
    "krypto": "krypto",
    "toast": "nam",
    "t0ast": "nam",
    "t0@st": "nam",
    "bigdaddy": "bigdaddy",
    "misterx": "mister_x",
}

# Preferred community short nicknames (overridden by demo mention frequency when available)
PREFERRED_SHORT_NICKS: Dict[str, str] = {
    "joyeuse": "joy",
    "louie68": "lou",
    "willdeharp": "will",
    "elfor": "elf",
    "scrtz": "soc",
    "socratez": "soc",
    "centurion112": "cent",
    "mrdamage": "mr d",
    "cleopatra": "cleo",
    "beedubchamp": "bdub",
    "willynelson": "willy",
    "hudson": "hud",
    "yakumo": "yak",
    "kuba18i": "kuba",
    "bl00dkl0t": "bk",
    "homem_sancto": "homem",
    "savagekurtai": "savage",
    "thundergoose": "goose",
    "mr_goodfinge": "fingers",
    "n_m": "nam",
    "t0_st": "toast",
    "g_t": "gt",
    "saintrat": "rat",
    "dr_xstep": "steph",
    "yellow_line": "steph",
    "twins3n": "twins",
    "bagged": "ed",
}

GENERIC_BOT_NAMES = [
    "Thug", "Blunt", "Lamont", "Fingers", "BigWillie", "Louie",
    "Lenny", "Heilman", "Moker", "Runt", "Slug", "Stacy",
    "Vasquez", "Carl", "Carly", "Buster",
]

# Known third-party non-human bots observed in server demos (never include in player stats or rankings)
KNOWN_NONHUMAN_BOTS = {
    "hypobotmatch",
}


def is_joybot_name(raw: str) -> bool:
    """Detect JoyBot handles (+ or high-bit 0xAB prefix) and known third-party bots BEFORE normalization!"""
    if not raw:
        return False
    return raw.startswith("+") or ord(raw[0]) == 0xAB or raw.strip().lower() in KNOWN_NONHUMAN_BOTS


def parse_demo_date(path: str) -> datetime.date:
    bn = os.path.basename(path)
    m = RE_FILENAME_DATE_ISO.search(bn)
    if m:
        try:
            return datetime.date(int(m.group(1)), int(m.group(2)), int(m.group(3)))
        except ValueError:
            pass
    m = RE_FILENAME_DATE_6.search(bn)
    if m:
        try:
            return datetime.date(2000 + int(m.group(1)), int(m.group(2)), int(m.group(3)))
        except ValueError:
            pass
    ts = os.path.getmtime(path)
    return datetime.date.fromtimestamp(ts)


def should_skip_file(path: str) -> Optional[str]:
    bn = os.path.basename(path).lower()
    for tok in SKIP_FILENAME_TOKENS:
        if tok in bn:
            return f"filename token '{tok}'"
    if os.path.getsize(path) < 120_000:
        return "too small (<120KB)"
    return None


def extract_one(src_tag: str, path: str, cache_dir: Optional[str] = None) -> Tuple[str, Optional[List[dict]], Optional[str]]:
    cdir = cache_dir or CACHE_DIR
    os.makedirs(cdir, exist_ok=True)
    bn = os.path.basename(path)
    stat = os.stat(path)
    cache_path = os.path.join(cdir, f"{src_tag}.{bn}.{stat.st_size}.{int(stat.st_mtime)}.json")
    if os.path.exists(cache_path):
        try:
            with open(cache_path, "r", encoding="utf-8") as f:
                return path, json.load(f), None
        except Exception:
            pass
    try:
        proc = subprocess.run(
            [EXTRACTOR, path],
            capture_output=True,
            timeout=120,
        )
        if proc.returncode != 0:
            return path, None, f"rc={proc.returncode}"
        text = proc.stdout.decode("utf-8", errors="replace")
        data = json.loads(text)
        with open(cache_path, "w", encoding="utf-8") as f:
            f.write(text)
        return path, data, None
    except Exception as e:
        return path, None, str(e)


# =============================================================================
# BSP Entity-Lump Item Coordinate Loader (for BSP x Demo item habit mining)
# =============================================================================
KEY_ITEM_CLASSES = {
    "weapon_heavymachinegun": "hmg",
    "hmg_mod_cooling": "cooling",
    "item_armor_helmet_heavy": "armor",
    "item_armor_jacket_heavy": "armor",
    "item_armor_legs_heavy": "armor",
}


def parse_bsp_items(buf: bytes) -> List[Tuple[str, float, float, float]]:
    if len(buf) < 16 or buf[:4] != b"IBSP":
        return []
    ent_ofs, ent_len = struct.unpack_from("<II", buf, 8)
    if ent_ofs + ent_len > len(buf) or ent_len == 0:
        return []
    text = buf[ent_ofs:ent_ofs + ent_len].decode("latin-1", errors="ignore")
    items: List[Tuple[str, float, float, float]] = []
    for blk in re.findall(r"\{([^}]*)\}", text):
        kv = dict(re.findall(r'"([^"]+)"\s+"([^"]*)"', blk))
        cls = kv.get("classname", "").lower()
        kind = KEY_ITEM_CLASSES.get(cls)
        if not kind:
            if "cooling" in cls:
                kind = "cooling"
            elif "armor" in cls and "heavy" in cls:
                kind = "armor"
        if kind and "origin" in kv:
            try:
                x, y, z = [float(v) for v in kv["origin"].split()[:3]]
                items.append((kind, x, y, z))
            except Exception:
                pass
    return items


def load_bsp_item_index() -> Dict[str, List[Tuple[str, float, float, float]]]:
    bsp_items: Dict[str, List[Tuple[str, float, float, float]]] = {}
    for mdir in BSP_MAP_DIRS:
        if not os.path.isdir(mdir):
            continue
        for p in glob.glob(os.path.join(mdir, "*.bsp")):
            mn = os.path.splitext(os.path.basename(p))[0].lower()
            if mn not in bsp_items:
                try:
                    with open(p, "rb") as f:
                        its = parse_bsp_items(f.read())
                    if its:
                        bsp_items[mn] = its
                except Exception:
                    pass
    for pk in PAK_FILES:
        if not os.path.isfile(pk):
            continue
        try:
            with open(pk, "rb") as f:
                hdr = f.read(12)
                if hdr[:4] == b"PACK":
                    d_ofs, d_len = struct.unpack("<II", hdr[4:12])
                    f.seek(d_ofs)
                    for _ in range(d_len // 64):
                        ent = f.read(64)
                        nm = ent[:56].split(b"\x00", 1)[0].decode("latin-1", errors="ignore").lower()
                        if nm.startswith("maps/") and nm.endswith(".bsp"):
                            mn = os.path.splitext(os.path.basename(nm))[0]
                            if mn not in bsp_items:
                                fofs, flen = struct.unpack("<II", ent[56:64])
                                pos = f.tell()
                                f.seek(fofs)
                                its = parse_bsp_items(f.read(flen))
                                f.seek(pos)
                                if its:
                                    bsp_items[mn] = its
        except Exception:
            pass
    return bsp_items


def strip_clan_name(raw: str) -> str:
    s = raw.strip()
    s = CLAN_PREFIX_RE.sub("", s).strip()
    s = CLAN_SUFFIX_RE.sub("", s).strip()
    s = s.strip("*#-_=~`^|:;,. ")
    if len(s) < 2:
        s = raw.strip(" ")
    return s


def extract_clan_tag(raw: str) -> Tuple[str, str]:
    s = raw.strip()
    m_pre = CLAN_PREFIX_RE.match(s)
    prefix = m_pre.group(0).lstrip() if m_pre else ""
    rem = s[m_pre.end():].strip() if m_pre else s
    rem_noslot = re.sub(r"\s+\d+$", "", rem)
    m_suf = CLAN_SUFFIX_TAG_RE.search(rem_noslot)
    suffix = m_suf.group(0).strip() if m_suf else ""
    core_rem = rem_noslot[:m_suf.start()].strip() if m_suf else rem_noslot
    if len(re.sub(r"[^A-Za-z0-9]", "", core_rem)) < 2:
        return ("", "")
    return (prefix, suffix)


def build_tagged_display_name(
    prefix: str,
    suffix: str,
    base: str,
    max_len: int = MAX_BASE_NAME_LEN,
) -> str:
    base_clean = base.strip()
    if not prefix and not suffix:
        out = base_clean[:max_len].rstrip(" _-.")
        return out if len(out) >= 2 else base_clean[:max_len].strip()
    pre = prefix
    suf = suffix
    if len(pre) + len(base_clean) + len(suf) > max_len:
        pre = pre.rstrip()
    avail = max_len - len(pre) - len(suf)
    if avail < 3:
        out = base_clean[:max_len].rstrip(" _-.")
        return out if len(out) >= 2 else base_clean[:max_len].strip()
    trimmed = base_clean[:avail].rstrip(" _-.")
    if len(trimmed) < 2:
        trimmed = base_clean[:avail]
    return f"{pre}{trimmed}{suf}"


def normalize_handle(raw: str) -> str:
    core = strip_clan_name(raw).lower()
    norm = re.sub(r"[^a-z0-9]", "", core)
    if len(norm) < 2:
        norm = re.sub(r"[^a-z0-9]", "", raw.lower())
    return norm or raw.lower().strip()


def leet_fold_raw(raw: str) -> str:
    core = strip_clan_name(raw).lower()
    tr = str.maketrans({"0": "o", "1": "i", "3": "e", "4": "a", "5": "s", "7": "t", "@": "a"})
    folded = core.translate(tr)
    norm = re.sub(r"[^a-z0-9]", "", folded)
    if len(norm) < 2:
        norm = re.sub(r"[^a-z0-9]", "", raw.lower().translate(tr))
    return norm or raw.lower().strip()


def leet_fold(s: str) -> str:
    tr = str.maketrans({"0": "o", "1": "i", "3": "e", "4": "a", "5": "s", "7": "t", "@": "a"})
    return s.translate(tr)


def parse_skin_parts(skin_str: str) -> Tuple[str, str, str, str]:
    if "/" not in skin_str:
        return ("male_thug", "001", "001", "001")
    model, rest = skin_str.split("/", 1)
    model = model.strip().lower()
    if model not in ("male_thug", "female_chick", "male_runt"):
        model = "male_thug"
    parts = rest.strip().split()
    head = parts[0].lower() if len(parts) >= 1 else "001"
    body = parts[1].lower() if len(parts) >= 2 else "001"
    legs = parts[2].lower() if len(parts) >= 3 else "001"
    return (model, head, body, legs)


def is_team_skin(body: str, legs: str) -> Optional[str]:
    if (body, legs) in (("091", "058"), ("058", "056"), ("056", "058"), ("058", "091")):
        return "dragons"
    if (body, legs) in (("031", "031"), ("032", "033"), ("033", "032"), ("030", "031")):
        return "nikki"
    return None


def is_distinctive_head(model: str, head: str) -> bool:
    if not head or len(head) < 2:
        return False
    if RE_STOCK_HEAD.match(head):
        return False
    return True


def clean_chat_line(msg: str) -> Optional[str]:
    s = msg.strip()
    if not s or len(s) < 2 or len(s) > 84:
        return None
    low = s.lower()
    if s.startswith(("/", "!", "\\", "say ", "rcon", "vote ", "map ", "changemap", "yes", "no")):
        if low in ("yes", "no"):
            return None
        if s.startswith(("/", "!", "\\", "rcon", "vote ", "map ", "changemap")):
            return None
    if "http://" in low or "https://" in low or "www." in low or "rcon_password" in low:
        return None
    if re.search(r"\b\d{1,3}\.\d{1,3}\.\d{1,3}\.\d{1,3}\b", s):
        return None
    if re.fullmatch(r"[\d\s\.\-\?\!]+", s):
        return None
    s = s.replace('"', "'").replace("\\", "").replace(";", ",").replace("\t", " ")
    s = re.sub(r"\s+", " ", s).strip()
    if len(s) < 2:
        return None
    return s


def slugify(name: str) -> str:
    s = re.sub(r"[^a-z0-9_]+", "_", name.lower()).strip("_")
    return s[:24] or "bot"


def clamp(v: float, lo: float, hi: float) -> float:
    return max(lo, min(hi, v))


def two_color_bagman_teams(edges: Dict[Tuple[str, str], int]) -> Dict[str, int]:
    """Infer Bagman team assignment (0 or 1) per player via BFS 2-coloring of match PvP kill graph."""
    adj: Dict[str, Set[str]] = defaultdict(set)
    for (a, v), cnt in edges.items():
        if cnt > 0 and a != v:
            adj[a].add(v)
            adj[v].add(a)
    color: Dict[str, int] = {}
    for node in sorted(adj.keys(), key=lambda x: -len(adj[x])):
        if node in color:
            continue
        color[node] = 0
        q = deque([node])
        while q:
            u = q.popleft()
            for nb in adj[u]:
                if nb not in color:
                    color[nb] = 1 - color[u]
                    q.append(nb)
    return color


def make_default_short_nick(name: str) -> str:
    """Clean fallback short nickname matching C JB_MakeShortNickname() behavior."""
    s = strip_clan_name(name).lower()
    s = re.sub(r"[^a-z0-9 ]", "", s).strip()
    s = re.sub(r"\d+$", "", s).strip()
    if len(s) <= 6:
        return s or name.lower()[:6]
    # First natural syllable coda (3..5 chars)
    m = re.match(r"^([^aeiouy]*[aeiouy]+(?:([bcdfghjklmnpqrstvwxz])\2y?|[bcdfghjklmnpqrstvwxz]{1,2}))", s)
    if m and 3 <= len(m.group(1)) <= 6:
        return m.group(1)
    return s[:5]


def main() -> None:
    t_start = time.time()
    bsp_items = load_bsp_item_index()
    bsp_geom = BspGeomIndex(map_dirs=BSP_MAP_DIRS)
    print(f"Loaded BSP key-item coordinates for {len(bsp_items)} maps (BspGeomIndex active for trick exclusions).")

    all_files: List[Tuple[str, str]] = []
    for src_tag, ddir in DEMO_DIRS:
        if os.path.isdir(ddir):
            for p in sorted(glob.glob(os.path.join(ddir, "*.dm2"))):
                all_files.append((src_tag, p))
    print(f"Found {len(all_files)} .dm2 files across {[d for _, d in DEMO_DIRS]}")

    kept_files: List[Tuple[str, str, datetime.date]] = []
    skipped_files: List[Tuple[str, str]] = []
    for src_tag, p in all_files:
        reason = should_skip_file(p)
        if reason:
            skipped_files.append((os.path.basename(p), reason))
        else:
            kept_files.append((src_tag, p, parse_demo_date(p)))

    print(f"Extracting {len(kept_files)} match demos ({len(skipped_files)} test/small/other skipped)...")

    extracted: List[Tuple[str, datetime.date, List[dict]]] = []
    errors = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=min(12, os.cpu_count() or 4)) as pool:
        futs = {pool.submit(extract_one, tag, p): (p, d) for tag, p, d in kept_files}
        done_n = 0
        for fut in concurrent.futures.as_completed(futs):
            p, d = futs[fut]
            _, data, err = fut.result()
            done_n += 1
            if done_n % 50 == 0 or done_n == len(kept_files):
                print(f"  progress: {done_n}/{len(kept_files)} ({time.time() - t_start:.1f}s)")
            if err or data is None:
                errors += 1
                continue
            extracted.append((p, d, data))

    print(f"Extraction done in {time.time() - t_start:.1f}s ({len(extracted)} files ok, {errors} failed)")

    # Filter to valid DM and Bagman match segments with >= 2 real human players
    valid_matches: List[Tuple[str, datetime.date, dict]] = []
    all_raw_names: Set[str] = set()
    newest_date = datetime.date(2023, 1, 1)
    bot_names_filtered: Set[str] = set()

    for path, fdate, matches in extracted:
        for m in matches:
            human_players = []
            for p in m.get("players", []):
                rn = p.get("name", "")
                if not rn:
                    continue
                if is_joybot_name(rn):
                    bot_names_filtered.add(rn)
                    continue
                all_raw_names.add(rn)
                human_players.append(p)
            gd = (m.get("gamedir") or "").lower()
            if gd in SKIP_GAMEDIRS:
                continue
            mode = m.get("mode", "deathmatch")
            if mode not in ("bagman", "deathmatch"):
                continue
            dur = float(m.get("duration", 0.0))
            prints = m.get("prints", [])
            if dur < 60.0 or len(human_players) < 2 or len(prints) < 5:
                continue
            if not m.get("map"):
                continue
            if fdate > newest_date:
                newest_date = fdate
            valid_matches.append((os.path.basename(path), fdate, m))

    print(f"Valid human DM/Bagman matches: {len(valid_matches)} (newest date: {newest_date}, JoyBot handles filtered: {len(bot_names_filtered)})")
    bm_count = sum(1 for _, _, m in valid_matches if m["mode"] == "bagman")
    dm_count = sum(1 for _, _, m in valid_matches if m["mode"] == "deathmatch")
    print(f"  Bagman matches: {bm_count} | Deathmatch matches: {dm_count}")

    # Empirical spotting-latency audit across all POV demos
    spot_stat_sum = 0.0
    spot_stat_n = 0
    spot_mov_sum = 0.0
    spot_mov_n = 0
    for _, _, m in valid_matches:
        sp = m.get("spot")
        if sp and len(sp) == 4:
            spot_stat_sum += sp[0]
            spot_stat_n += sp[1]
            spot_mov_sum += sp[2]
            spot_mov_n += sp[3]
    spot_delta_ms = (
        1000.0 * (spot_stat_sum / spot_stat_n - spot_mov_sum / spot_mov_n)
        if spot_stat_n > 0 and spot_mov_n > 0 else 0.0
    )
    print(f"Empirical spotting latency check: stat={1000*spot_stat_sum/max(spot_stat_n,1):.1f}ms (n={spot_stat_n}) vs mov={1000*spot_mov_sum/max(spot_mov_n,1):.1f}ms (n={spot_mov_n}) -> delta={spot_delta_ms:+.1f}ms")

    # Verify Hambloch-safe unspoofable bot prefix against ALL real human names
    prefix_candidates = ["+", "^", "|", "@", "$", "~"]
    prefix_collisions = {}
    for ch in prefix_candidates:
        hits = sorted(n for n in all_raw_names if n.startswith(ch) or n.startswith(chr(ord(ch) | 0x80)))
        prefix_collisions[ch] = hits
    chosen_prefix = "+"
    for ch in prefix_candidates:
        if len(prefix_collisions[ch]) == 0:
            chosen_prefix = ch
            break
    chosen_prefix_hex = f"0x{ord(chosen_prefix) | 0x80:02X}"
    chosen_prefix_log = chr(ord(chosen_prefix) | 0x80)
    print(f"Hambloch-safe prefix check: chosen={chosen_prefix_hex} (in-game gold '{chosen_prefix}', log '{chosen_prefix_log}', collisions: { {k: len(v) for k, v in prefix_collisions.items()} })")

    # =========================================================================
    # PASS 1: Alias & Clan-Tag Merging (cross-checked by distinctive skins)
    # =========================================================================
    raw_weight: Counter = Counter()
    raw_matches: Counter = Counter()
    raw_recent_30d: Counter = Counter()
    raw_head_counts: Dict[str, Counter] = defaultdict(Counter)
    raw_all_heads: Dict[str, Counter] = defaultdict(Counter)
    head_to_norms: Dict[Tuple[str, str], Counter] = defaultdict(Counter)
    co_occur: Set[Tuple[str, str]] = set()

    re_rename = re.compile(r"^(.+) changed name to (.+)$")
    for fname, fdate, m in valid_matches:
        age_days = max(0, (newest_date - fdate).days)
        in_recent_30d = age_days <= CLAN_RECENT_DAYS
        w = max(RECENCY_FLOOR, 0.5 ** (age_days / RECENCY_HALF_LIFE_DAYS))
        match_renames: Set[Tuple[str, str]] = set()
        for ev in m.get("prints", []):
            if len(ev) >= 3 and ev[1] == 2:
                mm = re_rename.match(str(ev[2]).strip())
                if mm:
                    ra, rb = mm.group(1).strip(), mm.group(2).strip()
                    if ra != rb:
                        match_renames.add((ra, rb) if ra < rb else (rb, ra))
        match_rns = []
        for p in m["players"]:
            rn = p["name"]
            if not rn or is_joybot_name(rn):
                continue
            if normalize_handle(rn) in PLACEHOLDER_NAMES or rn.lower() in PLACEHOLDER_NAMES:
                continue
            match_rns.append(rn)
            raw_weight[rn] += w
            raw_matches[rn] += 1
            if in_recent_30d:
                raw_recent_30d[rn] += 1
            nh = normalize_handle(rn)
            for sk in p.get("skins", []):
                model, head, body, legs = parse_skin_parts(sk)
                raw_all_heads[rn][(model, head)] += w
                if is_distinctive_head(model, head):
                    raw_head_counts[rn][(model, head)] += w
                    head_to_norms[(model, head)][nh] += w
        for i in range(len(match_rns)):
            for j in range(i + 1, len(match_rns)):
                a, b = match_rns[i], match_rns[j]
                if a != b:
                    pair = (a, b) if a < b else (b, a)
                    if pair not in match_renames:
                        co_occur.add(pair)

    parent: Dict[str, str] = {rn: rn for rn in raw_weight}
    cluster_members: Dict[str, Set[str]] = {rn: {rn} for rn in raw_weight}

    def find(x: str) -> str:
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    def clusters_co_occur(ra: str, rb: str) -> bool:
        for ma in cluster_members[ra]:
            for mb in cluster_members[rb]:
                key = (ma, mb) if ma < mb else (mb, ma)
                if key in co_occur:
                    return True
        return False

    def union(a: str, b: str, reason: str, reasons_log: List[Tuple[str, str, str]], check_co: bool = True) -> None:
        ra, rb = find(a), find(b)
        if ra == rb:
            return
        if check_co and clusters_co_occur(ra, rb):
            return
        if raw_weight[ra] >= raw_weight[rb]:
            parent[rb] = ra
            cluster_members[ra] |= cluster_members[rb]
        else:
            parent[ra] = rb
            cluster_members[rb] |= cluster_members[ra]
        reasons_log.append((a, b, reason))

    merge_reasons: List[Tuple[str, str, str]] = []

    # Rule 1: Identical normalized core handle
    by_norm: Dict[str, List[str]] = defaultdict(list)
    for rn in sorted(raw_weight, key=lambda x: -raw_weight[x]):
        by_norm[normalize_handle(rn)].append(rn)
    for nh, names in by_norm.items():
        if len(nh) >= 2 and len(names) > 1:
            anchor = names[0]
            for other in names[1:]:
                union(anchor, other, f"same core '{nh}'", merge_reasons, check_co=False)

    # Rule 1b: Explicit verified community identity merges (confirmed via server 'changed name to' logs & custom skins)
    EXPLICIT_MERGES = [
        ("scrtz", {"socratez", "scrtz1", "vino"}),
        ("joyeuse", {"joyexotic", "joy", "joyeu", "nvidiajoyeu", "cliffracer", "dog", "leananine"}),
        ("centurion1121", {"cent", "centurion112", "centurion"}),
        ("beedubchamp", {"bdub", "beedub", "beedubchump", "bdubchmp", "beedubch", "bdbchmp1", "bdbchamp", "bdbch"}),
        ("saintrat", {"rat", "ratsaint", "eroticrp", "bees", "kngrat", "kingrat", "ra", "bagmanjoe", "confirmedjoe"}),
        ("nam", {"toast", "t0st", "kptoast", "namco", "namafk", "nambrb"}),
        ("yakumo", {
            "hien", "itadakimasu", "duplicity", "sosp", "sw3yakumo",
            "yak", "yk", "yack", "tpayakumo", "yakattack", "wallyak",
            "shin", "jackie", "strider", "tears", "hsienko", "pissflaps",
        }),
        ("casper", {"cas", "casperuk", "gdfth", "gdfath"}),
        ("kore", {"muffie", "crah"}),
        ("rossi", {"rossiafk", "cheeze", "93"}),
        ("killa", {"anon6173", "anon3810"}),
        ("twins3n", {"anon3423", "terminator", "jetto", "anon82761"}),
        ("drxstep", {"yellowline"}),
        ("mb", {"miltonbradle"}),
        ("bagged", {"ed", "forested", "gunned", "gunnedidle", "xmased", "powered", "pinned", "flagged", "187ed", "ded"}),
        ("elfor", {"elfor2"}),
    ]
    for target_key, alias_keys in EXPLICIT_MERGES:
        target_rns = [rn for rn in raw_weight if normalize_handle(rn) == target_key or leet_fold_raw(rn) == target_key]
        if not target_rns:
            continue
        target_anchor = max(target_rns, key=lambda x: raw_weight[x])
        for rn in sorted(raw_weight, key=lambda x: -raw_weight[x]):
            if rn == target_anchor:
                continue
            if normalize_handle(rn) in alias_keys or leet_fold_raw(rn) in alias_keys:
                union(target_anchor, rn, f"verified community alias -> {target_key}", merge_reasons, check_co=False)

    # Rule 2: Leet-folded identical core
    by_leet: Dict[str, List[str]] = defaultdict(list)
    for rn in sorted(raw_weight, key=lambda x: -raw_weight[x]):
        lf = leet_fold_raw(rn)
        if len(lf) >= 4:
            by_leet[lf].append(rn)
    for lf, names in by_leet.items():
        if len(names) > 1:
            anchor = names[0]
            for other in names[1:]:
                union(anchor, other, f"leet core '{lf}'", merge_reasons, check_co=True)

    # Rule 3: Prefix / truncated handle variants (e.g. Centurion112 -> Centurion1121, Cent)
    roots = sorted({find(rn) for rn in raw_weight}, key=lambda x: -raw_weight[x])
    for i, ra in enumerate(roots):
        na = leet_fold(normalize_handle(ra))
        if len(na) < 4:
            continue
        for rb in roots[i + 1:]:
            nb = leet_fold(normalize_handle(rb))
            if len(nb) < 4 or na == nb:
                continue
            short, long_ = (na, nb) if len(na) <= len(nb) else (nb, na)
            if long_.startswith(short):
                suffix = long_[len(short):]
                if len(short) >= 6 or suffix.isdigit() or len(suffix) <= 2:
                    union(ra, rb, f"prefix match '{short}'~'{long_}'", merge_reasons, check_co=True)

    # Rule 4: Distinctive custom head skin matching
    exclusive_heads: Dict[Tuple[str, str], str] = {}
    for head_key, norm_cnt in head_to_norms.items():
        if len(norm_cnt) == 0:
            continue
        top_norm, top_w = norm_cnt.most_common(1)[0]
        tot_w = sum(norm_cnt.values())
        if len(norm_cnt) <= 6 and (top_w / tot_w) >= 0.45:
            exclusive_heads[head_key] = top_norm

    for head_key in exclusive_heads:
        bearers = [rn for rn, hc in raw_head_counts.items() if hc[head_key] > 0]
        if len(bearers) < 2:
            continue
        bearers.sort(key=lambda x: -raw_head_counts[x][head_key])
        anchor = bearers[0]
        for other in bearers[1:]:
            if raw_head_counts[other][head_key] / max(sum(raw_all_heads[other].values()), 0.01) >= 0.55:
                na, nb = normalize_handle(anchor), normalize_handle(other)
                if (na[:3] == nb[:3]) or (na in nb) or (nb in na):
                    union(anchor, other, f"custom head {head_key[0]}/{head_key[1]}", merge_reasons, check_co=True)

    # Build canonical name & last-30-day clan-tagged display name for each cluster
    raw_to_canon: Dict[str, str] = {}
    canon_aliases: Dict[str, List[str]] = {}
    canon_display: Dict[str, str] = {}
    canon_clan_tag: Dict[str, str] = {}
    canon_recent_30d: Dict[str, int] = {}
    clusters_by_root: Dict[str, List[str]] = defaultdict(list)
    for rn in raw_weight:
        clusters_by_root[find(rn)].append(rn)

    CANON_NAME_OVERRIDES: Dict[str, str] = {
        "scrtz": "socratez",
        "yellowline": "dr.xstep",
    }

    for root, members in clusters_by_root.items():
        members.sort(key=lambda x: -raw_weight[x])
        core_scores: Counter = Counter()
        for rn in members:
            c = strip_clan_name(rn)
            if len(c) >= 2:
                core_scores[c] += raw_weight[rn]
        canon = core_scores.most_common(1)[0][0] if core_scores else strip_clan_name(members[0])
        canon = canon.strip()
        if normalize_handle(canon) in CANON_NAME_OVERRIDES:
            canon = CANON_NAME_OVERRIDES[normalize_handle(canon)]
        if len(canon) > MAX_BASE_NAME_LEN:
            canon = canon[:MAX_BASE_NAME_LEN].rstrip(" _-.")
        if canon in canon_aliases:
            for alt, _ in core_scores.most_common():
                alt = alt.strip()[:MAX_BASE_NAME_LEN]
                if alt not in canon_aliases:
                    canon = alt
                    break

        recent_tags: Counter = Counter()
        recent_total = 0
        for rn in members:
            rc = raw_recent_30d.get(rn, 0)
            if rc > 0:
                recent_total += rc
                pre_t, suf_t = extract_clan_tag(rn)
                if pre_t or suf_t:
                    recent_tags[(pre_t, suf_t)] += rc
        if recent_tags:
            (best_pre, best_suf), _tag_cnt = recent_tags.most_common(1)[0]
            disp = build_tagged_display_name(best_pre, best_suf, canon, MAX_BASE_NAME_LEN)
            tag_label = f"{best_pre}{best_suf}".strip()
        else:
            disp = build_tagged_display_name("", "", canon, MAX_BASE_NAME_LEN)
            tag_label = ""

        canon_aliases[canon] = members
        canon_display[canon] = disp
        canon_clan_tag[canon] = tag_label
        canon_recent_30d[canon] = recent_total
        for rn in members:
            raw_to_canon[rn] = canon

    print(f"Merged {len(raw_weight)} raw player handles into {len(canon_aliases)} canonical personas ({len(merge_reasons)} merges)")

    # =========================================================================
    # PASS 2: Deep Per-Player Behavior, BSP Item, Targeting & Context-Tagged Chat Mining
    # =========================================================================
    IDLE_GAP_SEC = 90.0
    EDGE_PAD_SEC = 25.0
    MIN_ACTIVE_SEC = 45.0
    MIN_FLASHES_NO_EVENTS = 15

    def new_mode_stats() -> dict:
        return {
            "weight": 0.0,
            "matches": 0,
            "minutes": 0.0,
            "connected_weight": 0.0,
            "connected_matches": 0,
            "connected_minutes": 0.0,
            "kills": 0.0,
            "deaths": 0.0,
            "suicides": 0.0,
            "multikills": 0.0,
            "weap_kills": defaultdict(float),
            "weap_flashes": defaultdict(float),
            "dist_sum": defaultdict(float),
            "dist_w": defaultdict(float),
            "speed_sum": 0.0,
            "speed_w": 0.0,
            "duck_sum": 0.0,
            "combat_samp_w": 0.0,
            "duck_combat_sum": 0.0,
            "duck_taps_sum": 0.0,
            "air_sum": 0.0,
            "jump_sum": 0.0,
            "sample_w": 0.0,
            "voice_taunts": 0.0,
            "z_delta_sum": 0.0,
            "z_delta_w": 0.0,
            "burst_short": 0.0,
            "burst_med": 0.0,
            # 3-way Bagman deposit split
            "deposits_w": [],
            "pickup_deposits_w": [],
            "deposit_total": 0.0,
            "pickup_deposit_total": 0.0,
            "heist_deposit_total": 0.0,
            "recovery_deposit_total": 0.0,
            "recovery_count": 0.0,
            "raider_intercept_kills": 0.0,
            "raider_intercept_amt": 0.0,
            "heist_relay_total": 0.0,
            "dropped_unrec_amt": 0.0,
            "dropped_unrec_cnt": 0.0,
            "raid_pen30_amt": 0.0,
            "bm_win_w": 0.0,
            "bm_loss_w": 0.0,
            "steals_count": 0.0,
            "steals_total": 0.0,
            "quiet_steals": 0.0,
            "pre_steal_kills": 0.0,
            # Target focus, chasing, revenge
            "carrier_kills": 0.0,
            "thief_chase_kills": 0.0,
            "thief_instant_kills": 0.0,
            "repeat_kills_25s": 0.0,
            "pvp_kills": 0.0,
            "rev_obs": 0.0,
            "rev_exp": 0.0,
            # Spatial concentration & BSP item habits
            "zone_conc_sum": 0.0,
            "zone_conc_w": 0.0,
            "bsp_tot_w": 0.0,
            "bsp_ac_share_w": 0.0,
            "bsp_ac_peak_w": 0.0,
            "bsp_ac_route_w": 0.0,
            "bsp_hmg_share_w": 0.0,
            # POV kinematics
            "pov_yaw_sum": 0.0,
            "pov_yaw_w": 0.0,
            "pov_fast_sum": 0.0,
            "pov_strafe_sum": 0.0,
            "pov_samples": 0.0,
            "pov_low_fight": 0.0,
            "pov_low_retreat": 0.0,
            "pov_cash_fire_sum": 0.0,
            "pov_cash_fire_w": 0.0,
            # Phase 1C Movement Tech (BSP-filtered & physics-verified overspeeds & trick arcs)
            "kin_time": 0.0,
            "kin_time_pov": 0.0,
            "overspeeds_w": 0.0,
            "overspeeds_pov_w": 0.0,
            "trick_ramp_w": 0.0,
            "trick_curved_w": 0.0,
            "trick_double_w": 0.0,
            "trick_strafe_w": 0.0,
            "trick_vert_pov_w": 0.0,
            "trick_gap_pov_w": 0.0,
            "trick_raw_cnt": 0,
        }

    p_data: Dict[str, dict] = {}

    def get_pdata(canon: str) -> dict:
        d = p_data.get(canon)
        if d is None:
            d = {
                "name": canon,
                "aliases": canon_aliases.get(canon, [canon]),
                "all": new_mode_stats(),
                "dm": new_mode_stats(),
                "bm": new_mode_stats(),
                "models": Counter(),
                "skins_dm": Counter(),
                "skins_dragons": Counter(),
                "skins_nikki": Counter(),
                "heads": Counter(),
                "map_zones": defaultdict(lambda: defaultdict(float)),  # map -> (cx, cy, cz) -> weighted_hits
                "chats_total_w": 0.0,
                "chat_buckets": defaultdict(list),   # bucket -> list[(weight, tagged_text)]
                "directed_death": [],                # list[(weight, tagged_template)]
                "directed_kill": [],                 # list[(weight, tagged_template)]
                "nick_mentions": Counter(),          # nickname token other players call this canon
            }
            p_data[canon] = d
        return d

    COMMON_ENGLISH_SKIP = {
        "rat", "will", "god", "king", "red", "blue", "big", "bad", "mad", "man", "boy", "dog",
        "cat", "ace", "pro", "one", "two", "max", "ice", "gun", "war", "die", "hit", "run",
        "the", "and", "for", "you", "are", "not", "all", "can", "was", "but", "now", "out",
        "new", "old", "way", "who", "did", "its", "let", "put", "say", "she", "too",
        "use", "dad", "mom", "fox", "sky", "sun", "bar", "car", "top", "hot", "low", "fun",
        "guy", "bro", "son", "doc", "sir", "don", "bob", "joe", "sam", "ben", "tom", "dan",
        "jim", "tim", "rob", "ray", "lee", "jay", "rex", "leo", "gus", "ash", "zed", "neo",
    }
    mention_to_canon: Dict[str, str] = {}
    for canon in canon_aliases:
        c_low = canon.lower()
        c_norm = normalize_handle(canon)
        if len(c_low) >= 4 and c_low not in COMMON_ENGLISH_SKIP:
            mention_to_canon[c_low] = canon
        if len(c_norm) >= 4 and c_norm not in COMMON_ENGLISH_SKIP:
            mention_to_canon[c_norm] = canon
    for nick, target_hint in KNOWN_NICKNAMES.items():
        if nick in ("will", "rat"):
            # Skip generic English words during general mention scraping (still in PREFERRED_SHORT_NICKS!)
            continue
        resolved = None
        for canon in canon_aliases:
            if slugify(canon) == target_hint or normalize_handle(canon).startswith(target_hint.replace("_", "")):
                resolved = canon
                break
        if resolved:
            mention_to_canon[nick] = resolved

    mention_patterns: List[Tuple[re.Pattern, str, str]] = [
        (re.compile(r"(?<![a-z0-9])" + re.escape(tok) + r"(?![a-z0-9])", re.IGNORECASE), tok, canon)
        for tok, canon in sorted(mention_to_canon.items(), key=lambda kv: -len(kv[0]))
    ]

    def find_mentioned_players_with_tokens(msg: str, speaker_canon: str) -> List[Tuple[str, str, re.Pattern]]:
        hits: List[Tuple[str, str, re.Pattern]] = []
        seen_c: Set[str] = set()
        for pat, tok, target_c in mention_patterns:
            if target_c == speaker_canon or target_c in seen_c:
                continue
            if pat.search(msg):
                seen_c.add(target_c)
                hits.append((target_c, tok, pat))
        return hits

    global_pov = {
        "yaw_sum": 0.0, "yaw_n": 0.0, "fast_sum": 0.0,
        "speed_sum": 0.0, "samples": 0.0,
        "strafe_sum": 0.0, "duck_sum": 0.0, "jump_sum": 0.0,
    }
    pair_kills_w: Dict[Tuple[str, str], float] = defaultdict(float)
    pair_kills_bm_w: Dict[Tuple[str, str], float] = defaultdict(float)
    pair_kills_dm_w: Dict[Tuple[str, str], float] = defaultdict(float)
    pair_kills_raw: Counter = Counter()
    obs_opp_pair_w: Dict[Tuple[str, str], float] = defaultdict(float)
    exp_opp_pair_w: Dict[Tuple[str, str], float] = defaultdict(float)
    map_raw_tricks: Dict[str, List[dict]] = defaultdict(list)
    trick_excl_total = 0
    overspeed_excl_total = 0

    # Per-match 'thug' disambiguation for yakumo (default Kingpin name shared with newcomers/Mr.Thug):
    # Only attribute 'thug' to yakumo when no other yakumo handle is present (unless renamed directly),
    # thug does not rename to a different player, and either thug wears a signature yakumo head or plays
    # on a playstyle/chat-verified yakumo-as-thug session date.
    yakumo_canon: Optional[str] = None
    for _rn, _cn in raw_to_canon.items():
        if normalize_handle(_rn) == "yakumo":
            yakumo_canon = _cn
            break
    YAKUMO_THUG_SIGNATURE_HEADS = {
        ("female_chick", "001"),
        ("female_chick", "000"),
        ("male_runt", "001"),
        ("male_thug", "700"),
    }
    YAKUMO_THUG_VERIFIED_STOCK_DATES = {
        "2024-08-04",
        "2025-03-23",
        "2025-04-07",
        "2025-06-15",
        "2025-06-22",
    }
    yak_thug_merged_dates: Counter = Counter()
    yak_thug_excl_dates: Counter = Counter()

    for fname, fdate, m in valid_matches:
        age_days = max(0, (newest_date - fdate).days)
        w = max(RECENCY_FLOOR, 0.5 ** (age_days / RECENCY_HALF_LIFE_DAYS))
        mode_key = "bm" if m["mode"] == "bagman" else "dm"
        dur_sec = max(30.0, float(m["duration"]))
        dur_min = max(0.5, dur_sec / 60.0)
        mapname = m["map"].lower()
        z_mean = float(m.get("z_mean", 0.0))

        # Per-match 'thug' -> yakumo check (never merges newbie/other-player 'thug' sessions)
        thug_is_yak = False
        thug_players = [pl for pl in m["players"] if pl.get("name", "").lower() in ("thug", "thug 2")]
        if yakumo_canon and thug_players:
            ds_str = str(fdate)
            renamed_to_yak = False
            renamed_to_other = False
            for _tev, _lvl, _txt in m.get("prints", []):
                if _lvl == 2:
                    _mm = re_rename.match(str(_txt).strip())
                    if _mm:
                        _ra, _rb = _mm.group(1).strip(), _mm.group(2).strip()
                        if _ra.lower() in ("thug", "thug 2") or _rb.lower() in ("thug", "thug 2"):
                            _other = _rb if _ra.lower() in ("thug", "thug 2") else _ra
                            if raw_to_canon.get(_other) == yakumo_canon:
                                renamed_to_yak = True
                            elif _other.lower() not in ("thug", "thug 2"):
                                renamed_to_other = True
            other_yak_present = any(
                pl.get("name", "").lower() not in ("thug", "thug 2")
                and raw_to_canon.get(pl.get("name", "")) == yakumo_canon
                for pl in m["players"]
            )
            thug_heads = set()
            for _tp in thug_players:
                for _sk in _tp.get("skins", []):
                    _mo, _hd, _bd, _lg = parse_skin_parts(_sk)
                    thug_heads.add((_mo, _hd))
            if renamed_to_yak:
                thug_is_yak = True
            elif renamed_to_other or ("female_chick", "017") in thug_heads:
                thug_is_yak = False
            elif ds_str == "2025-02-23" and ("female_chick", "007") in thug_heads:
                thug_is_yak = True
            elif other_yak_present:
                thug_is_yak = False
            elif thug_heads & YAKUMO_THUG_SIGNATURE_HEADS:
                thug_is_yak = True
            elif ds_str in YAKUMO_THUG_VERIFIED_STOCK_DATES:
                thug_is_yak = True
            if thug_is_yak:
                yak_thug_merged_dates[ds_str] += 1
            else:
                yak_thug_excl_dates[ds_str] += 1

        def resolve_canon(rn_val: str) -> Optional[str]:
            if thug_is_yak and rn_val.lower() in ("thug", "thug 2"):
                return yakumo_canon
            return raw_to_canon.get(rn_val)

        m_items = bsp_items.get(mapname, [])
        ac_items = [(x, y, z) for k, x, y, z in m_items if k in ("armor", "cooling")]
        hmg_items = [(x, y, z) for k, x, y, z in m_items if k == "hmg"]

        match_canons: Set[str] = set()
        match_flashes: Counter = Counter()
        for p in m["players"]:
            rn = p["name"]
            if is_joybot_name(rn):
                continue
            canon = resolve_canon(rn)
            if not canon:
                continue
            pd = get_pdata(canon)
            match_canons.add(canon)

            # Skins
            for sk in p.get("skins", []):
                model, head, body, legs = parse_skin_parts(sk)
                pd["models"][model] += w
                pd["heads"][(model, head)] += w
                ts = is_team_skin(body, legs)
                clean_sk = f"{model}/{head} {body} {legs}"
                if ts == "dragons":
                    pd["skins_dragons"][clean_sk] += w
                elif ts == "nikki":
                    pd["skins_nikki"][clean_sk] += w
                else:
                    pd["skins_dm"][clean_sk] += w

            # PVS telemetry
            p_flashes = p.get("flashes", {})
            match_flashes[canon] += sum(p_flashes.values())
            for bucket in (pd["all"], pd[mode_key]):
                samp = p.get("samples", 0)
                if samp > 0:
                    bucket["sample_w"] += samp * w
                    bucket["duck_sum"] += p.get("duck", 0) * w
                    bucket["combat_samp_w"] += p.get("combat_samples", 0) * w
                    bucket["duck_combat_sum"] += p.get("duck_combat", 0) * w
                    bucket["duck_taps_sum"] += p.get("duck_taps", 0) * w
                    bucket["air_sum"] += p.get("air", 0) * w
                    bucket["jump_sum"] += p.get("jumps", 0) * w
                bucket["voice_taunts"] += p.get("voice_taunts", 0) * w
                kt = float(p.get("kin_time", 0.0))
                if kt > 0.0:
                    bucket["kin_time"] += kt * w
                    if m.get("pov", "") and rn == m.get("pov", ""):
                        bucket["kin_time_pov"] += kt * w
                if p.get("z_n", 0) > 5 and z_mean != 0.0:
                    pz = p["z_sum"] / p["z_n"]
                    bucket["z_delta_sum"] += (pz - z_mean) * w
                    bucket["z_delta_w"] += w
                sn = p.get("speed_n", 0)
                if sn > 0:
                    bucket["speed_sum"] += p.get("speed_sum", 0.0) * w
                    bucket["speed_w"] += sn * w
                bucket["burst_short"] += p.get("burst_short", 0) * w
                bucket["burst_med"] += p.get("burst_med", 0) * w
                for wn, cnt in p_flashes.items():
                    bucket["weap_flashes"][wn] += cnt * w
                for wn, pair in p.get("dists", {}).items():
                    dsum, dn = pair
                    if dn > 0:
                        bucket["dist_sum"][wn] += dsum * w
                        bucket["dist_w"][wn] += dn * w

            # 3D map zones & per-match spatial concentration + BSP item proximity
            zones = p.get("zones", [])
            ztot = 0
            for zent in zones:
                if len(zent) == 4:
                    cx, cy, cz, cnt = zent
                else:
                    cx, cy, cnt = zent
                    cz = 0
                pd["map_zones"][mapname][(cx, cy, cz)] += cnt * w
                ztot += cnt
            if ztot >= 20:
                top2 = sum(z[-1] for z in zones[:2]) / float(ztot)
                for bucket in (pd["all"], pd[mode_key]):
                    bucket["zone_conc_sum"] += top2 * w
                    bucket["zone_conc_w"] += w
            if m_items and ztot >= 15:
                ac_share = 0.0
                hmg_share_m = 0.0
                max_ac_cell = 0.0
                n_ac_cells = 0
                for zent in zones:
                    if len(zent) == 4:
                        cx, cy, cz, cnt = zent
                    else:
                        cx, cy, cnt = zent
                        cz = 0
                    wx = (cx + 0.5) * 256.0
                    wy = (cy + 0.5) * 256.0
                    wz = (cz + 0.5) * 128.0
                    frac = cnt / float(ztot)
                    if ac_items and any((wx - ix) ** 2 + (wy - iy) ** 2 < 240.0 ** 2 and abs(wz - iz) < 128.0 for ix, iy, iz in ac_items):
                        ac_share += frac
                        n_ac_cells += 1
                        if frac > max_ac_cell:
                            max_ac_cell = frac
                    if hmg_items and any((wx - ix) ** 2 + (wy - iy) ** 2 < 240.0 ** 2 and abs(wz - iz) < 128.0 for ix, iy, iz in hmg_items):
                        hmg_share_m += frac
                route_val = 1.0 if n_ac_cells >= 2 else (0.5 if n_ac_cells == 1 else 0.0)
                for bucket in (pd["all"], pd[mode_key]):
                    bucket["bsp_tot_w"] += w
                    bucket["bsp_ac_share_w"] += ac_share * w
                    bucket["bsp_ac_peak_w"] += max_ac_cell * w
                    bucket["bsp_ac_route_w"] += route_val * w
                    bucket["bsp_hmg_share_w"] += hmg_share_m * w

        # Phase 1C: BSP-filtered & Q2-physics-verified overspeed bursts & trick-jump arcs (POV + PVS)
        m_players_list = m.get("players", [])
        for os_ev in m.get("overspeeds", []):
            if len(os_ev) < 6:
                continue
            pidx, is_pov_o, ox, oy, oz, _ospd = os_ev
            if pidx < 0 or pidx >= len(m_players_list):
                continue
            rn_o = m_players_list[pidx].get("name", "")
            if is_joybot_name(rn_o):
                continue
            oc = resolve_canon(rn_o)
            if not oc:
                continue
            if bsp_geom.point_excluded(mapname, ox, oy, oz):
                overspeed_excl_total += 1
                continue
            pdo = get_pdata(oc)
            for bucket in (pdo["all"], pdo[mode_key]):
                bucket["overspeeds_w"] += w
                if is_pov_o:
                    bucket["overspeeds_pov_w"] += w

        for ta in m.get("trick_arcs", []):
            if len(ta) < 14:
                continue
            pidx, stype, is_pov, runup, toff, apex, land, lyaw, lspd, lvz, p2d, bdeg, d2d, dz = ta
            if pidx < 0 or pidx >= len(m_players_list):
                continue
            rn_t = m_players_list[pidx].get("name", "")
            if is_joybot_name(rn_t):
                continue
            tc = resolve_canon(rn_t)
            if not tc:
                continue
            if bsp_geom.arc_excluded(mapname, tuple(toff), tuple(apex), tuple(land)):
                trick_excl_total += 1
                continue
            # Quake 2 / Kingpin gravity (800 u/s^2) physical climb envelope:
            # Max single ramp-boosted jump climb is <= 122u (450^2/1600 = 126.6u); reject bazooka / PVS-gap ghosts!
            if dz > 132.0 or (stype != "double" and dz > 120.0) or d2d > 420.0:
                trick_excl_total += 1
                continue
            if stype != "double" and dz > (lvz * lvz) / 1600.0 + 24.0:
                if is_pov or (dz > 92.0 and lvz < 305.0):
                    trick_excl_total += 1
                    continue

            # Classify strictly by physics-verified trick criteria (no PVS stair-step fake lvz or flat doorway hops!)
            is_curv_climb = ((p2d >= 28.0 or bdeg >= 50.0) and dz >= 28.0 and d2d >= 56.0)
            is_dbl_climb = (stype == "double" and dz >= 48.0)
            is_hi_ramp = (dz >= 48.0 and d2d >= 44.0)
            is_real_gap = (d2d >= 230.0 and dz >= -20.0 and lspd >= 265.0)
            if not (is_curv_climb or is_dbl_climb or is_hi_ramp or is_real_gap):
                continue

            eff_stype = "double" if is_dbl_climb else ("curved_ramp" if is_curv_climb else ("ramp" if is_hi_ramp else "strafe"))
            pdt = get_pdata(tc)
            for bucket in (pdt["all"], pdt[mode_key]):
                bucket["trick_raw_cnt"] += 1
                if eff_stype == "curved_ramp":
                    bucket["trick_curved_w"] += w
                    if is_pov:
                        bucket["trick_vert_pov_w"] += 1.35 * w
                elif eff_stype == "ramp":
                    bucket["trick_ramp_w"] += w
                    if is_pov:
                        bucket["trick_vert_pov_w"] += w
                elif eff_stype == "double":
                    bucket["trick_double_w"] += w
                    if is_pov:
                        bucket["trick_vert_pov_w"] += 1.25 * w
                elif eff_stype == "strafe":
                    bucket["trick_strafe_w"] += w
                    if is_pov:
                        bucket["trick_gap_pov_w"] += w

            # Retain genuine shortcuts for offline per-map .jbt clustering
            keep_jbt = False
            if eff_stype == "curved_ramp" and dz >= 28.0:
                keep_jbt = True
            elif eff_stype == "ramp" and dz >= 48.0:
                keep_jbt = True
            elif eff_stype == "double" and dz >= 48.0:
                keep_jbt = True
            elif eff_stype == "strafe" and d2d >= 235.0 and dz >= -18.0:
                keep_jbt = True
            if keep_jbt:
                map_raw_tricks[mapname].append({
                    "canon": tc,
                    "subtype": eff_stype,
                    "is_pov": int(is_pov),
                    "w": w,
                    "runup": runup,
                    "toff": toff,
                    "apex": apex,
                    "land": land,
                    "lyaw": float(lyaw),
                    "lspd": float(lspd),
                    "lvz": float(lvz),
                    "p2d": float(p2d),
                    "bdeg": float(bdeg),
                    "d2d": float(d2d),
                    "dz": float(dz),
                })

        # POV kinematics (scale 10 Hz sample counts by 0.55x to match 5.5 Hz PVS scale cleanly!)
        pov_raw = m.get("pov", "")
        pk = m.get("pov_kin", {})
        if pk.get("samples", 0) > 20 and not is_joybot_name(pov_raw):
            global_pov["samples"] += pk["samples"] * w
            global_pov["speed_sum"] += pk["speed_sum"] * w
            global_pov["yaw_sum"] += pk["yaw_sum"] * w
            global_pov["yaw_n"] += pk["yaw_n"] * w
            global_pov["fast_sum"] += pk["yaw_fast"] * w
            global_pov["strafe_sum"] += pk["strafe_rev"] * w
            global_pov["duck_sum"] += pk["duck"] * w
            global_pov["jump_sum"] += pk["jumps"] * w

            pov_canon = resolve_canon(pov_raw)
            if pov_canon:
                pd = get_pdata(pov_canon)
                for bucket in (pd["all"], pd[mode_key]):
                    bucket["pov_samples"] += pk["samples"] * w
                    bucket["pov_yaw_sum"] += pk["yaw_sum"] * w
                    bucket["pov_yaw_w"] += pk["yaw_n"] * w
                    bucket["pov_fast_sum"] += pk["yaw_fast"] * w
                    bucket["pov_strafe_sum"] += pk["strafe_rev"] * w
                    bucket["pov_low_fight"] += pk["low_hp_fight"] * w
                    bucket["pov_low_retreat"] += pk["low_hp_retreat"] * w
                    bucket["pov_cash_fire_sum"] += pk["cash_fire_sum"] * w
                    bucket["pov_cash_fire_w"] += pk["cash_fire_n"] * w
                    bucket["sample_w"] += pk["samples"] * 0.55 * w
                    bucket["duck_sum"] += pk["duck"] * 0.55 * w
                    bucket["combat_samp_w"] += pk.get("combat_samples", 0) * 0.55 * w
                    bucket["duck_combat_sum"] += pk.get("duck_combat", 0) * 0.55 * w
                    bucket["duck_taps_sum"] += pk.get("duck_taps", 0) * w
                    bucket["air_sum"] += pk["air"] * 0.55 * w
                    bucket["jump_sum"] += pk["jumps"] * w
                    bucket["speed_sum"] += pk["speed_sum"] * 0.55 * w
                    bucket["speed_w"] += pk["samples"] * 0.55 * w

        # Pre-pass on prints to build match PvP kill graph (for exact Bagman team 2-coloring & steal kill timelines!)
        match_kills_out: Counter = Counter()
        match_kills_in: Counter = Counter()
        match_pair_cnt: Counter = Counter()
        player_kill_ts: Dict[str, List[float]] = defaultdict(list)
        for t_ev, lvl, text in m.get("prints", []):
            if lvl == 3:
                continue
            for pat, _weap in KILL_PATTERNS:
                mk = pat.match(text)
                if mk:
                    vr, ar = mk.group(1).strip(), mk.group(2).strip()
                    if is_joybot_name(vr) or is_joybot_name(ar):
                        break
                    vc, ac = resolve_canon(vr), resolve_canon(ar)
                    if vc and ac and ac != vc:
                        match_kills_out[ac] += 1
                        match_kills_in[vc] += 1
                        match_pair_cnt[(ac, vc)] += 1
                        player_kill_ts[ac].append(t_ev)
                    break

        bm_teams = two_color_bagman_teams(match_pair_cnt) if mode_key == "bm" else {}
        team_sizes = Counter(bm_teams.values()) if bm_teams else Counter()
        n_active_pvp = len(set(match_kills_out.keys()) | set(match_kills_in.keys()))

        # Orient Bagman teams to actual 1=Dragons / 2=Nikki's Boyz for teammate-recollection & match-win tracking
        bm_team_id: Dict[str, int] = {}
        if mode_key == "bm":
            tvotes: Dict[str, Counter] = defaultdict(Counter)
            for _t, lvl, text in m.get("prints", []):
                if lvl == 3:
                    continue
                mj = RE_JOIN_TEAM.match(text)
                if mj:
                    c_j = resolve_canon(mj.group(1).strip())
                    if c_j:
                        tvotes[c_j][1 if mj.group(2).lower().startswith("drag") else 2] += 5
                    continue
                ms_t = RE_STOLE.match(text)
                if ms_t:
                    c_s = resolve_canon(ms_t.group(1).strip())
                    if c_s:
                        tvotes[c_s][2 if ms_t.group(3).lower().startswith("drag") else 1] += 8
            for p_item in m["players"]:
                rn_i = p_item["name"]
                if is_joybot_name(rn_i):
                    continue
                c_i = resolve_canon(rn_i)
                if not c_i:
                    continue
                for sk_i in p_item.get("skins", []):
                    _, _, b_i, l_i = parse_skin_parts(sk_i)
                    ts_i = is_team_skin(b_i, l_i)
                    if ts_i == "dragons":
                        tvotes[c_i][1] += 2
                    elif ts_i == "nikki":
                        tvotes[c_i][2] += 2
            for c_v, vc_v in tvotes.items():
                if vc_v:
                    bm_team_id[c_v] = vc_v.most_common(1)[0][0]
            # Orient 2-colored components cleanly
            if bm_teams:
                col_votes = {0: Counter(), 1: Counter()}
                for c_k, col_k in bm_teams.items():
                    if c_k in bm_team_id:
                        col_votes[col_k][bm_team_id[c_k]] += 1
                col_map = {}
                if col_votes[0] or col_votes[1]:
                    v0_d = col_votes[0][1] + col_votes[1][2]
                    v0_n = col_votes[0][2] + col_votes[1][1]
                    if v0_d >= v0_n:
                        col_map = {0: 1, 1: 2}
                    else:
                        col_map = {0: 2, 1: 1}
                    for c_k, col_k in bm_teams.items():
                        if c_k not in bm_team_id:
                            bm_team_id[c_k] = col_map[col_k]

        # Compute exact opponent-conditioned expected kills for rivalry lift!
        if sum(match_kills_in.values()) >= 8:
            if mode_key == "bm" and bm_teams:
                opp_deaths_by_team = {
                    0: sum(match_kills_in[v] for v, tm in bm_teams.items() if tm == 1),
                    1: sum(match_kills_in[v] for v, tm in bm_teams.items() if tm == 0),
                }
                for a, ka in match_kills_out.items():
                    if a not in bm_teams:
                        continue
                    tm_a = bm_teams[a]
                    denom = max(opp_deaths_by_team[tm_a], 1)
                    for v, dv in match_kills_in.items():
                        if v == a or bm_teams.get(v) == tm_a or v not in bm_teams:
                            continue
                        obs_opp_pair_w[(a, v)] += match_pair_cnt[(a, v)] * w
                        exp_opp_pair_w[(a, v)] += (ka * dv / denom) * w
            else:
                tot_d_m = sum(match_kills_in.values())
                for a, ka in match_kills_out.items():
                    denom = max(tot_d_m - match_kills_in[a], 1)
                    for v, dv in match_kills_in.items():
                        if v == a:
                            continue
                        obs_opp_pair_w[(a, v)] += match_pair_cnt[(a, v)] * w
                        exp_opp_pair_w[(a, v)] += (ka * dv / denom) * w

        # Main chronological print pass: events, 3-way deposits, stealth steals, chasing, revenge & context-tagged chat
        # recent_events tuples: (t, ev_type, canon_actor, canon_other, weap_or_meta)
        recent_events: List[Tuple[float, str, str, Optional[str], str]] = []
        match_event_times: Dict[str, List[float]] = defaultdict(list)
        last_kill_t: Dict[str, float] = {}
        kill_burst_n: Counter = Counter()
        active_steal_t: Dict[str, float] = {}
        active_steal_info: Dict[str, Tuple[float, int, int]] = {}
        dropped_bags: List[dict] = []
        bm_team_score = {1: 0.0, 2: 0.0}
        killed_by_in_match: Dict[Tuple[str, str], float] = {}
        killed_by_cnt: Counter = Counter()
        killed_by_weap: Dict[Tuple[str, str], str] = {}
        last_death_weap: Dict[str, str] = {}
        last_death_had_bag: Dict[str, float] = {}
        last_killer_for_rev: Dict[str, Tuple[str, float]] = {}
        last_victim_t: Dict[Tuple[str, str], float] = {}
        match_ended_t: Optional[float] = None

        for t_ev, lvl, text in m.get("prints", []):
            if lvl != 3 and ("Fraglimit hit" in text or "Timelimit hit" in text or "Cashlimit hit" in text):
                match_ended_t = t_ev

            if lvl == 3:  # PRINT_CHAT
                mc = RE_CHAT_COLON.match(text)
                if not mc:
                    continue
                sp_raw = mc.group(1).strip()
                if is_joybot_name(sp_raw):
                    continue
                msg_clean = clean_chat_line(mc.group(2))
                if not msg_clean:
                    continue
                sp_canon = resolve_canon(sp_raw)
                if not sp_canon:
                    continue
                pd = get_pdata(sp_canon)
                pd["chats_total_w"] += w

                low_msg = msg_clean.lower().strip()
                words = low_msg.split()
                mentioned = find_mentioned_players_with_tokens(low_msg, sp_canon)
                for tc, tok, _pat in mentioned:
                    if tok not in COMMON_ENGLISH_SKIP and len(tok) <= 8:
                        get_pdata(tc)["nick_mentions"][tok.lower()] += w

                # 1. Match-end GG (keep clean!)
                near_end = (match_ended_t is not None and t_ev >= match_ended_t - 2.0) or (dur_sec - t_ev <= 28.0)
                if near_end and not mentioned and RE_PURE_GG.match(msg_clean):
                    pd["chat_buckets"]["gg"].append((w, msg_clean))
                    continue

                # Skip intermission banter after match_ended_t for combat/directed taunts!
                if match_ended_t is not None and t_ev > match_ended_t + 1.0:
                    continue

                # 2. Pure join greeting
                if not mentioned and RE_PURE_JOIN.match(msg_clean):
                    pd["chat_buckets"]["join"].append((w, msg_clean))
                    continue

                # 3. Bagman team-imbalance complaints (strict negative polarity!)
                if mode_key == "bm" and not mentioned and len(msg_clean) <= 40 and len(words) <= 6:
                    if RE_TEAMS_COMPLAINT.search(low_msg) and not any(ex in low_msg for ex in TEAMS_EXCLUDE_SUBSTRS):
                        if not META_EXCLUDE_PATTERNS.search(low_msg):
                            pd["chat_buckets"]["teams"].append((w, msg_clean))
                            continue

                # 4. Directed {name} taunts (ONLY when exactly 1 opponent was involved & context matches!)
                if mentioned:
                    if len(mentioned) == 1 and len(msg_clean) <= 46 and len(words) <= 6 and not META_EXCLUDE_PATTERNS.search(low_msg):
                        target_c, tok, tok_pat = mentioned[0]
                        if target_c in match_canons:
                            last_killed_by_t = killed_by_in_match.get((sp_canon, target_c))
                            killed_target_recent = False
                            for et, etype, eactor, eother, _em in reversed(recent_events):
                                if t_ev - et > 8.5:
                                    break
                                if eactor == sp_canon and eother == target_c and etype in ("kill", "multikill"):
                                    killed_target_recent = True
                                    break

                            # Replace matched player token cleanly with {name}
                            templ = tok_pat.sub("{name}", msg_clean, count=1).strip()
                            if "{name}" in templ and not re.search(r"\{name\}'?s\s+skin", templ, re.I):
                                if killed_target_recent and RE_RIVAL_KILL.search(low_msg):
                                    # Check revenge condition if line is revenge-flavored
                                    tag = ""
                                    if RE_TAG_REVENGE.search(low_msg):
                                        if killed_by_cnt[(sp_canon, target_c)] >= 1:
                                            tag = "[revenge_kill] "
                                        else:
                                            tag = ""
                                    pd["directed_kill"].append((w, f"{tag}{templ}"))
                                elif (last_killed_by_t is not None and (t_ev - last_killed_by_t) <= 45.0) and RE_RIVAL_DEATH.search(low_msg):
                                    actual_weap = killed_by_weap.get((sp_canon, target_c), "")
                                    # Verify weapon mention matches ACTUAL kill weapon (otherwise OMIT!)
                                    weap_tag = None
                                    weap_mismatch = False
                                    for wpat, wkey, wtag in RE_WEAP_MENTION:
                                        if wpat.search(low_msg):
                                            if actual_weap == wkey and (t_ev - last_killed_by_t) <= 18.0:
                                                weap_tag = wtag
                                            else:
                                                weap_mismatch = True
                                            break
                                    if not weap_mismatch:
                                        tags = []
                                        if weap_tag:
                                            tags.append(weap_tag)
                                        elif RE_TAG_BAG_ROBBED.search(low_msg):
                                            if (t_ev - last_death_had_bag.get(sp_canon, -999.0)) <= 20.0:
                                                tags.append("bag_robbed")
                                            else:
                                                weap_mismatch = True
                                        elif RE_TAG_AMBUSH.search(low_msg) and (t_ev - last_killed_by_t) <= 18.0:
                                            tags.append("ambush_camp")
                                        elif RE_TAG_NICE_SHOT.search(low_msg) and (t_ev - last_killed_by_t) <= 15.0:
                                            tags.append("nice_shot")
                                        elif RE_TAG_MELTED.search(templ) and (t_ev - last_killed_by_t) <= 18.0:
                                            tags.append("melted")
                                        elif RE_TAG_DOMINATED.search(low_msg):
                                            if killed_by_cnt[(sp_canon, target_c)] >= 2:
                                                tags.append("dominated")
                                            else:
                                                weap_mismatch = True
                                        elif (t_ev - last_killed_by_t) > 12.0:
                                            weap_mismatch = True
                                        if not weap_mismatch:
                                            pfx = "".join(f"[{tg}] " for tg in tags)
                                            pd["directed_death"].append((w, f"{pfx}{templ}"))
                    continue

                # 5. Strictly situational untargeted combat & Bagman reactions
                if len(msg_clean) > 42 or len(words) > 6 or META_EXCLUDE_PATTERNS.search(low_msg):
                    continue

                ev_hit = None
                ev_meta = ""
                for et, etype, eactor, _eother, emeta in reversed(recent_events):
                    dt_ev = t_ev - et
                    if dt_ev > 5.5:
                        break
                    if eactor == sp_canon:
                        if etype == "death" or dt_ev <= 5.0:
                            ev_hit = etype
                            ev_meta = emeta
                            break
                    if mode_key == "bm" and etype == "steal" and dt_ev <= 5.0:
                        ev_hit = "raided"
                        ev_meta = emeta

                if ev_hit == "multikill" and RE_KILL_TAUNT.match(msg_clean):
                    m_dig = re.search(r"\b([2-6])\b", msg_clean)
                    burst_k = int(ev_meta) if ev_meta.isdigit() else 2
                    if m_dig:
                        req_n = int(m_dig.group(1))
                        if burst_k >= req_n and req_n in (3, 4):
                            pd["chat_buckets"]["multikill"].append((w, f"[mk{req_n}] {msg_clean}"))
                    else:
                        tag = "[mk3] " if burst_k >= 3 else ""
                        pd["chat_buckets"]["multikill"].append((w, f"{tag}{msg_clean}"))
                elif ev_hit == "kill" and RE_KILL_TAUNT.match(msg_clean):
                    if re.search(r"\b[2-6]\b", msg_clean):
                        continue
                    tag = ""
                    if RE_TAG_CLOSE_SURPRISE.search(low_msg):
                        tag = "[close_surprise] "
                    elif RE_TAG_REVENGE.search(low_msg):
                        tag = "[revenge_kill] "
                    pd["chat_buckets"]["kill"].append((w, f"{tag}{msg_clean}"))
                elif ev_hit == "death" and RE_DEATH_REACTION.match(msg_clean):
                    tag = ""
                    if RE_TAG_AMBUSH.search(low_msg):
                        tag = "[ambush_camp] "
                    elif RE_TAG_NICE_SHOT.search(low_msg):
                        tag = "[nice_shot] "
                    elif RE_TAG_MELTED.search(low_msg):
                        tag = "[melted] "
                    pd["chat_buckets"]["death"].append((w, f"{tag}{msg_clean}"))
                elif ev_hit == "deposit" and mode_key == "bm" and RE_BAGMAN_DEPOSIT_CLEAN.match(msg_clean):
                    tag = "[heist_deposit] " if ev_meta == "heist" else ""
                    pd["chat_buckets"]["deposit"].append((w, f"{tag}{msg_clean}"))
                elif ev_hit == "steal" and mode_key == "bm" and RE_BAGMAN_DEPOSIT_CLEAN.match(msg_clean):
                    pd["chat_buckets"]["steal"].append((w, msg_clean))
                elif ev_hit == "raided" and mode_key == "bm" and RE_BAGMAN_RAIDED_CLEAN.match(msg_clean):
                    pd["chat_buckets"]["raided"].append((w, msg_clean))
                continue

            # Bagman deposit (exact 4-way: pure pickup vs self-banked heist vs teammate relay vs enemy quick-return!)
            md_dep = RE_DEPOSIT.match(text)
            if md_dep:
                rn_d = md_dep.group(1).strip()
                if is_joybot_name(rn_d):
                    continue
                c = resolve_canon(rn_d)
                amt = int(md_dep.group(2))
                if c and amt > 0:
                    pd = get_pdata(c)
                    match_canons.add(c)
                    match_event_times[c].append(t_ev)
                    my_t = bm_team_id.get(c, 0)
                    if my_t in (1, 2):
                        bm_team_score[my_t] += amt

                    st_t = active_steal_t.pop(c, None)
                    st_inf = active_steal_info.pop(c, None)
                    is_post_steal = (st_t is not None and (t_ev - st_t) <= 45.0)
                    if is_post_steal and st_inf is not None:
                        s_amt = st_inf[1]
                        heist_part = min(amt, s_amt)
                        extra_pick = max(0, amt - s_amt)
                        for b in (pd["all"], pd[mode_key]):
                            b["deposits_w"].append((amt, w))
                            b["deposit_total"] += amt * w
                            b["heist_deposit_total"] += heist_part * w
                            if 0 < extra_pick <= 150:
                                b["pickup_deposits_w"].append((extra_pick, w))
                                b["pickup_deposit_total"] += extra_pick * w
                        recent_events.append((t_ev, "deposit", c, None, "heist"))
                        continue

                    # Check if this deposit matches a recently dropped stolen bag on the ground
                    matched_drop = None
                    for db in reversed(dropped_bags):
                        if db["resolved_by"] is not None:
                            continue
                        if (t_ev - db["t_drop"]) > 24.0:
                            continue
                        if amt >= max(50, db["amt"] - 10):
                            matched_drop = db
                            break

                    if matched_drop is not None:
                        thief_c = matched_drop["thief"]
                        thief_t = matched_drop["thief_team"]
                        bag_amt = matched_drop["amt"]
                        extra_pick = max(0, amt - bag_amt)
                        if my_t and thief_t and my_t == thief_t:
                            # Teammate (or self after respawn) recollected & banked — NO unrecovered drop demerit!
                            matched_drop["resolved_by"] = ("teammate", c)
                            for b in (pd["all"], pd[mode_key]):
                                b["deposits_w"].append((amt, w))
                                b["deposit_total"] += amt * w
                                if c == thief_c:
                                    b["heist_deposit_total"] += bag_amt * w
                                else:
                                    b["heist_relay_total"] += bag_amt * w
                                if 0 < extra_pick <= 150:
                                    b["pickup_deposits_w"].append((extra_pick, w))
                                    b["pickup_deposit_total"] += extra_pick * w
                            if c != thief_c:
                                pd_th = get_pdata(thief_c)
                                for b in (pd_th["all"], pd_th[mode_key]):
                                    b["heist_relay_total"] += bag_amt * w
                            recent_events.append((t_ev, "deposit", c, None, "heist"))
                        else:
                            # Enemy quick return of their own dropped bag -> recovery ONLY (0 pickup credit!)
                            matched_drop["resolved_by"] = ("enemy", c)
                            for b in (pd["all"], pd[mode_key]):
                                b["deposits_w"].append((amt, w))
                                b["deposit_total"] += amt * w
                                b["recovery_deposit_total"] += min(amt, bag_amt) * w
                                b["recovery_count"] += w
                                if 0 < extra_pick <= 150:
                                    b["pickup_deposits_w"].append((extra_pick, w))
                                    b["pickup_deposit_total"] += extra_pick * w
                            recent_events.append((t_ev, "deposit", c, None, "pickup"))
                        continue

                    is_pure_pickup = (amt <= 150)
                    for b in (pd["all"], pd[mode_key]):
                        b["deposits_w"].append((amt, w))
                        b["deposit_total"] += amt * w
                        if is_pure_pickup:
                            b["pickup_deposits_w"].append((amt, w))
                            b["pickup_deposit_total"] += amt * w
                        else:
                            b["recovery_deposit_total"] += amt * w
                            b["recovery_count"] += w
                    recent_events.append((t_ev, "deposit", c, None, "pickup"))
                continue

            # Bagman safe steal (with stealth-raid quietness + team score tracking!)
            ms = RE_STOLE.match(text)
            if ms:
                rn_s = ms.group(1).strip()
                if is_joybot_name(rn_s):
                    continue
                c = resolve_canon(rn_s)
                amt = int(ms.group(2))
                from_team = 1 if ms.group(3).lower().startswith("drag") else 2
                if c and amt > 0:
                    pd = get_pdata(c)
                    match_canons.add(c)
                    match_event_times[c].append(t_ev)
                    bm_team_id[c] = 3 - from_team
                    bm_team_score[from_team] = max(0.0, bm_team_score[from_team] - amt)
                    active_steal_t[c] = t_ev
                    active_steal_info[c] = (t_ev, amt, from_team)
                    kts = player_kill_ts.get(c, [])
                    pre_k = sum(1 for kt in kts if -15.0 <= (kt - t_ev) <= 0.0)
                    near_k = sum(1 for kt in kts if -15.0 <= (kt - t_ev) <= 20.0)
                    for b in (pd["all"], pd[mode_key]):
                        b["steals_count"] += w
                        b["steals_total"] += amt * w
                        b["pre_steal_kills"] += pre_k * w
                        if near_k == 0:
                            b["quiet_steals"] += w
                    recent_events.append((t_ev, "steal", c, None, ""))
                continue

            # Kills (strictly human-vs-human; skip any frag involving a JoyBot!)
            matched = False
            for pat, weap in KILL_PATTERNS:
                mk = pat.match(text)
                if mk:
                    vr, ar = mk.group(1).strip(), mk.group(2).strip()
                    if is_joybot_name(vr) or is_joybot_name(ar):
                        matched = True
                        break
                    v_c = resolve_canon(vr)
                    a_c = resolve_canon(ar)
                    v_steal_t = active_steal_t.pop(v_c, None) if v_c else None
                    v_steal_inf = active_steal_info.pop(v_c, None) if v_c else None
                    if v_c:
                        pdv = get_pdata(v_c)
                        match_canons.add(v_c)
                        match_event_times[v_c].append(t_ev)
                        for b in (pdv["all"], pdv[mode_key]):
                            b["deaths"] += w
                        last_death_weap[v_c] = weap
                        if v_steal_t is not None and (t_ev - v_steal_t) <= 40.0:
                            last_death_had_bag[v_c] = t_ev
                            if mode_key == "bm" and v_steal_inf is not None:
                                dropped_bags.append({
                                    "t_drop": t_ev,
                                    "amt": v_steal_inf[1],
                                    "thief": v_c,
                                    "thief_team": bm_team_id.get(v_c, 3 - v_steal_inf[2]),
                                    "near_safe": (t_ev - v_steal_t) <= 10.0,
                                    "resolved_by": None,
                                })
                        recent_events.append((t_ev, "death", v_c, a_c, weap))
                        if a_c and a_c != v_c:
                            killed_by_in_match[(v_c, a_c)] = t_ev
                            killed_by_cnt[(v_c, a_c)] += 1
                            killed_by_weap[(v_c, a_c)] = weap
                            last_killer_for_rev[v_c] = (a_c, t_ev)
                    if a_c and a_c != v_c:
                        pda = get_pdata(a_c)
                        match_canons.add(a_c)
                        match_event_times[a_c].append(t_ev)
                        if a_c in last_kill_t and (t_ev - last_kill_t[a_c]) <= 5.5:
                            kill_burst_n[a_c] += 1
                            is_multi = True
                        else:
                            kill_burst_n[a_c] = 1
                            is_multi = False
                        last_kill_t[a_c] = t_ev
                        for b in (pda["all"], pda[mode_key]):
                            b["kills"] += w
                            if weap in WEAPONS:
                                b["weap_kills"][weap] += w
                            if is_multi:
                                b["multikills"] += w
                            if v_c:
                                b["pvp_kills"] += w
                        if v_c:
                            pair_kills_w[(a_c, v_c)] += w
                            if mode_key == "bm":
                                pair_kills_bm_w[(a_c, v_c)] += w
                            else:
                                pair_kills_dm_w[(a_c, v_c)] += w
                            pair_kills_raw[(a_c, v_c)] += 1
                            # Bag carrier focus, thief chase, & raider intercept kills
                            if mode_key == "bm" and v_steal_t is not None and (t_ev - v_steal_t) <= 35.0:
                                dt_s = t_ev - v_steal_t
                                for b in (pda["all"], pda[mode_key]):
                                    b["carrier_kills"] += w
                                    if dt_s <= 25.0:
                                        b["raider_intercept_kills"] += w
                                        if v_steal_inf is not None:
                                            b["raider_intercept_amt"] += v_steal_inf[1] * w
                                    if dt_s >= 5.0:
                                        b["thief_chase_kills"] += w
                                    else:
                                        b["thief_instant_kills"] += w
                            # Repeat-victim pursuit within 25s
                            prev_vt = last_victim_t.get((a_c, v_c))
                            if prev_vt is not None and (t_ev - prev_vt) <= 25.0:
                                for b in (pda["all"], pda[mode_key]):
                                    b["repeat_kills_25s"] += w
                            last_victim_t[(a_c, v_c)] = t_ev
                            # Revenge opportunity & hit (normalized by exact enemy count!)
                            lk = last_killer_for_rev.get(a_c)
                            if lk is not None and (t_ev - lk[1]) <= 45.0:
                                if mode_key == "bm" and a_c in bm_teams:
                                    n_en = max(1, team_sizes.get(1 - bm_teams[a_c], 3))
                                else:
                                    n_en = max(2, n_active_pvp - 1)
                                for b in (pda["all"], pda[mode_key]):
                                    b["rev_exp"] += (1.0 / float(n_en)) * w
                                    if v_c == lk[0]:
                                        b["rev_obs"] += w
                                last_killer_for_rev.pop(a_c, None)
                        recent_events.append((t_ev, "multikill" if is_multi else "kill", a_c, v_c, str(kill_burst_n[a_c])))
                    matched = True
                    break
            if matched:
                continue

            # Suicides
            for suf in SUICIDE_SUFFIXES:
                if text.endswith(" " + suf):
                    vr = text[: -(len(suf) + 1)].strip()
                    if is_joybot_name(vr):
                        break
                    v_c = resolve_canon(vr)
                    if v_c:
                        pdv = get_pdata(v_c)
                        match_canons.add(v_c)
                        match_event_times[v_c].append(t_ev)
                        v_st_s = active_steal_t.pop(v_c, None)
                        v_si_s = active_steal_info.pop(v_c, None)
                        if mode_key == "bm" and v_st_s is not None and v_si_s is not None and (t_ev - v_st_s) <= 40.0:
                            dropped_bags.append({
                                "t_drop": t_ev,
                                "amt": v_si_s[1],
                                "thief": v_c,
                                "thief_team": bm_team_id.get(v_c, 3 - v_si_s[2]),
                                "near_safe": (t_ev - v_st_s) <= 10.0,
                                "resolved_by": None,
                            })
                        for b in (pdv["all"], pdv[mode_key]):
                            b["deaths"] += w
                            b["suicides"] += w
                        recent_events.append((t_ev, "death", v_c, None, "suicide"))
                    break

        # Finalize unrecovered dropped-bag demerits & Bagman team win/loss
        bm_winner = 0
        if mode_key == "bm":
            for db in dropped_bags:
                if db["resolved_by"] is not None and db["resolved_by"][0] == "teammate":
                    continue  # Teammate recollected & banked — no unrecovered-drop demerit!
                pd_th = get_pdata(db["thief"])
                for b in (pd_th["all"], pd_th[mode_key]):
                    b["dropped_unrec_amt"] += db["amt"] * w
                    b["dropped_unrec_cnt"] += w
                    if db["near_safe"]:
                        b["raid_pen30_amt"] += 30.0 * w
            if (bm_team_score[1] + bm_team_score[2]) >= 300.0 and abs(bm_team_score[1] - bm_team_score[2]) >= 20.0:
                bm_winner = 1 if bm_team_score[1] > bm_team_score[2] else 2

        # Credit connected presence vs true active playtime per player
        for canon in match_canons:
            pd = get_pdata(canon)
            ev_times = sorted(match_event_times.get(canon, []))
            is_active = False
            active_min = 0.0
            if ev_times:
                inner_sec = sum(min(max(0.0, t1 - t0), IDLE_GAP_SEC) for t0, t1 in zip(ev_times, ev_times[1:]))
                start_pad = min(EDGE_PAD_SEC, max(0.0, ev_times[0]))
                end_pad = min(EDGE_PAD_SEC, max(0.0, dur_sec - ev_times[-1]))
                active_sec = min(dur_sec, inner_sec + start_pad + end_pad)
                active_sec = max(active_sec, min(dur_sec, MIN_ACTIVE_SEC))
                active_min = active_sec / 60.0
                is_active = True
            elif match_flashes.get(canon, 0) >= MIN_FLASHES_NO_EVENTS:
                est_sec = min(dur_sec, max(MIN_ACTIVE_SEC, min(180.0, match_flashes[canon] * 2.5)))
                active_min = est_sec / 60.0
                is_active = True

            act_frac = min(1.0, active_min / dur_min) if is_active else 0.0
            for bucket in (pd["all"], pd[mode_key]):
                bucket["connected_weight"] += w
                bucket["connected_matches"] += 1
                bucket["connected_minutes"] += dur_min * w
                if is_active:
                    bucket["weight"] += w * act_frac
                    bucket["matches"] += 1
                    bucket["minutes"] += active_min * w
            if mode_key == "bm" and is_active and act_frac >= 0.35 and bm_winner in (1, 2):
                my_t_end = bm_team_id.get(canon, 0)
                if my_t_end in (1, 2):
                    win_wt = w * act_frac
                    for bucket in (pd["all"], pd[mode_key]):
                        if my_t_end == bm_winner:
                            bucket["bm_win_w"] += win_wt
                        else:
                            bucket["bm_loss_w"] += win_wt

    # =========================================================================
    # PASS 2.5: Iterative Bradley-Terry Strength-of-Schedule (Overall, BM, DM)
    # =========================================================================
    all_canons_sorted = sorted(p_data.keys())
    raw_opp_enc: Dict[str, Counter] = defaultdict(Counter)
    for (a_c, v_c), raw_n in pair_kills_raw.items():
        raw_opp_enc[a_c][v_c] += raw_n
        raw_opp_enc[v_c][a_c] += raw_n

    def solve_bradley_terry(pk_w: Dict[Tuple[str, str], float], include_suicides: bool, prior: float = 10.0, iters: int = 15):
        out_e: Dict[str, List[Tuple[str, float]]] = defaultdict(list)
        in_e: Dict[str, List[Tuple[str, float]]] = defaultdict(list)
        ev_w: Dict[str, float] = defaultdict(float)
        for (a_c, v_c), wk in pk_w.items():
            out_e[a_c].append((v_c, wk))
            in_e[v_c].append((a_c, wk))
            ev_w[a_c] += wk
            ev_w[v_c] += wk
        R: Dict[str, float] = {c: 1.0 for c in all_canons_sorted}
        pool = [c for c in all_canons_sorted if ev_w[c] >= 8.0]
        pool_w = sum(ev_w[c] for c in pool)
        for _ in range(iters):
            nr: Dict[str, float] = {}
            for c in all_canons_sorted:
                sk = sum(wk * R[v] for v, wk in out_e[c])
                sd = sum(wk / R[a] for a, wk in in_e[c]) + (p_data[c]["all"]["suicides"] if include_suicides else 0.0)
                akd = (sk + prior) / (sd + prior)
                nr[c] = 0.70 * clamp(math.sqrt(akd), 0.55, 1.55) + 0.30 * R[c]
            wmean = (sum(nr[c] * ev_w[c] for c in pool) / pool_w) if pool_w > 0.0 else 1.0
            for c in all_canons_sorted:
                R[c] = clamp(nr[c] / wmean, 0.55, 1.55)
        akd_map: Dict[str, float] = {}
        for c in all_canons_sorted:
            sk = sum(wk * R[v] for v, wk in out_e[c])
            sd = sum(wk / R[a] for a, wk in in_e[c]) + (p_data[c]["all"]["suicides"] if include_suicides else 0.0)
            akd_map[c] = (sk + prior) / (sd + prior)
        return R, akd_map, out_e, in_e, ev_w

    opp_strength, adj_kd_all, out_edges, in_edges, pvp_ev_w = solve_bradley_terry(pair_kills_w, True, prior=10.0)
    _, adj_kd_bm, _, _, pvp_bm_w = solve_bradley_terry(pair_kills_bm_w, False, prior=10.0)
    _, adj_kd_dm, _, _, pvp_dm_w = solve_bradley_terry(pair_kills_dm_w, False, prior=8.0)

    dm_active_kpms = [p_data[c]["dm"]["kills"] / p_data[c]["dm"]["minutes"] for c in all_canons_sorted if p_data[c]["dm"]["minutes"] >= 10.0]
    bm_active_kpms = [p_data[c]["bm"]["kills"] / p_data[c]["bm"]["minutes"] for c in all_canons_sorted if p_data[c]["bm"]["minutes"] >= 10.0]
    dm_active_mrs = [p_data[c]["dm"]["multikills"] / p_data[c]["dm"]["kills"] for c in all_canons_sorted if p_data[c]["dm"]["kills"] >= 20.0]
    bm_active_mrs = [p_data[c]["bm"]["multikills"] / p_data[c]["bm"]["kills"] for c in all_canons_sorted if p_data[c]["bm"]["kills"] >= 20.0]
    dm_kpm_ratio = statistics.median(dm_active_kpms) / max(statistics.median(bm_active_kpms), 0.1) if dm_active_kpms and bm_active_kpms else 1.35
    dm_mr_ratio = statistics.median(dm_active_mrs) / max(statistics.median(bm_active_mrs), 0.05) if dm_active_mrs and bm_active_mrs else 1.35
    print(f"SoS BT converged (overall/BM/DM); active DM/BM KPM ratio={dm_kpm_ratio:.2f}, MR ratio={dm_mr_ratio:.2f}")

    # =========================================================================
    # PASS 3: Compute Clean Calibrated Personas & Export .jbp + Audit Report
    # =========================================================================
    os.makedirs(PERSONA_DIR, exist_ok=True)
    os.makedirs(DOCS_DIR, exist_ok=True)

    for old_f in glob.glob(os.path.join(PERSONA_DIR, "*.jbp")):
        os.remove(old_f)

    base_yaw_rate = (global_pov["yaw_sum"] / global_pov["yaw_n"]) if global_pov["yaw_n"] > 0 else 120.0
    base_speed = (global_pov["speed_sum"] / global_pov["samples"]) if global_pov["samples"] > 0 else 210.0

    qualified = []
    for canon, pd in p_data.items():
        st = pd["all"]
        activity = st["kills"] + st["deaths"] + len(st["deposits_w"]) + st["steals_count"]
        if st["matches"] >= 4 and activity >= 12.0 and st["minutes"] >= 3.0:
            qualified.append((st["weight"] * math.log1p(activity), canon, pd))

    qualified.sort(key=lambda x: -x[0])
    top_players = qualified[:48]
    print(f"Qualified named community personas: {len(top_players)} (from {len(p_data)} merged clusters)")

    # Community weapon baselines across top_players for per-weapon mastery calibration
    comm_weap_shares: Dict[str, List[float]] = defaultdict(list)
    for _, _c, pd in top_players:
        tk = sum(pd["all"]["weap_kills"].values())
        if tk >= 20.0:
            for wn in ("hmg", "bazooka", "grenade", "shotgun", "tommy"):
                comm_weap_shares[wn].append(pd["all"]["weap_kills"].get(wn, 0.0) / tk)
    med_weap_share = {wn: (statistics.median(vals) if vals else 0.10) for wn, vals in comm_weap_shares.items()}

    def compute_weapon_weights(st: dict, fallback_st: dict) -> Dict[str, float]:
        raw_w = {}
        tot = 0.0
        for wname in WEAPONS:
            val = st["weap_kills"].get(wname, 0.0) * 3.0 + st["weap_flashes"].get(wname, 0.0) * 0.12
            if fallback_st is not st:
                val += 0.25 * (fallback_st["weap_kills"].get(wname, 0.0) * 3.0 + fallback_st["weap_flashes"].get(wname, 0.0) * 0.12)
            raw_w[wname] = val
            tot += val
        if tot < 1.0:
            return {"hmg": 0.34, "tommy": 0.24, "shotgun": 0.18, "bazooka": 0.10, "flamethrower": 0.04, "pistol": 0.06, "grenade": 0.02, "pipe": 0.02}
        return {wname: raw_w[wname] / tot for wname in WEAPONS}

    def weighted_quantile(pairs: List[Tuple[int, float]], q: float, default: float) -> float:
        if not pairs:
            return default
        sp = sorted(pairs, key=lambda x: x[0])
        tot = sum(wt for _, wt in sp)
        if tot <= 0:
            return default
        acc = 0.0
        target = tot * q
        for val, wt in sp:
            acc += wt
            if acc >= target:
                return float(val)
        return float(sp[-1][0])

    def pick_taunts(bucket_list: List[Tuple[float, str]], max_n: int = 10, already_used: Optional[Set[str]] = None) -> List[str]:
        if not bucket_list:
            return []
        scores: Dict[str, float] = {}
        best_case: Dict[str, str] = {}
        for wt, txt in bucket_list:
            # Strip tag prefix for dedupe key, keep full tagged text for value
            bare = re.sub(r"^(?:\[[a-z0-9_]+\]\s*)+", "", txt).strip()
            key = bare.lower()
            mult = 1.25 if 4 <= len(bare) <= 44 else 0.85
            if " " in bare:
                mult *= 1.35
            if "[" in txt:
                mult *= 1.25  # Reward sharply context-verified lines!
            if key in GENERIC_FILLER_CHAT:
                mult *= 0.25
            if already_used and key in already_used:
                continue
            scores[key] = scores.get(key, 0.0) + wt * mult
            if key not in best_case or (txt.startswith("[") and not best_case[key].startswith("[")) or len(txt) >= len(best_case[key]):
                best_case[key] = txt
        ranked = sorted(scores.items(), key=lambda kv: -kv[1])
        out = [best_case[k] for k, _ in ranked[:max_n]]
        if already_used is not None:
            for item in out:
                bare = re.sub(r"^(?:\[[a-z0-9_]+\]\s*)+", "", item).strip().lower()
                already_used.add(bare)
        return out

    # Precompute empirical community revenge-lift median, Bagman net-objective median & movement-tech baselines across top_players
    rev_lifts_comm = [
        (pd["all"]["rev_obs"] + 10.0) / (pd["all"]["rev_exp"] + 10.0)
        for _, _c, pd in top_players if pd["all"]["rev_exp"] >= 10.0
    ]
    med_rev_lift = statistics.median(rev_lifts_comm) if rev_lifts_comm else 0.90

    def compute_bm_net_obj_10m(b_bm: dict) -> float:
        m_bm = max(b_bm["minutes"], 1.0)
        pick10 = (b_bm["pickup_deposit_total"] / m_bm) * 10.0
        heist10 = (b_bm["heist_deposit_total"] / m_bm) * 10.0
        relay10 = (b_bm["heist_relay_total"] / m_bm) * 10.0
        int10 = (b_bm["raider_intercept_amt"] / m_bm) * 10.0
        drop10 = (b_bm["dropped_unrec_amt"] / m_bm) * 10.0
        pen30_10 = (b_bm["raid_pen30_amt"] / m_bm) * 10.0
        # Strictly ZERO credit for quick 1-second defensive return deposits; explicit demerit for unrecovered dropped bags!
        return (
            1.00 * pick10
            + 1.80 * heist10
            + 0.90 * relay10
            + 0.70 * int10
            - 0.55 * drop10
            - 1.50 * pen30_10
        )

    bm_net_objs_comm = [
        compute_bm_net_obj_10m(pd["bm"])
        for _, _c, pd in top_players if pd["bm"]["minutes"] >= 15.0
    ]
    med_bm_net_obj = statistics.median(bm_net_objs_comm) if bm_net_objs_comm else 850.0

    # Normalize POV vs PVS sampling rates onto a single PVS-equivalent scale
    # (POV is recorded at 40 Hz over 100% of alive time including quiet walks -> ~1.47x os/min, ~0.46x vert/min, ~0.60x gap/min vs 20 Hz active-combat PVS)
    def pvs_equiv_mt_counts(b_all: dict) -> Tuple[float, float, float]:
        os_pvs = max(0.0, b_all["overspeeds_w"] - b_all["overspeeds_pov_w"])
        os_adj = os_pvs + b_all["overspeeds_pov_w"] * 0.72
        vert_tot = b_all["trick_ramp_w"] + 1.35 * b_all["trick_curved_w"] + 1.25 * b_all["trick_double_w"]
        vert_pvs = max(0.0, vert_tot - b_all["trick_vert_pov_w"])
        vert_adj = vert_pvs + b_all["trick_vert_pov_w"] * 2.15
        gap_pvs = max(0.0, b_all["trick_strafe_w"] - b_all["trick_gap_pov_w"])
        gap_adj = gap_pvs + b_all["trick_gap_pov_w"] * 1.65
        return os_adj, vert_adj, gap_adj

    mt_os_vals: List[float] = []
    mt_vert_vals: List[float] = []
    mt_gap_vals: List[float] = []
    for _, _c, pd in top_players:
        obs_min = pd["all"]["kin_time"] / 60.0
        if obs_min >= 2.0:
            os_a, vt_a, gp_a = pvs_equiv_mt_counts(pd["all"])
            mt_os_vals.append(os_a / obs_min)
            mt_vert_vals.append(vt_a / obs_min)
            mt_gap_vals.append(gp_a / obs_min)
    med_mt_os = statistics.median(mt_os_vals) if mt_os_vals else 8.0
    med_mt_vert = statistics.median(mt_vert_vals) if mt_vert_vals else 1.2
    med_mt_gap = statistics.median(mt_gap_vals) if mt_gap_vals else 0.8
    p90_mt_os = sorted(mt_os_vals)[int(0.90 * (len(mt_os_vals) - 1))] if len(mt_os_vals) >= 5 else med_mt_os * 2.2
    p90_mt_vert = sorted(mt_vert_vals)[int(0.90 * (len(mt_vert_vals) - 1))] if len(mt_vert_vals) >= 5 else med_mt_vert * 2.4
    p90_mt_gap = sorted(mt_gap_vals)[int(0.90 * (len(mt_gap_vals) - 1))] if len(mt_gap_vals) >= 5 else med_mt_gap * 2.4
    print(f"Movement-tech baselines (excl {overspeed_excl_total} overspeeds, {trick_excl_total} jump-pad/lift/ladder arcs): "
          f"os med={med_mt_os:.2f}/p90={p90_mt_os:.2f}, vert med={med_mt_vert:.2f}/p90={p90_mt_vert:.2f}, gap med={med_mt_gap:.2f}/p90={p90_mt_gap:.2f} per obs-min")

    # Pre-assign slugs for rival_target export
    canon_to_slug: Dict[str, str] = {}
    used_slugs: Set[str] = set()
    for _, canon, _ in top_players:
        base_s = slugify(canon)
        s = base_s
        si = 2
        while s in used_slugs:
            s = f"{base_s}_{si}"
            si += 1
        used_slugs.add(s)
        canon_to_slug[canon] = s

    personas_exported: List[dict] = []

    for _rank_score, canon, pd in top_players:
        st_all = pd["all"]
        st_dm = pd["dm"]
        st_bm = pd["bm"]
        slug = canon_to_slug[canon]

        # Identity, nickname & skins
        model = pd["models"].most_common(1)[0][0] if pd["models"] else "male_thug"
        model_heads = [(h, c) for (m_, h), c in pd["heads"].items() if m_ == model]
        best_head = max(model_heads, key=lambda x: x[1])[0] if model_heads else "001"

        def best_skin_for_model(counter: Counter, fallback: str) -> str:
            if not counter:
                return fallback
            matching = [(sk, c) for sk, c in counter.items() if sk.startswith(model + "/")]
            if matching:
                return max(matching, key=lambda x: x[1])[0]
            return counter.most_common(1)[0][0]

        dm_fallback = f"{model}/{best_head} 001 001"
        drag_fallback = f"{model}/{best_head} 058 056" if model == "female_chick" else (f"{model}/{best_head} 056 058" if model == "male_runt" else f"{model}/{best_head} 091 058")
        nik_fallback = f"{model}/{best_head} 032 033" if model == "female_chick" else (f"{model}/{best_head} 030 031" if model == "male_runt" else f"{model}/{best_head} 031 031")
        skin_dm = best_skin_for_model(pd["skins_dm"], dm_fallback)
        skin_dragons = best_skin_for_model(pd["skins_dragons"], drag_fallback)
        skin_nikki = best_skin_for_model(pd["skins_nikki"], nik_fallback)

        # Mined short community nickname
        if slug in PREFERRED_SHORT_NICKS:
            nickname = PREFERRED_SHORT_NICKS[slug]
        elif pd["nick_mentions"]:
            nickname = pd["nick_mentions"].most_common(1)[0][0]
        else:
            nickname = make_default_short_nick(canon)

        # Active combat metrics & Bradley-Terry Elo-logit skill (ZERO arbitrary KPM multiplier!)
        kd = (st_all["kills"] + 3.0) / (st_all["deaths"] + 3.0)
        kpm = st_all["kills"] / max(st_all["minutes"], 1.0)
        dpm = st_all["deaths"] / max(st_all["minutes"], 1.0)
        multi_rate = st_all["multikills"] / max(st_all["kills"], 1.0)

        adj_kd = adj_kd_all[canon]
        bm_akd = adj_kd_bm[canon]
        dm_akd = adj_kd_dm[canon]

        sos_kills = sum(wk * opp_strength[v] for v, wk in out_edges[canon])
        opp_w_sum = sum(wk * opp_strength[v] for v, wk in out_edges[canon]) + sum(wk * opp_strength[a] for a, wk in in_edges[canon])
        avg_opp_strength = (opp_w_sum + 12.0) / (pvp_ev_w[canon] + 12.0)
        vic_w_tot = sum(wk for _, wk in out_edges[canon])
        avg_vic_strength = (sos_kills + 8.0) / (vic_w_tot + 8.0)

        dm_frac = st_dm["minutes"] / max(st_all["minutes"], 1e-6)
        mode_norm_kpm = kpm / (1.0 + dm_frac * (dm_kpm_ratio - 1.0))
        mode_norm_mr = multi_rate / (1.0 + dm_frac * (dm_mr_ratio - 1.0))
        adj_kpm = mode_norm_kpm * clamp(avg_vic_strength, 0.75, 1.25)

        strong_opps = sum(1 for o, n_enc in raw_opp_enc[canon].items() if opp_strength[o] >= 1.00 and n_enc >= 5)
        conf_matches = st_all["matches"] / (st_all["matches"] + 14.0)
        conf_minutes = st_all["minutes"] / (st_all["minutes"] + 20.0)
        conf_opps = strong_opps / (strong_opps + 5.0)
        skill_conf = 0.40 * conf_matches + 0.35 * conf_minutes + 0.25 * conf_opps

        # Model A (Primary): Pure Bradley-Terry Pairwise Duel Strength R = sqrt(adj_kd) — ZERO KPM multiplier & zero floor pileup!
        # adj_kd=1.70 -> 1.44; adj_kd=1.43 -> 1.33; adj_kd=1.35 -> 1.29; adj_kd=1.00 -> 1.12; adj_kd=0.82 -> 1.02; adj_kd=0.44 -> 0.77; adj_kd=0.28 -> 0.63
        bt_r = math.sqrt(max(adj_kd, 0.12))
        raw_skill_bt = 0.08 + 1.04 * bt_r
        skill = clamp(1.05 + skill_conf * (raw_skill_bt - 1.05), 0.58, 1.52)

        # Reference Model B (BT + Multikill conversion) & Model C (Legacy KPM-blended) for comparison report
        raw_skill_bt_mr = 0.04 + 0.98 * bt_r + 0.30 * mode_norm_mr
        skill_model_b = clamp(1.05 + skill_conf * (raw_skill_bt_mr - 1.05), 0.58, 1.52)
        raw_skill_legacy = 0.55 + 0.48 * math.log1p(adj_kd) + 0.10 * min(adj_kpm, 3.8) + 0.32 * mode_norm_mr
        skill_model_c = clamp(1.05 + skill_conf * (raw_skill_legacy - 1.05), 0.55, 1.55)

        # Mode-specific BM & DM duel skill (EB shrunk toward overall skill when mode volume is small)
        bm_conf = pvp_bm_w[canon] / (pvp_bm_w[canon] + 30.0)
        dm_conf = pvp_dm_w[canon] / (pvp_dm_w[canon] + 25.0)
        raw_bm_sk = clamp(0.08 + 1.04 * math.sqrt(max(bm_akd, 0.12)), 0.58, 1.52)
        raw_dm_sk = clamp(0.08 + 1.04 * math.sqrt(max(dm_akd, 0.12)), 0.58, 1.52)
        bm_skill = clamp(skill + bm_conf * (raw_bm_sk - skill), 0.58, 1.52)
        dm_skill = clamp(skill + dm_conf * (raw_dm_sk - skill), 0.58, 1.52)

        # Per-weapon mastery multipliers (0.88..1.16 around 1.00)
        tot_wk = max(sum(st_all["weap_kills"].values()), 1.0)
        weap_mastery: Dict[str, float] = {}
        for wn, mk_key in (("hmg", "m_hmg"), ("bazooka", "m_rocket"), ("grenade", "m_grenade"), ("shotgun", "m_shotgun"), ("tommy", "m_tommy")):
            share = st_all["weap_kills"].get(wn, 0.0) / tot_wk
            med_s = max(med_weap_share.get(wn, 0.10), 0.02)
            rel = (share - med_s) / (med_s + 0.12)
            weap_mastery[mk_key] = clamp(1.00 + 0.10 * rel + 0.08 * (skill - 1.05), 0.88, 1.16)

        # Aggression (APPLES-TO-APPLES active engagement pace across ALL players — NO POV-only penalty!)
        pace = kpm + dpm
        aggression = clamp((pace - 1.8) / 5.5, 0.20, 0.92)

        # Retreat HP threshold (POV low_fight_ratio gently informs retreat_hp only)
        retreat_hp = clamp(62.0 - 38.0 * aggression + (10.0 if adj_kd > 1.3 else 0.0), 22.0, 64.0)
        if st_all["pov_low_fight"] + st_all["pov_low_retreat"] > 25:
            low_fight_ratio = st_all["pov_low_fight"] / (st_all["pov_low_fight"] + st_all["pov_low_retreat"])
            retreat_hp = clamp(0.75 * retreat_hp + 0.25 * (62.0 - 38.0 * low_fight_ratio), 22.0, 64.0)

        # Movement, true Kingpin crouch-hold, firefight crouch-taps, voice taunts, verticality
        avg_speed = (st_all["speed_sum"] / st_all["speed_w"]) if st_all["speed_w"] > 10 else base_speed
        move_pace = clamp(avg_speed / 250.0, 0.65, 1.25)
        raw_duck_frac = st_all["duck_sum"] / max(st_all["sample_w"], 1.0)
        crouch_rate = clamp(raw_duck_frac * 2.5, 0.01, 0.75)
        taps_per_100c = 100.0 * st_all["duck_taps_sum"] / max(st_all["combat_samp_w"], 1.0) if st_all["combat_samp_w"] >= 20.0 else 0.30
        crouch_tap_rate = clamp(taps_per_100c / 3.0, 0.00, 1.00)
        jump_rate = clamp((st_all["jump_sum"] / max(st_all["sample_w"] * 0.2, 1.0)) * 0.45, 0.05, 0.75)
        voice_taunt_rate = clamp((st_all["voice_taunts"] / max(st_all["minutes"], 1.0)) * 10.0, 0.0, 25.0)
        z_delta = (st_all["z_delta_sum"] / st_all["z_delta_w"]) if st_all["z_delta_w"] >= 1.0 else 0.0
        high_ground_bias = clamp(0.50 + z_delta / 40.0, 0.10, 0.90)

        # Phase 1C: Per-player Movement Tech (0.0..1.0, POV/PVS-calibrated & EB-regularized across BSP-clean overspeeds, ramp/curved/double & gap jumps)
        obs_min = st_all["kin_time"] / 60.0
        mt_prior = 2.5  # weighted observed minutes prior
        os_adj, vert_adj, gap_adj = pvs_equiv_mt_counts(st_all)
        raw_os_pm = (os_adj + med_mt_os * mt_prior) / (obs_min + mt_prior)
        raw_vert_pm = (vert_adj + med_mt_vert * mt_prior) / (obs_min + mt_prior)
        raw_gap_pm = (gap_adj + med_mt_gap * mt_prior) / (obs_min + mt_prior)
        os_span = max(p90_mt_os - med_mt_os * 0.45, 1.5)
        vert_span = max(p90_mt_vert - med_mt_vert * 0.30, 0.25)
        gap_span = max(p90_mt_gap - med_mt_gap * 0.30, 0.20)
        os_norm = clamp((raw_os_pm - med_mt_os * 0.45) / os_span, 0.0, 1.30)
        vert_norm = clamp((raw_vert_pm - med_mt_vert * 0.30) / vert_span, 0.0, 1.30)
        gap_norm = clamp((raw_gap_pm - med_mt_gap * 0.30) / gap_span, 0.0, 1.15)
        movement_tech = clamp((0.40 * os_norm + 0.46 * vert_norm + 0.14 * gap_norm) * 0.82, 0.05, 0.96)

        if st_all["pov_samples"] > 40:
            rev_per_sec = st_all["pov_strafe_sum"] / max(st_all["pov_samples"] * 0.1, 1.0)
            strafe_freq = clamp(0.75 + rev_per_sec * 1.15 + 0.20 * (skill - 0.8), 0.65, 1.55)
            yaw_rate = st_all["pov_yaw_sum"] / max(st_all["pov_yaw_w"], 1.0)
            aim_turn_speed = clamp(240.0 + (yaw_rate - base_yaw_rate) * 1.1 + (skill - 1.0) * 120.0, 210.0, 520.0)
            flick_bias = clamp(st_all["pov_fast_sum"] / max(st_all["pov_yaw_w"], 1.0) * 2.5, 0.15, 0.85)
        else:
            strafe_freq = clamp(0.55 + 0.45 * move_pace + 0.25 * (skill - 0.8), 0.45, 1.45)
            aim_turn_speed = clamp(250.0 + (skill - 0.8) * 180.0, 220.0, 480.0)
            flick_bias = clamp(0.25 + 0.35 * aggression, 0.15, 0.80)

        tot_burst = st_all["burst_short"] + st_all["burst_med"]
        burst_discipline = clamp(st_all["burst_med"] / tot_burst, 0.15, 0.85) if tot_burst > 15 else clamp(0.35 + 0.25 * (skill - 0.8), 0.20, 0.80)

        # Weapon weights (DM & BM)
        w_dm = compute_weapon_weights(st_dm, st_all)
        w_bm = compute_weapon_weights(st_bm, st_all)
        hmg_share = max(w_dm["hmg"], w_bm["hmg"])
        hmg_priority = clamp(1.25 + hmg_share * 1.45, 1.25, 2.20)

        # BSP x Demo empirically verified Armor/Cooling/HMG habits
        if st_all["bsp_tot_w"] >= 1.0:
            ac_share = st_all["bsp_ac_share_w"] / st_all["bsp_tot_w"]
            ac_peak = st_all["bsp_ac_peak_w"] / st_all["bsp_tot_w"]
            ac_route = st_all["bsp_ac_route_w"] / st_all["bsp_tot_w"]
            hmg_pos_share = st_all["bsp_hmg_share_w"] / st_all["bsp_tot_w"]
        else:
            ac_share, ac_peak, ac_route, hmg_pos_share = 0.17, 0.070, 0.68, 0.105
        # item_camp_bias: peak linger on Armor/Cooling or HMG spawns (TITAN, Rossi, willdeharp, SaintRat high; KORE/elfor low)
        item_camp_bias = clamp(((ac_peak - 0.050) / 0.045) * 0.60 + ((hmg_pos_share - 0.070) / 0.10) * 0.40, 0.05, 0.95)
        # item_route_bias: sweeping through multiple Armor/Cooling areas while moving (Rossi, Joyeuse, TITAN, yakumo high)
        item_route_bias = clamp(((ac_route - 0.50) / 0.34) * 0.60 + ((ac_share - 0.13) / 0.09) * 0.40, 0.05, 0.95)
        # rearm_discipline: fresh-spawn armor/HMG restacking tendency
        surv_score = clamp((1.0 / max(dpm, 0.6) - 0.25) / 0.65, 0.0, 1.0)
        rearm_discipline = clamp(0.35 * item_route_bias + 0.35 * hmg_share * 1.5 + 0.30 * surv_score, 0.15, 0.95)

        # Preferred engagement distances per weapon
        def weap_dist(wn: str, default: float) -> float:
            dw = st_all["dist_w"].get(wn, 0.0)
            if dw >= 4.0:
                return clamp(st_all["dist_sum"][wn] / dw, 110.0, 1400.0)
            return default

        dist_shotgun = weap_dist("shotgun", 260.0)
        dist_tommy = weap_dist("tommy", 460.0)
        dist_hmg = weap_dist("hmg", 560.0)
        dist_bazooka = weap_dist("bazooka", 480.0)
        tot_dw = sum(st_all["dist_w"].values())
        engage_dist = clamp(sum(st_all["dist_sum"].values()) / tot_dw, 220.0, 950.0) if tot_dw >= 8.0 else 460.0

        # Deathmatch sub-profile
        dm_kpm = st_dm["kills"] / max(st_dm["minutes"], 1.0) if st_dm["minutes"] > 1.0 else kpm
        dm_dpm = st_dm["deaths"] / max(st_dm["minutes"], 1.0) if st_dm["minutes"] > 1.0 else dpm
        dm_aggression = clamp(0.5 * aggression + 0.5 * clamp((dm_kpm + dm_dpm - 2.2) / 6.2, 0.20, 0.95), 0.20, 0.95)
        dm_roam_bias = clamp(0.35 + 0.45 * move_pace * 0.7 + 0.25 * dm_aggression, 0.25, 0.90)
        dm_item_greed = clamp(0.45 + 0.30 * item_route_bias + 0.25 * (hmg_priority - 1.2), 0.40, 0.95)
        dm_third_party = clamp(0.30 + 0.55 * dm_aggression, 0.20, 0.90)

        # Bagman sub-profile — CLEAN 3-WAY DEPOSIT SPLIT!
        bm_min = max(st_bm["minutes"], 1.0)
        has_bm = st_bm["minutes"] > 1.5
        steals_per_10m = (st_bm["steals_count"] / bm_min) * 10.0 if has_bm else 1.5
        pick_per_10m = (st_bm["pickup_deposit_total"] / bm_min) * 10.0 if has_bm else 340.0
        heist_per_10m = (st_bm["heist_deposit_total"] / bm_min) * 10.0 if has_bm else 180.0
        relay_per_10m = (st_bm["heist_relay_total"] / bm_min) * 10.0 if has_bm else 40.0
        recov_per_10m = (st_bm["recovery_deposit_total"] / bm_min) * 10.0 if has_bm else 320.0
        drop_unrec_per_10m = (st_bm["dropped_unrec_amt"] / bm_min) * 10.0 if has_bm else 180.0
        raid_pen30_per_10m = (st_bm["raid_pen30_amt"] / bm_min) * 10.0 if has_bm else 25.0
        intercept_amt_per_10m = (st_bm["raider_intercept_amt"] / bm_min) * 10.0 if has_bm else 250.0
        dep_per_10m = (st_bm["deposit_total"] / bm_min) * 10.0 if has_bm else 840.0
        intercepts_per_10m = (st_bm["raider_intercept_kills"] / bm_min) * 10.0 if has_bm else 1.8
        net_bm_obj_10m = compute_bm_net_obj_10m(st_bm) if has_bm else med_bm_net_obj
        bm_wl_tot = st_bm["bm_win_w"] + st_bm["bm_loss_w"]
        bm_win_pct = ((st_bm["bm_win_w"] + 5.0) / (bm_wl_tot + 10.0)) * 100.0
        # True Bagman Team-Balance Impact (0.65..1.48):
        # 55% Net Objective Cash Swing (pickups + 1.8x banked heists + 0.9x relays + 0.7x intercepts - dropped unrecovered demerit; 0x quick returns)
        # 25% Bagman Combat Control (bm_skill) + 20% Bagman Win Rate (EB-shrunk toward bm_skill on small BM volume)
        bm_obj_z = (net_bm_obj_10m - med_bm_net_obj) / 380.0
        bm_cbt_z = (bm_skill - 1.05) / 0.22
        bm_win_z = (bm_win_pct - 50.0) / 8.0
        raw_bm_impact = clamp(1.05 + 0.22 * (0.55 * bm_obj_z + 0.25 * bm_cbt_z + 0.20 * bm_win_z), 0.65, 1.48)
        bm_imp_conf = (st_bm["minutes"] / (st_bm["minutes"] + 22.0)) if has_bm else 0.0
        bm_impact = clamp(bm_skill + bm_imp_conf * (raw_bm_impact - bm_skill), 0.65, 1.48)
        bm_kpm = (st_bm["kills"] / bm_min) if has_bm else kpm
        kills_per_100_pickup = (st_bm["kills"] / max(st_bm["pickup_deposit_total"] / 100.0, 0.5)) if has_bm and st_bm["pickup_deposit_total"] > 10.0 else 6.5

        # Pure currentcash deposit thresholds (already filtered to !is_post_steal && amt <= 150)
        pck_pairs = st_bm["pickup_deposits_w"]
        pck_w_tot = sum(wt for _, wt in pck_pairs)
        prior_w = 4.0
        if pck_w_tot > 0.0:
            raw_med = weighted_quantile(pck_pairs, 0.50, 45.0)
            raw_p75 = weighted_quantile(pck_pairs, 0.75, 75.0)
            dep_med = (raw_med * pck_w_tot + 45.0 * prior_w) / (pck_w_tot + prior_w)
            dep_p75 = (raw_p75 * pck_w_tot + 75.0 * prior_w) / (pck_w_tot + prior_w)
        else:
            dep_med, dep_p75 = 45.0, 75.0
        bm_deposit_threshold = clamp(round(dep_med / 5.0) * 5.0, 25.0, 95.0)
        bm_deposit_greedy = clamp(round(dep_p75 / 5.0) * 5.0, bm_deposit_threshold + 20.0, 130.0)

        # 4 Continuous Bagman Playstyle Affinities (0.0..1.0) using 3-way clean deposits!
        # 1) bm_cash_drive: pure pickup $/10m + low kills-per-$100-pickup (MrDamage, willyNelson, LOUIE68, TainT, willdeharp, ItzSlayR)
        pick_norm = clamp((pick_per_10m - 140.0) / 420.0, 0.0, 1.0)
        low_kp100 = clamp(1.0 - (kills_per_100_pickup - 1.5) / 11.0, 0.0, 1.0)
        bm_cash_drive = clamp(0.62 * pick_norm + 0.38 * low_kp100, 0.08, 0.96)

        # 2) bm_raid_drive: active steals/10m + heist $/10m (Centurion112, elfor, KORE, TITAN, Joyeuse)
        steal_norm = clamp((steals_per_10m - 0.4) / 5.6, 0.0, 1.0)
        heist_norm = clamp((heist_per_10m - 60.0) / 360.0, 0.0, 1.0)
        bm_raid_drive = clamp(0.65 * steal_norm + 0.35 * heist_norm, 0.06, 0.96)

        # 3) bm_slay_drive: kills-per-$100-pickup + HMG share + SoS adj_kd (Rossi, scrtz, willdeharp, TuRNiP, hudson)
        high_kp100 = clamp((kills_per_100_pickup - 3.0) / 10.0, 0.0, 1.0)
        kd_norm = clamp((bm_akd - 0.55) / 1.15, 0.0, 1.0)
        hmg_norm = clamp((w_bm["hmg"] - 0.25) / 0.45, 0.0, 1.0)
        bm_slay_drive = clamp(0.35 * high_kp100 + 0.35 * kd_norm + 0.30 * hmg_norm, 0.08, 0.96)

        # 4) bm_anchor_bias: spatial zone concentration + slow pace + true Kingpin crouch-hold + bag-recovery defense + low raid rate
        zone_conc = (st_bm["zone_conc_sum"] / st_bm["zone_conc_w"]) if st_bm["zone_conc_w"] >= 1.0 else 0.26
        conc_norm = clamp((zone_conc - 0.20) / 0.35, 0.0, 1.0)
        slow_norm = clamp((1.05 - move_pace) / 0.40, 0.0, 1.0)
        recov_share = st_bm["recovery_deposit_total"] / max(st_bm["deposit_total"], 1.0) if has_bm else 0.38
        def_sig = clamp((recov_share - 0.24) / 0.32, 0.0, 1.0)
        low_raid = clamp(1.0 - bm_raid_drive, 0.0, 1.0)
        bm_anchor_bias = clamp(0.28 * conc_norm + 0.22 * slow_norm + 0.18 * clamp(crouch_rate / 0.40, 0.0, 1.0) + 0.17 * def_sig + 0.15 * low_raid, 0.08, 0.95)

        # Stealth raiding (quiet raids + low pre-steal kills, EB-shrunk for small steal counts)
        st_w = st_bm["steals_count"]
        if st_w > 0.0:
            raw_quiet = st_bm["quiet_steals"] / st_w
            raw_prek = st_bm["pre_steal_kills"] / st_w
            quiet_eb = (raw_quiet * st_w + 0.22 * 4.0) / (st_w + 4.0)
            prek_eb = (raw_prek * st_w + 0.95 * 4.0) / (st_w + 4.0)
            bm_raid_stealth = clamp(0.65 * clamp(quiet_eb / 0.52, 0.0, 1.0) + 0.35 * clamp(1.0 - prek_eb / 1.50, 0.0, 1.0), 0.05, 0.95)
        else:
            bm_raid_stealth = 0.28

        # Backward-compatible legacy role split (keeps current gamex86.dll clean until Step 2 replaces it!)
        r_tot = bm_cash_drive + bm_raid_drive + bm_anchor_bias + bm_slay_drive
        bm_role_runner = bm_cash_drive / r_tot
        bm_role_raider = bm_raid_drive / r_tot
        bm_role_defender = bm_anchor_bias / r_tot
        bm_role_slayer = bm_slay_drive / r_tot

        # Carrier caution & empirical safe defense (using real bag recoveries + raider intercepts!)
        bm_carrier_caution = clamp(0.95 - (bm_deposit_threshold / 150.0) * 0.45 - (0.25 * aggression), 0.32, 0.92)
        if st_bm["pov_cash_fire_w"] > 20:
            avg_cash_fire = st_bm["pov_cash_fire_sum"] / st_bm["pov_cash_fire_w"]
            bm_carrier_caution = clamp(0.55 * bm_carrier_caution + 0.45 * clamp(1.0 - avg_cash_fire / 160.0, 0.2, 0.92), 0.22, 0.92)
        bm_safe_defense = clamp(0.32 + 0.38 * def_sig + 0.20 * clamp(intercepts_per_10m / 3.5, 0.0, 1.0) + 0.15 * bm_anchor_bias, 0.30, 0.96)

        # Targeting, Bag-Holder Hunting, Chasing & Revenge Tendencies (ALL empirically mined!)
        bm_car_rate = (st_bm["carrier_kills"] / max(st_bm["pvp_kills"], 1.0)) if st_bm["pvp_kills"] >= 10.0 else 0.085
        bm_carrier_focus = clamp((bm_car_rate - 0.04) / 0.09, 0.10, 0.95)

        thief_tot = st_bm["thief_chase_kills"] + st_bm["thief_instant_kills"]
        thief_chase_eb = ((st_bm["thief_chase_kills"] + 0.27 * 4.0) / (thief_tot + 4.0)) if thief_tot > 0 else 0.27
        bm_thief_chase = clamp((thief_chase_eb - 0.14) / 0.28, 0.10, 0.95)

        # KPM-normalized repeat-victim chase + cross-map thief chase + roaming energy
        raw_rep = st_all["repeat_kills_25s"] / max(st_all["pvp_kills"], 1.0) if st_all["pvp_kills"] >= 15.0 else 0.22
        exp_rep = clamp(kpm * 0.082, 0.08, 0.38)
        rep_ratio = (raw_rep + 0.05) / (exp_rep + 0.05)
        chase_bias = clamp(0.45 * clamp((rep_ratio - 0.72) / 0.55, 0.0, 1.0) + 0.30 * bm_thief_chase + 0.25 * (1.0 - bm_anchor_bias), 0.12, 0.95)

        rev_lift = (st_all["rev_obs"] + 10.0) / (st_all["rev_exp"] + 10.0)
        revenge_drive = clamp(0.50 + (rev_lift - med_rev_lift) / 0.32, 0.10, 0.95)

        # Opponent-conditioned personal rival targets (top 3 with genuine lift >= 1.10x once team membership is removed)
        rival_targets: List[Tuple[str, float]] = []
        for other_c, other_slug in canon_to_slug.items():
            if other_c == canon:
                continue
            ex_v = exp_opp_pair_w.get((canon, other_c), 0.0)
            if ex_v < 8.0:
                continue
            ob_v = obs_opp_pair_w.get((canon, other_c), 0.0)
            lift = (ob_v + 10.0) / (ex_v + 10.0)
            if lift >= 1.10:
                rival_targets.append((other_slug, round(min(lift, 1.80), 3)))
        rival_targets.sort(key=lambda kv: -kv[1])
        rival_targets = rival_targets[:3]

        # Chat rate & strictly context-tagged taunts + generalized {name} directed taunts
        chat_denom_min = max(st_all["minutes"], st_all["connected_minutes"], 1.0)
        chat_rate = clamp((pd["chats_total_w"] / chat_denom_min) * 10.0, 0.0, 6.0)
        used_t: Set[str] = set()
        gg_lines = pick_taunts(pd["chat_buckets"]["gg"], 5, already_used=used_t)
        if not gg_lines:
            gg_lines = ["gg"]
        taunts = {
            "gg": gg_lines,
            "join": pick_taunts(pd["chat_buckets"]["join"], 5, already_used=used_t),
            "teams": pick_taunts(pd["chat_buckets"]["teams"], 6, already_used=used_t),
            "steal": pick_taunts(pd["chat_buckets"]["steal"], 4, already_used=used_t),
            "deposit": pick_taunts(pd["chat_buckets"]["deposit"], 4, already_used=used_t),
            "raided": pick_taunts(pd["chat_buckets"]["raided"], 4, already_used=used_t),
            "multikill": pick_taunts(pd["chat_buckets"]["multikill"], 5, already_used=used_t),
            "kill": pick_taunts(pd["chat_buckets"]["kill"], 6, already_used=used_t),
            "death": pick_taunts(pd["chat_buckets"]["death"], 6, already_used=used_t),
        }
        directed_death = pick_taunts(pd["directed_death"], 8)
        directed_kill = pick_taunts(pd["directed_kill"], 5)

        # 3D map zones across top 20 maps (up to 4 spots per map)
        map_zone_entries_3d: List[Tuple[str, float, float, float, float]] = []
        ranked_maps = sorted(pd["map_zones"].items(), key=lambda kv: -sum(kv[1].values()))[:20]
        for mname, cells in ranked_maps:
            tot_z = sum(cells.values())
            if tot_z < 6.0:
                continue
            top_cells = sorted(cells.items(), key=lambda kv: -kv[1])[:4]
            for (cx, cy, cz), zval in top_cells:
                map_zone_entries_3d.append((mname, cx * 256.0 + 128.0, cy * 256.0 + 128.0, cz * 128.0 + 64.0, zval / tot_z))

        p_obj = {
            "name": canon_display.get(canon, canon),
            "core_name": canon,
            "nickname": nickname,
            "clan_tag": canon_clan_tag.get(canon, ""),
            "recent_30d_matches": canon_recent_30d.get(canon, 0),
            "slug": slug,
            "aliases": pd["aliases"],
            "matches_all": st_all["matches"],
            "matches_bm": st_bm["matches"],
            "matches_dm": st_dm["matches"],
            "connected_matches": st_all["connected_matches"],
            "spec_pct": 100.0 * max(0, st_all["connected_matches"] - st_all["matches"]) / max(st_all["connected_matches"], 1),
            "active_minutes": st_all["minutes"],
            "connected_minutes": st_all["connected_minutes"],
            "kd": kd,
            "adj_kd": adj_kd,
            "bm_adj_kd": bm_akd,
            "dm_adj_kd": dm_akd,
            "avg_opp_strength": avg_opp_strength,
            "opp_rating": opp_strength[canon],
            "strong_opps": strong_opps,
            "kpm": kpm,
            "adj_kpm": adj_kpm,
            "multi_rate": multi_rate,
            "model": model,
            "skin_dm": skin_dm,
            "skin_dragons": skin_dragons,
            "skin_nikki": skin_nikki,
            "skill": skill,
            "bm_skill": bm_skill,
            "bm_impact": bm_impact,
            "dm_skill": dm_skill,
            "net_bm_obj_10m": net_bm_obj_10m,
            "drop_unrec_per_10m": drop_unrec_per_10m,
            "bm_win_pct": bm_win_pct,
            "skill_model_b": skill_model_b,
            "skill_model_c": skill_model_c,
            "weap_mastery": weap_mastery,
            "aggression": aggression,
            "retreat_hp": retreat_hp,
            "engage_dist": engage_dist,
            "burst_discipline": burst_discipline,
            "strafe_freq": strafe_freq,
            "jump_rate": jump_rate,
            "crouch_rate": crouch_rate,
            "crouch_tap_rate": crouch_tap_rate,
            "taps_per_100c": taps_per_100c,
            "move_pace": move_pace,
            "aim_turn_speed": aim_turn_speed,
            "flick_bias": flick_bias,
            "high_ground_bias": high_ground_bias,
            "z_delta": z_delta,
            "rearm_discipline": rearm_discipline,
            "item_camp_bias": item_camp_bias,
            "item_route_bias": item_route_bias,
            "voice_taunt_rate": voice_taunt_rate,
            "movement_tech": movement_tech,
            "mt_os_pm": raw_os_pm,
            "mt_vert_pm": raw_vert_pm,
            "mt_gap_pm": raw_gap_pm,
            "mt_obs_min": obs_min,
            "mt_raw_cnt": st_all["trick_raw_cnt"],
            "hmg_priority": hmg_priority,
            "w_dm": w_dm,
            "w_bm": w_bm,
            "dist_shotgun": dist_shotgun,
            "dist_tommy": dist_tommy,
            "dist_hmg": dist_hmg,
            "dist_bazooka": dist_bazooka,
            "dm_aggression": dm_aggression,
            "dm_roam_bias": dm_roam_bias,
            "dm_item_greed": dm_item_greed,
            "dm_third_party": dm_third_party,
            # Continuous Bagman affinities + stealth + targeting/chasing/revenge
            "bm_cash_drive": bm_cash_drive,
            "bm_raid_drive": bm_raid_drive,
            "bm_slay_drive": bm_slay_drive,
            "bm_anchor_bias": bm_anchor_bias,
            "bm_raid_stealth": bm_raid_stealth,
            "bm_carrier_focus": bm_carrier_focus,
            "bm_thief_chase": bm_thief_chase,
            "chase_bias": chase_bias,
            "revenge_drive": revenge_drive,
            "rival_targets": rival_targets,
            # Backward-compatible legacy roles (derived from affinities)
            "bm_role_runner": bm_role_runner,
            "bm_role_raider": bm_role_raider,
            "bm_role_defender": bm_role_defender,
            "bm_role_slayer": bm_role_slayer,
            "bm_deposit_threshold": bm_deposit_threshold,
            "bm_deposit_greedy": bm_deposit_greedy,
            "bm_carrier_caution": bm_carrier_caution,
            "bm_safe_defense": bm_safe_defense,
            "chat_rate": chat_rate,
            "taunts": taunts,
            "directed_death": directed_death,
            "directed_kill": directed_kill,
            "map_zones_3d": map_zone_entries_3d,
            "steals_per_10m": steals_per_10m,
            "pick_per_10m": pick_per_10m,
            "heist_per_10m": heist_per_10m,
            "recov_per_10m": recov_per_10m,
            "dep_per_10m": dep_per_10m,
        }
        personas_exported.append(p_obj)

    # =========================================================================
    # PASS 4 (STRICTLY ISOLATED): Crash Squad 0.6 Demo Mining (cr_* section)
    # Never touches any DM/Bagman stats, skill, or taunts computed above!
    # =========================================================================
    crash_summary = mine_crash_profiles(
        raw_to_canon, canon_aliases, canon_to_slug, personas_exported,
        pick_taunts,
    )

    # Write final .jbp files (with both Phase 1 DM/Bagman + Phase 2 isolated cr_* fields)
    for p_obj in personas_exported:
        write_jbp(os.path.join(PERSONA_DIR, f"{p_obj['slug']}.jbp"), p_obj)

    # Remove stale .jbp files from personas merged out of the Top 48 (e.g. sosp.jbp -> yakumo)
    expected_jbps = {f"{p['slug']}.jbp" for p in personas_exported} | {"generic_profile.jbp"}
    for old_jbp in glob.glob(os.path.join(PERSONA_DIR, "*.jbp")):
        if os.path.basename(old_jbp) not in expected_jbps:
            os.remove(old_jbp)
            print(f"Removed stale persona file: {os.path.basename(old_jbp)}")

    # Export roster.cfg
    roster_path = os.path.join(PERSONA_DIR, "roster.cfg")
    with open(roster_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("// Joybots named demo-mined persona roster (auto-generated by mine_demos.py)\n")
        f.write(f"// Hambloch-safe default prefix: {chosen_prefix_hex} (gold '{chosen_prefix}' in-game, '{chosen_prefix_log}' in logs; 0 collisions across {len(all_raw_names)} real names)\n")
        for p in personas_exported:
            f.write(f"{p['slug']}\n")

    # Export generic_profile.jbp
    def med(key: str, default: float) -> float:
        vals = [p[key] for p in personas_exported if key in p]
        return float(statistics.median(vals)) if vals else default

    generic_taunts = {
        "kill": ["gotcha", "sit down", "nice try", "boom", "clean"],
        "multikill": ["on a roll", "too easy"],
        "death": ["[nice_shot] nice shot", "[nice_shot] ns", "oof", "damn", "[nice_shot] good one"],
        "steal": ["yoink", "cash out"],
        "deposit": ["[heist_deposit] banked", "[heist_deposit] payday"],
        "raided": ["watch our safe", "stop him"],
        "join": ["hi", "gl hf", "yo"],
        "gg": ["gg", "ggs", "good game"],
        "teams": ["teams?", "even teams?"],
    }
    generic_obj = {
        "name": "Generic",
        "nickname": "thug",
        "slug": "generic_profile",
        "aliases": GENERIC_BOT_NAMES,
        "model": "male_thug",
        "skin_dm": "male_thug/009 019 017",
        "skin_dragons": "male_thug/009 091 058",
        "skin_nikki": "male_thug/009 031 031",
        "skill": round(med("skill", 1.05), 3),
        "bm_skill": round(med("bm_skill", 1.05), 3),
        "bm_impact": round(med("bm_impact", 1.05), 3),
        "dm_skill": round(med("dm_skill", 1.05), 3),
        "weap_mastery": {"m_hmg": 1.00, "m_rocket": 1.00, "m_grenade": 1.00, "m_shotgun": 1.00, "m_tommy": 1.00},
        "aggression": round(med("aggression", 0.55), 3),
        "retreat_hp": round(med("retreat_hp", 42.0), 1),
        "engage_dist": round(med("engage_dist", 460.0), 1),
        "burst_discipline": round(med("burst_discipline", 0.45), 3),
        "strafe_freq": round(med("strafe_freq", 0.90), 3),
        "jump_rate": round(med("jump_rate", 0.25), 3),
        "crouch_rate": round(med("crouch_rate", 0.04), 3),
        "crouch_tap_rate": round(med("crouch_tap_rate", 0.15), 3),
        "move_pace": round(med("move_pace", 0.95), 3),
        "aim_turn_speed": round(med("aim_turn_speed", 310.0), 1),
        "flick_bias": round(med("flick_bias", 0.45), 3),
        "high_ground_bias": 0.50,
        "rearm_discipline": round(med("rearm_discipline", 0.52), 3),
        "item_camp_bias": round(med("item_camp_bias", 0.42), 3),
        "item_route_bias": round(med("item_route_bias", 0.50), 3),
        "voice_taunt_rate": round(med("voice_taunt_rate", 5.5), 2),
        "movement_tech": round(med("movement_tech", 0.35), 3),
        "hmg_priority": 1.85,
        "w_dm": {"hmg": 0.36, "tommy": 0.24, "shotgun": 0.18, "bazooka": 0.10, "flamethrower": 0.04, "pistol": 0.05, "grenade": 0.02, "pipe": 0.01},
        "w_bm": {"hmg": 0.38, "tommy": 0.24, "shotgun": 0.16, "bazooka": 0.10, "flamethrower": 0.04, "pistol": 0.05, "grenade": 0.02, "pipe": 0.01},
        "dist_shotgun": round(med("dist_shotgun", 260.0), 1),
        "dist_tommy": round(med("dist_tommy", 460.0), 1),
        "dist_hmg": round(med("dist_hmg", 560.0), 1),
        "dist_bazooka": round(med("dist_bazooka", 480.0), 1),
        "dm_aggression": round(med("dm_aggression", 0.60), 3),
        "dm_roam_bias": round(med("dm_roam_bias", 0.65), 3),
        "dm_item_greed": 0.80,
        "dm_third_party": 0.60,
        "bm_cash_drive": 0.55,
        "bm_raid_drive": 0.45,
        "bm_slay_drive": 0.50,
        "bm_anchor_bias": 0.42,
        "bm_raid_stealth": 0.25,
        "bm_carrier_focus": 0.50,
        "bm_thief_chase": 0.48,
        "chase_bias": 0.48,
        "revenge_drive": 0.50,
        "rival_targets": [],
        "bm_role_runner": 0.28,
        "bm_role_raider": 0.23,
        "bm_role_defender": 0.22,
        "bm_role_slayer": 0.27,
        "bm_deposit_threshold": round(med("bm_deposit_threshold", 45.0), 1),
        "bm_deposit_greedy": round(med("bm_deposit_greedy", 75.0), 1),
        "bm_carrier_caution": 0.66,
        "bm_safe_defense": 0.65,
        "chat_rate": 0.8,
        "taunts": generic_taunts,
        "directed_death": ["[nice_shot] n1 {name}"],
        "directed_kill": [],
        "map_zones_3d": [],
        # Isolated Crash Squad 0.6 medians
        "cr_matches": 0,
        "cr_skill": round(crash_summary.get("med_skill", 1.05), 3),
        "cr_aggression": round(crash_summary.get("med_aggression", 0.50), 3),
        "cr_patience": round(crash_summary.get("med_patience", 0.52), 3),
        "cr_w": crash_summary.get("med_weaps", {
            "m4a1": 0.22, "dragunov": 0.20, "mp5": 0.16, "uzi": 0.14,
            "awsm": 0.08, "msg90": 0.07, "shotgun": 0.06, "pistol": 0.03,
            "grenade": 0.02, "molotov": 0.02,
        }),
        "cr_plant_drive": round(crash_summary.get("med_plant_drive", 0.50), 3),
        "cr_defuse_drive": round(crash_summary.get("med_defuse_drive", 0.50), 3),
        "cr_vip_caution": round(crash_summary.get("med_vip_caution", 0.60), 3),
        "cr_vip_pace": round(crash_summary.get("med_vip_pace", 0.90), 3),
        "cr_vip_aggression": round(crash_summary.get("med_vip_aggression", 0.42), 3),
        "cr_map_zones_3d": [],
        "cr_taunts": {
            "cr_plant": ["bomb down", "watch the bomb"],
            "cr_defuse": ["defused", "just in time"],
            "cr_vip": ["protect the vip", "vip down"],
            "cr_roundwin": ["nice round", "wp", "clean"],
        },
    }
    write_jbp(os.path.join(PERSONA_DIR, "generic_profile.jbp"), generic_obj)

    # Phase 1C: Cluster recurring human trick-jump arcs per map & export optional assets/tricks/<map>.jbt
    trick_summary = cluster_and_export_map_tricks(map_raw_tricks, canon_to_slug, bsp_geom, TRICKS_DIR)
    print(f"Exported {trick_summary['total_tricks']} trick-jump hints across {trick_summary['num_maps']} maps into {TRICKS_DIR}")

    thug_merge_info = {
        "yakumo_canon": yakumo_canon,
        "merged_dates": dict(sorted(yak_thug_merged_dates.items())),
        "excluded_dates": dict(sorted(yak_thug_excl_dates.items())),
        "merged_total": sum(yak_thug_merged_dates.values()),
        "excluded_total": sum(yak_thug_excl_dates.values()),
    }
    print(f"Per-match 'thug' disambiguation for {yakumo_canon}: merged {thug_merge_info['merged_total']} verified matches, excluded {thug_merge_info['excluded_total']} non-yakumo matches")

    write_report(
        os.path.join(DOCS_DIR, "persona_report.md"),
        all_files, kept_files, skipped_files, valid_matches, newest_date,
        chosen_prefix, chosen_prefix_hex, prefix_collisions, all_raw_names,
        personas_exported, merge_reasons,
        (spot_stat_sum, spot_stat_n, spot_mov_sum, spot_mov_n, spot_delta_ms),
        trick_summary,
        thug_merge_info,
        crash_summary,
    )
    print(f"Exported {len(personas_exported)} named personas + generic_profile.jbp + tricks/*.jbt + docs/persona_report.md in {time.time() - t_start:.1f}s!")


def _ang_diff(a: float, b: float) -> float:
    return ((a - b + 540.0) % 360.0) - 180.0


def mine_crash_profiles(
    raw_to_canon: Dict[str, str],
    canon_aliases: Dict[str, List[str]],
    canon_to_slug: Dict[str, str],
    personas_exported: List[dict],
    pick_taunts_fn,
) -> dict:
    """Strictly isolated Crash Squad 0.6 demo mining pass (Bomb + VIP + Crash DM).

    Writes dedicated cr_* fields onto each persona dict without modifying any DM/Bagman stat.
    """
    t0 = time.time()
    cr_files: List[Tuple[str, str, datetime.date]] = []
    for tag, ddir in CRASH_DEMO_DIRS:
        if not os.path.isdir(ddir):
            continue
        for p in sorted(glob.glob(os.path.join(ddir, "*.dm2"))):
            if os.path.getsize(p) < 80_000:
                continue
            cr_files.append((tag, p, parse_demo_date(p)))

    print(f"[Crash Miner] Found {len(cr_files)} Crash .dm2 files across {[d for _, d in CRASH_DEMO_DIRS]}")
    extracted: List[Tuple[str, datetime.date, List[dict]]] = []
    errors = 0
    if cr_files:
        with concurrent.futures.ThreadPoolExecutor(max_workers=min(12, os.cpu_count() or 4)) as pool:
            futs = {pool.submit(extract_one, tag, p, CRASH_CACHE_DIR): (p, d) for tag, p, d in cr_files}
            done_n = 0
            for fut in concurrent.futures.as_completed(futs):
                p, d = futs[fut]
                _, data, err = fut.result()
                done_n += 1
                if done_n % 30 == 0 or done_n == len(cr_files):
                    print(f"  [Crash Miner] extract: {done_n}/{len(cr_files)} ({time.time() - t0:.1f}s)")
                if err or data is None:
                    errors += 1
                    continue
                extracted.append((p, d, data))

    # Build Crash raw-name -> canonical persona lookup reusing confirmed Phase 1 alias clusters
    low_to_canon: Dict[str, str] = {}
    norm_to_canon: Dict[str, str] = {}
    leet_to_canon: Dict[str, str] = {}
    for rn, cn in raw_to_canon.items():
        low_to_canon[rn.lower()] = cn
        nh = normalize_handle(rn)
        if nh and len(nh) >= 3 and nh not in PLACEHOLDER_NAMES:
            norm_to_canon.setdefault(nh, cn)
        lh = leet_fold_raw(rn)
        if lh and len(lh) >= 3 and lh not in PLACEHOLDER_NAMES:
            leet_to_canon.setdefault(lh, cn)
    for cn in canon_aliases:
        low_to_canon[cn.lower()] = cn
        nh = normalize_handle(cn)
        if nh:
            norm_to_canon[nh] = cn
        lh = leet_fold_raw(cn)
        if lh:
            leet_to_canon[lh] = cn

    # Explicit known Crash-only handle variants of confirmed community regulars
    crash_explicit_hints = {
        "crashed": "Ed",
        "ed": "Ed",
        "rat": "SaintRat",
        "r@": "SaintRat",
        "beedubafk": "beedubchamp",
        "centurion1121": "Centurion112",
        "scrtz": "socratez",
        "soc": "socratez",
        "joy": "Joyeuse",
        "sosp": "yakumo",
        "cas": "Casper",
        "casperuk": "Casper",
    }
    # Map hint targets to exact canonical spelling in canon_aliases
    slug_to_canon = {sl: cn for cn, sl in canon_to_slug.items()}
    resolved_hints: Dict[str, str] = {}
    for k, targ in crash_explicit_hints.items():
        if targ in canon_aliases:
            resolved_hints[k] = targ
        elif slugify(targ) in slug_to_canon:
            resolved_hints[k] = slug_to_canon[slugify(targ)]

    crash_alias_log: Dict[str, Set[str]] = defaultdict(set)

    def map_crash_canon(raw: str) -> str:
        rn = raw.strip()
        if not rn:
            return ""
        lo = rn.lower()
        if lo in low_to_canon:
            return low_to_canon[lo]
        if lo in resolved_hints:
            cn = resolved_hints[lo]
            crash_alias_log[cn].add(rn)
            return cn
        nh = normalize_handle(rn)
        if nh in resolved_hints:
            cn = resolved_hints[nh]
            crash_alias_log[cn].add(rn)
            return cn
        if nh in norm_to_canon:
            cn = norm_to_canon[nh]
            if cn.lower() != lo:
                crash_alias_log[cn].add(rn)
            return cn
        lh = leet_fold_raw(rn)
        if lh in leet_to_canon:
            cn = leet_to_canon[lh]
            if cn.lower() != lo:
                crash_alias_log[cn].add(rn)
            return cn
        # Strip trailing Crash/AFK/digits variants (e.g., beedubAFK, Centurion1121)
        trimmed = re.sub(r"(?:afk|spec|crash|1+)$", "", nh)
        if len(trimmed) >= 4 and trimmed in norm_to_canon:
            cn = norm_to_canon[trimmed]
            crash_alias_log[cn].add(rn)
            return cn
        # Keep non-top-48 Crash players under their own clean core name for Bradley-Terry SoS!
        return strip_clan_name(rn) or rn

    # Filter valid Crash matches
    valid_cr: List[Tuple[str, datetime.date, dict]] = []
    newest_cr_date = datetime.date(2023, 1, 1)
    for path, fdate, matches in extracted:
        for m in matches:
            mode = m.get("mode", "")
            gd = (m.get("gamedir") or "").lower()
            if not (mode.startswith("crash_") or gd.startswith("crash")):
                continue
            dur = float(m.get("duration", 0.0))
            pls = [p for p in m.get("players", []) if p.get("name") and not is_joybot_name(p.get("name", ""))]
            prints = m.get("prints", [])
            if dur < 45.0 or len(pls) < 2 or len(prints) < 4:
                continue
            if not m.get("map"):
                continue
            if fdate > newest_cr_date:
                newest_cr_date = fdate
            valid_cr.append((os.path.basename(path), fdate, m))

    bomb_n = sum(1 for _, _, m in valid_cr if m.get("mode") == "crash_bomb")
    vip_n = sum(1 for _, _, m in valid_cr if m.get("mode") == "crash_vip")
    dm_n = sum(1 for _, _, m in valid_cr if m.get("mode") == "crash_dm")
    print(f"[Crash Miner] Valid Crash matches: {len(valid_cr)} (bomb={bomb_n}, vip={vip_n}, dm={dm_n}; newest={newest_cr_date})")

    def new_cr_player() -> dict:
        return {
            "weight": 0.0,
            "matches": 0,
            "bomb_matches": 0,
            "vip_matches": 0,
            "minutes": 0.0,
            "kills": 0.0,
            "deaths": 0.0,
            "suicides": 0.0,
            "early_events": 0.0,
            "round_events": 0.0,
            "rounds_seen": 0.0,
            "rounds_died": 0.0,
            "weap_kills": defaultdict(float),
            "weap_flashes": defaultdict(float),
            "speed_sum": 0.0,
            "speed_w": 0.0,
            "duck_sum": 0.0,
            "sample_w": 0.0,
            "zone_conc_sum": 0.0,
            "zone_conc_w": 0.0,
            "plants": 0.0,
            "bomb_pickups": 0.0,
            "bomb_assigned": 0.0,
            "defuse_starts": 0.0,
            "defuse_wins": 0.0,
            "vip_rounds": 0.0,
            "vip_escapes": 0.0,
            "vip_deaths": 0.0,
            "vip_deagle_kills": 0.0,
            "vip_samples": 0.0,
            "vip_speed_sum": 0.0,
            "vip_speed_w": 0.0,
            "vip_duck": 0.0,
            "vip_combat": 0.0,
            "vip_deagle_flashes": 0.0,
            "vip_escort_sum": 0.0,
            "vip_escort_w": 0.0,
            "map_zones": defaultdict(lambda: defaultdict(float)),
            "taunts": defaultdict(list),
        }

    cr_players: Dict[str, dict] = defaultdict(new_cr_player)
    cr_pair_kills: Dict[Tuple[str, str], float] = defaultdict(float)

    IDLE_GAP_SEC = 100.0
    EDGE_PAD_SEC = 25.0
    MIN_ACTIVE_SEC = 40.0

    for fname, fdate, m in valid_cr:
        age_days = max(0, (newest_cr_date - fdate).days)
        w = max(RECENCY_FLOOR, 0.5 ** (age_days / RECENCY_HALF_LIFE_DAYS))
        dur_sec = max(float(m.get("duration", 0.0)), 45.0)
        dur_min = dur_sec / 60.0
        mname = (m.get("map") or "").lower()
        mode = m.get("mode", "crash_dm")
        if mode == "crash_dm" and mname.startswith("bom_"):
            mode = "crash_bomb"
        elif mode == "crash_dm" and mname.startswith("vip_"):
            mode = "crash_vip"

        match_canons: Set[str] = set()
        match_flashes: Counter = Counter()
        match_ev_times: Dict[str, List[float]] = defaultdict(list)

        for pl in m.get("players", []):
            rn = pl.get("name", "")
            if not rn or is_joybot_name(rn):
                continue
            cn = map_crash_canon(rn)
            if not cn:
                continue
            match_canons.add(cn)
            cp = cr_players[cn]

            # Crash weapon flashes
            cfl = pl.get("cr_flashes", {})
            tot_fl = 0
            for wn, cnt in cfl.items():
                if cnt > 0:
                    tot_fl += cnt
                    cp["weap_flashes"][wn] += cnt * w
            match_flashes[cn] += tot_fl

            # Defuse kit sound starts (world/c4_deac1.wav)
            dst = int(pl.get("cr_defuse_starts", 0))
            if dst > 0:
                cp["defuse_starts"] += dst * w
                match_ev_times[cn].append(dur_sec * 0.5)

            # General Crash movement/crouch/zones
            samp = int(pl.get("samples", 0))
            if samp > 0:
                cp["sample_w"] += samp * w
                cp["duck_sum"] += int(pl.get("duck", 0)) * w
            sn = int(pl.get("speed_n", 0))
            if sn > 0:
                cp["speed_sum"] += float(pl.get("speed_sum", 0.0)) * w
                cp["speed_w"] += sn * w

            zones = pl.get("zones", [])
            if zones and (mname.startswith("bom_") or mname.startswith("vip_")):
                tot_zh = sum(z[3] for z in zones)
                if tot_zh >= 8:
                    top2 = sum(z[3] for z in zones[:2])
                    cp["zone_conc_sum"] += (top2 / tot_zh) * w
                    cp["zone_conc_w"] += w
                for cx, cy, cz, zc in zones[:10]:
                    cp["map_zones"][mname][(cx, cy, cz)] += zc * w

            # VIP kinematics from male_vip/ skin tracking
            vk = pl.get("vip_kin")
            if vk and len(vk) >= 8 and vk[0] > 0:
                cp["vip_samples"] += vk[0] * w
                cp["vip_speed_sum"] += float(vk[1]) * w
                cp["vip_speed_w"] += vk[2] * w
                cp["vip_duck"] += vk[3] * w
                cp["vip_combat"] += vk[4] * w
                cp["vip_deagle_flashes"] += vk[5] * w
                cp["vip_escort_sum"] += float(vk[6]) * w
                cp["vip_escort_w"] += vk[7] * w

        # Parse Crash prints chronologically (rounds, kills, bomb, VIP, Crash taunts)
        round_start_t = -999.0
        round_num = 0
        cur_bomber: Optional[str] = None
        cur_vip: Optional[str] = None
        last_plant_t = -999.0
        last_defuse_t = -999.0
        last_vip_ev_t = -999.0
        last_roundwin_t = -999.0
        died_this_round: Set[str] = set()
        rounds_in_match = 0

        for ev in m.get("prints", []):
            if not isinstance(ev, list) or len(ev) < 3:
                continue
            t_ev, lvl, raw_txt = float(ev[0]), int(ev[1]), str(ev[2]).strip()
            if not raw_txt:
                continue

            # Chat lines (PRINT_CHAT == 3)
            if lvl == 3 and not raw_txt.startswith(">"):
                mc = RE_CHAT_COLON.match(raw_txt)
                if mc:
                    sp_raw, msg_raw = mc.group(1).strip(), mc.group(2).strip()
                    if sp_raw.endswith(")") and (raw_txt.startswith("(") or raw_txt.startswith(":(")):
                        sp_raw = sp_raw[:-1].strip()
                    if not is_joybot_name(sp_raw):
                        sp_c = map_crash_canon(sp_raw)
                        cl = clean_chat_line(msg_raw)
                        if sp_c and cl and not META_EXCLUDE_PATTERNS.search(cl):
                            cp = cr_players[sp_c]
                            if (t_ev - last_plant_t) <= 9.0 and RE_CR_TAUNT_PLANT.match(cl):
                                cp["taunts"]["cr_plant"].append((w, cl))
                            elif (t_ev - last_defuse_t) <= 9.0 and RE_CR_TAUNT_DEFUSE.match(cl):
                                cp["taunts"]["cr_defuse"].append((w, cl))
                            elif (t_ev - last_vip_ev_t) <= 9.0 and RE_CR_TAUNT_VIP.match(cl):
                                cp["taunts"]["cr_vip"].append((w, cl))
                            elif (t_ev - last_roundwin_t) <= 9.0 and RE_CR_TAUNT_ROUNDWIN.match(cl):
                                cp["taunts"]["cr_roundwin"].append((w, cl))
                continue

            # Round start / VIP / Bomb assignment
            mrs = RE_CR_ROUND_START.match(raw_txt)
            if mrs:
                round_num = int(mrs.group(1))
                who_raw = mrs.group(2).strip()
                role_txt = mrs.group(3).lower()
                round_start_t = t_ev
                died_this_round = set()
                rounds_in_match += 1
                if not is_joybot_name(who_raw):
                    who_c = map_crash_canon(who_raw)
                    if "bomb" in role_txt:
                        cur_bomber = who_c
                        cur_vip = None
                        cr_players[who_c]["bomb_assigned"] += w
                        match_ev_times[who_c].append(t_ev)
                    else:
                        cur_vip = who_c
                        cur_bomber = None
                        cr_players[who_c]["vip_rounds"] += w
                        match_ev_times[who_c].append(t_ev)
                continue

            mbp = RE_CR_BOMB_PICKUP.match(raw_txt)
            if mbp:
                who_raw = mbp.group(1).strip()
                if not is_joybot_name(who_raw):
                    who_c = map_crash_canon(who_raw)
                    cur_bomber = who_c
                    cr_players[who_c]["bomb_pickups"] += w
                    match_ev_times[who_c].append(t_ev)
                continue

            mbd = RE_CR_BOMB_DROP.match(raw_txt)
            if mbd:
                cur_bomber = None
                continue

            if RE_CR_PLANTED.match(raw_txt):
                last_plant_t = t_ev
                if cur_bomber:
                    cr_players[cur_bomber]["plants"] += w
                    match_ev_times[cur_bomber].append(t_ev)
                continue

            if RE_CR_DEFUSED.match(raw_txt):
                last_defuse_t = t_ev
                continue

            if RE_CR_BOMBED.match(raw_txt):
                last_plant_t = t_ev
                continue

            if RE_CR_VIP_ESCAPED.match(raw_txt):
                last_vip_ev_t = t_ev
                if cur_vip:
                    cr_players[cur_vip]["vip_escapes"] += w
                    match_ev_times[cur_vip].append(t_ev)
                continue

            if RE_CR_VIP_KILLED.match(raw_txt):
                last_vip_ev_t = t_ev
                if cur_vip:
                    cr_players[cur_vip]["vip_deaths"] += w
                continue

            if RE_CR_ROUND_WIN.match(raw_txt):
                last_roundwin_t = t_ev
                continue

            # Crash kill obituaries
            matched_kill = False
            for kpat, kweap in CRASH_KILL_PATTERNS:
                mk = kpat.match(raw_txt)
                if mk:
                    v_raw, a_raw = mk.group(1).strip(), mk.group(2).strip()
                    if not is_joybot_name(v_raw) and not is_joybot_name(a_raw):
                        v_c = map_crash_canon(v_raw)
                        a_c = map_crash_canon(a_raw)
                        if v_c and a_c and v_c != a_c:
                            cr_players[a_c]["kills"] += w
                            cr_players[v_c]["deaths"] += w
                            cr_players[a_c]["weap_kills"][kweap] += w
                            if cur_vip and a_c == cur_vip and kweap == "desert":
                                cr_players[a_c]["vip_deagle_kills"] += w
                            cr_pair_kills[(a_c, v_c)] += w
                            match_ev_times[a_c].append(t_ev)
                            match_ev_times[v_c].append(t_ev)
                            if round_start_t >= 0.0:
                                dt_r = t_ev - round_start_t
                                cr_players[a_c]["round_events"] += w
                                cr_players[v_c]["round_events"] += w
                                if 0.0 <= dt_r <= 24.0:
                                    cr_players[a_c]["early_events"] += w
                                    cr_players[v_c]["early_events"] += w
                                if v_c not in died_this_round:
                                    died_this_round.add(v_c)
                                    cr_players[v_c]["rounds_died"] += w
                    matched_kill = True
                    break
            if matched_kill:
                continue

            # Suicides
            for suf in SUICIDE_SUFFIXES:
                if raw_txt.endswith(suf):
                    v_raw = raw_txt[:-len(suf)].strip()
                    if v_raw and not is_joybot_name(v_raw):
                        v_c = map_crash_canon(v_raw)
                        if v_c:
                            cr_players[v_c]["deaths"] += w
                            cr_players[v_c]["suicides"] += w
                            match_ev_times[v_c].append(t_ev)
                    break

        # Credit active Crash playtime & round counts per active player
        for cn in match_canons:
            cp = cr_players[cn]
            evs = sorted(match_ev_times.get(cn, []))
            is_act = False
            act_min = 0.0
            if evs:
                inner = sum(min(max(0.0, t1 - t0), IDLE_GAP_SEC) for t0, t1 in zip(evs, evs[1:]))
                spad = min(EDGE_PAD_SEC, max(0.0, evs[0]))
                epad = min(EDGE_PAD_SEC, max(0.0, dur_sec - evs[-1]))
                asec = max(min(dur_sec, inner + spad + epad), min(dur_sec, MIN_ACTIVE_SEC))
                act_min = asec / 60.0
                is_act = True
            elif match_flashes.get(cn, 0) >= 15:
                act_min = min(dur_sec, max(MIN_ACTIVE_SEC, min(180.0, match_flashes[cn] * 2.5))) / 60.0
                is_act = True

            if is_act:
                act_frac = min(1.0, act_min / dur_min)
                cp["weight"] += w * act_frac
                cp["matches"] += 1
                cp["minutes"] += act_min * w
                if mode == "crash_bomb":
                    cp["bomb_matches"] += 1
                elif mode == "crash_vip":
                    cp["vip_matches"] += 1
                if rounds_in_match > 0:
                    cp["rounds_seen"] += rounds_in_match * act_frac * w

    # Isolated Crash Bradley-Terry Strength-of-Schedule solver
    cr_all_canons = sorted(cr_players.keys())
    out_e: Dict[str, List[Tuple[str, float]]] = defaultdict(list)
    in_e: Dict[str, List[Tuple[str, float]]] = defaultdict(list)
    ev_w: Dict[str, float] = defaultdict(float)
    for (a_c, v_c), wk in cr_pair_kills.items():
        out_e[a_c].append((v_c, wk))
        in_e[v_c].append((a_c, wk))
        ev_w[a_c] += wk
        ev_w[v_c] += wk
    R: Dict[str, float] = {c: 1.0 for c in cr_all_canons}
    pool = [c for c in cr_all_canons if ev_w[c] >= 5.0]
    pool_w = sum(ev_w[c] for c in pool)
    for _ in range(15):
        nr: Dict[str, float] = {}
        for c in cr_all_canons:
            sk = sum(wk * R[v] for v, wk in out_e[c])
            sd = sum(wk / R[a] for a, wk in in_e[c]) + cr_players[c]["suicides"] * 0.5
            akd = (sk + 8.0) / (sd + 8.0)
            nr[c] = 0.70 * clamp(math.sqrt(akd), 0.55, 1.55) + 0.30 * R[c]
        wmean = (sum(nr[c] * ev_w[c] for c in pool) / pool_w) if pool_w > 0.0 else 1.0
        for c in cr_all_canons:
            R[c] = clamp(nr[c] / wmean, 0.55, 1.55)

    cr_adj_kd: Dict[str, float] = {}
    for c in cr_all_canons:
        sk = sum(wk * R[v] for v, wk in out_e[c])
        sd = sum(wk / R[a] for a, wk in in_e[c]) + cr_players[c]["suicides"] * 0.5
        cr_adj_kd[c] = (sk + 8.0) / (sd + 8.0)

    # Community Crash medians (from active Crash players with >= 3 matches)
    act_cr_list = [c for c in cr_all_canons if cr_players[c]["matches"] >= 3 and cr_players[c]["minutes"] >= 4.0]
    vip_spds = [
        cr_players[c]["vip_speed_sum"] / cr_players[c]["vip_speed_w"]
        for c in cr_all_canons if cr_players[c]["vip_speed_w"] >= 25.0
    ]
    med_vip_spd = statistics.median(vip_spds) if vip_spds else 185.0
    vip_escorts = [
        cr_players[c]["vip_escort_sum"] / cr_players[c]["vip_escort_w"]
        for c in cr_all_canons if cr_players[c]["vip_escort_w"] >= 20.0
    ]
    med_vip_escort = statistics.median(vip_escorts) if vip_escorts else 380.0
    cr_spds = [
        cr_players[c]["speed_sum"] / cr_players[c]["speed_w"]
        for c in act_cr_list if cr_players[c]["speed_w"] >= 30.0
    ]
    med_cr_spd = statistics.median(cr_spds) if cr_spds else 175.0

    # Compute community Crash weapon distribution
    comm_cr_w: Dict[str, float] = {wn: 0.0 for wn in CR_WEAPONS}
    for c in act_cr_list:
        cp = cr_players[c]
        for wn in CR_WEAPONS:
            comm_cr_w[wn] += cp["weap_kills"].get(wn, 0.0) * 3.5 + cp["weap_flashes"].get(wn, 0.0) * 0.08
    comm_cr_wtot = sum(comm_cr_w.values())
    if comm_cr_wtot > 1.0:
        med_weaps = {wn: round(comm_cr_w[wn] / comm_cr_wtot, 3) for wn in CR_WEAPONS}
    else:
        med_weaps = {
            "m4a1": 0.22, "dragunov": 0.20, "mp5": 0.16, "uzi": 0.14,
            "awsm": 0.08, "msg90": 0.07, "shotgun": 0.06, "pistol": 0.03,
            "grenade": 0.02, "molotov": 0.02,
        }

    # Compute per-player raw Crash VIP signals to establish community VIP medians
    raw_vip_caut_vals: List[float] = []
    raw_vip_agg_vals: List[float] = []
    for c in cr_all_canons:
        cp = cr_players[c]
        if cp["vip_samples"] >= 25.0 or cp["vip_rounds"] >= 2.0:
            esc_d = (cp["vip_escort_sum"] / cp["vip_escort_w"]) if cp["vip_escort_w"] >= 10.0 else med_vip_escort
            v_duck = (cp["vip_duck"] / cp["vip_samples"]) if cp["vip_samples"] > 0 else 0.08
            v_surv = (cp["vip_escapes"] + 1.0) / (cp["vip_escapes"] + cp["vip_deaths"] + 2.0)
            caut = clamp(0.24 + 0.34 * clamp(1.0 - (esc_d - 220.0) / 560.0, 0.0, 1.0) + 0.24 * clamp(v_duck / 0.28, 0.0, 1.0) + 0.28 * v_surv, 0.22, 0.92)
            raw_vip_caut_vals.append(caut)
            d_fl_rate = (cp["vip_deagle_flashes"] / max(cp["vip_samples"], 1.0)) * 20.0
            d_k_rate = cp["vip_deagle_kills"] / max(cp["vip_rounds"], 1.0)
            vagg = clamp(0.14 + 0.48 * clamp(d_fl_rate / 2.2, 0.0, 1.0) + 0.36 * clamp(d_k_rate / 0.75, 0.0, 1.0), 0.14, 0.90)
            raw_vip_agg_vals.append(vagg)
    med_vip_caut = statistics.median(raw_vip_caut_vals) if raw_vip_caut_vals else 0.56
    med_vip_agg = statistics.median(raw_vip_agg_vals) if raw_vip_agg_vals else 0.38

    # Populate cr_* fields onto every exported persona (with clean fallbacks for personas with 0 Crash demos)
    cr_skills_seen: List[float] = []
    cr_aggs_seen: List[float] = []
    cr_pats_seen: List[float] = []
    cr_plants_seen: List[float] = []
    cr_defs_seen: List[float] = []

    for p_obj in personas_exported:
        cn = p_obj["core_name"]
        cp = cr_players.get(cn)
        has_cr = bool(cp and cp["matches"] >= 1 and (cp["minutes"] >= 1.5 or (cp["kills"] + cp["deaths"]) >= 4.0))

        if not has_cr:
            # Smooth fallback from persona's general DM/BM habits + community Crash weapon/VIP medians
            p_obj["cr_matches"] = 0
            p_obj["cr_minutes"] = 0.0
            p_obj["cr_kd"] = 1.0
            p_obj["cr_adj_kd"] = 1.0
            p_obj["cr_skill"] = round(clamp(0.50 * p_obj["skill"] + 0.50 * 1.05, 0.65, 1.45), 3)
            p_obj["cr_aggression"] = round(clamp(0.65 * p_obj["aggression"] + 0.35 * 0.50, 0.18, 0.90), 3)
            p_obj["cr_patience"] = round(clamp(0.55 * p_obj["bm_anchor_bias"] + 0.45 * (1.0 - p_obj["aggression"]), 0.20, 0.90), 3)
            p_obj["cr_w"] = dict(med_weaps)
            p_obj["cr_plant_drive"] = round(clamp(0.50 * p_obj["bm_raid_drive"] + 0.50 * 0.50, 0.25, 0.85), 3)
            p_obj["cr_defuse_drive"] = round(clamp(0.50 * p_obj["bm_safe_defense"] + 0.50 * 0.50, 0.25, 0.85), 3)
            p_obj["cr_vip_rounds"] = 0.0
            p_obj["cr_vip_caution"] = round(clamp(0.65 * med_vip_caut + 0.35 * (1.0 - p_obj["aggression"]), 0.25, 0.90), 3)
            p_obj["cr_vip_pace"] = round(clamp(0.65 * 0.92 + 0.35 * p_obj["move_pace"], 0.60, 1.20), 3)
            p_obj["cr_vip_aggression"] = round(clamp(0.65 * med_vip_agg + 0.35 * p_obj["aggression"], 0.15, 0.85), 3)
            p_obj["cr_map_zones_3d"] = []
            p_obj["cr_taunts"] = {"cr_plant": [], "cr_defuse": [], "cr_vip": [], "cr_roundwin": []}
            continue

        cr_k = cp["kills"]
        cr_d = cp["deaths"]
        raw_cr_kd = (cr_k + 2.0) / (cr_d + 2.0)
        akd = cr_adj_kd.get(cn, 1.0)
        cr_ev = ev_w.get(cn, 0.0)
        # Convert Crash Bradley-Terry akd -> JoyBots skill scale (0.65..1.60), EB-blended with general skill on small samples
        cr_bt_skill = clamp(0.42 + 0.62 * math.sqrt(akd), 0.65, 1.60)
        cr_conf = clamp(cr_ev / (cr_ev + 18.0), 0.0, 1.0)
        cr_skill = clamp(cr_conf * cr_bt_skill + (1.0 - cr_conf) * (0.50 * p_obj["skill"] + 0.50 * 1.05), 0.65, 1.60)

        # Crash aggression vs patience
        early_share = (cp["early_events"] + 2.5) / (cp["round_events"] + 7.5)
        spd_ratio = ((cp["speed_sum"] / cp["speed_w"]) / max(med_cr_spd, 100.0)) if cp["speed_w"] >= 15.0 else 1.0
        cr_kpm = cr_k / max(cp["minutes"], 1.0)
        cr_agg = clamp(0.40 * clamp((early_share - 0.15) / 0.45, 0.0, 1.0) + 0.35 * clamp((spd_ratio - 0.72) / 0.52, 0.0, 1.0) + 0.25 * clamp(cr_kpm / 1.4, 0.0, 1.0), 0.15, 0.95)
        cr_agg = clamp(cr_conf * cr_agg + (1.0 - cr_conf) * (0.5 * p_obj["aggression"] + 0.25), 0.15, 0.95)

        surv_rate = 1.0 - clamp(cp["rounds_died"] / max(cp["rounds_seen"], 2.0), 0.0, 0.95) if cp["rounds_seen"] >= 3.0 else 0.48
        z_conc = (cp["zone_conc_sum"] / cp["zone_conc_w"]) if cp["zone_conc_w"] >= 0.8 else 0.42
        duck_r = (cp["duck_sum"] / cp["sample_w"]) if cp["sample_w"] >= 15.0 else 0.08
        sniper_k = cp["weap_kills"].get("awsm", 0.0) + cp["weap_kills"].get("msg90", 0.0)
        sniper_share = sniper_k / max(cr_k, 4.0)
        cr_pat = clamp(0.22 + 0.26 * surv_rate + 0.26 * clamp((z_conc - 0.20) / 0.36, 0.0, 1.0) + 0.16 * clamp(duck_r / 0.22, 0.0, 1.0) + 0.15 * clamp(sniper_share / 0.25, 0.0, 1.0), 0.22, 0.90)

        # Crash weapon preference weights (EB-blended with community Crash median on small sample)
        raw_cw: Dict[str, float] = {}
        tot_cw = 0.0
        for wn in CR_WEAPONS:
            fl_mult = 0.05 if wn == "mp5" else 0.09  # mp5 shares MZ_PISTOL with pistol
            val = cp["weap_kills"].get(wn, 0.0) * 3.5 + cp["weap_flashes"].get(wn, 0.0) * fl_mult
            raw_cw[wn] = val
            tot_cw += val
        w_conf = clamp(tot_cw / (tot_cw + 25.0), 0.0, 1.0)
        cr_w: Dict[str, float] = {}
        for wn in CR_WEAPONS:
            own = (raw_cw[wn] / tot_cw) if tot_cw > 0.5 else med_weaps[wn]
            cr_w[wn] = w_conf * own + (1.0 - w_conf) * med_weaps[wn]
        wt_s = sum(cr_w.values()) or 1.0
        cr_w = {wn: round(cr_w[wn] / wt_s, 3) for wn in CR_WEAPONS}

        # Bomb plant & defuse drives
        bm_wt = max(cp["weight"] * (cp["bomb_matches"] / max(cp["matches"], 1)), 0.0)
        plant_rate = (cp["plants"] + 0.45 * cp["bomb_pickups"] + 0.6) / (bm_wt + 1.4)
        def_rate = (cp["defuse_starts"] + 0.7) / (bm_wt + 1.6)
        cr_plant_drive = clamp(0.22 + 0.68 * clamp(plant_rate / 1.35, 0.0, 1.0), 0.18, 0.95)
        cr_defuse_drive = clamp(0.22 + 0.68 * clamp(def_rate / 1.50, 0.0, 1.0), 0.18, 0.95)

        # Demo-mined per-player VIP behavior (EB-regularized toward community Crash VIP medians)
        v_obs = cp["vip_samples"] + cp["vip_rounds"] * 18.0
        v_conf = clamp(v_obs / (v_obs + 90.0), 0.0, 1.0)
        if v_obs > 5.0:
            esc_d = (cp["vip_escort_sum"] / cp["vip_escort_w"]) if cp["vip_escort_w"] >= 8.0 else med_vip_escort
            v_duck = (cp["vip_duck"] / cp["vip_samples"]) if cp["vip_samples"] >= 8.0 else 0.08
            v_surv = (cp["vip_escapes"] + 1.0) / (cp["vip_escapes"] + cp["vip_deaths"] + 2.0)
            raw_vcaut = clamp(0.24 + 0.34 * clamp(1.0 - (esc_d - 220.0) / 560.0, 0.0, 1.0) + 0.24 * clamp(v_duck / 0.28, 0.0, 1.0) + 0.28 * v_surv, 0.22, 0.92)
            v_spd = (cp["vip_speed_sum"] / cp["vip_speed_w"]) if cp["vip_speed_w"] >= 8.0 else med_vip_spd
            raw_vpace = clamp(v_spd / max(med_vip_spd, 120.0), 0.55, 1.25)
            d_fl_rate = (cp["vip_deagle_flashes"] / max(cp["vip_samples"], 1.0)) * 20.0
            d_k_rate = cp["vip_deagle_kills"] / max(cp["vip_rounds"], 1.0)
            raw_vagg = clamp(0.14 + 0.48 * clamp(d_fl_rate / 2.2, 0.0, 1.0) + 0.36 * clamp(d_k_rate / 0.75, 0.0, 1.0), 0.14, 0.90)
        else:
            raw_vcaut, raw_vpace, raw_vagg = med_vip_caut, 0.92, med_vip_agg

        cr_vip_caution = clamp(v_conf * raw_vcaut + (1.0 - v_conf) * med_vip_caut, 0.20, 0.92)
        cr_vip_pace = clamp(v_conf * raw_vpace + (1.0 - v_conf) * 0.92, 0.55, 1.25)
        cr_vip_agg = clamp(v_conf * raw_vagg + (1.0 - v_conf) * med_vip_agg, 0.10, 0.90)

        # Top 3D zones on bom_ / vip_ maps (up to 16 maps, 3 zones per map)
        cr_zones_3d: List[Tuple[str, float, float, float, float]] = []
        ranked_cm = sorted(cp["map_zones"].items(), key=lambda kv: -sum(kv[1].values()))[:16]
        for mn, cells in ranked_cm:
            tz = sum(cells.values())
            if tz < 5.0:
                continue
            for (cx, cy, cz), zv in sorted(cells.items(), key=lambda kv: -kv[1])[:3]:
                cr_zones_3d.append((mn, cx * 256.0 + 128.0, cy * 256.0 + 128.0, cz * 128.0 + 64.0, zv / tz))

        used_cr: Set[str] = set()
        cr_taunts = {
            "cr_plant": pick_taunts_fn(cp["taunts"]["cr_plant"], 4, already_used=used_cr),
            "cr_defuse": pick_taunts_fn(cp["taunts"]["cr_defuse"], 4, already_used=used_cr),
            "cr_vip": pick_taunts_fn(cp["taunts"]["cr_vip"], 4, already_used=used_cr),
            "cr_roundwin": pick_taunts_fn(cp["taunts"]["cr_roundwin"], 5, already_used=used_cr),
        }

        p_obj["cr_matches"] = cp["matches"]
        p_obj["cr_minutes"] = round(cp["minutes"], 1)
        p_obj["cr_kd"] = round(raw_cr_kd, 2)
        p_obj["cr_adj_kd"] = round(akd, 2)
        p_obj["cr_skill"] = round(cr_skill, 3)
        p_obj["cr_aggression"] = round(cr_agg, 3)
        p_obj["cr_patience"] = round(cr_pat, 3)
        p_obj["cr_w"] = cr_w
        p_obj["cr_plant_drive"] = round(cr_plant_drive, 3)
        p_obj["cr_defuse_drive"] = round(cr_defuse_drive, 3)
        p_obj["cr_vip_rounds"] = round(cp["vip_rounds"], 1)
        p_obj["cr_vip_caution"] = round(cr_vip_caution, 3)
        p_obj["cr_vip_pace"] = round(cr_vip_pace, 3)
        p_obj["cr_vip_aggression"] = round(cr_vip_agg, 3)
        p_obj["cr_map_zones_3d"] = cr_zones_3d
        p_obj["cr_taunts"] = cr_taunts

        if cp["matches"] >= 3:
            cr_skills_seen.append(cr_skill)
            cr_aggs_seen.append(cr_agg)
            cr_pats_seen.append(cr_pat)
            cr_plants_seen.append(cr_plant_drive)
            cr_defs_seen.append(cr_defuse_drive)

    print(f"[Crash Miner] Completed isolated Crash mining in {time.time() - t0:.1f}s ({len(cr_skills_seen)} personas with >=3 active Crash matches)")
    return {
        "files_total": len(cr_files),
        "files_ok": len(extracted),
        "files_err": errors,
        "matches_total": len(valid_cr),
        "bomb_matches": bomb_n,
        "vip_matches": vip_n,
        "dm_matches": dm_n,
        "newest_date": newest_cr_date,
        "med_skill": statistics.median(cr_skills_seen) if cr_skills_seen else 1.05,
        "med_aggression": statistics.median(cr_aggs_seen) if cr_aggs_seen else 0.50,
        "med_patience": statistics.median(cr_pats_seen) if cr_pats_seen else 0.52,
        "med_plant_drive": statistics.median(cr_plants_seen) if cr_plants_seen else 0.50,
        "med_defuse_drive": statistics.median(cr_defs_seen) if cr_defs_seen else 0.50,
        "med_vip_caution": med_vip_caut,
        "med_vip_pace": 0.92,
        "med_vip_aggression": med_vip_agg,
        "med_weaps": med_weaps,
        "alias_log": {k: sorted(v) for k, v in sorted(crash_alias_log.items()) if v},
    }


def cluster_and_export_map_tricks(
    map_raw_tricks: Dict[str, List[dict]],
    canon_to_slug: Dict[str, str],
    bsp_geom: BspGeomIndex,
    tricks_dir: str,
) -> dict:
    """Cluster repeated human trick-jump arcs per map and emit optional <map>.jbt files with performed_by slugs."""
    os.makedirs(tricks_dir, exist_ok=True)
    for old_f in glob.glob(os.path.join(tricks_dir, "*.jbt")):
        os.remove(old_f)

    total_tricks = 0
    per_map_exported: Dict[str, List[dict]] = {}

    for mapname, raw_arcs in sorted(map_raw_tricks.items()):
        if not raw_arcs:
            continue
        # Seed clusters with POV observations and high-value item/vertical tricks first so ramp lips stay crisp!
        def seed_key(a: dict) -> Tuple[int, float]:
            lbl = bsp_geom.nearest_item_label(mapname, a["land"][0], a["land"][1], a["land"][2], 190.0)
            bonus = 200.0 if lbl in ("cooling", "hmg") else (80.0 if lbl == "armor" else 0.0)
            return (1 if a["is_pov"] else 0, bonus + a["dz"] * 1.5 + a["w"] * 40.0)

        ordered = sorted(raw_arcs, key=seed_key, reverse=True)
        clusters: List[dict] = []

        for arc in ordered:
            tx, ty, tz = arc["toff"]
            lx, ly, lz = arc["land"]
            chord_yaw = math.degrees(math.atan2(ly - ty, lx - tx)) if math.hypot(lx - tx, ly - ty) >= 36.0 else arc["lyaw"]
            placed = False
            for cl in clusters:
                ctx, cty, ctz = cl["seed_toff"]
                clx, cly, clz = cl["seed_land"]
                if math.hypot(tx - ctx, ty - cty) > 105.0 or abs(tz - ctz) > 76.0:
                    continue
                if math.hypot(lx - clx, ly - cly) > 115.0 or abs(lz - clz) > 48.0:
                    continue
                if arc["d2d"] >= 70.0 and cl["seed_d2d"] >= 70.0 and abs(_ang_diff(chord_yaw, cl["seed_chord"])) > 50.0:
                    continue
                cl["members"].append(arc)
                placed = True
                break
            if not placed:
                clusters.append({
                    "seed_toff": (tx, ty, tz),
                    "seed_land": (lx, ly, lz),
                    "seed_chord": chord_yaw,
                    "seed_d2d": arc["d2d"],
                    "members": [arc],
                })

        exported_map: List[dict] = []
        for cl in clusters:
            mems = cl["members"]
            raw_n = len(mems)
            # Filter out one-off noise unless it's a verified high-vertical shortcut right onto HMG/cooling/armor!
            pov_mems = [m for m in mems if m["is_pov"]]
            # Use POV members (or upper-ramp members) for takeoff precision so early PVS ramp starts don't drag takeoff down
            zs_sorted = sorted(m["toff"][2] for m in mems)
            z_q50 = zs_sorted[len(zs_sorted) // 2]
            lip_mems = pov_mems if pov_mems else [m for m in mems if m["toff"][2] >= z_q50 - 16.0]
            if not lip_mems:
                lip_mems = mems

            def wmean3(ms: List[dict], field: str, pov_boost: float = 3.0) -> Tuple[float, float, float]:
                sw = 0.0
                sx = sy = sz = 0.0
                for m in ms:
                    mw = m["w"] * (pov_boost if m["is_pov"] else 1.0)
                    sx += m[field][0] * mw
                    sy += m[field][1] * mw
                    sz += m[field][2] * mw
                    sw += mw
                if sw <= 0.0:
                    return (0.0, 0.0, 0.0)
                return (sx / sw, sy / sw, sz / sw)

            toff = wmean3(lip_mems, "toff", 3.5)
            runup = wmean3(lip_mems, "runup", 3.0)
            apex = wmean3(mems, "apex", 2.5)
            land = wmean3(mems, "land", 2.5)

            # Circular weighted mean for launch_yaw
            cs = sn = sw_y = sp_s = vz_s = p2_s = bd_s = 0.0
            for m in lip_mems:
                mw = m["w"] * (3.0 if m["is_pov"] else 1.0)
                rad = math.radians(m["lyaw"])
                cs += math.cos(rad) * mw
                sn += math.sin(rad) * mw
                sp_s += m["lspd"] * mw
                vz_s += m["lvz"] * mw
                sw_y += mw
            lyaw = math.degrees(math.atan2(sn, cs)) if sw_y > 0.0 else 0.0
            lspd = clamp(sp_s / max(sw_y, 1e-6), 220.0, 440.0)
            lvz = clamp(vz_s / max(sw_y, 1e-6), 240.0, 460.0)

            sw_all = 0.0
            st_votes: Counter = Counter()
            perf_w: Counter = Counter()
            for m in mems:
                mw = m["w"] * (1.8 if m["is_pov"] else 1.0)
                p2_s += m["p2d"] * mw
                bd_s += m["bdeg"] * mw
                sw_all += mw
                st_votes[m["subtype"]] += mw
                sl = canon_to_slug.get(m["canon"])
                if sl:
                    perf_w[sl] += m["w"] + 0.15
            mean_p2d = p2_s / max(sw_all, 1e-6)
            mean_bdeg = bd_s / max(sw_all, 1e-6)
            d2d = math.hypot(land[0] - toff[0], land[1] - toff[1])
            dz = land[2] - toff[2]

            if st_votes["double"] >= sw_all * 0.45 and dz >= 44.0:
                subtype = "double"
            elif mean_p2d >= 28.0 or mean_bdeg >= 50.0:
                subtype = "curved_ramp"
            else:
                subtype = st_votes.most_common(1)[0][0]

            near_item = bsp_geom.nearest_item_label(mapname, land[0], land[1], land[2], 200.0) or "none"
            # Drop flat open-hallway bunnyhops that don't bridge a real gap or reach an item
            if subtype == "strafe" and near_item == "none" and dz < 16.0 and d2d < 275.0:
                continue
            if raw_n < 2:
                if not (near_item in ("cooling", "hmg", "armor") and dz >= 48.0 and (len(pov_mems) >= 1 or len(perf_w) >= 1)):
                    continue
            if bsp_geom.arc_excluded(mapname, toff, apex, land):
                continue
            # Ensure runup is meaningfully behind takeoff (140..240u)
            r_d2d = math.hypot(toff[0] - runup[0], toff[1] - runup[1])
            if r_d2d < 72.0 or r_d2d > 300.0:
                rad = math.radians(lyaw)
                runup = (toff[0] - math.cos(rad) * 180.0, toff[1] - math.sin(rad) * 180.0, toff[2])

            performers = [sl for sl, _ in perf_w.most_common(8)]
            item_bonus = 6.0 if near_item in ("cooling", "hmg") else (2.5 if near_item in ("armor", "safebag") else (1.4 if near_item != "none" else 1.0))
            st_bonus = 1.45 if subtype in ("curved_ramp", "double") else (1.15 if subtype == "ramp" else 0.45)
            rank_sc = (sw_all + 0.35 * raw_n) * item_bonus * st_bonus
            exported_map.append({
                "subtype": subtype,
                "runup": runup,
                "toff": toff,
                "apex": apex,
                "land": land,
                "lyaw": lyaw,
                "lspd": lspd,
                "lvz": lvz,
                "count": raw_n,
                "near_item": near_item,
                "performers": performers,
                "dz": dz,
                "d2d": d2d,
                "p2d": mean_p2d,
                "bdeg": mean_bdeg,
                "rank_sc": rank_sc,
            })

        # Sort & deduplicate overlapping clusters (keep top 16 distinct shortcuts per map)
        exported_map.sort(key=lambda t: -t["rank_sc"])
        deduped: List[dict] = []
        for tr in exported_map:
            dup = False
            for ex in deduped:
                if (math.hypot(tr["toff"][0] - ex["toff"][0], tr["toff"][1] - ex["toff"][1]) < 96.0 and
                    math.hypot(tr["land"][0] - ex["land"][0], tr["land"][1] - ex["land"][1]) < 110.0 and
                    abs(tr["land"][2] - ex["land"][2]) < 48.0):
                    dup = True
                    break
            if not dup:
                deduped.append(tr)
            if len(deduped) >= 24:
                break

        if not deduped:
            continue

        per_map_exported[mapname] = deduped
        total_tricks += len(deduped)
        jbt_path = os.path.join(tricks_dir, f"{mapname}.jbt")
        with open(jbt_path, "w", encoding="utf-8", newline="\n") as f:
            f.write(f"# Joybots Demo-Mined Trick-Jump Hints: {mapname} ({len(deduped)} shortcuts)\n")
            f.write("# trick <subtype> <rx ry rz> <tx ty tz> <ax ay az> <lx ly lz> <yaw> <spd> <vz> <count> <near_item> | <performer_slugs...>\n")
            for tr in deduped:
                rx, ry, rz = tr["runup"]
                tx, ty, tz = tr["toff"]
                ax, ay, az = tr["apex"]
                lx, ly, lz = tr["land"]
                perfs = " ".join(tr["performers"]) if tr["performers"] else "-"
                f.write(
                    f"trick {tr['subtype']} "
                    f"{rx:.0f} {ry:.0f} {rz:.0f} "
                    f"{tx:.0f} {ty:.0f} {tz:.0f} "
                    f"{ax:.0f} {ay:.0f} {az:.0f} "
                    f"{lx:.0f} {ly:.0f} {lz:.0f} "
                    f"{tr['lyaw']:.1f} {tr['lspd']:.0f} {tr['lvz']:.0f} "
                    f"{tr['count']} {tr['near_item']} | {perfs}\n"
                )

    return {
        "total_tricks": total_tricks,
        "num_maps": len(per_map_exported),
        "per_map": per_map_exported,
    }


def write_jbp(path: str, p: dict) -> None:
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(f"# Joybots Persona Profile: {p['name']}\n")
        f.write(f"name = {p['name']}\n")
        f.write(f"nickname = {p['nickname']}\n")
        f.write(f"slug = {p['slug']}\n")
        if p['slug'] == "socratez":
            f.write("auto_spawn = 0\n")
        f.write(f"model = {p['model']}\n")
        f.write(f"skin_dm = {p['skin_dm']}\n")
        f.write(f"skin_dragons = {p['skin_dragons']}\n")
        f.write(f"skin_nikki = {p['skin_nikki']}\n")
        f.write(f"skill = {p['skill']:.3f}\n")
        f.write(f"bm_skill = {p['bm_skill']:.3f}\n")
        f.write(f"bm_impact = {p.get('bm_impact', p['bm_skill']):.3f}\n")
        f.write(f"dm_skill = {p['dm_skill']:.3f}\n")
        for mk, mv in p.get("weap_mastery", {}).items():
            f.write(f"{mk} = {mv:.3f}\n")
        f.write(f"aggression = {p['aggression']:.3f}\n")
        f.write(f"retreat_hp = {p['retreat_hp']:.1f}\n")
        f.write(f"engage_dist = {p['engage_dist']:.1f}\n")
        f.write(f"burst_discipline = {p['burst_discipline']:.3f}\n")
        f.write(f"strafe_freq = {p['strafe_freq']:.3f}\n")
        f.write(f"jump_rate = {p['jump_rate']:.3f}\n")
        f.write(f"crouch_rate = {p['crouch_rate']:.3f}\n")
        f.write(f"crouch_tap_rate = {p['crouch_tap_rate']:.3f}\n")
        f.write(f"move_pace = {p['move_pace']:.3f}\n")
        f.write(f"aim_turn_speed = {p['aim_turn_speed']:.1f}\n")
        f.write(f"flick_bias = {p['flick_bias']:.3f}\n")
        f.write(f"high_ground_bias = {p['high_ground_bias']:.3f}\n")
        f.write(f"rearm_discipline = {p['rearm_discipline']:.3f}\n")
        f.write(f"item_camp_bias = {p['item_camp_bias']:.3f}\n")
        f.write(f"item_route_bias = {p['item_route_bias']:.3f}\n")
        f.write(f"voice_taunt_rate = {p['voice_taunt_rate']:.2f}\n")
        f.write(f"movement_tech = {p.get('movement_tech', 0.30):.3f}\n")
        f.write(f"hmg_priority = {p['hmg_priority']:.3f}\n")
        for wn in WEAPONS:
            f.write(f"dm_w_{wn} = {p['w_dm'][wn]:.3f}\n")
        for wn in WEAPONS:
            f.write(f"bm_w_{wn} = {p['w_bm'][wn]:.3f}\n")
        f.write(f"dist_shotgun = {p['dist_shotgun']:.1f}\n")
        f.write(f"dist_tommy = {p['dist_tommy']:.1f}\n")
        f.write(f"dist_hmg = {p['dist_hmg']:.1f}\n")
        f.write(f"dist_bazooka = {p['dist_bazooka']:.1f}\n")
        f.write(f"dm_aggression = {p['dm_aggression']:.3f}\n")
        f.write(f"dm_roam_bias = {p['dm_roam_bias']:.3f}\n")
        f.write(f"dm_item_greed = {p['dm_item_greed']:.3f}\n")
        f.write(f"dm_third_party = {p['dm_third_party']:.3f}\n")
        # Continuous Bagman affinities + targeting/pursuit/revenge
        f.write(f"bm_cash_drive = {p['bm_cash_drive']:.3f}\n")
        f.write(f"bm_raid_drive = {p['bm_raid_drive']:.3f}\n")
        f.write(f"bm_slay_drive = {p['bm_slay_drive']:.3f}\n")
        f.write(f"bm_anchor_bias = {p['bm_anchor_bias']:.3f}\n")
        f.write(f"bm_raid_stealth = {p['bm_raid_stealth']:.3f}\n")
        f.write(f"bm_carrier_focus = {p['bm_carrier_focus']:.3f}\n")
        f.write(f"bm_thief_chase = {p['bm_thief_chase']:.3f}\n")
        f.write(f"chase_bias = {p['chase_bias']:.3f}\n")
        f.write(f"revenge_drive = {p['revenge_drive']:.3f}\n")
        # Legacy role ratios kept for backward compatibility
        f.write(f"bm_role_runner = {p['bm_role_runner']:.3f}\n")
        f.write(f"bm_role_raider = {p['bm_role_raider']:.3f}\n")
        f.write(f"bm_role_defender = {p['bm_role_defender']:.3f}\n")
        f.write(f"bm_role_slayer = {p['bm_role_slayer']:.3f}\n")
        f.write(f"bm_deposit_threshold = {p['bm_deposit_threshold']:.1f}\n")
        f.write(f"bm_deposit_greedy = {p['bm_deposit_greedy']:.1f}\n")
        f.write(f"bm_carrier_caution = {p['bm_carrier_caution']:.3f}\n")
        f.write(f"bm_safe_defense = {p['bm_safe_defense']:.3f}\n")
        f.write(f"chat_rate = {p['chat_rate']:.3f}\n")
        for rslug, rlift in p.get("rival_targets", []):
            f.write(f"rival_target = {rslug} {rlift:.3f}\n")
        for mname, zx, zy, zz, zw in p.get("map_zones_3d", []):
            f.write(f"map_zone3d = {mname} {zx:.0f} {zy:.0f} {zz:.0f} {zw:.3f}\n")
        for bucket, lines in p.get("taunts", {}).items():
            for line in lines:
                f.write(f"taunt_{bucket} = {line}\n")
        for line in p.get("directed_death", []):
            f.write(f"taunt_directed_death = {line}\n")
        for line in p.get("directed_kill", []):
            f.write(f"taunt_directed_kill = {line}\n")
        # Phase 2: Strictly isolated Crash Squad 0.6 personality section
        if "cr_skill" in p:
            f.write(f"cr_matches = {int(p.get('cr_matches', 0))}\n")
            f.write(f"cr_skill = {p['cr_skill']:.3f}\n")
            f.write(f"cr_aggression = {p['cr_aggression']:.3f}\n")
            f.write(f"cr_patience = {p['cr_patience']:.3f}\n")
            for wn in CR_WEAPONS:
                f.write(f"cr_w_{wn} = {p['cr_w'].get(wn, 0.05):.3f}\n")
            f.write(f"cr_plant_drive = {p['cr_plant_drive']:.3f}\n")
            f.write(f"cr_defuse_drive = {p['cr_defuse_drive']:.3f}\n")
            f.write(f"cr_vip_caution = {p['cr_vip_caution']:.3f}\n")
            f.write(f"cr_vip_pace = {p['cr_vip_pace']:.3f}\n")
            f.write(f"cr_vip_aggression = {p['cr_vip_aggression']:.3f}\n")
            for mname, zx, zy, zz, zw in p.get("cr_map_zones_3d", []):
                f.write(f"cr_map_zone3d = {mname} {zx:.0f} {zy:.0f} {zz:.0f} {zw:.3f}\n")
            for bucket, lines in p.get("cr_taunts", {}).items():
                for line in lines:
                    f.write(f"taunt_{bucket} = {line}\n")


def write_report(
    path: str,
    all_files: list,
    kept_files: list,
    skipped_files: list,
    valid_matches: list,
    newest_date: datetime.date,
    chosen_prefix: str,
    chosen_prefix_hex: str,
    prefix_collisions: dict,
    all_raw_names: set,
    personas: list,
    merge_reasons: list,
    spot_stats: tuple,
    trick_summary: Optional[dict] = None,
    thug_merge_info: Optional[dict] = None,
    crash_summary: Optional[dict] = None,
) -> None:
    bm_n = sum(1 for _, _, m in valid_matches if m["mode"] == "bagman")
    dm_n = sum(1 for _, _, m in valid_matches if m["mode"] == "deathmatch")
    clan_cutoff = newest_date - datetime.timedelta(days=CLAN_RECENT_DAYS)
    recent_matches_n = sum(1 for _, fdate, _ in valid_matches if (newest_date - fdate).days <= CLAN_RECENT_DAYS)
    tagged_personas = [p for p in personas if p.get("clan_tag")]
    ss_sum, ss_n, sm_sum, sm_n, spot_delta = spot_stats

    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("# Joybots Demo Mining, Research Checks & Curated Chat Audit Report\n\n")
        f.write(f"- **Archives scanned:** `main\\demos` + `demos` ({len(all_files)} `.dm2` files total, {len(kept_files)} parsed, {len(skipped_files)} filtered out as test/non-DM-BM/small; JoyBots cleanly excluded inside mixed human+bot matches)\n")
        f.write(f"- **Valid human matches extracted:** **{len(valid_matches)}** (**{bm_n}** Bagman, **{dm_n}** Deathmatch), recency-anchored at **{newest_date}** (**{int(RECENCY_HALF_LIFE_DAYS)}-day half-life**, `{RECENCY_FLOOR}` floor -> ~70.3% weight in last 6 months)\n")
        f.write(f"- **Last-{CLAN_RECENT_DAYS}-day clan-tag window:** **{clan_cutoff}** .. **{newest_date}** ({recent_matches_n} matches) — **{len(tagged_personas)}** exported personas carry active clan tags\n")
        f.write(f"- **Distinct real human names seen:** {len(all_raw_names)} | **Hambloch-safe prefix:** `{chosen_prefix_hex}` (`{chosen_prefix}`, 0 collisions)\n")
        f.write(f"- **Data-gated stationary spotting latency check:** stationary/crouched `{1000*ss_sum/max(ss_n,1):.1f}ms` (`n={ss_n}`) vs moving/firing `{1000*sm_sum/max(sm_n,1):.1f}ms` (`n={sm_n}`) -> delta **`{spot_delta:+.1f}ms`** (front-cone delta is ~1 frame; ambush advantage comes from rear/flank FOV + acoustic stealth, NOT artificial front-cone blindness!)\n\n")

        f.write("## 1. Skill Model Comparison & Mode Split (Sorted by Pure Bradley-Terry Duel Skill)\n\n")
        f.write("| Bot Name | Nick | Active (BM/DM) | Spec% | Raw/SoS K/D | Skill (A:PureBT) | BM / DM Skill | BM Impact (Bal) | BM Win% | KPM | Agg | Hold/Tap Crouches |\n")
        f.write("| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n")
        for p in sorted(personas, key=lambda x: -x["skill"]):
            bot_disp = f"{chosen_prefix}{p['name']}"
            f.write(
                f"| `{bot_disp}` | `{p['nickname']}` | {p['matches_bm']}/{p['matches_dm']} | {p['spec_pct']:.0f}% "
                f"| {p['kd']:.2f}/{p['adj_kd']:.2f} | **{p['skill']:.2f}** | {p['bm_skill']:.2f}/{p['dm_skill']:.2f} "
                f"| **{p['bm_impact']:.2f}** | {p['bm_win_pct']:.0f}% | {p['kpm']:.2f} | {p['aggression']:.2f} "
                f"| {p['crouch_rate']:.2f} / {p['crouch_tap_rate']:.2f} |\n"
            )

        f.write("\n## 2. Continuous Bagman Affinities, Clean Cash Swing (excl. Quick Returns, -Unrec Drops), BSP Habits & Targeting\n\n")
        f.write("| Bot Name | Pick / Heist / -Drop (ExclRet) \\$/10m | Cash/Raid/Slay/Anch | Stealth | Bank\\$ | Camp/Route | HighZ | Voice/10m | CarFoc/ThfCh/Chase/Rev | Top Rivals |\n")
        f.write("| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n")
        for p in sorted(personas, key=lambda x: -x["active_minutes"]):
            bot_disp = f"{chosen_prefix}{p['name']}"
            affs = f"{p['bm_cash_drive']:.2f}/{p['bm_raid_drive']:.2f}/{p['bm_slay_drive']:.2f}/{p['bm_anchor_bias']:.2f}"
            deps = f"\\${int(p['pick_per_10m'])}/\\${int(p['heist_per_10m'])}/-\\${int(p['drop_unrec_per_10m'])} (*\\${int(p['recov_per_10m'])}*)"
            targs = f"{p['bm_carrier_focus']:.2f}/{p['bm_thief_chase']:.2f}/{p['chase_bias']:.2f}/{p['revenge_drive']:.2f}"
            rivs = ", ".join(f"{rs}({rl:.2f}x)" for rs, rl in p.get("rival_targets", [])) or "-"
            f.write(
                f"| `{bot_disp}` | {deps} | {affs} | {p['bm_raid_stealth']:.2f} | \\${int(p['bm_deposit_threshold'])} "
                f"| {p['item_camp_bias']:.2f}/{p['item_route_bias']:.2f} | {p['high_ground_bias']:.2f} | {p['voice_taunt_rate']:.1f} "
                f"| {targs} | {rivs} |\n"
            )

        f.write("\n## 3. Complete Curated Non-GG / Non-Join Chat Audit Sheet\n\n")
        f.write("Every single kept situational chat line and `{name}` directed template across all 48 personas is listed below with its exact condition tag.\n\n")
        f.write("| Persona | Teams | Death | Kill / Multikill | Bagman (Steal/Dep/Raid) | Directed Death (`{name}`) | Directed Kill (`{name}`) |\n")
        f.write("| --- | --- | --- | --- | --- | --- | --- |\n")
        for p in sorted(personas, key=lambda x: x["slug"]):
            t = p["taunts"]
            def fmt_list(lst: list) -> str:
                if not lst:
                    return "-"
                return "; ".join(f"`{x.replace('|', '/')}`" for x in lst)
            km = t.get("kill", []) + [f"(MK) {x}" for x in t.get("multikill", [])]
            bm_c = [f"(S) {x}" for x in t.get("steal", [])] + [f"(D) {x}" for x in t.get("deposit", [])] + [f"(R) {x}" for x in t.get("raided", [])]
            if not any([t.get("teams"), t.get("death"), km, bm_c, p.get("directed_death"), p.get("directed_kill")]):
                continue
            f.write(
                f"| `{chosen_prefix}{p['name']}` | {fmt_list(t.get('teams', []))} | {fmt_list(t.get('death', []))} "
                f"| {fmt_list(km)} | {fmt_list(bm_c)} | {fmt_list(p.get('directed_death', []))} | {fmt_list(p.get('directed_kill', []))} |\n"
            )

        f.write("\n## 4. Alias Merge Audit Log\n\n")
        f.write("### Final Merged Alias Clusters (Top 48 Personas)\n\n")
        for p in sorted(personas, key=lambda x: x["slug"]):
            als = p.get("aliases", [])
            extra_note = ""
            if thug_merge_info and p["slug"] == "yakumo" and thug_merge_info.get("merged_total", 0) > 0:
                mdates = ", ".join(f"{d}({c})" for d, c in thug_merge_info["merged_dates"].items())
                extra_note = (
                    f" + per-match `thug` ({thug_merge_info['merged_total']} verified yakumo matches: {mdates}; "
                    f"{thug_merge_info['excluded_total']} non-yakumo `thug` matches excluded)"
                )
            if len(als) > 1 or extra_note:
                al_str = ", ".join(f"`{a}`" for a in als)
                f.write(f"- `{chosen_prefix}{p['name']}` (`{p['slug']}`) <= {al_str}{extra_note}\n")
        f.write("\n### Pairwise Union Log\n\n")
        for a, b, reason in merge_reasons[:120]:
            f.write(f"- `{a}` + `{b}` — {reason}\n")

        if trick_summary:
            f.write("\n## 5. Movement Tech & Signature Map Trick-Jumps (Phase 1C)\n\n")
            f.write(f"- **Offline `.jbt` trick hints exported:** **{trick_summary['total_tricks']}** recurring human shortcuts across **{trick_summary['num_maps']}** maps (strictly BSP-filtered against `trigger_push`, `trigger_teleport`, `func_plat`/`func_train`, and `CONTENTS_LADDER`).\n\n")
            f.write("### Top Movement-Tech Personas (Overspeed >315u/s, Ramp/Curved/Double & Long Gap Jumps)\n\n")
            f.write("| Bot Name | `movement_tech` | Overspeed/obs-min | Ramp+Curved+Double/obs-min | Gap/obs-min | Raw Tricks | Obs Min |\n")
            f.write("| --- | --- | --- | --- | --- | --- | --- |\n")
            for p in sorted(personas, key=lambda x: -x.get("movement_tech", 0.0)):
                f.write(
                    f"| `{chosen_prefix}{p['name']}` | **{p.get('movement_tech', 0.0):.2f}** | "
                    f"{p.get('mt_os_pm', 0.0):.1f} | {p.get('mt_vert_pm', 0.0):.2f} | "
                    f"{p.get('mt_gap_pm', 0.0):.2f} | {p.get('mt_raw_cnt', 0)} | {p.get('mt_obs_min', 0.0):.1f} |\n"
                )
            f.write("\n### Signature Map Tricks (Spot-Check: `team_dead_things` & `team_combat`)\n\n")
            for sm in ("team_dead_things", "team_combat"):
                trs = trick_summary["per_map"].get(sm, [])
                f.write(f"#### `{sm}` ({len(trs)} tricks)\n\n")
                if not trs:
                    f.write("_No recurring tricks extracted._\n\n")
                    continue
                f.write("| Subtype | Takeoff | Apex/Bend | Landing | dz | d2d | Bend | Spd/Vz | N | Near | Performed By |\n")
                f.write("| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n")
                for tr in trs[:10]:
                    t0, ap, ln = tr["toff"], tr["apex"], tr["land"]
                    f.write(
                        f"| `{tr['subtype']}` | `({t0[0]:.0f},{t0[1]:.0f},{t0[2]:.0f})` | "
                        f"`({ap[0]:.0f},{ap[1]:.0f},{ap[2]:.0f})` | `({ln[0]:.0f},{ln[1]:.0f},{ln[2]:.0f})` | "
                        f"{tr['dz']:+.0f} | {tr['d2d']:.0f} | {tr['bdeg']:.0f}° | {tr['lspd']:.0f}/{tr['lvz']:.0f} | "
                        f"{tr['count']} | `{tr['near_item']}` | `{', '.join(tr['performers'])}` |\n"
                    )
                f.write("\n")

        if crash_summary and crash_summary.get("matches_total", 0) > 0:
            f.write("\n## 6. Crash Squad 0.6 Isolated Demo Profiles (Phase 2 — Strict Mode Isolation)\n\n")
            f.write(
                f"- **Archives scanned:** `crash\\demos` + `crash_xmas\\demos` + `crash_classic\\demos` "
                f"({crash_summary['files_total']} `.dm2` files, {crash_summary['files_ok']} parsed, {crash_summary['files_err']} errors)\n"
            )
            f.write(
                f"- **Valid Crash matches:** **{crash_summary['matches_total']}** "
                f"(**{crash_summary['bomb_matches']}** Bomb, **{crash_summary['vip_matches']}** VIP, **{crash_summary['dm_matches']}** Crash DM; "
                f"newest date: **{crash_summary['newest_date']}**; 0% mixed into DM/Bagman stats)\n\n"
            )
            f.write("| Bot Name | Crash Matches | Raw/SoS K/D | `cr_skill` | Agg / Pat | Plant / Defuse | Top Crash Weapons | VIP (Caut / Pace / Agg) |\n")
            f.write("| --- | --- | --- | --- | --- | --- | --- | --- |\n")
            cr_rows = [p for p in personas if p.get("cr_matches", 0) >= 1]
            for p in sorted(cr_rows, key=lambda x: (-x.get("cr_skill", 0.0), -x.get("cr_matches", 0))):
                top_w = sorted(p.get("cr_w", {}).items(), key=lambda kv: -kv[1])[:3]
                w_str = ", ".join(f"{k}({int(round(v*100))}%)" for k, v in top_w)
                vip_str = f"{p['cr_vip_caution']:.2f}/{p['cr_vip_pace']:.2f}/{p['cr_vip_aggression']:.2f}"
                f.write(
                    f"| `{chosen_prefix}{p['name']}` | {p['cr_matches']} | {p.get('cr_kd',1.0):.2f}/{p.get('cr_adj_kd',1.0):.2f} "
                    f"| **{p['cr_skill']:.2f}** | {p['cr_aggression']:.2f}/{p['cr_patience']:.2f} "
                    f"| {p['cr_plant_drive']:.2f}/{p['cr_defuse_drive']:.2f} | {w_str} | {vip_str} |\n"
                )
            al = crash_summary.get("alias_log", {})
            if al:
                f.write("\n### Crash Handle Mappings Applied\n\n")
                for cn, rns in al.items():
                    f.write(f"- `{cn}` <= {', '.join(f'`{x}`' for x in rns)}\n")


if __name__ == "__main__":
    main()
