/*
 * jb_bot.h -- Joybots: ReaperBot-inspired, demo-personalized Kingpin multiplayer bots.
 *
 * Designed for dual-ABI KPX MonkeyMod 2.0 (GetGameAPI v3 + GetGameAPIEx v4),
 * compatible with kpded2.exe (KPX & stock), kingpin_kpx.exe, and stock kingpin.exe.
 */

#ifndef JB_BOT_H
#define JB_BOT_H

#ifndef GAME_INCLUDE
#include "../g_local.h"
#endif

/* =========================================================================
 * Constants & Limits
 * ========================================================================= */
#define JB_MAX_PERSONAS         64
#define JB_MAX_TAUNTS_PER_CAT   10
#define JB_MAX_RIVAL_TAUNTS     16
#define JB_MAX_TAUNT_LEN        96
#define JB_MAX_MAP_ZONES        24

#define JB_NODE_INIT_CAP        512
#define JB_NODE_HARD_CAP        262144
#define JB_MAX_EDGES            12
#define JB_MAX_PATH             256
#define JB_MAX_ITEMS_KNOWN      256
#define JB_MAX_TABOO            16
#define JB_MAX_BAD_GOALS        8
#define JB_BOX_HIST_LEN         16
#define JB_GRID_DIM             64
#define JB_MAX_SAFES            8
#define JB_MAX_SAFE_DOORS       8
#define JB_MAX_SAFE_OPENERS     12
#define JB_MAX_PUSH_PADS        64
#define JB_MAX_ELEVATORS        16

#define JB_JBK_MAGIC            0x314B424Au /* "JBK1" */
#define JB_JBK_VERSION          6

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
    JB_T_COUNT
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
    JB_EDGE_TELEPORT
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
    JB_GOAL_MAP_ZONE
};

/* Bagman dynamic roles */
enum {
    JB_ROLE_SLAYER = 0,
    JB_ROLE_RUNNER,
    JB_ROLE_RAIDER,
    JB_ROLE_DEFENDER
};

/* Gaze controller modes (calm cruise vs tactical alert vs combat tracking) */
enum {
    JB_GAZE_CRUISE = 0,
    JB_GAZE_ALERT,
    JB_GAZE_COMBAT
};

/* =========================================================================
 * Persona Data (loaded from joybots/personas/*.jbp)
 * ========================================================================= */
typedef struct {
    char        target_slug[32];
    qboolean    is_kill;    /* true = after killing target; false = after dying repeatedly to target */
    char        msg[JB_MAX_TAUNT_LEN];
} jb_rival_taunt_t;

typedef struct {
    char    mapname[32];
    float   x, y;
    float   weight;
} jb_map_zone_t;

typedef struct {
    qboolean    loaded;
    qboolean    is_generic;
    char        name[24];
    char        slug[32];
    char        model[24];
    char        skin_dm[64];
    char        skin_dragons[64];
    char        skin_nikki[64];

    float       skill;
    float       aggression;
    float       retreat_hp;
    float       engage_dist;
    float       burst_discipline;
    float       strafe_freq;
    float       jump_rate;
    float       crouch_rate;
    float       move_pace;
    float       aim_turn_speed;
    float       flick_bias;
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

    float       bm_role_runner;
    float       bm_role_raider;
    float       bm_role_defender;
    float       bm_role_slayer;
    float       bm_deposit_threshold;
    float       bm_deposit_greedy;
    float       bm_carrier_caution;
    float       bm_safe_defense;

    float       chat_rate; /* lines per 10 min */
    char        taunts[JB_T_COUNT][JB_MAX_TAUNTS_PER_CAT][JB_MAX_TAUNT_LEN];
    int         taunt_counts[JB_T_COUNT];
    jb_rival_taunt_t rivals[JB_MAX_RIVAL_TAUNTS];
    int              num_rivals;

    jb_map_zone_t zones[JB_MAX_MAP_ZONES];
    int           num_zones;
} jb_persona_t;

/* =========================================================================
 * Persistent ReaperBot Map Knowledge Graph
 * ========================================================================= */
