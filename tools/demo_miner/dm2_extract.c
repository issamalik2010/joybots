/*
 * dm2_extract.c -- Fast, exact Kingpin Protocol-32 .dm2 telemetry extractor.
 * Parses multi-map recordings (including msglen==0 frames and kpded2 svc_cpacket
 * raw-DEFLATE streams) and writes structured JSON to stdout.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <ctype.h>
#include "cl_inflate.h"

#define PROTOCOL_VERSION 32
#define PROTOCOL_KPX     114

#define MAX_EDICTS       2048
#define MAX_CLIENTS      256
#define MAX_MODELS       256
#define MAX_SOUNDS       384
#define MAX_IMAGES       256
#define MAX_LIGHTSTYLES  256
#define MAX_ITEMS        256
#define MAX_STATS        32
#define MAX_MODEL_PARTS  8
#define MAX_MODELPART_OBJECTS 8
#define UPDATE_BACKUP    16
#define UPDATE_MASK      (UPDATE_BACKUP - 1)

#define CS_NAME          0
#define CS_STATUSBAR     7
#define CS_MODELS        32
#define CS_SOUNDS        (CS_MODELS + MAX_MODELS)          /* 288 */
#define CS_IMAGES        (CS_SOUNDS + MAX_SOUNDS)          /* 672 */
#define CS_MODELSKINS    (CS_IMAGES + MAX_IMAGES)          /* 928 */
#define CS_LIGHTS        (CS_MODELSKINS + MAX_MODELS)      /* 1184 */
#define CS_ITEMS         (CS_LIGHTS + MAX_LIGHTSTYLES)     /* 1440 */
#define CS_PLAYERSKINS   (CS_ITEMS + MAX_ITEMS)            /* 1696 */
#define MAX_CS           3104

/* svc_ops_e */
enum {
    SVC_BAD = 0, SVC_MUZZLEFLASH = 1, SVC_MUZZLEFLASH2 = 2, SVC_MUZZLEFLASH3 = 3,
    SVC_TEMP_ENTITY = 4, SVC_LAYOUT = 5, SVC_INVENTORY = 6, SVC_HUD = 7,
    SVC_NOP = 8, SVC_DISCONNECT = 9, SVC_RECONNECT = 10, SVC_SOUND = 11,
    SVC_PRINT = 12, SVC_STUFFTEXT = 13, SVC_SERVERDATA = 14, SVC_CONFIGSTRING = 15,
    SVC_SPAWNBASELINE = 16, SVC_CENTERPRINT = 17, SVC_DOWNLOAD = 18,
    SVC_PLAYERINFO = 19, SVC_PACKETENTITIES = 20, SVC_DELTAPACKETENTITIES = 21,
    SVC_FRAME = 22, SVC_CONFIGSTRING_POINTER = 23, SVC_PUSHDOWNLOAD = 24,
    SVC_CPACKET = 25, SVC_XDOWNLOAD = 26
};

/* Entity delta bits */
#define U_ORIGIN1       (1u<<0)
#define U_ORIGIN2       (1u<<1)
#define U_ANGLE2        (1u<<2)
#define U_ANGLE3        (1u<<3)
#define U_FRAME8        (1u<<4)
#define U_ORIGIN_BYTE   (1u<<5)
#define U_REMOVE        (1u<<6)
#define U_MOREBITS1     (1u<<7)
#define U_NUMBER16      (1u<<8)
#define U_ORIGIN3       (1u<<9)
#define U_ANGLE1        (1u<<10)
#define U_MODEL         (1u<<11)
#define U_RENDERFX8     (1u<<12)
#define U_EVENT         (1u<<13)
#define U_EFFECTS8      (1u<<14)
#define U_MOREBITS2     (1u<<15)
#define U_SKIN8         (1u<<16)
#define U_FRAME16       (1u<<17)
#define U_RENDERFX16    (1u<<18)
#define U_EFFECTS16     (1u<<19)
#define U_SOUND16       (1u<<20)
#define U_MODEL3        (1u<<21)
#define U_MOREBITS3     (1u<<23)
#define U_OLDORIGIN     (1u<<24)
#define U_SKIN16        (1u<<25)
#define U_SOUND         (1u<<26)
#define U_SOLID         (1u<<27)
#define U_NUMPARTS      (1u<<28)
#define U_MODELPARTS    (1u<<29)
#define U_MODELLIGHTING (1u<<30)
#define U_SCALE         (1u<<31)

/* Playerstate bits */
#define PS_M_TYPE         (1u<<0)
#define PS_M_ORIGIN       (1u<<1)
#define PS_M_VELOCITY     (1u<<2)
#define PS_M_TIME         (1u<<3)
#define PS_M_FLAGS        (1u<<4)
#define PS_M_GRAVITY      (1u<<5)
#define PS_M_DELTA_ANGLES (1u<<6)
#define PS_VIEWOFFSET     (1u<<8)
#define PS_VIEWANGLES     (1u<<9)
#define PS_KICKANGLES     (1u<<10)
#define PS_BLEND          (1u<<11)
#define PS_FOV            (1u<<12)
#define PS_WEAPONINDEX    (1u<<13)
#define PS_WEAPONFRAME    (1u<<14)
#define PS_RDFLAGS        (1u<<15)

#define SND_VOLUME      (1u<<0)
#define SND_ATTENUATION (1u<<1)
#define SND_POS         (1u<<2)
#define SND_ENT         (1u<<3)
#define SND_OFFSET      (1u<<4)
#define SND_OFFSET_NEG  (1u<<5)
#define SND_INDEX16     (1u<<6)
#define SND_ENT32       (1u<<7)

#define PMF_DUCKED      1
#define PMF_ON_GROUND   4

#define STAT_HEALTH     1
#define STAT_CASH       16
#define STAT_BAGCASH    21

#define PRINT_CHAT      3

#define W_NONE 0
#define W_PIPE 1
#define W_PISTOL 2
#define W_SHOTGUN 3
#define W_TOMMY 4
#define W_HMG 5
#define W_BAZOOKA 6
#define W_FLAME 7
#define W_GRENADE 8
#define W_MAX 9

static const char *W_NAMES[W_MAX] = {
    "none", "pipe", "pistol", "shotgun", "tommy", "hmg", "bazooka", "flamethrower", "grenade"
};

static int mz_to_weap(int mz) {
    switch (mz) {
        case 1: return W_TOMMY;
        case 2: return W_SHOTGUN;
        case 7: return W_BAZOOKA;
        case 8: return W_GRENADE;
        case 19: case 22: case 23: return W_PISTOL;
        case 20: case 21: case 24: case 25: return W_PIPE;
        case 26: case 27: return W_HMG;
        default: return W_NONE;
    }
}

/* Crash Squad 0.6 exact 1-to-1 MZ mapping (verified in crash06/p_weapon.c) */
#define CR_W_NONE     0
#define CR_W_MSG90    1
#define CR_W_SHOTGUN  2
#define CR_W_AWSM     3
#define CR_W_DESERT   4
#define CR_W_UZI      5
#define CR_W_MP5      6
#define CR_W_MELEE    7
#define CR_W_M4A1     8
#define CR_W_PISTOL   9
#define CR_W_DRAGUNOV 10
#define CR_W_MAX      11

static const char *CR_W_NAMES[CR_W_MAX] = {
    "none", "msg90", "shotgun", "awsm", "desert", "uzi", "mp5", "melee", "m4a1", "pistol", "dragunov"
};

static int cr_mz_to_weap(int mz) {
    switch (mz) {
        case 1:  return CR_W_MSG90;
        case 2:  return CR_W_SHOTGUN;
        case 7:  return CR_W_AWSM;
        case 13: return CR_W_DESERT;
        case 14: return CR_W_UZI;
        case 19: return CR_W_MP5;
        case 20: case 21: case 24: case 25: return CR_W_MELEE;
        case 22: return CR_W_M4A1;
        case 23: return CR_W_PISTOL;
        case 26: case 27: return CR_W_DRAGUNOV;
        default: return CR_W_NONE;
    }
}

typedef struct {
    const uint8_t *data;
    int pos;
    int end;
} reader_t;

static inline int r_rem(const reader_t *r) { return r->end - r->pos; }
static inline int r_byte(reader_t *r) { return (r->pos < r->end) ? r->data[r->pos++] : -1; }
static inline int r_char(reader_t *r) { return (r->pos < r->end) ? (int8_t)r->data[r->pos++] : -1; }
static inline int16_t r_short(reader_t *r) {
    if (r->pos + 2 > r->end) { r->pos = r->end; return 0; }
    int16_t v; memcpy(&v, r->data + r->pos, 2); r->pos += 2; return v;
}
static inline uint16_t r_ushort(reader_t *r) {
    if (r->pos + 2 > r->end) { r->pos = r->end; return 0; }
    uint16_t v; memcpy(&v, r->data + r->pos, 2); r->pos += 2; return v;
}
static inline int32_t r_long(reader_t *r) {
    if (r->pos + 4 > r->end) { r->pos = r->end; return 0; }
    int32_t v; memcpy(&v, r->data + r->pos, 4); r->pos += 4; return v;
}
static inline uint32_t r_ulong(reader_t *r) {
    if (r->pos + 4 > r->end) { r->pos = r->end; return 0; }
    uint32_t v; memcpy(&v, r->data + r->pos, 4); r->pos += 4; return v;
}
static inline float r_coord(reader_t *r) { return r_short(r) * 0.125f; }
static inline float r_angle(reader_t *r) { return r_char(r) * (360.0f / 256.0f); }
static inline float r_angle16(reader_t *r) { return r_short(r) * (360.0f / 65536.0f); }
static inline void r_skip(reader_t *r, int n) {
    if (n <= 0) return;
    r->pos += n;
    if (r->pos > r->end) r->pos = r->end;
}
static int r_string(reader_t *r, char *out, int cap) {
    int n = 0;
    while (r->pos < r->end) {
        uint8_t c = r->data[r->pos++];
        if (c == 0) break;
        if (c >= 128) c &= 0x7F;
        if (n + 1 < cap) out[n++] = (char)c;
    }
    out[n] = '\0';
    return n;
}

typedef struct {
    int number;
    float origin[3];
    float angles[3];
    int frame;
} ent_t;

typedef struct {
    int pm_type;
    float origin[3];
    float velocity[3];
    int pm_flags;
    float viewangles[3];
    int16_t stats[MAX_STATS];
} ps_t;

typedef struct {
    int valid;
    int serverframe;
    ps_t ps;
    int num_ents;
    ent_t ents[MAX_EDICTS];
} frame_t;

typedef struct {
    double t;
    int level;
    char text[256];
} print_ev_t;

#define MAX_PRINTS 32768
#define MAX_ZONE_CELLS 128
#define RUNUP_RING_LEN 16
#define ARC_MAX_SAMPLES 48
#define MAX_TRICK_ARCS 512
#define MAX_OVERSPEED_PTS 1024

typedef struct {
    int cx, cy, cz;
    int count;
} zone_cell_t;

typedef struct {
    double t;
    float pos[3];
    float spd2d;
    float yaw;
} runup_pt_t;

typedef struct {
    int init;
    double last_t;
    float last_pos[3];
    float last_vz;
    int last_on_ground;
    int overspeed_streak;
    double last_overspeed_t;
    double last_explosive_t;

    runup_pt_t ring[RUNUP_RING_LEN];
    int ring_head;
    int ring_count;

    int in_arc;
    int arc_is_double;
    int arc_saw_jump_frame;
    double arc_start_t;
    float arc_runup[3];
    float arc_takeoff[3];
    float arc_step_pos[3];
    float arc_launch_yaw;
    float arc_launch_spd;
    float arc_launch_vz;
    float arc_max_vz;
    float arc_min_vz;
    float arc_samples[ARC_MAX_SAMPLES][3];
    int arc_n;

    int has_pending;
    int pend_saw_jump_frame;
    double pend_start_t;
    double pend_land_t;
    float pend_runup[3];
    float pend_takeoff[3];
    float pend_land[3];
    float pend_launch_yaw;
    float pend_launch_spd;
    float pend_launch_vz;
    float pend_max_vz;
    float pend_min_vz;
    float pend_samples[ARC_MAX_SAMPLES][3];
    int pend_n;
} kin_state_t;

