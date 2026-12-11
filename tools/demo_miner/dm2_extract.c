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
#define MAX_ZONE_CELLS 64

typedef struct {
    int cx, cy;
    int count;
} zone_cell_t;

typedef struct {
    int seen;
    char name[32];
    char skins[8][64];
    int num_skins;

    int samples;
    int duck_samples;
    int air_samples;
    int jump_count;
    double speed_sum;
    int speed_n;
    int flashes[W_MAX];
    double burst_gap_sum;
    int burst_gap_n;
    int burst_short_n; /* gap < 0.22s (spray/auto) */
    int burst_med_n;   /* gap 0.22..1.2s (controlled burst) */
    double engage_dist_sum[W_MAX];
    int engage_dist_n[W_MAX];

    double last_flash_t;
    double last_t;
    float last_pos[3];
    int has_last_pos;
    float last_vz;

    zone_cell_t zones[MAX_ZONE_CELLS];
    int num_zones;
} player_track_t;

typedef struct {
    char mapname[64];
    char levelname[128];
    char gamedir[64];
    char statusbar[2048];
    int has_hook_sound;
    int fps;
    int playernum;
    int frames_parsed;
    int parse_errors;
    int first_frame;
    int last_frame;
    double snap_dt;
    double cur_time;

    /* POV detailed kinematics */
    int pov_samples;
    double pov_speed_sum;
    double pov_yaw_rate_sum;
    int pov_yaw_rate_n;
    double pov_yaw_fast_n; /* > 180 deg/s flicks */
    double pov_pitch_abs_sum;
    int pov_duck_frames;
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

    /* unique player buckets by name */
    player_track_t players[128];
    int num_players;

    /* print events */
    print_ev_t *prints;
    int num_prints;
    int cap_prints;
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
    p->last_t = -999.0;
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

static void add_zone_hit(player_track_t *p, float x, float y) {
    int cx = (int)floorf(x / 256.0f);
    int cy = (int)floorf(y / 256.0f);
    int i, min_i = 0;
    for (i = 0; i < p->num_zones; i++) {
        if (p->zones[i].cx == cx && p->zones[i].cy == cy) {
            p->zones[i].count++;
            return;
        }
    }
    if (p->num_zones < MAX_ZONE_CELLS) {
        p->zones[p->num_zones].cx = cx;
        p->zones[p->num_zones].cy = cy;
        p->zones[p->num_zones].count = 1;
        p->num_zones++;
    } else {
        for (i = 1; i < MAX_ZONE_CELLS; i++) {
            if (p->zones[i].count < p->zones[min_i].count) min_i = i;
        }
        if (p->zones[min_i].count <= 2) {
            p->zones[min_i].cx = cx;
            p->zones[min_i].cy = cy;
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

static void emit_match(FILE *out) {
    match_t *m = &g_match;
    double dur = 0.0;
    const char *mode = "deathmatch";
    const char *pov_name = "";
    int i, j, w;

    if (!g_in_match) return;
    g_in_match = 0;

    if (m->first_frame >= 0 && m->last_frame >= m->first_frame)
        dur = (m->last_frame - m->first_frame) * m->snap_dt;
    if (m->playernum >= 0 && m->playernum < MAX_CLIENTS && m->slot_active[m->playernum])
        pov_name = m->slot_name[m->playernum];

    /* Classify mode */
    if (strstr(m->statusbar, "bagcash") || strstr(m->statusbar, "CA$H") || strstr(m->statusbar, "ca$h")) {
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
    fprintf(out, ", \"fps\": %d, \"duration\": %.2f, \"frames\": %d, \"errors\": %d, \"pov\": ",
            m->fps, dur, m->frames_parsed, m->parse_errors);
    json_escape(out, pov_name);
    fprintf(out, ",\n  \"pov_kin\": {\"samples\": %d, \"speed_sum\": %.1f, \"yaw_sum\": %.1f, \"yaw_n\": %d, \"yaw_fast\": %.0f, \"pitch_abs_sum\": %.1f, \"duck\": %d, \"air\": %d, \"jumps\": %d, \"strafe_rev\": %d, \"low_hp_fight\": %d, \"low_hp_retreat\": %d, \"cash_fire_sum\": %.1f, \"cash_fire_n\": %d},\n",
            m->pov_samples, m->pov_speed_sum, m->pov_yaw_rate_sum, m->pov_yaw_rate_n,
            m->pov_yaw_fast_n, m->pov_pitch_abs_sum, m->pov_duck_frames, m->pov_air_frames,
            m->pov_jump_events, m->pov_strafe_reversals, m->pov_low_hp_fight, m->pov_low_hp_retreat,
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
        fprintf(out, "], \"samples\": %d, \"duck\": %d, \"air\": %d, \"jumps\": %d, \"speed_sum\": %.1f, \"speed_n\": %d, \"burst_short\": %d, \"burst_med\": %d, \"flashes\": {",
                p->samples, p->duck_samples, p->air_samples, p->jump_count,
                p->speed_sum, p->speed_n, p->burst_short_n, p->burst_med_n);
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
        /* Sort top 8 zones inline */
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
        int nz = p->num_zones < 8 ? p->num_zones : 8;
        for (j = 0; j < nz; j++) {
            if (j > 0) fputs(", ", out);
            fprintf(out, "[%d, %d, %d]", p->zones[j].cx, p->zones[j].cy, p->zones[j].count);
        }
        fputs("]}", out);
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
}

static void start_match(void) {
    memset(&g_match, 0, sizeof(g_match));
    g_match.fps = g_session_fps;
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
    g_last_pov_fire_t = -99.0;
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

static void sample_frame(match_t *m, const frame_t *f) {
    int i;
    /* POV telemetry at ~10 Hz */
    double dt_pov = m->cur_time - g_prev_pov_t;
    if (dt_pov >= 0.08 || g_prev_pov_t < 0.0) {
        int hp = f->ps.stats[STAT_HEALTH];
        if (f->ps.pm_type == 0 && hp > 0) {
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
            if (f->ps.pm_flags & PMF_DUCKED) m->pov_duck_frames++;
            if (!on_ground) m->pov_air_frames++;
            if (g_prev_pov_ground && !on_ground && vz > 140.0f) m->pov_jump_events++;
            g_prev_pov_ground = on_ground;
            if (hp < 45) {
                if ((m->cur_time - g_last_pov_fire_t) < 0.6) m->pov_low_hp_fight++;
                else m->pov_low_hp_retreat++;
            }
            if (m->playernum >= 0 && m->playernum < MAX_CLIENTS && m->slot_active[m->playernum]) {
                player_track_t *pp = find_or_add_player(m, m->slot_name[m->playernum]);
                if (pp) add_zone_hit(pp, f->ps.origin[0], f->ps.origin[1]);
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
        double dt = m->cur_time - p->last_t;
        if (dt < 0.18) continue;

        p->samples++;
        add_zone_hit(p, f->ents[i].origin[0], f->ents[i].origin[1]);
        if (p->has_last_pos && dt >= 0.15 && dt <= 0.6) {
            float dx = f->ents[i].origin[0] - p->last_pos[0];
            float dy = f->ents[i].origin[1] - p->last_pos[1];
            float dz = f->ents[i].origin[2] - p->last_pos[2];
            float spd = sqrtf(dx * dx + dy * dy) / (float)dt;
            float vz = dz / (float)dt;
            if (spd < 650.0f) {
                p->speed_sum += spd;
                p->speed_n++;
            }
            if (vz > 110.0f && p->last_vz <= 40.0f) p->jump_count++;
            if (fabsf(vz) > 70.0f) p->air_samples++;
            p->last_vz = vz;
        }
        if (f->ents[i].frame >= 135 && f->ents[i].frame <= 172)
            p->duck_samples++;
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
            } else if (idx == CS_MODELS + 1 && strncmp(sbuf, "maps/", 5) == 0) {
                char *m = sbuf + 5;
                char *dot = strstr(m, ".bsp");
                if (dot) *dot = '\0';
                strncpy(g_match.mapname, m, sizeof(g_match.mapname) - 1);
                for (char *q = g_match.mapname; *q; q++) *q = (char)tolower((unsigned char)*q);
            } else if (idx >= CS_SOUNDS && idx < CS_SOUNDS + MAX_SOUNDS) {
                if (strstr(sbuf, "hook")) g_match.has_hook_sound = 1;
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
                        player_track_t *pt = find_or_add_player(&g_match, nm);
                        add_player_skin(pt, sk);
                    }
                } else if (sbuf[0] == '\0') {
                    g_match.slot_active[slot] = 0;
                    g_match.slot_name[slot][0] = '\0';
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
            if (flags & SND_INDEX16) (void)r_ushort(r); else (void)r_byte(r);
            if (flags & SND_VOLUME) (void)r_byte(r);
            if (flags & SND_ATTENUATION) (void)r_byte(r);
            if (flags & SND_OFFSET) (void)r_byte(r);
            else if (flags & SND_OFFSET_NEG) (void)r_byte(r);
            if (flags & SND_ENT) {
                if (flags & SND_ENT32) (void)r_long(r); else (void)r_ushort(r);
            }
            if (flags & SND_POS) r_skip(r, 6);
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
            int weap = mz_to_weap(r_byte(r) & ~128);
            if (g_in_match && weap != W_NONE) {
                int slot = ent - 1;
                if (slot == g_match.playernum) {
                    g_last_pov_fire_t = g_match.cur_time;
                    int cash = g_cur_frame.ps.stats[STAT_CASH] + g_cur_frame.ps.stats[STAT_BAGCASH];
                    g_match.pov_cash_fire_sum += cash;
                    g_match.pov_cash_fire_n++;
                }
                if (slot >= 0 && slot < MAX_CLIENTS && g_match.slot_active[slot]) {
                    player_track_t *pt = find_or_add_player(&g_match, g_match.slot_name[slot]);
                    if (pt) {
                        pt->flashes[weap]++;
                        double dt = g_match.cur_time - pt->last_flash_t;
                        if (dt > 0.01 && dt < 2.5) {
                            pt->burst_gap_sum += dt;
                            pt->burst_gap_n++;
                            if (dt < 0.22) pt->burst_short_n++;
                            else if (dt < 1.2) pt->burst_med_n++;
                        }
                        pt->last_flash_t = g_match.cur_time;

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
                                pt->engage_dist_sum[weap] += best_d;
                                pt->engage_dist_n[weap]++;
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
