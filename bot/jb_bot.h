/*
 * jb_bot.h -- Joybots: ReaperBot-inspired, demo-personalized Kingpin multiplayer bots.
 *
 * Designed for dual-ABI KPX MonkeyMod 2.0 (GetGameAPI v3 + GetGameAPIEx v4),
 * compatible with kpded2.exe (KPX & stock), kingpin_kpx.exe, and stock kingpin.exe.
 */

#ifndef JB_BOT_H
#define JB_BOT_H

#ifndef GAME_INCLUDE
#ifdef JB_MOD_CRASH
#include "g_local.h"
#else
#include "../g_local.h"
#endif
#endif

#include "jb_adapter.h"

void cprintf(edict_t *ent, int printlevel, char *fmt, ...);

/* =========================================================================
 * Constants & Limits
 * ========================================================================= */
#define JB_MAX_PERSONAS         64
#define JB_MAX_TAUNTS_PER_CAT   12
#define JB_MAX_RIVAL_TAUNTS     16
#define JB_MAX_DIRECTED_TAUNTS  12
#define JB_MAX_RIVAL_TARGETS    8
#define JB_MAX_TAUNT_LEN        96
#define JB_MAX_MAP_ZONES        96
#define JB_MAX_CR_MAP_ZONES     48
#define JB_MAX_CR_SITES         8
#define JB_MAX_SITE_ENTRIES     4
#define JB_MAX_CR_UNLOCKS       24
#define JB_CR_RADIO_RING        16

#define JB_NODE_INIT_CAP        512
#define JB_NODE_HARD_CAP        262144
#define JB_MAX_EDGES            12
#define JB_MAX_PATH             256
#define JB_MAX_ITEMS_KNOWN      256
#define JB_MAX_TABOO            16
#define JB_MAX_BAD_GOALS        8
#define JB_BOX_HIST_LEN         30
#define JB_MACRO_HIST_LEN       16
#define JB_RECENT_NODES_LEN     12
#define JB_GRID_DIM             64
#define JB_MAX_SAFES            8
#define JB_MAX_SAFE_DOORS       8
#define JB_MAX_SAFE_OPENERS     12
#define JB_MAX_PUSH_PADS        64
#define JB_MAX_ELEVATORS        16
#define JB_MAX_AMBIENT_EMITTERS 64
#define JB_MAX_SWITCH_GATES     32
#define JB_MAX_TRICKS           64
#define JB_MAX_TRICK_PERFORMERS 8
#define JB_RUNUP_RING_LEN       16
#define JB_MAX_TRICK_TRACK      8
#define JB_MAX_WATER_EXITS      48

#define JB_JBK_MAGIC            0x314B424Au /* "JBK1" */
#define JB_JBK_VERSION          7

/* Weapon slots matching demo miner order */
enum {
    JB_W_HMG = 0,
    JB_W_TOMMY,
    JB_W_SHOTGUN,
    JB_W_BAZOOKA,
    JB_W_FLAME,
    JB_W_PISTOL,
    JB_W_GRENADE,
    JB_W_PIPE,
    JB_W_COUNT
};

/* Crash Squad 0.6 weapon slots matching demo miner cr_w_* order */
enum {
    JB_CR_W_M4A1 = 0,
    JB_CR_W_DRAGUNOV,
    JB_CR_W_MP5,
    JB_CR_W_UZI,
    JB_CR_W_AWSM,
    JB_CR_W_MSG90,
    JB_CR_W_SHOTGUN,
    JB_CR_W_PISTOL,
    JB_CR_W_GRENADE,
    JB_CR_W_MOLOTOV,
    JB_CR_W_COUNT
};

/* Taunt context categories (strictly situational — no random banter!) */
enum {
    JB_T_KILL = 0,
    JB_T_MULTIKILL,
    JB_T_DEATH,
    JB_T_STEAL,
    JB_T_DEPOSIT,
    JB_T_RAIDED,
    JB_T_JOIN,
    JB_T_GG,
    JB_T_TEAMS,
    JB_T_CR_PLANT,
    JB_T_CR_DEFUSE,
    JB_T_CR_VIP,
    JB_T_CR_ROUNDWIN,
    JB_T_COUNT
};

/* Strict condition bitmask for context-tagged taunts ([tag] prefix in .jbp) */
#define JB_TC_ANY               0u
#define JB_TC_WEAP_GRENADE      (1u << 0)
#define JB_TC_WEAP_FLAME        (1u << 1)
#define JB_TC_WEAP_ROCKET       (1u << 2)
#define JB_TC_WEAP_SHOTGUN      (1u << 3)
#define JB_TC_AMBUSH_CAMP       (1u << 4)
#define JB_TC_DOMINATED         (1u << 5)
#define JB_TC_MELTED            (1u << 6)
#define JB_TC_NICE_SHOT         (1u << 7)
#define JB_TC_CLOSE_SURPRISE    (1u << 8)
#define JB_TC_MK3               (1u << 9)
#define JB_TC_MK4               (1u << 10)
#define JB_TC_HEIST_DEPOSIT     (1u << 11)
#define JB_TC_BAG_ROBBED        (1u << 12)
#define JB_TC_REVENGE_KILL      (1u << 13)

/* Debug / Test behavior toggle bitmask (jb_behav_mask) */
#define JB_BEHAV_MOVE           (1u << 0)
#define JB_BEHAV_FIRE           (1u << 1)
#define JB_BEHAV_TARGET_HUMANS  (1u << 2)
#define JB_BEHAV_AIM            (1u << 3)
#define JB_BEHAV_DODGE          (1u << 4)
#define JB_BEHAV_JUMPPADS       (1u << 5)
#define JB_BEHAV_DOORS          (1u << 6)
#define JB_BEHAV_LOOT           (1u << 7)
#define JB_BEHAV_BAGMAN         (1u << 8)
#define JB_BEHAV_ANCHOR         (1u << 9)
#define JB_BEHAV_HEARING        (1u << 10)
#define JB_BEHAV_CHAT           (1u << 11)
#define JB_BEHAV_CR_BOMB        (1u << 12)
#define JB_BEHAV_CR_VIP         (1u << 13)
#define JB_BEHAV_ALL            0x3FFFu

/* Test sandbox puppet pace modes */
enum {
    JB_PACE_NORMAL = 0,
    JB_PACE_RUN,
    JB_PACE_STRAFE,
    JB_PACE_WALK,
    JB_PACE_FOLLOW_ME
};

/* Bot autofill / vote modes */
enum {
    JB_MODE_OFF = 0,        /* nobots: remove all bots */
    JB_MODE_AUTOFILL = 1,   /* bots: fill to map recommended target */
    JB_MODE_LEVEL = 2       /* levelbots: 0 bots when even, 1 bot to level odd human teams */
};

/* Navigation node & edge types */
enum {
    JB_NODE_WALK = 0,
    JB_NODE_JUMP,
    JB_NODE_LADDER,
    JB_NODE_DROP,
    JB_NODE_WATER,
    JB_NODE_ITEM,
    JB_NODE_SAFE_D,
    JB_NODE_SAFE_N,
    JB_NODE_CASHSPAWN,
    JB_NODE_AIR
};

#define JB_NF_VERIFIED  (1u << 0)
#define JB_NF_NOD_HINT  (1u << 1)

enum {
    JB_EDGE_WALK = 0,
    JB_EDGE_STEP,
    JB_EDGE_JUMP,
    JB_EDGE_DROP,
    JB_EDGE_LADDER,
    JB_EDGE_TELEPORT,
    JB_EDGE_TRICK,
    JB_EDGE_CROUCH
};

#define JB_EF_PROTECTED (1u << 0)   /* Never pruned on failed bot attempts (human-recorded / .jbt demo-seeded) */

enum {
    JB_TRICK_NONE = 0,
    JB_TRICK_RAMP,
    JB_TRICK_CURVED_RAMP,
    JB_TRICK_DOUBLE,
    JB_TRICK_STRAFE
};

enum {
    JB_TPHASE_NONE = 0,
    JB_TPHASE_RUNUP,
    JB_TPHASE_LAUNCH,
    JB_TPHASE_AIR,
    JB_TPHASE_DOUBLE_TAP
};

