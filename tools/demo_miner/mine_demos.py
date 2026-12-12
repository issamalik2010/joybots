"""
Joybots Demo Miner (mine_demos.py)

Runs native dm2_extract.exe in parallel across C:\\Games\\kingpin2\\main\\demos\\*.dm2,
filters out test/non-DM/non-Bagman recordings, applies recency weighting (favoring
2025-2026 matches), merges aliases/clan-tags (cross-checked with distinctive custom
Kingpin head skins), verifies a collision-free Hambloch-safe bot prefix, and exports:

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
import subprocess
import sys
import time
from collections import Counter, defaultdict
from typing import Dict, List, Optional, Set, Tuple

DEMO_DIR = r"C:\Games\kingpin2\main\demos"
REPO_ROOT = r"C:\Repos\kingpin-joybots"
EXTRACTOR = os.path.join(REPO_ROOT, "tools", "demo_miner", "dm2_extract.exe")
CACHE_DIR = os.path.join(REPO_ROOT, "tools", "demo_miner", ".cache")
PERSONA_DIR = os.path.join(REPO_ROOT, "assets", "personas")
DOCS_DIR = os.path.join(REPO_ROOT, "docs")

WEAPONS = ["hmg", "tommy", "shotgun", "bazooka", "flamethrower", "pistol", "grenade", "pipe"]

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
# Genuine delimited clan suffixes only (excludes stray ']' and Kingpin duplicate-slot ' 2')
CLAN_SUFFIX_TAG_RE = re.compile(
    r"(?:\)[A-Za-z0-9_\-\^]{1,6}\(|\[[A-Za-z0-9_\-\.\^]{1,6}\]|\{[A-Za-z0-9_\-\.\^]{1,6}\}|"
    r"\([A-Za-z0-9_\-\.\^]{1,6}\)|<[A-Za-z0-9_\-\.]{1,6}>|=[A-Za-z0-9_\-]{1,6}=)$",
    re.IGNORECASE,
)
CLAN_RECENT_DAYS = 30
MAX_BASE_NAME_LEN = 12  # + 1-char bot prefix fits MonkeyMod's 13-char scoreboard limit

# Stock placeholder names shared by random newcomers (keep in generic pool, not named personas)
PLACEHOLDER_NAMES = {"unnamed", "badinfo", "player", "thug", "kingpin", "name"}

# Strict situational chat filters (OMIT anything whose exact trigger isn't clear!)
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
    r"(?:\b(?:teams|tteams|yteams|even\s+teams|even\s+up|fix\s+teams|mix\s+teams|"
    r"unstack|stacked|unfair\s+teams|rebalance|balance\s+teams|look\s+at\s+the\s+line\s*up|"
    r"what\s+happened\s+to\s+our\s+team|fuck\s+happened\s+to\s+our\s+team)\b)",
    re.IGNORECASE,
)
TEAMS_EXCLUDE_SUBSTRS = (
    "ffa", "dont care", "don't care", "cool teams", "finally even", "fiannllly",
    "teams or maps", "switched teams", "if only", "good teams", "gg", "great teams",
    "like teams", "love teams", "joined", "join ", "auto teams", "make it",
    "want teams", "no teams", "what teams", "which team", "team chat", "rocket",
    "joysey", "skillfull", "we are the team", "even up the score", "teams maybe",
    "team nam", "seem pretty good", "seems the way", "looking good", "look fine",
    "fixed", "both his", "shotgun teams", "i will even up",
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
    r"green\s+is|in\s+there|jump\s+on|play\s+kp|at\s+money|not\s+for)\b",
    re.IGNORECASE,
)

# Strict full-message situational exclamations (if we can't be 100% sure why they said it, OMIT IT!)
RE_KILL_TAUNT = re.compile(
    r"^(?:boom|kaboom|pow(?:\s+pow)?|bam|bang|splat|pop|owned|pwned|rekt|wrecked|crushed|"
    r"smoked|smokin|melted|fried|roasted|burned|busted|dropped|sit\s+down|gotcha|got\s+u|"
    r"got\s+you|got\s+em|got\s+him|got\s+her|nice\s+try|nt|nope|denied|not\s+today|"
    r"too\s+easy|ez|easy|clean|sweet|headshot|sniped|tagged|hup\s+hup|eat\s+that|"
    r"eat\s+it|get\s+some|suck\s+it|ouch|oooh|oof|rip|haha+|hehe+|lol|lmao|rofl|"
    r"woot|woo+|hell\s+yeah|fuck\s+yeah|yess+|oops|sorry|sry|ahh\s+sry|my\s+bad|"
    r"take\s+that|stay\s+down|sorry\s+you\s+spooked\s+me|haha\s+\d)[!\.\?\s]*$",
    re.IGNORECASE,
)

RE_DEATH_REACTION = re.compile(
    r"^(?:ns|n1|nice|nice\s+shot|good\s+shot|great\s+shot|good\s+one|wp|well\s+played|"
    r"damn|dam|dammit|damnit|god\s+damn|fuck|fucks|fucking\s+bs|fucking\s+hell|shit|shitty|"
    r"bs|pure\s+bs|bullshit|horse\s*shit|wtf|wth|ffs|jfc|smh|omg|omfg|ow+|ouch|oof|ugh|"
    r"arg+|argh|gah|grr+|crap|lucky|lucky\s+shot|how|what|no\s+way|unreal|insane|wow|whoa|"
    r"jeez|geez|jesus|christ|cheap|camper|camping|bastard|jerk|bitch|got\s+me|oops|my\s+bad|"
    r"what\s+the\s+fuck|wtf\s+was\s+that|lol|lmao|haha+)[!\.\?\s]*$",
    re.IGNORECASE,
)

RE_BAGMAN_REACTION = re.compile(
    r"\b(?:cash|money|safe|bag|bags|thief|steal|stole|stolen|rob|robbed|heist|bank|banked|"
    r"deposit|deposited|payday|rich|broke|mine|ours|yoink|defend|guard|on\s+guard|watch\s+safe|"
    r"our\s+safe|the\s+safe|get\s+him|stop\s+him|kill\s+him|greedy|jackpot|loot|counterfit)\b",
    re.IGNORECASE,
)

RE_RIVAL_DEATH = re.compile(
    r"\b(?:fuck|f\s*u|fu|damn|dam|dammit|hate|stop|ns|n1|nice|good\s+shot|lucky|bs|bullshit|"
    r"wtf|ouch|ow+|oof|god|jerk|dick|ass|bitch|bastard|cheap|camper|camp|hax|cheat|aimbot|"
    r"got\s+me|killing\s+me|kill\s+me|leave\s+me|cmon|come\s+on|ffs|wow|lol|flames)\b",
    re.IGNORECASE,
)

RE_RIVAL_KILL = re.compile(
    r"\b(?:gotcha|got\s+u|got\s+you|got\s+yua|boom|pow|sit\s+down|owned|rekt|lol|lmao|haha|hehe|"
    r"sorry|sry|oops|nice\s+try|nt|nope|denied|eat\s+that|ouch|oof|rip|sweet)\b",
    re.IGNORECASE,
)

GENERIC_FILLER_CHAT = {"lol", "lmao", "rofl", "haha", "hehe", "heh", "ok", "k", "kk", "yep", "yup", "nope", "hm", "hmm"}

# Community nickname aliases -> canonical handle substring (used ONLY for exact rival detection)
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
    "beedub": "beedubchamp",
    "bdub": "beedubchamp",
    "mrdamage": "mrdamage",
    "mr d": "mrdamage",
    "mrd": "mrdamage",
    "killa": "killa",
    "yakumo": "yakumo",
    "yak": "yakumo",
    "yuak": "yakumo",
    "willdeharp": "willdeharp",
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
    "rat": "rat",
    "cleo": "cleopatra",
    "nam": "nam",
    "n@m": "nam",
    "kush": "kush",
    "krypto": "krypto",
    "toast": "toast",
    "t0ast": "toast",
    "t0@st": "toast",
    "bigdaddy": "bigdaddy",
    "misterx": "mister_x",
}

GENERIC_BOT_NAMES = [
    "Thug", "Blunt", "Lamont", "Fingers", "BigWillie", "Louie",
    "Lenny", "Heilman", "Moker", "Runt", "Slug", "Stacy",
    "Vasquez", "Carl", "Carly", "Buster",
]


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


def extract_one(path: str) -> Tuple[str, Optional[List[dict]], Optional[str]]:
    os.makedirs(CACHE_DIR, exist_ok=True)
    bn = os.path.basename(path)
    stat = os.stat(path)
    cache_path = os.path.join(CACHE_DIR, f"{bn}.{stat.st_size}.{int(stat.st_mtime)}.json")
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
            json.dump(data, f)
        return path, data, None
    except Exception as e:
        return path, None, str(e)


def strip_clan_name(raw: str) -> str:
    s = raw.strip()
    # Remove wrapping asterisks/dashes/tildes like *Rossi*
    s = CLAN_PREFIX_RE.sub("", s).strip()
    s = CLAN_SUFFIX_RE.sub("", s).strip()
    s = s.strip("*-_=~`^|:;,. ")
    if len(s) < 2:
        s = raw.strip(" ")
    return s


def extract_clan_tag(raw: str) -> Tuple[str, str]:
    """Return (prefix_tag, suffix_tag) for a raw handle, or ('', '') if no clan tag."""
    s = raw.strip()
    m_pre = CLAN_PREFIX_RE.match(s)
    prefix = m_pre.group(0).lstrip() if m_pre else ""
    rem = s[m_pre.end():].strip() if m_pre else s
    # Ignore Kingpin duplicate-slot suffixes (' 2') when checking for trailing clan tags
    rem_noslot = re.sub(r"\s+\d+$", "", rem)
    m_suf = CLAN_SUFFIX_TAG_RE.search(rem_noslot)
    suffix = m_suf.group(0).strip() if m_suf else ""
    core_rem = rem_noslot[:m_suf.start()].strip() if m_suf else rem_noslot
    # Guard against decorative full-name wrappers like '=Phoenix=' matching as a tag
    if len(re.sub(r"[^A-Za-z0-9]", "", core_rem)) < 2:
        return ("", "")
    return (prefix, suffix)


def build_tagged_display_name(
    prefix: str,
    suffix: str,
    base: str,
    max_len: int = MAX_BASE_NAME_LEN,
) -> str:
    """Combine clan prefix/suffix with base handle within max_len (dropping tag if base < 3 chars)."""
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
        # Tag too long to leave a recognizable handle; fall back to untagged core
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
    """Return (model, head, body, legs) from e.g. 'female_chick/jy2 032 033 1000'."""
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
    """Exact MonkeyMod p_client.c:1734-1750 Bagman team skins:
    Team 1 (Dragons): male_thug=(091,058), female_chick=(058,056), male_runt=(056,058)
    Team 2 (Nikki):   male_thug=(031,031), female_chick=(032,033), male_runt=(030,031)
    """
    if (body, legs) in (("091", "058"), ("058", "056"), ("056", "058"), ("058", "091")):
        return "dragons"
    if (body, legs) in (("031", "031"), ("032", "033"), ("033", "032"), ("030", "031")):
        return "nikki"
    return None


def is_distinctive_head(model: str, head: str) -> bool:
    if not head or len(head) < 2:
        return False
    # Purely 3-digit numeric heads (001..150) are stock Kingpin heads shared by many people
    if RE_STOCK_HEAD.match(head):
        return False
    # Custom/community skins like jy2, two, rei, cl2, 00c, 5aa, 700, got, hlk, g1f, blb
    return True


def clean_chat_line(msg: str) -> Optional[str]:
    s = msg.strip()
    if not s or len(s) < 2 or len(s) > 84:
        return None
    low = s.lower()
    # Skip console/server commands, votes, URLs, IPs, passwords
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
    # Strip quotes / backslashes / semicolons that could interfere with Q2 cmd/cfg parsing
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


def main() -> None:
    t_start = time.time()
    all_files = sorted(glob.glob(os.path.join(DEMO_DIR, "*.dm2")))
    print(f"Found {len(all_files)} .dm2 files in {DEMO_DIR}")

    kept_files: List[Tuple[str, datetime.date]] = []
    skipped_files: List[Tuple[str, str]] = []
    for p in all_files:
        reason = should_skip_file(p)
        if reason:
            skipped_files.append((os.path.basename(p), reason))
        else:
            kept_files.append((p, parse_demo_date(p)))

    print(f"Extracting {len(kept_files)} match demos ({len(skipped_files)} test/small/other skipped)...")

    extracted: List[Tuple[str, datetime.date, List[dict]]] = []
    errors = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=min(12, os.cpu_count() or 4)) as pool:
        futs = {pool.submit(extract_one, p): (p, d) for p, d in kept_files}
        done_n = 0
        for fut in concurrent.futures.as_completed(futs):
            p, d = futs[fut]
            _, data, err = fut.result()
            done_n += 1
            if done_n % 40 == 0 or done_n == len(kept_files):
                print(f"  progress: {done_n}/{len(kept_files)} ({time.time() - t_start:.1f}s)")
            if err or data is None:
                errors += 1
                continue
            extracted.append((p, d, data))

    print(f"Extraction done in {time.time() - t_start:.1f}s ({len(extracted)} files ok, {errors} failed)")

    # Filter to valid DM and Bagman match segments
    valid_matches: List[Tuple[str, datetime.date, dict]] = []
    all_raw_names: Set[str] = set()
    newest_date = datetime.date(2023, 1, 1)

    for path, fdate, matches in extracted:
        for m in matches:
            for p in m.get("players", []):
                if p.get("name"):
                    all_raw_names.add(p["name"])
            gd = (m.get("gamedir") or "").lower()
            if gd in SKIP_GAMEDIRS:
                continue
            mode = m.get("mode", "deathmatch")
            if mode not in ("bagman", "deathmatch"):
                continue
            dur = float(m.get("duration", 0.0))
            players = m.get("players", [])
            prints = m.get("prints", [])
            if dur < 60.0 or len(players) < 2 or len(prints) < 5:
                continue
            # Also require real gameplay activity (not empty idle map rotation)
            if not m.get("map"):
                continue
            if fdate > newest_date:
                newest_date = fdate
            valid_matches.append((os.path.basename(path), fdate, m))

    print(f"Valid DM/Bagman matches: {len(valid_matches)} (newest date: {newest_date})")
    bm_count = sum(1 for _, _, m in valid_matches if m["mode"] == "bagman")
    dm_count = sum(1 for _, _, m in valid_matches if m["mode"] == "deathmatch")
    print(f"  Bagman matches: {bm_count} | Deathmatch matches: {dm_count}")

    # Verify Hambloch-safe unspoofable bot prefix against ALL raw player names ever observed
    # Raw byte 0xAB ('+' | 0x80) renders as gold '+' in KPX console/chat, bright-white '+' in stock,
    # crisp '+' on scoreboard, and '«' in server logs / Hambloch; players cannot type/send high-bit bytes!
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
    # PASS 1: Gather raw-name stats + distinctive head-skin fingerprints + co-occurrence
    # =========================================================================
    raw_weight: Dict[str, float] = defaultdict(float)
    raw_matches: Dict[str, int] = defaultdict(int)
    raw_recent_30d: Dict[str, int] = defaultdict(int)
    raw_head_counts: Dict[str, Counter] = defaultdict(Counter)
    raw_all_heads: Dict[str, Counter] = defaultdict(Counter)
    head_to_norms: Dict[Tuple[str, str], Counter] = defaultdict(Counter)
    co_occur: Set[Tuple[str, str]] = set()

    for fname, fdate, m in valid_matches:
        age_days = max(0, (newest_date - fdate).days)
        in_recent_30d = age_days <= CLAN_RECENT_DAYS
        w = max(0.08, 0.5 ** (age_days / 180.0))
        match_rns = []
        for p in m["players"]:
            rn = p["name"]
            if not rn or normalize_handle(rn) in PLACEHOLDER_NAMES or rn.lower() in PLACEHOLDER_NAMES:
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
                    co_occur.add((a, b) if a < b else (b, a))

    # Build alias merge clusters using union-find over raw names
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
            return  # Never merge two handles that played simultaneously in the same match!
        if raw_weight[ra] >= raw_weight[rb]:
            parent[rb] = ra
            cluster_members[ra] |= cluster_members[rb]
        else:
            parent[ra] = rb
            cluster_members[rb] |= cluster_members[ra]
        reasons_log.append((a, b, reason))

    merge_reasons: List[Tuple[str, str, str]] = []

    # Rule 1: Identical normalized core handle (after stripping clan tags / decoration)
    # Allow even if co-occurring in match list (happens when a player changes tag mid-match!)
    by_norm: Dict[str, List[str]] = defaultdict(list)
    for rn in sorted(raw_weight, key=lambda x: -raw_weight[x]):
        by_norm[normalize_handle(rn)].append(rn)
    for nh, names in by_norm.items():
        if len(nh) >= 2 and len(names) > 1:
            base = names[0]
            for other in names[1:]:
                union(base, other, f"clan/core match '{nh}'", merge_reasons, check_co=False)

    # Rule 2: Identical leetspeak-folded core handle (min len 4, e.g. t0@st == t0aSt == toast)
    by_leet: Dict[str, List[str]] = defaultdict(list)
    for rn in sorted(raw_weight, key=lambda x: -raw_weight[x]):
        lf = leet_fold_raw(rn)
        if len(lf) >= 4:
            by_leet[lf].append(rn)
    for lf, names in by_leet.items():
        if len(names) > 1:
            base = names[0]
            for other in names[1:]:
                union(base, other, f"leet-core match '{lf}'", merge_reasons, check_co=False)

    # Rule 3: Exclusive distinctive custom head skin (e.g. female_chick/jy2, male_thug/5aa)
    primary_distinct_head: Dict[str, Tuple[str, str]] = {}
    for rn, hc in raw_head_counts.items():
        if not hc:
            continue
        top_h, top_w = hc.most_common(1)[0]
        tot_w = sum(hc.values())
        if top_w / max(tot_w, 1e-6) >= 0.55 and raw_matches[rn] >= 1:
            primary_distinct_head[rn] = top_h

    by_head: Dict[Tuple[str, str], List[str]] = defaultdict(list)
    for rn, h in primary_distinct_head.items():
        by_head[h].append(rn)
    for h, names in by_head.items():
        distinct_cores = set(normalize_handle(n) for n in names)
        if 2 <= len(distinct_cores) <= 12:
            names_sorted = sorted(names, key=lambda x: -raw_weight[x])
            anchor = names_sorted[0]
            for other in names_sorted[1:]:
                na, nb = leet_fold_raw(anchor), leet_fold_raw(other)
                share_stem = len(na) >= 3 and len(nb) >= 3 and (na[:3] == nb[:3] or na in nb or nb in na)
                if share_stem:
                    union(anchor, other, f"custom head {h[0]}/{h[1]} + stem", merge_reasons, check_co=False)
                elif raw_matches[other] < 12 and len(distinct_cores) <= 3:
                    union(anchor, other, f"custom head {h[0]}/{h[1]}", merge_reasons, check_co=True)

    # Rule 4: Prefix-stem + identical primary (model, head) skin (e.g. Cent + Centurion1121 on male_runt/017)
    primary_any_head: Dict[str, Tuple[str, str]] = {}
    for rn, hc in raw_all_heads.items():
        if hc:
            primary_any_head[rn] = hc.most_common(1)[0][0]
    all_rns_sorted = sorted(raw_weight, key=lambda x: -raw_weight[x])
    for i in range(len(all_rns_sorted)):
        a = all_rns_sorted[i]
        na = leet_fold(normalize_handle(a))
        if len(na) < 3:
            continue
        ha = primary_any_head.get(a)
        for j in range(i + 1, len(all_rns_sorted)):
            b = all_rns_sorted[j]
            if find(a) == find(b):
                continue
            nb = leet_fold(normalize_handle(b))
            if len(nb) < 3:
                continue
            hb = primary_any_head.get(b)
            # Same exact (model, head) and one core name starts with the other (min 3 chars, e.g. cent / centurion1121, cas / casperuk)
            if ha and hb and ha == hb and ha[1] != "001":
                if (len(na) >= 3 and nb.startswith(na)) or (len(nb) >= 3 and na.startswith(nb)):
                    union(a, b, f"prefix stem + same head {ha[0]}/{ha[1]}", merge_reasons, check_co=True)
            # Phonetic match for bdub / bdubchmp / beedubchamp (never co-occur)
            if (na.startswith("bdub") and nb.startswith("beedub")) or (nb.startswith("bdub") and na.startswith("beedub")):
                union(a, b, "phonetic handle match (bdub/beedub)", merge_reasons, check_co=True)

    # Assign canonical display name for each cluster
    clusters: Dict[str, List[str]] = defaultdict(list)
    for rn in raw_weight:
        clusters[find(rn)].append(rn)

    raw_to_canon: Dict[str, str] = {}
    canon_aliases: Dict[str, List[str]] = {}
    canon_display: Dict[str, str] = {}
    canon_clan_tag: Dict[str, str] = {}
    canon_recent_30d: Dict[str, int] = {}
    used_canon_lower: Set[str] = set()
    used_display_lower: Set[str] = set()

    for root, members in sorted(clusters.items(), key=lambda kv: -sum(raw_weight[x] for x in kv[1])):
        members_sorted = sorted(members, key=lambda x: -raw_weight[x])
        # Pick cleanest stripped core handle from top weighted member, fitting <= 12 chars (for 1-char prefix -> 13 chars)
        top_raw = members_sorted[0]
        cand = strip_clan_name(top_raw)
        if len(cand) > MAX_BASE_NAME_LEN:
            cand = cand[:MAX_BASE_NAME_LEN].rstrip(" _-.")
        if len(cand) < 2:
            cand = top_raw[:MAX_BASE_NAME_LEN].strip()
        # Ensure uniqueness of core handle (used for stable slug & rival matching)
        base_cand = cand
        suf = 2
        while cand.lower() in used_canon_lower:
            cand = f"{base_cand[:MAX_BASE_NAME_LEN - len(str(suf))]}{suf}"
            suf += 1
        used_canon_lower.add(cand.lower())
        canon_aliases[cand] = members_sorted
        for mname in members_sorted:
            raw_to_canon[mname] = cand

        # Resolve display name with most-frequent clan tag from the last 30 days of demos
        # (no clan tag if the player had no recent appearances or used no tag most often in that window)
        tag_counts: Counter = Counter()
        tag_top_raw: Dict[Tuple[str, str], Tuple[int, float, str]] = {}
        recent_total = 0
        for mname in members_sorted:
            rc = raw_recent_30d.get(mname, 0)
            if rc <= 0:
                continue
            recent_total += rc
            tag_pair = extract_clan_tag(mname)
            tag_counts[tag_pair] += rc
            prev = tag_top_raw.get(tag_pair)
            cand_rank = (rc, raw_weight[mname], mname)
            if prev is None or cand_rank > prev:
                tag_top_raw[tag_pair] = cand_rank
        canon_recent_30d[cand] = recent_total

        disp = cand
        chosen_tag_str = ""
        if recent_total > 0 and tag_counts:
            # Break ties by preferring untagged only if truly tied? No, sort by (-count, tag == ('',''), -top_weight)
            best_tag = sorted(
                tag_counts.items(),
                key=lambda kv: (-kv[1], 1 if kv[0] == ("", "") else 0, -tag_top_raw[kv[0]][1]),
            )[0][0]
            pre_tag, suf_tag = best_tag
            if pre_tag or suf_tag:
                # Prefer the stripped base from the most-used recent raw name carrying that tag (e.g. [KING]bdub)
                rep_raw = tag_top_raw[best_tag][2]
                rep_base = strip_clan_name(rep_raw)
                if len(rep_base) < 2:
                    rep_base = cand
                disp = build_tagged_display_name(pre_tag, suf_tag, rep_base, MAX_BASE_NAME_LEN)
                chosen_tag_str = f"{pre_tag}{suf_tag}".strip()

        # Guard against colliding display names or leading bot prefix char
        if disp.startswith(chosen_prefix):
            disp = disp.lstrip(chosen_prefix) or cand
        base_disp = disp
        dsuf = 2
        while disp.lower() in used_display_lower:
            suf_s = str(dsuf)
            disp = f"{base_disp[:MAX_BASE_NAME_LEN - len(suf_s)]}{suf_s}"
            dsuf += 1
        used_display_lower.add(disp.lower())
        canon_display[cand] = disp
        canon_clan_tag[cand] = chosen_tag_str

    # =========================================================================
    # PASS 2: Accumulate deep DM + Bagman behavioral statistics & contextual chat
    # =========================================================================
    def new_mode_stats() -> dict:
        return {
            "weight": 0.0,
            "matches": 0,
            "minutes": 0.0,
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
            "air_sum": 0.0,
            "jump_sum": 0.0,
            "sample_w": 0.0,
            "burst_short": 0.0,
            "burst_med": 0.0,
            "deposits_w": [],       # (amount, weight) — all deposits (pickup + stolen bagcash)
            "pickup_deposits_w": [], # (amount, weight) — pure currentcash pickup deposits (<= $150, non-steal)
            "deposit_total": 0.0,
            "steals_count": 0.0,
            "steals_total": 0.0,
            "pov_yaw_sum": 0.0,
            "pov_yaw_w": 0.0,
            "pov_fast_sum": 0.0,
            "pov_strafe_sum": 0.0,
            "pov_samples": 0.0,
            "pov_low_fight": 0.0,
            "pov_low_retreat": 0.0,
            "pov_cash_fire_sum": 0.0,
            "pov_cash_fire_w": 0.0,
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
                "map_zones": defaultdict(lambda: defaultdict(float)),  # map -> (cx, cy) -> weighted_hits
                "chats_total_w": 0.0,
                "chat_buckets": defaultdict(list),  # bucket -> list[(weight, text)]
                "rival_death": defaultdict(list),   # target_canon -> list[(weight, text)]
                "rival_kill": defaultdict(list),    # target_canon -> list[(weight, text)]
            }
            p_data[canon] = d
        return d

    # Build canonical player mention lookup (safe nicknames >= 3 chars, excluding common English words)
    COMMON_ENGLISH_SKIP = {
        "rat", "will", "god", "king", "red", "blue", "big", "bad", "mad", "man", "boy", "dog",
        "cat", "ace", "pro", "one", "two", "max", "ice", "gun", "war", "die", "hit", "run",
        "the", "and", "for", "you", "are", "not", "all", "can", "was", "but", "now", "out",
        "new", "old", "way", "who", "boy", "did", "its", "let", "put", "say", "she", "too",
        "use", "dad", "mom", "fox", "sky", "sun", "bar", "car", "top", "hot", "low", "fun",
        "guy", "bro", "son", "doc", "sir", "don", "bob", "joe", "sam", "ben", "tom", "dan",
        "jim", "tim", "rob", "ray", "lee", "jay", "rex", "leo", "gus", "ash", "zed", "neo",
    }
    canon_by_slug: Dict[str, str] = {}
    for canon in canon_aliases:
        canon_by_slug[slugify(canon)] = canon

    mention_to_canon: Dict[str, str] = {}
    for canon in canon_aliases:
        c_low = canon.lower()
        c_norm = normalize_handle(canon)
        if len(c_low) >= 4 and c_low not in COMMON_ENGLISH_SKIP:
            mention_to_canon[c_low] = canon
        if len(c_norm) >= 4 and c_norm not in COMMON_ENGLISH_SKIP:
            mention_to_canon[c_norm] = canon
    for nick, target_hint in KNOWN_NICKNAMES.items():
        # Resolve target_hint to an actual canonical player name if present
        resolved = None
        for canon in canon_aliases:
            if slugify(canon) == target_hint or normalize_handle(canon).startswith(target_hint.replace("_", "")):
                resolved = canon
                break
        if resolved:
            mention_to_canon[nick] = resolved

    # Precompile word-boundary mention regexes (longest first)
    mention_patterns: List[Tuple[re.Pattern, str]] = [
        (re.compile(r"(?<![a-z0-9])" + re.escape(tok) + r"(?![a-z0-9])", re.IGNORECASE), canon)
        for tok, canon in sorted(mention_to_canon.items(), key=lambda kv: -len(kv[0]))
    ]

    def find_mentioned_players(msg: str, speaker_canon: str) -> List[str]:
        hits: List[str] = []
        for pat, target_c in mention_patterns:
            if target_c == speaker_canon:
                continue
            if pat.search(msg):
                if target_c not in hits:
                    hits.append(target_c)
        return hits

    # Track global POV calibration baselines for all bots
    global_pov = {
        "yaw_sum": 0.0, "yaw_n": 0.0, "fast_sum": 0.0,
        "speed_sum": 0.0, "samples": 0.0,
        "strafe_sum": 0.0, "duck_sum": 0.0, "jump_sum": 0.0,
    }

    for fname, fdate, m in valid_matches:
        age_days = max(0, (newest_date - fdate).days)
        w = max(0.08, 0.5 ** (age_days / 180.0))
        mode_key = "bm" if m["mode"] == "bagman" else "dm"
        dur_min = max(0.5, float(m["duration"]) / 60.0)
        mapname = m["map"]

        # Map player presence, skins, PVS kinematics, and map zones
        match_canons: Set[str] = set()
        for p in m["players"]:
            rn = p["name"]
            canon = raw_to_canon.get(rn)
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
            for bucket in (pd["all"], pd[mode_key]):
                samp = p.get("samples", 0)
                if samp > 0:
                    bucket["sample_w"] += samp * w
                    bucket["duck_sum"] += p.get("duck", 0) * w
                    bucket["air_sum"] += p.get("air", 0) * w
                    bucket["jump_sum"] += p.get("jumps", 0) * w
                sn = p.get("speed_n", 0)
                if sn > 0:
                    bucket["speed_sum"] += p.get("speed_sum", 0.0) * w
                    bucket["speed_w"] += sn * w
                bucket["burst_short"] += p.get("burst_short", 0) * w
                bucket["burst_med"] += p.get("burst_med", 0) * w
                for wn, cnt in p.get("flashes", {}).items():
                    bucket["weap_flashes"][wn] += cnt * w
                for wn, pair in p.get("dists", {}).items():
                    dsum, dn = pair
                    if dn > 0:
                        bucket["dist_sum"][wn] += dsum * w
                        bucket["dist_w"][wn] += dn * w

            # Map zones (weighted)
            for cx, cy, cnt in p.get("zones", []):
                pd["map_zones"][mapname][(cx, cy)] += cnt * w

        for canon in match_canons:
            pd = get_pdata(canon)
            for bucket in (pd["all"], pd[mode_key]):
                bucket["weight"] += w
                bucket["matches"] += 1
                bucket["minutes"] += dur_min * w

        # POV kinematics
        pov_raw = m.get("pov", "")
        pk = m.get("pov_kin", {})
        if pk.get("samples", 0) > 20:
            global_pov["samples"] += pk["samples"] * w
            global_pov["speed_sum"] += pk["speed_sum"] * w
            global_pov["yaw_sum"] += pk["yaw_sum"] * w
            global_pov["yaw_n"] += pk["yaw_n"] * w
            global_pov["fast_sum"] += pk["yaw_fast"] * w
            global_pov["strafe_sum"] += pk["strafe_rev"] * w
            global_pov["duck_sum"] += pk["duck"] * w
            global_pov["jump_sum"] += pk["jumps"] * w

            pov_canon = raw_to_canon.get(pov_raw)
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
                    # Also fold high-precision POV speed/duck/jump into player stats!
                    bucket["sample_w"] += pk["samples"] * w
                    bucket["duck_sum"] += pk["duck"] * w
                    bucket["air_sum"] += pk["air"] * w
                    bucket["jump_sum"] += pk["jumps"] * w
                    bucket["speed_sum"] += pk["speed_sum"] * w
                    bucket["speed_w"] += pk["samples"] * w

        # Parse chronological prints for kills, deposits, steals, and strictly situational chat!
        # recent_events tuples: (t, ev_type, canon_actor, canon_other)
        recent_events: List[Tuple[float, str, str, Optional[str]]] = []
        last_kill_t: Dict[str, float] = {}
        active_steal_t: Dict[str, float] = {}  # canon -> last safe-steal timestamp in match
        killed_by_in_match: Dict[Tuple[str, str], float] = {}  # (victim, killer) -> last_t
        match_ended_t: Optional[float] = None
        dur_sec = float(m["duration"])

        for t_ev, lvl, text in m.get("prints", []):
            if lvl != 3 and ("Fraglimit hit" in text or "Timelimit hit" in text or "Cashlimit hit" in text):
                match_ended_t = t_ev

            if lvl == 3:  # PRINT_CHAT
                mc = RE_CHAT_COLON.match(text)
                if not mc:
                    continue
                sp_raw = mc.group(1).strip()
                msg_clean = clean_chat_line(mc.group(2))
                if not msg_clean:
                    continue
                sp_canon = raw_to_canon.get(sp_raw)
                if not sp_canon:
                    continue
                pd = get_pdata(sp_canon)
                pd["chats_total_w"] += w

                low_msg = msg_clean.lower().strip()
                words = low_msg.split()
                mentioned = find_mentioned_players(low_msg, sp_canon)

                # 1. Match-end GG (strictly pure GG near match end — never "gg elf" or "bb gg")
                near_end = (match_ended_t is not None and t_ev >= match_ended_t - 2.0) or (dur_sec - t_ev <= 28.0)
                if near_end and not mentioned and RE_PURE_GG.match(msg_clean):
                    pd["chat_buckets"]["gg"].append((w, msg_clean))
                    continue

                # 2. Pure join greeting (strictly general greeting, zero named shoutouts!)
                if not mentioned and RE_PURE_JOIN.match(msg_clean):
                    pd["chat_buckets"]["join"].append((w, msg_clean))
                    continue

                # 3. Bagman / teamplay team-imbalance complaints (e.g. Louie "um teams", Titan "teams")
                if mode_key == "bm" and not mentioned and len(msg_clean) <= 40 and len(words) <= 6:
                    if RE_TEAMS_COMPLAINT.search(low_msg) and not any(ex in low_msg for ex in TEAMS_EXCLUDE_SUBSTRS):
                        if not META_EXCLUDE_PATTERNS.search(low_msg):
                            pd["chat_buckets"]["teams"].append((w, msg_clean))
                            continue

                # 4. Targeted rival death / kill lines (ONLY when that rival was in the match & involved!)
                if mentioned:
                    if len(mentioned) == 1 and len(msg_clean) <= 46 and len(words) <= 6 and not META_EXCLUDE_PATTERNS.search(low_msg):
                        target_c = mentioned[0]
                        if target_c in match_canons:
                            # Check if target killed speaker recently (or earlier in this match for iconic beefs like "fuck you joy")
                            last_killed_by_t = killed_by_in_match.get((sp_canon, target_c))
                            killed_target_recent = False
                            for et, etype, eactor, eother in reversed(recent_events):
                                if t_ev - et > 9.0:
                                    break
                                if eactor == sp_canon and eother == target_c and etype in ("kill", "multikill"):
                                    killed_target_recent = True
                                    break
                            if killed_target_recent and RE_RIVAL_KILL.search(low_msg):
                                pd["rival_kill"][target_c].append((w, msg_clean))
                            elif (last_killed_by_t is not None and (t_ev - last_killed_by_t) <= 120.0) and RE_RIVAL_DEATH.search(low_msg):
                                pd["rival_death"][target_c].append((w, msg_clean))
                    # Any other line naming another player is OMITTED so bots never address absent players!
                    continue

                # 5. Strictly situational event-correlated combat/Bagman reactions
                # Omit long conversational sentences or anything matching meta/map/vote/life chatter!
                if len(msg_clean) > 42 or len(words) > 6 or META_EXCLUDE_PATTERNS.search(low_msg):
                    continue

                ev_hit = None
                for et, etype, eactor, _eother in reversed(recent_events):
                    dt_ev = t_ev - et
                    if dt_ev > 5.5:
                        break
                    if eactor == sp_canon:
                        if etype == "death" or dt_ev <= 5.0:
                            ev_hit = etype
                            break
                    if mode_key == "bm" and etype == "steal" and dt_ev <= 5.0:
                        ev_hit = "raided"

                if ev_hit == "multikill" and RE_KILL_TAUNT.match(msg_clean):
                    pd["chat_buckets"]["multikill"].append((w, msg_clean))
                elif ev_hit == "kill" and RE_KILL_TAUNT.match(msg_clean):
                    pd["chat_buckets"]["kill"].append((w, msg_clean))
                elif ev_hit == "death" and RE_DEATH_REACTION.match(msg_clean):
                    pd["chat_buckets"]["death"].append((w, msg_clean))
                elif ev_hit == "steal" and mode_key == "bm" and RE_BAGMAN_REACTION.search(low_msg):
                    pd["chat_buckets"]["steal"].append((w, msg_clean))
                elif ev_hit == "deposit" and mode_key == "bm" and RE_BAGMAN_REACTION.search(low_msg):
                    pd["chat_buckets"]["deposit"].append((w, msg_clean))
                elif ev_hit == "raided" and mode_key == "bm" and RE_BAGMAN_REACTION.search(low_msg):
                    pd["chat_buckets"]["raided"].append((w, msg_clean))
                # Otherwise OMIT — zero random banter!
                continue

            # Bagman deposit
            md = RE_DEPOSIT.match(text)
            if md:
                c = raw_to_canon.get(md.group(1).strip())
                amt = int(md.group(2))
                if c and amt > 0:
                    pd = get_pdata(c)
                    st_t = active_steal_t.pop(c, None)
                    is_post_steal = (st_t is not None and (t_ev - st_t) <= 45.0)
                    # Pure currentcash deposits exclude safe-steal runs and >$150 (MAX_CASH_PLAYER=150, so >$150 carries bagcash)
                    is_pure_pickup = (not is_post_steal) and (amt <= 150)
                    for b in (pd["all"], pd[mode_key]):
                        b["deposits_w"].append((amt, w))
                        if is_pure_pickup:
                            b["pickup_deposits_w"].append((amt, w))
                        b["deposit_total"] += amt * w
                    recent_events.append((t_ev, "deposit", c, None))
                continue

            # Bagman safe steal
            ms = RE_STOLE.match(text)
            if ms:
                c = raw_to_canon.get(ms.group(1).strip())
                amt = int(ms.group(2))
                if c and amt > 0:
                    pd = get_pdata(c)
                    active_steal_t[c] = t_ev
                    for b in (pd["all"], pd[mode_key]):
                        b["steals_count"] += w
                        b["steals_total"] += amt * w
                    recent_events.append((t_ev, "steal", c, None))
                continue

            # Kills
            matched = False
            for pat, weap in KILL_PATTERNS:
                mk = pat.match(text)
                if mk:
                    v_c = raw_to_canon.get(mk.group(1).strip())
                    a_c = raw_to_canon.get(mk.group(2).strip())
                    if v_c:
                        active_steal_t.pop(v_c, None)
                        pdv = get_pdata(v_c)
                        for b in (pdv["all"], pdv[mode_key]):
                            b["deaths"] += w
                        recent_events.append((t_ev, "death", v_c, a_c))
                        if a_c and a_c != v_c:
                            killed_by_in_match[(v_c, a_c)] = t_ev
                    if a_c and a_c != v_c:
                        pda = get_pdata(a_c)
                        is_multi = (a_c in last_kill_t and (t_ev - last_kill_t[a_c]) <= 5.5)
                        last_kill_t[a_c] = t_ev
                        for b in (pda["all"], pda[mode_key]):
                            b["kills"] += w
                            if weap in WEAPONS:
                                b["weap_kills"][weap] += w
                            if is_multi:
                                b["multikills"] += w
                        recent_events.append((t_ev, "multikill" if is_multi else "kill", a_c, v_c))
                    matched = True
                    break
            if matched:
                continue

            # Suicides
            for suf in SUICIDE_SUFFIXES:
                if text.endswith(" " + suf):
                    v_c = raw_to_canon.get(text[: -(len(suf) + 1)].strip())
                    if v_c:
                        pdv = get_pdata(v_c)
                        for b in (pdv["all"], pdv[mode_key]):
                            b["deaths"] += w
                            b["suicides"] += w
                        recent_events.append((t_ev, "death", v_c, None))
                    break

    # =========================================================================
    # PASS 3: Compute clean, calibrated personas & export .jbp files + report
    # =========================================================================
    os.makedirs(PERSONA_DIR, exist_ok=True)
    os.makedirs(DOCS_DIR, exist_ok=True)

    # Clear old .jbp files so stale personas don't linger
    for old_f in glob.glob(os.path.join(PERSONA_DIR, "*.jbp")):
        os.remove(old_f)

    # Global POV baselines
    base_yaw_rate = (global_pov["yaw_sum"] / global_pov["yaw_n"]) if global_pov["yaw_n"] > 0 else 120.0
    base_speed = (global_pov["speed_sum"] / global_pov["samples"]) if global_pov["samples"] > 0 else 210.0

    # Select recurring community players (>= 3 valid matches and >= 15 weighted kills+events, or >= 5 matches)
    qualified = []
    for canon, pd in p_data.items():
        st = pd["all"]
        activity = st["kills"] + st["deaths"] + len(st["deposits_w"]) + st["steals_count"]
        if st["matches"] >= 4 and activity >= 12.0 and st["minutes"] >= 4.0:
            qualified.append((st["weight"] * math.log1p(activity), canon, pd))

    qualified.sort(key=lambda x: -x[0])
    # Keep top 48 most-active recurring community players (plenty of depth, zero one-off noise)
    top_players = qualified[:48]
    print(f"Qualified named community personas: {len(top_players)} (from {len(p_data)} merged clusters)")

    def compute_weapon_weights(st: dict, fallback_st: dict) -> Dict[str, float]:
        # Combine kills (weight 3.0) + muzzleflashes (weight 0.15) with mild shrinkage toward fallback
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
        # Normalize and ensure Kingpin HMG importance is respected without erasing individual flavor
        out = {wname: raw_w[wname] / tot for wname in WEAPONS}
        return out

    def weighted_quantile(pairs: List[Tuple[int, float]], q: float, default: float) -> float:
        if not pairs:
            return default
        sp = sorted(pairs, key=lambda x: x[0])
        tot = sum(w for _, w in sp)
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
            key = txt.lower().strip()
            # Damp generic filler ("lol", "hehe") so real personal catchphrases rise to the top
            mult = 1.25 if 4 <= len(txt) <= 44 else 0.85
            if " " in txt:
                mult *= 1.35  # multi-word phrases are way more recognizable/uncanny!
            if key in GENERIC_FILLER_CHAT:
                mult *= 0.28
            if already_used and key in already_used:
                continue
            scores[key] = scores.get(key, 0.0) + wt * mult
            if key not in best_case or len(txt) >= len(best_case[key]):
                best_case[key] = txt
        ranked = sorted(scores.items(), key=lambda kv: -kv[1])
        out = [best_case[k] for k, _ in ranked[:max_n]]
        if already_used is not None:
            for item in out:
                already_used.add(item.lower().strip())
        return out

    personas_exported: List[dict] = []

    for _rank_score, canon, pd in top_players:
        st_all = pd["all"]
        st_dm = pd["dm"]
        st_bm = pd["bm"]

        # Identity & skins (prefer skins matching player's primary model!)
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

        # Overall combat metrics
        kd = (st_all["kills"] + 3.0) / (st_all["deaths"] + 3.0)
        kpm = st_all["kills"] / max(st_all["minutes"], 1.0)
        dpm = st_all["deaths"] / max(st_all["minutes"], 1.0)
        multi_rate = st_all["multikills"] / max(st_all["kills"], 1.0)

        # Skill calibration around 1.0 (0.55..1.55)
        skill = clamp(0.62 + 0.28 * math.log1p(kd) + 0.16 * min(kpm, 3.0) + 0.45 * multi_rate, 0.55, 1.55)

        # Aggression (pace of engagements: KPM + DPM)
        pace = kpm + dpm
        aggression = clamp((pace - 0.8) / 3.8, 0.20, 0.92)
        if st_all["pov_low_fight"] + st_all["pov_low_retreat"] > 25:
            low_fight_ratio = st_all["pov_low_fight"] / (st_all["pov_low_fight"] + st_all["pov_low_retreat"])
            aggression = clamp(0.65 * aggression + 0.35 * low_fight_ratio, 0.20, 0.92)

        # Retreat HP threshold: aggressive players push down to ~25 HP; cautious peel off at ~55 HP
        retreat_hp = clamp(62.0 - 38.0 * aggression + (10.0 if kd > 1.3 else 0.0), 22.0, 64.0)

        # Movement fingerprint
        avg_speed = (st_all["speed_sum"] / st_all["speed_w"]) if st_all["speed_w"] > 10 else base_speed
        move_pace = clamp(avg_speed / 250.0, 0.65, 1.25)
        duck_rate = clamp((st_all["duck_sum"] / max(st_all["sample_w"], 1.0)) * 2.2, 0.02, 0.55)
        jump_rate = clamp((st_all["jump_sum"] / max(st_all["sample_w"] * 0.2, 1.0)) * 0.45, 0.05, 0.75)
        if st_all["pov_samples"] > 40:
            rev_per_sec = st_all["pov_strafe_sum"] / max(st_all["pov_samples"] * 0.1, 1.0)
            strafe_freq = clamp(0.75 + rev_per_sec * 1.15 + 0.20 * (skill - 0.8), 0.65, 1.55)
            yaw_rate = (st_all["pov_yaw_sum"] / max(st_all["pov_yaw_w"], 1.0))
            aim_turn_speed = clamp(240.0 + (yaw_rate - base_yaw_rate) * 1.1 + (skill - 1.0) * 120.0, 210.0, 520.0)
            flick_bias = clamp(st_all["pov_fast_sum"] / max(st_all["pov_yaw_w"], 1.0) * 2.5, 0.15, 0.85)
        else:
            strafe_freq = clamp(0.55 + 0.45 * move_pace + 0.25 * (skill - 0.8), 0.45, 1.45)
            aim_turn_speed = clamp(250.0 + (skill - 0.8) * 180.0, 220.0, 480.0)
            flick_bias = clamp(0.25 + 0.35 * aggression, 0.15, 0.80)

        # Burst discipline (higher = more deliberate tapping/bursting vs holding M1)
        tot_burst = st_all["burst_short"] + st_all["burst_med"]
        burst_discipline = clamp(st_all["burst_med"] / tot_burst, 0.15, 0.85) if tot_burst > 15 else clamp(0.35 + 0.25 * (skill - 0.8), 0.20, 0.80)

        # Weapon weights (DM & BM)
        w_dm = compute_weapon_weights(st_dm, st_all)
        w_bm = compute_weapon_weights(st_bm, st_all)
        hmg_share = max(w_dm["hmg"], w_bm["hmg"])
        # Always prioritize HMG & cooling mod strongly per Kingpin meta, modulated by persona
        hmg_priority = clamp(1.25 + hmg_share * 1.45, 1.25, 2.20)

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
        dm_aggression = clamp(0.5 * aggression + 0.5 * clamp((dm_kpm + dm_dpm - 0.8) / 4.0, 0.2, 0.95), 0.20, 0.95)
        dm_roam_bias = clamp(0.35 + 0.45 * move_pace * 0.7 + 0.25 * dm_aggression, 0.25, 0.90)
        dm_item_greed = clamp(0.55 + 0.35 * (hmg_priority - 1.2) + (0.15 if kd > 1.15 else 0.0), 0.45, 0.95)
        dm_third_party = clamp(0.30 + 0.55 * dm_aggression, 0.20, 0.90)

        # Bagman sub-profile
        bm_min = max(st_bm["minutes"], 1.0)
        steals_per_10m = (st_bm["steals_count"] / bm_min) * 10.0 if st_bm["minutes"] > 1.5 else 0.6
        dep_per_10m = (st_bm["deposit_total"] / bm_min) * 10.0 if st_bm["minutes"] > 1.5 else 250.0
        bm_kpm = (st_bm["kills"] / bm_min) if st_bm["minutes"] > 1.5 else kpm

        # Pure currentcash deposit thresholds (excludes $200 stolen/dropped bagcash runs > MAX_CASH_PLAYER=150)
        # Empirical Bayes shrinkage toward 2025-2026 community pure-pickup prior (p50=$45, p75=$75) prevents small-N spikes
        pck_pairs = st_bm["pickup_deposits_w"]
        pck_w_tot = sum(wt for _, wt in pck_pairs)
        prior_w = 5.0
        if pck_w_tot > 0.0:
            raw_med = weighted_quantile(pck_pairs, 0.50, 45.0)
            raw_p75 = weighted_quantile(pck_pairs, 0.75, 75.0)
            dep_med = (raw_med * pck_w_tot + 45.0 * prior_w) / (pck_w_tot + prior_w)
            dep_p75 = (raw_p75 * pck_w_tot + 75.0 * prior_w) / (pck_w_tot + prior_w)
        else:
            dep_med = 45.0
            dep_p75 = 75.0
        bm_deposit_threshold = clamp(round(dep_med / 5.0) * 5.0, 25.0, 95.0)
        bm_deposit_greedy = clamp(round(dep_p75 / 5.0) * 5.0, bm_deposit_threshold + 20.0, 130.0)

        # Role weights normalized cleanly
        r_raider = clamp(0.15 + steals_per_10m * 0.38, 0.12, 1.35)
        r_runner = clamp(0.20 + (dep_per_10m / 450.0) * 0.75, 0.18, 1.25)
        r_slayer = clamp(0.20 + bm_kpm * 0.45 + (hmg_share * 0.5), 0.20, 1.35)
        r_defender = clamp(0.30 + (1.0 - min(steals_per_10m / 2.5, 0.7)) * 0.45 + (0.25 if kd > 1.2 else 0.0), 0.18, 1.05)
        rtot = r_raider + r_runner + r_slayer + r_defender
        bm_role_raider = r_raider / rtot
        bm_role_runner = r_runner / rtot
        bm_role_slayer = r_slayer / rtot
        bm_role_defender = r_defender / rtot

        # Carrier caution: quick small depositors play cautiously with cash; heavy fighters still fight
        bm_carrier_caution = clamp(0.95 - (bm_deposit_threshold / 150.0) * 0.45 - (0.25 * aggression), 0.32, 0.92)
        if st_bm["pov_cash_fire_w"] > 20:
            avg_cash_fire = st_bm["pov_cash_fire_sum"] / st_bm["pov_cash_fire_w"]
            # Higher cash while firing -> less cautious
            bm_carrier_caution = clamp(0.55 * bm_carrier_caution + 0.45 * clamp(1.0 - avg_cash_fire / 160.0, 0.2, 0.92), 0.22, 0.92)
        bm_safe_defense = clamp(0.45 + 0.85 * bm_role_defender, 0.35, 0.95)

        # Chat rate (lines per 10 min) & strictly situational taunts (zero random banter!)
        chat_rate = clamp((pd["chats_total_w"] / max(st_all["minutes"], 1.0)) * 10.0, 0.0, 6.0)
        used_t: Set[str] = set()
        gg_lines = pick_taunts(pd["chat_buckets"]["gg"], 5, already_used=used_t)
        if not gg_lines:
            gg_lines = ["gg"]  # Everyone says "gg" at match end!
        taunts = {
            "gg": gg_lines,
            "join": pick_taunts(pd["chat_buckets"]["join"], 5, already_used=used_t),
            "teams": pick_taunts(pd["chat_buckets"]["teams"], 6, already_used=used_t),
            "steal": pick_taunts(pd["chat_buckets"]["steal"], 5, already_used=used_t),
            "deposit": pick_taunts(pd["chat_buckets"]["deposit"], 5, already_used=used_t),
            "raided": pick_taunts(pd["chat_buckets"]["raided"], 5, already_used=used_t),
            "multikill": pick_taunts(pd["chat_buckets"]["multikill"], 5, already_used=used_t),
            "kill": pick_taunts(pd["chat_buckets"]["kill"], 6, already_used=used_t),
            "death": pick_taunts(pd["chat_buckets"]["death"], 6, already_used=used_t),
        }

        # Pick targeted rival lines: 1 best line per distinct rival first (round-robin!) up to 10 death + 6 kill
        rival_taunts: List[Tuple[str, str, str]] = []  # (kind, target_slug, line)
        rd_by_rival: List[Tuple[float, str, List[str]]] = []
        for target_c, entries in pd["rival_death"].items():
            tslug = slugify(target_c)
            picked = pick_taunts(entries, 2)
            if picked:
                rd_by_rival.append((sum(wt for wt, _ in entries), tslug, picked))
        rd_by_rival.sort(key=lambda x: -x[0])
        for slot_i in (0, 1):
            for _, tslug, picked in rd_by_rival:
                if slot_i < len(picked) and sum(1 for k, _, _ in rival_taunts if k == "rival_death") < 10:
                    rival_taunts.append(("rival_death", tslug, picked[slot_i]))

        rk_by_rival: List[Tuple[float, str, List[str]]] = []
        for target_c, entries in pd["rival_kill"].items():
            tslug = slugify(target_c)
            picked = pick_taunts(entries, 2)
            if picked:
                rk_by_rival.append((sum(wt for wt, _ in entries), tslug, picked))
        rk_by_rival.sort(key=lambda x: -x[0])
        for slot_i in (0, 1):
            for _, tslug, picked in rk_by_rival:
                if slot_i < len(picked) and sum(1 for k, _, _ in rival_taunts if k == "rival_kill") < 6:
                    rival_taunts.append(("rival_kill", tslug, picked[slot_i]))

        # Top per-map zone affinities (up to 6 maps, 4 zones each)
        map_zone_entries: List[Tuple[str, float, float, float]] = []
        ranked_maps = sorted(
            pd["map_zones"].items(),
            key=lambda kv: -sum(kv[1].values())
        )[:6]
        for mname, cells in ranked_maps:
            tot_z = sum(cells.values())
            if tot_z < 8.0:
                continue
            top_cells = sorted(cells.items(), key=lambda kv: -kv[1])[:4]
            for (cx, cy), zval in top_cells:
                map_zone_entries.append((mname, cx * 256.0 + 128.0, cy * 256.0 + 128.0, zval / tot_z))

        slug = slugify(canon)
        # Disambiguate duplicate slugs
        existing_slugs = {p["slug"] for p in personas_exported}
        base_slug = slug
        si = 2
        while slug in existing_slugs:
            slug = f"{base_slug}_{si}"
            si += 1

        p_obj = {
            "name": canon_display.get(canon, canon),
            "core_name": canon,
            "clan_tag": canon_clan_tag.get(canon, ""),
            "recent_30d_matches": canon_recent_30d.get(canon, 0),
            "slug": slug,
            "aliases": pd["aliases"],
            "matches_all": st_all["matches"],
            "matches_bm": st_bm["matches"],
            "matches_dm": st_dm["matches"],
            "kd": kd,
            "kpm": kpm,
            "model": model,
            "skin_dm": skin_dm,
            "skin_dragons": skin_dragons,
            "skin_nikki": skin_nikki,
            "skill": skill,
            "aggression": aggression,
            "retreat_hp": retreat_hp,
            "engage_dist": engage_dist,
            "burst_discipline": burst_discipline,
            "strafe_freq": strafe_freq,
            "jump_rate": jump_rate,
            "crouch_rate": duck_rate,
            "move_pace": move_pace,
            "aim_turn_speed": aim_turn_speed,
            "flick_bias": flick_bias,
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
            "rival_taunts": rival_taunts,
            "map_zones": map_zone_entries,
            "steals_per_10m": steals_per_10m,
            "dep_per_10m": dep_per_10m,
        }
        personas_exported.append(p_obj)
        write_jbp(os.path.join(PERSONA_DIR, f"{slug}.jbp"), p_obj)

    # Export roster.cfg
    roster_path = os.path.join(PERSONA_DIR, "roster.cfg")
    with open(roster_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("// Joybots named demo-mined persona roster (auto-generated by mine_demos.py)\n")
        f.write(f"// Hambloch-safe default prefix: {chosen_prefix_hex} (gold '{chosen_prefix}' in-game, '{chosen_prefix_log}' in logs; 0 collisions across {len(all_raw_names)} real names)\n")
        for p in personas_exported:
            f.write(f"{p['slug']}\n")

    # Compute & export generic_profile.jbp (community median + Kingpin best practices)
    def med(key: str, default: float) -> float:
        vals = [p[key] for p in personas_exported if key in p]
        return float(statistics.median(vals)) if vals else default

    generic_taunts = {
        "kill": ["gotcha", "sit down", "nice try", "boom", "clean"],
        "multikill": ["on a roll", "too easy"],
        "death": ["nice shot", "ns", "oof", "damn", "good one"],
        "steal": ["yoink", "thanks for the cash", "cash out"],
        "deposit": ["banked", "money in the safe", "payday"],
        "raided": ["defend the safe!", "stop the thief!", "watch our safe"],
        "join": ["hi", "gl hf", "yo"],
        "gg": ["gg", "ggs", "good game"],
        "teams": ["teams?", "even teams?"],
    }
    generic_obj = {
        "name": "Generic",
        "slug": "generic_profile",
        "aliases": GENERIC_BOT_NAMES,
        "model": "male_thug",
        "skin_dm": "male_thug/009 019 017",
        "skin_dragons": "male_thug/009 091 058",
        "skin_nikki": "male_thug/009 031 031",
        "skill": round(med("skill", 1.0), 3),
        "aggression": round(med("aggression", 0.55), 3),
        "retreat_hp": round(med("retreat_hp", 42.0), 1),
        "engage_dist": round(med("engage_dist", 460.0), 1),
        "burst_discipline": round(med("burst_discipline", 0.45), 3),
        "strafe_freq": round(med("strafe_freq", 0.90), 3),
        "jump_rate": round(med("jump_rate", 0.28), 3),
        "crouch_rate": round(med("crouch_rate", 0.14), 3),
        "move_pace": round(med("move_pace", 1.00), 3),
        "aim_turn_speed": round(med("aim_turn_speed", 310.0), 1),
        "flick_bias": round(med("flick_bias", 0.45), 3),
        "hmg_priority": 1.85,  # Best-practice strong HMG + cooling mod priority
        "w_dm": {"hmg": 0.36, "tommy": 0.24, "shotgun": 0.18, "bazooka": 0.10, "flamethrower": 0.04, "pistol": 0.05, "grenade": 0.02, "pipe": 0.01},
        "w_bm": {"hmg": 0.38, "tommy": 0.24, "shotgun": 0.16, "bazooka": 0.10, "flamethrower": 0.04, "pistol": 0.05, "grenade": 0.02, "pipe": 0.01},
        "dist_shotgun": round(med("dist_shotgun", 260.0), 1),
        "dist_tommy": round(med("dist_tommy", 460.0), 1),
        "dist_hmg": round(med("dist_hmg", 560.0), 1),
        "dist_bazooka": round(med("dist_bazooka", 480.0), 1),
        "dm_aggression": round(med("dm_aggression", 0.60), 3),
        "dm_roam_bias": round(med("dm_roam_bias", 0.65), 3),
        "dm_item_greed": 0.82,
        "dm_third_party": 0.62,
        "bm_role_runner": 0.28,
        "bm_role_raider": 0.22,
        "bm_role_defender": 0.25,
        "bm_role_slayer": 0.25,
        "bm_deposit_threshold": round(med("bm_deposit_threshold", 45.0), 1),
        "bm_deposit_greedy": round(med("bm_deposit_greedy", 75.0), 1),
        "bm_carrier_caution": 0.68,
        "bm_safe_defense": 0.72,
        "chat_rate": 0.8,
        "taunts": generic_taunts,
        "rival_taunts": [],
        "map_zones": [],
    }
    write_jbp(os.path.join(PERSONA_DIR, "generic_profile.jbp"), generic_obj)

    # Write detailed Markdown review report for user inspection
    write_report(
        os.path.join(DOCS_DIR, "persona_report.md"),
        all_files, kept_files, skipped_files, valid_matches, newest_date,
        chosen_prefix, chosen_prefix_hex, prefix_collisions, all_raw_names, personas_exported, merge_reasons,
    )
    print(f"Exported {len(personas_exported)} named personas + generic_profile.jbp + docs/persona_report.md in {time.time() - t_start:.1f}s!")


def write_jbp(path: str, p: dict) -> None:
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(f"# Joybots Persona Profile: {p['name']}\n")
        f.write(f"name = {p['name']}\n")
        f.write(f"slug = {p['slug']}\n")
        f.write(f"model = {p['model']}\n")
        f.write(f"skin_dm = {p['skin_dm']}\n")
        f.write(f"skin_dragons = {p['skin_dragons']}\n")
        f.write(f"skin_nikki = {p['skin_nikki']}\n")
        f.write(f"skill = {p['skill']:.3f}\n")
        f.write(f"aggression = {p['aggression']:.3f}\n")
        f.write(f"retreat_hp = {p['retreat_hp']:.1f}\n")
        f.write(f"engage_dist = {p['engage_dist']:.1f}\n")
        f.write(f"burst_discipline = {p['burst_discipline']:.3f}\n")
        f.write(f"strafe_freq = {p['strafe_freq']:.3f}\n")
        f.write(f"jump_rate = {p['jump_rate']:.3f}\n")
        f.write(f"crouch_rate = {p['crouch_rate']:.3f}\n")
        f.write(f"move_pace = {p['move_pace']:.3f}\n")
        f.write(f"aim_turn_speed = {p['aim_turn_speed']:.1f}\n")
        f.write(f"flick_bias = {p['flick_bias']:.3f}\n")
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
        f.write(f"bm_role_runner = {p['bm_role_runner']:.3f}\n")
        f.write(f"bm_role_raider = {p['bm_role_raider']:.3f}\n")
        f.write(f"bm_role_defender = {p['bm_role_defender']:.3f}\n")
        f.write(f"bm_role_slayer = {p['bm_role_slayer']:.3f}\n")
        f.write(f"bm_deposit_threshold = {p['bm_deposit_threshold']:.1f}\n")
        f.write(f"bm_deposit_greedy = {p['bm_deposit_greedy']:.1f}\n")
        f.write(f"bm_carrier_caution = {p['bm_carrier_caution']:.3f}\n")
        f.write(f"bm_safe_defense = {p['bm_safe_defense']:.3f}\n")
        f.write(f"chat_rate = {p['chat_rate']:.3f}\n")
        for mname, zx, zy, zw in p.get("map_zones", []):
            f.write(f"map_zone = {mname} {zx:.0f} {zy:.0f} {zw:.3f}\n")
        for bucket, lines in p.get("taunts", {}).items():
            for line in lines:
                f.write(f"taunt_{bucket} = {line}\n")
        for rkind, tslug, line in p.get("rival_taunts", []):
            f.write(f"taunt_{rkind} = {tslug} | {line}\n")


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
) -> None:
    bm_n = sum(1 for _, _, m in valid_matches if m["mode"] == "bagman")
    dm_n = sum(1 for _, _, m in valid_matches if m["mode"] == "deathmatch")
    clan_cutoff = newest_date - datetime.timedelta(days=CLAN_RECENT_DAYS)
    recent_matches_n = sum(1 for _, fdate, _ in valid_matches if (newest_date - fdate).days <= CLAN_RECENT_DAYS)
    tagged_personas = [p for p in personas if p.get("clan_tag")]
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("# Joybots Demo Mining & Persona Review Report\n\n")
        f.write(f"- **Archive scanned:** `{DEMO_DIR}` ({len(all_files)} `.dm2` files total, {len(kept_files)} parsed, {len(skipped_files)} filtered out as test/non-DM-BM/small)\n")
        f.write(f"- **Valid matches extracted:** **{len(valid_matches)}** (**{bm_n}** Bagman, **{dm_n}** Deathmatch), recency-anchored at **{newest_date}** (180-day half-life)\n")
        f.write(f"- **Last-{CLAN_RECENT_DAYS}-day clan-tag window:** **{clan_cutoff}** .. **{newest_date}** ({recent_matches_n} matches) — **{len(tagged_personas)}** exported personas carry active clan tags (" + (", ".join(f"`{chosen_prefix}{p['name']}`" for p in tagged_personas) or "none") + f"); all base names capped `<= {MAX_BASE_NAME_LEN}` chars (`<= {MAX_BASE_NAME_LEN + 1}` with `{chosen_prefix}`)\n")
        f.write(f"- **Distinct raw player names seen:** {len(all_raw_names)}\n")
        f.write(f"- **Hambloch-safe unspoofable bot prefix:** `{chosen_prefix_hex}` (renders as gold `{chosen_prefix}` in KPX console/chat, crisp `{chosen_prefix}` on scoreboard, `{chr(ord(chosen_prefix) | 0x80)}` in logs) — verified **0 collisions** across all {len(all_raw_names)} raw player names\n")
        f.write(f"  - Candidate prefix audit: " + ", ".join(f"`{k}`: {len(v)} hits" for k, v in prefix_collisions.items()) + "\n")
        f.write(f"- **Exported named personas:** **{len(personas)}** (+ `generic_profile.jbp`)\n\n")

        f.write("## Top Named Personas (DM vs. Bagman Split)\n\n")
        f.write("| Bot Name | Merged Aliases | Matches (BM/DM) | Skill | K/D | Top Weapons (BM) | Top Weapons (DM) | BM Role (Run/Raid/Def/Slay) | Bank Thr | Chat/10m |\n")
        f.write("| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n")
        for p in personas:
            top_bm = ", ".join(f"{k}:{int(v*100)}%" for k, v in sorted(p["w_bm"].items(), key=lambda kv: -kv[1])[:3])
            top_dm = ", ".join(f"{k}:{int(v*100)}%" for k, v in sorted(p["w_dm"].items(), key=lambda kv: -kv[1])[:3])
            roles = f"{int(p['bm_role_runner']*100)}/{int(p['bm_role_raider']*100)}/{int(p['bm_role_defender']*100)}/{int(p['bm_role_slayer']*100)}"
            aliases_str = ", ".join(p["aliases"][:4]) + (f" (+{len(p['aliases'])-4})" if len(p["aliases"]) > 4 else "")
            bot_disp = f"{chosen_prefix}{p['name']}"
            f.write(f"| `{bot_disp}` | {aliases_str} | {p['matches_bm']}/{p['matches_dm']} | {p['skill']:.2f} | {p['kd']:.2f} | {top_bm} | {top_dm} | {roles} | \\${int(p['bm_deposit_threshold'])} | {p['chat_rate']:.1f} |\n")

        f.write("\n## Sample Contextual Taunts & Skins (Top 16 Personas)\n\n")
        for p in personas[:16]:
            f.write(f"### `{chosen_prefix}{p['name']}` (`{p['slug']}.jbp`)\n")
            f.write(f"- **Aliases:** {', '.join(p['aliases'])}\n")
            f.write(f"- **Skins:** DM=`{p['skin_dm']}` | Dragons=`{p['skin_dragons']}` | Nikki=`{p['skin_nikki']}`\n")
            f.write(f"- **Kinematics & Combat:** speed={p['move_pace']:.2f}x, strafe={p['strafe_freq']:.2f}, jump={p['jump_rate']:.2f}, crouch={p['crouch_rate']:.2f}, engage={p['engage_dist']:.0f}u, retreat_hp={p['retreat_hp']:.0f}, hmg_prio={p['hmg_priority']:.2f}\n")
            f.write(f"- **Bagman:** steals/10m={p['steals_per_10m']:.2f}, cash/10m=\\${p['dep_per_10m']:.0f}, bank_med=\\${p['bm_deposit_threshold']:.0f}, bank_p75=\\${p['bm_deposit_greedy']:.0f}, caution={p['bm_carrier_caution']:.2f}\n")
            sample_t = []
            for bname in ("kill", "death", "steal", "deposit", "teams", "join", "gg"):
                lines = p["taunts"].get(bname, [])
                if lines:
                    sample_t.append(f"{bname}: `{lines[0]}`")
            if p.get("rival_taunts"):
                rk, ts, rl = p["rival_taunts"][0]
                sample_t.append(f"{rk}({ts}): `{rl}`")
            if sample_t:
                f.write("- **Sample situational chat:** " + " | ".join(sample_t) + "\n")
            f.write("\n")

        f.write("## Alias Merge Audit Log\n\n")
        for a, b, reason in merge_reasons[:120]:
            f.write(f"- `{a}` + `{b}` — {reason}\n")


if __name__ == "__main__":
    main()