enum {
    TRICK_RAMP = 1,
    TRICK_CURVED_RAMP = 2,
    TRICK_DOUBLE = 3,
    TRICK_STRAFE = 4
};

static const char *TRICK_NAMES[5] = {
    "none", "ramp", "curved_ramp", "double", "strafe"
};

typedef struct {
    int player_idx;
    int subtype;
    int is_pov;
    float runup[3];
    float takeoff[3];
    float apex[3];
    float land[3];
    float launch_yaw;
    float launch_spd;
    float launch_vz;
    float perp2d;
    float bend_deg;
    float d2d;
    float dz;
    float peak_dz;
} trick_arc_ev_t;

typedef struct {
    int player_idx;
    int is_pov;
    float pos[3];
    float spd;
} overspeed_ev_t;

typedef struct {
    int seen;
    char name[32];
    char skins[8][64];
    int num_skins;

    int samples;
    int duck_samples;
    int combat_samples;
    int duck_combat_samples;
    int duck_taps;
    int was_duck;
    int air_samples;
    int jump_count;
    int voice_taunts;
    double speed_sum;
    int speed_n;
    float last_spd;
    double z_sum;
    int z_n;
    int flashes[W_MAX];
    double burst_gap_sum;
    int burst_gap_n;
    int burst_short_n; /* gap < 0.22s (spray/auto) */
    int burst_med_n;   /* gap 0.22..1.2s (controlled burst) */
    double engage_dist_sum[W_MAX];
    int engage_dist_n[W_MAX];

    /* Crash Squad 0.6 isolated telemetry (only emitted for Crash matches) */
    int cr_flashes[CR_W_MAX];
    double cr_dist_sum[CR_W_MAX];
    int cr_dist_n[CR_W_MAX];
    int cr_defuse_starts;
    double last_defuse_snd_t;
    int vip_samples;
    int vip_duck;
    int vip_combat_samples;
    int vip_deagle_flashes;
    double vip_speed_sum;
    int vip_speed_n;
    double vip_escort_dist_sum;
    int vip_escort_dist_n;

    double last_flash_t;
    double last_t;
    float last_pos[3];
    int has_last_pos;
    float last_vz;

    int kin_samples;
    double kin_time;
    kin_state_t kin;

    zone_cell_t zones[MAX_ZONE_CELLS];
    int num_zones;
} player_track_t;

typedef struct {
    char mapname[64];
    char levelname[128];
    char gamedir[64];
    char statusbar[2048];
    int is_crash;
    int defuse_sound_idx;
    int has_hook_sound;
    uint8_t is_voice_sound[MAX_SOUNDS];
    int fps;
    int playernum;
    int frames_parsed;
    int parse_errors;
    int first_frame;
    int last_frame;
    double snap_dt;
    double cur_time;

    /* Match-wide player elevation baseline (for high_ground_bias) */
    double all_z_sum;
    int all_z_n;

    /* Empirical POV spotting-latency test (stationary/crouched non-firing vs moving/firing) */
    double spot_stat_sum;
    int spot_stat_n;
    double spot_mov_sum;
    int spot_mov_n;
    double slot_last_vis_t[MAX_CLIENTS];
    double slot_appear_t[MAX_CLIENTS];
    uint8_t slot_appear_kind[MAX_CLIENTS];
    uint8_t slot_scored[MAX_CLIENTS];

    /* POV detailed kinematics */
    int pov_samples;
    double pov_speed_sum;
    double pov_yaw_rate_sum;
    int pov_yaw_rate_n;
    double pov_yaw_fast_n; /* > 180 deg/s flicks */
    double pov_pitch_abs_sum;
    int pov_duck_frames;
    int pov_combat_samples;
    int pov_duck_combat;
    int pov_duck_taps;
    int pov_air_frames;
    int pov_jump_events;
    int pov_strafe_reversals;
    int pov_low_hp_fight;
    int pov_low_hp_retreat;
    double pov_cash_fire_sum;
    int pov_cash_fire_n;

    /* per-slot active player name */
    char slot_name[MAX_CLIENTS][32];
    int slot_active[MAX_CLIENTS];
    uint8_t slot_is_vip[MAX_CLIENTS];
    uint8_t slot_cr_team[MAX_CLIENTS];

    /* unique player buckets by name */
    player_track_t players[128];
    int num_players;

    /* print events */
    print_ev_t *prints;
    int num_prints;
    int cap_prints;

    /* Phase 1C movement-tech & trick-jump arcs */
    trick_arc_ev_t *trick_arcs;
    int num_trick_arcs;
    int cap_trick_arcs;
    overspeed_ev_t *overspeeds;
    int num_overspeeds;
    int cap_overspeeds;
} match_t;

/* Parser global state (single file at a time) */
static match_t g_match;
static int g_in_match = 0;
static int g_match_idx = 0;
static int g_refresh_prepped = 0;
static int g_protocol = PROTOCOL_VERSION;
static int g_session_fps = 10;
static ent_t g_baselines[MAX_EDICTS];
static frame_t g_ring[UPDATE_BACKUP];
static frame_t g_cur_frame;
static double g_prev_pov_t = -1.0;
static float g_prev_pov_yaw = 0.0f;
static float g_prev_pov_side = 0.0f;
static int g_prev_pov_ground = 1;
static int g_prev_pov_duck = 0;
static double g_last_pov_fire_t = -99.0;
static uint8_t g_cpacket_buf[65536];

static void json_escape(FILE *f, const char *s) {
    fputc('"', f);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"') fputs("\\\"", f);
        else if (c == '\\') fputs("\\\\", f);
        else if (c == '\n') fputs("\\n", f);
        else if (c == '\r') fputs("\\r", f);
        else if (c == '\t') fputs("\\t", f);
        else if (c < 0x20 || c >= 0x7f) fprintf(f, "\\u%04x", c);
        else fputc(c, f);
    }
    fputc('"', f);
}

static player_track_t *find_or_add_player(match_t *m, const char *name) {
    int i;
    if (!name || !name[0]) return NULL;
    for (i = 0; i < m->num_players; i++) {
        if (strcmp(m->players[i].name, name) == 0)
            return &m->players[i];
    }
    if (m->num_players >= 128) return NULL;
    player_track_t *p = &m->players[m->num_players++];
    memset(p, 0, sizeof(*p));
    strncpy(p->name, name, sizeof(p->name) - 1);
    p->seen = 1;
    p->last_flash_t = -999.0;
    p->last_defuse_snd_t = -999.0;
    p->last_t = -999.0;
    p->kin.last_t = -999.0;
    p->kin.last_overspeed_t = -999.0;
    p->kin.last_explosive_t = -999.0;
    p->kin.last_on_ground = 1;
    return p;
}

static void add_player_skin(player_track_t *p, const char *skin) {
    int i;
    if (!p || !skin || !skin[0]) return;
    for (i = 0; i < p->num_skins; i++) {
        if (strcmp(p->skins[i], skin) == 0) return;
    }
    if (p->num_skins < 8) {
        strncpy(p->skins[p->num_skins++], skin, 63);
    }
}

static void add_zone_hit(player_track_t *p, float x, float y, float z) {
    int cx = (int)floorf(x / 256.0f);
    int cy = (int)floorf(y / 256.0f);
    int cz = (int)floorf(z / 128.0f);
    int i, min_i = 0;
    for (i = 0; i < p->num_zones; i++) {
        if (p->zones[i].cx == cx && p->zones[i].cy == cy && p->zones[i].cz == cz) {
            p->zones[i].count++;
            return;
        }
    }
    if (p->num_zones < MAX_ZONE_CELLS) {
        p->zones[p->num_zones].cx = cx;
        p->zones[p->num_zones].cy = cy;
        p->zones[p->num_zones].cz = cz;
        p->zones[p->num_zones].count = 1;
        p->num_zones++;
    } else {
        for (i = 1; i < MAX_ZONE_CELLS; i++) {
            if (p->zones[i].count < p->zones[min_i].count) min_i = i;
        }
        if (p->zones[min_i].count <= 2) {
            p->zones[min_i].cx = cx;
            p->zones[min_i].cy = cy;
            p->zones[min_i].cz = cz;
            p->zones[min_i].count = 1;
        }
    }
}

static void add_print(match_t *m, double t, int level, const char *text) {
    if (!text || !text[0]) return;
    if (m->num_prints >= m->cap_prints) {
        int nc = m->cap_prints ? m->cap_prints * 2 : 1024;
        if (nc > MAX_PRINTS) return;
        print_ev_t *np = (print_ev_t *)realloc(m->prints, (size_t)nc * sizeof(print_ev_t));
        if (!np) return;
        m->prints = np;
        m->cap_prints = nc;
    }
    print_ev_t *ev = &m->prints[m->num_prints++];
    ev->t = t;
    ev->level = level;
    strncpy(ev->text, text, sizeof(ev->text) - 1);
    ev->text[sizeof(ev->text) - 1] = '\0';
}

static float angle_diff(float a, float b) {
    float d = fmodf(a - b + 540.0f, 360.0f) - 180.0f;
    return d;
}

static float vec_yaw_deg(float dx, float dy) {
    return atan2f(dy, dx) * (180.0f / 3.14159265f);
}

static float point_seg_perp2d(const float pt[3], const float a[3], const float b[3]) {
    float vx = b[0] - a[0], vy = b[1] - a[1];
    float len2 = vx * vx + vy * vy;
    float t = 0.0f;
    if (len2 > 1e-4f) {
        t = ((pt[0] - a[0]) * vx + (pt[1] - a[1]) * vy) / len2;
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
    }
    float px = a[0] + t * vx;
    float py = a[1] + t * vy;
    float dx = pt[0] - px, dy = pt[1] - py;
    return sqrtf(dx * dx + dy * dy);
}

static void add_overspeed(match_t *m, int pidx, int is_pov, const float pos[3], float spd) {
    if (m->num_overspeeds >= MAX_OVERSPEED_PTS) return;
    if (m->num_overspeeds >= m->cap_overspeeds) {
        int nc = m->cap_overspeeds ? m->cap_overspeeds * 2 : 128;
        if (nc > MAX_OVERSPEED_PTS) nc = MAX_OVERSPEED_PTS;
        overspeed_ev_t *np = (overspeed_ev_t *)realloc(m->overspeeds, (size_t)nc * sizeof(overspeed_ev_t));
        if (!np) return;
        m->overspeeds = np;
        m->cap_overspeeds = nc;
    }
    overspeed_ev_t *ev = &m->overspeeds[m->num_overspeeds++];
    ev->player_idx = pidx;
    ev->is_pov = is_pov;
    ev->pos[0] = pos[0]; ev->pos[1] = pos[1]; ev->pos[2] = pos[2];
    ev->spd = spd;
}

static void add_trick_arc(match_t *m, const trick_arc_ev_t *arc) {
    if (m->num_trick_arcs >= MAX_TRICK_ARCS) return;
    if (m->num_trick_arcs >= m->cap_trick_arcs) {
        int nc = m->cap_trick_arcs ? m->cap_trick_arcs * 2 : 64;
        if (nc > MAX_TRICK_ARCS) nc = MAX_TRICK_ARCS;
        trick_arc_ev_t *np = (trick_arc_ev_t *)realloc(m->trick_arcs, (size_t)nc * sizeof(trick_arc_ev_t));
        if (!np) return;
        m->trick_arcs = np;
        m->cap_trick_arcs = nc;
    }
    m->trick_arcs[m->num_trick_arcs++] = *arc;
}