typedef struct {
    int             to;
    byte            move_type;
    byte            is_hint;
    unsigned short  successes;
    unsigned short  failures;
    float           dist;
    float           launch_yaw;     /* Takeoff yaw (deg) for JB_EDGE_JUMP */
    float           launch_speed;   /* Horizontal launch speed (u/s) for JB_EDGE_JUMP */
} jb_edge_t;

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

    /* Team-wide safe-raid alert state */
    float           safe_raid_time[3];
    vec3_t          safe_raid_pos[3];
    edict_t         *safe_raider[3];

    /* Spatial grid hash for fast O(1) node queries (dynamically linked via grid_next) */
    int             grid_head[JB_GRID_DIM * JB_GRID_DIM];
    int             *grid_next;
} jb_map_knowledge_t;

/* =========================================================================
 * Per-Actor Trail Tracker (tracks BOTH humans and bots for ReaperBot learning)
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
    float       takeoff_yaw;
    float       takeoff_speed;
    float       takeoff_time;
    vec3_t      air_samples[JB_MAX_AIR_SAMPLES];
    int         num_air_samples;
} jb_trail_t;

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
    int             bm_role;        /* JB_ROLE_* */
    float           role_eval_time;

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

    /* Path following */
    int             path[JB_MAX_PATH];
    int             path_len;
    int             path_idx;
    int             last_path_idx;
    float           path_progress_time;
    int             cur_node;
    int             prev_node;

    /* Active JB_EDGE_JUMP & Q2 air-control execution */
    qboolean        air_jumping;
    int             jump_from_node;
    int             jump_to_node;
    int             jump_land_node;
    float           jump_launch_yaw;
    float           jump_launch_speed;
    float           jump_start_time;

    /* Continuous smooth steering, decoupled human gaze & curiosity exploration */
    vec3_t          explore_dir;
    float           explore_lock_until;
    vec3_t          ideal_angles;
    vec3_t          cur_angles;
    float           yaw_vel;            /* angular velocity (deg/s) for critically damped gaze */
    float           pitch_vel;          /* pitch angular velocity (deg/s) */
    int             gaze_mode;          /* JB_GAZE_CRUISE / ALERT / COMBAT */
    float           gaze_hold_until;    /* tactical hold timer (defender angles / glances) */
    float           gaze_hold_yaw;      /* held yaw for smooth glance/hold */
    float           smooth_wish_yaw;    /* low-pass filtered movement yaw (independent of gaze!) */
    float           last_feeler_side;   /* -1 or +1 obstacle pass-side commitment */
    float           feeler_side_until;  /* commitment timer to prevent pillar oscillation */
    float           strafe_dir;     /* -1 or +1 */
    float           next_strafe_flip;
    float           jump_cooldown;
    float           crouch_until;
    float           ladder_time;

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
    float           cash_spot_cooldown_until;
    vec3_t          cash_spot_cooldown_pos;

    /* Interactive doors, safe switches, trigger_push jump pads & crusher denial */
    edict_t         *activate_target;
    vec3_t          activate_pos;
    float           activate_until;
    float           next_activate_time;
    int             switch_safe_idx;
    int             switch_opener_idx;
    float           switch_hold_until;
    edict_t         *denial_target;
    vec3_t          denial_pos;
    float           denial_until;
    float           next_denial_time;
    float           push_pad_time;
    vec3_t          push_pad_vel;
    float           elev_wait_start;

    /* Combat, perception & tactical threat anticipation */
    edict_t         *enemy;
    vec3_t          enemy_last_pos;
    vec3_t          enemy_last_vel;
    float           enemy_seen_time;
    float           enemy_first_seen;   /* for realistic reaction delay */
    float           enemy_lost_time;
    vec3_t          threat_pos;         /* recent gunfire / safe-raid / re-peek cue */
    float           threat_time;
    float           last_hurt_time;
    vec3_t          last_hurt_dir;
    edict_t         *last_attacker;
    float           burst_on_until;
    float           burst_off_until;
    float           aim_err_yaw;
    float           aim_err_pitch;
    float           next_aim_err_time;
    float           next_weap_switch;
    int             recent_kills;
    float           last_kill_time;
    float           kill_linger_until;
    vec3_t          kill_linger_pos;

    /* Personal item knowledge (honest fog-of-war + team sharing) */
    byte            item_seen[JB_MAX_ITEMS_KNOWN];

    /* Contextual chat & taunts */
    float           next_chat_time;
    float           next_teams_chat_time;
    float           pending_chat_time;
    char            pending_chat_msg[JB_MAX_TAUNT_LEN];
    int             last_taunt_idx[JB_T_COUNT];
    byte            killed_by_count[MAX_CLIENTS];

    /* Live telemetry for verification & debug overlay */
    int             total_stuck_recoveries;
    int             total_spin_breaks;
    int             total_pickups;
    float           total_dist_moved;
    vec3_t          last_frame_pos;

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

    /* Interactive world mechanics telemetry (Phase 2: 26-map sweep) */
    int             doors_activated;        /* untargeted doors opened via Cmd_Activate_f */
    int             switches_activated;     /* func_button switches activated via Cmd_Activate_f */
    int             jump_pads_used;         /* trigger_push jump pads ridden */
    int             door_denials;           /* shoot-to-close crusher/door denial shots */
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