/* Known fixture / item categories for honest discovery & utility AI */
enum {
    JB_ITEM_NONE = 0,
    JB_ITEM_HMG,
    JB_ITEM_HMG_COOLING,
    JB_ITEM_ARMOR_HEAVY,
    JB_ITEM_ARMOR_LIGHT,
    JB_ITEM_HEALTH,
    JB_ITEM_WEAPON,
    JB_ITEM_AMMO,
    JB_ITEM_CASH_SPAWN,
    JB_ITEM_CASH_LOOSE,
    JB_ITEM_SAFE_DRAGONS,
    JB_ITEM_SAFE_NIKKI
};

/* High-level tactical goals */
enum {
    JB_GOAL_EXPLORE = 0,
    JB_GOAL_ITEM,
    JB_GOAL_HUNT,
    JB_GOAL_RETREAT,
    JB_GOAL_BM_CASH_DROP,
    JB_GOAL_BM_DEPOSIT,
    JB_GOAL_BM_RAID_SAFE,
    JB_GOAL_BM_DEFEND_SAFE,
    JB_GOAL_BM_INTERCEPT,
    JB_GOAL_MAP_ZONE,
    JB_GOAL_BM_ESCORT,
    JB_GOAL_BM_ANCHOR,
    /* Phase 2 Crash Squad tactical goals */
    JB_GOAL_CR_PLANT,
    JB_GOAL_CR_ESCORT_BOMBER,
    JB_GOAL_CR_GUARD_BOMB,
    JB_GOAL_CR_DEFUSE,
    JB_GOAL_CR_COVER_DEFUSE,
    JB_GOAL_CR_RETRIEVE_BOMB,
    JB_GOAL_CR_VIP_ESCAPE,
    JB_GOAL_CR_ESCORT_VIP,
    JB_GOAL_CR_ASSASSINATE_VIP,
    JB_GOAL_CR_HOLD_SITE,
    JB_GOAL_FLANK
};

/* Gaze controller modes (calm cruise vs tactical alert vs combat tracking) */
enum {
    JB_GAZE_CRUISE = 0,
    JB_GAZE_ALERT,
    JB_GAZE_COMBAT
};

/* Opaque-water tactical escape phases */
enum {
    JB_WESC_NONE = 0,
    JB_WESC_ENTERING,
    JB_WESC_SUBMERGED,
    JB_WESC_EXITING
};

/* =========================================================================
 * Persona Data (loaded from joybots/personas/*.jbp)
 * ========================================================================= */
typedef struct {
    unsigned short  cond_mask;
    char            msg[JB_MAX_TAUNT_LEN];
} jb_taunt_entry_t;

typedef struct {
    char            target_slug[32];
    qboolean        is_kill;
    unsigned short  cond_mask;
    char            msg[JB_MAX_TAUNT_LEN];
} jb_rival_taunt_t;

typedef struct {
    char            target_slug[32];
    float           weight; /* >1.0 lift ratio for rival target tie-break */
} jb_rival_target_t;

typedef struct {
    char        mapname[32];
    float       x, y, z;
    qboolean    has_z;
    float       weight;
} jb_map_zone_t;

typedef struct {
    qboolean    loaded;
    qboolean    is_generic;
    qboolean    auto_spawn;     /* false => omitted from automatic backfill; still summonable by name */
    char        name[24];
    char        nickname[24];
    char        slug[32];
    char        model[24];
    char        skin_dm[64];
    char        skin_dragons[64];
    char        skin_nikki[64];

    float       skill;
    float       bm_skill;
    float       bm_impact;
    float       dm_skill;
    float       m_hmg;
    float       m_rocket;
    float       m_grenade;
    float       m_shotgun;
    float       m_tommy;

    float       aggression;
    float       retreat_hp;
    float       engage_dist;
    float       burst_discipline;
    float       strafe_freq;
    float       jump_rate;
    float       crouch_rate;
    float       crouch_tap_rate;
    float       move_pace;
    float       aim_turn_speed;
    float       flick_bias;
    float       high_ground_bias;
    float       rearm_discipline;
    float       item_camp_bias;
    float       item_route_bias;
    float       voice_taunt_rate;
    float       movement_tech;
    float       hmg_priority;

    float       w_dm[JB_W_COUNT];
    float       w_bm[JB_W_COUNT];
    float       dist_shotgun;
    float       dist_tommy;
    float       dist_hmg;
    float       dist_bazooka;

    float       dm_aggression;
    float       dm_roam_bias;
    float       dm_item_greed;
    float       dm_third_party;

    /* Continuous Bagman playstyle affinities (0..1) */
    qboolean    has_v2_affinities;
    float       bm_cash_drive;
    float       bm_raid_drive;
    float       bm_slay_drive;
    float       bm_anchor_bias;
    float       bm_raid_stealth;
    float       bm_carrier_focus;
    float       bm_thief_chase;
    float       chase_bias;
    float       revenge_drive;

    /* Legacy role fields retained strictly as fallback when reading old v1 .jbp files */
    float       bm_role_runner;
    float       bm_role_raider;
    float       bm_role_defender;
    float       bm_role_slayer;

    float       bm_deposit_threshold;
    float       bm_deposit_greedy;
    float       bm_carrier_caution;
    float       bm_safe_defense;

    float       chat_rate; /* lines per 10 min */
    jb_taunt_entry_t taunts[JB_T_COUNT][JB_MAX_TAUNTS_PER_CAT];
    int         taunt_counts[JB_T_COUNT];
    jb_taunt_entry_t directed_death[JB_MAX_DIRECTED_TAUNTS];
    int         num_directed_death;
    jb_taunt_entry_t directed_kill[JB_MAX_DIRECTED_TAUNTS];
    int         num_directed_kill;
    jb_rival_taunt_t rivals[JB_MAX_RIVAL_TAUNTS];
    int              num_rivals;
    jb_rival_target_t rival_targets[JB_MAX_RIVAL_TARGETS];
    int               num_rival_targets;

    jb_map_zone_t zones[JB_MAX_MAP_ZONES];
    int           num_zones;

    /* Phase 2: Strictly isolated Crash Squad 0.6 personality section */
    qboolean      has_crash_stats;
    int           cr_matches;
    float         cr_skill;
    float         cr_aggression;
    float         cr_patience;
    float         cr_w[JB_CR_W_COUNT];
    float         cr_plant_drive;
    float         cr_defuse_drive;
    float         cr_vip_caution;
    float         cr_vip_pace;
    float         cr_vip_aggression;
    jb_map_zone_t cr_zones[JB_MAX_CR_MAP_ZONES];
    int           cr_num_zones;
} jb_persona_t;

/* Crash Squad live round sitrep (scans ALL alive humans + bots) */
enum {
    JB_CR_RADIO_NONE = 0,
    JB_CR_RADIO_FOLLOW,
    JB_CR_RADIO_COVER,
    JB_CR_RADIO_HOLD,
    JB_CR_RADIO_ICENEMY,
    JB_CR_RADIO_LETSGO,
    JB_CR_RADIO_CLEAR,
    JB_CR_RADIO_YES,
    JB_CR_RADIO_NO,
    JB_CR_RADIO_BOMB_PLANTED
};

typedef struct {
    int         gametype;           /* DM_MAP / VIP_MAP / BOMB_MAP */
    int         alive_my;
    int         alive_enemy;
    int         total_my;
    int         total_enemy;
    edict_t     *bomb_carrier;      /* live Mafia bomber (human or bot) */
    qboolean    bomb_carrier_human;
    edict_t     *dropped_bomb;      /* un-armed dropped weapon_bomb */
    edict_t     *planted_bomb;      /* armed weapon_bomb ticking down */
    vec3_t      bomb_pos;
    float       bomb_fuse_rem;      /* seconds left before detonation */
    int         mates_defusing;
    edict_t     *defuser_ent;
    edict_t     *vip_ent;           /* live VIP (human or bot) */
    qboolean    vip_is_human;
    vec3_t      vip_pos;
    float       vip_dist_to_escape;
    int         mates_at_site[JB_MAX_CR_SITES];
    int         mates_escorting;
    int         radio_order;
    edict_t     *radio_sender;
    vec3_t      radio_pos;
    float       radio_expire;
} jb_crash_sitrep_t;

/* =========================================================================
 * Live Team & Match-State Sitrep (scans ALL alive teammates: humans + bots)
 * ========================================================================= */