static void pick_runup_pos(const kin_state_t *k, const float takeoff[3], float launch_yaw, double now_t, float out_runup[3]) {
    int i, best = -1;
    float best_score = 1e9f;
    out_runup[0] = takeoff[0]; out_runup[1] = takeoff[1]; out_runup[2] = takeoff[2];
    for (i = 0; i < k->ring_count; i++) {
        const runup_pt_t *rp = &k->ring[i];
        double age = now_t - rp->t;
        if (age < 0.08 || age > 1.25) continue;
        float dx = takeoff[0] - rp->pos[0];
        float dy = takeoff[1] - rp->pos[1];
        float dz = fabsf(takeoff[2] - rp->pos[2]);
        float d2d = sqrtf(dx * dx + dy * dy);
        if (d2d < 48.0f || d2d > 300.0f || dz > 96.0f) continue;
        float ayaw = vec_yaw_deg(dx, dy);
        float aerr = fabsf(angle_diff(ayaw, launch_yaw));
        if (aerr > 65.0f) continue;
        /* Prefer 160..240u back (ideal center 200u) aligned with launch heading */
        float sc = fabsf(d2d - 200.0f) + aerr * 1.6f;
        if (sc < best_score) {
            best_score = sc;
            best = i;
        }
    }
    if (best >= 0) {
        out_runup[0] = k->ring[best].pos[0];
        out_runup[1] = k->ring[best].pos[1];
        out_runup[2] = k->ring[best].pos[2];
    } else {
        float rad = launch_yaw * (3.14159265f / 180.0f);
        out_runup[0] = takeoff[0] - cosf(rad) * 180.0f;
        out_runup[1] = takeoff[1] - sinf(rad) * 180.0f;
        out_runup[2] = takeoff[2];
    }
}

static void finalize_arc(
    match_t *m, player_track_t *p, int is_pov, int is_double, int saw_jump_frame,
    double start_t, double end_t,
    const float runup[3], const float takeoff[3], const float step_pos[3], const float land[3],
    float launch_yaw, float launch_spd, float launch_vz, float max_vz, float min_vz,
    float (*samples)[3], int n_samples
) {
    double fdt = end_t - start_t;
    if (fdt < 0.14 || fdt > 2.6) return;
    if ((start_t - p->kin.last_explosive_t) >= -0.10 && (start_t - p->kin.last_explosive_t) <= 0.38)
        return;

    float dx = land[0] - takeoff[0];
    float dy = land[1] - takeoff[1];
    float dz = land[2] - takeoff[2];
    float d2d = sqrtf(dx * dx + dy * dy);
    float d3d = sqrtf(dx * dx + dy * dy + dz * dz);
    if (d3d < 48.0f || d3d > 620.0f) return;

    /* Reject physically impossible non-explosive knockbacks (enemy rocket/grenade launch) */
    if (max_vz > 520.0f || dz > 165.0f) return;

    /* For PVS (non-POV), reject steady stair/ramp walking that never showed jump animation or ballistic arc */
    if (!is_pov && !saw_jump_frame && !(min_vz < -65.0f && (max_vz - min_vz) >= 190.0f))
        return;

    /* Find highest Z point & farthest 2D perpendicular bend point */
    float max_z = takeoff[2];
    float max_z_pos[3] = { takeoff[0], takeoff[1], takeoff[2] };
    float max_perp2d = 0.0f;
    float bend_pos[3] = { (takeoff[0] + land[0]) * 0.5f, (takeoff[1] + land[1]) * 0.5f, takeoff[2] + 32.0f };
    int have_bend = 0;
    for (int k = 0; k < n_samples; k++) {
        if (samples[k][2] > max_z) {
            max_z = samples[k][2];
            max_z_pos[0] = samples[k][0];
            max_z_pos[1] = samples[k][1];
            max_z_pos[2] = samples[k][2];
        }
        float d_a = sqrtf((samples[k][0] - takeoff[0]) * (samples[k][0] - takeoff[0]) +
                          (samples[k][1] - takeoff[1]) * (samples[k][1] - takeoff[1]));
        float d_b = sqrtf((samples[k][0] - land[0]) * (samples[k][0] - land[0]) +
                          (samples[k][1] - land[1]) * (samples[k][1] - land[1]));
        if (d_a >= 16.0f && d_b >= 16.0f) {
            float p2 = point_seg_perp2d(samples[k], takeoff, land);
            if (p2 > max_perp2d) {
                max_perp2d = p2;
                bend_pos[0] = samples[k][0];
                bend_pos[1] = samples[k][1];
                bend_pos[2] = samples[k][2];
                have_bend = 1;
            }
        }
    }
    if (land[2] > max_z) {
        max_z = land[2];
        max_z_pos[0] = land[0]; max_z_pos[1] = land[1]; max_z_pos[2] = land[2];
    }
    float peak_dz = max_z - takeoff[2];

    float bend_deg = 0.0f;
    if (d2d >= 36.0f) {
        float chord_yaw = vec_yaw_deg(dx, dy);
        float d1 = fabsf(angle_diff(launch_yaw, chord_yaw));
        bend_deg = d1;
        if (have_bend) {
            float ex = land[0] - bend_pos[0], ey = land[1] - bend_pos[1];
            if (ex * ex + ey * ey >= 20.0f * 20.0f) {
                float d2 = fabsf(angle_diff(launch_yaw, vec_yaw_deg(ex, ey)));
                if (d2 > bend_deg) bend_deg = d2;
            }
        }
    }

    int subtype = 0;
    if (is_double && (dz > 52.0f || peak_dz > 62.0f || (d2d > 210.0f && dz >= -32.0f))) {
        subtype = TRICK_DOUBLE;
    } else if ((max_perp2d >= 28.0f || bend_deg >= 50.0f) &&
               (d2d >= 44.0f || max_perp2d >= 28.0f) &&
               (launch_vz > 240.0f || peak_dz > 50.0f || dz > 32.0f || (d2d > 165.0f && dz >= -40.0f))) {
        subtype = TRICK_CURVED_RAMP;
    } else if ((launch_vz > 300.0f || max_vz > 305.0f || dz > 52.0f || peak_dz > 64.0f) && dz >= -48.0f) {
        subtype = TRICK_RAMP;
    } else if (d2d > 210.0f && dz >= -64.0f && (launch_spd >= 245.0f || (d2d / (float)fdt) >= 265.0f)) {
        subtype = TRICK_STRAFE;
    }

    if (!subtype) return;

    trick_arc_ev_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.player_idx = (int)(p - m->players);
    ev.subtype = subtype;
    ev.is_pov = is_pov;
    ev.runup[0] = runup[0]; ev.runup[1] = runup[1]; ev.runup[2] = runup[2];
    ev.takeoff[0] = takeoff[0]; ev.takeoff[1] = takeoff[1]; ev.takeoff[2] = takeoff[2];
    if (subtype == TRICK_DOUBLE) {
        ev.apex[0] = step_pos[0]; ev.apex[1] = step_pos[1]; ev.apex[2] = step_pos[2];
    } else if (subtype == TRICK_CURVED_RAMP && have_bend) {
        ev.apex[0] = bend_pos[0]; ev.apex[1] = bend_pos[1];
        float lift_z = takeoff[2] + peak_dz * 0.72f;
        ev.apex[2] = (bend_pos[2] > lift_z) ? bend_pos[2] : lift_z;
    } else {
        ev.apex[0] = max_z_pos[0]; ev.apex[1] = max_z_pos[1]; ev.apex[2] = max_z_pos[2];
    }
    ev.land[0] = land[0]; ev.land[1] = land[1]; ev.land[2] = land[2];
    ev.launch_yaw = launch_yaw;
    ev.launch_spd = launch_spd;
    ev.launch_vz = (max_vz > launch_vz) ? max_vz : launch_vz;
    ev.perp2d = max_perp2d;
    ev.bend_deg = bend_deg;
    ev.d2d = d2d;
    ev.dz = dz;
    ev.peak_dz = peak_dz;
    add_trick_arc(m, &ev);
}

static void flush_pending_arc(match_t *m, player_track_t *p, int is_pov) {
    kin_state_t *k = &p->kin;
    if (!k->has_pending) return;
    k->has_pending = 0;
    finalize_arc(
        m, p, is_pov, 0, k->pend_saw_jump_frame,
        k->pend_start_t, k->pend_land_t,
        k->pend_runup, k->pend_takeoff, k->pend_land, k->pend_land,
        k->pend_launch_yaw, k->pend_launch_spd, k->pend_launch_vz,
        k->pend_max_vz, k->pend_min_vz,
        k->pend_samples, k->pend_n
    );
}

static void kin_reset_arc(kin_state_t *k) {
    k->in_arc = 0;
    k->arc_is_double = 0;
    k->arc_n = 0;
    k->has_pending = 0;
    k->overspeed_streak = 0;
}