extern jb_persona_t         jb_personas[JB_MAX_PERSONAS];
extern int                  jb_num_personas;
extern jb_persona_t         jb_generic_persona;
extern jb_map_knowledge_t   jb_nav;
extern jb_bot_t             jb_bots[MAX_CLIENTS];
extern jb_trail_t           jb_trails[MAX_CLIENTS];
extern jb_map_cfg_t         jb_map_cfg;

/* =========================================================================
 * Public Entrypoints Called From MonkeyMod Hooks
 * ========================================================================= */

/* MonkeyMod weapon clip & +activate helpers */
extern int  QweryClipIndex(gitem_t *item);
extern void Cmd_Activate_f(edict_t *ent);

/* jb_main.c */
void        JB_InitGame(void);
void        JB_ShutdownGame(void);
void        JB_LevelInit(const char *mapname);
void        JB_LevelExit(void);
void        JB_RunFrame(void);
qboolean    JB_ServerCommand(void);
void        JB_OnHumanConnect(edict_t *ent);
void        JB_OnHumanDisconnect(edict_t *ent);
void        JB_OnPlayerDamage(edict_t *targ, edict_t *attacker, vec3_t dir, int damage);
void        JB_OnPlayerKilled(edict_t *targ, edict_t *attacker, int mod);
void        JB_OnItemPickup(edict_t *item_ent, edict_t *picker);
void        JB_OnSafeSteal(edict_t *thief, int victim_team, int amount);
void        JB_OnSafeDeposit(edict_t *player, int team, int amount);
void        JB_OnGunSound(edict_t *shooter, vec3_t pos);