typedef struct {
    int         team_size;
    int         enemy_team_size;
    int         mates_with_hmg;
    int         mates_at_cash;
    int         mates_raiding;
    int         mates_guarding_safe;
    int         mates_anchoring;
    int         mates_depositing;
    int         mates_escorting;
    int         mates_crusher_overwatch;

    edict_t     *friendly_carrier;
    qboolean    friendly_carrier_is_human;
    int         friendly_carrier_cash;
    vec3_t      friendly_carrier_pos;

    float       match_time_remaining;   /* < 0 if no timelimit */
    float       cash_ratio_my;          /* 0..1 of cashlimit (0 if no limit) */
    float       cash_ratio_enemy;
    int         score_diff;             /* team_cash[my] - team_cash[enemy] */
    qboolean    broke_cash_push;
    qboolean    desperate_raid_surge;
    qboolean    late_lead_protect;
} jb_team_sitrep_t;

/* =========================================================================
 * Persistent ReaperBot Map Knowledge Graph
 * ========================================================================= */
typedef struct {
    int             to;
    byte            move_type;
    byte            is_hint;
    byte            flags;          /* JB_EF_PROTECTED etc. */
    byte            pad;
    short           trick_idx;      /* -1 for non-trick, or index into jb_nav.tricks[] */
    unsigned short  successes;
    unsigned short  failures;
    float           dist;
    float           launch_yaw;     /* Takeoff yaw (deg) for JB_EDGE_JUMP / JB_EDGE_TRICK */
    float           launch_speed;   /* Horizontal launch speed (u/s) for JB_EDGE_JUMP / JB_EDGE_TRICK */
} jb_edge_t;

typedef struct {
    byte            subtype;                            /* JB_TRICK_* */
    byte            num_performers;
    byte            from_jbt;                           /* 1 = demo-seeded .jbt, 0 = live learned */
    byte            pad;
    vec3_t          runup_pos;                          /* Approach start (~160..240u back) */
    vec3_t          takeoff_pos;
    vec3_t          apex_pos;                           /* Mid-air bend (curved) or intermediate lip (double) */
    vec3_t          landing_pos;
    float           launch_yaw;
    float           launch_speed;
    float           launch_vz;
    unsigned int    performer_hashes[JB_MAX_TRICK_PERFORMERS];
} jb_trick_meta_t;

typedef struct {
    vec3_t      origin;
    byte        type;
    byte        flags;
    unsigned short visits;
    float       last_visit;
    int         num_edges;
    jb_edge_t   edges[JB_MAX_EDGES];
} jb_node_t;

typedef struct {
    vec3_t      origin;
    byte        kind;
    byte        team;           /* 1=Dragons, 2=Nikki, 0=neutral */
    byte        weapon_slot;    /* JB_W_* if weapon/ammo */
    byte        armor_slot;     /* 0=head, 1=jacket, 2=legs */
    byte        discovered;     /* 1 once any bot/player saw or touched it */
    byte        available;      /* last known availability */
    int         nearest_node;
    float       respawn_interval;
    float       last_seen_time;
    float       next_expected_spawn;
    edict_t     *ent;           /* live world entity pointer (re-linked on map load) */
    char        classname[32];
} jb_known_item_t;

typedef struct {
    edict_t     *ent;
    vec3_t      origin;
    float       radius;
    float       loudness;
} jb_ambient_emitter_t;

typedef struct {
    edict_t     *blocker;
    vec3_t      blocker_center;
    edict_t     *opener;
    vec3_t      opener_center;
    qboolean    is_button;
    qboolean    shootable;
    int         opener_node;
} jb_switch_gate_t;

typedef struct {
    qboolean    is_ladder;      /* true = vertical canal ladder; false = low water-jump bank/crate or push pad */
    qboolean    is_push_pad;    /* true = underwater trigger_push geyser launching cleanly onto dry land */
    qboolean    is_opaque;      /* true = water at entry has opaque surface (!(SURF_TRANS33|SURF_TRANS66)) */
    vec3_t      approach_pos;   /* open-water centerline alignment spot 36u out from ladder/lip */
    vec3_t      entry_pos;      /* exact centered rung contact or bank lip water-jump origin */
    vec3_t      top_pos;        /* ladder top lip (or dry_pos for bank exits) */
    vec3_t      dry_pos;        /* verified dry standing origin past the lip/top */
    vec3_t      inward_dir;     /* unit XY vector pointing FROM water INTO ladder/bank */
    float       water_z;        /* exact water surface Z at this exit */
    float       half_width;     /* ladder alcove half-width in units */
    int         entry_node;     /* graph node at ladder bottom / water entry (-1 if none) */
    int         dry_node;       /* graph node on dry bank (-1 if none) */
} jb_water_exit_t;

/* Phase 2: Crash Squad objective site with probed walkable perimeter entry portals
 * (prevents bots pushing against solid exterior walls of trucks/helicopters/booths) */
typedef struct {
    edict_t     *ent;
    vec3_t      center;
    vec3_t      absmin;
    vec3_t      absmax;
    int         node;
    qboolean    enclosed;
    int         num_entries;
    vec3_t      entry_pos[JB_MAX_SITE_ENTRIES];     /* exterior walkable approach point facing open doorway */
    vec3_t      entry_inner[JB_MAX_SITE_ENTRIES];   /* aligned interior target inside trigger */
    vec3_t      entry_in_dir[JB_MAX_SITE_ENTRIES];  /* unit 2D vector pointing from entry_pos into trigger */
    int         entry_node[JB_MAX_SITE_ENTRIES];    /* nearest nav node to entry_pos */
    qboolean    entry_needs_jump[JB_MAX_SITE_ENTRIES];
    qboolean    entry_has_door[JB_MAX_SITE_ENTRIES];
} jb_cr_site_t;