static void kin_update_player(
    match_t *m, player_track_t *p, double t,
    const float pos[3], const float exact_vel[3], int have_exact_vel,
    int on_ground_exact, int alive, int on_ladder, int is_jump_frame, int is_pov
) {
    kin_state_t *k = &p->kin;
    if (!alive || on_ladder) {
        if (k->has_pending) flush_pending_arc(m, p, is_pov);
        kin_reset_arc(k);
        k->init = 0;
        return;
    }

    if (!k->init) {
        k->init = 1;
        k->last_t = t;
        k->last_pos[0] = pos[0]; k->last_pos[1] = pos[1]; k->last_pos[2] = pos[2];
        k->last_vz = have_exact_vel ? exact_vel[2] : 0.0f;
        k->last_on_ground = have_exact_vel ? on_ground_exact : 1;
        return;
    }

    double dt = t - k->last_t;
    /* Sample POV at full rate (>= 0.02s); sample PVS at >= 0.045s (~20 Hz) to suppress 0.25u quantization */
    double min_dt = have_exact_vel ? 0.018 : 0.045;
    if (dt < min_dt) return;
    if (dt > 0.30) {
        if (k->has_pending) flush_pending_arc(m, p, is_pov);
        kin_reset_arc(k);
        k->last_t = t;
        k->last_pos[0] = pos[0]; k->last_pos[1] = pos[1]; k->last_pos[2] = pos[2];
        k->last_vz = have_exact_vel ? exact_vel[2] : 0.0f;
        k->last_on_ground = have_exact_vel ? on_ground_exact : 1;
        return;
    }

    float dx = pos[0] - k->last_pos[0];
    float dy = pos[1] - k->last_pos[1];
    float dz = pos[2] - k->last_pos[2];
    float step3d = sqrtf(dx * dx + dy * dy + dz * dz);
    if (step3d > 165.0f) {
        /* Teleport or respawn jump */
        if (k->has_pending) flush_pending_arc(m, p, is_pov);
        kin_reset_arc(k);
        k->last_t = t;
        k->last_pos[0] = pos[0]; k->last_pos[1] = pos[1]; k->last_pos[2] = pos[2];
        k->last_vz = have_exact_vel ? exact_vel[2] : 0.0f;
        k->last_on_ground = have_exact_vel ? on_ground_exact : 1;
        return;
    }

    float vx, vy, vz, launch_vz_est;
    if (have_exact_vel) {
        vx = exact_vel[0]; vy = exact_vel[1]; vz = exact_vel[2];
        launch_vz_est = vz;
    } else {
        vx = dx / (float)dt; vy = dy / (float)dt; vz = dz / (float)dt;
        /* Gravity midpoint correction for initial takeoff vertical velocity */
        launch_vz_est = (vz > 110.0f && dt <= 0.13) ? (vz + 400.0f * (float)dt) : vz;
    }
    float spd2d = sqrtf(vx * vx + vy * vy);
    float mov_yaw = (spd2d > 25.0f) ? vec_yaw_deg(vx, vy) : 0.0f;
    p->kin_samples++;
    p->kin_time += dt;

    /* Flush expired pending chain if > 0.36s elapsed since first landing */
    if (k->has_pending && !k->in_arc && (t - k->pend_land_t) > 0.36) {
        flush_pending_arc(m, p, is_pov);
    }

    /* Strafe/circle-jump overspeed bursts (> 315 u/s, < 900 u/s, 2 consecutive ticks, not rocket boost) */
    if (spd2d > 315.0f && spd2d < 900.0f &&
        ((t - k->last_explosive_t) > 0.50 || (t - k->last_explosive_t) < 0.0)) {
        k->overspeed_streak++;
        if (k->overspeed_streak >= 2 && (t - k->last_overspeed_t) >= 0.45) {
            add_overspeed(m, (int)(p - m->players), is_pov, pos, spd2d);
            k->last_overspeed_t = t;
        }
    } else {
        k->overspeed_streak = 0;
    }

    /* Ground / takeoff / landing classification */
    int on_ground;
    int launched = 0;
    int landed = 0;
    if (have_exact_vel) {
        on_ground = on_ground_exact;
        launched = (!k->in_arc && k->last_on_ground && !on_ground && vz > 125.0f);
        landed = (k->in_arc && on_ground && (t - k->arc_start_t) >= 0.08);
    } else {
        if (!k->in_arc) {
            /* In PVS, require Kingpin jump animation (FRAME_jump_01..07) OR genuine jump-impulse jump in vz
             * (walking onto a 45 deg ramp gives vz <= 212 without jump frame; pressing Jump adds +270!) */
            launched = ((is_jump_frame && launch_vz_est > 145.0f && (launch_vz_est - k->last_vz) >= 85.0f) ||
                        (launch_vz_est >= 245.0f && (launch_vz_est - k->last_vz) >= 145.0f));
            on_ground = (!launched && !is_jump_frame);
        } else {
            double age = t - k->arc_start_t;
            landed = (age >= 0.12 &&
                      ((!is_jump_frame && fabsf(vz) < 42.0f) ||
                       (vz > -28.0f && k->last_vz < -85.0f) ||
                       age > 2.1));
            on_ground = landed;
        }
    }

    /* Update grounded run-up ring buffer */
    if (on_ground && !k->in_arc) {
        runup_pt_t *rp = &k->ring[k->ring_head];
        rp->t = t;
        rp->pos[0] = pos[0]; rp->pos[1] = pos[1]; rp->pos[2] = pos[2];
        rp->spd2d = spd2d;
        rp->yaw = mov_yaw;
        k->ring_head = (k->ring_head + 1) % RUNUP_RING_LEN;
        if (k->ring_count < RUNUP_RING_LEN) k->ring_count++;
    }

    /* Start new arc (or chain into two-tap double-jump!) */
    if (launched) {
        float tpos[3] = { k->last_pos[0], k->last_pos[1], k->last_pos[2] };
        if (k->has_pending && (t - k->pend_land_t) <= 0.36 && (t - k->pend_start_t) <= 0.85) {
            /* Chain two-tap double-jump! */
            k->has_pending = 0;
            k->in_arc = 1;
            k->arc_is_double = 1;
            k->arc_saw_jump_frame = k->pend_saw_jump_frame || is_jump_frame;
            k->arc_start_t = k->pend_start_t;
            memcpy(k->arc_runup, k->pend_runup, sizeof(k->arc_runup));
            memcpy(k->arc_takeoff, k->pend_takeoff, sizeof(k->arc_takeoff));
            memcpy(k->arc_step_pos, k->pend_land, sizeof(k->arc_step_pos));
            k->arc_launch_yaw = k->pend_launch_yaw;
            k->arc_launch_spd = (spd2d > k->pend_launch_spd) ? spd2d : k->pend_launch_spd;
            k->arc_launch_vz = k->pend_launch_vz;
            k->arc_max_vz = (launch_vz_est > k->pend_max_vz) ? launch_vz_est : k->pend_max_vz;
            k->arc_min_vz = k->pend_min_vz;
            k->arc_n = k->pend_n;
            memcpy(k->arc_samples, k->pend_samples, (size_t)k->pend_n * sizeof(float[3]));
        } else {
            if (k->has_pending) flush_pending_arc(m, p, is_pov);
            k->in_arc = 1;
            k->arc_is_double = 0;
            k->arc_saw_jump_frame = is_jump_frame;
            k->arc_start_t = k->last_t;
            k->arc_takeoff[0] = tpos[0]; k->arc_takeoff[1] = tpos[1]; k->arc_takeoff[2] = tpos[2];
            k->arc_step_pos[0] = tpos[0]; k->arc_step_pos[1] = tpos[1]; k->arc_step_pos[2] = tpos[2];
            k->arc_launch_yaw = mov_yaw;
            k->arc_launch_spd = spd2d;
            k->arc_launch_vz = launch_vz_est;
            k->arc_max_vz = launch_vz_est;
            k->arc_min_vz = vz;
            pick_runup_pos(k, tpos, mov_yaw, k->last_t, k->arc_runup);
            k->arc_n = 0;
        }
        if (k->arc_n < ARC_MAX_SAMPLES) {
            k->arc_samples[k->arc_n][0] = pos[0];
            k->arc_samples[k->arc_n][1] = pos[1];
            k->arc_samples[k->arc_n][2] = pos[2];
            k->arc_n++;
        }
    } else if (k->in_arc && !landed) {
        if (is_jump_frame) k->arc_saw_jump_frame = 1;
        if (launch_vz_est > k->arc_max_vz && (t - k->arc_start_t) <= 0.20) k->arc_max_vz = launch_vz_est;
        if (vz < k->arc_min_vz) k->arc_min_vz = vz;
        if (k->arc_n < ARC_MAX_SAMPLES) {
            k->arc_samples[k->arc_n][0] = pos[0];
            k->arc_samples[k->arc_n][1] = pos[1];
            k->arc_samples[k->arc_n][2] = pos[2];
            k->arc_n++;
        }
        if ((t - k->arc_start_t) > 2.5) {
            k->in_arc = 0;
        }
    } else if (k->in_arc && landed) {
        k->in_arc = 0;
        double fdt = t - k->arc_start_t;
        if (!k->arc_is_double && fdt <= 0.72) {
            /* Hold briefly in pending buffer in case the player immediately double-jumps off this lip! */
            k->has_pending = 1;
            k->pend_saw_jump_frame = k->arc_saw_jump_frame;
            k->pend_start_t = k->arc_start_t;
            k->pend_land_t = t;
            memcpy(k->pend_runup, k->arc_runup, sizeof(k->pend_runup));
            memcpy(k->pend_takeoff, k->arc_takeoff, sizeof(k->pend_takeoff));
            k->pend_land[0] = pos[0]; k->pend_land[1] = pos[1]; k->pend_land[2] = pos[2];
            k->pend_launch_yaw = k->arc_launch_yaw;
            k->pend_launch_spd = k->arc_launch_spd;
            k->pend_launch_vz = k->arc_launch_vz;
            k->pend_max_vz = k->arc_max_vz;
            k->pend_min_vz = k->arc_min_vz;
            k->pend_n = k->arc_n;
            memcpy(k->pend_samples, k->arc_samples, (size_t)k->arc_n * sizeof(float[3]));
        } else {
            finalize_arc(
                m, p, is_pov, k->arc_is_double, k->arc_saw_jump_frame,
                k->arc_start_t, t,
                k->arc_runup, k->arc_takeoff, k->arc_step_pos, pos,
                k->arc_launch_yaw, k->arc_launch_spd, k->arc_launch_vz,
                k->arc_max_vz, k->arc_min_vz,
                k->arc_samples, k->arc_n
            );
        }
    }

    k->last_t = t;
    k->last_pos[0] = pos[0]; k->last_pos[1] = pos[1]; k->last_pos[2] = pos[2];
    k->last_vz = vz;
    k->last_on_ground = on_ground;
}