edict_t     *JB_SpawnBot(const char *name_or_generic, int team, float skill_mult, qboolean pinned);
qboolean    JB_RemoveBot(const char *selector);
void        JB_RemoveAllBots(void);
qboolean    JB_SetBotTeam(const char *botname, int team);
int         JB_CountBots(int team_filter);
int         JB_CountActiveHumans(int team_filter);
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
void        JB_InitGenericProfile(jb_persona_t *out, char *name_out, size_t name_cap, int seed);
void        JB_QueueTaunt(edict_t *bot_ent, int category, float chance_mult);
void        JB_QueueRivalTaunt(edict_t *bot_ent, edict_t *other_ent, qboolean is_kill, float chance_mult);
void        JB_ResetChatTimers(void);
void        JB_PumpChat(edict_t *bot_ent, jb_bot_t *b);
const char  *JB_GetPersonaSkin(const jb_persona_t *p, int team);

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
qboolean    JB_NavComputeLookAhead(edict_t *bot_ent, const jb_bot_t *b, vec3_t fallback_pos, qboolean has_target, vec3_t look_pos_out, qboolean *corner_peek_out);
qboolean    JB_NavGetEdgeInfo(int from_node, int to_node, byte *move_type_out, float *launch_yaw_out, float *launch_speed_out);
int         JB_NavPickExplorationNode(edict_t *bot_ent, jb_bot_t *b);
void        JB_NavSteer(edict_t *bot_ent, jb_bot_t *b, float dt, vec3_t desired_pos, qboolean has_target, usercmd_t *ucmd, vec3_t wish_move_out);
void        JB_NavAddTaboo(jb_bot_t *b, int node, float duration);
qboolean    JB_NavIsTaboo(const jb_bot_t *b, int node);
void        JB_NavBlacklistGoal(jb_bot_t *b, int item_idx, edict_t *ent, const vec3_t pos, float duration);
qboolean    JB_NavIsGoalBlacklisted(const jb_bot_t *b, int item_idx, const edict_t *ent, const vec3_t pos);
void        JB_NavResetBoxTrap(jb_bot_t *b, const vec3_t origin);
void        JB_NavRecordEdgeResult(int from_node, int to_node, qboolean success);
void        JB_NavEstimateMapSize(void);
int         JB_NavFindSafeIndex(const edict_t *safe_ent, const vec3_t pos, int team);
qboolean    JB_NavPickBestSafe(const edict_t *bot_ent, const jb_bot_t *b, int team, vec3_t out_pos, edict_t **out_ent);
qboolean    JB_NavIsSafeBlocked(int safe_idx, qboolean *needs_switch_out);
qboolean    JB_NavIsInsideSafeVault(const vec3_t pos, int safe_idx);
int         JB_NavFindSafeOpener(const vec3_t pos, int safe_idx, qboolean inside_only, qboolean allow_shootable);
qboolean    JB_NavFindBlockingDoor(edict_t *bot_ent, const jb_bot_t *b, const vec3_t steer_dir, const vec3_t wish_dir, edict_t **out_door, vec3_t out_center, int *out_safe_idx);
qboolean    JB_NavPointInHazardPush(const vec3_t pos);
int         JB_NavFindJumpPadForGoal(const vec3_t origin, const vec3_t goal_pos, float max_dist);
int         JB_NavPickFrontierToward(const edict_t *bot_ent, const jb_bot_t *b, const vec3_t goal_pos);
int         JB_NavFindElevatorForEdge(int from_node, int to_node);
float       JB_AngleMod(float a);
float       JB_AngleDiff(float target, float current);

/* jb_brain.c */
void        JB_BrainThink(edict_t *bot_ent, jb_bot_t *b, float dt, usercmd_t *ucmd);
void        JB_BrainUpdateBagmanRole(edict_t *bot_ent, jb_bot_t *b);
qboolean    JB_BotHasHMG(const edict_t *ent);
qboolean    JB_BotHasHMGCooling(const edict_t *ent);
qboolean    JB_BotHasRealWeapon(const edict_t *ent);
int         JB_BotArmorTotal(const edict_t *ent);
int         JB_BotArmorSlotValue(const edict_t *ent, int slot);
int         JB_BotTotalCash(const edict_t *ent);

/* jb_combat.c */
float       JB_BotComputeDepositScore(const jb_persona_t *prof, int cur_cash, int bag_cash, int hp,
                                      float dist_home, qboolean special_safe, qboolean team_cash_zero,
                                      qboolean cash_spot_empty);
qboolean    JB_BotShouldCarrierDisengage(const edict_t *bot_ent, const jb_bot_t *b,
                                         float enemy_dist, qboolean for_firing);
void        JB_CombatUpdateTarget(edict_t *bot_ent, jb_bot_t *b, float dt);
void        JB_CombatSelectWeapon(edict_t *bot_ent, jb_bot_t *b, float enemy_dist);
void        JB_CombatAimAndFire(edict_t *bot_ent, jb_bot_t *b, float dt, usercmd_t *ucmd);
void        JB_CombatMoveModifier(edict_t *bot_ent, jb_bot_t *b, float dt, usercmd_t *ucmd);
void        JB_SmoothAngles(jb_bot_t *b, float dt, float max_turn_deg_per_sec);
void        JB_SmoothAnglesEx(jb_bot_t *b, float dt, int gaze_mode, float max_turn_deg_per_sec);

/* jb_population.c */
void        JB_PopLoadMapConfig(const char *mapname);
void        JB_PopThink(void);
void        JB_PopPrintStatus(void);

#endif /* JB_BOT_H */