typedef struct {
    qboolean        loaded;
    qboolean        dirty;
    qboolean        loaded_nod; /* true if map has a .nod hint graph; false on day-0 nav-less maps */
    char            mapname[64];
    unsigned int    map_hash;
    float           last_save_time;

    int             num_nodes;
    int             cap_nodes;
    jb_node_t       *nodes;

    int             num_items;
    jb_known_item_t items[JB_MAX_ITEMS_KNOWN];

    /* Map bounds computed from spawns/items for auto player count & spatial hash */
    vec3_t          bounds_min;
    vec3_t          bounds_max;
    int             spawn_count;
    float           avg_spawn_spread;
    int             recommended_dm;
    int             recommended_per_team;

    /* Bagman safe positions (discovered or linked) */
    qboolean        has_safe[3];
    vec3_t          safe_pos[3];
    edict_t         *safe_ent[3];

    /* Full multi-safe vault, door, opener & trigger_push registry (rebuilt on map load) */
    int             num_safes;
    struct {
        edict_t     *ent;
        vec3_t      origin;
        int         team;           /* 1=Dragons, 2=Nikki */
        int         num_doors;
        struct {
            edict_t     *ent;
            vec3_t      center;
            int         team;
            qboolean    blocks_in_bottom; /* true = closed by default in STATE_BOTTOM */
            qboolean    is_crusher;       /* true = DOOR_CRUSHER (e.g. team_embm_b10) */
            float       wait;
        } doors[JB_MAX_SAFE_DOORS];
        int         num_openers;
        struct {
            edict_t     *ent;
            vec3_t      center;
            qboolean    is_button;      /* true = func_button, false = trigger_multiple */
            qboolean    shootable;      /* true = func_button with health > 0 */
            qboolean    is_inside;      /* true = inside-vault exit opener */
            float       wait;
            int         nearest_node;
        } openers[JB_MAX_SAFE_OPENERS];
    } safes[JB_MAX_SAFES];

    int             num_push_pads;
    struct {
        edict_t     *ent;
        vec3_t      center;
        vec3_t      mins;
        vec3_t      maxs;
        vec3_t      movedir;
        float       speed;
        qboolean    is_hazard;      /* true = feeds lethal trigger_hurt */
        qboolean    is_relay;       /* true = floating mid-air booster relay (>44u above floor) */
        qboolean    has_landing;    /* true = parabolic ballistic sim found valid landing */
        vec3_t      landing_pos;    /* simulated standing landing origin (incl. multi-stage relays!) */
        int         pad_node;       /* nav graph entry node inside pad (-1 if unlinked) */
        int         land_node;      /* nav graph landing node (-1 if unlinked) */
    } push_pads[JB_MAX_PUSH_PADS];

    int             num_elevators;
    struct {
        edict_t     *ent;
        vec3_t      bot_pos;        /* standing player origin on deck at bottom (+24z) */
        vec3_t      top_pos;        /* standing player origin on deck at top (+24z) */
        vec3_t      wait_pos;       /* floor spot outside bottom shaft edge */
        int         bot_node;
        int         top_node;
    } elevators[JB_MAX_ELEVATORS];

    /* Continuous looping ambient sound emitters (for volume-masked acoustic hearing) */
    int                  num_ambient_emitters;
    jb_ambient_emitter_t ambient_emitters[JB_MAX_AMBIENT_EMITTERS];

    /* Generalized non-safe switch-gated blockers (e.g., dukeburger kitchen force-field button) */
    int              num_switch_gates;
    jb_switch_gate_t switch_gates[JB_MAX_SWITCH_GATES];

    /* Demo-seeded (.jbt) & live-learned human trick-jump shortcuts (persisted in .jbk v7) */
    int              num_tricks;
    jb_trick_meta_t  tricks[JB_MAX_TRICKS];

    /* Phase 2: Crash Squad objective landmarks (rebuilt fresh on every map load) */
    int             num_cr_bomb_sites;
    jb_cr_site_t    cr_bomb_sites[JB_MAX_CR_SITES];

    int             num_cr_vip_zones;
    jb_cr_site_t    cr_vip_zones[JB_MAX_CR_SITES];

    int             num_cr_unlocks;
    struct {
        edict_t     *trig_ent;
        edict_t     *door_ent;
        vec3_t      trig_center;
        vec3_t      door_center;
    } cr_unlocks[JB_MAX_CR_UNLOCKS];

    /* Team-wide safe-raid alert state */
    float           safe_raid_time[3];
    vec3_t          safe_raid_pos[3];
    edict_t         *safe_raider[3];

    /* Runtime BSP-verified water exits & opaque-water map classification (rebuilt every map load) */
    qboolean        has_opaque_water;
    int             num_water_exits;
    jb_water_exit_t water_exits[JB_MAX_WATER_EXITS];
    byte            *node_in_water; /* parallel to nodes[] (1 = JB_NODE_WATER or pointcontents & MASK_WATER) */

    /* Spatial grid hash for fast O(1) node queries (dynamically linked via grid_next) */
    int             grid_head[JB_GRID_DIM * JB_GRID_DIM];
    int             *grid_next;
} jb_map_knowledge_t;

/* =========================================================================
 * Per-Actor Trail & Context Trackers (tracks BOTH humans and bots; ABI-safe)
 * ========================================================================= */
#define JB_MAX_AIR_SAMPLES      64

typedef struct {
    int         last_node;
    vec3_t      last_pos;
    vec3_t      last_ground_pos;
    vec3_t      last_ground_vel;
    float       last_sample_time;
    qboolean    was_on_ground;
    qboolean    was_on_ladder;
    qboolean    jumped_since_node;

    /* Ledge-takeoff & airborne arc tracking (sampled every tick while airborne) */
    qboolean    in_air_arc;
    qboolean    air_was_jump;
    vec3_t      takeoff_pos;
    vec3_t      takeoff_runup;
    float       takeoff_yaw;
    float       takeoff_speed;
    float       takeoff_vz;
    float       max_air_vz;
    float       takeoff_time;
    vec3_t      air_samples[JB_MAX_AIR_SAMPLES];
    int         num_air_samples;

    /* Grounded run-up anchor ring (~160..240u back) + two-tap double-jump chain memory (<= 0.65s) */
    vec3_t      runup_ring[JB_RUNUP_RING_LEN];
    float       runup_ring_time[JB_RUNUP_RING_LEN];
    int         runup_ring_head;
    int         runup_ring_count;
    float       last_runup_sample_time;
    qboolean    has_prev_hop;
    float       prev_hop_start_t;
    float       prev_hop_land_t;
    vec3_t      prev_hop_runup;
    vec3_t      prev_hop_takeoff;
    vec3_t      prev_hop_land;
    float       prev_hop_yaw;
    float       prev_hop_speed;
    float       prev_hop_vz;
    int         prev_hop_takeoff_node;
} jb_trail_t;

typedef struct {
    vec3_t      last_pos;
    float       last_update_time;
    float       slow_duration;                  /* seconds with speed < 75 u/s (for [ambush_camp]) */
    float       dmg_dealt[MAX_CLIENTS];         /* damage dealt to victim slot in recent window */
    float       dmg_dealt_time[MAX_CLIENTS];
    float       first_hurt_by_time[MAX_CLIENTS];/* start of current exchange (for fast TTK [melted]) */
    int         kill_streak;                    /* kills in current life (for [dominated]) */
    float       last_killed_by_time[MAX_CLIENTS];
    byte        recent_killed_by[MAX_CLIENTS];  /* deaths to attacker within 45s */
    int         last_bagcash;                   /* bagcash right before death (for [bag_robbed]) */
    qboolean    greeted_humans;
} jb_player_track_t;

/* =========================================================================
 * Per-Bot Runtime AI State (sidecar indexed by client slot 0..MAX_CLIENTS-1)
 * ========================================================================= */
typedef struct {
    int         node;
    float       expire_time;
} jb_taboo_t;

typedef struct {
    int         item_idx;
    edict_t     *ent;
    vec3_t      pos;
    float       expire_time;
} jb_bad_goal_t;