static void emit_match(FILE *out) {
    match_t *m = &g_match;
    double dur = 0.0;
    const char *mode = "deathmatch";
    const char *pov_name = "";
    int i, j, w;

    if (!g_in_match) return;
    g_in_match = 0;

    for (i = 0; i < m->num_players; i++) {
        if (m->players[i].kin.has_pending) {
            int is_p = (m->playernum >= 0 && m->playernum < MAX_CLIENTS &&
                        m->slot_active[m->playernum] &&
                        strcmp(m->slot_name[m->playernum], m->players[i].name) == 0);
            flush_pending_arc(m, &m->players[i], is_p);
        }
    }

    if (m->first_frame >= 0 && m->last_frame >= m->first_frame)
        dur = (m->last_frame - m->first_frame) * m->snap_dt;
    if (m->playernum >= 0 && m->playernum < MAX_CLIENTS && m->slot_active[m->playernum])
        pov_name = m->slot_name[m->playernum];

    /* Classify mode */
    if (m->is_crash) {
        if (strncmp(m->mapname, "bom_", 4) == 0) {
            mode = "crash_bomb";
        } else if (strncmp(m->mapname, "vip_", 4) == 0) {
            mode = "crash_vip";
        } else {
            mode = "crash_dm";
            for (i = 0; i < m->num_prints; i++) {
                if (strstr(m->prints[i].text, "has the bomb") || strstr(m->prints[i].text, "BOMB Has Been")) {
                    mode = "crash_bomb";
                    break;
                }
                if (strstr(m->prints[i].text, "is the VIP") || strstr(m->prints[i].text, "VIP Escaped") || strstr(m->prints[i].text, "VIP Was Killed")) {
                    mode = "crash_vip";
                    break;
                }
            }
        }
    } else if (strstr(m->statusbar, "bagcash") || strstr(m->statusbar, "CA$H") || strstr(m->statusbar, "ca$h")) {
        mode = "bagman";
    } else if (m->has_hook_sound || strstr(m->gamedir, "hitmen")) {
        mode = "hitmen";
    } else {
        for (i = 0; i < m->num_prints; i++) {
            if (strstr(m->prints[i].text, " deposited $") || strstr(m->prints[i].text, " stole $")) {
                mode = "bagman";
                break;
            }
        }
    }

    if (g_match_idx++ > 0) fputs(",\n", out);
    fputs("{\n", out);
    fputs("  \"map\": ", out); json_escape(out, m->mapname);
    fputs(", \"gamedir\": ", out); json_escape(out, m->gamedir);
    fputs(", \"mode\": ", out); json_escape(out, mode);
    fprintf(out, ", \"fps\": %d, \"duration\": %.2f, \"frames\": %d, \"errors\": %d, \"z_mean\": %.1f, \"spot\": [%.3f, %d, %.3f, %d], \"pov\": ",
            m->fps, dur, m->frames_parsed, m->parse_errors,
            (m->all_z_n > 0) ? (m->all_z_sum / (double)m->all_z_n) : 0.0,
            m->spot_stat_sum, m->spot_stat_n, m->spot_mov_sum, m->spot_mov_n);
    json_escape(out, pov_name);
    fprintf(out, ",\n  \"pov_kin\": {\"samples\": %d, \"speed_sum\": %.1f, \"yaw_sum\": %.1f, \"yaw_n\": %d, \"yaw_fast\": %.0f, \"pitch_abs_sum\": %.1f, \"duck\": %d, \"combat_samples\": %d, \"duck_combat\": %d, \"duck_taps\": %d, \"air\": %d, \"jumps\": %d, \"strafe_rev\": %d, \"low_hp_fight\": %d, \"low_hp_retreat\": %d, \"cash_fire_sum\": %.1f, \"cash_fire_n\": %d},\n",
            m->pov_samples, m->pov_speed_sum, m->pov_yaw_rate_sum, m->pov_yaw_rate_n,
            m->pov_yaw_fast_n, m->pov_pitch_abs_sum, m->pov_duck_frames,
            m->pov_combat_samples, m->pov_duck_combat, m->pov_duck_taps,
            m->pov_air_frames, m->pov_jump_events, m->pov_strafe_reversals,
            m->pov_low_hp_fight, m->pov_low_hp_retreat,
            m->pov_cash_fire_sum, m->pov_cash_fire_n);

    fputs("  \"players\": [\n", out);
    for (i = 0; i < m->num_players; i++) {
        player_track_t *p = &m->players[i];
        if (i > 0) fputs(",\n", out);
        fputs("    {\"name\": ", out); json_escape(out, p->name);
        fputs(", \"skins\": [", out);
        for (j = 0; j < p->num_skins; j++) {
            if (j > 0) fputs(", ", out);
            json_escape(out, p->skins[j]);
        }
        fprintf(out, "], \"samples\": %d, \"kin_samples\": %d, \"kin_time\": %.2f, \"duck\": %d, \"combat_samples\": %d, \"duck_combat\": %d, \"duck_taps\": %d, \"air\": %d, \"jumps\": %d, \"voice_taunts\": %d, \"speed_sum\": %.1f, \"speed_n\": %d, \"z_sum\": %.1f, \"z_n\": %d, \"burst_short\": %d, \"burst_med\": %d, \"flashes\": {",
                p->samples, p->kin_samples, p->kin_time, p->duck_samples, p->combat_samples, p->duck_combat_samples, p->duck_taps,
                p->air_samples, p->jump_count, p->voice_taunts,
                p->speed_sum, p->speed_n, p->z_sum, p->z_n, p->burst_short_n, p->burst_med_n);
        int first_w = 1;
        for (w = 1; w < W_MAX; w++) {
            if (p->flashes[w] > 0) {
                if (!first_w) fputs(", ", out);
                first_w = 0;
                fprintf(out, "\"%s\": %d", W_NAMES[w], p->flashes[w]);
            }
        }
        fputs("}, \"dists\": {", out);
        first_w = 1;
        for (w = 1; w < W_MAX; w++) {
            if (p->engage_dist_n[w] > 0) {
                if (!first_w) fputs(", ", out);
                first_w = 0;
                fprintf(out, "\"%s\": [%.1f, %d]", W_NAMES[w], p->engage_dist_sum[w], p->engage_dist_n[w]);
            }
        }
        fputs("}, \"zones\": [", out);
        /* Sort top 16 3D zones inline */
        for (j = 0; j < p->num_zones; j++) {
            int k;
            for (k = j + 1; k < p->num_zones; k++) {
                if (p->zones[k].count > p->zones[j].count) {
                    zone_cell_t tmp = p->zones[j];
                    p->zones[j] = p->zones[k];
                    p->zones[k] = tmp;
                }
            }
        }
        int nz = p->num_zones < 16 ? p->num_zones : 16;
        for (j = 0; j < nz; j++) {
            if (j > 0) fputs(", ", out);
            fprintf(out, "[%d, %d, %d, %d]", p->zones[j].cx, p->zones[j].cy, p->zones[j].cz, p->zones[j].count);
        }
        if (m->is_crash) {
            fputs("], \"cr_flashes\": {", out);
            first_w = 1;
            for (w = 1; w < CR_W_MAX; w++) {
                if (p->cr_flashes[w] > 0) {
                    if (!first_w) fputs(", ", out);
                    first_w = 0;
                    fprintf(out, "\"%s\": %d", CR_W_NAMES[w], p->cr_flashes[w]);
                }
            }
            fputs("}, \"cr_dists\": {", out);
            first_w = 1;
            for (w = 1; w < CR_W_MAX; w++) {
                if (p->cr_dist_n[w] > 0) {
                    if (!first_w) fputs(", ", out);
                    first_w = 0;
                    fprintf(out, "\"%s\": [%.1f, %d]", CR_W_NAMES[w], p->cr_dist_sum[w], p->cr_dist_n[w]);
                }
            }
            fprintf(out, "}, \"cr_defuse_starts\": %d, \"vip_kin\": [%d, %.1f, %d, %d, %d, %d, %.1f, %d]}",
                    p->cr_defuse_starts, p->vip_samples, p->vip_speed_sum, p->vip_speed_n,
                    p->vip_duck, p->vip_combat_samples, p->vip_deagle_flashes,
                    p->vip_escort_dist_sum, p->vip_escort_dist_n);
        } else {
            fputs("]}", out);
        }
    }
    fputs("\n  ],\n  \"trick_arcs\": [\n", out);
    for (i = 0; i < m->num_trick_arcs; i++) {
        const trick_arc_ev_t *a = &m->trick_arcs[i];
        if (i > 0) fputs(",\n", out);
        fprintf(out,
                "    [%d, \"%s\", %d, [%.1f,%.1f,%.1f], [%.1f,%.1f,%.1f], [%.1f,%.1f,%.1f], [%.1f,%.1f,%.1f], %.1f, %.1f, %.1f, %.1f, %.1f, %.1f, %.1f]",
                a->player_idx, TRICK_NAMES[a->subtype], a->is_pov,
                a->runup[0], a->runup[1], a->runup[2],
                a->takeoff[0], a->takeoff[1], a->takeoff[2],
                a->apex[0], a->apex[1], a->apex[2],
                a->land[0], a->land[1], a->land[2],
                a->launch_yaw, a->launch_spd, a->launch_vz,
                a->perp2d, a->bend_deg, a->d2d, a->dz);
    }
    fputs("\n  ],\n  \"overspeeds\": [\n", out);
    for (i = 0; i < m->num_overspeeds; i++) {
        const overspeed_ev_t *os = &m->overspeeds[i];
        if (i > 0) fputs(",\n", out);
        fprintf(out, "    [%d, %d, %.1f, %.1f, %.1f, %.1f]",
                os->player_idx, os->is_pov, os->pos[0], os->pos[1], os->pos[2], os->spd);
    }
    fputs("\n  ],\n  \"prints\": [\n", out);
    for (i = 0; i < m->num_prints; i++) {
        if (i > 0) fputs(",\n", out);
        fprintf(out, "    [%.2f, %d, ", m->prints[i].t, m->prints[i].level);
        json_escape(out, m->prints[i].text);
        fputc(']', out);
    }
    fputs("\n  ]\n}", out);

    free(m->prints);
    m->prints = NULL;
    m->num_prints = 0;
    m->cap_prints = 0;
    free(m->trick_arcs);
    m->trick_arcs = NULL;
    m->num_trick_arcs = 0;
    m->cap_trick_arcs = 0;
    free(m->overspeeds);
    m->overspeeds = NULL;
    m->num_overspeeds = 0;
    m->cap_overspeeds = 0;
}

static void start_match(void) {
    memset(&g_match, 0, sizeof(g_match));
    g_match.fps = g_session_fps;
    g_match.defuse_sound_idx = -1;
    g_match.playernum = -1;
    g_match.first_frame = -1;
    g_match.last_frame = -1;
    g_match.snap_dt = 1.0 / (double)g_session_fps;
    g_in_match = 1;
    g_refresh_prepped = 0;
    memset(g_baselines, 0, sizeof(g_baselines));
    memset(g_ring, 0, sizeof(g_ring));
    memset(&g_cur_frame, 0, sizeof(g_cur_frame));
    g_prev_pov_t = -1.0;
    g_prev_pov_yaw = 0.0f;
    g_prev_pov_side = 0.0f;
    g_prev_pov_ground = 1;
    g_prev_pov_duck = 0;
    g_last_pov_fire_t = -99.0;
    for (int s = 0; s < MAX_CLIENTS; s++) {
        g_match.slot_last_vis_t[s] = -99.0;
        g_match.slot_appear_t[s] = -99.0;
    }
}

static int parse_entity_bits(reader_t *r, uint32_t *bits_out) {
    uint32_t total = (uint32_t)r_byte(r);
    if ((int)total < 0) { *bits_out = 0; return 0; }
    if (total & U_MOREBITS1) total |= ((uint32_t)r_byte(r)) << 8;
    if (total & U_MOREBITS2) total |= ((uint32_t)r_byte(r)) << 16;
    if (total & U_MOREBITS3) total |= ((uint32_t)r_byte(r)) << 24;
    *bits_out = total;
    return (total & U_NUMBER16) ? (int)r_ushort(r) : r_byte(r);
}

static void parse_delta_entity(reader_t *r, const ent_t *from, ent_t *to, int num, uint32_t bits) {
    int i, j;
    *to = *from;
    to->number = num;

    if (bits & U_MODEL) (void)r_byte(r);
    if (bits & U_NUMPARTS) (void)r_byte(r);
    if (bits & U_MODELPARTS) {
        uint8_t pm = (uint8_t)r_byte(r);
        for (i = 0; i < MAX_MODEL_PARTS; i++) {
            if (!(pm & (1u << i))) continue;
            uint8_t sm = (uint8_t)r_byte(r);
            if (sm & 1) (void)r_byte(r);
            if (sm & 2) (void)r_byte(r);
            if (sm & 4) {
                uint8_t skm = (uint8_t)r_byte(r);
                for (j = 0; j < MAX_MODELPART_OBJECTS; j++) {
                    if (skm & (1u << j)) (void)r_byte(r);
                }
            }
        }
    }
    if (bits & U_MODEL3) (void)r_byte(r);
    if (bits & U_FRAME8) to->frame = r_byte(r);
    if (bits & U_FRAME16) to->frame = r_short(r);

    if ((bits & U_SKIN8) && (bits & U_SKIN16)) (void)r_long(r);
    else if (bits & U_SKIN8) (void)r_byte(r);
    else if (bits & U_SKIN16) (void)r_short(r);

    if ((bits & (U_EFFECTS8 | U_EFFECTS16)) == (U_EFFECTS8 | U_EFFECTS16)) (void)r_long(r);
    else if (bits & U_EFFECTS8) (void)r_byte(r);
    else if (bits & U_EFFECTS16) (void)r_short(r);

    if ((bits & (U_RENDERFX8 | U_RENDERFX16)) == (U_RENDERFX8 | U_RENDERFX16)) { (void)r_long(r); (void)r_long(r); }
    else if (bits & U_RENDERFX8) { (void)r_byte(r); (void)r_byte(r); }
    else if (bits & U_RENDERFX16) { (void)r_short(r); (void)r_short(r); }

    if (bits & U_ORIGIN_BYTE) {
        if (bits & U_ORIGIN1) to->origin[0] = from->origin[0] + (r_byte(r) - 128) * 0.25f;
        if (bits & U_ORIGIN2) to->origin[1] = from->origin[1] + (r_byte(r) - 128) * 0.25f;
        if (bits & U_ORIGIN3) to->origin[2] = from->origin[2] + (r_byte(r) - 128) * 0.25f;
    } else {
        if (bits & U_ORIGIN1) to->origin[0] = r_coord(r);
        if (bits & U_ORIGIN2) to->origin[1] = r_coord(r);
        if (bits & U_ORIGIN3) to->origin[2] = r_coord(r);
    }

    if (bits & U_ANGLE1) to->angles[0] = r_angle(r);
    if (bits & U_ANGLE2) to->angles[1] = r_angle(r);
    if (bits & U_ANGLE3) to->angles[2] = r_angle(r);

    if (bits & U_OLDORIGIN) r_skip(r, 6);
    if (bits & U_SOUND) (void)r_byte(r);
    if (bits & U_SOUND16) (void)r_ushort(r);
    if (bits & U_EVENT) (void)r_byte(r);
    if (bits & U_SOLID) (void)r_short(r);
    if (bits & U_SCALE) (void)r_byte(r);
    if (bits & U_MODELLIGHTING) (void)r_long(r);
}

static void parse_playerstate(reader_t *r, const ps_t *old_ps, ps_t *ps) {
    uint16_t flags;
    uint32_t statbits;
    int i, j;

    if (old_ps) *ps = *old_ps;
    else memset(ps, 0, sizeof(*ps));

    flags = r_ushort(r);
    if (flags & PS_M_TYPE) ps->pm_type = r_byte(r);
    if (flags & PS_M_ORIGIN) {
        ps->origin[0] = r_short(r) * 0.125f;
        ps->origin[1] = r_short(r) * 0.125f;
        ps->origin[2] = r_short(r) * 0.125f;
    }
    if (flags & PS_M_VELOCITY) {
        ps->velocity[0] = r_short(r) * 0.125f;
        ps->velocity[1] = r_short(r) * 0.125f;
        ps->velocity[2] = r_short(r) * 0.125f;
    }
    if (flags & PS_M_TIME) (void)r_byte(r);
    if (flags & PS_M_FLAGS) ps->pm_flags = r_byte(r);
    if (flags & PS_M_GRAVITY) (void)r_short(r);
    if (flags & PS_M_DELTA_ANGLES) r_skip(r, 6);

    if (flags & PS_VIEWOFFSET) r_skip(r, 4); /* 2 chars + 1 angle16 */
    if (flags & PS_VIEWANGLES) {
        ps->viewangles[0] = r_angle16(r);
        ps->viewangles[1] = r_angle16(r);
        ps->viewangles[2] = r_angle16(r);
    }
    if (flags & PS_KICKANGLES) r_skip(r, 3);
    if (flags & PS_WEAPONINDEX) {
        (void)r_byte(r);
        uint8_t pb = (uint8_t)r_byte(r);
        for (i = 0; i < MAX_MODEL_PARTS; i++) {
            if (!(pb & (1u << i))) continue;
            uint8_t sb = (uint8_t)r_byte(r);
            if (sb & 1) (void)r_byte(r);
            if (sb & 2) (void)r_byte(r);
            if (sb & 4) {
                uint8_t ob = (uint8_t)r_byte(r);
                for (j = 0; j < MAX_MODELPART_OBJECTS; j++) {
                    if (ob & (1u << j)) (void)r_byte(r);
                }
            }
        }
    }
    if (flags & PS_WEAPONFRAME) r_skip(r, 7);
    if (flags & PS_BLEND) r_skip(r, 4);
    if (flags & PS_FOV) (void)r_byte(r);
    if (flags & PS_RDFLAGS) (void)r_byte(r);

    statbits = r_ulong(r);
    for (i = 0; i < MAX_STATS; i++) {
        if (statbits & (1u << i))
            ps->stats[i] = r_short(r);
    }
}