typedef struct {
    qboolean        active;
    qboolean        is_generic;
    qboolean        pinned;         /* explicitly added by host/map cfg (evict last on backfill) */
    char            bot_netname[24]; /* exact formatted bot name preserving high-bit prefix byte */
    int             persona_idx;    /* index into jb_personas, or -1 for generic */
    jb_persona_t    profile;        /* active copy (allows per-bot skill/variance tweaks) */
    float           skill_mult;     /* per-bot multiplier combined with jb_skill */
    int             desired_team;   /* 0=DM, 1=Dragons, 2=Nikki */
    float           decision_seed;  /* subtle per-bot utility jitter */

    /* Timing (strictly dt-based, safe at 10Hz..60Hz) */
    float           last_think_time;
    float           next_goal_time;
    float           next_sight_time;
    float           next_path_time;
    float           spawn_time;

    /* Goal & hysteresis */
    int             goal_type;
    float           goal_score;
    float           goal_start_time;
    float           goal_lock_until;
    int             goal_item_idx;
    edict_t         *goal_ent;
    vec3_t          goal_pos;

    /* Bounded safe-camper-safe lane anchoring (JB_GOAL_BM_ANCHOR) */
    float           anchor_hold_until;
    float           anchor_peek_next;
    float           anchor_peek_dir;

    /* Path following */
    int             path[JB_MAX_PATH];
    int             path_len;
    int             path_idx;
    int             last_path_idx;
    float           path_progress_time;
    int             cur_node;
    int             prev_node;

    /* Active JB_EDGE_JUMP / JB_EDGE_TRICK & Q2 air-control execution */
    qboolean        air_jumping;
    int             jump_from_node;
    int             jump_to_node;
    int             jump_land_node;
    float           jump_launch_yaw;
    float           jump_launch_speed;
    float           jump_start_time;

    /* Phase 1C Trick-Jump state machine & per-bot whiff/taboo tracker (1-2 attempt cap + 15s taboo) */
    int             trick_phase;        /* JB_TPHASE_* */
    int             trick_idx;          /* active jb_nav.tricks[] index, or -1 */
    int             trick_from_node;
    int             trick_to_node;
    int             trick_land_node;
    float           trick_phase_start;
    qboolean        trick_jump_released;
    qboolean        trick_double_fired;
    struct {
        int         trick_idx;
        int         attempts;
        float       taboo_until;
    } trick_track[JB_MAX_TRICK_TRACK];

    /* Continuous smooth steering, decoupled human gaze & curiosity exploration */
    vec3_t          explore_dir;
    float           explore_lock_until;
    vec3_t          ideal_angles;
    vec3_t          cur_angles;
    float           yaw_vel;            /* angular velocity (deg/s) for critically damped gaze */
    float           pitch_vel;          /* pitch angular velocity (deg/s) */
    int             gaze_mode;          /* JB_GAZE_CRUISE / ALERT / COMBAT */
    float           gaze_hold_until;    /* tactical hold timer (anchor angles / glances) */
    float           gaze_hold_yaw;      /* held yaw for smooth glance/hold */
    float           smooth_wish_yaw;    /* low-pass filtered movement yaw (independent of gaze!) */
    float           last_feeler_side;   /* -1 or +1 obstacle pass-side commitment */
    float           feeler_side_until;  /* commitment timer to prevent pillar oscillation */
    float           strafe_dir;     /* -1 or +1 */
    float           next_strafe_flip;
    float           last_strafe_flip_time;  /* prevents rapid wall-bounce ADAD vibration in combat */
    float           yield_side;             /* -1 or +1 committed teammate-pass side */
    float           yield_side_until;       /* teammate-yield commitment timer */
    float           center_push_side;       /* -1 or +1 corridor-centering hysteresis */
    float           center_push_until;
    /* Universal human biomechanical movement limiter state (enforced right before ClientThink!) */
    short           human_prev_fwd;
    short           human_prev_side;
    short           human_prev_up;
    int             human_side_sign;        /* -1, 0, +1 active lateral key */
    float           human_side_commit_time; /* timestamp of last lateral direction commit */
    int             human_fwd_sign;         /* -1, 0, +1 active forward/back key */
    float           human_fwd_commit_time;  /* timestamp of last forward/back direction commit */
    int             human_crouch_state;     /* 0 standing, 1 crouched */
    float           human_crouch_time;      /* timestamp of last crouch toggle */
    float           human_jump_time;        /* timestamp of last ground jump tap */
    int             human_swim_sign;        /* -1, 0, +1 vertical swim direction */
    float           human_swim_time;        /* timestamp of last vertical swim flip */
    qboolean        human_urgent_evade;     /* set for 1 tick on overhead crusher / live grenade dodge */
    float           jump_cooldown;
    float           crouch_until;
    float           crouch_tap_until;
    float           next_crouch_tap_time;
    float           ladder_time;
    vec3_t          last_ladder_dir;    /* committed climb facing carried through airborne top dismount */
    float           last_ladder_top_z;  /* top rung Z of active/recent ladder */
    qboolean        ladder_was_climbing;/* true when ascending (prevents parapet descent flip & guides dismount) */
    qboolean        ladder_fwd_clear;   /* true when stepping straight forward over top lip is open */
    float           waterjump_time;

    /* Water-exit commitment & demo-verified opaque-water sneaky escape state */
    int             water_exit_idx;         /* active jb_nav.water_exits[] index (-1 if none) */
    float           water_exit_lock_until;
    float           water_exit_start_time;
    float           water_exit_start_z;
    float           water_exit_taboo_until[JB_MAX_WATER_EXITS];
    qboolean        water_escape_active;
    int             water_escape_phase;     /* JB_WESC_* */
    float           water_escape_start;
    float           water_escape_until;     /* hard cap <= 3.8s underwater matching human demos */
    float           water_escape_cooldown;  /* cooldown after completing/aborting escape */
    float           water_escape_water_z;
    vec3_t          water_escape_entry;
    vec3_t          water_escape_exit;
    int             water_escape_exit_idx;

    /* Anti-stuck, anti-spin, rolling box-trap detector & unreachable-goal blacklist */
    vec3_t          stuck_ref_pos;
    float           stuck_ref_time;
    float           stuck_accum;
    int             stuck_stage;
    vec3_t          escape_dir;
    float           escape_until;
    float           yaw_reversal_accum;
    float           last_yaw_sign;
    jb_taboo_t      taboo[JB_MAX_TABOO];
    jb_bad_goal_t   bad_goals[JB_MAX_BAD_GOALS];
    float           box_hist_x[JB_BOX_HIST_LEN];
    float           box_hist_y[JB_BOX_HIST_LEN];
    float           box_hist_step[JB_BOX_HIST_LEN];
    int             box_hist_head;
    int             box_hist_count;
    float           box_hist_time;
    vec3_t          box_last_pos;
    float           macro_hist_x[JB_MACRO_HIST_LEN];
    float           macro_hist_y[JB_MACRO_HIST_LEN];
    float           macro_hist_step[JB_MACRO_HIST_LEN];
    int             macro_hist_head;
    int             macro_hist_count;
    float           macro_hist_time;
    vec3_t          macro_last_pos;
    float           goal_best_dist;
    float           goal_progress_time;
    vec3_t          goal_track_pos;
    int             macro_loop_breaks;
    int             recent_nodes[JB_RECENT_NODES_LEN];
    float           recent_node_times[JB_RECENT_NODES_LEN];
    int             recent_node_head;
    int             recent_node_count;
    float           cash_spot_cooldown_until;
    vec3_t          cash_spot_cooldown_pos;

    /* Interactive doors, safe switches, generalized switch-gates, breakables, jump pads & crusher denial */
    edict_t         *activate_target;
    vec3_t          activate_pos;
    float           activate_until;
    float           next_activate_time;
    edict_t         *opening_door_target;
    vec3_t          opening_door_pos;
    float           opening_door_until;
    int             switch_safe_idx;
    int             switch_opener_idx;
    float           switch_hold_until;
    int             gate_idx;
    float           gate_hold_until;
    edict_t         *breakable_target;
    vec3_t          breakable_pos;
    float           breakable_until;
    edict_t         *denial_target;
    vec3_t          denial_pos;
    float           denial_until;
    float           next_denial_time;
    float           push_pad_time;
    vec3_t          push_pad_vel;
    float           elev_wait_start;

    /* Combat, realistic mouse tracking, volume-masked hearing & tactical anticipation */
    edict_t         *enemy;
    vec3_t          enemy_last_pos;
    vec3_t          enemy_last_vel;
    vec3_t          enemy_prev_strafe_vel;
    float           strafe_lag_until;
    float           target_switch_until;
    float           flick_overshoot_yaw;
    float           enemy_seen_time;
    float           enemy_first_seen;   /* for realistic reaction delay */
    float           enemy_acq_delay;    /* per-acquisition human perception + off-axis aim delay */
    float           enemy_lost_time;
    edict_t         *last_seen_enemy;   /* recent combat memory for vertical/peripheral re-acquisition */
    float           last_seen_enemy_time;
    edict_t         *seen_raider_ent;   /* Bagman enemy carrying bagcash directly spotted by this bot */
    float           seen_raider_time;   /* timestamp when seen_raider_ent was last visibly seen */
    vec3_t          seen_raider_pos;    /* last visually observed origin of seen_raider_ent */
    float           bm_urgent_eval_cd;  /* anti-thrash cooldown after urgent Bagman raider/bag interrupt */
    vec3_t          threat_pos;         /* recent gunfire / safe-raid / acoustic cue */
    float           threat_time;
    float           last_hurt_time;
    vec3_t          last_hurt_dir;
    edict_t         *last_attacker;
    float           burst_dmg_accum;
    float           burst_dmg_window_end;
    vec3_t          cover_duck_pos;
    float           cover_duck_until;
    float           burst_on_until;
    float           burst_off_until;
    float           aim_err_yaw;
    float           aim_err_pitch;
    float           next_aim_err_time;
    float           next_weap_switch;
    float           last_throw_time;    /* timestamp of own last grenade/molotov throw for self-evasion */
    float           ff_blocked_time;    /* recent friendly-fire hold so movement sidesteps clear */
    int             recent_kills;
    float           last_kill_time;
    float           kill_linger_until;
    vec3_t          kill_linger_pos;

    /* Volume-masked acoustic state */
    float           local_noise_level;
    float           last_ambient_sample_time;
    float           cached_ambient_noise;

    /* Anti-feed death memory & revenge tracking */
    vec3_t          last_death_pos;
    float           last_death_time;
    edict_t         *last_killer_ent;
    float           revenge_until;

    /* Personal item knowledge (honest fog-of-war + team sharing) */
    byte            item_seen[JB_MAX_ITEMS_KNOWN];

    /* Contextual chat, voice taunts & directed history */
    float           next_chat_time;
    float           next_teams_chat_time;
    float           next_voice_taunt_time;
    float           pending_chat_time;
    float           pending_chat_queued_at;
    qboolean        pending_chat_is_gg;
    char            pending_chat_msg[JB_MAX_TAUNT_LEN];
    int             last_taunt_idx[JB_T_COUNT];
    byte            killed_by_count[MAX_CLIENTS];

    /* Test / Debug sandbox puppet overrides (admin/listen/cheats only) */
    int             test_pace_mode;
    float           test_pace_until;
    edict_t         *test_follow_ent;
    float           test_force_crouch_until;
    float           test_force_fire_until;

    /* Live telemetry for verification & debug overlay */
    int             total_stuck_recoveries;
    int             total_spin_breaks;
    int             total_pickups;
    float           total_dist_moved;
    vec3_t          last_frame_pos;
    float           anchor_time_total;

    /* Gaze smoothness, wall-stuck & decision telemetry (Gates 3 & 4) */
    float           active_time;            /* total alive playing seconds */
    float           stuck_seconds;          /* cumulative real 2D stall seconds while trying to move */
    float           cruise_time;            /* total alive non-combat cruising seconds */
    float           cruise_yaw_deg_total;   /* cumulative |delta yaw| (deg) while cruising */
    int             cruise_yaw_samples;     /* count of cruising angle update ticks */
    float           cruise_yaw_rate_max;    /* peak instantaneous cruising yaw rate (deg/s) */
    int             cruise_yaw_reversals;   /* count of cruising yaw sign flips (> 15 deg/s) */
    float           cruise_last_yaw_sign;   /* previous non-trivial cruising yaw rate sign (-1/0/+1) */
    float           cruise_last_yaw_time;   /* timestamp of last non-trivial cruising yaw turn */
    float           cruise_pitch_abs_total; /* cumulative |pitch| (deg) while cruising */
    int             goal_switches;          /* count of distinct macro goal changes */

    /* Interactive world mechanics & trick-jump telemetry */
    int             doors_activated;
    int             switches_activated;
    int             jump_pads_used;
    int             door_denials;
    int             tricks_attempted;
    int             tricks_landed;
    int             trick_whiffs;

    /* Phase 2 Crash Squad per-bot tactical state */
    int             cr_target_site;
    qboolean        cr_planting;
    qboolean        cr_defusing;
    qboolean        cr_is_wanderer;
    int             cr_low_cover_state; /* 0=none, 1=crouch-fire clears low cover, 2=peek-over low cover */
    float           cr_cautious_until;
    float           cr_cover_peek_until;
    float           cr_cover_duck_hold_until;
    float           cr_site_sweep_until;
    float           cr_next_radio_time;
    float           cr_scope_until;
    float           cr_grenade_cooldown;
    float           cr_unlock_until;
    vec3_t          cr_unlock_pos;
    int             cr_plants_done;
    int             cr_defuses_done;
    int             cr_vip_escapes;
    int             cr_radio_sent;
    int             cr_radio_obeyed;
    float           cr_vip_progress_dist;
    float           cr_vip_progress_time;
    float           cr_hold_callout_until;  /* sustained hold commitment after calling "Hold this ground" */
    vec3_t          cr_hold_callout_pos;

    /* Partnered flanking & roaming duo state (Crash + Teamplay) */
    int             flank_partner;      /* client slot (0..MAX_CLIENTS-1) of paired flank buddy, or -1 */
    vec3_t          flank_wp;           /* alternate-route flank waypoint off main team axis */
    vec3_t          flank_target;       /* final pinch/objective destination after flank_wp */
    qboolean        flank_reached_wp;   /* true once duo reached flank_wp and pivots into flank_target */
    float           flank_until;        /* flank commitment expiry timestamp */
} jb_bot_t;

/* =========================================================================
 * Per-Map Config & Population Backfill State
 * ========================================================================= */
#define JB_MAX_MAP_PINNED 16

typedef struct {
    qboolean    has_file_cfg;
    int         target_players;     /* DM target total active players (0 = auto) */
    int         target_per_team;    /* Teamplay target per team (0 = auto) */
    int         target_dragons;     /* Optional explicit Dragons target */
    int         target_nikki;       /* Optional explicit Nikki target */
    float       skill_override;     /* < 0 means use global jb_skill */
    char        pinned_names[JB_MAX_MAP_PINNED][32];
    int         pinned_teams[JB_MAX_MAP_PINNED];
    int         num_pinned;
} jb_map_cfg_t;

/* =========================================================================
 * Global State & Cvars
 * ========================================================================= */
extern cvar_t *jb_enable;
extern cvar_t *jb_bot_mode_cv;
extern cvar_t *jb_skill;
extern cvar_t *jb_autofill;
extern cvar_t *jb_min_players;
extern cvar_t *jb_max_players;
extern cvar_t *jb_name_prefix;
extern cvar_t *jb_chat;
extern cvar_t *jb_debug;
extern cvar_t *jb_save_knowledge;
extern cvar_t *jb_use_nod_hints;
extern cvar_t *jb_pregame_time;
extern cvar_t *jb_allow_doppelganger;
extern cvar_t *jb_debug_menu;
extern cvar_t *jb_behav_mask;
extern cvar_t *jb_explore_pacifist;
extern cvar_t *sv_reload_cancel;

static __inline qboolean JB_IsExplorePacifist(void)
{
    return (jb_explore_pacifist && jb_explore_pacifist->value != 0.0f) ? true : false;
}

extern jb_persona_t         jb_personas[JB_MAX_PERSONAS];
extern int                  jb_num_personas;
extern jb_persona_t         jb_generic_persona;
extern jb_map_knowledge_t   jb_nav;
extern jb_bot_t             jb_bots[MAX_CLIENTS];
extern jb_trail_t           jb_trails[MAX_CLIENTS];
extern jb_player_track_t    jb_player_track[MAX_CLIENTS];
extern jb_map_cfg_t         jb_map_cfg;

/* =========================================================================
 * Public Entrypoints Called From MonkeyMod Hooks
 * ========================================================================= */

/* Mod weapon clip & +activate helpers */
extern int  QweryClipIndex(gitem_t *item);
extern void Cmd_Activate_f(edict_t *ent);

/* jb_crash.c (Phase 2 Crash Squad 0.6 tactical AI; safe stubs on MonkeyMod) */
#define JB_CR_MAX_TEAM_SPAWNS   32
#define JB_CR_ENEMY_SPRINT_SPD  320.0f  /* Conservative max sprint + strafe/jump speed (u/s) */
#define JB_CR_FOOTSTEP_EARSHOT  520.0f  /* Kingpin running footstep hearing radius (u) */