static void parse_packet_entities(reader_t *r, const frame_t *oldf, frame_t *newf) {
    int old_idx = 0;
    int old_n = oldf ? oldf->num_ents : 0;
    int oldnum = (old_idx < old_n) ? oldf->ents[old_idx].number : 0x7FFFFFFF;
    static const ent_t zero_ent = {0};

    newf->num_ents = 0;
    while (r_rem(r) > 0) {
        uint32_t bits = 0;
        int newnum = parse_entity_bits(r, &bits);
        if (newnum <= 0 || newnum >= MAX_EDICTS) break;

        while (oldnum < newnum) {
            if (newf->num_ents < MAX_EDICTS)
                newf->ents[newf->num_ents++] = oldf->ents[old_idx];
            old_idx++;
            oldnum = (old_idx < old_n) ? oldf->ents[old_idx].number : 0x7FFFFFFF;
        }
        if (bits & U_REMOVE) {
            if (oldnum == newnum) {
                old_idx++;
                oldnum = (old_idx < old_n) ? oldf->ents[old_idx].number : 0x7FFFFFFF;
            }
            continue;
        }
        if (oldnum == newnum) {
            ent_t tmp;
            parse_delta_entity(r, &oldf->ents[old_idx], &tmp, newnum, bits);
            if (newf->num_ents < MAX_EDICTS)
                newf->ents[newf->num_ents++] = tmp;
            old_idx++;
            oldnum = (old_idx < old_n) ? oldf->ents[old_idx].number : 0x7FFFFFFF;
        } else {
            ent_t tmp;
            const ent_t *base = (newnum < MAX_EDICTS) ? &g_baselines[newnum] : &zero_ent;
            parse_delta_entity(r, base, &tmp, newnum, bits);
            if (newf->num_ents < MAX_EDICTS)
                newf->ents[newf->num_ents++] = tmp;
        }
    }
    while (old_idx < old_n) {
        if (newf->num_ents < MAX_EDICTS)
            newf->ents[newf->num_ents++] = oldf->ents[old_idx];
        old_idx++;
    }
}

static const ent_t *find_ent_in_frame(const frame_t *f, int num) {
    /* ents are sorted by number! binary search */
    int lo = 0, hi = f->num_ents - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        int n = f->ents[mid].number;
        if (n == num) return &f->ents[mid];
        if (n < num) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

static float view_angle_deg_to(const ps_t *ps, const float target[3], float *dist_out) {
    float dx = target[0] - ps->origin[0];
    float dy = target[1] - ps->origin[1];
    float dz = target[2] - ps->origin[2];
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);
    if (dist_out) *dist_out = dist;
    if (dist < 1.0f) return 0.0f;
    float p_rad = -ps->viewangles[0] * (3.14159265f / 180.0f);
    float y_rad = ps->viewangles[1] * (3.14159265f / 180.0f);
    float cp = cosf(p_rad);
    float fx = cp * cosf(y_rad);
    float fy = cp * sinf(y_rad);
    float fz = sinf(p_rad);
    float dot = (dx * fx + dy * fy + dz * fz) / dist;
    if (dot > 1.0f) dot = 1.0f;
    if (dot < -1.0f) dot = -1.0f;
    return acosf(dot) * (180.0f / 3.14159265f);
}

static void sample_frame(match_t *m, const frame_t *f) {
    int i;
    int pov_alive = (f->ps.pm_type == 0 && f->ps.stats[STAT_HEALTH] > 0);
    int pov_duck = (f->ps.pm_flags & PMF_DUCKED) != 0;
    int pov_in_combat = (m->cur_time - g_last_pov_fire_t) <= 0.65;

    /* Catch rapid firefight crouch-taps at full frame rate (up to 40 Hz)! */
    if (pov_alive) {
        if (!g_prev_pov_duck && pov_duck && pov_in_combat)
            m->pov_duck_taps++;
        g_prev_pov_duck = pov_duck;
    } else {
        g_prev_pov_duck = 0;
    }

    /* Full-rate POV movement-tech & trick-jump arc tracking */
    if (m->playernum >= 0 && m->playernum < MAX_CLIENTS && m->slot_active[m->playernum]) {
        player_track_t *pp = find_or_add_player(m, m->slot_name[m->playernum]);
        if (pp) {
            int on_g = (f->ps.pm_flags & PMF_ON_GROUND) != 0;
            kin_update_player(m, pp, m->cur_time, f->ps.origin, f->ps.velocity, 1, on_g, pov_alive, 0, !on_g, 1);
        }
    }

    /* POV telemetry at ~10 Hz */
    double dt_pov = m->cur_time - g_prev_pov_t;
    if (dt_pov >= 0.08 || g_prev_pov_t < 0.0) {
        int hp = f->ps.stats[STAT_HEALTH];
        if (pov_alive) {
            float vx = f->ps.velocity[0], vy = f->ps.velocity[1], vz = f->ps.velocity[2];
            float spd = sqrtf(vx * vx + vy * vy);
            float pitch = f->ps.viewangles[0];
            float yaw = f->ps.viewangles[1];
            int on_ground = (f->ps.pm_flags & PMF_ON_GROUND) != 0;

            m->pov_samples++;
            m->pov_speed_sum += spd;
            m->pov_pitch_abs_sum += fabsf(pitch);

            if (g_prev_pov_t >= 0.0 && dt_pov >= 0.02 && dt_pov <= 0.5) {
                float dyaw = fabsf(angle_diff(yaw, g_prev_pov_yaw)) / (float)dt_pov;
                if (dyaw < 1200.0f) {
                    m->pov_yaw_rate_sum += dyaw;
                    m->pov_yaw_rate_n++;
                    if (dyaw > 180.0f) m->pov_yaw_fast_n += 1.0;
                }
                float rad = yaw * (3.14159265f / 180.0f);
                float side = vx * sinf(rad) - vy * cosf(rad);
                if (fabsf(side) > 80.0f && fabsf(g_prev_pov_side) > 80.0f && (side * g_prev_pov_side) < 0.0f)
                    m->pov_strafe_reversals++;
                if (fabsf(side) > 50.0f)
                    g_prev_pov_side = side;
            }
            if (pov_duck) m->pov_duck_frames++;
            if (pov_in_combat) {
                m->pov_combat_samples++;
                if (pov_duck) m->pov_duck_combat++;
            }
            if (!on_ground) m->pov_air_frames++;
            if (g_prev_pov_ground && !on_ground && vz > 140.0f) m->pov_jump_events++;
            g_prev_pov_ground = on_ground;
            if (hp < 45) {
                if ((m->cur_time - g_last_pov_fire_t) < 0.6) m->pov_low_hp_fight++;
                else m->pov_low_hp_retreat++;
            }
            if (m->playernum >= 0 && m->playernum < MAX_CLIENTS && m->slot_active[m->playernum]) {
                player_track_t *pp = find_or_add_player(m, m->slot_name[m->playernum]);
                if (pp) {
                    add_zone_hit(pp, f->ps.origin[0], f->ps.origin[1], f->ps.origin[2]);
                    pp->z_sum += f->ps.origin[2];
                    pp->z_n++;
                    m->all_z_sum += f->ps.origin[2];
                    m->all_z_n++;
                    if (m->is_crash && m->slot_is_vip[m->playernum]) {
                        pp->vip_samples++;
                        if (spd < 650.0f) {
                            pp->vip_speed_sum += spd;
                            pp->vip_speed_n++;
                        }
                        if (pov_duck) pp->vip_duck++;
                        if (pov_in_combat) pp->vip_combat_samples++;
                        float best_ed = 99999.0f;
                        for (int k = 0; k < f->num_ents; k++) {
                            int oen = f->ents[k].number;
                            if (oen < 1 || oen > MAX_CLIENTS) break;
                            int oslot = oen - 1;
                            if (oslot == m->playernum || !m->slot_active[oslot] || m->slot_cr_team[oslot] != 1) continue;
                            float edx = f->ents[k].origin[0] - f->ps.origin[0];
                            float edy = f->ents[k].origin[1] - f->ps.origin[1];
                            float edz = f->ents[k].origin[2] - f->ps.origin[2];
                            float ed = sqrtf(edx * edx + edy * edy + edz * edz);
                            if (ed > 12.0f && ed < best_ed) best_ed = ed;
                        }
                        if (best_ed < 2400.0f) {
                            pp->vip_escort_dist_sum += best_ed;
                            pp->vip_escort_dist_n++;
                        }
                    }
                }
            }
            g_prev_pov_yaw = yaw;
        }
        g_prev_pov_t = m->cur_time;
    }

    /* PVS visible players (ents 1..MAX_CLIENTS) */
    for (i = 0; i < f->num_ents; i++) {
        int en = f->ents[i].number;
        if (en < 1 || en > MAX_CLIENTS) break; /* ents are sorted by number! */
        int slot = en - 1;
        if (slot == m->playernum || !m->slot_active[slot]) continue;
        player_track_t *p = find_or_add_player(m, m->slot_name[slot]);
        if (!p) continue;

        /* Kingpin actual crouch frames (m_player.h: 307..373, excluding crouch death 374..385) */
        int fr = f->ents[i].frame;
        int is_duck = (fr >= 307 && fr <= 373);
        int is_duck_shoot = ((fr >= 334 && fr <= 339) || (fr >= 363 && fr <= 367));
        int in_combat = ((m->cur_time - p->last_flash_t) <= 0.65 || is_duck_shoot);

        /* Track rapid crouch-taps at full frame rate */
        if (!p->was_duck && is_duck && in_combat)
            p->duck_taps++;
        p->was_duck = is_duck;

        /* Full-rate (~20 Hz) PVS movement-tech & trick-jump arc tracking */
        {
            int pvs_alive = (fr < 231 || (fr >= 307 && fr <= 373));
            int pvs_ladder = (fr >= 222 && fr <= 230);
            int pvs_jump_fr = (fr >= 215 && fr <= 221);
            kin_update_player(m, p, m->cur_time, f->ents[i].origin, NULL, 0, 0, pvs_alive, pvs_ladder, pvs_jump_fr, 0);
        }

        /* Track fresh target visual appearances in POV view cone for empirical spotting-latency check */
        if (pov_alive && fr < 231) { /* alive standing/running/jump/climb/crouch; ignore death frames 231..306, 374..385 */
            float dist = 0.0f;
            float ang = view_angle_deg_to(&f->ps, f->ents[i].origin, &dist);
            if (dist >= 320.0f && dist <= 1600.0f && ang <= 38.0f) {
                if ((m->cur_time - m->slot_last_vis_t[slot]) >= 2.0) {
                    int quiet_stat = (is_duck || (p->speed_n > 0 && p->last_spd < 45.0f)) &&
                                     ((m->cur_time - p->last_flash_t) > 1.0);
                    int active_mov = ((p->speed_n > 0 && p->last_spd > 130.0f) ||
                                      ((m->cur_time - p->last_flash_t) <= 0.8));
                    m->slot_appear_t[slot] = m->cur_time;
                    m->slot_appear_kind[slot] = quiet_stat ? 1 : (active_mov ? 2 : 0);
                    m->slot_scored[slot] = 0;
                }
                m->slot_last_vis_t[slot] = m->cur_time;
            }
        } else if (pov_alive && is_duck) {
            float dist = 0.0f;
            float ang = view_angle_deg_to(&f->ps, f->ents[i].origin, &dist);
            if (dist >= 320.0f && dist <= 1600.0f && ang <= 38.0f) {
                if ((m->cur_time - m->slot_last_vis_t[slot]) >= 2.0) {
                    int quiet_stat = ((m->cur_time - p->last_flash_t) > 1.0) && !is_duck_shoot;
                    m->slot_appear_t[slot] = m->cur_time;
                    m->slot_appear_kind[slot] = quiet_stat ? 1 : 2;
                    m->slot_scored[slot] = 0;
                }
                m->slot_last_vis_t[slot] = m->cur_time;
            }
        }

        double dt = m->cur_time - p->last_t;
        if (dt < 0.18) continue;

        p->samples++;
        add_zone_hit(p, f->ents[i].origin[0], f->ents[i].origin[1], f->ents[i].origin[2]);
        p->z_sum += f->ents[i].origin[2];
        p->z_n++;
        m->all_z_sum += f->ents[i].origin[2];
        m->all_z_n++;

        if (p->has_last_pos && dt >= 0.15 && dt <= 0.6) {
            float dx = f->ents[i].origin[0] - p->last_pos[0];
            float dy = f->ents[i].origin[1] - p->last_pos[1];
            float dz = f->ents[i].origin[2] - p->last_pos[2];
            float spd = sqrtf(dx * dx + dy * dy) / (float)dt;
            float vz = dz / (float)dt;
            if (spd < 650.0f) {
                p->speed_sum += spd;
                p->speed_n++;
                p->last_spd = spd;
            }
            if (vz > 110.0f && p->last_vz <= 40.0f) p->jump_count++;
            if (fabsf(vz) > 70.0f) p->air_samples++;
            p->last_vz = vz;
        }
        if (is_duck) p->duck_samples++;
        if (in_combat) {
            p->combat_samples++;
            if (is_duck) p->duck_combat_samples++;
        }
        if (m->is_crash && m->slot_is_vip[slot] && (fr < 231 || is_duck)) {
            p->vip_samples++;
            if (p->speed_n > 0 && p->last_spd < 650.0f) {
                p->vip_speed_sum += p->last_spd;
                p->vip_speed_n++;
            }
            if (is_duck) p->vip_duck++;
            if (in_combat) p->vip_combat_samples++;
            float best_ed = 99999.0f;
            for (int k = 0; k < f->num_ents; k++) {
                int oen = f->ents[k].number;
                if (oen < 1 || oen > MAX_CLIENTS) break;
                int oslot = oen - 1;
                if (oslot == slot || !m->slot_active[oslot] || m->slot_cr_team[oslot] != 1) continue;
                float edx = f->ents[k].origin[0] - f->ents[i].origin[0];
                float edy = f->ents[k].origin[1] - f->ents[i].origin[1];
                float edz = f->ents[k].origin[2] - f->ents[i].origin[2];
                float ed = sqrtf(edx * edx + edy * edy + edz * edz);
                if (ed > 12.0f && ed < best_ed) best_ed = ed;
            }
            if (m->playernum >= 0 && m->playernum < MAX_CLIENTS && m->slot_active[m->playernum] &&
                m->playernum != slot && m->slot_cr_team[m->playernum] == 1 && pov_alive) {
                float edx = f->ps.origin[0] - f->ents[i].origin[0];
                float edy = f->ps.origin[1] - f->ents[i].origin[1];
                float edz = f->ps.origin[2] - f->ents[i].origin[2];
                float ed = sqrtf(edx * edx + edy * edy + edz * edz);
                if (ed > 12.0f && ed < best_ed) best_ed = ed;
            }
            if (best_ed < 2400.0f) {
                p->vip_escort_dist_sum += best_ed;
                p->vip_escort_dist_n++;
            }
        }
        p->last_pos[0] = f->ents[i].origin[0];
        p->last_pos[1] = f->ents[i].origin[1];
        p->last_pos[2] = f->ents[i].origin[2];
        p->has_last_pos = 1;
        p->last_t = m->cur_time;
    }
}

static int parse_tent(reader_t *r) {
    int t = r_byte(r);
    switch (t) {
        case 0: case 1: case 3: case 5: case 10: case 11: case 14: case 15:
        case 16: case 28: case 29: case 42: case 48: case 52:
            r_skip(r, 7); break;
        case 2:
            r_skip(r, 7); break;
        case 7: case 8: case 9: case 19: case 20: case 22: case 23: case 24:
        case 30: case 44:
            r_skip(r, 6); break;
        case 6: case 47: case 49:
            r_skip(r, 9); break;
        case 45: case 46: case 56:
            r_skip(r, 8); break;
        case 12: case 17: case 27: case 31:
            r_skip(r, 9); break;
        case 4:
            r_skip(r, 13); break;
        case 13: case 25: case 54:
            r_skip(r, 12); break;
        case 18: case 21:
            r_skip(r, 14); break;
        case 26:
            r_skip(r, 20); break;
        case 55:
            r_skip(r, 11); break;
        case 32: case 33: case 58:
            r_skip(r, 8); break;
        case 34:
            r_skip(r, 7); break;
        case 51:
            r_skip(r, 16); break;
        case 50:
            r_skip(r, 12); break;
        case 43:
            r_skip(r, 11); break;
        case 53:
            r_skip(r, 12); break;
        case 37:
            r_skip(r, 14); break;
        case 38:
            r_skip(r, 16); break;
        case 40: case 41:
            break;
        default:
            return -1;
    }
    return 0;
}