void        JB_CrashLevelInit(void);
void        JB_CrashOnRoundStart(void);
void        JB_CrashOnRoundEnd(int roundover_type);
void        JB_CrashOnBombPlanted(edict_t *planter, edict_t *bomb_ent);
void        JB_CrashOnBombDefused(edict_t *defuser);
void        JB_CrashOnRadio(edict_t *sender, const char *channel);
qboolean    JB_CrashRadioShouldSuppress(edict_t *bot_ent, const char *channel);
qboolean    JB_CrashIsMapUnfamiliar(void);
float       JB_CrashGetRoundElapsed(void);
float       JB_CrashMinEnemySpawnDist(const vec3_t pos, int my_team);
float       JB_CrashFeasibleEnemyDist(const vec3_t pos, int my_team);
qboolean    JB_CrashCanSprintOutOfSpawn(const edict_t *bot_ent, const jb_bot_t *b);
qboolean    JB_CrashHasNearbyEnemyThreat(const edict_t *bot_ent, const jb_bot_t *b, const vec3_t point, float radius, float *closest_dist_out, qboolean *visible_out);
int         JB_CrashCountCoveringTeammates(const edict_t *bot_ent, const vec3_t point, float radius);
qboolean    JB_CrashShouldDeferPlant(edict_t *bot_ent, jb_bot_t *b, const jb_crash_sitrep_t *sr, const vec3_t site_pos);
qboolean    JB_CrashShouldDeferDefuse(edict_t *bot_ent, jb_bot_t *b, const jb_crash_sitrep_t *sr, const vec3_t bomb_pos);
int         JB_CrashClassifyLowCover(edict_t *bot_ent, const edict_t *enemy);
qboolean    JB_CrashFindNearbyCover(edict_t *bot_ent, const edict_t *enemy, vec3_t out_pos);
void        JB_CrashBuildSitrep(edict_t *bot_ent, jb_bot_t *b, jb_crash_sitrep_t *out);
qboolean    JB_CrashSelectGoal(edict_t *bot_ent, jb_bot_t *b, const jb_crash_sitrep_t *sr);
qboolean    JB_CrashApplyObjectiveControls(edict_t *bot_ent, jb_bot_t *b, const jb_crash_sitrep_t *sr, float dt, usercmd_t *ucmd);
qboolean    JB_CrashSelectWeapon(edict_t *bot_ent, jb_bot_t *b, float enemy_dist);
float       JB_CrashGetTargetBonus(const edict_t *bot_ent, const jb_bot_t *b, const edict_t *cand);
qboolean    JB_CrashCheckLockedDoor(edict_t *bot_ent, jb_bot_t *b, edict_t *door_ent);
qboolean    JB_CrashCanCallHold(const edict_t *bot_ent, const jb_bot_t *b, const jb_crash_sitrep_t *sr);
qboolean    JB_CrashResolveSiteTarget(const edict_t *bot_ent, const jb_cr_site_t *site, vec3_t out_pos, int *out_node, qboolean *out_needs_jump);
void        JB_CrashUpdateRadioEmit(edict_t *bot_ent, jb_bot_t *b, const jb_crash_sitrep_t *sr);
void        JB_CrashNoteVipHurt(edict_t *vip, edict_t *attacker);
void        JB_CrashNoteVipSeen(const edict_t *spotter, const edict_t *vip);
qboolean    JB_CrashGetVipIntel(vec3_t out_pos, float *age_out);
void        JB_CrashGetStats(int *plants, int *defuses, int *vip_escapes, int *radio_sent, int *radio_obeyed);
void        JB_ClearFlankState(jb_bot_t *b);
qboolean    JB_TryAssignFlankDuo(edict_t *bot_ent, jb_bot_t *b, const vec3_t primary_target, float duration);
qboolean    JB_StepFlankGoal(edict_t *bot_ent, jb_bot_t *b);

/* jb_main.c */
void        JB_InitGame(void);
void        JB_ShutdownGame(void);
void        JB_LevelInit(const char *mapname);
void        JB_LevelExit(void);
void        JB_RunFrame(void);
qboolean    JB_ServerCommand(void);
qboolean    JB_ClientCommand(edict_t *ent, const char *cmd);
qboolean    JB_BehavEnabled(unsigned int flag);
unsigned int JB_GetBehavMask(void);
void        JB_OnHumanConnect(edict_t *ent);
void        JB_OnHumanDisconnect(edict_t *ent);
void        JB_OnHumanChat(edict_t *speaker, const char *msg);
void        JB_OnPlayerDamage(edict_t *targ, edict_t *attacker, vec3_t dir, int damage);
void        JB_OnPlayerKilled(edict_t *targ, edict_t *attacker, int mod);
void        JB_OnItemPickup(edict_t *item_ent, edict_t *picker);
void        JB_OnSafeSteal(edict_t *thief, int victim_team, int amount);
void        JB_OnSafeDeposit(edict_t *player, int team, int amount);
void        JB_OnGunSound(edict_t *shooter, vec3_t pos);
void        JB_OnSoundEvent(edict_t *source_ent, vec3_t pos, float loudness);
void        JB_SyncDebugStateToClient(edict_t *ent);
void        JB_SyncDebugStateAll(void);
qboolean    JB_IsDebugHudEnabled(const edict_t *ent);

edict_t     *JB_SpawnBot(const char *name_or_generic, int team, float skill_mult, qboolean pinned);
qboolean    JB_RemoveBot(const char *selector);
void        JB_RemoveAllBots(void);
qboolean    JB_SetBotTeam(const char *botname, int team);
int         JB_CountBots(int team_filter);
int         JB_CountActiveHumans(int team_filter);
int         JB_CountConnectedHumans(void);
qboolean    JB_IsBot(const edict_t *ent);
qboolean    JB_IsSpawningBot(void);
jb_bot_t    *JB_GetBot(const edict_t *ent);
unsigned char JB_GetBotPrefixByte(void);
qboolean    JB_SanitizeHumanName(char *name, size_t cap);
void        JB_FormatBotName(const char *base, char *out, size_t outsize);
void        JB_Say(edict_t *bot_ent, const char *msg);

/* jb_persona.c */
void        JB_LoadAllPersonas(void);
int         JB_FindPersonaByName(const char *name);
float       JB_GetPersonaModeSkill(const jb_persona_t *p, qboolean is_bagman);
float       JB_GetPersonaBalanceSkill(const jb_persona_t *p, qboolean is_bagman);
float       JB_GetPersonaRivalLift(const jb_persona_t *p, const edict_t *other_ent);
qboolean    JB_MakeShortNickname(const char *raw_name, char *out, size_t cap);
qboolean    JB_GetPlayerNickname(const edict_t *ent, char *out, size_t cap);
unsigned short JB_ParseTauntCondTags(const char *raw, char *clean_out, size_t clean_cap);
void        JB_InitGenericProfile(jb_persona_t *out, char *name_out, size_t name_cap, int seed);
void        JB_QueueTaunt(edict_t *bot_ent, int category, float chance_mult);
void        JB_QueueTauntEx(edict_t *bot_ent, int category, unsigned short event_conds, float chance_mult);
void        JB_QueueRivalTaunt(edict_t *bot_ent, edict_t *other_ent, qboolean is_kill, float chance_mult);
void        JB_QueueDirectedTaunt(edict_t *bot_ent, edict_t *other_ent, qboolean is_kill, unsigned short event_conds, float chance_mult);
void        JB_QueueGreetingReply(edict_t *bot_ent, float delay_sec);
void        JB_ResetChatTimers(void);
void        JB_PumpChat(edict_t *bot_ent, jb_bot_t *b);
const char  *JB_GetPersonaSkin(const jb_persona_t *p, int team);
void        JB_FormatSayLine(const edict_t *bot_ent, const char *msg, char *out, size_t out_cap);
qboolean    JB_NameMatchesConnectedHuman(const char *bot_base_name);

/* jb_nav.c */
void        JB_NavLevelInit(const char *mapname);
void        JB_NavLevelShutdown(void);
void        JB_NavSaveKnowledge(void);
void        JB_NavRecordActor(edict_t *ent);
void        JB_NavScanSight(edict_t *bot_ent, jb_bot_t *b);
void        JB_NavLinkLiveItems(void);
int         JB_NavFindNearestNode(vec3_t pos, float max_dist, qboolean require_los, edict_t *passent);
int         JB_NavFindPath(jb_bot_t *b, int start_node, int goal_node, int *out_path, int max_path);
int         JB_NavSmoothPath(edict_t *bot_ent, int *path, int path_len);
qboolean    JB_NavCanWalkDirect(edict_t *ent, const vec3_t from, const vec3_t to);
qboolean    JB_NavCanWaterJumpBetween(const vec3_t a, const vec3_t b, float max_d2d);
qboolean    JB_NavLineBlockedByOpaqueWater(const vec3_t start, const vec3_t end, edict_t *passent);
qboolean    JB_NavHasVisionLOS(const vec3_t start, const vec3_t end, edict_t *passent, const edict_t *target_ent);
qboolean    JB_NavPointWaterOpaque(const vec3_t pos, float *water_z_out);
qboolean    JB_NavPointWaterIsShallow(const vec3_t pos, float *water_z_out, float *floor_z_out);
qboolean    JB_NavEntInDeepWater(const edict_t *ent);
qboolean    JB_NavNodeIsWater(int node_idx);
int         JB_NavPickBestWaterExit(const edict_t *bot_ent, const jb_bot_t *b, const vec3_t goal_pos, qboolean require_opaque);
qboolean    JB_NavTryPlanOpaqueWaterEscape(edict_t *bot_ent, jb_bot_t *b, const vec3_t threat_pos, const vec3_t dest_hint);
void        JB_NavResetWaterState(jb_bot_t *b);
qboolean    JB_NavComputeLookAhead(edict_t *bot_ent, const jb_bot_t *b, vec3_t fallback_pos, qboolean has_target, vec3_t look_pos_out, qboolean *corner_peek_out);
qboolean    JB_NavGetEdgeInfo(int from_node, int to_node, byte *move_type_out, float *launch_yaw_out, float *launch_speed_out);
int         JB_NavPickExplorationNode(edict_t *bot_ent, jb_bot_t *b);
void        JB_NavSteer(edict_t *bot_ent, jb_bot_t *b, float dt, vec3_t desired_pos, qboolean has_target, usercmd_t *ucmd, vec3_t wish_move_out);
qboolean    JB_NavAvoidCrusher(edict_t *bot_ent, jb_bot_t *b, vec3_t wish_dir, float *base_speed_io);
void        JB_ResetHumanMoveLimits(jb_bot_t *b);
void        JB_ApplyHumanMovementLimits(edict_t *bot_ent, jb_bot_t *b, float dt, usercmd_t *ucmd);
void        JB_NavAddTaboo(jb_bot_t *b, int node, float duration);
qboolean    JB_NavIsTaboo(const jb_bot_t *b, int node);
void        JB_NavBlacklistGoal(jb_bot_t *b, int item_idx, edict_t *ent, const vec3_t pos, float duration);
qboolean    JB_NavIsGoalBlacklisted(const jb_bot_t *b, int item_idx, const edict_t *ent, const vec3_t pos);
void        JB_NavResetBoxTrap(jb_bot_t *b, const vec3_t origin);
void        JB_NavResetMacroLoop(jb_bot_t *b, const vec3_t origin);
int         JB_NavFindGraphReentryNode(edict_t *bot_ent, const jb_bot_t *b, const vec3_t goal_pos, int goal_node);
void        JB_NavRecordEdgeResult(int from_node, int to_node, qboolean success);
unsigned int JB_HashSlug(const char *s);
qboolean    JB_NavTrickHasPerformer(const jb_trick_meta_t *tm, const char *slug);
qboolean    JB_NavIsTrickTaboo(const jb_bot_t *b, int trick_idx);
void        JB_NavRecordTrickResult(jb_bot_t *b, int trick_idx, qboolean landed);
int         JB_NavAddTrickEdge(int takeoff_node, int air_node, int landing_node, const jb_trick_meta_t *meta, qboolean protected_edge);
void        JB_NavEstimateMapSize(void);
int         JB_NavFindSafeIndex(const edict_t *safe_ent, const vec3_t pos, int team);
qboolean    JB_NavPickBestSafe(const edict_t *bot_ent, const jb_bot_t *b, int team, vec3_t out_pos, edict_t **out_ent);
qboolean    JB_NavIsSafeBlocked(int safe_idx, qboolean *needs_switch_out);
qboolean    JB_NavIsInsideSafeVault(const vec3_t pos, int safe_idx);
int         JB_NavFindSafeOpener(const vec3_t pos, int safe_idx, qboolean inside_only, qboolean allow_shootable);
qboolean    JB_NavFindBlockingDoor(edict_t *bot_ent, const jb_bot_t *b, const vec3_t steer_dir, const vec3_t wish_dir, edict_t **out_door, vec3_t out_center, int *out_safe_idx);
qboolean    JB_NavFindOpeningDoorAhead(edict_t *bot_ent, const jb_bot_t *b, const vec3_t steer_dir, const vec3_t wish_dir, edict_t **out_door, vec3_t out_center);
int         JB_NavFindBlockingSwitchGate(edict_t *bot_ent, const vec3_t steer_dir, const vec3_t wish_dir);
qboolean    JB_NavFindBlockingBreakable(edict_t *bot_ent, const vec3_t steer_dir, edict_t **out_ent, vec3_t out_center);
qboolean    JB_NavFindBlockingBreakableEx(edict_t *bot_ent, const jb_bot_t *b, const vec3_t steer_dir, const vec3_t wish_dir, edict_t **out_ent, vec3_t out_center);
float       JB_NavSampleAmbientNoise(const vec3_t pos);
qboolean    JB_NavPointInHazardPush(const vec3_t pos);
qboolean    JB_NavPointDropHazardous(edict_t *ent, const vec3_t pos);
qboolean    JB_ShouldBraveFire(edict_t *bot_ent, jb_bot_t *b);
qboolean    JB_NavPointNearFire(const vec3_t pos, float radius, vec3_t nearest_fire_out, float *dist_out);
int         JB_NavFindJumpPadForGoal(const vec3_t origin, const vec3_t goal_pos, float max_dist);
int         JB_NavPickFrontierToward(const edict_t *bot_ent, const jb_bot_t *b, const vec3_t goal_pos);
int         JB_NavFindElevatorForEdge(int from_node, int to_node);
float       JB_AngleMod(float a);
float       JB_AngleDiff(float target, float current);

/* jb_brain.c */
void        JB_BrainBuildTeamSitrep(edict_t *bot_ent, jb_bot_t *b, jb_team_sitrep_t *out);
void        JB_BrainThink(edict_t *bot_ent, jb_bot_t *b, float dt, usercmd_t *ucmd);
const char  *JB_GoalTypeName(int goal_type);
int         JB_BotDominantStyleIndex(const jb_persona_t *p);
qboolean    JB_BotHasHMG(const edict_t *ent);
qboolean    JB_BotHasHMGCooling(const edict_t *ent);
qboolean    JB_BotHasRealWeapon(const edict_t *ent);
qboolean    JB_BotGoalIsRealWeapon(const jb_bot_t *b);
int         JB_BotArmorTotal(const edict_t *ent);
int         JB_BotArmorSlotValue(const edict_t *ent, int slot);
int         JB_BotTotalCash(const edict_t *ent);

/* jb_combat.c */
float       JB_BotComputeDepositScore(const jb_persona_t *prof, int cur_cash, int bag_cash, int hp,
                                      float dist_home, qboolean special_safe, qboolean team_cash_zero,
                                      qboolean cash_spot_empty);
qboolean    JB_BotShouldCarrierDisengage(const edict_t *bot_ent, const jb_bot_t *b,
                                         float enemy_dist, qboolean for_firing);
qboolean    JB_BotShouldStealthHoldFire(const edict_t *bot_ent, const jb_bot_t *b,
                                        const edict_t *enemy, float enemy_dist);
void        JB_CombatUpdateTarget(edict_t *bot_ent, jb_bot_t *b, float dt);
qboolean    JB_CombatShotBlockedByWorldGlass(const edict_t *self, const edict_t *enemy);
void        JB_CombatSelectWeapon(edict_t *bot_ent, jb_bot_t *b, float enemy_dist);
void        JB_CombatAimAndFire(edict_t *bot_ent, jb_bot_t *b, float dt, usercmd_t *ucmd);
void        JB_CombatMoveModifier(edict_t *bot_ent, jb_bot_t *b, float dt, usercmd_t *ucmd);
qboolean    JB_ThrowArcClear(edict_t *bot_ent, const vec3_t aim_angles, float target_dist);
qboolean    JB_BotShouldRequestReload(const edict_t *bot_ent, qboolean in_combat);
void        JB_SmoothAngles(jb_bot_t *b, float dt, float max_turn_deg_per_sec);
void        JB_SmoothAnglesEx(jb_bot_t *b, float dt, int gaze_mode, float max_turn_deg_per_sec);

/* jb_population.c */
void        JB_PopLoadMapConfig(const char *mapname);
void        JB_PopThink(void);
void        JB_PopPrintStatus(void);
void        JB_GetEffectiveTargets(int *out_dm_total, int *out_t1, int *out_t2);
qboolean    JB_RemoveBalancedBot(void);
void        JB_RebalanceTeams(void);
int         JB_PopGetBotMode(void);
void        JB_PopCaptureServerDefaults(void);
void        JB_PopRestoreServerDefaults(void);
qboolean    JB_VoteStart(edict_t *ent, const char *subcmd, const char *arg);
void        JB_VoteApplyPassed(void);
void        JB_VoteAnnounceFailed(qboolean timed_out);
void        JB_VoteClear(void);
void        JB_PopSyncBotState(edict_t *ent);
void        JB_PopSyncBotStateAll(void);
void        JB_PopSendBotList(edict_t *ent);

#endif /* JB_BOT_H */