static void parse_messages(reader_t *r, FILE *out, int depth) {
    char sbuf[2048];
    while (r_rem(r) > 0) {
        int cmd = r_byte(r);
        if (cmd < 0) break;

        switch (cmd) {
        case SVC_NOP:
        case SVC_HUD:
            break;

        case SVC_DISCONNECT:
            emit_match(out);
            return;

        case SVC_RECONNECT:
            emit_match(out);
            break;

        case SVC_PRINT: {
            int lvl = r_byte(r);
            r_string(r, sbuf, sizeof(sbuf));
            if (g_in_match) {
                char *line = sbuf;
                while (*line) {
                    char *nl = strchr(line, '\n');
                    if (nl) *nl = '\0';
                    /* trim leading/trailing spaces */
                    while (*line == ' ' || *line == '\r') line++;
                    int len = (int)strlen(line);
                    while (len > 0 && (line[len - 1] == ' ' || line[len - 1] == '\r')) line[--len] = '\0';
                    if (len > 0) add_print(&g_match, g_match.cur_time, lvl, line);
                    if (!nl) break;
                    line = nl + 1;
                }
            }
            break;
        }

        case SVC_CENTERPRINT:
            r_string(r, sbuf, sizeof(sbuf));
            break;

        case SVC_STUFFTEXT:
            r_string(r, sbuf, sizeof(sbuf));
            if (g_in_match) {
                char *p = strstr(sbuf, "p upd ");
                if (p) {
                    int fps = atoi(p + 6);
                    if (fps >= 10 && fps <= 125) {
                        g_session_fps = fps;
                        g_match.fps = fps;
                        g_match.snap_dt = 1.0 / (double)fps;
                    }
                }
            }
            break;

        case SVC_SERVERDATA: {
            emit_match(out);
            g_protocol = r_long(r);
            if (g_protocol != PROTOCOL_VERSION) {
                /* Skip non-Protocol-32 demos cleanly */
                return;
            }
            start_match();
            (void)r_long(r); /* servercount */
            (void)r_byte(r); /* attractloop */
            r_string(r, g_match.gamedir, sizeof(g_match.gamedir));
            if (_strnicmp(g_match.gamedir, "crash", 5) == 0)
                g_match.is_crash = 1;
            g_match.playernum = r_short(r);
            r_string(r, g_match.levelname, sizeof(g_match.levelname));
            break;
        }

        case SVC_CONFIGSTRING: {
            int idx = (int)r_ushort(r);
            r_string(r, sbuf, sizeof(sbuf));
            if (g_refresh_prepped && idx >= CS_MODELSKINS && idx < CS_MODELSKINS + MAX_MODELS)
                (void)r_byte(r);
            if (!g_in_match) break;
            if (idx == CS_STATUSBAR) {
                strncpy(g_match.statusbar, sbuf, sizeof(g_match.statusbar) - 1);
                if (strstr(g_match.statusbar, "Crash Squad"))
                    g_match.is_crash = 1;
            } else if (idx == CS_MODELS + 1 && strncmp(sbuf, "maps/", 5) == 0) {
                char *m = sbuf + 5;
                char *dot = strstr(m, ".bsp");
                if (dot) *dot = '\0';
                strncpy(g_match.mapname, m, sizeof(g_match.mapname) - 1);
                for (char *q = g_match.mapname; *q; q++) *q = (char)tolower((unsigned char)*q);
            } else if (idx >= CS_SOUNDS && idx < CS_SOUNDS + MAX_SOUNDS) {
                int si = idx - CS_SOUNDS;
                if (strstr(sbuf, "hook")) g_match.has_hook_sound = 1;
                if (strstr(sbuf, "c4_deac1")) g_match.defuse_sound_idx = si;
                if (strncmp(sbuf, "actors/", 7) == 0 &&
                    !strstr(sbuf, "pain") && !strstr(sbuf, "death") &&
                    !strstr(sbuf, "drown") && !strstr(sbuf, "fall") &&
                    !strstr(sbuf, "gasp") && !strstr(sbuf, "burn") &&
                    !strstr(sbuf, "step")) {
                    g_match.is_voice_sound[si] = 1;
                } else {
                    g_match.is_voice_sound[si] = 0;
                }
            } else if (idx >= CS_PLAYERSKINS && idx < CS_PLAYERSKINS + MAX_CLIENTS) {
                int slot = idx - CS_PLAYERSKINS;
                char *bs = strchr(sbuf, '\\');
                if (bs) {
                    *bs = '\0';
                    char *nm = sbuf;
                    char *sk = bs + 1;
                    while (*nm == ' ') nm++;
                    int nl = (int)strlen(nm);
                    while (nl > 0 && nm[nl - 1] == ' ') nm[--nl] = '\0';
                    if (nl > 0) {
                        strncpy(g_match.slot_name[slot], nm, 31);
                        g_match.slot_name[slot][31] = '\0';
                        g_match.slot_active[slot] = 1;
                        g_match.slot_is_vip[slot] = (_strnicmp(sk, "male_vip", 8) == 0) ? 1 : 0;
                        if (g_match.slot_is_vip[slot] || strstr(sk, " 056 057"))
                            g_match.slot_cr_team[slot] = 1;
                        else if (strstr(sk, " 031 031"))
                            g_match.slot_cr_team[slot] = 2;
                        else
                            g_match.slot_cr_team[slot] = 0;
                        player_track_t *pt = find_or_add_player(&g_match, nm);
                        add_player_skin(pt, sk);
                    }
                } else if (sbuf[0] == '\0') {
                    g_match.slot_active[slot] = 0;
                    g_match.slot_name[slot][0] = '\0';
                    g_match.slot_is_vip[slot] = 0;
                    g_match.slot_cr_team[slot] = 0;
                }
            }
            break;
        }

        case SVC_CONFIGSTRING_POINTER:
            (void)r_long(r);
            break;

        case SVC_SPAWNBASELINE: {
            uint32_t bits = 0;
            int num = parse_entity_bits(r, &bits);
            ent_t zero = {0}, dst;
            parse_delta_entity(r, &zero, &dst, num, bits);
            if (num > 0 && num < MAX_EDICTS) g_baselines[num] = dst;
            break;
        }

        case SVC_SOUND: {
            uint8_t flags = (uint8_t)r_byte(r);
            int snd_num = (flags & SND_INDEX16) ? (int)r_ushort(r) : r_byte(r);
            uint32_t ent_chan = 0;
            if (flags & SND_VOLUME) (void)r_byte(r);
            if (flags & SND_ATTENUATION) (void)r_byte(r);
            if (flags & SND_OFFSET) (void)r_byte(r);
            else if (flags & SND_OFFSET_NEG) (void)r_byte(r);
            if (flags & SND_ENT) {
                ent_chan = (flags & SND_ENT32) ? r_ulong(r) : (uint32_t)r_ushort(r);
            }
            if (flags & SND_POS) r_skip(r, 6);
            if (g_in_match && (flags & SND_ENT) && snd_num > 0 && snd_num < MAX_SOUNDS) {
                int s_ent = (int)(ent_chan >> 3);
                int s_slot = s_ent - 1;
                if (s_slot >= 0 && s_slot < MAX_CLIENTS && g_match.slot_active[s_slot]) {
                    if (g_match.is_voice_sound[snd_num]) {
                        player_track_t *pt = find_or_add_player(&g_match, g_match.slot_name[s_slot]);
                        if (pt) pt->voice_taunts++;
                    }
                    if (g_match.is_crash && g_match.defuse_sound_idx > 0 && snd_num == g_match.defuse_sound_idx) {
                        player_track_t *pt = find_or_add_player(&g_match, g_match.slot_name[s_slot]);
                        if (pt && (g_match.cur_time - pt->last_defuse_snd_t) >= 2.0) {
                            pt->cr_defuse_starts++;
                            pt->last_defuse_snd_t = g_match.cur_time;
                        }
                    }
                }
            }
            break;
        }

        case SVC_TEMP_ENTITY: {
            int te_pos = r->pos;
            int te_t = (r->pos < r->end) ? r->data[r->pos] : -1;
            if (parse_tent(r) < 0) {
                if (g_in_match) {
                    if (g_match.parse_errors < 5)
                        fprintf(stderr, "ERR TE=%d at frame=%d pos=%d/%d\n", te_t, g_match.frames_parsed, te_pos, r->end);
                    g_match.parse_errors++;
                }
                return;
            }
            break;
        }

        case SVC_MUZZLEFLASH: {
            int ent = (int)r_ushort(r);
            int raw_mz = r_byte(r) & ~128;
            int weap = mz_to_weap(raw_mz);
            int cr_weap = g_match.is_crash ? cr_mz_to_weap(raw_mz) : CR_W_NONE;
            if (g_in_match && (weap != W_NONE || cr_weap != CR_W_NONE)) {
                int slot = ent - 1;
                if (slot == g_match.playernum) {
                    g_last_pov_fire_t = g_match.cur_time;
                    int cash = g_cur_frame.ps.stats[STAT_CASH] + g_cur_frame.ps.stats[STAT_BAGCASH];
                    g_match.pov_cash_fire_sum += cash;
                    g_match.pov_cash_fire_n++;

                    /* Empirical spotting-latency scoring: check if POV is firing at a freshly-appeared target */
                    for (int k = 0; k < g_cur_frame.num_ents; k++) {
                        int oen = g_cur_frame.ents[k].number;
                        if (oen < 1 || oen > MAX_CLIENTS) break;
                        int oslot = oen - 1;
                        if (oslot == g_match.playernum || !g_match.slot_active[oslot]) continue;
                        if (g_match.slot_scored[oslot] || g_match.slot_appear_kind[oslot] == 0) continue;
                        double lat = g_match.cur_time - g_match.slot_appear_t[oslot];
                        if (lat < 0.06 || lat > 2.2) continue;
                        float dist = 0.0f;
                        float ang = view_angle_deg_to(&g_cur_frame.ps, g_cur_frame.ents[k].origin, &dist);
                        if (dist >= 320.0f && ang <= 16.0f) {
                            if (g_match.slot_appear_kind[oslot] == 1) {
                                g_match.spot_stat_sum += lat;
                                g_match.spot_stat_n++;
                            } else if (g_match.slot_appear_kind[oslot] == 2) {
                                g_match.spot_mov_sum += lat;
                                g_match.spot_mov_n++;
                            }
                            g_match.slot_scored[oslot] = 1;
                            break;
                        }
                    }
                }
                if (slot >= 0 && slot < MAX_CLIENTS && g_match.slot_active[slot]) {
                    player_track_t *pt = find_or_add_player(&g_match, g_match.slot_name[slot]);
                    if (pt) {
                        if (weap != W_NONE) pt->flashes[weap]++;
                        if (cr_weap != CR_W_NONE) {
                            pt->cr_flashes[cr_weap]++;
                            if (g_match.slot_is_vip[slot] && cr_weap == CR_W_DESERT)
                                pt->vip_deagle_flashes++;
                        }
                        double dt = g_match.cur_time - pt->last_flash_t;
                        if (dt > 0.01 && dt < 2.5) {
                            pt->burst_gap_sum += dt;
                            pt->burst_gap_n++;
                            if (dt < 0.22) pt->burst_short_n++;
                            else if (dt < 1.2) pt->burst_med_n++;
                        }
                        pt->last_flash_t = g_match.cur_time;
                        if (!g_match.is_crash && (weap == W_BAZOOKA || weap == W_GRENADE))
                            pt->kin.last_explosive_t = g_match.cur_time;

                        /* Distance to nearest other visible player */
                        const ent_t *pe = find_ent_in_frame(&g_cur_frame, ent);
                        float px = 0, py = 0, pz = 0;
                        int have_p = 0;
                        if (slot == g_match.playernum) {
                            px = g_cur_frame.ps.origin[0];
                            py = g_cur_frame.ps.origin[1];
                            pz = g_cur_frame.ps.origin[2];
                            have_p = 1;
                        } else if (pe) {
                            px = pe->origin[0]; py = pe->origin[1]; pz = pe->origin[2];
                            have_p = 1;
                        }
                        if (have_p) {
                            float best_d = 99999.0f;
                            int k;
                            for (k = 0; k < g_cur_frame.num_ents; k++) {
                                int oen = g_cur_frame.ents[k].number;
                                if (oen < 1 || oen > MAX_CLIENTS) break;
                                if (oen == ent || !g_match.slot_active[oen - 1]) continue;
                                float dx = g_cur_frame.ents[k].origin[0] - px;
                                float dy = g_cur_frame.ents[k].origin[1] - py;
                                float dz = g_cur_frame.ents[k].origin[2] - pz;
                                float d = sqrtf(dx * dx + dy * dy + dz * dz);
                                if (d > 16.0f && d < best_d) best_d = d;
                            }
                            if (slot != g_match.playernum && g_match.playernum >= 0) {
                                float dx = g_cur_frame.ps.origin[0] - px;
                                float dy = g_cur_frame.ps.origin[1] - py;
                                float dz = g_cur_frame.ps.origin[2] - pz;
                                float d = sqrtf(dx * dx + dy * dy + dz * dz);
                                if (d > 16.0f && d < best_d) best_d = d;
                            }
                            if (best_d > 20.0f && best_d < 3000.0f) {
                                if (weap != W_NONE) {
                                    pt->engage_dist_sum[weap] += best_d;
                                    pt->engage_dist_n[weap]++;
                                }
                                if (cr_weap != CR_W_NONE) {
                                    pt->cr_dist_sum[cr_weap] += best_d;
                                    pt->cr_dist_n[cr_weap]++;
                                }
                            }
                        }
                    }
                }
            }
            break;
        }

        case SVC_MUZZLEFLASH2:
        case SVC_MUZZLEFLASH3:
            (void)r_ushort(r);
            (void)r_byte(r);
            break;

        case SVC_INVENTORY:
            r_skip(r, MAX_ITEMS * 2);
            break;

        case SVC_LAYOUT:
            r_string(r, sbuf, sizeof(sbuf));
            break;

        case SVC_DOWNLOAD: {
            int sz = r_short(r);
            (void)r_byte(r);
            if (sz > 0) r_skip(r, sz);
            break;
        }

        case SVC_PUSHDOWNLOAD:
        case SVC_XDOWNLOAD:
            return;

        case SVC_CPACKET: {
            int clen = r_short(r);
            if (clen <= 0 || clen > r_rem(r) || depth > 1) return;
            int n = Inf_Buffer(r->data + r->pos, clen, g_cpacket_buf, sizeof(g_cpacket_buf));
            r_skip(r, clen);
            if (n > 0) {
                reader_t sub = { g_cpacket_buf, 0, n };
                parse_messages(&sub, out, depth + 1);
            } else if (g_in_match) {
                g_match.parse_errors++;
            }
            break;
        }

        case SVC_FRAME: {
            int sf = r_long(r);
            int df = r_long(r);
            if (g_protocol != 26) (void)r_byte(r);
            int arealen = r_byte(r);
            r_skip(r, arealen);

            const frame_t *oldf = NULL;
            if (df > 0) {
                const frame_t *cand = &g_ring[df & UPDATE_MASK];
                if (cand->valid && cand->serverframe == df) oldf = cand;
            }
            if (r_byte(r) != SVC_PLAYERINFO) {
                if (g_in_match) {
                    if (g_match.parse_errors < 5)
                        fprintf(stderr, "ERR !PLAYERINFO at frame=%d\n", g_match.frames_parsed);
                    g_match.parse_errors++;
                }
                return;
            }
            g_cur_frame.serverframe = sf;
            g_cur_frame.valid = 1;
            parse_playerstate(r, oldf ? &oldf->ps : NULL, &g_cur_frame.ps);

            if (r_byte(r) != SVC_PACKETENTITIES) {
                if (g_in_match) {
                    if (g_match.parse_errors < 5)
                        fprintf(stderr, "ERR !PACKETENTITIES at frame=%d\n", g_match.frames_parsed);
                    g_match.parse_errors++;
                }
                return;
            }
            parse_packet_entities(r, oldf, &g_cur_frame);
            g_ring[sf & UPDATE_MASK] = g_cur_frame;
            g_refresh_prepped = 1;

            if (g_in_match) {
                if (g_match.first_frame < 0) g_match.first_frame = sf;
                g_match.last_frame = sf;
                g_match.cur_time = (sf - g_match.first_frame) * g_match.snap_dt;
                g_match.frames_parsed++;
                sample_frame(&g_match, &g_cur_frame);
            }
            break;
        }

        default:
            if (g_in_match) {
                if (g_match.parse_errors < 5)
                    fprintf(stderr, "ERR unknown cmd=%d at frame=%d pos=%d/%d depth=%d\n", cmd, g_match.frames_parsed, r->pos - 1, r->end, depth);
                g_match.parse_errors++;
            }
            return;
        }
    }
}

int main(int argc, char **argv) {
    FILE *f;
    long fsize;
    uint8_t *raw;
    long pos = 0;

    if (argc < 2) {
        fprintf(stderr, "Usage: dm2_extract <file.dm2>\n");
        return 1;
    }
    f = fopen(argv[1], "rb");
    if (!f) {
        fprintf(stderr, "Cannot open %s\n", argv[1]);
        return 1;
    }
    fseek(f, 0, SEEK_END);
    fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsize <= 0) {
        fclose(f);
        puts("[]");
        return 0;
    }
    raw = (uint8_t *)malloc((size_t)fsize);
    if (!raw) {
        fclose(f);
        fprintf(stderr, "OOM %ld bytes\n", fsize);
        return 1;
    }
    if ((long)fread(raw, 1, (size_t)fsize, f) != fsize) {
        free(raw);
        fclose(f);
        return 1;
    }
    fclose(f);

    puts("[");
    while (pos + 4 <= fsize) {
        int32_t msglen;
        memcpy(&msglen, raw + pos, 4);
        pos += 4;
        if (msglen == 0) continue;
        if (msglen < 0 || pos + msglen > fsize) break;
        reader_t r = { raw, (int)pos, (int)(pos + msglen) };
        pos += msglen;
        parse_messages(&r, stdout, 0);
    }
    emit_match(stdout);
    puts("\n]");

    free(raw);
    return 0;
}
