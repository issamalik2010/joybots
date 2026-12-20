/*
 * jb_nav.c -- ReaperBot-inspired exploration, verified trail learning,
 *             soft .nod hinting, persistent .jbk map knowledge, A* routing,
 *             and dt-independent zero-spin feeler steering.
 */

#include "jb_bot.h"
#include "../g_func.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define JB_MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define JB_MKDIR(p) mkdir((p), 0755)
#endif

static qboolean jb_is_spawn_classname(const char *cn)
{
    if (!cn)
        return false;
    return (strncmp(cn, "info_player_", 12) == 0 ||
            strcmp(cn, "info_crash_start") == 0 ||
            strcmp(cn, "info_gang_start") == 0 ||
            strcmp(cn, "info_vip_start") == 0) ? true : false;
}

jb_map_knowledge_t  jb_nav;
jb_trail_t          jb_trails[MAX_CLIENTS];

#define JB_MAX_HURT_BOXES 32
typedef struct {
    edict_t *ent;
    vec3_t  mins;
    vec3_t  maxs;
} jb_hurt_box_t;
static jb_hurt_box_t jb_hurt_boxes[JB_MAX_HURT_BOXES];
static int           jb_num_hurt_boxes = 0;

#define JB_MAX_HAZ_TRAINS 24
static edict_t      *jb_haz_trains[JB_MAX_HAZ_TRAINS];
static int           jb_num_haz_trains = 0;

#define JB_MAX_FIRE_PATCHES 64
static vec3_t        jb_fire_pos[JB_MAX_FIRE_PATCHES];
static int           jb_fire_count = 0;
static int           jb_fire_frame = -1;

static void jb_refresh_fire_cache(void)
{
    int i, start_i;
    if (jb_fire_frame == level.framenum)
        return;
    jb_fire_frame = level.framenum;
    jb_fire_count = 0;
    if (!g_edicts || globals.num_edicts <= 1)
        return;
    start_i = (maxclients && maxclients->value > 0) ? ((int)maxclients->value + 1) : 1;
    for (i = start_i; i < globals.num_edicts && jb_fire_count < JB_MAX_FIRE_PATCHES; i++)
    {
        edict_t *e = &g_edicts[i];
        if (!e->inuse || e->solid != SOLID_TRIGGER || e->dmg <= 0)
            continue;
        if (!(e->s.effects & EF_FLAMETHROWER))
            continue;
        VectorCopy(e->s.origin, jb_fire_pos[jb_fire_count]);
        jb_fire_count++;
    }
}

qboolean JB_NavPointNearFire(const vec3_t pos, float radius, vec3_t nearest_fire_out, float *dist_out)
{
    int i, best_i = -1;
    float best_d = radius;
    if (dist_out) *dist_out = 99999.0f;
    if (!pos)
        return false;
    jb_refresh_fire_cache();
    if (jb_fire_count <= 0)
        return false;
    for (i = 0; i < jb_fire_count; i++)
    {
        float dz = fabsf(pos[2] - jb_fire_pos[i][2]);
        float dx, dy, d2d;
        if (dz > 56.0f)
            continue;
        dx = pos[0] - jb_fire_pos[i][0];
        dy = pos[1] - jb_fire_pos[i][1];
        d2d = sqrtf(dx * dx + dy * dy);
        if (d2d < best_d)
        {
            best_d = d2d;
            best_i = i;
        }
    }
    if (best_i >= 0)
    {
        if (nearest_fire_out) VectorCopy(jb_fire_pos[best_i], nearest_fire_out);
        if (dist_out) *dist_out = best_d;
        return true;
    }
    return false;
}

qboolean JB_ShouldBraveFire(edict_t *bot_ent, jb_bot_t *b)
{
    if (!bot_ent || !b || !bot_ent->client)
        return false;

    /* Already on fire -> dash straight out/through instead of stopping inside flames */
    if (bot_ent->onfiretime > 0.0f)
        return true;

#ifdef JB_MOD_CRASH
    /* Crash Squad defuser moving to/defusing armed bomb with urgency */
    if (bot_ent->client->pers.team == 1 && (b->goal_type == JB_GOAL_CR_DEFUSE || b->cr_defusing))
    {
        edict_t *bomb = b->goal_ent;
        if (bomb && bomb->inuse && bomb->armed)
        {
            float elapsed = (float)(level.framenum - bomb->armframe) * 0.1f;
            float fuse_rem = 60.0f - elapsed;
            if (fuse_rem < 16.0f || VectorDistance(bot_ent->s.origin, bomb->s.origin) < 220.0f)
                return true;
        }
    }

    /* Mafia bomb carrier inside or nearly at bomb site ready to plant */
    if (bot_ent->crashType == CRASH_BOMBHOLDER && b->goal_type == JB_GOAL_CR_PLANT)
    {
        if (b->cr_planting || VectorDistance(bot_ent->s.origin, b->goal_pos) < 185.0f)
            return true;
    }

    /* Mafia bot with visible/close VIP assassination target */
    if (bot_ent->client->pers.team == 2 && b->enemy && b->enemy_lost_time <= 0.0f &&
        b->enemy->crashType == CRASH_VIP && VectorDistance(bot_ent->s.origin, b->enemy->s.origin) < 420.0f)
        return true;
#endif

    /* Actively finishing a low-HP (< 45) visible enemy right across the fire */
    if (b->enemy && b->enemy_lost_time <= 0.0f && b->enemy->health > 0 && b->enemy->health < 45 &&
        VectorDistance(bot_ent->s.origin, b->enemy->s.origin) < 420.0f)
        return true;

    return false;
}

#define JB_PI 3.14159265358979323846f

static qboolean jb_nod_edge_clear(const vec3_t a, const vec3_t b);
static qboolean jb_can_walk_stairs_between(const vec3_t a, const vec3_t b, edict_t *ent);
static qboolean jb_can_jump_up_ledge(const vec3_t lo, const vec3_t hi, edict_t *ent);
static qboolean jb_water_find_surface_z(const vec3_t pos, float *water_z_out);
static void jb_nav_bridge_water_shafts(void);
static void jb_nav_bridge_unlinked_ladders(void);

/* =========================================================================
 * Angle & Math Helpers
 * ========================================================================= */
float JB_AngleMod(float a)
{
    while (a >= 360.0f) a -= 360.0f;
    while (a < 0.0f)    a += 360.0f;
    return a;
}

float JB_AngleDiff(float target, float current)
{
    float d = target - current;
    while (d > 180.0f)  d -= 360.0f;
    while (d < -180.0f) d += 360.0f;
    return d;
}

static float jb_dist2d(const vec3_t a, const vec3_t b)
{
    float dx = a[0] - b[0];
    float dy = a[1] - b[1];
    return sqrtf(dx * dx + dy * dy);
}

static float jb_dist3d(const vec3_t a, const vec3_t b)
{
    vec3_t d;
    VectorSubtract(a, b, d);
    return VectorLength(d);
}

static unsigned int fnv1a_bytes(unsigned int h, const void *data, size_t len)
{
    const byte *p = (const byte *)data;
    size_t i;
    for (i = 0; i < len; i++)
    {
        h ^= (unsigned int)p[i];
        h *= 16777619u;
    }
    return h;
}

static unsigned int fnv1a_int(unsigned int h, int v)
{
    return fnv1a_bytes(h, &v, sizeof(v));
}

/* =========================================================================
 * Dynamic Node & A* Storage Management (No Low Static 1,536 Cap)
 * ========================================================================= */
static float    *astar_g = NULL;
static float    *astar_f = NULL;
static int      *astar_parent = NULL;
static byte     *astar_state = NULL;
static int      astar_cap = 0;

static int      *astar_heap = NULL;
static int      astar_heap_cap = 0;

static qboolean jb_nav_ensure_cap(int needed)
{
    int new_cap;
    jb_node_t *new_nodes;
    int *new_next;
    byte *new_water;

    if (needed <= jb_nav.cap_nodes && jb_nav.nodes && jb_nav.grid_next && jb_nav.node_in_water)
        return true;
    if (needed > JB_NODE_HARD_CAP)
        return false;

    new_cap = (jb_nav.cap_nodes > 0) ? jb_nav.cap_nodes : JB_NODE_INIT_CAP;
    while (new_cap < needed)
    {
        if (new_cap >= JB_NODE_HARD_CAP / 2)
        {
            new_cap = JB_NODE_HARD_CAP;
            break;
        }
        new_cap *= 2;
    }

    new_nodes = (jb_node_t *)realloc(jb_nav.nodes, (size_t)new_cap * sizeof(jb_node_t));
    if (!new_nodes)
        return false;
    jb_nav.nodes = new_nodes;

    new_next = (int *)realloc(jb_nav.grid_next, (size_t)new_cap * sizeof(int));
    if (!new_next)
        return false;
    jb_nav.grid_next = new_next;

    new_water = (byte *)realloc(jb_nav.node_in_water, (size_t)new_cap * sizeof(byte));
    if (!new_water)
        return false;
    if (new_cap > jb_nav.cap_nodes)
        memset(new_water + jb_nav.cap_nodes, 0, (size_t)(new_cap - jb_nav.cap_nodes));
    jb_nav.node_in_water = new_water;

    jb_nav.cap_nodes = new_cap;
    return true;
}

static qboolean jb_astar_ensure_cap(int needed)
{
    int new_cap;
    float *ng, *nf;
    int *np;
    byte *ns;

    if (needed <= astar_cap && astar_g && astar_f && astar_parent && astar_state)
        return true;
    if (needed > JB_NODE_HARD_CAP)
        return false;

    new_cap = (astar_cap > 0) ? astar_cap : JB_NODE_INIT_CAP;
    while (new_cap < needed)
    {
        if (new_cap >= JB_NODE_HARD_CAP / 2)
        {
            new_cap = JB_NODE_HARD_CAP;
            break;
        }
        new_cap *= 2;
    }

    ng = (float *)realloc(astar_g, (size_t)new_cap * sizeof(float));
    if (!ng) return false;
    astar_g = ng;

    nf = (float *)realloc(astar_f, (size_t)new_cap * sizeof(float));
    if (!nf) return false;
    astar_f = nf;

    np = (int *)realloc(astar_parent, (size_t)new_cap * sizeof(int));
    if (!np) return false;
    astar_parent = np;

    ns = (byte *)realloc(astar_state, (size_t)new_cap * sizeof(byte));
    if (!ns) return false;
    astar_state = ns;

    astar_cap = new_cap;
    return true;
}

static qboolean jb_astar_heap_ensure(int needed)
{
    int new_cap;
    int *nh;

    if (needed < astar_heap_cap && astar_heap)
        return true;

    new_cap = (astar_heap_cap > 0) ? astar_heap_cap : (JB_NODE_INIT_CAP * 2 + 16);
    while (new_cap <= needed)
        new_cap *= 2;

    nh = (int *)realloc(astar_heap, (size_t)new_cap * sizeof(int));
    if (!nh)
        return false;
    astar_heap = nh;
    astar_heap_cap = new_cap;
    return true;
}

static void jb_nav_free_storage(void)
{
    free(jb_nav.nodes);
    jb_nav.nodes = NULL;
    free(jb_nav.grid_next);
    jb_nav.grid_next = NULL;
    free(jb_nav.node_in_water);
    jb_nav.node_in_water = NULL;
    jb_nav.num_nodes = 0;
    jb_nav.cap_nodes = 0;

    free(astar_g);      astar_g = NULL;
    free(astar_f);      astar_f = NULL;
    free(astar_parent); astar_parent = NULL;
    free(astar_state);  astar_state = NULL;
    astar_cap = 0;

    free(astar_heap);   astar_heap = NULL;
    astar_heap_cap = 0;
}

/* =========================================================================
 * Spatial Grid Hash for O(1) Nearest-Node Lookup (64x64 dynamic buckets)
 * ========================================================================= */
static int jb_grid_cell(float x, float y)
{
    float minx = jb_nav.bounds_min[0] - 512.0f;
    float miny = jb_nav.bounds_min[1] - 512.0f;
    float spanx = (jb_nav.bounds_max[0] - jb_nav.bounds_min[0]) + 1024.0f;
    float spany = (jb_nav.bounds_max[1] - jb_nav.bounds_min[1]) + 1024.0f;
    int gx, gy;

    if (spanx < 512.0f) spanx = 4096.0f;
    if (spany < 512.0f) spany = 4096.0f;

    gx = (int)(((x - minx) / spanx) * JB_GRID_DIM);
    gy = (int)(((y - miny) / spany) * JB_GRID_DIM);
    if (gx < 0) gx = 0;
    if (gx >= JB_GRID_DIM) gx = JB_GRID_DIM - 1;
    if (gy < 0) gy = 0;
    if (gy >= JB_GRID_DIM) gy = JB_GRID_DIM - 1;
    return gy * JB_GRID_DIM + gx;
}

static void jb_grid_rebuild(void)
{
    int i;
    for (i = 0; i < JB_GRID_DIM * JB_GRID_DIM; i++)
        jb_nav.grid_head[i] = -1;
    if (!jb_nav.nodes || !jb_nav.grid_next)
        return;
    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        int c = jb_grid_cell(jb_nav.nodes[i].origin[0], jb_nav.nodes[i].origin[1]);
        jb_nav.grid_next[i] = jb_nav.grid_head[c];
        jb_nav.grid_head[c] = i;
    }
}

static void jb_grid_insert(int idx)
{
    int c;
    if (!jb_nav.nodes || !jb_nav.grid_next || idx < 0 || idx >= jb_nav.cap_nodes)
        return;
    c = jb_grid_cell(jb_nav.nodes[idx].origin[0], jb_nav.nodes[idx].origin[1]);
    jb_nav.grid_next[idx] = jb_nav.grid_head[c];
    jb_nav.grid_head[c] = idx;
}

/* =========================================================================
 * Node & Edge Graph Operations
 * ========================================================================= */
static int jb_nav_add_node(vec3_t pos, byte type, byte flags)
{
    jb_node_t *n;
    int idx;

    if (!jb_nav_ensure_cap(jb_nav.num_nodes + 1))
        return -1;

    idx = jb_nav.num_nodes++;
    n = &jb_nav.nodes[idx];
    memset(n, 0, sizeof(*n));
    VectorCopy(pos, n->origin);
    n->type = type;
    n->flags = flags;
    n->visits = (flags & JB_NF_VERIFIED) ? 1 : 0;
    n->last_visit = level.time;
    if (jb_nav.node_in_water)
    {
        qboolean in_w = (type == JB_NODE_WATER) ? true : false;
        if (!in_w && gi.pointcontents)
        {
            vec3_t p_low;
            VectorCopy(pos, p_low);
            p_low[2] -= 16.0f;
            if (((gi.pointcontents(pos) & MASK_WATER) || (gi.pointcontents(p_low) & MASK_WATER)) &&
                !JB_NavPointWaterIsShallow(pos, NULL, NULL))
                in_w = true;
        }
        jb_nav.node_in_water[idx] = in_w ? 1 : 0;
    }
    jb_grid_insert(idx);
    if (flags & JB_NF_VERIFIED)
        jb_nav.dirty = true;
    return idx;
}

qboolean JB_NavNodeIsWater(int node_idx)
{
    if (!jb_nav.nodes || node_idx < 0 || node_idx >= jb_nav.num_nodes)
        return false;
    if (jb_nav.nodes[node_idx].type == JB_NODE_WATER)
        return true;
    if (jb_nav.node_in_water && jb_nav.node_in_water[node_idx])
        return true;
    return false;
}

void JB_NavResetWaterState(jb_bot_t *b)
{
    if (!b)
        return;
    b->water_exit_idx = -1;
    b->water_exit_lock_until = 0.0f;
    b->water_exit_start_time = 0.0f;
    b->water_exit_start_z = 0.0f;
    memset(b->water_exit_taboo_until, 0, sizeof(b->water_exit_taboo_until));
    b->water_escape_active = false;
    b->water_escape_phase = JB_WESC_NONE;
    b->water_escape_start = 0.0f;
    b->water_escape_until = 0.0f;
    b->water_escape_water_z = 0.0f;
    VectorClear(b->water_escape_entry);
    VectorClear(b->water_escape_exit);
    b->water_escape_exit_idx = -1;
    JB_ResetHumanMoveLimits(b);
}

static jb_edge_t *jb_nav_find_edge(int from, int to)
{
    jb_node_t *n;
    int i;
    if (!jb_nav.nodes || from < 0 || from >= jb_nav.num_nodes || to < 0 || to >= jb_nav.num_nodes)
        return NULL;
    n = &jb_nav.nodes[from];
    for (i = 0; i < n->num_edges; i++)
    {
        if (n->edges[i].to == to)
            return &n->edges[i];
    }
    return NULL;
}

qboolean JB_NavGetEdgeInfo(int from_node, int to_node, byte *move_type_out, float *launch_yaw_out, float *launch_speed_out)
{
    jb_edge_t *e = jb_nav_find_edge(from_node, to_node);
    if (!e)
        return false;
    if (move_type_out) *move_type_out = e->move_type;
    if (launch_yaw_out) *launch_yaw_out = e->launch_yaw;
    if (launch_speed_out) *launch_speed_out = e->launch_speed;
    return true;
}

unsigned int JB_HashSlug(const char *s)
{
    unsigned int h = 2166136261u;
    if (!s)
        return 0u;
    while (*s)
    {
        unsigned char c = (unsigned char)*s++;
        if (c >= 'A' && c <= 'Z')
            c = (unsigned char)(c + 32);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')
        {
            h ^= (unsigned int)c;
            h *= 16777619u;
        }
    }
    return h;
}

qboolean JB_NavTrickHasPerformer(const jb_trick_meta_t *tm, const char *slug)
{
    unsigned int h;
    int i;
    if (!tm || !slug || !slug[0] || tm->num_performers == 0)
        return false;
    h = JB_HashSlug(slug);
    if (!h)
        return false;
    for (i = 0; i < (int)tm->num_performers && i < JB_MAX_TRICK_PERFORMERS; i++)
    {
        if (tm->performer_hashes[i] == h)
            return true;
    }
    return false;
}

static void jb_trick_add_performer_hash(jb_trick_meta_t *tm, unsigned int h)
{
    int i;
    if (!tm || !h)
        return;
    for (i = 0; i < (int)tm->num_performers && i < JB_MAX_TRICK_PERFORMERS; i++)
    {
        if (tm->performer_hashes[i] == h)
            return;
    }
    if (tm->num_performers < JB_MAX_TRICK_PERFORMERS)
        tm->performer_hashes[tm->num_performers++] = h;
}

qboolean JB_NavIsTrickTaboo(const jb_bot_t *b, int trick_idx)
{
    int i;
    if (!b || trick_idx < 0)
        return false;
    for (i = 0; i < JB_MAX_TRICK_TRACK; i++)
    {
        if (b->trick_track[i].trick_idx == trick_idx &&
            b->trick_track[i].taboo_until > level.time)
        {
            return true;
        }
    }
    return false;
}

void JB_NavRecordTrickResult(jb_bot_t *b, int trick_idx, qboolean landed)
{
    int i, slot = -1;
    float earliest = 1e9f;
    if (!b || trick_idx < 0)
        return;

    for (i = 0; i < JB_MAX_TRICK_TRACK; i++)
    {
        if (b->trick_track[i].trick_idx == trick_idx &&
            (b->trick_track[i].attempts > 0 || b->trick_track[i].taboo_until > level.time))
        {
            slot = i;
            break;
        }
    }
    if (slot < 0)
    {
        for (i = 0; i < JB_MAX_TRICK_TRACK; i++)
        {
            if (b->trick_track[i].attempts == 0 && b->trick_track[i].taboo_until <= level.time)
            {
                slot = i;
                break;
            }
            if (b->trick_track[i].taboo_until < earliest)
            {
                earliest = b->trick_track[i].taboo_until;
                slot = i;
            }
        }
        if (slot < 0)
            slot = 0;
        b->trick_track[slot].trick_idx = trick_idx;
        b->trick_track[slot].attempts = 0;
        b->trick_track[slot].taboo_until = 0.0f;
    }

    if (landed)
    {
        b->trick_track[slot].attempts = 0;
        b->trick_track[slot].taboo_until = 0.0f;
    }
    else
    {
        int max_att = 1;
        qboolean is_sig = (trick_idx < jb_nav.num_tricks)
            ? JB_NavTrickHasPerformer(&jb_nav.tricks[trick_idx], b->profile.slug) : false;
        if (is_sig || b->profile.movement_tech >= 0.60f)
            max_att = 2;
        b->trick_track[slot].attempts++;
        if (b->trick_track[slot].attempts >= max_att)
        {
            b->trick_track[slot].taboo_until = level.time + 15.0f;
            b->trick_track[slot].attempts = 0;
        }
    }
}

static void jb_nav_add_edge_ex(int from, int to, byte move_type, qboolean is_hint, float launch_yaw, float launch_speed)
{
    jb_node_t *n;
    jb_edge_t *e;
    float d, max_d;

    if (!jb_nav.nodes || from < 0 || to < 0 || from == to ||
        from >= jb_nav.num_nodes || to >= jb_nav.num_nodes)
        return;

    d = jb_dist3d(jb_nav.nodes[from].origin, jb_nav.nodes[to].origin);
    max_d = (move_type == JB_EDGE_TELEPORT) ? 16384.0f :
            ((move_type == JB_EDGE_JUMP || move_type == JB_EDGE_DROP || move_type == JB_EDGE_TRICK) ? 660.0f : 520.0f);
    if (d < 4.0f || d > max_d)
        return;

    e = jb_nav_find_edge(from, to);
    if (e)
    {
        /* Never downgrade an existing protected or JB_EDGE_TRICK edge with a generic edge */
        if (move_type != JB_EDGE_TRICK && (e->move_type == JB_EDGE_TRICK || (e->flags & JB_EF_PROTECTED)))
            return;
        if (!is_hint)
        {
            e->is_hint = 0;
            e->move_type = move_type;
            if (launch_speed > 1.0f)
            {
                if (e->launch_speed <= 1.0f)
                {
                    e->launch_yaw = JB_AngleMod(launch_yaw);
                    e->launch_speed = launch_speed;
                }
                else
                {
                    /* Smoothly average verified launch parameters */
                    float dy = JB_AngleDiff(launch_yaw, e->launch_yaw);
                    e->launch_yaw = JB_AngleMod(e->launch_yaw + dy * 0.35f);
                    e->launch_speed = e->launch_speed * 0.65f + launch_speed * 0.35f;
                }
            }
            if (e->successes < 60000)
                e->successes++;
            jb_nav.nodes[from].flags |= JB_NF_VERIFIED;
            jb_nav.nodes[to].flags |= JB_NF_VERIFIED;
            jb_nav.dirty = true;
        }
        return;
    }

    n = &jb_nav.nodes[from];
    if (n->num_edges >= JB_MAX_EDGES)
    {
        /* Replace worst failing non-protected hint edge if available */
        int i, worst = -1;
        for (i = 0; i < n->num_edges; i++)
        {
            if (n->edges[i].flags & JB_EF_PROTECTED)
                continue;
            if (n->edges[i].is_hint && (worst < 0 || n->edges[i].failures > n->edges[worst].failures))
                worst = i;
        }
        if (worst < 0 || is_hint)
            return;
        e = &n->edges[worst];
    }
    else
    {
        e = &n->edges[n->num_edges++];
    }

    e->to = to;
    e->move_type = move_type;
    e->is_hint = is_hint ? 1 : 0;
    e->flags = 0;
    e->pad = 0;
    e->trick_idx = -1;
    e->successes = is_hint ? 0 : 1;
    e->failures = 0;
    e->dist = (move_type == JB_EDGE_TELEPORT) ? 60.0f : d;
    e->launch_yaw = JB_AngleMod(launch_yaw);
    e->launch_speed = launch_speed;
    if (!is_hint)
        jb_nav.dirty = true;
}

static void jb_nav_add_edge(int from, int to, byte move_type, qboolean is_hint)
{
    jb_nav_add_edge_ex(from, to, move_type, is_hint, 0.0f, 0.0f);
}

static void jb_nav_set_trick_edge(int from, int to, short trick_idx, float launch_yaw, float launch_speed, qboolean protected_edge)
{
    jb_node_t *n;
    jb_edge_t *e;
    float d;

    if (!jb_nav.nodes || from < 0 || to < 0 || from == to ||
        from >= jb_nav.num_nodes || to >= jb_nav.num_nodes)
        return;

    d = jb_dist3d(jb_nav.nodes[from].origin, jb_nav.nodes[to].origin);
    if (d < 4.0f || d > 720.0f)
        return;

    e = jb_nav_find_edge(from, to);
    if (!e)
    {
        n = &jb_nav.nodes[from];
        if (n->num_edges >= JB_MAX_EDGES)
        {
            int i, worst = -1;
            for (i = 0; i < n->num_edges; i++)
            {
                if (n->edges[i].flags & JB_EF_PROTECTED)
                    continue;
                if (worst < 0 ||
                    (n->edges[i].is_hint && !n->edges[worst].is_hint) ||
                    n->edges[i].successes < n->edges[worst].successes)
                {
                    worst = i;
                }
            }
            if (worst < 0)
                return;
            e = &n->edges[worst];
        }
        else
        {
            e = &n->edges[n->num_edges++];
        }
        memset(e, 0, sizeof(*e));
        e->to = to;
    }

    e->move_type = JB_EDGE_TRICK;
    e->is_hint = 0;
    if (protected_edge)
        e->flags |= JB_EF_PROTECTED;
    e->trick_idx = trick_idx;
    if (e->successes < 2)
        e->successes = 2;
    e->failures = 0;
    e->dist = d;
    e->launch_yaw = JB_AngleMod(launch_yaw);
    e->launch_speed = launch_speed;
    jb_nav.nodes[from].flags |= JB_NF_VERIFIED;
    jb_nav.nodes[to].flags |= JB_NF_VERIFIED;
    jb_nav.dirty = true;
}

int JB_NavAddTrickEdge(int takeoff_node, int air_node, int landing_node, const jb_trick_meta_t *meta, qboolean protected_edge)
{
    int tidx = -1, i;
    jb_trick_meta_t *dst;

    if (!jb_nav.nodes || !meta || takeoff_node < 0 || landing_node < 0 ||
        takeoff_node >= jb_nav.num_nodes || landing_node >= jb_nav.num_nodes ||
        takeoff_node == landing_node)
        return -1;

    /* Reuse matching existing trick record (merging performers) */
    for (i = 0; i < jb_nav.num_tricks; i++)
    {
        if (jb_dist3d(jb_nav.tricks[i].takeoff_pos, meta->takeoff_pos) < 56.0f &&
            jb_dist3d(jb_nav.tricks[i].landing_pos, meta->landing_pos) < 64.0f)
        {
            tidx = i;
            break;
        }
    }
    if (tidx < 0)
    {
        if (jb_nav.num_tricks >= JB_MAX_TRICKS)
            return -1;
        tidx = jb_nav.num_tricks++;
        jb_nav.tricks[tidx] = *meta;
    }
    else
    {
        dst = &jb_nav.tricks[tidx];
        for (i = 0; i < (int)meta->num_performers && i < JB_MAX_TRICK_PERFORMERS; i++)
            jb_trick_add_performer_hash(dst, meta->performer_hashes[i]);
        if (meta->from_jbt && !dst->from_jbt)
        {
            /* Keep higher-precision .jbt coordinates while preserving merged performers */
            VectorCopy(meta->runup_pos, dst->runup_pos);
            VectorCopy(meta->takeoff_pos, dst->takeoff_pos);
            VectorCopy(meta->apex_pos, dst->apex_pos);
            VectorCopy(meta->landing_pos, dst->landing_pos);
            dst->subtype = meta->subtype;
            dst->launch_yaw = meta->launch_yaw;
            dst->launch_speed = meta->launch_speed;
            dst->launch_vz = meta->launch_vz;
            dst->from_jbt = 1;
        }
    }

    if (air_node >= 0 && air_node < jb_nav.num_nodes &&
        air_node != takeoff_node && air_node != landing_node)
    {
        vec3_t to_land;
        float land_yaw;
        VectorSubtract(jb_nav.nodes[landing_node].origin, jb_nav.nodes[air_node].origin, to_land);
        to_land[2] = 0.0f;
        land_yaw = (VectorLength(to_land) > 4.0f) ? JB_AngleMod(vectoyaw(to_land)) : meta->launch_yaw;
        jb_nav_set_trick_edge(takeoff_node, air_node, (short)tidx, meta->launch_yaw, meta->launch_speed, protected_edge);
        jb_nav_set_trick_edge(air_node, landing_node, (short)tidx, land_yaw, meta->launch_speed, protected_edge);
    }
    else
    {
        jb_nav_set_trick_edge(takeoff_node, landing_node, (short)tidx, meta->launch_yaw, meta->launch_speed, protected_edge);
    }
    return tidx;
}

void JB_NavRecordEdgeResult(int from_node, int to_node, qboolean success)
{
    jb_edge_t *e = jb_nav_find_edge(from_node, to_node);
    if (!e)
        return;
    if (success)
    {
        e->is_hint = 0;
        if (e->successes < 60000)
            e->successes++;
        if (e->failures > 0)
            e->failures--;
        jb_nav.dirty = true;
    }
    else
    {
        /* Human-recorded & demo-seeded (.jbt) trick edges are protected and NEVER pruned on bot whiffs! */
        if (e->flags & JB_EF_PROTECTED)
            return;
        if (e->failures < 1000)
            e->failures++;
        /* Prune dead .nod hint links quickly (2 failures) & unreliable learned edges (4+ failures) */
        if ((e->is_hint && e->failures >= 2) ||
            (!e->is_hint && e->failures >= 4 && e->failures > e->successes * 2))
        {
            jb_node_t *n = &jb_nav.nodes[from_node];
            int idx = (int)(e - n->edges);
            if (idx >= 0 && idx < n->num_edges)
            {
                n->edges[idx] = n->edges[n->num_edges - 1];
                n->num_edges--;
            }
        }
        jb_nav.dirty = true;
    }
}

static int jb_nav_find_nearest_ex(vec3_t pos, float max_dist, qboolean require_los, edict_t *passent, qboolean allow_air_only)
{
    int cx, cy, dx, dy;
    float minx = jb_nav.bounds_min[0] - 512.0f;
    float miny = jb_nav.bounds_min[1] - 512.0f;
    float spanx = (jb_nav.bounds_max[0] - jb_nav.bounds_min[0]) + 1024.0f;
    float spany = (jb_nav.bounds_max[1] - jb_nav.bounds_min[1]) + 1024.0f;
    int best = -1;
    float best_d2 = max_dist * max_dist;
    int rx, ry;

    if (!jb_nav.nodes || !jb_nav.grid_next || jb_nav.num_nodes <= 0)
        return -1;

    if (spanx < 512.0f) spanx = 4096.0f;
    if (spany < 512.0f) spany = 4096.0f;
    cx = (int)(((pos[0] - minx) / spanx) * JB_GRID_DIM);
    cy = (int)(((pos[1] - miny) / spany) * JB_GRID_DIM);
    if (cx < 0) cx = 0; if (cx >= JB_GRID_DIM) cx = JB_GRID_DIM - 1;
    if (cy < 0) cy = 0; if (cy >= JB_GRID_DIM) cy = JB_GRID_DIM - 1;

    rx = (int)(max_dist / (spanx / JB_GRID_DIM)) + 1;
    ry = (int)(max_dist / (spany / JB_GRID_DIM)) + 1;
    if (rx > 16) rx = 16;
    if (ry > 16) ry = 16;

    for (dy = -ry; dy <= ry; dy++)
    {
        int ny = cy + dy;
        if (ny < 0 || ny >= JB_GRID_DIM) continue;
        for (dx = -rx; dx <= rx; dx++)
        {
            int nx = cx + dx;
            int idx;
            if (nx < 0 || nx >= JB_GRID_DIM) continue;
            for (idx = jb_nav.grid_head[ny * JB_GRID_DIM + nx]; idx >= 0; idx = jb_nav.grid_next[idx])
            {
                vec3_t diff;
                float d2;
                qboolean is_air = (jb_nav.nodes[idx].type == JB_NODE_AIR);
                if (allow_air_only ? !is_air : is_air)
                    continue;
                VectorSubtract(jb_nav.nodes[idx].origin, pos, diff);
                /* Hard floor-separation cap for grounded nodes: NEVER snap an item/bot to a node
                 * on another floor 80-180u above/below (fixes team_jf HMG & green_river Z-traps!) */
                if (!allow_air_only && fabsf(diff[2]) > 72.0f)
                    continue;
                /* Weight vertical separation higher for grounded nodes so bots stay on the right floor */
                d2 = diff[0] * diff[0] + diff[1] * diff[1] + (diff[2] * diff[2] * (allow_air_only ? 1.0f : 3.5f));
                if (d2 >= best_d2)
                    continue;
                if (require_los)
                {
                    vec3_t a, b;
                    trace_t tr;
                    VectorCopy(pos, a); a[2] += 16.0f;
                    VectorCopy(jb_nav.nodes[idx].origin, b); b[2] += 16.0f;
                    tr = gi.trace(a, vec3_origin, vec3_origin, b, passent, MASK_SOLID);
                    if (tr.fraction < 1.0f)
                        continue;
                }
                best_d2 = d2;
                best = idx;
            }
        }
    }
    return best;
}

int JB_NavFindNearestNode(vec3_t pos, float max_dist, qboolean require_los, edict_t *passent)
{
    return jb_nav_find_nearest_ex(pos, max_dist, require_los, passent, false);
}

/* =========================================================================
 * Item Classification & Honest Discovery Registry
 * ========================================================================= */
static void jb_classify_entity(const edict_t *ent, byte *kind_out, byte *team_out, byte *wslot_out, byte *aslot_out, float *respawn_out)
{
    const char *cn = ent->classname;
    *kind_out = JB_ITEM_NONE;
    *team_out = 0;
    *wslot_out = 0;
    *aslot_out = 0;
    *respawn_out = 30.0f;

    if (!cn)
        return;

    if (strcmp(cn, "dm_safebag") == 0)
    {
        *kind_out = (ent->style == 1) ? JB_ITEM_SAFE_DRAGONS : JB_ITEM_SAFE_NIKKI;
        *team_out = (byte)ent->style;
        *respawn_out = 0.0f;
        return;
    }
    if (strcmp(cn, "dm_cashspawn") == 0)
    {
        *kind_out = JB_ITEM_CASH_SPAWN;
        *respawn_out = g_cashspawndelay ? g_cashspawndelay->value : 5.0f;
        return;
    }
    if (strncmp(cn, "item_cash", 9) == 0)
    {
        *kind_out = JB_ITEM_CASH_LOOSE;
        *respawn_out = 0.0f;
        return;
    }

    if (strcmp(cn, "weapon_heavymachinegun") == 0 || strcmp(cn, "weapon_heavymachinegun_e") == 0)
    {
        *kind_out = JB_ITEM_HMG;
        *wslot_out = JB_W_HMG;
        *respawn_out = 30.0f;
        return;
    }
    if (strcmp(cn, "hmg_mod_cooling") == 0 || strcmp(cn, "hmg_mod_colling") == 0 ||
        strcmp(cn, "item_hmg_mod_cooling") == 0 ||
        (ent->item && ent->item->pickup_name && !Q_stricmp(ent->item->pickup_name, "Pistol_Mods") && ent->count == 4))
    {
        *kind_out = JB_ITEM_HMG_COOLING;
        *wslot_out = JB_W_HMG;
        *respawn_out = 30.0f;
        return;
    }
    if (strcmp(cn, "item_armor_jacket_heavy") == 0) { *kind_out = JB_ITEM_ARMOR_HEAVY; *aslot_out = 1; *respawn_out = 45.0f; return; }
    if (strcmp(cn, "item_armor_helmet_heavy") == 0) { *kind_out = JB_ITEM_ARMOR_HEAVY; *aslot_out = 0; *respawn_out = 45.0f; return; }
    if (strcmp(cn, "item_armor_legs_heavy") == 0)   { *kind_out = JB_ITEM_ARMOR_HEAVY; *aslot_out = 2; *respawn_out = 45.0f; return; }
    if (strcmp(cn, "item_armor_jacket") == 0)       { *kind_out = JB_ITEM_ARMOR_LIGHT; *aslot_out = 1; *respawn_out = 45.0f; return; }
    if (strcmp(cn, "item_armor_helmet") == 0)       { *kind_out = JB_ITEM_ARMOR_LIGHT; *aslot_out = 0; *respawn_out = 45.0f; return; }
    if (strcmp(cn, "item_armor_legs") == 0)         { *kind_out = JB_ITEM_ARMOR_LIGHT; *aslot_out = 2; *respawn_out = 45.0f; return; }

    if (strncmp(cn, "item_health", 11) == 0 || strcmp(cn, "item_adrenaline") == 0)
    {
        *kind_out = JB_ITEM_HEALTH;
        *respawn_out = 30.0f;
        return;
    }

    if (strncmp(cn, "weapon_tommygun", 15) == 0)        { *kind_out = JB_ITEM_WEAPON; *wslot_out = JB_W_TOMMY; return; }
    if (strncmp(cn, "weapon_shotgun", 14) == 0)         { *kind_out = JB_ITEM_WEAPON; *wslot_out = JB_W_SHOTGUN; return; }
    if (strncmp(cn, "weapon_bazooka", 14) == 0)         { *kind_out = JB_ITEM_WEAPON; *wslot_out = JB_W_BAZOOKA; return; }
    if (strncmp(cn, "weapon_flamethrower", 19) == 0)    { *kind_out = JB_ITEM_WEAPON; *wslot_out = JB_W_FLAME; return; }
    if (strncmp(cn, "weapon_grenadelauncher", 22) == 0) { *kind_out = JB_ITEM_WEAPON; *wslot_out = JB_W_GRENADE; return; }
    if (strncmp(cn, "weapon_pistol", 13) == 0 || strcmp(cn, "weapon_spistol") == 0) { *kind_out = JB_ITEM_WEAPON; *wslot_out = JB_W_PISTOL; return; }

    if (strcmp(cn, "ammo_308") == 0)       { *kind_out = JB_ITEM_AMMO; *wslot_out = JB_W_HMG; return; }
    if (strcmp(cn, "ammo_cylinder") == 0)  { *kind_out = JB_ITEM_AMMO; *wslot_out = JB_W_TOMMY; return; }
    if (strcmp(cn, "ammo_bullets") == 0)   { *kind_out = JB_ITEM_AMMO; *wslot_out = JB_W_TOMMY; return; }
    if (strcmp(cn, "ammo_shells") == 0)    { *kind_out = JB_ITEM_AMMO; *wslot_out = JB_W_SHOTGUN; return; }
    if (strcmp(cn, "ammo_rockets") == 0)   { *kind_out = JB_ITEM_AMMO; *wslot_out = JB_W_BAZOOKA; return; }
    if (strcmp(cn, "ammo_flametank") == 0) { *kind_out = JB_ITEM_AMMO; *wslot_out = JB_W_FLAME; return; }
    if (strcmp(cn, "ammo_grenades") == 0)  { *kind_out = JB_ITEM_AMMO; *wslot_out = JB_W_GRENADE; return; }
    if (strcmp(cn, "item_pack") == 0)      { *kind_out = JB_ITEM_AMMO; *wslot_out = JB_W_HMG; return; }
}

static unsigned int jb_compute_map_hash(const char *mapname)
{
    unsigned int h = 2166136261u;
    int i, count = 0;

    h = fnv1a_bytes(h, mapname, strlen(mapname));
    for (i = 1; i < globals.num_edicts; i++)
    {
        edict_t *e = &g_edicts[i];
        byte kind, team, ws, as;
        float resp;
        if (!e->inuse || !e->classname)
            continue;
        if (jb_is_spawn_classname(e->classname))
        {
            h = fnv1a_int(h, (int)(e->s.origin[0] / 16.0f));
            h = fnv1a_int(h, (int)(e->s.origin[1] / 16.0f));
            h = fnv1a_int(h, (int)(e->s.origin[2] / 16.0f));
            count++;
        }
        else
        {
            jb_classify_entity(e, &kind, &team, &ws, &as, &resp);
            if (kind != JB_ITEM_NONE && kind != JB_ITEM_CASH_LOOSE)
            {
                h = fnv1a_int(h, (int)kind);
                h = fnv1a_int(h, (int)(e->s.origin[0] / 16.0f));
                h = fnv1a_int(h, (int)(e->s.origin[1] / 16.0f));
                count++;
            }
        }
    }
    h = fnv1a_int(h, count);
    return h;
}

/* Parabolic multi-stage ballistic jump-pad simulator (matches g_trigger.c:441 v = movedir * speed * 10
 * under sv_gravity, automatically chaining mid-air trigger_push booster relays like team_terra_firma_b12
 * PAD#5->PAD#1->Dragons balcony & PAD#3->PAD#4->Nikki balcony, plus direct pads like PAD#2 & embm_b10!) */
static qboolean jb_sim_push_pad_landing(int start_pi, vec3_t out_land_pos, qboolean *out_hit_hazard)
{
    static const vec3_t pmins = { -14.0f, -14.0f, -24.0f };
    static const vec3_t pmaxs = {  14.0f,  14.0f,  32.0f };
    vec3_t pos, vel;
    float grav = (sv_gravity && sv_gravity->value > 100.0f) ? sv_gravity->value : 800.0f;
    float dt = 0.04f;
    float pad_h;
    int step, pj, hi;
    qboolean started_in_water = false;
    qboolean exited_water = true;

    if (out_hit_hazard)
        *out_hit_hazard = false;
    if (start_pi < 0 || start_pi >= jb_nav.num_push_pads)
        return false;

    VectorCopy(jb_nav.push_pads[start_pi].center, pos);
    pad_h = jb_nav.push_pads[start_pi].maxs[2] - jb_nav.push_pads[start_pi].mins[2];
    pos[2] = (pad_h <= 24.0f) ? (jb_nav.push_pads[start_pi].maxs[2] + 18.0f)
                              : (jb_nav.push_pads[start_pi].mins[2] + 24.0f);
    if (pos[2] < jb_nav.push_pads[start_pi].mins[2] + 24.0f)
        pos[2] = jb_nav.push_pads[start_pi].mins[2] + 24.0f;

    if (gi.pointcontents && (gi.pointcontents(pos) & MASK_WATER))
    {
        started_in_water = true;
        exited_water = false;
    }

    VectorScale(jb_nav.push_pads[start_pi].movedir, jb_nav.push_pads[start_pi].speed * 10.0f, vel);

    for (step = 0; step < 90; step++)
    {
        vec3_t next_pos;
        trace_t tr;
        int tmask = exited_water ? (MASK_SOLID | MASK_WATER) : MASK_SOLID;

        next_pos[0] = pos[0] + vel[0] * dt;
        next_pos[1] = pos[1] + vel[1] * dt;
        next_pos[2] = pos[2] + (vel[2] - 0.5f * grav * dt) * dt;
        vel[2] -= grav * dt;

        tr = gi.trace(pos, (vec_t *)pmins, (vec_t *)pmaxs, next_pos, jb_nav.push_pads[start_pi].ent, tmask);
        if (tr.startsolid)
            return false;

        if (tr.fraction < 1.0f)
        {
            if (exited_water &&
                ((tr.contents & (MASK_WATER | CONTENTS_LAVA | CONTENTS_SLIME)) ||
                 (gi.pointcontents(tr.endpos) & (MASK_WATER | CONTENTS_LAVA | CONTENTS_SLIME))))
            {
                if (tr.contents & (CONTENTS_LAVA | CONTENTS_SLIME))
                {
                    if (out_hit_hazard) *out_hit_hazard = true;
                }
                return false;
            }
            if (tr.plane.normal[2] >= 0.7f && step >= 3)
            {
                if (!started_in_water || exited_water)
                {
                    VectorCopy(tr.endpos, out_land_pos);
                    return true;
                }
                return false;
            }
            /* Glancing wall/ceiling brush hit: slide velocity along plane just like Q2 PM_StepSlideMove */
            {
                float vn = DotProduct(vel, tr.plane.normal);
                if (vn < 0.0f)
                    VectorMA(vel, -vn, tr.plane.normal, vel);
                VectorMA(tr.endpos, 0.5f, tr.plane.normal, pos);
            }
        }
        else
        {
            VectorCopy(next_pos, pos);
        }

        if (!exited_water && gi.pointcontents &&
            !(gi.pointcontents(pos) & MASK_WATER) &&
            !(gi.pointcontents(tv(pos[0], pos[1], pos[2] + pmins[2] - 4.0f)) & MASK_WATER))
        {
            exited_water = true;
        }

        /* Check lethal trigger_hurt overlap along the ballistic arc */
        for (hi = 1; hi < globals.num_edicts; hi++)
        {
            edict_t *he = &g_edicts[hi];
            if (!he->inuse || !he->classname || he->dmg < 50 || strncmp(he->classname, "trigger_hurt", 12) != 0)
                continue;
            if (pos[0] + pmaxs[0] >= he->absmin[0] && pos[0] + pmins[0] <= he->absmax[0] &&
                pos[1] + pmaxs[1] >= he->absmin[1] && pos[1] + pmins[1] <= he->absmax[1] &&
                pos[2] + pmaxs[2] >= he->absmin[2] && pos[2] + pmins[2] <= he->absmax[2])
            {
                if (out_hit_hazard) *out_hit_hazard = true;
                return false;
            }
        }

        /* Real Kingpin SV_TouchLinks physics: trigger_push_touch refreshes velocity on EVERY tick
         * in edict order while overlapping any trigger_push volume (handles long wind-tunnels,
         * discrete 2-stage mid-air booster relays, AND overlapping underwater 2-stage geysers!) */
        for (pj = 0; pj < jb_nav.num_push_pads; pj++)
        {
            if (jb_nav.push_pads[pj].is_hazard)
                continue;
            if (pos[0] + pmaxs[0] >= jb_nav.push_pads[pj].mins[0] && pos[0] + pmins[0] <= jb_nav.push_pads[pj].maxs[0] &&
                pos[1] + pmaxs[1] >= jb_nav.push_pads[pj].mins[1] && pos[1] + pmins[1] <= jb_nav.push_pads[pj].maxs[1] &&
                pos[2] + pmaxs[2] >= jb_nav.push_pads[pj].mins[2] && pos[2] + pmins[2] <= jb_nav.push_pads[pj].maxs[2])
            {
                VectorScale(jb_nav.push_pads[pj].movedir, jb_nav.push_pads[pj].speed * 10.0f, vel);
            }
        }
    }
    return false;
}

void JB_NavLinkLiveItems(void)
{
    int i, j;

    /* Clear stale entity pointers */
    for (j = 0; j < jb_nav.num_items; j++)
        jb_nav.items[j].ent = NULL;

    jb_nav.has_safe[1] = false;
    jb_nav.has_safe[2] = false;
    jb_nav.safe_ent[1] = NULL;
    jb_nav.safe_ent[2] = NULL;
    jb_nav.num_safes = 0;
    jb_nav.num_push_pads = 0;
    jb_nav.num_elevators = 0;

    for (i = 1; i < globals.num_edicts; i++)
    {
        edict_t *e = &g_edicts[i];
        byte kind, team, ws, as;
        float resp;
        int matched = -1;
        vec3_t item_pos;

        if (!e->inuse || !e->classname)
            continue;
        /* Skip temporary dropped items in permanent registry */
        if (e->spawnflags & (DROPPED_ITEM | DROPPED_PLAYER_ITEM))
            continue;
        /* Skip upside-down decorative mirror reflection items beneath glass floors (e.g. 3dmark_hw_b1) */
        if (fabsf(e->s.angles[0]) > 120.0f || fabsf(e->s.angles[2]) > 120.0f)
            continue;

        jb_classify_entity(e, &kind, &team, &ws, &as, &resp);
        if (kind == JB_ITEM_NONE || kind == JB_ITEM_CASH_LOOSE)
            continue;

        if (kind == JB_ITEM_SAFE_DRAGONS || kind == JB_ITEM_SAFE_NIKKI)
        {
            int st = (kind == JB_ITEM_SAFE_DRAGONS) ? 1 : 2;
            if (!jb_nav.has_safe[st])
            {
                jb_nav.has_safe[st] = true;
                VectorCopy(e->s.origin, jb_nav.safe_pos[st]);
                jb_nav.safe_ent[st] = e;
            }
            if (jb_nav.num_safes < JB_MAX_SAFES)
            {
                int si = jb_nav.num_safes++;
                memset(&jb_nav.safes[si], 0, sizeof(jb_nav.safes[si]));
                jb_nav.safes[si].ent = e;
                VectorCopy(e->s.origin, jb_nav.safes[si].origin);
                jb_nav.safes[si].team = st;
            }
        }

        /* Project sky-mounted/chute dm_cashspawn straight down (-4096z) using a 5x5 {-128,-64,0,+64,+128}
         * XY grid and pick the LOWEST non-hazard walkable floor so narrow beams OR wide canopies
         * (e.g. team_sr z=476 rafter, team_rc 128x128 z=-384 canopy over z=-488 street) never trap
         * dm_cashspawn mid-air — without ever piercing solid island floors (team_embm_b10)! */
        VectorCopy(e->s.origin, item_pos);
        if (kind == JB_ITEM_CASH_SPAWN)
        {
            static const float g_off[5] = { 0.0f, -64.0f, 64.0f, -128.0f, 128.0f };
            int gx, gy;
            qboolean found_floor = false;
            float best_z = 1e9f;
            vec3_t best_pos;

            VectorCopy(e->s.origin, best_pos);
            for (gx = 0; gx < 5; gx++)
            {
                for (gy = 0; gy < 5; gy++)
                {
                    vec3_t drop_start, drop_end;
                    trace_t htr, dtr;
                    VectorSet(drop_start, e->s.origin[0] + g_off[gx], e->s.origin[1] + g_off[gy], e->s.origin[2]);
                    if (gx != 0 || gy != 0)
                    {
                        htr = gi.trace(e->s.origin, vec3_origin, vec3_origin, drop_start, e, MASK_SOLID);
                        if (htr.startsolid || htr.fraction < 1.0f)
                            continue;
                    }
                    VectorCopy(drop_start, drop_end);
                    drop_end[2] -= 4096.0f;
                    dtr = gi.trace(drop_start, vec3_origin, vec3_origin, drop_end, e, MASK_SOLID | MASK_WATER);
                    if (dtr.startsolid)
                    {
                        drop_start[2] -= 32.0f;
                        dtr = gi.trace(drop_start, vec3_origin, vec3_origin, drop_end, e, MASK_SOLID | MASK_WATER);
                    }
                    if (dtr.fraction < 1.0f && !dtr.startsolid &&
                        !(dtr.contents & (MASK_WATER | CONTENTS_LAVA | CONTENTS_SLIME)) &&
                        !(gi.pointcontents(dtr.endpos) & (MASK_WATER | CONTENTS_LAVA | CONTENTS_SLIME)))
                    {
                        if (!found_floor || dtr.endpos[2] < best_z)
                        {
                            best_z = dtr.endpos[2];
                            VectorCopy(dtr.endpos, best_pos);
                            best_pos[2] += 20.0f;
                            found_floor = true;
                        }
                    }
                }
            }
            if (found_floor)
                VectorCopy(best_pos, item_pos);
        }

        /* Try matching an already persisted item from .jbk */
        for (j = 0; j < jb_nav.num_items; j++)
        {
            if (jb_nav.items[j].kind == kind &&
                (jb_dist3d(jb_nav.items[j].origin, item_pos) < 48.0f ||
                 (kind == JB_ITEM_CASH_SPAWN && jb_dist2d(jb_nav.items[j].origin, item_pos) < 320.0f)))
            {
                matched = j;
                break;
            }
        }

        if (matched < 0 && jb_nav.num_items < JB_MAX_ITEMS_KNOWN)
        {
            jb_known_item_t *it = &jb_nav.items[jb_nav.num_items++];
            memset(it, 0, sizeof(*it));
            VectorCopy(item_pos, it->origin);
            it->kind = kind;
            it->team = team;
            it->weapon_slot = ws;
            it->armor_slot = as;
            it->respawn_interval = resp;
            /* Strict same-floor LOS node linking ONLY (<=104u vertical cap; wider fallback for floor-projected cash drops!) */
            {
                int nn = JB_NavFindNearestNode(item_pos, 220.0f, true, e);
                if (nn < 0 && kind == JB_ITEM_CASH_SPAWN)
                    nn = JB_NavFindNearestNode(item_pos, 340.0f, false, NULL);
                if (nn >= 0 && fabsf(jb_nav.nodes[nn].origin[2] - item_pos[2]) > 104.0f)
                    nn = -1;
                it->nearest_node = nn;
            }
            /* Honest discovery: team safes & mid-map cash drops are known at spawn (standard Bagman briefing). */
            it->discovered = (kind == JB_ITEM_SAFE_DRAGONS || kind == JB_ITEM_SAFE_NIKKI ||
                              kind == JB_ITEM_CASH_SPAWN) ? 1 : 0;
            it->available = 1;
            strncpy(it->classname, e->classname, sizeof(it->classname) - 1);
            it->ent = e;
        }
        else if (matched >= 0)
        {
            jb_nav.items[matched].ent = e;
            jb_nav.items[matched].available = 1;
            jb_nav.items[matched].next_expected_spawn = 0.0f;
            if (kind == JB_ITEM_CASH_SPAWN || kind == JB_ITEM_SAFE_DRAGONS || kind == JB_ITEM_SAFE_NIKKI)
            {
                VectorCopy(item_pos, jb_nav.items[matched].origin);
                jb_nav.items[matched].discovered = 1;
            }
            if (jb_nav.items[matched].nearest_node >= 0 && jb_nav.items[matched].nearest_node < jb_nav.num_nodes)
            {
                vec3_t a, b;
                trace_t ltr;
                int nn = jb_nav.items[matched].nearest_node;
                VectorCopy(item_pos, a); a[2] += 16.0f;
                VectorCopy(jb_nav.nodes[nn].origin, b); b[2] += 16.0f;
                ltr = gi.trace(a, vec3_origin, vec3_origin, b, e, MASK_SOLID);
                if (fabsf(jb_nav.nodes[nn].origin[2] - item_pos[2]) > 64.0f || ltr.fraction < 1.0f)
                    jb_nav.items[matched].nearest_node = -1;
            }
            if (jb_nav.items[matched].nearest_node < 0)
            {
                int nn = JB_NavFindNearestNode(item_pos, 220.0f, true, e);
                if (nn < 0 && kind == JB_ITEM_CASH_SPAWN)
                    nn = JB_NavFindNearestNode(item_pos, 340.0f, false, NULL);
                if (nn >= 0 && fabsf(jb_nav.nodes[nn].origin[2] - item_pos[2]) > 104.0f)
                    nn = -1;
                jb_nav.items[matched].nearest_node = nn;
            }
        }
    }

    /* Phase 2: Scan all safe-guarding doors, 1-2 hop button/trigger openers & trigger_push jump pads! */
    {
        int si, di, oi, pi;

        /* 1. Safe doors & openers (covers all 5 stock Bagman vaults, embm_b10 crushers & custom maps) */
        for (si = 0; si < jb_nav.num_safes; si++)
        {
            vec3_t spos;
            VectorCopy(jb_nav.safes[si].origin, spos);

            for (i = 1; i < globals.num_edicts && jb_nav.safes[si].num_doors < JB_MAX_SAFE_DOORS; i++)
            {
                edict_t *e = &g_edicts[i];
                vec3_t dc;
                qboolean is_start_open, is_crusher, overlaps_doorway, blocks_in_bottom;
                int dslot;

                if (!e->inuse || !e->classname)
                    continue;
                if (strcmp(e->classname, "func_door") != 0 && strcmp(e->classname, "func_door_rotating") != 0)
                    continue;

                if (e->absmax[0] > e->absmin[0] || e->absmax[1] > e->absmin[1] || e->absmax[2] > e->absmin[2])
                {
                    VectorAdd(e->absmin, e->absmax, dc);
                    VectorScale(dc, 0.5f, dc);
                }
                else
                {
                    VectorCopy(e->s.origin, dc);
                }

                if (jb_dist3d(dc, spos) > 320.0f)
                    continue;
                if (e->absmax[2] < spos[2] - 120.0f || e->absmin[2] > spos[2] + 220.0f)
                    continue;

                is_start_open = (e->spawnflags & DOOR_START_OPEN) ? true : false;
                is_crusher = (e->spawnflags & DOOR_CRUSHER) ? true : false;
                /* Geometric doorway-blockage check: stock vault doors cover [spos.z-12 .. spos.z+32] in STATE_BOTTOM,
                 * while open-by-default crushers (embm_b10 top jaw z=478..544, bot jaw z=284..350) leave z=350..478 clear! */
                overlaps_doorway = (e->absmin[2] <= spos[2] + 32.0f && e->absmax[2] >= spos[2] - 12.0f) ? true : false;
                blocks_in_bottom = (!is_start_open && overlaps_doorway) ? true : false;

                dslot = jb_nav.safes[si].num_doors++;
                jb_nav.safes[si].doors[dslot].ent = e;
                VectorCopy(dc, jb_nav.safes[si].doors[dslot].center);
                jb_nav.safes[si].doors[dslot].team = jb_nav.safes[si].team;
                jb_nav.safes[si].doors[dslot].blocks_in_bottom = blocks_in_bottom;
                jb_nav.safes[si].doors[dslot].is_crusher = is_crusher;
                jb_nav.safes[si].doors[dslot].wait = (e->wait > 0.0f) ? e->wait : 5.0f;
            }

            /* Back-trace 1-2 hops from each door's targetname through trigger_relay -> func_button / trigger_multiple */
            for (di = 0; di < jb_nav.safes[si].num_doors; di++)
            {
                edict_t *dent = jb_nav.safes[si].doors[di].ent;
                vec3_t dcenter;
                char match_names[8][64];
                int num_names = 0, ni;

                if (!dent || !dent->targetname || !dent->targetname[0])
                    continue;
                VectorCopy(jb_nav.safes[si].doors[di].center, dcenter);
                strncpy(match_names[num_names], dent->targetname, 63);
                match_names[num_names][63] = 0;
                num_names++;

                /* Collect any trigger_relay / trigger_once targeting this door (hop 1 -> hop 2) */
                for (i = 1; i < globals.num_edicts && num_names < 8; i++)
                {
                    edict_t *re = &g_edicts[i];
                    if (!re->inuse || !re->classname || !re->target || !re->targetname || !re->targetname[0])
                        continue;
                    if (Q_stricmp(re->target, dent->targetname) != 0)
                        continue;
                    if (strcmp(re->classname, "trigger_relay") == 0 || strcmp(re->classname, "trigger_once") == 0)
                    {
                        strncpy(match_names[num_names], re->targetname, 63);
                        match_names[num_names][63] = 0;
                        num_names++;
                    }
                }

                for (i = 1; i < globals.num_edicts && jb_nav.safes[si].num_openers < JB_MAX_SAFE_OPENERS; i++)
                {
                    edict_t *oe = &g_edicts[i];
                    qboolean matched_t = false, is_btn = false, is_trig = false, shootable = false, is_inside = false;
                    qboolean dup = false;
                    vec3_t oc;
                    int oslot;

                    if (!oe->inuse || !oe->classname || !oe->target || !oe->target[0])
                        continue;
                    for (ni = 0; ni < num_names; ni++)
                    {
                        if (Q_stricmp(oe->target, match_names[ni]) == 0)
                        {
                            matched_t = true;
                            break;
                        }
                    }
                    if (!matched_t)
                        continue;

                    if (strcmp(oe->classname, "func_button") == 0)
                    {
                        shootable = (oe->health > 0 || oe->takedamage == DAMAGE_YES) ? true : false;
                        if (!shootable && (!(oe->activate_flags & ACTIVATE_GENERAL) || (oe->targetname && oe->key != -1)))
                            continue;
                        is_btn = true;
                    }
                    else if (strcmp(oe->classname, "trigger_multiple") == 0)
                    {
                        if ((oe->spawnflags & 2) || (oe->spawnflags & 4)) /* NOT_PLAYER or disabled */
                            continue;
                        is_trig = true;
                    }
                    else
                    {
                        continue;
                    }

                    for (oi = 0; oi < jb_nav.safes[si].num_openers; oi++)
                    {
                        if (jb_nav.safes[si].openers[oi].ent == oe)
                        {
                            dup = true;
                            break;
                        }
                    }
                    if (dup)
                        continue;

                    if (oe->absmax[0] > oe->absmin[0] || oe->absmax[1] > oe->absmin[1] || oe->absmax[2] > oe->absmin[2])
                    {
                        VectorAdd(oe->absmin, oe->absmax, oc);
                        VectorScale(oc, 0.5f, oc);
                    }
                    else
                    {
                        VectorCopy(oe->s.origin, oc);
                    }

                    /* Classify inside-vault exit openers (e.g. inside trigger_multiple or team_rival safe2 inside button) */
                    if (!shootable)
                    {
                        float d_os = jb_dist3d(oc, spos);
                        float d_ds = jb_dist3d(dcenter, spos);
                        if (d_os < 260.0f && d_os <= d_ds + 36.0f)
                        {
                            trace_t itr = gi.trace(oc, vec3_origin, vec3_origin, spos, oe, MASK_SOLID);
                            if (itr.ent != dent)
                                is_inside = true;
                        }
                    }

                    oslot = jb_nav.safes[si].num_openers++;
                    jb_nav.safes[si].openers[oslot].ent = oe;
                    VectorCopy(oc, jb_nav.safes[si].openers[oslot].center);
                    jb_nav.safes[si].openers[oslot].is_button = is_btn;
                    jb_nav.safes[si].openers[oslot].shootable = shootable;
                    jb_nav.safes[si].openers[oslot].is_inside = is_inside;
                    jb_nav.safes[si].openers[oslot].wait = (oe->wait > 0.0f) ? oe->wait : 5.0f;
                    jb_nav.safes[si].openers[oslot].nearest_node = JB_NavFindNearestNode(oc, 240.0f, false, oe);
                    (void)is_trig;
                }
            }
        }

        /* 2. Scan all trigger_push jump pads & flag lethal trigger_hurt hazards (e.g. embm_b10 ceiling updraft!) */
        for (i = 1; i < globals.num_edicts && jb_nav.num_push_pads < JB_MAX_PUSH_PADS; i++)
        {
            edict_t *pe = &g_edicts[i];
            vec3_t pc, exp_min, exp_max, dest;
            qboolean is_haz = false;
            int k;

            if (!pe->inuse || !pe->classname || strcmp(pe->classname, "trigger_push") != 0)
                continue;
            if (pe->absmax[0] <= pe->absmin[0] && pe->absmax[1] <= pe->absmin[1])
                continue;

            VectorAdd(pe->absmin, pe->absmax, pc);
            VectorScale(pc, 0.5f, pc);

            VectorCopy(pe->absmin, exp_min);
            VectorCopy(pe->absmax, exp_max);
            VectorMA(pc, 420.0f, pe->movedir, dest);
            for (k = 0; k < 3; k++)
            {
                if (dest[k] < exp_min[k]) exp_min[k] = dest[k];
                if (dest[k] > exp_max[k]) exp_max[k] = dest[k];
            }

            /* Flag as lethal hazard if push volume/trajectory feeds a high-damage trigger_hurt */
            for (pi = 1; pi < globals.num_edicts; pi++)
            {
                edict_t *he = &g_edicts[pi];
                if (!he->inuse || !he->classname || strncmp(he->classname, "trigger_hurt", 12) != 0)
                    continue;
                if (he->dmg < 50)
                    continue;
                if (he->absmax[0] >= exp_min[0] && he->absmin[0] <= exp_max[0] &&
                    he->absmax[1] >= exp_min[1] && he->absmin[1] <= exp_max[1] &&
                    he->absmax[2] >= exp_min[2] && he->absmin[2] <= exp_max[2])
                {
                    is_haz = true;
                    break;
                }
            }

            pi = jb_nav.num_push_pads++;
            memset(&jb_nav.push_pads[pi], 0, sizeof(jb_nav.push_pads[pi]));
            jb_nav.push_pads[pi].ent = pe;
            VectorCopy(pc, jb_nav.push_pads[pi].center);
            VectorCopy(pe->absmin, jb_nav.push_pads[pi].mins);
            VectorCopy(pe->absmax, jb_nav.push_pads[pi].maxs);
            VectorCopy(pe->movedir, jb_nav.push_pads[pi].movedir);
            jb_nav.push_pads[pi].speed = (pe->speed > 0.0f) ? pe->speed : 1000.0f;
            jb_nav.push_pads[pi].is_hazard = is_haz;
            jb_nav.push_pads[pi].pad_node = -1;
            jb_nav.push_pads[pi].land_node = -1;
            /* Classify floating mid-air booster relays (no solid floor within 56u under center OR expanded corners!) */
            {
                float px[5], py[5];
                int rp;
                qboolean any_floor = false;
                px[0] = pc[0];              py[0] = pc[1];
                px[1] = pe->absmin[0] - 16; py[1] = pe->absmin[1] - 16;
                px[2] = pe->absmax[0] + 16; py[2] = pe->absmin[1] - 16;
                px[3] = pe->absmin[0] - 16; py[3] = pe->absmax[1] + 16;
                px[4] = pe->absmax[0] + 16; py[4] = pe->absmax[1] + 16;
                for (rp = 0; rp < 5; rp++)
                {
                    vec3_t rs, re;
                    trace_t rtr;
                    VectorSet(rs, px[rp], py[rp], pe->absmax[2] + 4.0f);
                    VectorSet(re, px[rp], py[rp], pe->absmin[2] - 56.0f);
                    rtr = gi.trace(rs, vec3_origin, vec3_origin, re, pe, MASK_SOLID);
                    if (rtr.startsolid || rtr.fraction < 1.0f)
                    {
                        any_floor = true;
                        break;
                    }
                }
                if (!any_floor)
                    jb_nav.push_pads[pi].is_relay = true;
            }
        }

        /* 3. Bridge misc_teleporter / trigger_teleport edicts into the nav graph (critical for embm_b10
         *    underground spawns z=-1360 -> upper deck z=128 AND mineycrafta_b1 portals!) */
        for (i = 1; i < globals.num_edicts; i++)
        {
            edict_t *te = &g_edicts[i];
            edict_t *de = NULL;
            vec3_t src_p, dst_p;
            int n_src, n_dst, k;

            if (!te->inuse || !te->classname || !te->target || !te->target[0])
                continue;
            if (strcmp(te->classname, "misc_teleporter") != 0 &&
                strcmp(te->classname, "trigger_teleport") != 0)
                continue;

            for (k = 1; k < globals.num_edicts; k++)
            {
                edict_t *cand = &g_edicts[k];
                if (!cand->inuse || !cand->targetname || !cand->targetname[0])
                    continue;
                if (Q_stricmp(cand->targetname, te->target) == 0)
                {
                    de = cand;
                    break;
                }
            }
            if (!de)
                continue;

            /* CRITICAL (g_misc.c:2463): misc_teleporter has solid=SOLID_BBOX, mins=(-32,-32,-24), maxs=(32,32,-16)!
             * Always use te->s.origin (standing floor height), NOT absmin/absmax midpoint inside the solid disc! */
            if (strcmp(te->classname, "misc_teleporter") == 0)
            {
                vec3_t fs, fe;
                trace_t ftr;
                VectorCopy(te->s.origin, src_p);
                /* If mapper sunk the disc below floor level (e.g. vip_office_cz_b14 / vip_farm_rescue_b6),
                 * lift src_p cleanly to standing height (floor + 24u) so nav bridging never starts in solid! */
                VectorSet(fs, src_p[0], src_p[1], src_p[2] + 52.0f);
                VectorSet(fe, src_p[0], src_p[1], src_p[2] - 40.0f);
                ftr = gi.trace(fs, vec3_origin, vec3_origin, fe, te, MASK_SOLID);
                if (!ftr.startsolid && ftr.fraction < 1.0f && (ftr.endpos[2] + 24.0f) > src_p[2])
                    src_p[2] = ftr.endpos[2] + 24.0f;
            }
            else if (te->absmax[0] > te->absmin[0] || te->absmax[1] > te->absmin[1])
            {
                VectorAdd(te->absmin, te->absmax, src_p);
                VectorScale(src_p, 0.5f, src_p);
                src_p[2] = te->absmin[2] + 24.0f;
            }
            else
            {
                VectorCopy(te->s.origin, src_p);
            }
            VectorCopy(de->s.origin, dst_p);

            /* Keep teleporter entrance node dead-center inside the trigger disc (<=16u, NEVER 60u outside!) */
            n_src = JB_NavFindNearestNode(src_p, 16.0f, true, te);
            if (n_src < 0)
                n_src = jb_nav_add_node(src_p, JB_NODE_WALK, JB_NF_VERIFIED);
            n_dst = JB_NavFindNearestNode(dst_p, 72.0f, true, de);
            if (n_dst < 0)
                n_dst = jb_nav_add_node(dst_p, JB_NODE_WALK, JB_NF_VERIFIED);

            if (n_src >= 0 && n_dst >= 0 && n_src != n_dst)
            {
                int ni, in_linked = 0, out_linked = 0;
                int near_in[3] = { -1, -1, -1 };
                float near_in_d[3] = { 420.0f, 420.0f, 420.0f };
                int near_out[3] = { -1, -1, -1 };
                float near_out_d[3] = { 420.0f, 420.0f, 420.0f };
                vec3_t src_eye, dst_eye;

                jb_nav_add_edge(n_src, n_dst, JB_EDGE_TELEPORT, false);
                VectorCopy(src_p, src_eye); src_eye[2] += 22.0f;
                VectorCopy(dst_p, dst_eye); dst_eye[2] += 22.0f;

                /* Connect teleporter entrance & exit cleanly using MASK_OPAQUE + passent=te so SOLID_BBOX never blocks! */
                for (ni = 0; ni < jb_nav.num_nodes; ni++)
                {
                    float d2, dz;
                    vec3_t n_eye;
                    trace_t ltr;
                    if (ni == n_src || ni == n_dst || jb_nav.nodes[ni].type == JB_NODE_AIR)
                        continue;
                    VectorCopy(jb_nav.nodes[ni].origin, n_eye);
                    n_eye[2] += 22.0f;

                    d2 = jb_dist2d(jb_nav.nodes[ni].origin, src_p);
                    dz = fabsf(jb_nav.nodes[ni].origin[2] - src_p[2]);
                    if (d2 < 420.0f && dz <= 72.0f)
                    {
                        ltr = gi.trace(n_eye, vec3_origin, vec3_origin, src_eye, te, MASK_OPAQUE);
                        if (ltr.fraction >= 0.96f || ltr.ent == te)
                        {
                            jb_nav_add_edge(ni, n_src, JB_EDGE_WALK, false);
                            jb_nav_add_edge(n_src, ni, JB_EDGE_WALK, false);
                            in_linked++;
                        }
                        else if (d2 < near_in_d[2])
                        {
                            int s;
                            for (s = 0; s < 3; s++)
                            {
                                if (d2 < near_in_d[s])
                                {
                                    int m;
                                    for (m = 2; m > s; m--) { near_in[m] = near_in[m - 1]; near_in_d[m] = near_in_d[m - 1]; }
                                    near_in[s] = ni; near_in_d[s] = d2;
                                    break;
                                }
                            }
                        }
                    }

                    d2 = jb_dist2d(jb_nav.nodes[ni].origin, dst_p);
                    dz = fabsf(jb_nav.nodes[ni].origin[2] - dst_p[2]);
                    if (d2 < 420.0f && dz <= 72.0f)
                    {
                        ltr = gi.trace(dst_eye, vec3_origin, vec3_origin, n_eye, de, MASK_OPAQUE);
                        if (ltr.fraction >= 0.96f || ltr.ent == de)
                        {
                            jb_nav_add_edge(n_dst, ni, JB_EDGE_WALK, false);
                            jb_nav_add_edge(ni, n_dst, JB_EDGE_WALK, false);
                            out_linked++;
                        }
                        else if (d2 < near_out_d[2])
                        {
                            int s;
                            for (s = 0; s < 3; s++)
                            {
                                if (d2 < near_out_d[s])
                                {
                                    int m;
                                    for (m = 2; m > s; m--) { near_out[m] = near_out[m - 1]; near_out_d[m] = near_out_d[m - 1]; }
                                    near_out[s] = ni; near_out_d[s] = d2;
                                    break;
                                }
                            }
                        }
                    }
                }
                /* Guarantee teleporter endpoints connect to closest nearby floor nodes if LOS grazed trim */
                if (in_linked == 0)
                {
                    for (k = 0; k < 2; k++)
                        if (near_in[k] >= 0) jb_nav_add_edge(near_in[k], n_src, JB_EDGE_WALK, false);
                }
                if (out_linked == 0)
                {
                    for (k = 0; k < 2; k++)
                        if (near_out[k] >= 0) jb_nav_add_edge(n_dst, near_out[k], JB_EDGE_WALK, false);
                }
            }
        }

        /* 4. Link upward/ballistic non-hazard floor trigger_push jump pads into the nav graph
         *    (multi-stage parabolic sim resolves team_terra_firma_b12 PAD#5->#1, PAD#3->#4, PAD#2 AND embm_b10!) */
        for (pi = 0; pi < jb_nav.num_push_pads; pi++)
        {
            vec3_t pad_p, pad_eye, probe_p, sim_land;
            int n_pad, n_land = -1, ni, pad_linked = 0;
            float best_ld = 480.0f, pad_h;
            qboolean sim_ok = false, sim_haz = false;

            if (jb_nav.push_pads[pi].is_hazard || jb_nav.push_pads[pi].is_relay ||
                jb_nav.push_pads[pi].movedir[2] < 0.18f || jb_nav.push_pads[pi].speed < 45.0f)
                continue;

            /* Place pad node at standing player origin at pad entrance (or swim-surface depth for
             * tall underwater geysers where the push shaft spans through the water surface!) */
            VectorCopy(jb_nav.push_pads[pi].center, pad_p);
            pad_h = jb_nav.push_pads[pi].maxs[2] - jb_nav.push_pads[pi].mins[2];
            pad_p[2] = (pad_h <= 24.0f) ? (jb_nav.push_pads[pi].maxs[2] + 18.0f)
                                        : (jb_nav.push_pads[pi].mins[2] + 24.0f);
            if (pad_p[2] < jb_nav.push_pads[pi].mins[2] + 24.0f)
                pad_p[2] = jb_nav.push_pads[pi].mins[2] + 24.0f;
            if (gi.pointcontents && (gi.pointcontents(pad_p) & MASK_WATER))
            {
                float pwz = 0.0f;
                if (jb_water_find_surface_z(pad_p, &pwz))
                {
                    float surf_z = pwz - 12.0f;
                    if (surf_z >= jb_nav.push_pads[pi].mins[2] + 16.0f &&
                        surf_z <= jb_nav.push_pads[pi].maxs[2] - 16.0f)
                        pad_p[2] = surf_z;
                }
            }
            VectorCopy(pad_p, pad_eye);
            pad_eye[2] += 16.0f;

            /* 4a. Exact parabolic multi-stage ballistic simulation (handles gravity & mid-air relays!) */
            sim_ok = jb_sim_push_pad_landing(pi, sim_land, &sim_haz);
            if (sim_haz)
            {
                jb_nav.push_pads[pi].is_hazard = true;
                continue;
            }
            if (sim_ok)
            {
                jb_nav.push_pads[pi].has_landing = true;
                VectorCopy(sim_land, jb_nav.push_pads[pi].landing_pos);
                /* If simulated arc reached a genuinely elevated deck (+48u above pad floor), link/create exact landing node! */
                if (sim_land[2] >= pad_p[2] + 48.0f)
                {
                    n_land = JB_NavFindNearestNode(sim_land, 160.0f, true, NULL);
                    if (n_land < 0)
                        n_land = jb_nav_add_node(sim_land, JB_NODE_WALK, JB_NF_VERIFIED);
                }
            }

            /* 4b. Fallback projection for elevated nodes / safes (preserves mock worlds without solid balconies!) */
            if (n_land < 0)
            {
                VectorMA(pad_p, 620.0f, jb_nav.push_pads[pi].movedir, probe_p);
                for (ni = 0; ni < jb_nav.num_nodes; ni++)
                {
                    float ld;
                    if (jb_nav.nodes[ni].type == JB_NODE_AIR)
                        continue;
                    if (jb_nav.nodes[ni].origin[2] < pad_p[2] + 64.0f)
                        continue;
                    ld = jb_dist3d(jb_nav.nodes[ni].origin, probe_p);
                    if (ld < best_ld)
                    {
                        best_ld = ld;
                        n_land = ni;
                    }
                }
            }
            if (n_land < 0)
            {
                /* Fallback: connect directly to a safe sitting along the pad's launch vector (embm_b10!) */
                for (si = 0; si < jb_nav.num_safes; si++)
                {
                    vec3_t to_s;
                    float sd;
                    if (jb_nav.safes[si].origin[2] < pad_p[2] + 64.0f)
                        continue;
                    VectorSubtract(jb_nav.safes[si].origin, pad_p, to_s);
                    sd = VectorLength(to_s);
                    if (sd > 200.0f && sd < 1100.0f)
                    {
                        VectorScale(to_s, 1.0f / sd, to_s);
                        if (DotProduct(to_s, jb_nav.push_pads[pi].movedir) > 0.72f)
                        {
                            n_land = JB_NavFindNearestNode(jb_nav.safes[si].origin, 220.0f, false, NULL);
                            if (n_land < 0)
                                n_land = jb_nav_add_node(jb_nav.safes[si].origin, JB_NODE_ITEM, JB_NF_VERIFIED);
                            break;
                        }
                    }
                }
            }
            if (n_land < 0 && sim_ok && jb_dist2d(sim_land, pad_p) >= 200.0f)
            {
                /* Flat/downward horizontal jump pad across a gap -> still link simulated landing! */
                n_land = JB_NavFindNearestNode(sim_land, 160.0f, true, NULL);
                if (n_land < 0)
                    n_land = jb_nav_add_node(sim_land, JB_NODE_WALK, JB_NF_VERIFIED);
            }
            if (n_land >= 0)
            {
                byte pad_ntype = (gi.pointcontents && (gi.pointcontents(pad_p) & MASK_WATER) &&
                                  !JB_NavPointWaterIsShallow(pad_p, NULL, NULL))
                                 ? JB_NODE_WATER : JB_NODE_WALK;
                /* Keep jump-pad node dead-center inside the trigger_push AABB (<=14u — NEVER snap 47u
                 * outside onto an adjacent .nod node like team_embm_b10 N182 short of *14!) */
                n_pad = JB_NavFindNearestNode(pad_p, 14.0f, true, jb_nav.push_pads[pi].ent);
                if (n_pad < 0)
                    n_pad = jb_nav_add_node(pad_p, pad_ntype, JB_NF_VERIFIED);
                if (n_pad >= 0 && n_pad != n_land)
                {
                    jb_nav.push_pads[pi].pad_node = n_pad;
                    jb_nav.push_pads[pi].land_node = n_land;
                    if (!jb_nav.push_pads[pi].has_landing ||
                        jb_dist3d(jb_nav.push_pads[pi].landing_pos, jb_nav.nodes[n_land].origin) > 200.0f)
                    {
                        jb_nav.push_pads[pi].has_landing = true;
                        VectorCopy(jb_nav.nodes[n_land].origin, jb_nav.push_pads[pi].landing_pos);
                    }
                    jb_nav_add_edge(n_pad, n_land, JB_EDGE_TELEPORT, false);
                    for (ni = 0; ni < jb_nav.num_nodes; ni++)
                    {
                        vec3_t n_eye, l_eye;
                        trace_t ltr;
                        if (ni == n_pad || jb_nav.nodes[ni].type == JB_NODE_AIR)
                            continue;
                        VectorCopy(jb_nav.nodes[ni].origin, n_eye);
                        n_eye[2] += 22.0f;
                        /* For underwater geysers (JB_NODE_WATER), NEVER create flat WALK edges from dry
                         * ledges across a drop-off curb; only link water nodes (Pass 2b stitches pools!). */
                        if (ni != n_land &&
                            (pad_ntype != JB_NODE_WATER || JB_NavNodeIsWater(ni)) &&
                            jb_dist2d(jb_nav.nodes[ni].origin, pad_p) < 380.0f &&
                            fabsf(jb_nav.nodes[ni].origin[2] - pad_p[2]) <= 72.0f)
                        {
                            ltr = gi.trace(n_eye, vec3_origin, vec3_origin, pad_eye, jb_nav.push_pads[pi].ent, MASK_OPAQUE);
                            if (ltr.fraction >= 0.96f || ltr.ent == jb_nav.push_pads[pi].ent)
                            {
                                jb_nav_add_edge(ni, n_pad, JB_EDGE_WALK, false);
                                pad_linked++;
                            }
                        }
                        /* Also link n_land outward to nearby nodes/safes within 340u (embm_b10 & terra_firma balconies!) */
                        if (ni != n_land && jb_dist2d(jb_nav.nodes[ni].origin, jb_nav.nodes[n_land].origin) < 340.0f &&
                            fabsf(jb_nav.nodes[ni].origin[2] - jb_nav.nodes[n_land].origin[2]) <= 64.0f)
                        {
                            VectorCopy(jb_nav.nodes[n_land].origin, l_eye);
                            l_eye[2] += 22.0f;
                            ltr = gi.trace(l_eye, vec3_origin, vec3_origin, n_eye, NULL, MASK_OPAQUE);
                            if (ltr.fraction >= 0.96f)
                            {
                                jb_nav_add_edge(n_land, ni, JB_EDGE_WALK, false);
                                jb_nav_add_edge(ni, n_land, JB_EDGE_WALK, false);
                            }
                        }
                    }
                    (void)pad_linked;
                }
            }
        }

        /* 5. Bridge vertical func_train (embm_b10 elev_SE/NE/NW/SW z=-1184->-34!) & func_plat elevators! */
        for (i = 1; i < globals.num_edicts && jb_nav.num_elevators < JB_MAX_ELEVATORS; i++)
        {
            edict_t *ee = &g_edicts[i];
            vec3_t bot_p, top_p, wait_p;
            qboolean valid_elev = false;
            float half_xy = 64.0f;

            if (!ee->inuse || !ee->classname)
                continue;

            if (strcmp(ee->classname, "func_train") == 0 && ee->target && ee->target[0])
            {
                /* Follow path_corner chain (up to 8 hops) to find bottom & top stop positions */
                const char *cur_t = ee->target;
                vec3_t min_pc = { 0, 0, 1e9f }, max_pc = { 0, 0, -1e9f };
                int hop, found_pc = 0;
                for (hop = 0; hop < 8 && cur_t && cur_t[0]; hop++)
                {
                    int k;
                    edict_t *pc = NULL;
                    for (k = 1; k < globals.num_edicts; k++)
                    {
                        edict_t *c = &g_edicts[k];
                        if (c->inuse && c->targetname && Q_stricmp(c->targetname, cur_t) == 0)
                        {
                            pc = c;
                            break;
                        }
                    }
                    if (!pc)
                        break;
                    if (pc->s.origin[2] < min_pc[2]) VectorCopy(pc->s.origin, min_pc);
                    if (pc->s.origin[2] > max_pc[2]) VectorCopy(pc->s.origin, max_pc);
                    found_pc++;
                    cur_t = pc->target;
                    if (cur_t && Q_stricmp(cur_t, ee->target) == 0)
                        break;
                }
                if (found_pc >= 2 && (max_pc[2] - min_pc[2]) >= 96.0f && jb_dist2d(min_pc, max_pc) < 64.0f)
                {
                    float hx = 0.5f * (ee->maxs[0] - ee->mins[0]);
                    float hy = 0.5f * (ee->maxs[1] - ee->mins[1]);
                    float dh = ee->maxs[2] - ee->mins[2];
                    half_xy = (hx > hy) ? hx : hy;
                    VectorSet(bot_p, min_pc[0] + hx, min_pc[1] + hy, min_pc[2] + dh + 24.0f);
                    VectorSet(top_p, max_pc[0] + hx, max_pc[1] + hy, max_pc[2] + dh + 24.0f);
                    valid_elev = true;
                }
            }
            else if (strcmp(ee->classname, "func_plat") == 0)
            {
                float dz_p = ee->pos1[2] - ee->pos2[2];
                if (dz_p >= 64.0f)
                {
                    float cx = 0.5f * (ee->absmin[0] + ee->absmax[0]);
                    float cy = 0.5f * (ee->absmin[1] + ee->absmax[1]);
                    float hx = 0.5f * (ee->absmax[0] - ee->absmin[0]);
                    float hy = 0.5f * (ee->absmax[1] - ee->absmin[1]);
                    half_xy = (hx > hy) ? hx : hy;
                    VectorSet(bot_p, cx, cy, ee->pos2[2] + ee->maxs[2] + 24.0f);
                    VectorSet(top_p, cx, cy, ee->pos1[2] + ee->maxs[2] + 24.0f);
                    valid_elev = true;
                }
            }
            else if (strcmp(ee->classname, "func_button") == 0 &&
                     ee->movedir[2] > 0.7f && (ee->pos2[2] - ee->pos1[2]) >= 44.0f)
            {
                /* Vertical upward func_button lift (e.g. 3dmark_hw_b1 bagroom & hallway wall lifts!) */
                float cx = 0.5f * (ee->absmin[0] + ee->absmax[0]);
                float cy = 0.5f * (ee->absmin[1] + ee->absmax[1]);
                float sx = ee->absmax[0] - ee->absmin[0];
                float sy = ee->absmax[1] - ee->absmin[1];
                float bot_z = ee->pos1[2] + ee->maxs[2] + 24.0f;
                float top_z = ee->pos2[2] + ee->maxs[2] + 24.0f;
                float stand_x = cx, stand_y = cy;

                /* Narrow wall-mounted lifts (e.g. 10u deep): nudge onto the open room side so the ±16u
                 * player hull stands cleanly on the ledge & overlaps its trigger_multiple! */
                if (sx < 34.0f || sy < 34.0f)
                {
                    float best_off_x = 0.0f, best_off_y = 0.0f;
                    int side;
                    for (side = -1; side <= 1; side += 2)
                    {
                        vec3_t cand;
                        trace_t ctr;
                        float shift = ((sx < sy ? sx : sy) * 0.5f) + 14.0f;
                        if (sx < sy)
                            VectorSet(cand, cx + (float)side * shift, cy, bot_z + 4.0f);
                        else
                            VectorSet(cand, cx, cy + (float)side * shift, bot_z + 4.0f);
                        ctr = gi.trace(cand, tv(-13.0f, -13.0f, -12.0f), tv(13.0f, 13.0f, 24.0f),
                                       cand, ee, MASK_SOLID);
                        if (!ctr.startsolid && !ctr.allsolid)
                        {
                            best_off_x = cand[0] - cx;
                            best_off_y = cand[1] - cy;
                            break;
                        }
                    }
                    stand_x += best_off_x;
                    stand_y += best_off_y;
                }
                half_xy = ((sx < sy ? sx : sy) * 0.5f);
                if (half_xy < 14.0f) half_xy = 14.0f;
                VectorSet(bot_p, stand_x, stand_y, bot_z);
                VectorSet(top_p, stand_x, stand_y, top_z);
                valid_elev = true;
            }

            if (valid_elev)
            {
                int bn, tn;
                int ni, ei, b_linked = 0, t_linked = 0;
                int b_near[3] = { -1, -1, -1 }, t_near[3] = { -1, -1, -1 };
                float b_nd[3] = { 460.0f, 460.0f, 460.0f }, t_nd[3] = { 460.0f, 460.0f, 460.0f };
                vec3_t bot_eye, top_eye;
                qboolean dup_elev = false;

                /* Deduplicate overlapping func_plat brushes (e.g. team_green_river *13 & *15 at identical (960,-544)!) */
                for (ei = 0; ei < jb_nav.num_elevators; ei++)
                {
                    if (jb_dist3d(jb_nav.elevators[ei].bot_pos, bot_p) < 32.0f &&
                        jb_dist3d(jb_nav.elevators[ei].top_pos, top_p) < 32.0f)
                    {
                        dup_elev = true;
                        break;
                    }
                }
                if (dup_elev)
                    continue;

                bn = JB_NavFindNearestNode(bot_p, 20.0f, false, NULL);
                tn = JB_NavFindNearestNode(top_p, 20.0f, false, NULL);

                if (bn < 0) bn = jb_nav_add_node(bot_p, JB_NODE_WALK, JB_NF_VERIFIED);
                if (tn < 0) tn = jb_nav_add_node(top_p, JB_NODE_WALK, JB_NF_VERIFIED);
                if (bn < 0 || tn < 0 || bn == tn)
                    continue;

                /* For narrow wall-mounted func_button lifts, also seed an upper-landing dismount node
                 * 42u over the lip onto solid upper floor so bots immediately step off at the top! */
                if (strcmp(ee->classname, "func_button") == 0)
                {
                    static const float cdirs[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
                    int cd;
                    for (cd = 0; cd < 4; cd++)
                    {
                        vec3_t lp, fs, fe, stand_l;
                        trace_t htr, ftr;
                        VectorSet(lp, top_p[0] + cdirs[cd][0] * 44.0f, top_p[1] + cdirs[cd][1] * 44.0f, top_p[2] + 12.0f);
                        htr = gi.trace(tv(top_p[0], top_p[1], top_p[2] + 12.0f), tv(-10, -10, -6), tv(10, 10, 16), lp, ee, MASK_SOLID);
                        if (htr.startsolid || htr.fraction < 0.95f)
                            continue;
                        VectorCopy(lp, fs);
                        VectorCopy(lp, fe); fe[2] -= 52.0f;
                        ftr = gi.trace(fs, vec3_origin, vec3_origin, fe, ee, MASK_SOLID | MASK_WATER);
                        if (!ftr.startsolid && ftr.fraction < 1.0f &&
                            !(ftr.contents & (MASK_WATER | CONTENTS_LAVA | CONTENTS_SLIME)) &&
                            fabsf((ftr.endpos[2] + 24.0f) - top_p[2]) <= 26.0f)
                        {
                            int ln;
                            VectorSet(stand_l, lp[0], lp[1], ftr.endpos[2] + 24.0f);
                            ln = JB_NavFindNearestNode(stand_l, 32.0f, true, ee);
                            if (ln < 0) ln = jb_nav_add_node(stand_l, JB_NODE_WALK, JB_NF_VERIFIED);
                            if (ln >= 0 && ln != tn)
                            {
                                jb_nav_add_edge(tn, ln, JB_EDGE_WALK, false);
                                jb_nav_add_edge(ln, tn, JB_EDGE_WALK, false);
                            }
                            break;
                        }
                    }
                }

                jb_nav_add_edge(bn, tn, JB_EDGE_TELEPORT, false);
                jb_nav_add_edge(tn, bn, (strcmp(ee->classname, "func_button") == 0) ? JB_EDGE_DROP : JB_EDGE_TELEPORT, false);

                VectorCopy(bot_p, bot_eye); bot_eye[2] += 22.0f;
                VectorCopy(top_p, top_eye); top_eye[2] += 22.0f;
                VectorCopy(bot_p, wait_p);

                for (ni = 0; ni < jb_nav.num_nodes; ni++)
                {
                    float d2, dz;
                    vec3_t n_eye;
                    trace_t ltr;
                    if (ni == bn || ni == tn || jb_nav.nodes[ni].type == JB_NODE_AIR)
                        continue;
                    VectorCopy(jb_nav.nodes[ni].origin, n_eye);
                    n_eye[2] += 22.0f;

                    d2 = jb_dist2d(jb_nav.nodes[ni].origin, bot_p);
                    dz = fabsf(jb_nav.nodes[ni].origin[2] - bot_p[2]);
                    if (d2 < 460.0f && dz <= 72.0f)
                    {
                        ltr = gi.trace(n_eye, vec3_origin, vec3_origin, bot_eye, ee, MASK_OPAQUE);
                        if (ltr.fraction >= 0.94f || ltr.ent == ee)
                        {
                            jb_nav_add_edge(ni, bn, JB_EDGE_WALK, false);
                            jb_nav_add_edge(bn, ni, JB_EDGE_WALK, false);
                            b_linked++;
                        }
                        if (d2 >= half_xy + 20.0f && d2 < b_nd[2])
                        {
                            int s;
                            for (s = 0; s < 3; s++)
                            {
                                if (d2 < b_nd[s])
                                {
                                    int m;
                                    for (m = 2; m > s; m--) { b_near[m] = b_near[m - 1]; b_nd[m] = b_nd[m - 1]; }
                                    b_near[s] = ni; b_nd[s] = d2;
                                    break;
                                }
                            }
                        }
                    }

                    d2 = jb_dist2d(jb_nav.nodes[ni].origin, top_p);
                    dz = fabsf(jb_nav.nodes[ni].origin[2] - top_p[2]);
                    if (d2 < 460.0f && dz <= 72.0f)
                    {
                        ltr = gi.trace(top_eye, vec3_origin, vec3_origin, n_eye, ee, MASK_OPAQUE);
                        if (ltr.fraction >= 0.94f || ltr.ent == ee)
                        {
                            jb_nav_add_edge(tn, ni, JB_EDGE_WALK, false);
                            jb_nav_add_edge(ni, tn, JB_EDGE_WALK, false);
                            t_linked++;
                        }
                        if (d2 < t_nd[2])
                        {
                            int s;
                            for (s = 0; s < 3; s++)
                            {
                                if (d2 < t_nd[s])
                                {
                                    int m;
                                    for (m = 2; m > s; m--) { t_near[m] = t_near[m - 1]; t_nd[m] = t_nd[m - 1]; }
                                    t_near[s] = ni; t_nd[s] = d2;
                                    break;
                                }
                            }
                        }
                    }
                }
                if (b_linked == 0)
                {
                    int k;
                    for (k = 0; k < 2; k++)
                        if (b_near[k] >= 0) { jb_nav_add_edge(b_near[k], bn, JB_EDGE_WALK, false); jb_nav_add_edge(bn, b_near[k], JB_EDGE_WALK, false); }
                }
                if (t_linked == 0)
                {
                    int k;
                    for (k = 0; k < 2; k++)
                        if (t_near[k] >= 0) { jb_nav_add_edge(tn, t_near[k], JB_EDGE_WALK, false); jb_nav_add_edge(t_near[k], tn, JB_EDGE_WALK, false); }
                }
                if (b_near[0] >= 0)
                {
                    /* Place waiting spot right outside the bottom shaft edge toward nearest floor node */
                    vec3_t out_d;
                    VectorSubtract(jb_nav.nodes[b_near[0]].origin, bot_p, out_d);
                    out_d[2] = 0.0f;
                    if (VectorLength(out_d) > 8.0f)
                    {
                        VectorNormalize(out_d);
                        VectorMA(bot_p, half_xy + 36.0f, out_d, wait_p);
                    }
                }

                ei = jb_nav.num_elevators++;
                jb_nav.elevators[ei].ent = ee;
                VectorCopy(bot_p, jb_nav.elevators[ei].bot_pos);
                VectorCopy(top_p, jb_nav.elevators[ei].top_pos);
                VectorCopy(wait_p, jb_nav.elevators[ei].wait_pos);
                jb_nav.elevators[ei].bot_node = bn;
                jb_nav.elevators[ei].top_node = tn;
            }
        }

        /* 6. Guarantee every dm_safebag node has bidirectional links to nearby same-floor nodes (fixes isolated N37/N39!) */
        for (si = 0; si < jb_nav.num_safes; si++)
        {
            int sn = JB_NavFindNearestNode(jb_nav.safes[si].origin, 120.0f, false, NULL);
            int ni;
            vec3_t s_eye;
            if (sn < 0)
                continue;
            VectorCopy(jb_nav.nodes[sn].origin, s_eye);
            s_eye[2] += 22.0f;
            for (ni = 0; ni < jb_nav.num_nodes; ni++)
            {
                vec3_t n_eye;
                trace_t ltr;
                if (ni == sn || jb_nav.nodes[ni].type == JB_NODE_AIR)
                    continue;
                if (jb_dist2d(jb_nav.nodes[ni].origin, jb_nav.nodes[sn].origin) < 260.0f &&
                    fabsf(jb_nav.nodes[ni].origin[2] - jb_nav.nodes[sn].origin[2]) <= 64.0f)
                {
                    VectorCopy(jb_nav.nodes[ni].origin, n_eye);
                    n_eye[2] += 22.0f;
                    ltr = gi.trace(s_eye, vec3_origin, vec3_origin, n_eye, jb_nav.safes[si].ent, MASK_OPAQUE);
                    if (ltr.fraction >= 0.96f)
                    {
                        jb_nav_add_edge(ni, sn, JB_EDGE_WALK, false);
                        jb_nav_add_edge(sn, ni, JB_EDGE_WALK, false);
                    }
                }
            }
        }

        /* 7. Index continuous looping ambient sound emitters (for volume-masked acoustic hearing) */
        jb_nav.num_ambient_emitters = 0;
        jb_num_hurt_boxes = 0;
        jb_num_haz_trains = 0;
        jb_fire_count = 0;
        jb_fire_frame = -1;
        for (i = 1; i < globals.num_edicts; i++)
        {
            edict_t *e = &g_edicts[i];
            if (!e->inuse || !e->classname)
                continue;

            /* Index lethal trigger_hurt (dmg >= 25) / fire / electric volumes for hazard avoidance */
            if (jb_num_hurt_boxes < JB_MAX_HURT_BOXES &&
                strncmp(e->classname, "trigger_hurt", 12) == 0 &&
                e->solid != SOLID_NOT && e->dmg >= 25 &&
                (e->absmax[0] > e->absmin[0] || e->absmax[1] > e->absmin[1]))
            {
                jb_hurt_boxes[jb_num_hurt_boxes].ent = e;
                VectorCopy(e->absmin, jb_hurt_boxes[jb_num_hurt_boxes].mins);
                VectorCopy(e->absmax, jb_hurt_boxes[jb_num_hurt_boxes].maxs);
                jb_num_hurt_boxes++;
            }

            /* Track non-elevator active func_train moving hazards (e.g. vip_area chasm platforms/trains) */
            if (jb_num_haz_trains < JB_MAX_HAZ_TRAINS &&
                strcmp(e->classname, "func_train") == 0 && e->solid != SOLID_NOT)
            {
                int ei;
                qboolean is_elev = false;
                for (ei = 0; ei < jb_nav.num_elevators; ei++)
                {
                    if (jb_nav.elevators[ei].ent == e)
                    {
                        is_elev = true;
                        break;
                    }
                }
                if (!is_elev)
                    jb_haz_trains[jb_num_haz_trains++] = e;
            }

            /* Looping target_speaker, steam machines, rotating/moving machinery motors */
            if (jb_nav.num_ambient_emitters < JB_MAX_AMBIENT_EMITTERS)
            {
                qboolean is_amb = false;
                float loud = 0.0f;
                float rad = 420.0f;
                if (!strcmp(e->classname, "target_speaker") && ((e->spawnflags & 1) || e->s.sound != 0))
                {
                    is_amb = true;
                    loud = (e->volume > 0.05f) ? e->volume : 0.75f;
                    if (e->attenuation <= 0.0f) rad = 900.0f;
                    else if (e->attenuation <= 1.2f) rad = 640.0f;
                    else if (e->attenuation <= 2.2f) rad = 420.0f;
                    else rad = 280.0f;
                }
                else if (!strcmp(e->classname, "props_steam_machine") ||
                         ((!strcmp(e->classname, "func_rotating") || !strcmp(e->classname, "func_train") ||
                           !strcmp(e->classname, "func_plat")) && e->s.sound != 0))
                {
                    is_amb = true;
                    loud = 0.65f;
                    rad = 460.0f;
                }
                if (is_amb)
                {
                    jb_ambient_emitter_t *ae = &jb_nav.ambient_emitters[jb_nav.num_ambient_emitters++];
                    ae->ent = e;
                    if (e->absmax[0] > e->absmin[0] || e->absmax[1] > e->absmin[1])
                    {
                        VectorAdd(e->absmin, e->absmax, ae->origin);
                        VectorScale(ae->origin, 0.5f, ae->origin);
                    }
                    else
                    {
                        VectorCopy(e->s.origin, ae->origin);
                    }
                    ae->radius = rad;
                    ae->loudness = (loud > 1.0f) ? 1.0f : loud;
                }
            }
        }

        /* 7b. Detect movable trapdoor floors (func_train / func_door) hovering directly over a lethal
         *     trigger_hurt abyss (e.g. vip_office_cz_b14 'ground' trapdoor above -3016u hurt pit).
         *     Tie the synthetic hazard box to the underlying trigger_hurt ent so it stays active
         *     both BEFORE and AFTER the trapdoor vanishes! */
        if (jb_num_hurt_boxes > 0 && jb_num_hurt_boxes < JB_MAX_HURT_BOXES)
        {
            int orig_hurt = jb_num_hurt_boxes;
            for (i = 1; i < globals.num_edicts && jb_num_hurt_boxes < JB_MAX_HURT_BOXES; i++)
            {
                edict_t *e = &g_edicts[i];
                float cx, cy;
                int hi;
                if (!e->inuse || !e->classname || e->solid == SOLID_NOT)
                    continue;
                if (strcmp(e->classname, "func_train") != 0 && strcmp(e->classname, "func_door") != 0)
                    continue;
                if (e->absmax[0] <= e->absmin[0] || e->absmax[1] <= e->absmin[1])
                    continue;
                /* Only floor-like slabs (thin vertically compared to XY footprint) */
                if ((e->absmax[2] - e->absmin[2]) > 64.0f)
                    continue;
                cx = 0.5f * (e->absmin[0] + e->absmax[0]);
                cy = 0.5f * (e->absmin[1] + e->absmax[1]);
                for (hi = 0; hi < orig_hurt; hi++)
                {
                    edict_t *he = jb_hurt_boxes[hi].ent;
                    vec3_t ps, pe;
                    trace_t ptr;
                    if (!he || !he->inuse || he->dmg < 25)
                        continue;
                    if (jb_hurt_boxes[hi].maxs[2] >= e->absmin[2] - 32.0f)
                        continue;
                    if (cx < jb_hurt_boxes[hi].mins[0] || cx > jb_hurt_boxes[hi].maxs[0] ||
                        cy < jb_hurt_boxes[hi].mins[1] || cy > jb_hurt_boxes[hi].maxs[1])
                        continue;
                    VectorSet(ps, cx, cy, e->absmin[2] - 4.0f);
                    VectorSet(pe, cx, cy, jb_hurt_boxes[hi].maxs[2] + 8.0f);
                    ptr = gi.trace(ps, vec3_origin, vec3_origin, pe, e, MASK_SOLID);
                    if (!ptr.startsolid && ptr.fraction >= 0.96f)
                    {
                        jb_hurt_boxes[jb_num_hurt_boxes].ent = he;
                        VectorSet(jb_hurt_boxes[jb_num_hurt_boxes].mins,
                                  e->absmin[0] - 16.0f, e->absmin[1] - 16.0f, e->absmin[2] - 24.0f);
                        VectorSet(jb_hurt_boxes[jb_num_hurt_boxes].maxs,
                                  e->absmax[0] + 16.0f, e->absmax[1] + 16.0f, e->absmax[2] + 56.0f);
                        jb_num_hurt_boxes++;
                        break;
                    }
                }
            }
        }

        /* 8. Index generalized non-safe switch-gated blockers (e.g. dukeburger kitchen force-field button,
         *    func_wall/func_wall_use/func_door/target_laser controlled by func_button/trigger_multiple) */
        jb_nav.num_switch_gates = 0;
        for (i = 1; i < globals.num_edicts && jb_nav.num_switch_gates < JB_MAX_SWITCH_GATES; i++)
        {
            edict_t *blk = &g_edicts[i];
            int s_chk, d_chk, oi;
            qboolean in_safe = false;
            vec3_t bc;

            if (!blk->inuse || !blk->classname || !blk->targetname || !blk->targetname[0])
                continue;
            if (strcmp(blk->classname, "func_door") != 0 &&
                strcmp(blk->classname, "func_door_rotating") != 0 &&
                strcmp(blk->classname, "func_wall") != 0 &&
                strcmp(blk->classname, "func_wall_use") != 0 &&
                strcmp(blk->classname, "target_laser") != 0)
                continue;

            /* Skip doors already managed by the Bagman safe-vault registry */
            for (s_chk = 0; s_chk < jb_nav.num_safes && !in_safe; s_chk++)
                for (d_chk = 0; d_chk < jb_nav.safes[s_chk].num_doors; d_chk++)
                    if (jb_nav.safes[s_chk].doors[d_chk].ent == blk)
                        in_safe = true;
            if (in_safe)
                continue;

            if (blk->absmax[0] > blk->absmin[0] || blk->absmax[1] > blk->absmin[1])
            {
                VectorAdd(blk->absmin, blk->absmax, bc);
                VectorScale(bc, 0.5f, bc);
            }
            else
            {
                VectorCopy(blk->s.origin, bc);
            }

            /* Find nearest func_button or trigger_multiple targeting this blocker */
            for (oi = 1; oi < globals.num_edicts && jb_nav.num_switch_gates < JB_MAX_SWITCH_GATES; oi++)
            {
                edict_t *op = &g_edicts[oi];
                qboolean is_btn, is_trig;
                vec3_t oc;
                jb_switch_gate_t *sg;

                if (!op->inuse || !op->classname || !op->target || !op->target[0])
                    continue;
                if (Q_stricmp(op->target, blk->targetname) != 0)
                    continue;
                is_btn = (strcmp(op->classname, "func_button") == 0) ? true : false;
                is_trig = (strcmp(op->classname, "trigger_multiple") == 0 ||
                           strcmp(op->classname, "trigger_once") == 0) ? true : false;
                if (!is_btn && !is_trig)
                    continue;

                if (op->absmax[0] > op->absmin[0] || op->absmax[1] > op->absmin[1])
                {
                    VectorAdd(op->absmin, op->absmax, oc);
                    VectorScale(oc, 0.5f, oc);
                }
                else
                {
                    VectorCopy(op->s.origin, oc);
                }
                if (jb_dist3d(bc, oc) > 900.0f)
                    continue;

                sg = &jb_nav.switch_gates[jb_nav.num_switch_gates++];
                sg->blocker = blk;
                VectorCopy(bc, sg->blocker_center);
                sg->opener = op;
                VectorCopy(oc, sg->opener_center);
                sg->is_button = is_btn;
                sg->shootable = (is_btn && op->takedamage == DAMAGE_YES && op->health > 0) ? true : false;
                sg->opener_node = JB_NavFindNearestNode(oc, 220.0f, false, NULL);
                break;
            }
        }
    }
}

/* =========================================================================
 * Phase 2 Interactive World Queries (Safe Vaults, Doors & Jump Pads)
 * ========================================================================= */
int JB_NavFindSafeIndex(const edict_t *safe_ent, const vec3_t pos, int team)
{
    int i, best = -1;
    float best_d = 1e9f;

    for (i = 0; i < jb_nav.num_safes; i++)
    {
        if (safe_ent && jb_nav.safes[i].ent == safe_ent)
            return i;
        if (team > 0 && jb_nav.safes[i].team != team)
            continue;
        if (pos)
        {
            float d = jb_dist3d(pos, jb_nav.safes[i].origin);
            if (d < best_d)
            {
                best_d = d;
                best = i;
            }
        }
        else if (best < 0)
        {
            best = i;
        }
    }
    return best;
}

qboolean JB_NavPickBestSafe(const edict_t *bot_ent, const jb_bot_t *b, int team, vec3_t out_pos, edict_t **out_ent)
{
    int i, best = -1, fallback = -1;
    float best_d = 1e9f, fb_d = 1e9f;

    for (i = 0; i < jb_nav.num_safes; i++)
    {
        float d;
        if (jb_nav.safes[i].team != team)
            continue;
        d = bot_ent ? jb_dist3d(bot_ent->s.origin, jb_nav.safes[i].origin) : 0.0f;
        if (b && JB_NavIsGoalBlacklisted(b, -1, jb_nav.safes[i].ent, jb_nav.safes[i].origin))
        {
            if (d < fb_d) { fb_d = d; fallback = i; }
            continue;
        }
        if (d < best_d)
        {
            best_d = d;
            best = i;
        }
    }
    if (best < 0)
        best = fallback;
    if (best >= 0)
    {
        if (out_pos) VectorCopy(jb_nav.safes[best].origin, out_pos);
        if (out_ent) *out_ent = jb_nav.safes[best].ent;
        return true;
    }
    if ((team == 1 || team == 2) && jb_nav.has_safe[team])
    {
        if (out_pos) VectorCopy(jb_nav.safe_pos[team], out_pos);
        if (out_ent) *out_ent = jb_nav.safe_ent[team];
        return true;
    }
    return false;
}

qboolean JB_NavIsSafeBlocked(int safe_idx, qboolean *needs_switch_out)
{
    int di;
    qboolean blocked = false;
    qboolean needs_sw = false;

    if (needs_switch_out)
        *needs_switch_out = false;
    if (safe_idx < 0 || safe_idx >= jb_nav.num_safes)
        return false;

    for (di = 0; di < jb_nav.safes[safe_idx].num_doors; di++)
    {
        edict_t *de = jb_nav.safes[safe_idx].doors[di].ent;
        int st;
        if (!de || !de->inuse)
            continue;
        st = de->moveinfo.state;
        if (jb_nav.safes[safe_idx].doors[di].blocks_in_bottom)
        {
            /* Stock closed-by-default vault door: blocks when STATE_BOTTOM/STATE_DOWN -> open via switch! */
            if (st == STATE_BOTTOM || st == STATE_DOWN)
            {
                blocked = true;
                needs_sw = true;
            }
        }
        else
        {
            /* Open-by-default door / DOOR_START_OPEN / embm_b10 crusher: ONLY blocks when slammed shut (TOP/UP)!
             * NEVER press or shoot its button to enter — wait calmly outside until it reopens to STATE_BOTTOM! */
            if (st == STATE_TOP || st == STATE_UP)
                blocked = true;
        }
    }
    if (needs_switch_out)
        *needs_switch_out = needs_sw;
    return blocked;
}

qboolean JB_NavIsInsideSafeVault(const vec3_t pos, int safe_idx)
{
    int di;
    qboolean has_closed_door = false;
    vec3_t a, c;
    trace_t tr;

    if (!pos || safe_idx < 0 || safe_idx >= jb_nav.num_safes)
        return false;
    if (jb_dist3d(pos, jb_nav.safes[safe_idx].origin) > 280.0f)
        return false;
    for (di = 0; di < jb_nav.safes[safe_idx].num_doors; di++)
    {
        edict_t *de = jb_nav.safes[safe_idx].doors[di].ent;
        if (!de || !de->inuse || !jb_nav.safes[safe_idx].doors[di].blocks_in_bottom)
            continue;
        has_closed_door = true;
    }
    if (!has_closed_door)
        return false;

    /* Must have unobstructed LOS to the safe (neither a vault door nor a solid concrete vault wall
     * separating an adjacent spawn room from the vault, e.g. team_pv Dragons/Nikki spawns).
     * Check chest height (+18u) first; if blocked by non-door geometry (possible low lip/crate),
     * re-check at eye height (+32u). */
    VectorCopy(pos, a); a[2] += 18.0f;
    VectorCopy(jb_nav.safes[safe_idx].origin, c); c[2] += 18.0f;
    tr = gi.trace(a, vec3_origin, vec3_origin, c, NULL, MASK_SOLID);
    for (di = 0; di < jb_nav.safes[safe_idx].num_doors; di++)
    {
        edict_t *de = jb_nav.safes[safe_idx].doors[di].ent;
        if (de && de->inuse && jb_nav.safes[safe_idx].doors[di].blocks_in_bottom && tr.ent == de)
            return false; /* Door lies between us and the safe -> we are OUTSIDE */
    }
    if (tr.fraction >= 0.95f || tr.ent == jb_nav.safes[safe_idx].ent)
        return true;

    VectorCopy(pos, a); a[2] += 32.0f;
    VectorCopy(jb_nav.safes[safe_idx].origin, c); c[2] += 32.0f;
    tr = gi.trace(a, vec3_origin, vec3_origin, c, NULL, MASK_SOLID);
    for (di = 0; di < jb_nav.safes[safe_idx].num_doors; di++)
    {
        edict_t *de = jb_nav.safes[safe_idx].doors[di].ent;
        if (de && de->inuse && jb_nav.safes[safe_idx].doors[di].blocks_in_bottom && tr.ent == de)
            return false;
    }
    return (tr.fraction >= 0.95f || tr.ent == jb_nav.safes[safe_idx].ent) ? true : false;
}

int JB_NavFindSafeOpener(const vec3_t pos, int safe_idx, qboolean inside_only, qboolean allow_shootable)
{
    int oi, best = -1;
    float best_d = 1e9f;

    if (safe_idx < 0 || safe_idx >= jb_nav.num_safes)
        return -1;
    for (oi = 0; oi < jb_nav.safes[safe_idx].num_openers; oi++)
    {
        edict_t *oe = jb_nav.safes[safe_idx].openers[oi].ent;
        float d;
        if (!oe || !oe->inuse)
            continue;
        if (jb_nav.safes[safe_idx].openers[oi].is_inside != inside_only)
            continue;
        if (!allow_shootable && jb_nav.safes[safe_idx].openers[oi].shootable)
            continue;
        if (allow_shootable && !jb_nav.safes[safe_idx].openers[oi].shootable)
            continue;
        d = pos ? jb_dist3d(pos, jb_nav.safes[safe_idx].openers[oi].center) : 0.0f;
        if (d < best_d)
        {
            best_d = d;
            best = oi;
        }
    }
    return best;
}

qboolean JB_NavFindBlockingDoor(edict_t *bot_ent, const jb_bot_t *b, const vec3_t steer_dir, const vec3_t wish_dir, edict_t **out_door, vec3_t out_center, int *out_safe_idx)
{
    vec3_t eye_s, eye_e, fwd;
    trace_t dtr;
    edict_t *hit = NULL;
    int si, di, pass;

    if (out_door) *out_door = NULL;
    if (out_safe_idx) *out_safe_idx = -1;
    if (!bot_ent)
        return false;

    VectorSet(eye_s, bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] + 18.0f);
    /* Probe steer_dir FIRST (pre-feeler intent!) so feeler wall-slides never blind bots to closed doors (team_sr/pv/rc!),
     * AND also probe elevated (+38u) & 3D-toward-goal rays so raised vehicle/helicopter doors (e.g. +41u cabin entry)
     * are detected reliably from the lower approach floor! */
    for (pass = 0; pass < 5 && !hit; pass++)
    {
        vec3_t probe_s;
        VectorCopy(eye_s, probe_s);
        if (pass == 0)
        {
            if (!steer_dir || VectorLength((vec_t *)steer_dir) <= 0.1f)
                continue;
            VectorMA(probe_s, 132.0f, (vec_t *)steer_dir, eye_e);
        }
        else if (pass == 1)
        {
            if (b)
                AngleVectors((vec_t *)b->cur_angles, fwd, NULL, NULL);
            else
                AngleVectors(bot_ent->s.angles, fwd, NULL, NULL);
            fwd[2] = 0.0f;
            if (VectorLength(fwd) <= 0.1f)
                continue;
            VectorNormalize(fwd);
            VectorMA(probe_s, 120.0f, fwd, eye_e);
        }
        else if (pass == 2)
        {
            if (!wish_dir || VectorLength((vec_t *)wish_dir) <= 0.1f)
                continue;
            VectorMA(probe_s, 112.0f, (vec_t *)wish_dir, eye_e);
        }
        else if (pass == 3)
        {
            /* Elevated horizontal probe (+38u) for raised cabin/vehicle/step-up doors */
            if (!steer_dir || VectorLength((vec_t *)steer_dir) <= 0.1f)
                continue;
            probe_s[2] = bot_ent->s.origin[2] + 38.0f;
            VectorMA(probe_s, 136.0f, (vec_t *)steer_dir, eye_e);
        }
        else
        {
            /* Direct 3D probe from eye toward an elevated nearby objective/goal position */
            vec3_t to_g;
            float dg;
            if (!b || b->goal_pos[2] <= bot_ent->s.origin[2] + 14.0f)
                continue;
            VectorSubtract(b->goal_pos, probe_s, to_g);
            dg = VectorLength(to_g);
            if (dg < 16.0f || dg > 192.0f)
                continue;
            VectorCopy(b->goal_pos, eye_e);
        }
        dtr = gi.trace(probe_s, vec3_origin, vec3_origin, eye_e, bot_ent, MASK_SOLID);
        if (dtr.fraction < 1.0f && dtr.ent && dtr.ent->inuse && dtr.ent->classname &&
            (strcmp(dtr.ent->classname, "func_door") == 0 || strcmp(dtr.ent->classname, "func_door_rotating") == 0))
        {
            hit = dtr.ent;
        }
    }

    /* Proximity scan when a transparent barrier (e.g. bom_ge_bunker_b3 jail bars SURF_TRANS33) or
     * doorway jamb blocks our direct ray right beside an openable func_door / func_door_rotating! */
    if (!hit && g_edicts && globals.num_edicts > 1)
    {
        vec3_t pref_d;
        float best_dd = 118.0f;
        int start_i = (maxclients && maxclients->value > 0) ? ((int)maxclients->value + 1) : 1;
        int ei;
        if (steer_dir && VectorLength((vec_t *)steer_dir) > 0.1f)
            VectorCopy(steer_dir, pref_d);
        else if (wish_dir && VectorLength((vec_t *)wish_dir) > 0.1f)
            VectorCopy(wish_dir, pref_d);
        else
            AngleVectors(b ? (vec_t *)b->cur_angles : bot_ent->s.angles, pref_d, NULL, NULL);
        pref_d[2] = 0.0f;
        if (VectorNormalize(pref_d) > 0.1f)
        {
            for (ei = start_i; ei < globals.num_edicts; ei++)
            {
                edict_t *e = &g_edicts[ei];
                edict_t *dm;
                qboolean start_open, is_closed;
                int st;
                vec3_t dc, to_d;
                float dd, dz;
                trace_t vtr;
                if (!e->inuse || !e->classname)
                    continue;
                if (strcmp(e->classname, "func_door") != 0 && strcmp(e->classname, "func_door_rotating") != 0)
                    continue;
                if (!(e->activate_flags & ACTIVATE_GENERAL) || (e->targetname && e->key != -1))
                    continue;
                dm = (e->teammaster && e->teammaster->inuse) ? e->teammaster : e;
                start_open = (dm->spawnflags & DOOR_START_OPEN) ? true : false;
                st = dm->moveinfo.state;
                is_closed = (!start_open && (st == STATE_BOTTOM || st == STATE_DOWN)) ||
                            (start_open && (st == STATE_TOP || st == STATE_UP));
                if (!is_closed)
                    continue;
                if (e->absmax[0] <= e->absmin[0] && e->absmax[1] <= e->absmin[1])
                    continue;
                VectorAdd(e->absmin, e->absmax, dc);
                VectorScale(dc, 0.5f, dc);
                dz = fabsf(dc[2] - eye_s[2]);
                if (dz > 72.0f)
                    continue;
                VectorSubtract(dc, bot_ent->s.origin, to_d);
                to_d[2] = 0.0f;
                dd = VectorNormalize(to_d);
                if (dd >= best_dd || DotProduct(to_d, pref_d) < 0.35f)
                    continue;
                vtr = gi.trace(eye_s, vec3_origin, vec3_origin, dc, bot_ent, MASK_SOLID);
                if (vtr.ent == e || vtr.fraction >= 0.96f)
                {
                    best_dd = dd;
                    hit = e;
                }
            }
        }
    }
    if (!hit)
        return false;

    /* Check if this door belongs to a tracked safe vault */
    for (si = 0; si < jb_nav.num_safes; si++)
    {
        for (di = 0; di < jb_nav.safes[si].num_doors; di++)
        {
            if (jb_nav.safes[si].doors[di].ent == hit)
            {
                if (out_safe_idx) *out_safe_idx = si;
                if (out_door) *out_door = hit;
                if (out_center) VectorCopy(jb_nav.safes[si].doors[di].center, out_center);
                return true;
            }
        }
    }

    /* General untargeted ACTIVATE_GENERAL door: only activate if currently closed (check teammaster for double doors!) */
    if ((hit->activate_flags & ACTIVATE_GENERAL) && (!hit->targetname || hit->key == -1))
    {
        edict_t *dm = (hit->teammaster && hit->teammaster->inuse) ? hit->teammaster : hit;
        qboolean start_open = (dm->spawnflags & DOOR_START_OPEN) ? true : false;
        int st = dm->moveinfo.state;
        qboolean is_closed = (!start_open && (st == STATE_BOTTOM || st == STATE_DOWN)) ||
                             (start_open && (st == STATE_TOP || st == STATE_UP));
        if (is_closed)
        {
            /* Aim at brush center 0.5*(absmin+absmax) so BOTH direct trace AND Cmd_Activate_f's
             * infront_angle_activate(v_angle, eye, center) (dot > 0.95) succeed reliably! */
            vec3_t dc;
            if (hit->absmax[0] > hit->absmin[0] || hit->absmax[1] > hit->absmin[1])
            {
                VectorAdd(hit->absmin, hit->absmax, dc);
                VectorScale(dc, 0.5f, dc);
            }
            else
            {
                VectorCopy(dtr.endpos, dc);
            }
            if (out_door) *out_door = hit;
            if (out_center) VectorCopy(dc, out_center);
            return true;
        }
    }
    return false;
}

qboolean JB_NavFindOpeningDoorAhead(edict_t *bot_ent, const jb_bot_t *b, const vec3_t steer_dir,
                                    const vec3_t wish_dir, edict_t **out_door, vec3_t out_center)
{
    vec3_t eye_s, eye_e, pref_d;
    trace_t dtr;
    edict_t *hit = NULL;
    int pass;

    if (out_door) *out_door = NULL;
    if (!bot_ent)
        return false;

    VectorSet(eye_s, bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] + 18.0f);
    for (pass = 0; pass < 2 && !hit; pass++)
    {
        const vec_t *dir = (pass == 0) ? steer_dir : wish_dir;
        if (!dir || VectorLength((vec_t *)dir) <= 0.1f)
            continue;
        VectorMA(eye_s, 118.0f, (vec_t *)dir, eye_e);
        dtr = gi.trace(eye_s, vec3_origin, vec3_origin, eye_e, bot_ent, MASK_SOLID);
        if (dtr.fraction < 1.0f && dtr.ent && dtr.ent->inuse && dtr.ent->classname &&
            (strcmp(dtr.ent->classname, "func_door") == 0 || strcmp(dtr.ent->classname, "func_door_rotating") == 0))
        {
            edict_t *dm = (dtr.ent->teammaster && dtr.ent->teammaster->inuse) ? dtr.ent->teammaster : dtr.ent;
            qboolean start_open = (dm->spawnflags & DOOR_START_OPEN) ? true : false;
            int st = dm->moveinfo.state;
            if ((!start_open && st == STATE_UP) || (start_open && st == STATE_DOWN))
                hit = dtr.ent;
        }
    }

    if (!hit && g_edicts && globals.num_edicts > 1)
    {
        float best_dd = 112.0f;
        int start_i = (maxclients && maxclients->value > 0) ? ((int)maxclients->value + 1) : 1;
        int ei;
        if (steer_dir && VectorLength((vec_t *)steer_dir) > 0.1f)
            VectorCopy(steer_dir, pref_d);
        else if (wish_dir && VectorLength((vec_t *)wish_dir) > 0.1f)
            VectorCopy(wish_dir, pref_d);
        else
            AngleVectors(b ? (vec_t *)b->cur_angles : bot_ent->s.angles, pref_d, NULL, NULL);
        pref_d[2] = 0.0f;
        if (VectorNormalize(pref_d) > 0.1f)
        {
            for (ei = start_i; ei < globals.num_edicts; ei++)
            {
                edict_t *e = &g_edicts[ei];
                edict_t *dm;
                qboolean start_open;
                int st;
                vec3_t dc, to_d;
                float dd;
                if (!e->inuse || !e->classname)
                    continue;
                if (strcmp(e->classname, "func_door") != 0 && strcmp(e->classname, "func_door_rotating") != 0)
                    continue;
                dm = (e->teammaster && e->teammaster->inuse) ? e->teammaster : e;
                start_open = (dm->spawnflags & DOOR_START_OPEN) ? true : false;
                st = dm->moveinfo.state;
                if (!((!start_open && st == STATE_UP) || (start_open && st == STATE_DOWN)))
                    continue;
                if (e->absmax[0] <= e->absmin[0] && e->absmax[1] <= e->absmin[1])
                    continue;
                VectorAdd(e->absmin, e->absmax, dc);
                VectorScale(dc, 0.5f, dc);
                if (strcmp(e->classname, "func_door") == 0)
                {
                    const vec_t *closed_orig = start_open ? e->pos2 : e->pos1;
                    dc[0] += closed_orig[0] - e->s.origin[0];
                    dc[1] += closed_orig[1] - e->s.origin[1];
                    dc[2] += closed_orig[2] - e->s.origin[2];
                }
                if (fabsf(dc[2] - eye_s[2]) > 72.0f)
                    continue;
                VectorSubtract(dc, bot_ent->s.origin, to_d);
                to_d[2] = 0.0f;
                dd = VectorNormalize(to_d);
                if (dd < best_dd && DotProduct(to_d, pref_d) >= 0.35f)
                {
                    best_dd = dd;
                    hit = e;
                }
            }
        }
    }

    if (!hit)
        return false;

    if (out_door) *out_door = hit;
    if (out_center)
    {
        if (hit->absmax[0] > hit->absmin[0] || hit->absmax[1] > hit->absmin[1])
        {
            VectorAdd(hit->absmin, hit->absmax, out_center);
            VectorScale(out_center, 0.5f, out_center);
            if (hit->classname && strcmp(hit->classname, "func_door") == 0)
            {
                edict_t *dm = (hit->teammaster && hit->teammaster->inuse) ? hit->teammaster : hit;
                const vec_t *closed_orig = (dm->spawnflags & DOOR_START_OPEN) ? hit->pos2 : hit->pos1;
                out_center[0] += closed_orig[0] - hit->s.origin[0];
                out_center[1] += closed_orig[1] - hit->s.origin[1];
                out_center[2] += closed_orig[2] - hit->s.origin[2];
            }
        }
        else
        {
            VectorCopy(hit->s.origin, out_center);
        }
    }
    return true;
}

qboolean JB_NavPointInHazardPush(const vec3_t pos)
{
    int i;
    if (!pos)
        return false;
    for (i = 0; i < jb_nav.num_push_pads; i++)
    {
        if (!jb_nav.push_pads[i].is_hazard)
            continue;
        if (pos[0] >= jb_nav.push_pads[i].mins[0] - 16.0f && pos[0] <= jb_nav.push_pads[i].maxs[0] + 16.0f &&
            pos[1] >= jb_nav.push_pads[i].mins[1] - 16.0f && pos[1] <= jb_nav.push_pads[i].maxs[1] + 16.0f &&
            pos[2] >= jb_nav.push_pads[i].mins[2] - 16.0f && pos[2] <= jb_nav.push_pads[i].maxs[2] + 16.0f)
            return true;
    }
    for (i = 0; i < jb_num_hurt_boxes; i++)
    {
        if (!jb_hurt_boxes[i].ent || !jb_hurt_boxes[i].ent->inuse || jb_hurt_boxes[i].ent->solid == SOLID_NOT)
            continue;
        if (pos[0] >= jb_hurt_boxes[i].mins[0] - 16.0f && pos[0] <= jb_hurt_boxes[i].maxs[0] + 16.0f &&
            pos[1] >= jb_hurt_boxes[i].mins[1] - 16.0f && pos[1] <= jb_hurt_boxes[i].maxs[1] + 16.0f &&
            pos[2] >= jb_hurt_boxes[i].mins[2] - 18.0f && pos[2] <= jb_hurt_boxes[i].maxs[2] + 20.0f)
            return true;
    }
    /* Active non-elevator horizontal/crushing func_train moving hazards (e.g. vip_area chasm trains) */
    for (i = 0; i < jb_num_haz_trains; i++)
    {
        edict_t *te = jb_haz_trains[i];
        if (!te || !te->inuse || te->solid == SOLID_NOT)
            continue;
        if (fabsf(te->velocity[0]) < 20.0f && fabsf(te->velocity[1]) < 20.0f && fabsf(te->velocity[2]) < 20.0f)
            continue;
        if (pos[0] >= te->absmin[0] - 24.0f && pos[0] <= te->absmax[0] + 24.0f &&
            pos[1] >= te->absmin[1] - 24.0f && pos[1] <= te->absmax[1] + 24.0f &&
            pos[2] >= te->absmin[2] - 32.0f && pos[2] <= te->absmax[2] + 56.0f)
            return true;
    }
    return false;
}

qboolean JB_NavPointDropHazardous(edict_t *ent, const vec3_t pos)
{
    vec3_t drop_s, drop_e;
    trace_t tr;
    int cont, hi;
    float drop_depth;

    if (!pos)
        return false;
    if (JB_NavPointInHazardPush(pos))
        return true;
    cont = gi.pointcontents((vec_t *)pos);
    if (cont & (CONTENTS_LAVA | CONTENTS_SLIME))
        return true;

    VectorCopy(pos, drop_s);
    drop_s[2] += 4.0f;
    VectorSet(drop_e, drop_s[0], drop_s[1], drop_s[2] - 2800.0f);
    tr = gi.trace(drop_s, vec3_origin, vec3_origin, drop_e, ent, MASK_SOLID | MASK_WATER);
    if (tr.startsolid)
        return false;

    cont = gi.pointcontents(tr.endpos);
    if (cont & (CONTENTS_LAVA | CONTENTS_SLIME))
        return true;
    if (JB_NavPointInHazardPush(tr.endpos))
        return true;

    drop_depth = drop_s[2] - tr.endpos[2];
    /* Non-water lethal drop-off (> 480u healthy, > 320u wounded; Kingpin P_FallingDamage = 0.0648*h) */
    {
        float max_drop = (ent && ent->health > 0 && ent->health <= 40) ? 320.0f : 480.0f;
        if (!(tr.contents & MASK_WATER) && !(cont & MASK_WATER) && drop_depth > max_drop)
            return true;
    }

    /* Check if the vertical drop column passes through any trigger_hurt brush volume */
    if (drop_depth > 48.0f)
    {
        for (hi = 0; hi < jb_num_hurt_boxes; hi++)
        {
            if (!jb_hurt_boxes[hi].ent || !jb_hurt_boxes[hi].ent->inuse ||
                jb_hurt_boxes[hi].ent->solid == SOLID_NOT)
                continue;
            if (drop_s[0] >= jb_hurt_boxes[hi].mins[0] - 14.0f &&
                drop_s[0] <= jb_hurt_boxes[hi].maxs[0] + 14.0f &&
                drop_s[1] >= jb_hurt_boxes[hi].mins[1] - 14.0f &&
                drop_s[1] <= jb_hurt_boxes[hi].maxs[1] + 14.0f &&
                jb_hurt_boxes[hi].maxs[2] >= tr.endpos[2] - 16.0f &&
                jb_hurt_boxes[hi].mins[2] <= drop_s[2] + 16.0f)
                return true;
        }
    }
    return false;
}

int JB_NavFindBlockingSwitchGate(edict_t *bot_ent, const vec3_t steer_dir, const vec3_t wish_dir)
{
    vec3_t eye_s, eye_e;
    trace_t tr;
    int pass, gi_idx;

    if (!bot_ent || jb_nav.num_switch_gates <= 0)
        return -1;

    VectorSet(eye_s, bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] + 18.0f);
    for (pass = 0; pass < 2; pass++)
    {
        const float *dir = (pass == 0) ? steer_dir : wish_dir;
        if (!dir || VectorLength((vec_t *)dir) <= 0.1f)
            continue;
        VectorMA(eye_s, 136.0f, (vec_t *)dir, eye_e);
        tr = gi.trace(eye_s, vec3_origin, vec3_origin, eye_e, bot_ent, MASK_SOLID);
        if (tr.fraction < 1.0f && tr.ent && tr.ent->inuse)
        {
            for (gi_idx = 0; gi_idx < jb_nav.num_switch_gates; gi_idx++)
            {
                jb_switch_gate_t *sg = &jb_nav.switch_gates[gi_idx];
                if (sg->blocker == tr.ent && sg->opener && sg->opener->inuse)
                {
                    if (sg->blocker->solid == SOLID_NOT)
                        continue;
                    if (sg->blocker->classname &&
                        (strcmp(sg->blocker->classname, "func_door") == 0 ||
                         strcmp(sg->blocker->classname, "func_door_rotating") == 0))
                    {
                        edict_t *dm = (sg->blocker->teammaster && sg->blocker->teammaster->inuse) ? sg->blocker->teammaster : sg->blocker;
                        qboolean start_open = (dm->spawnflags & DOOR_START_OPEN) ? true : false;
                        int st = dm->moveinfo.state;
                        qboolean is_closed = (!start_open && (st == STATE_BOTTOM || st == STATE_DOWN)) ||
                                             (start_open && (st == STATE_TOP || st == STATE_UP));
                        if (!is_closed)
                            continue;
                    }
                    return gi_idx;
                }
            }
        }
    }
    return -1;
}

static qboolean jb_is_shootable_explosive(const edict_t *e)
{
    if (!e || !e->inuse || !e->classname)
        return false;
    if (strcmp(e->classname, "func_explosive") != 0)
        return false;
    if (e->solid == SOLID_NOT || (e->svflags & SVF_NOCLIENT))
        return false;
    /* Note: Crash 0.6d respawn_funcexp() re-runs SP_func_explosive(), which restores
     * SOLID_BSP + DAMAGE_YES without resetting negative overkill health from the prior round
     * (e.g. vip_felicity health=1/10 vent grates carry health=-34/-25 in Round 2+).
     * Any SOLID_BSP DAMAGE_YES func_explosive with health <= 600 shatters on impact in T_Damage. */
    if (e->takedamage == DAMAGE_NO || e->health > 600)
        return false;
    return true;
}

static qboolean jb_is_shootable_explosive_for_bot(const edict_t *e, const jb_bot_t *b)
{
    if (!jb_is_shootable_explosive(e))
        return false;
    /* Skip freestanding high-blast explosive crates/barrels (dmg >= 100, e.g. vip_area *80..*84)
     * unless the bot is genuinely stuck/blocked or it spans a wide hallway barricade (>= 110u)! */
    if (e->dmg >= 100 && (!b || b->stuck_accum < 0.25f))
    {
        float wx = e->absmax[0] - e->absmin[0];
        float wy = e->absmax[1] - e->absmin[1];
        if (wx < 110.0f && wy < 110.0f)
            return false;
    }
    return true;
}

static void jb_explosive_aim_point(const edict_t *e, const vec3_t fallback_hit, vec3_t out_center)
{
    if (e && (e->absmax[0] > e->absmin[0] || e->absmax[1] > e->absmin[1] || e->absmax[2] > e->absmin[2]))
    {
        VectorAdd(e->absmin, e->absmax, out_center);
        VectorScale(out_center, 0.5f, out_center);
    }
    else
    {
        VectorCopy(fallback_hit, out_center);
    }
}

qboolean JB_NavFindBlockingBreakableEx(edict_t *bot_ent, const jb_bot_t *b, const vec3_t steer_dir,
                                       const vec3_t wish_dir, edict_t **out_ent, vec3_t out_center)
{
    static const float z_offs[3] = { 18.0f, 4.0f, 34.0f };
    static const float ang_offs[3] = { 0.0f, 22.0f, -22.0f };
    const int break_mask = MASK_SHOT | MASK_ALPHA;
    vec3_t dirs[2];
    int num_dirs = 0, d_idx, z_idx, a_idx, ei;
    float ray_len = (b && b->stuck_accum > 0.20f) ? 235.0f : 195.0f;
    vec3_t eye, tgt3d;
    qboolean has_tgt3d = false, want_drop = false;

    if (out_ent) *out_ent = NULL;
    if (!bot_ent)
        return false;

    VectorCopy(bot_ent->s.origin, eye);
    eye[2] += (bot_ent->viewheight > 4) ? (float)bot_ent->viewheight : 18.0f;
    VectorClear(tgt3d);

    /* Derive 3D path/goal target so horizontal floor grates & downward vent drops are detected
     * even when standing directly over the drop point (where 2D steer_dir shrinks near zero). */
    if (b)
    {
        if (jb_nav.nodes && b->path_len > 0 && b->path_idx < b->path_len)
        {
            int wn = b->path[b->path_idx];
            if (wn >= 0 && wn < jb_nav.num_nodes)
            {
                VectorCopy(jb_nav.nodes[wn].origin, tgt3d);
                has_tgt3d = true;
                if (b->path_idx + 1 < b->path_len)
                {
                    int wn2 = b->path[b->path_idx + 1];
                    if (wn2 >= 0 && wn2 < jb_nav.num_nodes &&
                        jb_dist2d(bot_ent->s.origin, tgt3d) < 64.0f &&
                        fabsf(tgt3d[2] - bot_ent->s.origin[2]) < 36.0f &&
                        jb_nav.nodes[wn2].origin[2] < bot_ent->s.origin[2] - 32.0f)
                    {
                        VectorCopy(jb_nav.nodes[wn2].origin, tgt3d);
                    }
                }
            }
        }
        if (!has_tgt3d && b->goal_type != JB_GOAL_EXPLORE)
        {
            VectorCopy(b->goal_pos, tgt3d);
            has_tgt3d = true;
        }
        if (has_tgt3d && tgt3d[2] < bot_ent->s.origin[2] - 32.0f)
            want_drop = true;
    }

    if (steer_dir && VectorLength((vec_t *)steer_dir) > 0.1f)
    {
        VectorCopy(steer_dir, dirs[num_dirs]);
        dirs[num_dirs][2] = 0.0f;
        if (VectorNormalize(dirs[num_dirs]) > 0.1f)
            num_dirs++;
    }
    if (wish_dir && VectorLength((vec_t *)wish_dir) > 0.1f)
    {
        vec3_t wd;
        VectorCopy(wish_dir, wd);
        wd[2] = 0.0f;
        if (VectorNormalize(wd) > 0.1f && (num_dirs == 0 || DotProduct(wd, dirs[0]) < 0.94f))
        {
            VectorCopy(wd, dirs[num_dirs]);
            num_dirs++;
        }
    }

    /* 0. Direct floor/drop-blocking func_explosive check (e.g. vip_felicity horizontal vent grate *8):
     *    - Standing directly on a shootable func_explosive while wanting to drop below
     *    - Straight-down trace under feet while wanting to drop below (or stuck)
     *    - Direct 3D ray from eye toward tgt3d (catches both angled floor grates & vertical shaft vents!) */
    if (want_drop && jb_is_shootable_explosive(bot_ent->groundentity))
    {
        vec3_t ctr;
        trace_t vtr;
        jb_explosive_aim_point(bot_ent->groundentity, bot_ent->s.origin, ctr);
        vtr = gi.trace(eye, vec3_origin, vec3_origin, ctr, bot_ent, break_mask);
        if (vtr.ent != bot_ent->groundentity && vtr.fraction < 0.95f)
        {
            vec3_t down_e;
            VectorSet(down_e, bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] - 64.0f);
            vtr = gi.trace(eye, vec3_origin, vec3_origin, down_e, bot_ent, break_mask);
            if (vtr.ent == bot_ent->groundentity)
                VectorCopy(vtr.endpos, ctr);
        }
        if (out_ent) *out_ent = bot_ent->groundentity;
        if (out_center) VectorCopy(ctr, out_center);
        return true;
    }

    if (want_drop || (b && b->stuck_accum > 0.20f))
    {
        vec3_t down_e;
        trace_t dtr;
        VectorSet(down_e, bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] - 64.0f);
        dtr = gi.trace(eye, vec3_origin, vec3_origin, down_e, bot_ent, break_mask);
        if (dtr.fraction < 1.0f && jb_is_shootable_explosive(dtr.ent) &&
            (want_drop || (dtr.ent->absmax[2] - dtr.ent->absmin[2]) <= 16.0f))
        {
            vec3_t ctr;
            trace_t vtr;
            jb_explosive_aim_point(dtr.ent, dtr.endpos, ctr);
            vtr = gi.trace(eye, vec3_origin, vec3_origin, ctr, bot_ent, break_mask);
            if (vtr.ent != dtr.ent && vtr.fraction < 0.95f)
                VectorCopy(dtr.endpos, ctr);
            if (out_ent) *out_ent = dtr.ent;
            if (out_center) VectorCopy(ctr, out_center);
            return true;
        }
    }

    if (has_tgt3d)
    {
        vec3_t to3, ray_e;
        float len3;
        VectorSubtract(tgt3d, eye, to3);
        len3 = VectorLength(to3);
        if (len3 > 8.0f)
        {
            float probe3 = (len3 < ray_len) ? len3 : ray_len;
            trace_t tr3;
            VectorScale(to3, probe3 / len3, to3);
            VectorAdd(eye, to3, ray_e);
            tr3 = gi.trace(eye, vec3_origin, vec3_origin, ray_e, bot_ent, break_mask);
            if (tr3.fraction < 1.0f && jb_is_shootable_explosive(tr3.ent))
            {
                vec3_t ctr;
                trace_t vtr;
                jb_explosive_aim_point(tr3.ent, tr3.endpos, ctr);
                vtr = gi.trace(eye, vec3_origin, vec3_origin, ctr, bot_ent, break_mask);
                if (vtr.ent != tr3.ent && vtr.fraction < 0.95f)
                    VectorCopy(tr3.endpos, ctr);
                if (out_ent) *out_ent = tr3.ent;
                if (out_center) VectorCopy(ctr, out_center);
                return true;
            }
        }
    }

    if (num_dirs == 0 && !want_drop)
        return false;

    /* 1. Multi-height, multi-angle forward ray sweep (catches vents, grates, glass & barricades!) */
    for (d_idx = 0; d_idx < num_dirs; d_idx++)
    {
        float base_yaw = vectoyaw(dirs[d_idx]);
        for (a_idx = 0; a_idx < 3; a_idx++)
        {
            vec3_t r_ang, r_fwd;
            VectorSet(r_ang, 0.0f, JB_AngleMod(base_yaw + ang_offs[a_idx]), 0.0f);
            AngleVectors(r_ang, r_fwd, NULL, NULL);
            r_fwd[2] = 0.0f;
            VectorNormalize(r_fwd);

            for (z_idx = 0; z_idx < 3; z_idx++)
            {
                vec3_t ray_s, ray_e;
                trace_t tr;
                VectorSet(ray_s, bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] + z_offs[z_idx]);
                VectorMA(ray_s, ray_len, r_fwd, ray_e);
                tr = gi.trace(ray_s, vec3_origin, vec3_origin, ray_e, bot_ent, break_mask);
                if (tr.fraction < 1.0f && jb_is_shootable_explosive_for_bot(tr.ent, b))
                {
                    vec3_t ctr;
                    trace_t vtr;
                    jb_explosive_aim_point(tr.ent, tr.endpos, ctr);
                    vtr = gi.trace(eye, vec3_origin, vec3_origin, ctr, bot_ent, break_mask);
                    if (vtr.ent != tr.ent && vtr.fraction < 0.95f)
                        VectorCopy(tr.endpos, ctr);
                    if (out_ent) *out_ent = tr.ent;
                    if (out_center) VectorCopy(ctr, out_center);
                    return true;
                }
            }

            /* Downward-angled step probe when heading for a drop: catches floor grates 1-2 steps ahead */
            if (want_drop && a_idx == 0)
            {
                vec3_t ray_e;
                trace_t tr;
                VectorSet(ray_e, bot_ent->s.origin[0] + r_fwd[0] * 80.0f,
                                 bot_ent->s.origin[1] + r_fwd[1] * 80.0f,
                                 bot_ent->s.origin[2] - 44.0f);
                tr = gi.trace(eye, vec3_origin, vec3_origin, ray_e, bot_ent, break_mask);
                if (tr.fraction < 1.0f && jb_is_shootable_explosive(tr.ent))
                {
                    vec3_t ctr;
                    trace_t vtr;
                    jb_explosive_aim_point(tr.ent, tr.endpos, ctr);
                    vtr = gi.trace(eye, vec3_origin, vec3_origin, ctr, bot_ent, break_mask);
                    if (vtr.ent != tr.ent && vtr.fraction < 0.95f)
                        VectorCopy(tr.endpos, ctr);
                    if (out_ent) *out_ent = tr.ent;
                    if (out_center) VectorCopy(ctr, out_center);
                    return true;
                }
            }
        }
    }

    /* 2. Proximity blocking func_explosive scan along desired path (crucial for thin grates/barricades
     *    like vip_felicity Mafia spawn when approaching, standing over, or stuck against the brush face!) */
    if (g_edicts && globals.num_edicts > 1)
    {
        edict_t *best_e = NULL;
        vec3_t best_ctr;
        float best_d = (b && b->stuck_accum > 0.20f) ? 240.0f : 175.0f;
        int start_i = (maxclients && maxclients->value > 0) ? ((int)maxclients->value + 1) : 1;

        VectorClear(best_ctr);

        for (ei = start_i; ei < globals.num_edicts; ei++)
        {
            edict_t *e = &g_edicts[ei];
            vec3_t ctr, nearest, to_e;
            float box_d, dz, dot_best = -1.0f;
            qboolean is_floor_grate;
            int a;
            trace_t vtr;

            if (!jb_is_shootable_explosive_for_bot(e, b))
                continue;
            jb_explosive_aim_point(e, e->s.origin, ctr);

            /* Distance from bot to closest point on brush AABB */
            for (a = 0; a < 3; a++)
            {
                if (bot_ent->s.origin[a] < e->absmin[a])      nearest[a] = e->absmin[a];
                else if (bot_ent->s.origin[a] > e->absmax[a]) nearest[a] = e->absmax[a];
                else                                          nearest[a] = bot_ent->s.origin[a];
            }
            box_d = jb_dist3d(bot_ent->s.origin, nearest);
            if (box_d >= best_d)
                continue;
            dz = fabsf(ctr[2] - eye[2]);
            if (dz > 96.0f)
                continue;

            is_floor_grate = ((e->absmax[2] - e->absmin[2]) <= 16.0f &&
                              e->absmax[2] <= bot_ent->s.origin[2] + 6.0f &&
                              e->absmin[2] >= bot_ent->s.origin[2] - 48.0f) ? true : false;

            if (is_floor_grate && want_drop && box_d < 96.0f)
            {
                /* Floor vent grate right underneath / beside our drop path: no horizontal cone filter! */
                dot_best = 1.0f;
            }
            else if (num_dirs > 0)
            {
                VectorSubtract(ctr, bot_ent->s.origin, to_e);
                to_e[2] = 0.0f;
                if (VectorNormalize(to_e) > 0.1f)
                {
                    for (d_idx = 0; d_idx < num_dirs; d_idx++)
                    {
                        float dp = DotProduct(to_e, dirs[d_idx]);
                        if (dp > dot_best) dot_best = dp;
                    }
                }
                else
                {
                    dot_best = 1.0f;
                }

                if (dot_best < ((box_d < 64.0f && b && b->stuck_accum > 0.20f) ? 0.05f : 0.42f))
                    continue;
            }
            else
            {
                continue;
            }

            /* Verify direct MASK_SHOT|MASK_ALPHA line to brush so we never shoot through solid walls.
             * Also probe slightly inset from nearest corner so wall-framed duct grates aren't clipped by trim! */
            vtr = gi.trace(eye, vec3_origin, vec3_origin, ctr, bot_ent, break_mask);
            if (vtr.ent != e && vtr.fraction < 0.92f)
            {
                vec3_t inset;
                inset[0] = nearest[0] * 0.80f + ctr[0] * 0.20f;
                inset[1] = nearest[1] * 0.80f + ctr[1] * 0.20f;
                inset[2] = nearest[2] * 0.80f + ctr[2] * 0.20f;
                vtr = gi.trace(eye, vec3_origin, vec3_origin, inset, bot_ent, break_mask);
                if (vtr.ent != e && vtr.fraction < 0.92f)
                {
                    vtr = gi.trace(eye, vec3_origin, vec3_origin, nearest, bot_ent, break_mask);
                    if (vtr.ent != e && vtr.fraction < 0.92f)
                        continue;
                }
                VectorCopy(vtr.endpos, ctr);
            }

            best_d = box_d;
            best_e = e;
            VectorCopy(ctr, best_ctr);
        }

        if (best_e)
        {
            if (out_ent) *out_ent = best_e;
            if (out_center) VectorCopy(best_ctr, out_center);
            return true;
        }
    }

    return false;
}

qboolean JB_NavFindBlockingBreakable(edict_t *bot_ent, const vec3_t steer_dir, edict_t **out_ent, vec3_t out_center)
{
    return JB_NavFindBlockingBreakableEx(bot_ent, NULL, steer_dir, NULL, out_ent, out_center);
}

float JB_NavSampleAmbientNoise(const vec3_t pos)
{
    float total = 0.0f;
    int i;
    if (!pos || jb_nav.num_ambient_emitters <= 0)
        return 0.0f;

    for (i = 0; i < jb_nav.num_ambient_emitters; i++)
    {
        jb_ambient_emitter_t *ae = &jb_nav.ambient_emitters[i];
        float d, att;
        if (!ae->ent || !ae->ent->inuse)
            continue;
        if (ae->ent->s.sound == 0 && !(ae->ent->spawnflags & 1))
            continue;
        d = jb_dist3d(pos, ae->origin);
        if (d >= ae->radius)
            continue;
        att = 1.0f - (d / ae->radius);
        total += ae->loudness * att * att;
    }
    if (total > 1.0f) total = 1.0f;
    return total;
}

int JB_NavFindJumpPadForGoal(const vec3_t origin, const vec3_t goal_pos, float max_dist)
{
    int i, best = -1;
    float best_sc = -1e9f;
    qboolean caller_in_deep_water = false;

    if (!origin || !goal_pos || jb_nav.num_push_pads <= 0)
        return -1;
    if (gi.pointcontents && (gi.pointcontents((vec_t *)origin) & MASK_WATER) &&
        !JB_NavPointWaterIsShallow(origin, NULL, NULL))
        caller_in_deep_water = true;

    for (i = 0; i < jb_nav.num_push_pads; i++)
    {
        float d, dz, entry_z, pad_h, align = 0.0f, sc;
        vec3_t to_g, hdir, entry_p;
        qboolean pad_is_water = false;

        if (jb_nav.push_pads[i].is_hazard || jb_nav.push_pads[i].is_relay)
            continue;
        if (jb_nav.push_pads[i].movedir[2] < 0.18f)
            continue; /* Only upward jump pads / lifts */
        pad_h = jb_nav.push_pads[i].maxs[2] - jb_nav.push_pads[i].mins[2];
        entry_z = (pad_h <= 24.0f) ? (jb_nav.push_pads[i].maxs[2] + 18.0f)
                                   : (jb_nav.push_pads[i].mins[2] + 24.0f);
        VectorSet(entry_p, jb_nav.push_pads[i].center[0], jb_nav.push_pads[i].center[1], entry_z);
        if (jb_nav.push_pads[i].pad_node >= 0 && jb_nav.push_pads[i].pad_node < jb_nav.num_nodes &&
            JB_NavNodeIsWater(jb_nav.push_pads[i].pad_node))
        {
            pad_is_water = true;
            entry_z = jb_nav.nodes[jb_nav.push_pads[i].pad_node].origin[2];
        }
        else if (gi.pointcontents && (gi.pointcontents(entry_p) & MASK_WATER) &&
                 !JB_NavPointWaterIsShallow(entry_p, NULL, NULL))
        {
            pad_is_water = true;
        }
        /* Never hijack a dry/shallow-ground bot (e.g. Bagman cash carrier) into a deep underwater geyser! */
        if (pad_is_water && !caller_in_deep_water)
            continue;
        dz = fabsf(entry_z - origin[2]);
        if (dz > 110.0f)
            continue;
        d = jb_dist2d(origin, jb_nav.push_pads[i].center);
        if (d > max_dist)
            continue;

        /* Prefer exact simulated landing destination (handles 2-stage bent relay chains like
         * team_terra_firma_b12 PAD#3->PAD#4->Nikki balcony where initial movedir points away from goal!) */
        if (jb_nav.push_pads[i].has_landing)
        {
            float d_cur = jb_dist3d(origin, goal_pos);
            float d_land = jb_dist3d(jb_nav.push_pads[i].landing_pos, goal_pos);
            if (d_land >= d_cur - 120.0f)
                continue;
            sc = (d_cur - d_land) * 0.85f - d * 0.55f + 220.0f;
            if (sc > best_sc)
            {
                best_sc = sc;
                best = i;
            }
            continue;
        }

        VectorSubtract(goal_pos, jb_nav.push_pads[i].center, to_g);
        to_g[2] = 0.0f;
        VectorSet(hdir, jb_nav.push_pads[i].movedir[0], jb_nav.push_pads[i].movedir[1], 0.0f);
        if (jb_nav.push_pads[i].movedir[2] > 0.85f)
        {
            align = 0.65f; /* Pure vertical elevator/chute lift (e.g. team_deathpit_2024) */
        }
        else if (VectorLength(hdir) > 0.05f && VectorLength(to_g) > 16.0f)
        {
            VectorNormalize(hdir);
            VectorNormalize(to_g);
            align = DotProduct(hdir, to_g);
            if (align < 0.25f)
                continue; /* Launches the wrong direction */
        }
        sc = align * 400.0f - d * 0.55f + jb_nav.push_pads[i].speed * 0.4f;
        if (sc > best_sc)
        {
            best_sc = sc;
            best = i;
        }
    }
    return best;
}

/* On nav-less / cold-start maps (team_sr, team_pv, team_rc, team_towers), run a lightweight BFS from
 * b->cur_node over actual connected edges and pick ONLY from reachable nodes in the bot's connected
 * component (NEVER an unreachable 0-edge seed anchor!). Prefers nodes making spatial progress toward
 * goal_pos, and falls back to the best reachable low-visit detour frontier so bots smoothly expand
 * around walls & up stairs instead of stalling in local-minimum corners! */
int JB_NavPickFrontierToward(const edict_t *bot_ent, const jb_bot_t *b, const vec3_t goal_pos)
{
    static byte *bfs_vis = NULL;
    static int  *bfs_q = NULL;
    static int   bfs_cap = 0;
    int i, qh = 0, qt = 0;
    int best_closer = -1, best_detour = -1;
    float best_closer_sc = -1e9f, best_detour_sc = -1e9f;
    float cur_d;

    if (!bot_ent || !b || !goal_pos || !jb_nav.nodes || jb_nav.num_nodes < 2 ||
        b->cur_node < 0 || b->cur_node >= jb_nav.num_nodes)
        return -1;

    if (jb_nav.num_nodes > bfs_cap)
    {
        int ncap = jb_nav.num_nodes + 256;
        byte *nv = (byte *)realloc(bfs_vis, (size_t)ncap);
        int  *nq = (int  *)realloc(bfs_q,   (size_t)ncap * sizeof(int));
        if (!nv || !nq)
        {
            if (nv) bfs_vis = nv;
            if (nq) bfs_q = nq;
            return -1;
        }
        bfs_vis = nv;
        bfs_q = nq;
        bfs_cap = ncap;
    }

    memset(bfs_vis, 0, (size_t)jb_nav.num_nodes);
    bfs_vis[b->cur_node] = 1;
    bfs_q[qt++] = b->cur_node;

    while (qh < qt)
    {
        int u = bfs_q[qh++];
        jb_node_t *un = &jb_nav.nodes[u];
        int ei;
        for (ei = 0; ei < un->num_edges; ei++)
        {
            jb_edge_t *e = &un->edges[ei];
            int v = e->to;
            if (v < 0 || v >= jb_nav.num_nodes || bfs_vis[v])
                continue;
            if ((e->is_hint && e->failures >= 2) ||
                (!e->is_hint && e->failures >= 3 && e->failures >= e->successes * 2))
                continue;
            bfs_vis[v] = 1;
            bfs_q[qt++] = v;
        }
    }

    cur_d = jb_dist3d(bot_ent->s.origin, goal_pos);

    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        float dg, dself, sc;
        jb_node_t *n;
        if (!bfs_vis[i] || i == b->cur_node)
            continue;
        n = &jb_nav.nodes[i];
        if (n->type == JB_NODE_AIR || (JB_NavNodeIsWater(i) && !JB_NavEntInDeepWater(bot_ent)))
            continue;
        if (JB_NavPointInHazardPush(n->origin))
            continue;
        if (JB_NavIsTaboo(b, i))
            continue;
        dself = jb_dist3d(bot_ent->s.origin, n->origin);
        if (dself < 120.0f || dself > 2400.0f)
            continue;
        dg = jb_dist3d(n->origin, goal_pos);

        if (dg < cur_d - 48.0f)
        {
            sc = (cur_d - dg) - dself * 0.20f - (float)n->visits * 4.0f;
            if (n->num_edges <= 2) sc += 65.0f; /* Unexplored frontier edge node! */
            if (sc > best_closer_sc)
            {
                best_closer_sc = sc;
                best_closer = i;
            }
        }
        else if (n->visits <= 3 || n->num_edges <= 2)
        {
            /* Detour frontier: expand around walls/stairs via low-visit edge nodes when stuck in a local minimum! */
            sc = -dg * 0.55f - (float)n->visits * 28.0f + ((dself < 900.0f) ? (dself * 0.15f) : 135.0f);
            if (n->num_edges <= 2) sc += 140.0f;
            if (sc > best_detour_sc)
            {
                best_detour_sc = sc;
                best_detour = i;
            }
        }
    }
    if (best_closer >= 0)
        return best_closer;
    /* If already standing at a brand-new unexplored corridor tip (and NOT tabooed from a dead-end loop!),
     * return -1 so JB_NavSteer keeps pushing forward down the open hallway instead of turning backward! */
    if (!JB_NavIsTaboo(b, b->cur_node) &&
        jb_nav.nodes[b->cur_node].num_edges <= 2 && jb_nav.nodes[b->cur_node].visits <= 2)
        return -1;
    return best_detour;
}

int JB_NavFindElevatorForEdge(int from_node, int to_node)
{
    int i;
    for (i = 0; i < jb_nav.num_elevators; i++)
    {
        if (jb_nav.elevators[i].bot_node == from_node && jb_nav.elevators[i].top_node == to_node)
            return i;
        if (jb_nav.elevators[i].top_node == from_node && jb_nav.elevators[i].bot_node == to_node)
            return i;
    }
    return -1;
}

/* =========================================================================
 * Map Size Estimation for Automatic Player Count Recommendation
 * ========================================================================= */
void JB_NavEstimateMapSize(void)
{
    vec3_t spawns[128];
    int n_spawns = 0;
#ifdef JB_MOD_CRASH
    vec3_t t1_sum = { 0.0f, 0.0f, 0.0f };
    vec3_t t2_sum = { 0.0f, 0.0f, 0.0f };
    int n_t1 = 0, n_t2 = 0;
#endif
    int i, j;
    vec3_t bmin = { 99999.0f, 99999.0f, 99999.0f };
    vec3_t bmax = { -99999.0f, -99999.0f, -99999.0f };
    double spread_sum = 0.0;
    int spread_n = 0;
    float span_x, span_y, span_z, area_k, avg_spread, vol_bonus, score;
    int rec_dm, rec_team, cap_sp;

    for (i = 1; i < globals.num_edicts; i++)
    {
        edict_t *e = &g_edicts[i];
        qboolean relevant = false;
        vec3_t epos;
        if (!e->inuse || !e->classname)
            continue;
        VectorCopy(e->s.origin, epos);
        if (jb_is_spawn_classname(e->classname))
        {
            relevant = true;
            if (n_spawns < 128)
            {
                VectorCopy(e->s.origin, spawns[n_spawns]);
                n_spawns++;
            }
#ifdef JB_MOD_CRASH
            if (strcmp(e->classname, "info_crash_start") == 0 || strcmp(e->classname, "info_vip_start") == 0)
            {
                VectorAdd(t1_sum, e->s.origin, t1_sum);
                n_t1++;
            }
            else if (strcmp(e->classname, "info_gang_start") == 0)
            {
                VectorAdd(t2_sum, e->s.origin, t2_sum);
                n_t2++;
            }
#endif
        }
        else if (strcmp(e->classname, "dm_safebag") == 0 ||
                 strcmp(e->classname, "dm_cashspawn") == 0 ||
                 strcmp(e->classname, "trigger_bomb") == 0 ||
                 strcmp(e->classname, "trigger_vip") == 0 ||
                 strncmp(e->classname, "weapon_", 7) == 0 ||
                 strncmp(e->classname, "item_armor", 10) == 0 ||
                 strncmp(e->classname, "item_health", 11) == 0)
        {
            relevant = true;
            /* Brush trigger entities have s.origin == (0,0,0); use true brush centroid */
            if ((strcmp(e->classname, "trigger_bomb") == 0 || strcmp(e->classname, "trigger_vip") == 0) &&
                (e->absmax[0] > e->absmin[0] || e->absmax[1] > e->absmin[1]))
            {
                VectorAdd(e->absmin, e->absmax, epos);
                VectorScale(epos, 0.5f, epos);
            }
        }
        if (relevant)
        {
            int k;
            for (k = 0; k < 3; k++)
            {
                if (epos[k] < bmin[k]) bmin[k] = epos[k];
                if (epos[k] > bmax[k]) bmax[k] = epos[k];
            }
        }
    }

    if (bmin[0] > bmax[0])
    {
        VectorSet(bmin, -1024.0f, -1024.0f, -256.0f);
        VectorSet(bmax,  1024.0f,  1024.0f,  256.0f);
    }

    VectorCopy(bmin, jb_nav.bounds_min);
    VectorCopy(bmax, jb_nav.bounds_max);
    jb_nav.spawn_count = n_spawns;

    for (i = 0; i < n_spawns; i++)
    {
        for (j = i + 1; j < n_spawns; j++)
        {
            spread_sum += jb_dist2d(spawns[i], spawns[j]);
            spread_n++;
        }
    }
    avg_spread = (spread_n > 0) ? (float)(spread_sum / (double)spread_n) : 900.0f;
    jb_nav.avg_spawn_spread = avg_spread;

    span_x = bmax[0] - bmin[0];
    span_y = bmax[1] - bmin[1];
    span_z = bmax[2] - bmin[2];
    area_k = (span_x * span_y) / 1000000.0f; /* millions of sq units */
    vol_bonus = (span_z > 220.0f) ? ((span_z - 220.0f) / 360.0f) : 0.0f;
    if (vol_bonus > 2.4f)
        vol_bonus = 2.4f;

#ifdef JB_MOD_CRASH
    /* Crash-calibrated level-dependent sizing:
     * Crash maps cluster 10-20 info_crash_start at one end & 10-20 info_gang_start at the opposite end
     * (which inflated the DM/Bagman spawn-count + pairwise-spread formula to 8v8 on dust/bunker/felicity!),
     * and tactical single-life round play runs best leaner:
     *   - Compact maps (vip_187_b2, xmas_kpdm3_crah, bom_zeppelin_b1):       3v3 (6)
     *   - Medium-compact maps (bom_cold, bom_dukeburger_b56):                4v4 (8)
     *   - Standard tactical maps (bom_dust_cz_b7, bom_sandman_b4, bunker,
     *     bom_office_cz_b13, vip_area, vip_felicity_ext_b6, vip_farm):       5v5 (10)
     *   - Very large maps (bom_caen, bom_area2_b1):                          6v6 (12)
     *   - Truly massive maps (>40M area + tall multi-floor):                 7v7 (14) */
    {
        float team_dist = avg_spread;
        float cr_vol = (vol_bonus > 1.8f) ? 1.8f : vol_bonus;
        float cr_td, cr_score;
        if (n_t1 > 0 && n_t2 > 0)
        {
            vec3_t c1, c2;
            VectorScale(t1_sum, 1.0f / (float)n_t1, c1);
            VectorScale(t2_sum, 1.0f / (float)n_t2, c2);
            team_dist = jb_dist2d(c1, c2);
        }
        cr_td = (team_dist > 3600.0f) ? 3600.0f : team_dist;
        cr_score = sqrtf(area_k > 0.1f ? area_k : 0.1f) * 1.45f +
                   (cr_td / 900.0f) +
                   cr_vol * 0.45f;

        rec_team = (int)(2.15f + cr_score * 0.35f);
        if (rec_team < 3) rec_team = 3;
        if (rec_team > 7) rec_team = 7;

        rec_dm = rec_team * 2;
        if (rec_dm < 6) rec_dm = 6;
        if (rec_dm > 14) rec_dm = 14;
        (void)cap_sp;
        (void)score;
    }
#else
    /* Combine playable footprint, 2D spawn spread, capped spawn count & multi-floor vertical volume */
    cap_sp = (n_spawns < 50) ? n_spawns : 50;
    score = sqrtf(area_k > 0.1f ? area_k : 0.1f) * 1.75f +
            (avg_spread / 480.0f) +
            ((float)cap_sp * 0.095f) +
            vol_bonus * 0.65f;

    /* Calibrated across 21 Kingpin BSPs (recommended full-match player counts):
     * Tiny 1v1/duel map:                           score ~3.0        ->  4 DM, 2v2 BM
     * Compact map (10th_street / team_stack):      score ~5.6..7.1   ->  6-8 DM, 3v3 BM
     * Medium map (green_river / jf / kpdm5):       score ~9.3..10.6  -> 10-11 DM, 5v5 BM
     * Large map (towers / embm_b10 / rival):       score ~11.5..13.1 -> 12-14 DM, 6v6-7v7 BM
     * Huge map (team_2estate* / pv / sr / rc):     score ~14.1..18.6 -> 15-16 DM, 7v7-8v8 BM
     */
    rec_dm = (int)(score + 1.2f);
    if (rec_dm < 4) rec_dm = 4;
    if (rec_dm > 16) rec_dm = 16;

    rec_team = (int)((score + 0.4f) * 0.52f);
    if (rec_team < 2) rec_team = 2;
    if (rec_team > 8) rec_team = 8;
#endif

    jb_nav.recommended_dm = rec_dm;
    jb_nav.recommended_per_team = rec_team;
}

/* =========================================================================
 * Persistent .jbk v2 Binary Save / Load (Compact Variable-Length Edges)
 * ========================================================================= */
typedef struct {
    unsigned int    magic;
    unsigned int    version;
    unsigned int    map_hash;
    int             num_nodes;
    int             num_items;
} jbk_header_t;

typedef struct {
    float           origin[3];
    byte            type;
    byte            flags;
    byte            num_edges;
    byte            reserved;
    unsigned short  visits;
    unsigned short  pad;
} jbk_node_hdr_v2_t;

typedef struct {
    int             to;
    byte            move_type;
    byte            is_hint;
    byte            flags;
    byte            pad;
    short           trick_idx;
    unsigned short  successes;
    unsigned short  failures;
    unsigned short  pad2;
    float           dist;
    float           launch_yaw;
    float           launch_speed;
} jbk_edge_v7_t;

typedef struct {
    float           origin[3];
    byte            kind;
    byte            team;
    byte            weapon_slot;
    byte            armor_slot;
    byte            discovered;
    byte            pad[3];
    int             nearest_node;
    float           respawn_interval;
    char            classname[32];
} jbk_item_v2_t;

static void jb_get_gamedir(char *out, size_t cap)
{
    cvar_t *gd = gi.cvar("game", "", 0);
    if (gd && gd->string && gd->string[0])
        strncpy(out, gd->string, cap - 1);
    else
        strncpy(out, "joybots", cap - 1);
    out[cap - 1] = '\0';
}

void JB_NavSaveKnowledge(void)
{
    char gamedir[64], dirpath[MAX_QPATH], path[MAX_QPATH];
    FILE *f;
    jbk_header_t hdr;
    int i, j, total_edges = 0;

    if (!jb_nav.loaded || !jb_nav.mapname[0] || !jb_save_knowledge || jb_save_knowledge->value <= 0)
        return;
    if (jb_nav.num_nodes <= 0 && jb_nav.num_items <= 0)
        return;
    if (jb_nav.num_nodes > 0 && !jb_nav.nodes)
        return;

    jb_get_gamedir(gamedir, sizeof(gamedir));
    Com_sprintf(dirpath, sizeof(dirpath), "%s/knowledge", gamedir);
    JB_MKDIR(dirpath);
    Com_sprintf(path, sizeof(path), "%s/knowledge/%s.jbk", gamedir, jb_nav.mapname);

    f = fopen(path, "wb");
    if (!f)
    {
        gi.dprintf("Joybots: failed to write %s\n", path);
        return;
    }

    hdr.magic = JB_JBK_MAGIC;
    hdr.version = JB_JBK_VERSION;
    hdr.map_hash = jb_nav.map_hash;
    hdr.num_nodes = jb_nav.num_nodes;
    hdr.num_items = jb_nav.num_items;
    fwrite(&hdr, sizeof(hdr), 1, f);

    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        jbk_node_hdr_v2_t nh;
        int ne = jb_nav.nodes[i].num_edges;
        if (ne < 0) ne = 0;
        if (ne > JB_MAX_EDGES) ne = JB_MAX_EDGES;

        memset(&nh, 0, sizeof(nh));
        VectorCopy(jb_nav.nodes[i].origin, nh.origin);
        nh.type = jb_nav.nodes[i].type;
        nh.flags = jb_nav.nodes[i].flags;
        nh.num_edges = (byte)ne;
        nh.visits = jb_nav.nodes[i].visits;
        fwrite(&nh, sizeof(nh), 1, f);

        /* Compact variable-length edge serialization: write ONLY num_edges records! */
        for (j = 0; j < ne; j++)
        {
            jbk_edge_v7_t de;
            const jb_edge_t *src = &jb_nav.nodes[i].edges[j];
            memset(&de, 0, sizeof(de));
            de.to = src->to;
            de.move_type = src->move_type;
            de.is_hint = src->is_hint;
            de.flags = src->flags;
            de.trick_idx = src->trick_idx;
            de.successes = src->successes;
            de.failures = src->failures;
            de.dist = src->dist;
            de.launch_yaw = src->launch_yaw;
            de.launch_speed = src->launch_speed;
            fwrite(&de, sizeof(de), 1, f);
            total_edges++;
        }
    }

    for (i = 0; i < jb_nav.num_items; i++)
    {
        jbk_item_v2_t di;
        memset(&di, 0, sizeof(di));
        VectorCopy(jb_nav.items[i].origin, di.origin);
        di.kind = jb_nav.items[i].kind;
        di.team = jb_nav.items[i].team;
        di.weapon_slot = jb_nav.items[i].weapon_slot;
        di.armor_slot = jb_nav.items[i].armor_slot;
        di.discovered = jb_nav.items[i].discovered;
        di.nearest_node = jb_nav.items[i].nearest_node;
        di.respawn_interval = jb_nav.items[i].respawn_interval;
        strncpy(di.classname, jb_nav.items[i].classname, sizeof(di.classname) - 1);
        fwrite(&di, sizeof(di), 1, f);
    }

    {
        int nt = jb_nav.num_tricks;
        if (nt < 0) nt = 0;
        if (nt > JB_MAX_TRICKS) nt = JB_MAX_TRICKS;
        fwrite(&nt, sizeof(nt), 1, f);
        if (nt > 0)
            fwrite(jb_nav.tricks, sizeof(jb_trick_meta_t), (size_t)nt, f);
    }

    fclose(f);
    jb_nav.dirty = false;
    jb_nav.last_save_time = level.time;
    gi.dprintf("Joybots: saved map knowledge v%d %s (%d nodes, %d edges, %d fixtures, %d tricks)\n",
               JB_JBK_VERSION, path, jb_nav.num_nodes, total_edges, jb_nav.num_items, jb_nav.num_tricks);
}

static qboolean jb_nav_load_jbk(const char *mapname, unsigned int expected_hash)
{
    char gamedir[64], path[MAX_QPATH];
    FILE *f;
    jbk_header_t hdr;
    int i, j;

    jb_get_gamedir(gamedir, sizeof(gamedir));
    Com_sprintf(path, sizeof(path), "%s/knowledge/%s.jbk", gamedir, mapname);
    f = fopen(path, "rb");
    if (!f)
        return false;

    if (fread(&hdr, sizeof(hdr), 1, f) != 1 || hdr.magic != JB_JBK_MAGIC)
    {
        fclose(f);
        return false;
    }

    if (hdr.version != JB_JBK_VERSION)
    {
        gi.dprintf("Joybots: %s is .jbk v%u (expected v%u) — rebuilding fresh v%u graph\n",
                   path, hdr.version, JB_JBK_VERSION, JB_JBK_VERSION);
        fclose(f);
        return false;
    }

    if (hdr.map_hash != expected_hash)
    {
        gi.dprintf("Joybots: map %s changed (hash mismatch), resetting stale .jbk knowledge\n", mapname);
        fclose(f);
        return false;
    }

    if (hdr.num_nodes < 0 || hdr.num_nodes > JB_NODE_HARD_CAP ||
        hdr.num_items < 0 || hdr.num_items > JB_MAX_ITEMS_KNOWN)
    {
        fclose(f);
        return false;
    }

    if (hdr.num_nodes > 0 && !jb_nav_ensure_cap(hdr.num_nodes))
    {
        fclose(f);
        return false;
    }

    jb_nav.num_nodes = hdr.num_nodes;
    for (i = 0; i < hdr.num_nodes; i++)
    {
        jbk_node_hdr_v2_t nh;
        int ne, kept = 0;
        if (fread(&nh, sizeof(nh), 1, f) != 1)
        {
            jb_nav.num_nodes = i;
            break;
        }
        memset(&jb_nav.nodes[i], 0, sizeof(jb_nav.nodes[i]));
        VectorCopy(nh.origin, jb_nav.nodes[i].origin);
        jb_nav.nodes[i].type = nh.type;
        jb_nav.nodes[i].flags = nh.flags;
        jb_nav.nodes[i].visits = nh.visits;

        ne = (int)nh.num_edges;
        for (j = 0; j < ne; j++)
        {
            jbk_edge_v7_t de;
            if (fread(&de, sizeof(de), 1, f) != 1)
                break;
            if (kept < JB_MAX_EDGES && de.to >= 0 && de.to < hdr.num_nodes && de.to != i)
            {
                jb_edge_t *dst = &jb_nav.nodes[i].edges[kept++];
                dst->to = de.to;
                dst->move_type = de.move_type;
                dst->is_hint = de.is_hint;
                dst->flags = de.flags;
                dst->pad = 0;
                dst->trick_idx = de.trick_idx;
                dst->successes = de.successes;
                dst->failures = de.failures;
                dst->dist = de.dist;
                dst->launch_yaw = de.launch_yaw;
                dst->launch_speed = de.launch_speed;
                if (dst->is_hint)
                    jb_nav.loaded_nod = true;
            }
        }
        jb_nav.nodes[i].num_edges = kept;
    }

    jb_nav.num_items = hdr.num_items;
    for (i = 0; i < hdr.num_items; i++)
    {
        jbk_item_v2_t di;
        if (fread(&di, sizeof(di), 1, f) != 1)
        {
            jb_nav.num_items = i;
            break;
        }
        memset(&jb_nav.items[i], 0, sizeof(jb_nav.items[i]));
        VectorCopy(di.origin, jb_nav.items[i].origin);
        jb_nav.items[i].kind = di.kind;
        jb_nav.items[i].team = di.team;
        jb_nav.items[i].weapon_slot = di.weapon_slot;
        jb_nav.items[i].armor_slot = di.armor_slot;
        jb_nav.items[i].discovered = di.discovered;
        jb_nav.items[i].available = 1;
        jb_nav.items[i].nearest_node = -1;
        if (di.nearest_node >= 0 && di.nearest_node < jb_nav.num_nodes &&
            fabsf(jb_nav.nodes[di.nearest_node].origin[2] - di.origin[2]) <= 64.0f)
        {
            vec3_t a, b;
            trace_t ltr;
            VectorCopy(di.origin, a); a[2] += 16.0f;
            VectorCopy(jb_nav.nodes[di.nearest_node].origin, b); b[2] += 16.0f;
            ltr = gi.trace(a, vec3_origin, vec3_origin, b, NULL, MASK_SOLID);
            if (ltr.fraction == 1.0f)
                jb_nav.items[i].nearest_node = di.nearest_node;
        }
        jb_nav.items[i].respawn_interval = di.respawn_interval;
        strncpy(jb_nav.items[i].classname, di.classname, sizeof(jb_nav.items[i].classname) - 1);
    }

    jb_nav.num_tricks = 0;
    {
        int nt = 0;
        if (fread(&nt, sizeof(nt), 1, f) == 1 && nt > 0 && nt <= JB_MAX_TRICKS)
        {
            if (fread(jb_nav.tricks, sizeof(jb_trick_meta_t), (size_t)nt, f) == (size_t)nt)
                jb_nav.num_tricks = nt;
        }
    }
    /* Sanitize any out-of-range trick_idx loaded from disk */
    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        for (j = 0; j < jb_nav.nodes[i].num_edges; j++)
        {
            if (jb_nav.nodes[i].edges[j].trick_idx >= jb_nav.num_tricks ||
                jb_nav.nodes[i].edges[j].trick_idx < -1)
                jb_nav.nodes[i].edges[j].trick_idx = -1;
        }
    }

    fclose(f);
    if (jb_nav.node_in_water)
    {
        for (i = 0; i < jb_nav.num_nodes; i++)
        {
            qboolean in_w = (jb_nav.nodes[i].type == JB_NODE_WATER) ? true : false;
            if (!in_w && gi.pointcontents)
            {
                vec3_t p_low;
                VectorCopy(jb_nav.nodes[i].origin, p_low);
                p_low[2] -= 16.0f;
                if ((gi.pointcontents(jb_nav.nodes[i].origin) & MASK_WATER) ||
                    (gi.pointcontents(p_low) & MASK_WATER))
                    in_w = true;
            }
            jb_nav.node_in_water[i] = in_w ? 1 : 0;
        }
    }
    jb_grid_rebuild();
    gi.dprintf("Joybots: loaded persistent knowledge v%d %s (%d nodes, cap=%d, %d fixtures, %d tricks)\n",
               JB_JBK_VERSION, path, jb_nav.num_nodes, jb_nav.cap_nodes, jb_nav.num_items, jb_nav.num_tricks);
    return true;
}

/* =========================================================================
 * Optional Soft .nod Hint Loader (ACEBot v4 read-only guideline)
 * ========================================================================= */
typedef struct {
    vec3_t  origin;
    short   type;
} jb_ace_node_t;

/* =========================================================================
 * Opaque Water Surface Detection & Bidirectional Vision LOS
 *   - Kingpin opaque water (e.g. team_combat common/water3, flags=0x9) has
 *     NEITHER SURF_TRANS33 (0x10) NOR SURF_TRANS66 (0x20).
 *   - Translucent water (e.g. team_green_river common/water, flags=0x80029)
 *     sets SURF_TRANS33 or SURF_TRANS66 and remains see-through.
 *   - Q2/Kingpin CM_ClipBoxToBrush returns startsolid + nullsurface when a
 *     trace starts inside a brush, so submerged->dry checks reverse-trace
 *     from outside->inside to inspect the exact water surface flags!
 * ========================================================================= */
static qboolean jb_water_find_surface_z(const vec3_t pos, float *water_z_out)
{
    vec3_t p;
    float wz, step_z;

    if (!gi.pointcontents)
        return false;

    VectorCopy(pos, p);
    if (!(gi.pointcontents(p) & MASK_WATER))
    {
        /* Probe -2u (handles downward trace endpos resting +0.03u above thin <=22u shallow water!),
         * -8u, and -22u (handles standing player origin +24u above floor in ankle-deep water). */
        static const float z_offs[3] = { -2.0f, -8.0f, -22.0f };
        int zi;
        qboolean found_w = false;
        for (zi = 0; zi < 3; zi++)
        {
            p[2] = pos[2] + z_offs[zi];
            if (gi.pointcontents(p) & MASK_WATER)
            {
                found_w = true;
                break;
            }
        }
        if (!found_w)
            return false;
    }

    wz = p[2];
    for (step_z = p[2]; step_z <= p[2] + 440.0f; step_z += 8.0f)
    {
        vec3_t probe;
        VectorSet(probe, pos[0], pos[1], step_z + 8.0f);
        if (gi.pointcontents(probe) & MASK_WATER)
            wz = step_z + 8.0f;
        else
            break;
    }
    for (step_z = wz; step_z <= wz + 8.0f; step_z += 2.0f)
    {
        vec3_t probe;
        VectorSet(probe, pos[0], pos[1], step_z + 2.0f);
        if (gi.pointcontents(probe) & MASK_WATER)
            wz = step_z + 2.0f;
        else
            break;
    }
    if (gi.trace)
    {
        vec3_t s_top, s_bot;
        trace_t wtr;
        VectorSet(s_top, pos[0], pos[1], wz + 8.0f);
        VectorSet(s_bot, pos[0], pos[1], wz - 8.0f);
        wtr = gi.trace(s_top, vec3_origin, vec3_origin, s_bot, NULL, MASK_WATER);
        if (!wtr.startsolid && wtr.fraction < 1.0f && (wtr.contents & MASK_WATER))
            wz = wtr.endpos[2];
    }
    if (water_z_out)
        *water_z_out = wz;
    return true;
}

/* True iff pos sits in shallow ankle-deep walkable/shootable water (waterlevel == 1, depth <= 22u
 * above a solid walkable floor, e.g. flooded courtyards or shallow overhead aqueducts) rather than
 * deep swimming water (waterlevel >= 2 where players swim and cannot fire weapons). */
qboolean JB_NavPointWaterIsShallow(const vec3_t pos, float *water_z_out, float *floor_z_out)
{
    float wz = 0.0f, depth;
    vec3_t s, e;
    trace_t tr;

    if (!pos || !gi.trace || !gi.pointcontents)
        return false;
    if (!jb_water_find_surface_z(pos, &wz))
        return false;

    VectorSet(s, pos[0], pos[1], wz - 1.0f);
    VectorSet(e, pos[0], pos[1], wz - 32.0f);
    tr = gi.trace(s, vec3_origin, vec3_origin, e, NULL, MASK_SOLID);
    if (tr.startsolid || tr.fraction >= 1.0f || tr.plane.normal[2] < 0.70f)
        return false;

    depth = wz - tr.endpos[2];
    if (depth < 0.0f || depth > 22.0f)
        return false;
    if (gi.pointcontents(tv(pos[0], pos[1], tr.endpos[2] + 4.0f)) & (CONTENTS_LAVA | CONTENTS_SLIME))
        return false;

    if (water_z_out) *water_z_out = wz;
    if (floor_z_out) *floor_z_out = tr.endpos[2];
    return true;
}

/* True iff ent is genuinely swimming/wading in deep water (waterlevel >= 2, or waterlevel == 1
 * over deep water rather than walking in <=22u ankle-deep shootable water!). */
qboolean JB_NavEntInDeepWater(const edict_t *ent)
{
    if (!ent || ent->waterlevel <= 0)
        return false;
    if (ent->waterlevel >= 2)
        return true;
    return !JB_NavPointWaterIsShallow(ent->s.origin, NULL, NULL);
}

qboolean JB_NavPointWaterOpaque(const vec3_t pos, float *water_z_out)
{
    float wz = 0.0f;
    vec3_t s_top, s_bot, p_in;
    trace_t tr;

    if (!gi.trace || !gi.pointcontents)
        return false;
    if (!jb_water_find_surface_z(pos, &wz))
        return false;
    if (water_z_out)
        *water_z_out = wz;

    VectorSet(s_top, pos[0], pos[1], wz + 12.0f);
    VectorSet(s_bot, pos[0], pos[1], wz - 16.0f);
    tr = gi.trace(s_top, vec3_origin, vec3_origin, s_bot, NULL, CONTENTS_WATER);
    if (!tr.startsolid && tr.fraction < 1.0f && (tr.contents & CONTENTS_WATER))
    {
        if (tr.surface && tr.surface->name[0] &&
            !(tr.surface->flags & (SURF_TRANS33 | SURF_TRANS66 | SURF_NODRAW)))
            return true;
        return false;
    }

    /* Fallback ONLY when s_top was inside solid ceiling hiding a real top surface (not mid-column water!) */
    if (!(gi.pointcontents(s_top) & CONTENTS_WATER) && (gi.pointcontents(s_top) & CONTENTS_SOLID))
    {
        int cont;
        VectorSet(p_in, pos[0], pos[1], wz - 4.0f);
        cont = gi.pointcontents(p_in);
        if ((cont & CONTENTS_WATER) && !(cont & CONTENTS_TRANSLUCENT))
            return true;
    }
    return false;
}

qboolean JB_NavLineBlockedByOpaqueWater(const vec3_t start, const vec3_t end, edict_t *passent)
{
    int c_start, c_end;
    vec3_t cur_s, dir;
    float total_len;
    int step;

    if (!gi.trace || !gi.pointcontents)
        return false;

    c_start = gi.pointcontents((vec_t *)start);
    c_end = gi.pointcontents((vec_t *)end);

    /* Case 1: Viewer submerged inside water looking out into air -> reverse trace to hit surface face! */
    if ((c_start & CONTENTS_WATER) && !(c_end & CONTENTS_WATER))
    {
        return JB_NavLineBlockedByOpaqueWater(end, start, passent);
    }

    /* Case 2: Both endpoints submerged inside water.
     * Same body (allsolid == true) crosses NO water surface; crossing out into air and back
     * into another water volume inspects both entry faces! */
    if ((c_start & CONTENTS_WATER) && (c_end & CONTENTS_WATER))
    {
        trace_t tr = gi.trace((vec_t *)start, vec3_origin, vec3_origin, (vec_t *)end, passent, CONTENTS_WATER);
        if (tr.allsolid)
            return false;
        if (!tr.startsolid && tr.fraction < 1.0f && (tr.contents & CONTENTS_WATER))
        {
            if (tr.surface && tr.surface->name[0] &&
                !(tr.surface->flags & (SURF_TRANS33 | SURF_TRANS66 | SURF_NODRAW)))
                return true;
        }
        tr = gi.trace((vec_t *)end, vec3_origin, vec3_origin, (vec_t *)start, passent, CONTENTS_WATER);
        if (!tr.allsolid && !tr.startsolid && tr.fraction < 1.0f && (tr.contents & CONTENTS_WATER))
        {
            if (tr.surface && tr.surface->name[0] &&
                !(tr.surface->flags & (SURF_TRANS33 | SURF_TRANS66 | SURF_NODRAW)))
                return true;
        }
        return false;
    }

    /* Case 3: start outside water -> end inside water OR diagonal crossing a water volume. */
    VectorCopy(start, cur_s);
    VectorSubtract(end, start, dir);
    total_len = VectorLength(dir);
    if (total_len < 1.0f)
        return false;
    VectorScale(dir, 1.0f / total_len, dir);

    for (step = 0; step < 4; step++)
    {
        trace_t tr = gi.trace(cur_s, vec3_origin, vec3_origin, (vec_t *)end, passent, CONTENTS_WATER);
        if (tr.fraction >= 1.0f)
        {
            if (step == 0 && (c_end & CONTENTS_WATER) && !(c_end & CONTENTS_TRANSLUCENT))
                return true;
            return false;
        }
        if (!tr.startsolid && (tr.contents & CONTENTS_WATER))
        {
            if (tr.surface && tr.surface->name[0] &&
                !(tr.surface->flags & (SURF_TRANS33 | SURF_TRANS66 | SURF_NODRAW)))
                return true;
        }
        if (jb_dist3d(tr.endpos, end) <= 6.0f)
            return false;
        VectorMA(tr.endpos, 4.0f, dir, cur_s);
        if ((gi.pointcontents(cur_s) & CONTENTS_WATER) && (c_end & CONTENTS_WATER))
        {
            trace_t tr2 = gi.trace(cur_s, vec3_origin, vec3_origin, (vec_t *)end, passent, CONTENTS_WATER);
            if (tr2.allsolid)
                return false;
        }
    }
    return false;
}

qboolean JB_NavHasVisionLOS(const vec3_t start, const vec3_t end, edict_t *passent, const edict_t *target_ent)
{
    vec3_t cur_s, dir;
    float rem_len;
    int step;

    if (!gi.trace)
        return true;

    VectorCopy(start, cur_s);
    VectorSubtract(end, start, dir);
    rem_len = VectorNormalize(dir);
    if (rem_len <= 1.0f)
        return true;

    /* Trace MASK_OPAQUE | CONTENTS_WINDOW so solid geometry, func_wall/func_door/func_explosive/func_plat,
     * AND opaque CONTENTS_WINDOW shutters all occlude vision honestly. Only step through genuinely translucent
     * glass/grate windows (SURF_TRANS33 | SURF_TRANS66 | SURF_ALPHA) — marching cleanly past 4..24u-thick panes —
     * while strictly stopping if any solid/opaque brush sits inside or behind the glass! */
    for (step = 0; step < 8; step++)
    {
        trace_t tr = gi.trace(cur_s, vec3_origin, vec3_origin, (vec_t *)end, passent, MASK_OPAQUE | CONTENTS_WINDOW);
        if (tr.fraction >= 1.0f || (target_ent && tr.ent == target_ent))
            break;
        if ((tr.contents & CONTENTS_WINDOW) && !(tr.contents & MASK_OPAQUE) &&
            tr.surface && (tr.surface->flags & (SURF_TRANS33 | SURF_TRANS66 | SURF_ALPHA)))
        {
            float hop = tr.startsolid ? 8.0f : 4.0f;
            float adv = jb_dist3d(cur_s, tr.endpos) + hop;
            if (adv >= rem_len - 1.0f)
                break;
            VectorMA(tr.endpos, hop, dir, cur_s);
            rem_len -= adv;
            continue;
        }
        return false;
    }

    if (JB_NavLineBlockedByOpaqueWater(start, end, passent))
        return false;

    return true;
}

/* Exact Kingpin PM_CheckSpecialMovement water-jump validator:
 * Allows swimming out onto genuinely water-jumpable low banks/crates (floor_z <= water_z + 18u,
 * e.g. team_combat z=-40 water -> z=-32 bank/crates) while strictly rejecting sheer canal seawalls
 * (e.g. team_green_river z=-64 water -> z=0 seawall) and parapet/curb obstructions! */
qboolean JB_NavCanWaterJumpBetween(const vec3_t a, const vec3_t b, float max_d2d)
{
    vec3_t a_low, p, fl_s, fl_e, surf_a, surf_b, head_a, head_b, lip_p, bank_a, bank_b, dir2d;
    float d2d, water_z, floor_z, step_z;
    trace_t tr;

    d2d = jb_dist2d(a, b);
    if (d2d < 8.0f || d2d > max_d2d)
        return false;

    VectorCopy(a, a_low);
    a_low[2] -= 22.0f;
    if (!(gi.pointcontents((vec_t *)a) & MASK_WATER) && !(gi.pointcontents(a_low) & MASK_WATER))
        return false;
    if (gi.pointcontents((vec_t *)b) & (CONTENTS_LAVA | CONTENTS_SLIME))
        return false;
    if ((gi.pointcontents((vec_t *)b) & MASK_WATER) &&
        !JB_NavPointWaterIsShallow(b, NULL, NULL))
        return false;

    /* Find exact water surface Z directly above a (handles both surface and river-bottom nodes) */
    VectorCopy(a, p);
    if (!(gi.pointcontents(p) & MASK_WATER))
        p[2] = a_low[2];
    water_z = p[2];
    for (step_z = p[2]; step_z <= p[2] + 240.0f; step_z += 8.0f)
    {
        vec3_t probe;
        VectorSet(probe, a[0], a[1], step_z + 8.0f);
        if (gi.pointcontents(probe) & MASK_WATER)
            water_z = step_z + 8.0f;
        else
            break;
    }
    for (step_z = water_z; step_z <= water_z + 8.0f; step_z += 2.0f)
    {
        vec3_t probe;
        VectorSet(probe, a[0], a[1], step_z + 2.0f);
        if (gi.pointcontents(probe) & MASK_WATER)
            water_z = step_z + 2.0f;
        else
            break;
    }

    /* Find b's actual dry or shallow ankle-deep walkable floor Z */
    VectorSet(fl_s, b[0], b[1], b[2] + 12.0f);
    VectorSet(fl_e, b[0], b[1], b[2] - 64.0f);
    tr = gi.trace(fl_s, vec3_origin, vec3_origin, fl_e, NULL, MASK_SOLID | MASK_WATER);
    if (tr.startsolid || tr.fraction >= 1.0f ||
        (tr.contents & (CONTENTS_LAVA | CONTENTS_SLIME)) ||
        (gi.pointcontents(tr.endpos) & (CONTENTS_LAVA | CONTENTS_SLIME)))
        return false;
    if ((tr.contents & MASK_WATER) || (gi.pointcontents(tr.endpos) & MASK_WATER))
    {
        if (!JB_NavPointWaterIsShallow(tr.endpos, NULL, &floor_z))
            return false;
    }
    else
    {
        floor_z = tr.endpos[2];
    }

    /* Kingpin PM_CheckSpecialMovement triggers at waterlevel==2 (origin.z <= water_z - 8) with
     * spot.z + 20 empty => physical water-jumpable ledge ceiling is water_z + ~18u! */
    if (floor_z - water_z > 18.0f || floor_z - water_z < -24.0f)
        return false;

    /* Verify clear upward swim from a to the water surface (rejects overhanging bridges/ceilings) */
    VectorSet(surf_a, a[0], a[1], a[2] + 12.0f);
    VectorSet(head_a, a[0], a[1], water_z + 24.0f);
    if (head_a[2] > surf_a[2])
    {
        tr = gi.trace(surf_a, tv(-8.0f, -8.0f, -6.0f), tv(8.0f, 8.0f, 12.0f), head_a, NULL, MASK_SOLID);
        if (tr.startsolid || tr.fraction < 0.96f)
            return false;
    }

    /* Verify clear vault headroom from surface over a to dry landing b */
    VectorSet(head_b, b[0], b[1], floor_z + 32.0f);
    tr = gi.trace(head_a, tv(-10.0f, -10.0f, -6.0f), tv(10.0f, 10.0f, 12.0f), head_b, NULL, MASK_SOLID);
    if (tr.startsolid || tr.fraction < 0.96f)
        return false;

    /* Trace horizontally just below the water surface to find the bank lip, verify the lip itself
     * has open air above water_z + 18u, and verify ankle-level clearance across the bank to b
     * (rejects solid parapets/curbs sitting between the water bank and b!). */
    VectorSubtract(b, a, dir2d);
    dir2d[2] = 0.0f;
    VectorNormalize(dir2d);
    VectorSet(surf_a, a[0], a[1], water_z - 10.0f);
    VectorSet(surf_b, b[0], b[1], water_z - 10.0f);
    tr = gi.trace(surf_a, vec3_origin, vec3_origin, surf_b, NULL, MASK_SOLID);
    if (tr.fraction < 1.0f)
    {
        VectorMA(tr.endpos, 12.0f, dir2d, lip_p);
        lip_p[2] = water_z + 18.0f;
        if (gi.pointcontents(lip_p) & CONTENTS_SOLID)
            return false;
        VectorSet(bank_a, lip_p[0], lip_p[1], floor_z + 14.0f);
        VectorSet(bank_b, b[0], b[1], floor_z + 14.0f);
        if (jb_dist2d(bank_a, bank_b) > 8.0f)
        {
            trace_t tr_b = gi.trace(bank_a, tv(-8.0f, -8.0f, -4.0f), tv(8.0f, 8.0f, 14.0f), bank_b, NULL, MASK_SOLID);
            if (tr_b.startsolid || tr_b.fraction < 0.95f)
                return false;
        }
    }

    return true;
}

static qboolean jb_nod_edge_clear(const vec3_t a, const vec3_t b)
{
    vec3_t sa, sb;
    float d2d, dz;
    trace_t tr;

    dz = b[2] - a[2];
    d2d = jb_dist2d(a, b);
    /* Reject impossible vertical cliffs (>54u sheer rise) while allowing genuine Kingpin staircases/ramps
     * (e.g. team_jf Dragons/Nikki HMG staircases: dz=64u across d2d=112..141u)! */
    if (dz > 116.0f || (dz > 54.0f && d2d < dz * 1.10f))
        return false;

    /* Allow verified Kingpin water-jumps out onto low dry banks/crates (e.g. team_combat),
     * while rejecting sheer water-to-seawall climbs and cross-canal air links (team_green_river)! */
    if (dz > 20.0f)
    {
        vec3_t a_low;
        static const float fracs[2] = { 0.35f, 0.65f };
        int fi;

        VectorCopy(a, a_low);
        a_low[2] -= 22.0f;
        if ((gi.pointcontents((vec_t *)a) & MASK_WATER) || (gi.pointcontents(a_low) & MASK_WATER))
            return JB_NavCanWaterJumpBetween(a, b, 260.0f);

        for (fi = 0; fi < 2; fi++)
        {
            vec3_t ms, me;
            trace_t wtr;
            ms[0] = a[0] + (b[0] - a[0]) * fracs[fi];
            ms[1] = a[1] + (b[1] - a[1]) * fracs[fi];
            ms[2] = a[2] + (b[2] - a[2]) * fracs[fi] + 8.0f;
            VectorCopy(ms, me);
            me[2] -= 120.0f;
            wtr = gi.trace(ms, vec3_origin, vec3_origin, me, NULL, MASK_SOLID | MASK_WATER);
            if ((wtr.fraction < 1.0f && (wtr.contents & MASK_WATER)) ||
                (gi.pointcontents(wtr.endpos) & MASK_WATER))
                return false;
        }
    }

    /* Slope-following diagonal body-core sweep: rejects walls, railings & grates while cleanly
     * following rising staircases, ramps & 48u crouch-duct passages under low ceilings */
    VectorCopy(a, sa); sa[2] += 22.0f;
    VectorCopy(b, sb); sb[2] += 22.0f;
    tr = gi.trace(sa, tv(-8.0f, -8.0f, -6.0f), tv(8.0f, 8.0f, 12.0f), sb, NULL, MASK_SOLID);
    if (tr.fraction == 1.0f && !tr.startsolid)
        return true;

    /* Crouched crawl-duct clearance retry (48u Kingpin crouch passages like team_rival Dragons safe vent!) */
    if (fabsf(dz) <= 18.0f)
    {
        VectorCopy(a, sa); sa[2] += 10.0f;
        VectorCopy(b, sb); sb[2] += 10.0f;
        tr = gi.trace(sa, tv(-10.0f, -10.0f, -6.0f), tv(10.0f, 10.0f, 10.0f), sb, NULL, MASK_SOLID);
        if (tr.fraction == 1.0f && !tr.startsolid)
            return true;
    }

    /* Slight step-clearance retry for steep stair edges where lower hull grazed a step nosing */
    if (fabsf(dz) > 10.0f)
    {
        VectorCopy(a, sa); sa[2] += 30.0f;
        VectorCopy(b, sb); sb[2] += 30.0f;
        tr = gi.trace(sa, tv(-6.0f, -6.0f, -4.0f), tv(6.0f, 6.0f, 8.0f), sb, NULL, MASK_SOLID);
        if (tr.fraction == 1.0f && !tr.startsolid)
            return true;
    }
    return false;
}

static void jb_nav_load_nod_hints(const char *mapname)
{
    char gamedir[64], path[MAX_QPATH];
    FILE *f = NULL;
    int version = 0, nodefinal = 0, num_items_ace = 0;
    short num_ace = 0;
    jb_ace_node_t *ace_nodes = NULL;
    int *remap = NULL;
    short *row = NULL;
    int i, j, imported_nodes = 0, imported_edges = 0;

    if (!jb_use_nod_hints || jb_use_nod_hints->value <= 0)
        return;

    jb_get_gamedir(gamedir, sizeof(gamedir));
    Com_sprintf(path, sizeof(path), "%s/nav/%s.nod", gamedir, mapname);
    f = fopen(path, "rb");
    if (!f)
    {
        Com_sprintf(path, sizeof(path), "main/nav/%s.nod", mapname);
        f = fopen(path, "rb");
    }
    if (!f)
    {
        gi.dprintf("Joybots: no .nod hint for %s — running pure ReaperBot exploration\n", mapname);
        return;
    }

    if (fread(&version, sizeof(int), 1, f) != 1 || version != 4 ||
        fread(&nodefinal, sizeof(int), 1, f) != 1 ||
        fread(&num_ace, sizeof(short), 1, f) != 1 ||
        fread(&num_items_ace, sizeof(int), 1, f) != 1 ||
        num_ace <= 0 || num_ace > 16384)
    {
        fclose(f);
        return;
    }

    ace_nodes = (jb_ace_node_t *)malloc((size_t)num_ace * sizeof(jb_ace_node_t));
    remap = (int *)malloc((size_t)num_ace * sizeof(int));
    row = (short *)malloc((size_t)num_ace * sizeof(short));
    if (!ace_nodes || !remap || !row)
    {
        free(ace_nodes); free(remap); free(row); fclose(f);
        return;
    }

    if ((int)fread(ace_nodes, sizeof(jb_ace_node_t), (size_t)num_ace, f) != num_ace)
    {
        free(ace_nodes); free(remap); free(row); fclose(f);
        return;
    }

    for (i = 0; i < num_ace; i++)
    {
        vec3_t pos;
        byte ntype = JB_NODE_WALK;
        int existing;

        /* Skip Hitmen grapple nodes */
        if (ace_nodes[i].type == 6)
        {
            remap[i] = -1;
            continue;
        }

        VectorCopy(ace_nodes[i].origin, pos);
        pos[2] -= 8.0f; /* ACEBot BOTNODE_SHIFT */
        if (ace_nodes[i].type == 1) ntype = JB_NODE_LADDER;
        else if (ace_nodes[i].type == 7) ntype = JB_NODE_JUMP;
        else if (ace_nodes[i].type == 5) ntype = JB_NODE_WATER;
        else if (ace_nodes[i].type == 4) ntype = JB_NODE_ITEM;

        /* Reuse nearby existing node ONLY if it has clear LOS (never merge across walls/floors!) */
        existing = JB_NavFindNearestNode(pos, 48.0f, true, NULL);
        if (existing >= 0)
        {
            remap[i] = existing;
        }
        else
        {
            int nid = jb_nav_add_node(pos, ntype, JB_NF_NOD_HINT);
            remap[i] = nid;
            if (nid >= 0) imported_nodes++;
        }
    }

    /* Import direct 1-hop links from ACEBot path_table[i][j] == j as validated soft hints */
    for (i = 0; i < num_ace; i++)
    {
        if ((int)fread(row, sizeof(short), (size_t)num_ace, f) != num_ace)
            break;
        if (remap[i] < 0)
            continue;
        for (j = 0; j < num_ace; j++)
        {
            if (i != j && row[j] == j && remap[j] >= 0 && remap[i] != remap[j])
            {
                vec3_t a, b;
                float dz;
                trace_t tr;
                byte etype = JB_EDGE_WALK;
                VectorCopy(jb_nav.nodes[remap[i]].origin, a);
                VectorCopy(jb_nav.nodes[remap[j]].origin, b);
                dz = b[2] - a[2];
                if (ace_nodes[j].type == 1 || ace_nodes[i].type == 1) etype = JB_EDGE_LADDER;
                else if (ace_nodes[j].type == 7) etype = JB_EDGE_JUMP;
                else if (-dz > 52.0f) etype = JB_EDGE_DROP;

                /* Slope-aware staircase/ramp filter & wall-clipping check (allows dz=64u staircases
                 * like team_jf Dragons/Nikki HMG balconies & verified water-jumps like team_combat
                 * while rejecting sheer cliffs, canal seawalls & walls!) */
                if (etype != JB_EDGE_LADDER)
                {
                    if (dz > 20.0f && jb_nav.nodes[remap[i]].type == JB_NODE_WATER)
                    {
                        if (!JB_NavCanWaterJumpBetween(a, b, 260.0f))
                            continue;
                        etype = JB_EDGE_JUMP;
                    }
                    else
                    {
                        if (!jb_nod_edge_clear(a, b))
                            continue;
                        if (dz > 18.0f && etype == JB_EDGE_WALK)
                        {
                            float d2d_e = jb_dist2d(a, b);
                            /* Convert ONLY steep sheer 19..54u crate/ledge climbs to JB_EDGE_JUMP;
                             * NEVER drop real dz>54u staircases/ramps (team_jf HMG stairs, embm_b10 ramps)
                             * that already passed jb_nod_edge_clear! */
                            if (dz <= 54.0f && d2d_e < dz * 1.50f && !jb_can_walk_stairs_between(a, b, NULL))
                                etype = JB_EDGE_JUMP;
                            else
                                etype = JB_EDGE_STEP;
                        }
                    }
                }

                jb_nav_add_edge(remap[i], remap[j], etype, true);
                imported_edges++;
            }
        }
    }

    /* Repair truly broken 0-out-degree dead-end .nod sinks (e.g. team_stack North cash chute N86)
     * AND trapped small strongly-disconnected sink islands (e.g. team_jf Dragons base {N385,N381,N303,N411}
     * after wall-clipping links like N84->N83 are pruned), while preserving ALL intentional 1-way
     * traffic lanes in the main connected graph! */
    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        if (jb_nav.nodes[i].num_edges > 0 || jb_nav.nodes[i].type == JB_NODE_AIR ||
            jb_nav.nodes[i].type == JB_NODE_LADDER)
            continue;
        for (j = 0; j < jb_nav.num_nodes && jb_nav.nodes[i].num_edges < 4; j++)
        {
            float d2d_s, dz_s;
            if (i == j || jb_nav.nodes[j].type == JB_NODE_AIR || jb_nav.nodes[j].type == JB_NODE_LADDER)
                continue;
            d2d_s = jb_dist2d(jb_nav.nodes[i].origin, jb_nav.nodes[j].origin);
            dz_s = fabsf(jb_nav.nodes[j].origin[2] - jb_nav.nodes[i].origin[2]);
            if (d2d_s < 24.0f || d2d_s > 260.0f || dz_s > 18.0f)
                continue;
            if (JB_NavCanWalkDirect(NULL, jb_nav.nodes[i].origin, jb_nav.nodes[j].origin))
            {
                jb_nav_add_edge(i, j, JB_EDGE_WALK, true);
                jb_nav_add_edge(j, i, JB_EDGE_WALK, true);
                imported_edges += 2;
            }
        }
    }

    /* Pass 2: detect trapped sink islands (nodes whose directed outgoing BFS reaches < 25% of map)
     * and stitch hull-verified flat exits directly to reachable main-graph neighbors! */
    if (jb_nav.num_nodes >= 40)
    {
        int n = jb_nav.num_nodes;
        int min_reach = n / 4;
        byte *vis = (byte *)malloc((size_t)n);
        byte *trapped = (byte *)malloc((size_t)n);
        int *bfs_q = (int *)malloc((size_t)n * sizeof(int));
        if (vis && trapped && bfs_q)
        {
            if (min_reach < 20) min_reach = 20;
            memset(trapped, 0, (size_t)n);
            for (i = 0; i < n; i++)
            {
                int qh = 0, qt = 0, reached = 0;
                if (jb_nav.nodes[i].type == JB_NODE_AIR || jb_nav.nodes[i].type == JB_NODE_LADDER)
                    continue;
                memset(vis, 0, (size_t)n);
                vis[i] = 1;
                bfs_q[qt++] = i;
                while (qh < qt && reached < min_reach)
                {
                    int u = bfs_q[qh++];
                    int ei;
                    reached++;
                    for (ei = 0; ei < jb_nav.nodes[u].num_edges; ei++)
                    {
                        int v = jb_nav.nodes[u].edges[ei].to;
                        if (v >= 0 && v < n && !vis[v])
                        {
                            vis[v] = 1;
                            bfs_q[qt++] = v;
                        }
                    }
                }
                if (reached < min_reach)
                    trapped[i] = 1;
            }
            for (i = 0; i < n; i++)
            {
                int added_out = 0;
                if (!trapped[i])
                    continue;
                for (j = 0; j < n && added_out < 3; j++)
                {
                    float d2d_s, dz_s;
                    if (i == j || trapped[j] || jb_nav.nodes[j].type == JB_NODE_AIR ||
                        jb_nav.nodes[j].type == JB_NODE_LADDER)
                        continue;
                    d2d_s = jb_dist2d(jb_nav.nodes[i].origin, jb_nav.nodes[j].origin);
                    dz_s = fabsf(jb_nav.nodes[j].origin[2] - jb_nav.nodes[i].origin[2]);
                    if (d2d_s < 24.0f || d2d_s > 300.0f || dz_s > 20.0f)
                        continue;
                    if (JB_NavCanWalkDirect(NULL, jb_nav.nodes[i].origin, jb_nav.nodes[j].origin))
                    {
                        jb_nav_add_edge(i, j, JB_EDGE_WALK, true);
                        jb_nav_add_edge(j, i, JB_EDGE_WALK, true);
                        imported_edges += 2;
                        added_out++;
                    }
                }
            }
        }
        free(vis);
        free(trapped);
        free(bfs_q);
    }

    free(ace_nodes);
    free(remap);
    free(row);
    fclose(f);

    if (imported_nodes > 0)
        jb_nav.loaded_nod = true;

    gi.dprintf("Joybots: imported %s as soft guideline (+%d hint nodes, %d hint links)\n",
               path, imported_nodes, imported_edges);
}

static qboolean jb_is_untargeted_door(const edict_t *e)
{
    if (!e || !e->inuse || !e->classname)
        return false;
    if (strcmp(e->classname, "func_door") != 0 && strcmp(e->classname, "func_door_rotating") != 0)
        return false;
    if (!e->targetname || e->key == -1)
        return true;
#ifdef JB_MOD_CRASH
    /* Automatic proximity-triggered doors (e.g. vip_office_cz_b14 garagedoor opened by adjacent trigger_multiple) */
    {
        int i;
        vec3_t dc, tc;
        VectorAdd(e->absmin, e->absmax, dc);
        VectorScale(dc, 0.5f, dc);
        for (i = 1; i < globals.num_edicts; i++)
        {
            edict_t *tm = &g_edicts[i];
            if (!tm->inuse || !tm->classname || !tm->target)
                continue;
            if (strcmp(tm->classname, "trigger_multiple") != 0)
                continue;
            if (Q_stricmp(tm->target, e->targetname) != 0)
                continue;
            VectorAdd(tm->absmin, tm->absmax, tc);
            VectorScale(tc, 0.5f, tc);
            if (jb_dist3d(dc, tc) <= 180.0f)
                return true;
        }
    }
#endif
    return false;
}

static qboolean jb_skeleton_edge_clear(const vec3_t a, const vec3_t b)
{
    vec3_t cur, eb, dir;
    float d2d, dz, rem;
    int hops;
    static const float fracs[3] = { 0.25f, 0.50f, 0.75f };
    int fi;

    d2d = jb_dist2d(a, b);
    dz = fabsf(b[2] - a[2]);
    if (d2d < 16.0f || dz > 196.0f)
        return false;
    /* Allow standard Kingpin multi-floor staircases/ramps up to ~52 deg while rejecting vertical cliffs! */
    if (dz > 52.0f && d2d < dz * 0.78f)
        return false;

    VectorCopy(a, cur); cur[2] += 24.0f;
    VectorCopy(b, eb);  eb[2]  += 24.0f;
    VectorSubtract(eb, cur, dir);
    rem = VectorLength(dir);
    if (rem < 8.0f)
        return false;
    VectorScale(dir, 1.0f / rem, dir);

    /* Body-core trace allowing pass-through of untargeted openable func_door / func_door_rotating */
    for (hops = 0; hops < 4; hops++)
    {
        trace_t tr = gi.trace(cur, vec3_origin, vec3_origin, eb, NULL, MASK_SOLID);
        if (tr.startsolid)
            return false;
        if (tr.fraction >= 0.96f)
            break;
        if (jb_is_untargeted_door(tr.ent))
        {
            float left = VectorDistance(tr.endpos, eb);
            if (left <= 44.0f)
                break;
            VectorMA(tr.endpos, 44.0f, dir, cur);
            continue;
        }
        return false;
    }

    /* Verify continuous floor/stair support along the slope (rejects pits, balconies & open canal water!) */
    for (fi = 0; fi < 3; fi++)
    {
        vec3_t ms, me;
        trace_t ftr;
        ms[0] = a[0] + (b[0] - a[0]) * fracs[fi];
        ms[1] = a[1] + (b[1] - a[1]) * fracs[fi];
        ms[2] = a[2] + (b[2] - a[2]) * fracs[fi] + 16.0f;
        VectorCopy(ms, me);
        /* Flat edges must have continuous floor (<=32u drop), preventing diagonal chords across stairwell pits! */
        me[2] -= (dz <= 18.0f) ? 48.0f : 104.0f;
        ftr = gi.trace(ms, vec3_origin, vec3_origin, me, NULL, MASK_SOLID | MASK_WATER);
        if (ftr.startsolid || ftr.fraction >= 1.0f)
            return false;
        if ((ftr.contents & MASK_WATER) || (gi.pointcontents(ftr.endpos) & MASK_WATER))
        {
            if (!JB_NavPointWaterIsShallow(ftr.endpos, NULL, NULL))
                return false;
        }
        {
            vec3_t fp;
            VectorCopy(ftr.endpos, fp);
            fp[2] += 24.0f;
            if (JB_NavPointInHazardPush(fp))
                return false;
        }
    }
    return true;
}

/* Safe one-way downward drop check for Day-0 nav-less skeletons (bridges e.g. team_rc N63->N376
 * dz=-144u and team_sr rooftop N56 z=448 -> stairwell/balcony landings z=276..352 without lava/pits!) */
static qboolean jb_skeleton_drop_clear(const vec3_t a, const vec3_t b)
{
    float d2d = jb_dist2d(a, b);
    float dz = b[2] - a[2];
    vec3_t sa, top_b, sb;
    trace_t th, tv, td;

    if (dz > -40.0f || dz < -220.0f || d2d > 340.0f || d2d < 16.0f)
        return false;
    if (gi.pointcontents((vec_t *)b) & (MASK_WATER | CONTENTS_LAVA | CONTENTS_SLIME))
        return false;
    if (JB_NavPointInHazardPush(b))
        return false;

    VectorCopy(a, sa); sa[2] += 22.0f;
    VectorSet(top_b, b[0], b[1], a[2] + 22.0f);
    VectorCopy(b, sb); sb[2] += 22.0f;

    /* Path 1: clean L-drop (step horizontally out over b, then fall cleanly down to b) */
    th = gi.trace(sa, vec3_origin, vec3_origin, top_b, NULL, MASK_SOLID);
    if (!th.startsolid && (th.fraction >= 0.96f || jb_is_untargeted_door(th.ent)))
    {
        tv = gi.trace(top_b, vec3_origin, vec3_origin, sb, NULL, MASK_SOLID | MASK_WATER);
        if (!tv.startsolid && tv.fraction >= 0.96f && !(tv.contents & (MASK_WATER | CONTENTS_LAVA | CONTENTS_SLIME)))
            return true;
    }

    /* Path 2: diagonal stairwell/balcony drop */
    td = gi.trace(sa, vec3_origin, vec3_origin, sb, NULL, MASK_SOLID | MASK_WATER);
    if (!td.startsolid && td.fraction >= 0.96f && !(td.contents & (MASK_WATER | CONTENTS_LAVA | CONTENTS_SLIME)))
    {
        vec3_t mid_top;
        trace_t tm;
        VectorSet(mid_top, 0.5f * (a[0] + b[0]), 0.5f * (a[1] + b[1]), a[2] + 22.0f);
        tm = gi.trace(sa, vec3_origin, vec3_origin, mid_top, NULL, MASK_SOLID);
        if (!tm.startsolid && (tm.fraction >= 0.96f || jb_is_untargeted_door(tm.ent)))
            return true;
    }
    return false;
}

/* Detect vertical CONTENTS_LADDER shafts between stacked Day-0 skeleton nodes (e.g. team_sr!) */
static qboolean jb_skeleton_ladder_clear(const vec3_t low, const vec3_t high)
{
    static const float offs[5][2] = {
        { 0.0f, 0.0f }, { 28.0f, 0.0f }, { -28.0f, 0.0f }, { 0.0f, 28.0f }, { 0.0f, -28.0f }
    };
    float d2d = jb_dist2d(low, high);
    float dz = high[2] - low[2];
    vec3_t s, e;
    trace_t tr;
    qboolean found_lad = false;
    int k;

    if (d2d > 144.0f || dz < 44.0f || dz > 260.0f)
        return false;

    VectorCopy(low, s);  s[2] += 18.0f;
    VectorCopy(high, e); e[2] += 18.0f;

    /* Fat hull sweep along shaft + cardinal midpoint wall probes for CONTENTS_LADDER */
    tr = gi.trace(s, tv(-24.0f, -24.0f, -8.0f), tv(24.0f, 24.0f, 8.0f), e, NULL, CONTENTS_LADDER);
    if (tr.startsolid || tr.fraction < 1.0f || (tr.contents & CONTENTS_LADDER))
        found_lad = true;

    if (!found_lad)
    {
        vec3_t mid;
        VectorSet(mid, 0.5f * (low[0] + high[0]), 0.5f * (low[1] + high[1]), 0.5f * (low[2] + high[2]));
        for (k = 1; k < 5; k++)
        {
            vec3_t pe;
            VectorSet(pe, mid[0] + offs[k][0], mid[1] + offs[k][1], mid[2]);
            tr = gi.trace(mid, vec3_origin, vec3_origin, pe, NULL, CONTENTS_LADDER);
            if (tr.startsolid || tr.fraction < 1.0f || (tr.contents & CONTENTS_LADDER))
            {
                found_lad = true;
                break;
            }
        }
    }
    if (!found_lad)
        return false;

    /* Confirm open vertical hatch/shaft (not separated by a solid concrete ceiling!) */
    for (k = 0; k < 5; k++)
    {
        vec3_t ps, pe;
        VectorSet(ps, low[0] + offs[k][0], low[1] + offs[k][1], low[2] + 18.0f);
        VectorSet(pe, high[0] + offs[k][0], high[1] + offs[k][1], high[2] + 18.0f);
        tr = gi.trace(ps, vec3_origin, vec3_origin, pe, NULL, MASK_SOLID);
        if (!tr.startsolid && tr.fraction >= 0.94f)
            return true;
    }
    return false;
}

static int jb_seed_add_floor_node(const vec3_t raw_pos, byte ntype, float dedupe_xy)
{
    vec3_t s, e, p;
    trace_t tr;
    int i;

    VectorCopy(raw_pos, s); s[2] += 16.0f;
    VectorCopy(raw_pos, e); e[2] -= 160.0f;
    tr = gi.trace(s, vec3_origin, vec3_origin, e, NULL, MASK_SOLID | MASK_WATER);
    if (tr.startsolid || tr.fraction >= 1.0f)
        return -1;
    if ((tr.contents & MASK_WATER) || (gi.pointcontents(tr.endpos) & MASK_WATER))
    {
        float fl_z = 0.0f;
        if (!JB_NavPointWaterIsShallow(tr.endpos, NULL, &fl_z))
            return -1;
        VectorSet(p, tr.endpos[0], tr.endpos[1], fl_z + 24.0f);
    }
    else
    {
        VectorCopy(tr.endpos, p);
        p[2] += 24.0f;
    }
    if (JB_NavPointInHazardPush(p))
        return -1;

    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        if (jb_dist2d(jb_nav.nodes[i].origin, p) < dedupe_xy &&
            fabsf(jb_nav.nodes[i].origin[2] - p[2]) < 36.0f)
            return i;
    }
    if (jb_nav.num_nodes >= 420)
        return -1;
    return jb_nav_add_node(p, ntype, JB_NF_VERIFIED);
}

/* =========================================================================
 * Bounded 3D Walkable Grid BFS/A* Objective Bridger (Day-0 Nav-Less Maps)
 * ========================================================================= */
#define JB_BRIDGE_STEP      48.0f
#define JB_BRIDGE_MAX_CELLS 12288
#define JB_BRIDGE_HT_SIZE   32768

typedef struct {
    int     ix, iy, iz;
    int     parent;
    vec3_t  pos;
    float   g;
    float   f;
    byte    closed;
} jb_bcell_t;

static jb_bcell_t jb_bcells[JB_BRIDGE_MAX_CELLS];
static int        jb_bht[JB_BRIDGE_HT_SIZE];
static int        jb_bheap[JB_BRIDGE_MAX_CELLS + 4];

static int jb_bht_hash(int ix, int iy, int iz)
{
    unsigned int h = ((unsigned int)ix * 73856093u) ^
                     ((unsigned int)iy * 19349663u) ^
                     ((unsigned int)iz * 83492791u);
    return (int)(h & (JB_BRIDGE_HT_SIZE - 1));
}

static int jb_bht_find(int ix, int iy, int iz)
{
    int slot = jb_bht_hash(ix, iy, iz);
    int probe;
    for (probe = 0; probe < 64; probe++)
    {
        int idx = jb_bht[slot];
        if (idx < 0)
            return -1;
        if (jb_bcells[idx].ix == ix && jb_bcells[idx].iy == iy && jb_bcells[idx].iz == iz)
            return idx;
        slot = (slot + 1) & (JB_BRIDGE_HT_SIZE - 1);
    }
    return -1;
}

static void jb_bht_insert(int idx)
{
    int slot = jb_bht_hash(jb_bcells[idx].ix, jb_bcells[idx].iy, jb_bcells[idx].iz);
    int probe;
    for (probe = 0; probe < 64; probe++)
    {
        if (jb_bht[slot] < 0)
        {
            jb_bht[slot] = idx;
            return;
        }
        slot = (slot + 1) & (JB_BRIDGE_HT_SIZE - 1);
    }
}

static void jb_bheap_push(int *hsize, int cid)
{
    int pos = (*hsize)++;
    jb_bheap[pos] = cid;
    while (pos > 0)
    {
        int par = (pos - 1) >> 1;
        if (jb_bcells[jb_bheap[par]].f <= jb_bcells[jb_bheap[pos]].f)
            break;
        {
            int tmp = jb_bheap[par];
            jb_bheap[par] = jb_bheap[pos];
            jb_bheap[pos] = tmp;
        }
        pos = par;
    }
}

static int jb_bheap_pop(int *hsize)
{
    int top = jb_bheap[0];
    int n = --(*hsize);
    int pos = 0;
    if (n <= 0)
        return top;
    jb_bheap[0] = jb_bheap[n];
    for (;;)
    {
        int l = (pos << 1) + 1;
        int r = l + 1;
        int sm = pos;
        if (l < n && jb_bcells[jb_bheap[l]].f < jb_bcells[jb_bheap[sm]].f) sm = l;
        if (r < n && jb_bcells[jb_bheap[r]].f < jb_bcells[jb_bheap[sm]].f) sm = r;
        if (sm == pos)
            break;
        {
            int tmp = jb_bheap[pos];
            jb_bheap[pos] = jb_bheap[sm];
            jb_bheap[sm] = tmp;
        }
        pos = sm;
    }
    return top;
}

/* Single 48u walkable grid step: clears 48 deg stair risers (+54u), drops (-68u), low lintels & untargeted doors! */
static qboolean jb_grid_step_ok(const vec3_t cur, float nx, float ny, float *out_z)
{
    vec3_t mins = { -10.0f, -10.0f, -6.0f };
    vec3_t maxs = {  10.0f,  10.0f, 14.0f };
    vec3_t up_s, up_e, dn_s, dn_e, hd_s, hd_e;
    trace_t tr_up, tr_dn, tr_hd;
    float lift_z, move_z = 0.0f, nz;
    qboolean horiz_ok = false;
    int pass;

    VectorSet(up_s, cur[0], cur[1], cur[2] + 8.0f);
    VectorSet(up_e, cur[0], cur[1], cur[2] + 56.0f);
    tr_up = gi.trace(up_s, tv(-10.0f, -10.0f, 0.0f), tv(10.0f, 10.0f, 8.0f), up_e, NULL, MASK_SOLID);
    lift_z = tr_up.endpos[2] - 4.0f;
    if (lift_z < cur[2] + 18.0f)
        lift_z = cur[2] + 18.0f;

    /* Pass 0: raised stair-step clearance; Pass 1: standard chest-height doorway clearance */
    for (pass = 0; pass < 2 && !horiz_ok; pass++)
    {
        vec3_t hs, he;
        trace_t tr_h;
        float mz = (pass == 0) ? lift_z : (cur[2] + 22.0f);
        VectorSet(hs, cur[0], cur[1], mz);
        VectorSet(he, nx, ny, mz);
        tr_h = gi.trace(hs, mins, maxs, he, NULL, MASK_SOLID);
        if (!tr_h.startsolid && (tr_h.fraction >= 0.98f || jb_is_untargeted_door(tr_h.ent)))
        {
            move_z = mz;
            horiz_ok = true;
        }
    }
    if (!horiz_ok)
        return false;

    VectorSet(dn_s, nx, ny, move_z);
    VectorSet(dn_e, nx, ny, cur[2] - 88.0f);
    /* Narrow +-4u floor footprint prevents edge-grazing stairs/ledges 8u off their side while
     * fitting cleanly inside single 16u stair treads and 48u crate tops! */
    tr_dn = gi.trace(dn_s, tv(-4.0f, -4.0f, 0.0f), tv(4.0f, 4.0f, 8.0f), dn_e, NULL, MASK_SOLID | MASK_WATER);
    if (tr_dn.startsolid || tr_dn.fraction >= 1.0f)
        return false;
    if ((tr_dn.contents & (CONTENTS_LAVA | CONTENTS_SLIME)) ||
        (gi.pointcontents(tr_dn.endpos) & (CONTENTS_LAVA | CONTENTS_SLIME)))
        return false;
    if ((tr_dn.contents & MASK_WATER) || (gi.pointcontents(tr_dn.endpos) & MASK_WATER))
    {
        float fl_z = 0.0f;
        if (!JB_NavPointWaterIsShallow(tr_dn.endpos, NULL, &fl_z))
            return false;
        nz = fl_z + 24.0f;
    }
    else
    {
        nz = tr_dn.endpos[2] + 24.0f;
    }
    if (nz - cur[2] > 54.0f || nz - cur[2] < -68.0f)
        return false;

    VectorSet(hd_s, nx, ny, nz - 10.0f);
    VectorSet(hd_e, nx, ny, nz + 24.0f);
    tr_hd = gi.trace(hd_s, tv(-10.0f, -10.0f, 0.0f), tv(10.0f, 10.0f, 4.0f), hd_e, NULL, MASK_SOLID);
    if (tr_hd.startsolid || (tr_hd.fraction < 1.0f && !jb_is_untargeted_door(tr_hd.ent)))
        return false;

    {
        vec3_t cand_p;
        VectorSet(cand_p, nx, ny, nz);
        if (JB_NavPointInHazardPush(cand_p))
            return false;
    }

    *out_z = nz;
    return true;
}

static qboolean jb_node_has_edge(int u, int v)
{
    int ei;
    for (ei = 0; ei < jb_nav.nodes[u].num_edges; ei++)
    {
        if (jb_nav.nodes[u].edges[ei].to == v)
            return true;
    }
    return false;
}

static void jb_nav_add_bridge_edge(int from, int to, byte move_type)
{
    jb_node_t *n;
    if (!jb_nav.nodes || from < 0 || to < 0 || from == to ||
        from >= jb_nav.num_nodes || to >= jb_nav.num_nodes)
        return;
    jb_nav_add_edge(from, to, move_type, true);
    if (jb_node_has_edge(from, to))
        return;
    n = &jb_nav.nodes[from];
    if (n->num_edges >= JB_MAX_EDGES)
    {
        /* Evict longest flat same-Z non-protected hint edge so critical stair/objective bridges are never dropped */
        int i, worst = -1;
        float worst_d = -1.0f;
        for (i = 0; i < n->num_edges; i++)
        {
            int dst = n->edges[i].to;
            if ((n->edges[i].flags & JB_EF_PROTECTED) || !n->edges[i].is_hint)
                continue;
            if (n->edges[i].move_type != JB_EDGE_WALK)
                continue;
            if (dst >= 0 && dst < jb_nav.num_nodes &&
                fabsf(jb_nav.nodes[dst].origin[2] - n->origin[2]) < 16.0f &&
                n->edges[i].dist > worst_d)
            {
                worst_d = n->edges[i].dist;
                worst = i;
            }
        }
        if (worst >= 0)
        {
            jb_edge_t *e = &n->edges[worst];
            memset(e, 0, sizeof(*e));
            e->to = to;
            e->move_type = move_type;
            e->is_hint = 1;
            e->trick_idx = -1;
            e->dist = jb_dist3d(n->origin, jb_nav.nodes[to].origin);
        }
    }
}

/* Compute connected components using ONLY bidirectional walkable/ladder edges so 1-way drops never hide missing climb routes! */
static void jb_compute_bidir_components(int *comp, int *comp_size, int max_n)
{
    static int qbuf[512];
    int i, n = jb_nav.num_nodes;
    int cid = 0;
    if (n > max_n) n = max_n;
    for (i = 0; i < n; i++)
    {
        comp[i] = -1;
        comp_size[i] = 0;
    }
    for (i = 0; i < n; i++)
    {
        int qh = 0, qt = 0, cnt = 0;
        if (comp[i] >= 0)
            continue;
        comp[i] = cid;
        qbuf[qt++] = i;
        while (qh < qt)
        {
            int u = qbuf[qh++];
            int ei;
            cnt++;
            for (ei = 0; ei < jb_nav.nodes[u].num_edges; ei++)
            {
                int v = jb_nav.nodes[u].edges[ei].to;
                if (v < 0 || v >= n || comp[v] >= 0)
                    continue;
                if (!jb_node_has_edge(v, u))
                    continue; /* Require bidirectional connectivity! */
                comp[v] = cid;
                if (qt < 512)
                    qbuf[qt++] = v;
            }
        }
        comp_size[cid] = cnt;
        cid++;
    }
}

/* Trace a 3D walkable path from start_node into a target component & commit breadcrumb nav nodes every ~144u! */
static int jb_trace_walk_bridge(int start_node, const int *comp, const int *comp_size, int comp_n,
                                int want_comp, int min_target_sz, const vec_t *hint_pos,
                                int max_exp, int *out_edges)
{
    static const float dirs[4][2] = {
        { JB_BRIDGE_STEP, 0.0f }, { -JB_BRIDGE_STEP, 0.0f },
        { 0.0f, JB_BRIDGE_STEP }, { 0.0f, -JB_BRIDGE_STEP }
    };
    int ncells = 0, hsize = 0, exp_cnt = 0;
    int hit_cell = -1, hit_node = -1;
    int start_comp;

    if (start_node < 0 || start_node >= comp_n)
        return -1;
    start_comp = comp[start_node];

    memset(jb_bht, -1, sizeof(jb_bht));
    {
        jb_bcell_t *c0 = &jb_bcells[ncells++];
        VectorCopy(jb_nav.nodes[start_node].origin, c0->pos);
        c0->ix = (int)floorf(c0->pos[0] / JB_BRIDGE_STEP);
        c0->iy = (int)floorf(c0->pos[1] / JB_BRIDGE_STEP);
        c0->iz = (int)floorf(c0->pos[2] / JB_BRIDGE_STEP);
        c0->parent = -1;
        c0->g = 0.0f;
        c0->f = hint_pos ? (jb_dist3d(c0->pos, hint_pos) * 1.15f) : 0.0f;
        c0->closed = 0;
        jb_bht_insert(0);
        jb_bheap_push(&hsize, 0);
    }

    while (hsize > 0 && exp_cnt < max_exp && ncells < JB_BRIDGE_MAX_CELLS - 5)
    {
        int ci = jb_bheap_pop(&hsize);
        jb_bcell_t *c = &jb_bcells[ci];
        int tn, d;

        if (c->closed)
            continue;
        c->closed = 1;
        exp_cnt++;

        /* Check if this cell reached any node in the target component */
        if (exp_cnt > 1)
        {
            for (tn = 0; tn < comp_n; tn++)
            {
                if (comp[tn] == start_comp || comp[tn] < 0)
                    continue;
                if (want_comp >= 0)
                {
                    if (comp[tn] != want_comp)
                        continue;
                }
                else if (comp_size[comp[tn]] < min_target_sz)
                {
                    continue;
                }
                if (jb_dist2d(c->pos, jb_nav.nodes[tn].origin) > 168.0f ||
                    fabsf(c->pos[2] - jb_nav.nodes[tn].origin[2]) > 48.0f)
                    continue;
                if (jb_skeleton_edge_clear(c->pos, jb_nav.nodes[tn].origin))
                {
                    float dz_t = jb_nav.nodes[tn].origin[2] - c->pos[2];
                    if (fabsf(dz_t) > 18.0f)
                    {
                        const vec_t *lo = (dz_t > 0.0f) ? c->pos : jb_nav.nodes[tn].origin;
                        const vec_t *hi = (dz_t > 0.0f) ? jb_nav.nodes[tn].origin : c->pos;
                        if (!jb_can_walk_stairs_between(lo, hi, NULL) && !jb_can_jump_up_ledge(lo, hi, NULL))
                            continue;
                    }
                    hit_cell = ci;
                    hit_node = tn;
                    break;
                }
            }
            if (hit_node >= 0)
                break;
        }

        for (d = 0; d < 4; d++)
        {
            float nx = c->pos[0] + dirs[d][0];
            float ny = c->pos[1] + dirs[d][1];
            float nz = 0.0f;
            int nix, niy, niz, exist;
            float ng, nf, dz_step, step_pen = 0.0f;

            if (!jb_grid_step_ok(c->pos, nx, ny, &nz))
                continue;
            dz_step = nz - c->pos[2];
            if (fabsf(dz_step) > 20.0f)
            {
                vec3_t npos;
                const vec_t *lo, *hi;
                VectorSet(npos, nx, ny, nz);
                lo = (dz_step > 0.0f) ? c->pos : npos;
                hi = (dz_step > 0.0f) ? npos : c->pos;
                if (!jb_can_walk_stairs_between(lo, hi, NULL))
                {
                    /* Reject non-stair >46u one-way drops/cliffs; penalize sheer 21..46u jump ledges
                     * so A* ALWAYS routes up real stairs when available, using crate-jumps only when needed! */
                    if (fabsf(dz_step) > 46.0f || !jb_can_jump_up_ledge(lo, hi, NULL))
                        continue;
                    step_pen = 280.0f;
                }
            }
            nix = (int)floorf(nx / JB_BRIDGE_STEP);
            niy = (int)floorf(ny / JB_BRIDGE_STEP);
            niz = (int)floorf(nz / JB_BRIDGE_STEP);
            ng = c->g + JB_BRIDGE_STEP + fabsf(dz_step) * 0.5f + step_pen;
            nf = ng + (hint_pos ? (jb_dist3d(tv(nx, ny, nz), hint_pos) * 1.15f) : 0.0f);

            exist = jb_bht_find(nix, niy, niz);
            if (exist >= 0)
            {
                if (!jb_bcells[exist].closed && ng < jb_bcells[exist].g)
                {
                    jb_bcells[exist].g = ng;
                    jb_bcells[exist].f = nf;
                    jb_bcells[exist].parent = ci;
                    jb_bheap_push(&hsize, exist);
                }
                continue;
            }
            if (ncells >= JB_BRIDGE_MAX_CELLS)
                break;
            {
                int nid = ncells++;
                jb_bcell_t *nc = &jb_bcells[nid];
                nc->ix = nix; nc->iy = niy; nc->iz = niz;
                nc->parent = ci;
                VectorSet(nc->pos, nx, ny, nz);
                nc->g = ng;
                nc->f = nf;
                nc->closed = 0;
                jb_bht_insert(nid);
                jb_bheap_push(&hsize, nid);
            }
        }
    }

    if (hit_node < 0 || hit_cell < 0)
        return -1;

    /* Reconstruct cell path & drop clean bidirectional breadcrumbs every ~144u / stair turns! */
    {
        static int rev_cells[512];
        int nrev = 0, p = hit_cell;
        int prev_n = start_node;
        vec3_t last_dir;
        int k;

        VectorClear(last_dir);
        while (p >= 0 && nrev < 512)
        {
            rev_cells[nrev++] = p;
            p = jb_bcells[p].parent;
        }
        for (k = nrev - 2; k >= 0; k--)
        {
            vec3_t cur_p, seg_dir;
            float d_prev, dz_prev;
            qboolean turned = false;
            qboolean at_corner = false;

            VectorCopy(jb_bcells[rev_cells[k]].pos, cur_p);
            d_prev = jb_dist3d(jb_nav.nodes[prev_n].origin, cur_p);
            dz_prev = cur_p[2] - jb_nav.nodes[prev_n].origin[2];

            VectorSubtract(cur_p, jb_nav.nodes[prev_n].origin, seg_dir);
            seg_dir[2] = 0.0f;
            if (VectorLength(seg_dir) > 8.0f)
            {
                VectorNormalize(seg_dir);
                if (VectorLength(last_dir) > 0.5f && DotProduct(seg_dir, last_dir) < 0.72f)
                    turned = true;
            }
            /* Place a crisp corner breadcrumb right at 90-deg stair landings BEFORE turning (never cut corners!) */
            if (k > 0 && k + 1 < nrev)
            {
                vec3_t in_v, out_v;
                VectorSubtract(cur_p, jb_bcells[rev_cells[k + 1]].pos, in_v);
                VectorSubtract(jb_bcells[rev_cells[k - 1]].pos, cur_p, out_v);
                in_v[2] = 0.0f;
                out_v[2] = 0.0f;
                if (VectorLength(in_v) > 8.0f && VectorLength(out_v) > 8.0f)
                {
                    VectorNormalize(in_v);
                    VectorNormalize(out_v);
                    if (DotProduct(in_v, out_v) < 0.5f)
                        at_corner = true;
                }
            }

            if (d_prev >= 140.0f || (at_corner && d_prev >= 36.0f) || (turned && d_prev >= 44.0f) ||
                (fabsf(dz_prev) >= 36.0f && d_prev >= 48.0f) || k == 0)
            {
                int bn = JB_NavFindNearestNode(cur_p, 44.0f, false, NULL);
                if (bn < 0 && jb_nav.num_nodes < 496)
                    bn = jb_nav_add_node(cur_p, JB_NODE_WALK, JB_NF_VERIFIED);
                if (bn >= 0 && bn != prev_n)
                {
                    float dz_e = jb_nav.nodes[bn].origin[2] - jb_nav.nodes[prev_n].origin[2];
                    if (dz_e > 18.0f)
                    {
                        if (jb_can_walk_stairs_between(jb_nav.nodes[prev_n].origin, jb_nav.nodes[bn].origin, NULL))
                            jb_nav_add_bridge_edge(prev_n, bn, JB_EDGE_STEP);
                        else if (jb_can_jump_up_ledge(jb_nav.nodes[prev_n].origin, jb_nav.nodes[bn].origin, NULL))
                            jb_nav_add_bridge_edge(prev_n, bn, JB_EDGE_JUMP);
                    }
                    else
                    {
                        jb_nav_add_bridge_edge(prev_n, bn, (dz_e < -46.0f) ? JB_EDGE_DROP : ((dz_e > 14.0f) ? JB_EDGE_STEP : JB_EDGE_WALK));
                    }
                    if (-dz_e > 18.0f)
                    {
                        if (jb_can_walk_stairs_between(jb_nav.nodes[bn].origin, jb_nav.nodes[prev_n].origin, NULL))
                            jb_nav_add_bridge_edge(bn, prev_n, JB_EDGE_STEP);
                        else if (jb_can_jump_up_ledge(jb_nav.nodes[bn].origin, jb_nav.nodes[prev_n].origin, NULL))
                            jb_nav_add_bridge_edge(bn, prev_n, JB_EDGE_JUMP);
                    }
                    else
                    {
                        jb_nav_add_bridge_edge(bn, prev_n, (dz_e > 46.0f) ? JB_EDGE_DROP : ((-dz_e > 14.0f) ? JB_EDGE_STEP : JB_EDGE_WALK));
                    }
                    if (out_edges) (*out_edges) += 2;
                    if (VectorLength(seg_dir) > 0.5f)
                        VectorCopy(seg_dir, last_dir);
                    prev_n = bn;
                }
            }
        }
        if (prev_n >= 0 && hit_node >= 0 && prev_n != hit_node)
        {
            float dz_f = jb_nav.nodes[hit_node].origin[2] - jb_nav.nodes[prev_n].origin[2];
            if (dz_f > 18.0f)
            {
                if (jb_can_walk_stairs_between(jb_nav.nodes[prev_n].origin, jb_nav.nodes[hit_node].origin, NULL))
                    jb_nav_add_bridge_edge(prev_n, hit_node, JB_EDGE_STEP);
                else if (jb_can_jump_up_ledge(jb_nav.nodes[prev_n].origin, jb_nav.nodes[hit_node].origin, NULL))
                    jb_nav_add_bridge_edge(prev_n, hit_node, JB_EDGE_JUMP);
            }
            else
            {
                jb_nav_add_bridge_edge(prev_n, hit_node, (dz_f < -46.0f) ? JB_EDGE_DROP : ((dz_f > 14.0f) ? JB_EDGE_STEP : JB_EDGE_WALK));
            }
            if (-dz_f > 18.0f)
            {
                if (jb_can_walk_stairs_between(jb_nav.nodes[hit_node].origin, jb_nav.nodes[prev_n].origin, NULL))
                    jb_nav_add_bridge_edge(hit_node, prev_n, JB_EDGE_STEP);
                else if (jb_can_jump_up_ledge(jb_nav.nodes[hit_node].origin, jb_nav.nodes[prev_n].origin, NULL))
                    jb_nav_add_bridge_edge(hit_node, prev_n, JB_EDGE_JUMP);
            }
            else
            {
                jb_nav_add_bridge_edge(hit_node, prev_n, (dz_f > 46.0f) ? JB_EDGE_DROP : ((-dz_f > 14.0f) ? JB_EDGE_STEP : JB_EDGE_WALK));
            }
            if (out_edges) (*out_edges) += 2;
        }
    }
    return hit_node;
}

static void jb_nav_bridge_disconnected_objectives(int *out_edges)
{
    static int comp[512];
    static int comp_size[512];
    int keys[24];
    int nkeys = 0;
    int si, oi, i, a, b, bridges = 0;

    if (!jb_nav.nodes || jb_nav.num_nodes < 2 || jb_nav.num_nodes >= 420)
        return;

    /* Pass 1: Pure BFS outward from any isolated remote vault func_button room (e.g. team_sr Floor 3 BTN1/BTN2!) */
    for (si = 0; si < jb_nav.num_safes && bridges < 4; si++)
    {
        for (oi = 0; oi < jb_nav.safes[si].num_openers && bridges < 4; oi++)
        {
            int bn = jb_nav.safes[si].openers[oi].nearest_node;
            int n = (jb_nav.num_nodes < 512) ? jb_nav.num_nodes : 512;
            int max_cs = 0, k;
            if (jb_nav.safes[si].openers[oi].shootable || bn < 0 || bn >= n)
                continue;
            jb_compute_bidir_components(comp, comp_size, 512);
            for (k = 0; k < n; k++)
            {
                if (comp[k] >= 0 && comp_size[comp[k]] > max_cs)
                    max_cs = comp_size[comp[k]];
            }
            if (comp[bn] >= 0 && comp_size[comp[bn]] < max_cs && comp_size[comp[bn]] < 15)
            {
                int min_sz = (max_cs >= 10) ? 10 : ((max_cs > comp_size[comp[bn]]) ? (comp_size[comp[bn]] + 1) : 1);
                if (jb_trace_walk_bridge(bn, comp, comp_size, n, -1, min_sz, NULL, 1600, out_edges) >= 0)
                    bridges++;
            }
        }
    }

    /* Pass 1b: Bridge any inside-vault exit opener (e.g. team_pv L-shaped vault trigger_multiple *1/*2
     *          around divider walls) directly to its own safe/spawn component at t=0! */
    for (si = 0; si < jb_nav.num_safes && bridges < 6; si++)
    {
        int safe_n = JB_NavFindNearestNode(jb_nav.safes[si].origin, 220.0f, true, jb_nav.safes[si].ent);
        if (safe_n < 0)
            safe_n = JB_NavFindNearestNode(jb_nav.safes[si].origin, 220.0f, false, NULL);
        if (safe_n < 0 || safe_n >= 512)
            continue;
        for (oi = 0; oi < jb_nav.safes[si].num_openers && bridges < 6; oi++)
        {
            int bn = jb_nav.safes[si].openers[oi].nearest_node;
            int n = (jb_nav.num_nodes < 512) ? jb_nav.num_nodes : 512;
            int sp;
            if (!jb_nav.safes[si].openers[oi].is_inside || jb_nav.safes[si].openers[oi].shootable ||
                bn < 0 || bn >= n)
                continue;
            jb_compute_bidir_components(comp, comp_size, 512);
            if (bn != safe_n && comp[bn] >= 0 && comp[safe_n] >= 0 && comp[bn] != comp[safe_n])
            {
                if (jb_trace_walk_bridge(bn, comp, comp_size, n, comp[safe_n], 1, jb_nav.nodes[safe_n].origin, 1000, out_edges) >= 0)
                {
                    bridges++;
                    jb_compute_bidir_components(comp, comp_size, 512);
                }
            }
            /* Also bridge any disconnected spawn node sitting inside the same vault to this exit opener! */
            for (sp = 0; sp < n && bridges < 6; sp++)
            {
                if (sp == bn || comp[sp] < 0 || comp[bn] < 0 || comp[sp] == comp[bn])
                    continue;
                if (jb_dist2d(jb_nav.nodes[sp].origin, jb_nav.safes[si].origin) <= 340.0f &&
                    fabsf(jb_nav.nodes[sp].origin[2] - jb_nav.safes[si].origin[2]) <= 72.0f &&
                    JB_NavIsInsideSafeVault(jb_nav.nodes[sp].origin, si))
                {
                    if (jb_trace_walk_bridge(sp, comp, comp_size, n, comp[bn], 1, jb_nav.nodes[bn].origin, 1000, out_edges) >= 0)
                    {
                        bridges++;
                        jb_compute_bidir_components(comp, comp_size, 512);
                    }
                }
            }
        }
    }

    /* Pass 1c: Bridge ANY disconnected spawn island on flat/walkable nav-less maps (e.g. team_pv Dragons
     *          L-shaped 6-spawn hallway exiting around a corner through a single 64u doorway!) into max_comp
     *          at t=0! Skip vertical jump-pad arenas (num_push_pads > 0) and keep Pass 2's bridges budget intact! */
    if (jb_nav.num_push_pads == 0)
    {
        static int comp_tries[512];
        int sp_bridges = 0;
        memset(comp_tries, 0, sizeof(comp_tries));
        for (i = 1; i < globals.num_edicts && sp_bridges < 6 && jb_nav.num_nodes < 420; i++)
        {
            edict_t *e = &g_edicts[i];
            int sp, n, k, max_comp = -1, max_cs = 0;
            if (!e->inuse || !e->classname || !jb_is_spawn_classname(e->classname))
                continue;
            n = (jb_nav.num_nodes < 512) ? jb_nav.num_nodes : 512;
            sp = JB_NavFindNearestNode(e->s.origin, 128.0f, false, NULL);
            if (sp < 0 || sp >= n)
                continue;
            jb_compute_bidir_components(comp, comp_size, 512);
            for (k = 0; k < n; k++)
            {
                if (comp[k] >= 0 && comp_size[comp[k]] > max_cs)
                {
                    max_cs = comp_size[comp[k]];
                    max_comp = comp[k];
                }
            }
            if (max_comp < 0 || comp[sp] < 0 || comp[sp] == max_comp)
                continue;
            if (comp_tries[comp[sp]] >= 2)
                continue;
            comp_tries[comp[sp]]++;
            if (jb_trace_walk_bridge(sp, comp, comp_size, n, max_comp, 1, NULL, 1600, out_edges) >= 0)
            {
                sp_bridges++;
                memset(comp_tries, 0, sizeof(comp_tries));
            }
        }
    }

    /* Pass 2: Collect key Bagman fixtures (cashdrops, vault buttons, safes, representative spawns) and
     *         bridge any still-disconnected pairs via directed 3D walkable A* (e.g. 900u empty street on team_sr/team_rc!) */
    for (i = 0; i < jb_nav.num_items && nkeys < 10; i++)
    {
        if (jb_nav.items[i].kind == JB_ITEM_CASH_SPAWN && jb_nav.items[i].nearest_node >= 0)
            keys[nkeys++] = jb_nav.items[i].nearest_node;
    }
    for (si = 0; si < jb_nav.num_safes && nkeys < 10; si++)
    {
        for (oi = 0; oi < jb_nav.safes[si].num_openers && nkeys < 10; oi++)
        {
            int bn = jb_nav.safes[si].openers[oi].nearest_node;
            if (!jb_nav.safes[si].openers[oi].shootable && bn >= 0)
                keys[nkeys++] = bn;
        }
    }
    for (i = 0; i < jb_nav.num_items && nkeys < 10; i++)
    {
        if ((jb_nav.items[i].kind == JB_ITEM_SAFE_DRAGONS || jb_nav.items[i].kind == JB_ITEM_SAFE_NIKKI) &&
            jb_nav.items[i].nearest_node >= 0)
            keys[nkeys++] = jb_nav.items[i].nearest_node;
    }
#ifdef JB_MOD_CRASH
    /* Bridge Crash bomb sites, VIP escape zones, teleporters, jump pads, unlocks, AND 1 spawn per team on Day 0! */
    {
        int crash_sp = -1, gang_sp = -1;
        for (i = 0; i < jb_nav.num_cr_bomb_sites && nkeys < 24; i++)
        {
            if (jb_nav.cr_bomb_sites[i].node >= 0)
                keys[nkeys++] = jb_nav.cr_bomb_sites[i].node;
        }
        for (i = 0; i < jb_nav.num_cr_vip_zones && nkeys < 24; i++)
        {
            if (jb_nav.cr_vip_zones[i].node >= 0)
                keys[nkeys++] = jb_nav.cr_vip_zones[i].node;
        }
        for (i = 0; i < jb_nav.num_cr_unlocks && nkeys < 20; i++)
        {
            int un = JB_NavFindNearestNode(jb_nav.cr_unlocks[i].trig_center, 160.0f, false, NULL);
            if (un >= 0)
                keys[nkeys++] = un;
        }
        /* Include non-hazard jump-pad takeoffs & teleporter entrances so teleporter/jumppad VIP extractions bridge! */
        for (i = 0; i < jb_nav.num_push_pads && nkeys < 20; i++)
        {
            if (!jb_nav.push_pads[i].is_hazard && jb_nav.push_pads[i].pad_node >= 0)
                keys[nkeys++] = jb_nav.push_pads[i].pad_node;
        }
        for (i = 1; i < globals.num_edicts && nkeys < 22; i++)
        {
            edict_t *te = &g_edicts[i];
            int tn;
            if (!te->inuse || !te->classname)
                continue;
            if (strcmp(te->classname, "misc_teleporter") != 0 &&
                strcmp(te->classname, "trigger_teleport") != 0)
                continue;
            tn = JB_NavFindNearestNode(te->s.origin, 80.0f, false, NULL);
            if (tn >= 0 && !JB_NavPointInHazardPush(jb_nav.nodes[tn].origin))
                keys[nkeys++] = tn;
        }
        for (i = 1; i < globals.num_edicts && (crash_sp < 0 || gang_sp < 0); i++)
        {
            edict_t *se = &g_edicts[i];
            if (!se->inuse || !se->classname)
                continue;
            if (crash_sp < 0 && strcmp(se->classname, "info_crash_start") == 0)
                crash_sp = JB_NavFindNearestNode(se->s.origin, 128.0f, false, NULL);
            else if (gang_sp < 0 && strcmp(se->classname, "info_gang_start") == 0)
                gang_sp = JB_NavFindNearestNode(se->s.origin, 128.0f, false, NULL);
        }
        if (crash_sp >= 0 && nkeys < 24) keys[nkeys++] = crash_sp;
        if (gang_sp >= 0 && gang_sp != crash_sp && nkeys < 24) keys[nkeys++] = gang_sp;

        /* Connect any teleporter/jumppad landing node directly to nearby Crash VIP extraction zones (<=360u) */
        for (i = 0; i < jb_nav.num_nodes; i++)
        {
            int ei;
            for (ei = 0; ei < jb_nav.nodes[i].num_edges; ei++)
            {
                int dst, vz;
                if (jb_nav.nodes[i].edges[ei].move_type != JB_EDGE_TELEPORT)
                    continue;
                dst = jb_nav.nodes[i].edges[ei].to;
                if (dst < 0 || dst >= jb_nav.num_nodes)
                    continue;
                for (vz = 0; vz < jb_nav.num_cr_vip_zones; vz++)
                {
                    int vn = jb_nav.cr_vip_zones[vz].node;
                    if (vn >= 0 && vn != dst &&
                        jb_dist3d(jb_nav.nodes[dst].origin, jb_nav.nodes[vn].origin) <= 360.0f)
                    {
                        jb_nav_add_edge(dst, vn, JB_EDGE_WALK, true);
                        if (out_edges) (*out_edges)++;
                    }
                }
            }
        }
    }
#endif
    if (nkeys < 10 && jb_nav.num_nodes > 0)
        keys[nkeys++] = 0; /* First spawn node */

    /* Also bridge up to 8 isolated elevated power-weapon / upper-tier landmarks (comp_size <= 2,
     * e.g. crate-climb Grenade Launcher roofs or shallow sky-aqueduct lookout cages!) */
    {
        int n_iso = (jb_nav.num_nodes < 512) ? jb_nav.num_nodes : 512;
        int iso_added = 0, pass_iso;
        jb_compute_bidir_components(comp, comp_size, 512);
        for (pass_iso = 0; pass_iso < 2 && iso_added < 8 && nkeys < 24; pass_iso++)
        {
            for (i = 0; i < jb_nav.num_items && iso_added < 8 && nkeys < 24; i++)
            {
                int in_n = jb_nav.items[i].nearest_node;
                qboolean is_power = (jb_nav.items[i].kind == JB_ITEM_WEAPON ||
                                     jb_nav.items[i].kind == JB_ITEM_HMG_COOLING ||
                                     jb_nav.items[i].kind == JB_ITEM_ARMOR_HEAVY) ? true : false;
                int kc, dup_c = 0;
                if (pass_iso == 0 && !is_power)
                    continue;
                if (in_n < 0 || in_n >= n_iso || comp[in_n] < 0 || comp_size[comp[in_n]] > 2)
                    continue;
                for (kc = 0; kc < nkeys; kc++)
                {
                    if (keys[kc] >= 0 && keys[kc] < n_iso && comp[keys[kc]] == comp[in_n])
                    {
                        dup_c = 1;
                        break;
                    }
                }
                if (dup_c)
                    continue;
                keys[nkeys++] = in_n;
                iso_added++;
            }
        }
    }

    {
        int max_bridges = JB_MOD_IS_CRASH() ? 14 : 12;
        int max_nodes_b = JB_MOD_IS_CRASH() ? 496 : 420;
        int exp_fwd = JB_MOD_IS_CRASH() ? 6400 : 3600;
        int exp_rev = JB_MOD_IS_CRASH() ? 5200 : 2800;

        for (a = 0; a < nkeys && bridges < max_bridges && jb_nav.num_nodes < max_nodes_b; a++)
        {
            for (b = a + 1; b < nkeys && bridges < max_bridges && jb_nav.num_nodes < max_nodes_b; b++)
            {
                int n = (jb_nav.num_nodes < 512) ? jb_nav.num_nodes : 512;
                int ka = keys[a], kb = keys[b];
                if (ka < 0 || ka >= n || kb < 0 || kb >= n || ka == kb)
                    continue;
                jb_compute_bidir_components(comp, comp_size, 512);
                if (comp[ka] == comp[kb])
                    continue;
                if (jb_trace_walk_bridge(ka, comp, comp_size, n, comp[kb], 1, jb_nav.nodes[kb].origin, exp_fwd, out_edges) >= 0)
                {
                    bridges++;
                }
                else if (jb_trace_walk_bridge(kb, comp, comp_size, n, comp[ka], 1, jb_nav.nodes[ka].origin, exp_rev, out_edges) >= 0)
                {
                    bridges++;
                }
            }
        }
#ifdef JB_MOD_CRASH
        gi.dprintf("Joybots Crash Day-0 bridge pass: %d key anchors -> %d bridges (%d nodes)\n",
                   nkeys, bridges, jb_nav.num_nodes);
#endif
    }
}

/* Day-0 multi-floor BSP entity skeleton for nav-less maps (no .nod file: team_sr, team_pv, team_rc,
 * team_towers, custom maps): seeds floor-snapped walkable nodes from spawns, items (without marking
 * discovered!), doorway sides, cashdrops, safes, and walkable standing points in front of safe buttons,
 * then auto-links mutually walkable pairs across doors & staircases (<2ms once on level load)! */
static void jb_nav_seed_day0_skeleton(void)
{
    int i, j, si, oi, pass;
    int seeded_edges = 0;

    /* A. All spawn points across every floor */
    for (i = 1; i < globals.num_edicts && jb_nav.num_nodes < 260; i++)
    {
        edict_t *e = &g_edicts[i];
        if (!e->inuse || !e->classname)
            continue;
        if (jb_is_spawn_classname(e->classname))
            jb_seed_add_floor_node(e->s.origin, JB_NODE_WALK, 84.0f);
    }

    /* B. Both sides of every untargeted openable door (bridges rooms cleanly on day 0!) */
    for (i = 1; i < globals.num_edicts && jb_nav.num_nodes < 258; i++)
    {
        edict_t *e = &g_edicts[i];
        vec3_t dc, p1, p2;
        float sx, sy;
        int na, nb;
        if (!jb_is_untargeted_door(e))
            continue;
        if (e->absmax[0] <= e->absmin[0] && e->absmax[1] <= e->absmin[1])
            continue;
        VectorAdd(e->absmin, e->absmax, dc);
        VectorScale(dc, 0.5f, dc);
        sx = e->absmax[0] - e->absmin[0];
        sy = e->absmax[1] - e->absmin[1];
        VectorCopy(dc, p1);
        VectorCopy(dc, p2);
        if (sx < sy)
        {
            p1[0] -= 54.0f;
            p2[0] += 54.0f;
        }
        else
        {
            p1[1] -= 54.0f;
            p2[1] += 54.0f;
        }
        na = jb_seed_add_floor_node(p1, JB_NODE_WALK, 48.0f);
        nb = jb_seed_add_floor_node(p2, JB_NODE_WALK, 48.0f);
        if (na >= 0 && nb >= 0 && na != nb &&
            fabsf(jb_nav.nodes[na].origin[2] - jb_nav.nodes[nb].origin[2]) <= 40.0f)
        {
            jb_nav_add_edge(na, nb, JB_EDGE_WALK, true);
            jb_nav_add_edge(nb, na, JB_EDGE_WALK, true);
            seeded_edges += 2;
        }
    }

    /* C. Structural waypoints at weapons/items/ammo across rooms & landings (items[].discovered stays 0!) */
    for (i = 1; i < globals.num_edicts && jb_nav.num_nodes < 245; i++)
    {
        edict_t *e = &g_edicts[i];
        if (!e->inuse || !e->classname)
            continue;
        if (fabsf(e->s.angles[0]) > 120.0f || fabsf(e->s.angles[2]) > 120.0f)
            continue;
        if (strncmp(e->classname, "weapon_", 7) == 0 ||
            strncmp(e->classname, "item_", 5) == 0 ||
            strncmp(e->classname, "ammo_", 5) == 0)
        {
            jb_seed_add_floor_node(e->s.origin, JB_NODE_WALK, 104.0f);
        }
    }

    /* D. Key Bagman fixtures (dm_cashspawn, dm_safebag) */
    for (i = 0; i < jb_nav.num_items; i++)
    {
        if (jb_nav.items[i].kind == JB_ITEM_CASH_SPAWN ||
            jb_nav.items[i].kind == JB_ITEM_SAFE_DRAGONS ||
            jb_nav.items[i].kind == JB_ITEM_SAFE_NIKKI)
        {
            int nn = jb_seed_add_floor_node(jb_nav.items[i].origin, JB_NODE_ITEM, 72.0f);
            if (nn < 0)
                nn = JB_NavFindNearestNode(jb_nav.items[i].origin, 128.0f, false, NULL);
            if (nn < 0)
                nn = jb_nav_add_node(jb_nav.items[i].origin, JB_NODE_ITEM, JB_NF_VERIFIED);
            if (nn >= 0)
                jb_nav.items[i].nearest_node = nn;
        }
    }

#ifdef JB_MOD_CRASH
    /* D2. Crash Squad objective landmarks (trigger_bomb, trigger_vip, trigger_unlock) */
    for (i = 0; i < jb_nav.num_cr_bomb_sites; i++)
    {
        int nn = jb_seed_add_floor_node(jb_nav.cr_bomb_sites[i].center, JB_NODE_ITEM, 64.0f);
        if (nn < 0) nn = JB_NavFindNearestNode(jb_nav.cr_bomb_sites[i].center, 128.0f, false, NULL);
        if (nn < 0) nn = jb_nav_add_node(jb_nav.cr_bomb_sites[i].center, JB_NODE_ITEM, JB_NF_VERIFIED);
        jb_nav.cr_bomb_sites[i].node = nn;
    }
    for (i = 0; i < jb_nav.num_cr_vip_zones; i++)
    {
        int nn = jb_seed_add_floor_node(jb_nav.cr_vip_zones[i].center, JB_NODE_ITEM, 64.0f);
        if (nn < 0) nn = JB_NavFindNearestNode(jb_nav.cr_vip_zones[i].center, 128.0f, false, NULL);
        if (nn < 0) nn = jb_nav_add_node(jb_nav.cr_vip_zones[i].center, JB_NODE_ITEM, JB_NF_VERIFIED);
        jb_nav.cr_vip_zones[i].node = nn;
    }
    for (i = 0; i < jb_nav.num_cr_unlocks; i++)
    {
        jb_seed_add_floor_node(jb_nav.cr_unlocks[i].trig_center, JB_NODE_WALK, 48.0f);
    }
#endif

    /* E. Walkable standing point 36..80u in front of every non-shootable safe func_button! */
    for (si = 0; si < jb_nav.num_safes; si++)
    {
        for (oi = 0; oi < jb_nav.safes[si].num_openers; oi++)
        {
            static const float offs[12][2] = {
                {  36.0f,   0.0f }, { -36.0f,   0.0f }, {   0.0f,  36.0f }, {   0.0f, -36.0f },
                {  56.0f,   0.0f }, { -56.0f,   0.0f }, {   0.0f,  56.0f }, {   0.0f, -56.0f },
                {  80.0f,   0.0f }, { -80.0f,   0.0f }, {   0.0f,  80.0f }, {   0.0f, -80.0f }
            };
            int k, best_n = -1;
            edict_t *oe = jb_nav.safes[si].openers[oi].ent;
            vec3_t oc;
            if (jb_nav.safes[si].openers[oi].shootable || !oe || !oe->inuse)
                continue;
            VectorCopy(jb_nav.safes[si].openers[oi].center, oc);
            if (!jb_nav.safes[si].openers[oi].is_button)
            {
                /* Walk-through trigger_multiple opener (e.g. team_pv L-shaped vault exit *1/*2):
                 * ALWAYS seed the floor point directly inside the trigger volume first (NEVER offset
                 * outside the closed vault door or snap across an interior divider wall onto safe_n!) */
                best_n = jb_seed_add_floor_node(oc, JB_NODE_WALK, 40.0f);
            }
            for (k = 0; k < 12 && best_n < 0; k++)
            {
                vec3_t probe, s, e, stand, eye;
                trace_t ftr, ltr;
                VectorSet(probe, oc[0] + offs[k][0], oc[1] + offs[k][1], oc[2] + 8.0f);
                VectorCopy(probe, s);
                VectorCopy(probe, e); e[2] -= 136.0f;
                ftr = gi.trace(s, vec3_origin, vec3_origin, e, NULL, MASK_SOLID | MASK_WATER);
                if (ftr.startsolid || ftr.fraction >= 1.0f || (ftr.contents & MASK_WATER))
                    continue;
                VectorCopy(ftr.endpos, stand);
                stand[2] += 24.0f;
                VectorCopy(stand, eye);
                eye[2] += 22.0f;
                ltr = gi.trace(eye, vec3_origin, vec3_origin, oc, NULL, MASK_SOLID);
                if (ltr.ent == oe || ltr.fraction >= 0.90f)
                {
                    best_n = jb_seed_add_floor_node(stand, JB_NODE_WALK, 44.0f);
                    if (best_n >= 0)
                        break;
                }
            }
            if (best_n < 0)
                best_n = JB_NavFindNearestNode(oc, 128.0f, true, oe);
            if (best_n < 0)
                best_n = JB_NavFindNearestNode(oc, 96.0f, false, NULL);
            if (best_n >= 0)
                jb_nav.safes[si].openers[oi].nearest_node = best_n;
        }
    }

    /* F. Auto-link mutually walkable pairs in two distance bands (<=280u local, then 280..500u stairs/halls).
     *    Reserve 3..4 edge slots per node so open aprons never starve critical stair/ladder/bridge links! */
    for (pass = 0; pass < 2; pass++)
    {
        float min_d = (pass == 0) ? 0.0f   : 280.0f;
        float max_d = (pass == 0) ? 280.0f : 500.0f;
        int   edge_cap = (pass == 0) ? (JB_MAX_EDGES - 3) : (JB_MAX_EDGES - 4);
        for (i = 0; i < jb_nav.num_nodes; i++)
        {
            if (jb_nav.nodes[i].num_edges >= edge_cap)
                continue;
            for (j = i + 1; j < jb_nav.num_nodes; j++)
            {
                float d, dz;
                if (jb_nav.nodes[j].num_edges >= edge_cap)
                    continue;
                d = jb_dist3d(jb_nav.nodes[i].origin, jb_nav.nodes[j].origin);
                if (d < min_d || d > max_d)
                    continue;
                if (!jb_skeleton_edge_clear(jb_nav.nodes[i].origin, jb_nav.nodes[j].origin))
                    continue;
                dz = jb_nav.nodes[j].origin[2] - jb_nav.nodes[i].origin[2];
                jb_nav_add_edge(i, j, (dz > 18.0f) ? JB_EDGE_STEP : JB_EDGE_WALK, true);
                jb_nav_add_edge(j, i, (-dz > 18.0f) ? JB_EDGE_STEP : JB_EDGE_WALK, true);
                seeded_edges += 2;
            }
        }
    }

    /* F2. Long open-corridor / street midpoint bridge (500..900u on huge 5000..7000u maps like team_rc/team_pv!) */
    {
        int orig_n = jb_nav.num_nodes;
        for (i = 0; i < orig_n && jb_nav.num_nodes < 340; i++)
        {
            if (jb_nav.nodes[i].num_edges >= JB_MAX_EDGES - 2)
                continue;
            for (j = i + 1; j < orig_n && jb_nav.num_nodes < 340; j++)
            {
                float d;
                vec3_t mid;
                int mn;
                if (jb_nav.nodes[j].num_edges >= JB_MAX_EDGES - 2)
                    continue;
                d = jb_dist3d(jb_nav.nodes[i].origin, jb_nav.nodes[j].origin);
                if (d <= 500.0f || d > 900.0f)
                    continue;
                if (!jb_skeleton_edge_clear(jb_nav.nodes[i].origin, jb_nav.nodes[j].origin))
                    continue;
                VectorAdd(jb_nav.nodes[i].origin, jb_nav.nodes[j].origin, mid);
                VectorScale(mid, 0.5f, mid);
                mn = jb_seed_add_floor_node(mid, JB_NODE_WALK, 64.0f);
                if (mn >= 0 && mn != i && mn != j)
                {
                    float dz1 = jb_nav.nodes[mn].origin[2] - jb_nav.nodes[i].origin[2];
                    float dz2 = jb_nav.nodes[j].origin[2] - jb_nav.nodes[mn].origin[2];
                    jb_nav_add_edge(i, mn, (dz1 > 18.0f) ? JB_EDGE_STEP : JB_EDGE_WALK, true);
                    jb_nav_add_edge(mn, i, (-dz1 > 18.0f) ? JB_EDGE_STEP : JB_EDGE_WALK, true);
                    jb_nav_add_edge(mn, j, (dz2 > 18.0f) ? JB_EDGE_STEP : JB_EDGE_WALK, true);
                    jb_nav_add_edge(j, mn, (-dz2 > 18.0f) ? JB_EDGE_STEP : JB_EDGE_WALK, true);
                    seeded_edges += 4;
                }
            }
        }
    }

    /* F2b. Safe one-way downward drops (JB_EDGE_DROP) & vertical CONTENTS_LADDER shafts (JB_EDGE_LADDER)
     *      Bridges elevated roofs/balconies & stacked stairwell/ladder rooms on day-0 nav-less maps (team_rc/team_sr)! */
    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        for (j = 0; j < jb_nav.num_nodes; j++)
        {
            float dz;
            if (i == j)
                continue;
            dz = jb_nav.nodes[j].origin[2] - jb_nav.nodes[i].origin[2];
            if (dz <= -40.0f && dz >= -220.0f && jb_nav.nodes[i].num_edges < JB_MAX_EDGES)
            {
                if (jb_skeleton_drop_clear(jb_nav.nodes[i].origin, jb_nav.nodes[j].origin))
                {
                    jb_nav_add_edge(i, j, JB_EDGE_DROP, true);
                    seeded_edges++;
                }
            }
            if (dz >= 44.0f && dz <= 260.0f)
            {
                if (jb_skeleton_ladder_clear(jb_nav.nodes[i].origin, jb_nav.nodes[j].origin))
                {
                    jb_nav_add_edge(i, j, JB_EDGE_LADDER, true);
                    jb_nav_add_edge(j, i, JB_EDGE_LADDER, true);
                    seeded_edges += 2;
                }
            }
        }
    }

    /* F3. Guarantee every safe func_button standing node & dm_cashspawn node links bidirectionally into
     *     the main skeleton (bypasses JB_MAX_EDGES-2 throttle so key Bagman objectives are NEVER stranded!) */
    for (si = 0; si < jb_nav.num_safes; si++)
    {
        for (oi = 0; oi < jb_nav.safes[si].num_openers; oi++)
        {
            int bn = jb_nav.safes[si].openers[oi].nearest_node;
            int linked = 0;
            if (jb_nav.safes[si].openers[oi].shootable || bn < 0 || bn >= jb_nav.num_nodes)
                continue;
            for (j = 0; j < jb_nav.num_nodes && linked < 6; j++)
            {
                float d, dz;
                if (j == bn)
                    continue;
                d = jb_dist3d(jb_nav.nodes[bn].origin, jb_nav.nodes[j].origin);
                if (d > 500.0f)
                    continue;
                if (!jb_skeleton_edge_clear(jb_nav.nodes[bn].origin, jb_nav.nodes[j].origin))
                    continue;
                dz = jb_nav.nodes[j].origin[2] - jb_nav.nodes[bn].origin[2];
                jb_nav_add_edge(bn, j, (dz > 18.0f) ? JB_EDGE_STEP : JB_EDGE_WALK, true);
                jb_nav_add_edge(j, bn, (-dz > 18.0f) ? JB_EDGE_STEP : JB_EDGE_WALK, true);
                seeded_edges += 2;
                linked++;
            }
        }
    }

    /* G. Bind any still-unlinked items (and snap canopy-trapped in_degree==0 dm_cashspawn down to real street!) */
    for (i = 0; i < jb_nav.num_items; i++)
    {
        if (jb_nav.items[i].kind == JB_ITEM_CASH_SPAWN)
        {
            int cn = jb_nav.items[i].nearest_node;
            int in_deg = 0, k, ei;
            if (cn >= 0 && cn < jb_nav.num_nodes)
            {
                for (k = 0; k < jb_nav.num_nodes && in_deg == 0; k++)
                {
                    for (ei = 0; ei < jb_nav.nodes[k].num_edges; ei++)
                    {
                        if (jb_nav.nodes[k].edges[ei].to == cn)
                        {
                            in_deg++;
                            break;
                        }
                    }
                }
            }
            if (cn < 0 || cn >= jb_nav.num_nodes || in_deg == 0)
            {
                int best_f = -1;
                float best_d = 1e9f;
                for (j = 0; j < jb_nav.num_nodes; j++)
                {
                    float d2 = jb_dist2d(jb_nav.nodes[j].origin, jb_nav.items[i].origin);
                    if (jb_nav.nodes[j].num_edges <= 0 || d2 > 240.0f)
                        continue;
                    if (jb_nav.nodes[j].origin[2] < jb_nav.items[i].origin[2] - 24.0f &&
                        jb_nav.nodes[j].origin[2] > jb_nav.items[i].origin[2] - 600.0f)
                    {
                        if (d2 < best_d)
                        {
                            best_d = d2;
                            best_f = j;
                        }
                    }
                }
                if (best_f >= 0)
                {
                    VectorCopy(jb_nav.nodes[best_f].origin, jb_nav.items[i].origin);
                    jb_nav.items[i].nearest_node = best_f;
                }
            }
        }
        if (jb_nav.items[i].nearest_node < 0)
        {
            int nn = JB_NavFindNearestNode(jb_nav.items[i].origin, 280.0f, true, jb_nav.items[i].ent);
            if (nn < 0 && jb_nav.items[i].kind == JB_ITEM_CASH_SPAWN)
                nn = JB_NavFindNearestNode(jb_nav.items[i].origin, 360.0f, false, NULL);
            if (nn >= 0 && fabsf(jb_nav.nodes[nn].origin[2] - jb_nav.items[i].origin[2]) > 104.0f)
                nn = -1;
            if (nn < 0 && jb_nav.items[i].kind == JB_ITEM_CASH_SPAWN)
                nn = jb_nav_add_node(jb_nav.items[i].origin, JB_NODE_ITEM, JB_NF_VERIFIED);
            if (nn >= 0)
                jb_nav.items[i].nearest_node = nn;
        }
    }

    /* G2. Discover vertical water shafts & open-front/roof-edge ladders BEFORE Step H so elevated
     *     waterfalls/aqueducts and ladder-only roofs are already linked into the main graph! */
    jb_nav_bridge_water_shafts();
    jb_nav_bridge_unlinked_ladders();

    /* H. Bounded 3D walkable gi.trace BFS/A* bridging disconnected Bagman objectives on nav-less maps
     *    (empty switchback stairwells, Floor-3 vault hallways, 900u empty main streets on team_sr / team_rc!) */
    jb_nav_bridge_disconnected_objectives(&seeded_edges);

    if (seeded_edges > 0)
    {
        gi.dprintf("Joybots: seeded day-0 skeleton (%d nodes, %d links)\n", jb_nav.num_nodes, seeded_edges);
    }
}

/* =========================================================================
 * Optional Per-Map Demo-Seeded Trick-Jump Hints (.jbt Loader)
 *   - Strictly optional (never required for mappers!)
 *   - Live BSP floor/solid validation guards against edited/recompiled maps
 *   - Protected (JB_EF_PROTECTED) so failed bot attempts NEVER prune them
 * ========================================================================= */
static qboolean jb_jbt_validate_ground(const vec3_t pt, vec3_t out_pos, float min_normal_z)
{
    vec3_t start, end;
    trace_t tr;
    int cont;

    cont = gi.pointcontents((vec_t *)pt);
    if (cont & (CONTENTS_SOLID | CONTENTS_LAVA | CONTENTS_SLIME | CONTENTS_WATER))
        return false;

    VectorCopy(pt, start);
    start[2] += 18.0f;
    VectorCopy(pt, end);
    end[2] -= 64.0f;
    tr = gi.trace(start, tv(-10.0f, -10.0f, -24.0f), tv(10.0f, 10.0f, 12.0f), end, NULL, MASK_SOLID);
    if (tr.startsolid || tr.fraction >= 1.0f)
        return false;
    if (tr.plane.normal[2] < min_normal_z)
        return false;

    VectorCopy(tr.endpos, out_pos);
    if (gi.pointcontents(out_pos) & (CONTENTS_LAVA | CONTENTS_SLIME | CONTENTS_WATER))
        return false;
    if (fabsf(out_pos[2] - pt[2]) > 42.0f)
        return false;
    return true;
}

static void jb_jbt_stitch_ground_node(int nid, qboolean allow_ramp_los, qboolean link_nearby_items)
{
    int i, linked = 0;
    vec3_t p;

    if (!jb_nav.nodes || nid < 0 || nid >= jb_nav.num_nodes)
        return;
    VectorCopy(jb_nav.nodes[nid].origin, p);

    for (i = 0; i < jb_nav.num_nodes && linked < 5; i++)
    {
        float d2d, dz;
        qboolean ok = false;
        if (i == nid)
            continue;
        if (jb_nav.nodes[i].type == JB_NODE_AIR || jb_nav.nodes[i].type == JB_NODE_LADDER ||
            jb_nav.nodes[i].type == JB_NODE_WATER)
            continue;
        d2d = jb_dist2d(p, jb_nav.nodes[i].origin);
        dz = jb_nav.nodes[i].origin[2] - p[2];
        if (d2d < 12.0f || d2d > 300.0f || fabsf(dz) > 104.0f)
            continue;

        if (JB_NavCanWalkDirect(NULL, jb_nav.nodes[i].origin, p) ||
            JB_NavCanWalkDirect(NULL, p, jb_nav.nodes[i].origin))
        {
            ok = true;
        }
        else if (allow_ramp_los && d2d <= 260.0f && fabsf(dz) <= 96.0f)
        {
            vec3_t a, b;
            trace_t tr;
            VectorCopy(jb_nav.nodes[i].origin, a); a[2] += 18.0f;
            VectorCopy(p, b); b[2] += 18.0f;
            tr = gi.trace(a, tv(-10.0f, -10.0f, -4.0f), tv(10.0f, 10.0f, 18.0f), b, NULL, MASK_SOLID);
            if (!tr.startsolid && tr.fraction >= 0.98f)
                ok = true;
        }

        if (ok)
        {
            byte et = (fabsf(dz) > 18.0f) ? JB_EDGE_STEP : JB_EDGE_WALK;
            jb_nav_add_edge(i, nid, et, false);
            jb_nav_add_edge(nid, i, et, false);
            linked++;
        }
    }

    if (link_nearby_items)
    {
        for (i = 0; i < jb_nav.num_items; i++)
        {
            float d2d = jb_dist2d(p, jb_nav.items[i].origin);
            float dz = fabsf(jb_nav.items[i].origin[2] - p[2]);
            if (d2d <= 165.0f && dz <= 48.0f)
            {
                vec3_t a, b;
                trace_t tr;
                VectorCopy(p, a); a[2] += 16.0f;
                VectorCopy(jb_nav.items[i].origin, b); b[2] += 16.0f;
                tr = gi.trace(a, vec3_origin, vec3_origin, b, NULL, MASK_SOLID);
                if (tr.fraction >= 0.96f)
                {
                    if (jb_nav.items[i].nearest_node < 0)
                    {
                        jb_nav.items[i].nearest_node = nid;
                    }
                    else if (jb_nav.items[i].nearest_node != nid &&
                             jb_nav.items[i].nearest_node < jb_nav.num_nodes)
                    {
                        int inod = jb_nav.items[i].nearest_node;
                        if (jb_dist2d(p, jb_nav.nodes[inod].origin) <= 220.0f &&
                            fabsf(p[2] - jb_nav.nodes[inod].origin[2]) <= 48.0f)
                        {
                            jb_nav_add_edge(nid, inod, JB_EDGE_WALK, false);
                            jb_nav_add_edge(inod, nid, JB_EDGE_WALK, false);
                        }
                    }
                }
            }
        }
    }
}

static void jb_nav_load_jbt_tricks(const char *mapname)
{
    char gamedir[64], path[MAX_QPATH], line[512];
    FILE *f;
    int loaded = 0;

    if (!mapname || !mapname[0])
        return;

    jb_get_gamedir(gamedir, sizeof(gamedir));
    Com_sprintf(path, sizeof(path), "%s/tricks/%s.jbt", gamedir, mapname);
    f = fopen(path, "r");
    if (!f)
        return;

    while (fgets(line, sizeof(line), f))
    {
        char stype_s[32], near_s[32];
        float rx, ry, rz, tx, ty, tz, ax, ay, az, lx, ly, lz;
        float lyaw, lspd, lvz;
        int cnt;
        jb_trick_meta_t meta;
        vec3_t v_runup, v_toff, v_apex, v_land;
        int takeoff_node, land_node, air_node = -1, runup_node = -1;
        qboolean need_air = false;
        char *pipe_p;

        if (line[0] == '#' || line[0] == '\r' || line[0] == '\n')
            continue;
        if (strncmp(line, "trick ", 6) != 0)
            continue;

        if (sscanf(line + 6,
                   "%31s %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %d %31s",
                   stype_s,
                   &rx, &ry, &rz, &tx, &ty, &tz, &ax, &ay, &az, &lx, &ly, &lz,
                   &lyaw, &lspd, &lvz, &cnt, near_s) < 18)
            continue;

        memset(&meta, 0, sizeof(meta));
        if (!Q_stricmp(stype_s, "ramp"))
            meta.subtype = JB_TRICK_RAMP;
        else if (!Q_stricmp(stype_s, "curved_ramp"))
            meta.subtype = JB_TRICK_CURVED_RAMP;
        else if (!Q_stricmp(stype_s, "double"))
            meta.subtype = JB_TRICK_DOUBLE;
        else if (!Q_stricmp(stype_s, "strafe"))
            meta.subtype = JB_TRICK_STRAFE;
        else
            continue;

        VectorSet(v_runup, rx, ry, rz);
        VectorSet(v_toff,  tx, ty, tz);
        VectorSet(v_apex,  ax, ay, az);
        VectorSet(v_land,  lx, ly, lz);

        /* Validate against live BSP geometry (ignore stale hints if map was edited) */
        if (!jb_jbt_validate_ground(v_toff, v_toff, 0.45f))
            continue;
        if (!jb_jbt_validate_ground(v_land, v_land, 0.62f))
            continue;
        if (jb_dist3d(v_toff, v_land) < 36.0f || jb_dist3d(v_toff, v_land) > 640.0f)
            continue;
        /* Never load ordinary walkable stairs/ramps/floors as JB_EDGE_TRICK! Only genuine unwalkable shortcuts! */
        if (JB_NavCanWalkDirect(NULL, v_toff, v_land) || jb_can_walk_stairs_between(v_toff, v_land, NULL))
            continue;
        /* Require substantial shortcut height for non-strategic tricks so compact maps (e.g. team_stack)
         * don't detour onto tiny 45u tommy/shotgun crate hops right next to normal ramps! */
        if (Q_stricmp(near_s, "hmg") != 0 && Q_stricmp(near_s, "cooling") != 0 &&
            Q_stricmp(near_s, "armor") != 0 && Q_stricmp(near_s, "safebag") != 0)
        {
            float dz_t = v_land[2] - v_toff[2];
            if (meta.subtype == JB_TRICK_CURVED_RAMP && dz_t < 52.0f)
                continue;
            if ((meta.subtype == JB_TRICK_RAMP || meta.subtype == JB_TRICK_DOUBLE) && dz_t < 58.0f)
                continue;
        }
        /* Flat strafe-jump hints must actually bridge a real gap/drop underneath AND stay within
         * Quake 2 single-jump ballistic range (rejects multi-hop rooftop crossings like kpdm5 368u awning!) */
        if (meta.subtype == JB_TRICK_STRAFE)
        {
            float d2d_s = jb_dist2d(v_toff, v_land);
            float dz_s = v_land[2] - v_toff[2];
            float vz_b = (lvz > 320.0f) ? 320.0f : ((lvz < 270.0f) ? 270.0f : lvz);
            float disc_b = vz_b * vz_b - 1600.0f * dz_s;
            float t_air_b = (disc_b > 0.0f) ? ((vz_b + sqrtf(disc_b)) / 800.0f) : 0.0f;
            float max_d2d_b = t_air_b * 340.0f + 24.0f;
            if (d2d_s > max_d2d_b)
                continue;
            if (dz_s < 22.0f)
            {
                vec3_t mid_p, mid_dn;
                trace_t gtr;
                float low_z = (v_toff[2] < v_land[2]) ? v_toff[2] : v_land[2];
                VectorScale(v_toff, 0.5f, mid_p);
                VectorMA(mid_p, 0.5f, v_land, mid_p);
                mid_p[2] += 12.0f;
                VectorCopy(mid_p, mid_dn);
                mid_dn[2] -= 72.0f;
                gtr = gi.trace(mid_p, vec3_origin, vec3_origin, mid_dn, NULL, MASK_SOLID);
                if (gtr.fraction < 1.0f && gtr.endpos[2] >= low_z - 36.0f)
                    continue;
            }
        }
        if (!jb_jbt_validate_ground(v_runup, v_runup, 0.45f))
        {
            /* Fallback: derive clean run-up 140u behind takeoff along -launch_yaw */
            float rad = lyaw * (JB_PI / 180.0f);
            vec3_t fb;
            VectorSet(fb, v_toff[0] - cosf(rad) * 140.0f, v_toff[1] - sinf(rad) * 140.0f, v_toff[2]);
            if (jb_jbt_validate_ground(fb, fb, 0.45f))
                VectorCopy(fb, v_runup);
            else
                VectorCopy(v_toff, v_runup);
        }

        VectorCopy(v_runup, meta.runup_pos);
        VectorCopy(v_toff,  meta.takeoff_pos);
        VectorCopy(v_apex,  meta.apex_pos);
        VectorCopy(v_land,  meta.landing_pos);
        meta.launch_yaw = JB_AngleMod(lyaw);
        meta.launch_speed = (lspd < 220.0f) ? 220.0f : ((lspd > 420.0f) ? 420.0f : lspd);
        meta.launch_vz = (lvz < 240.0f) ? 240.0f : ((lvz > 450.0f) ? 450.0f : lvz);
        meta.from_jbt = 1;

        pipe_p = strchr(line, '|');
        if (pipe_p)
        {
            char *tok = strtok(pipe_p + 1, " \t\r\n");
            while (tok && meta.num_performers < JB_MAX_TRICK_PERFORMERS)
            {
                if (tok[0] && strcmp(tok, "-") != 0)
                    jb_trick_add_performer_hash(&meta, JB_HashSlug(tok));
                tok = strtok(NULL, " \t\r\n");
            }
        }

        /* Create/reuse takeoff & landing nodes; funnel approach cleanly through runup_node -> takeoff_node
         * so bots arrive along launch_yaw at full sprint speed with ZERO 180-deg backup U-turns! */
        takeoff_node = JB_NavFindNearestNode(v_toff, 34.0f, true, NULL);
        if (takeoff_node < 0)
            takeoff_node = jb_nav_add_node(v_toff, JB_NODE_JUMP, JB_NF_VERIFIED);
        else if (jb_nav.nodes[takeoff_node].type == JB_NODE_WALK)
            jb_nav.nodes[takeoff_node].type = JB_NODE_JUMP;

        land_node = JB_NavFindNearestNode(v_land, 44.0f, true, NULL);
        if (land_node < 0)
            land_node = jb_nav_add_node(v_land, JB_NODE_WALK, JB_NF_VERIFIED);

        if (takeoff_node < 0 || land_node < 0 || takeoff_node == land_node)
            continue;

        if (jb_dist2d(v_runup, v_toff) >= 64.0f)
        {
            runup_node = JB_NavFindNearestNode(v_runup, 52.0f, true, NULL);
            if (runup_node < 0)
                runup_node = jb_nav_add_node(v_runup, JB_NODE_WALK, JB_NF_VERIFIED);
            if (runup_node >= 0 && runup_node != takeoff_node)
            {
                jb_nav_add_edge(runup_node, takeoff_node, JB_EDGE_WALK, false);
                jb_nav_add_edge(takeoff_node, runup_node, JB_EDGE_WALK, false);
                jb_jbt_stitch_ground_node(runup_node, true, false);
            }
        }
        if (runup_node < 0)
            jb_jbt_stitch_ground_node(takeoff_node, true, false);
        jb_jbt_stitch_ground_node(land_node, false, true);

        /* Use JB_NODE_AIR bend/step waypoint for curved ramps, double-jumps, or solid-blocked chords */
        if (meta.subtype == JB_TRICK_CURVED_RAMP || meta.subtype == JB_TRICK_DOUBLE)
        {
            need_air = true;
        }
        else
        {
            vec3_t a_c, b_c;
            trace_t ctr;
            VectorCopy(v_toff, a_c); a_c[2] += 20.0f;
            VectorCopy(v_land, b_c); b_c[2] += 20.0f;
            ctr = gi.trace(a_c, tv(-10.0f, -10.0f, -4.0f), tv(10.0f, 10.0f, 20.0f), b_c, NULL, MASK_SOLID);
            if (ctr.fraction < 1.0f)
                need_air = true;
        }

        if (need_air && jb_dist3d(v_apex, v_toff) >= 24.0f && jb_dist3d(v_apex, v_land) >= 24.0f)
        {
            air_node = jb_nav_find_nearest_ex(v_apex, 44.0f, false, NULL, true);
            if (air_node < 0)
                air_node = jb_nav_add_node(v_apex, JB_NODE_AIR, JB_NF_VERIFIED);
        }

        if (JB_NavAddTrickEdge(takeoff_node, air_node, land_node, &meta, true) >= 0)
            loaded++;
    }

    fclose(f);
    if (loaded > 0)
    {
        gi.dprintf("Joybots: loaded %d protected demo-seeded trick-jump hints from %s\n", loaded, path);
    }
}

/* Verify a ladder face is genuinely climbable from the outward_nrm side (not the back of a wall-mounted
 * ladder probed through a solid container/wall brush!). */
static qboolean jb_ladder_face_open(const vec3_t face_p, const vec3_t outward_nrm)
{
    vec3_t nrm, s, e;
    trace_t tr;

    if (!gi.trace || !gi.pointcontents)
        return true;
    VectorCopy(outward_nrm, nrm);
    nrm[2] = 0.0f;
    if (VectorLength(nrm) < 0.2f)
        return false;
    VectorNormalize(nrm);

    VectorSet(s, face_p[0] + nrm[0] * 17.0f, face_p[1] + nrm[1] * 17.0f, face_p[2]);
    if (gi.pointcontents(s) & CONTENTS_SOLID)
        return false;
    VectorSet(e, face_p[0] - nrm[0] * 8.0f, face_p[1] - nrm[1] * 8.0f, face_p[2]);
    tr = gi.trace(s, vec3_origin, vec3_origin, e, NULL, MASK_SOLID | CONTENTS_LADDER);
    if (tr.startsolid || tr.fraction >= 1.0f || !(tr.contents & CONTENTS_LADDER))
        return false;
    return true;
}

static qboolean jb_water_register_ladder_exit(const vec3_t hit_p, const vec3_t outward_nrm, int *out_added_nodes_edges)
{
    vec3_t nrm, tang, face_c, p_front, p_app, p_ent, p_top, p_dry;
    float t_min = 0.0f, t_max = 0.0f, t_mid, half_w, t;
    float z_bot, z_top, sz, wz = 0.0f;
    int ei, na, nb, nt, nd, ni;
    qboolean is_opaque = false;
    jb_water_exit_t *ex;

    if (jb_nav.num_water_exits >= JB_MAX_WATER_EXITS)
        return false;

    VectorCopy(outward_nrm, nrm);
    nrm[2] = 0.0f;
    if (VectorLength(nrm) < 0.2f)
        return false;
    VectorNormalize(nrm);
    VectorSet(tang, -nrm[1], nrm[0], 0.0f);

    /* Measure exact horizontal ladder span [t_min, t_max] with zero-width rays so recessed alcoves
     * (like team_green_river's 44u-wide, 5u-recessed canal ladders!) are centered to sub-unit precision! */
    for (t = 2.0f; t <= 64.0f; t += 2.0f)
    {
        vec3_t s, e;
        trace_t tr;
        VectorSet(s, hit_p[0] + tang[0] * t + nrm[0] * 24.0f,
                     hit_p[1] + tang[1] * t + nrm[1] * 24.0f, hit_p[2]);
        VectorSet(e, hit_p[0] + tang[0] * t - nrm[0] * 12.0f,
                     hit_p[1] + tang[1] * t - nrm[1] * 12.0f, hit_p[2]);
        tr = gi.trace(s, vec3_origin, vec3_origin, e, NULL, CONTENTS_LADDER);
        if (tr.fraction < 1.0f && (tr.contents & CONTENTS_LADDER))
            t_max = t;
        else
            break;
    }
    for (t = -2.0f; t >= -64.0f; t -= 2.0f)
    {
        vec3_t s, e;
        trace_t tr;
        VectorSet(s, hit_p[0] + tang[0] * t + nrm[0] * 24.0f,
                     hit_p[1] + tang[1] * t + nrm[1] * 24.0f, hit_p[2]);
        VectorSet(e, hit_p[0] + tang[0] * t - nrm[0] * 12.0f,
                     hit_p[1] + tang[1] * t - nrm[1] * 12.0f, hit_p[2]);
        tr = gi.trace(s, vec3_origin, vec3_origin, e, NULL, CONTENTS_LADDER);
        if (tr.fraction < 1.0f && (tr.contents & CONTENTS_LADDER))
            t_min = t;
        else
            break;
    }

    t_mid = 0.5f * (t_min + t_max);
    if ((t_max - t_min) < 18.0f)
        return false; /* Reject 8..12u thin ladder brush side-edges; only register true >=20u rung faces! */
    half_w = 0.5f * (t_max - t_min);

    /* Snap face_c onto the exact front face of the centered ladder brush */
    {
        vec3_t s, e;
        trace_t tr;
        VectorSet(s, hit_p[0] + tang[0] * t_mid + nrm[0] * 28.0f,
                     hit_p[1] + tang[1] * t_mid + nrm[1] * 28.0f, hit_p[2]);
        VectorSet(e, hit_p[0] + tang[0] * t_mid - nrm[0] * 14.0f,
                     hit_p[1] + tang[1] * t_mid - nrm[1] * 14.0f, hit_p[2]);
        tr = gi.trace(s, vec3_origin, vec3_origin, e, NULL, MASK_SOLID | CONTENTS_LADDER);
        if (tr.startsolid || tr.fraction >= 1.0f || !(tr.contents & CONTENTS_LADDER))
            return false;
        VectorCopy(tr.endpos, face_c);
    }
    if (!jb_ladder_face_open(face_c, nrm))
        return false;

    /* Deduplicate against already registered water-ladder exits */
    for (ei = 0; ei < jb_nav.num_water_exits; ei++)
    {
        if (jb_nav.water_exits[ei].is_ladder &&
            jb_dist2d(jb_nav.water_exits[ei].entry_pos, face_c) < 56.0f)
            return false;
    }

    /* Measure full vertical rung span [z_bot, z_top] along centerline */
    z_bot = face_c[2];
    for (sz = face_c[2] - 8.0f; sz >= face_c[2] - 260.0f; sz -= 8.0f)
    {
        trace_t lt = gi.trace(tv(face_c[0] + nrm[0] * 20.0f, face_c[1] + nrm[1] * 20.0f, sz),
                              vec3_origin, vec3_origin,
                              tv(face_c[0] - nrm[0] * 10.0f, face_c[1] - nrm[1] * 10.0f, sz),
                              NULL, CONTENTS_LADDER);
        if (lt.startsolid || lt.fraction < 1.0f) z_bot = sz;
        else break;
    }
    z_top = face_c[2];
    for (sz = face_c[2] + 8.0f; sz <= face_c[2] + 320.0f; sz += 8.0f)
    {
        trace_t lt = gi.trace(tv(face_c[0] + nrm[0] * 20.0f, face_c[1] + nrm[1] * 20.0f, sz),
                              vec3_origin, vec3_origin,
                              tv(face_c[0] - nrm[0] * 10.0f, face_c[1] - nrm[1] * 10.0f, sz),
                              NULL, CONTENTS_LADDER);
        if (lt.startsolid || lt.fraction < 1.0f) z_top = sz;
        else break;
    }
    if ((z_top - z_bot) < 40.0f)
        return false;

    /* Confirm deep/swimming water exists directly in front of this ladder and ladder climbs above water surface
     * (never register a normal dry/puddle ladder standing in <=22u ankle-deep water as a canal rescue exit!) */
    VectorSet(p_front, face_c[0] + nrm[0] * 38.0f, face_c[1] + nrm[1] * 38.0f, z_bot + 16.0f);
    if (!jb_water_find_surface_z(p_front, &wz))
    {
        p_front[2] = face_c[2];
        if (!jb_water_find_surface_z(p_front, &wz))
            return false;
    }
    if (JB_NavPointWaterIsShallow(p_front, NULL, NULL))
        return false;
    if (z_top < wz + 16.0f)
        return false;

    is_opaque = JB_NavPointWaterOpaque(tv(p_front[0], p_front[1], wz - 8.0f), NULL);
    if (is_opaque)
        jb_nav.has_opaque_water = true;

    /* Compute exact centered approach, rung-entry, top-lip, and dry-bank positions */
    VectorSet(p_app, face_c[0] + nrm[0] * 38.0f, face_c[1] + nrm[1] * 38.0f, wz - 10.0f);
    VectorSet(p_ent, face_c[0] + nrm[0] * 17.0f, face_c[1] + nrm[1] * 17.0f, wz - 10.0f);
    VectorSet(p_top, face_c[0] + nrm[0] * 17.0f, face_c[1] + nrm[1] * 17.0f, z_top + 6.0f);
    VectorSet(p_dry, face_c[0] - nrm[0] * 32.0f, face_c[1] - nrm[1] * 32.0f, z_top + 24.0f);

    /* Snap dry bank Z to actual solid standing floor */
    {
        trace_t ftr = gi.trace(tv(p_dry[0], p_dry[1], z_top + 36.0f), vec3_origin, vec3_origin,
                               tv(p_dry[0], p_dry[1], z_top - 48.0f), NULL, MASK_SOLID | MASK_WATER);
        if (!ftr.startsolid && ftr.fraction < 1.0f && !(ftr.contents & MASK_WATER))
            p_dry[2] = ftr.endpos[2] + 24.0f;
    }

    /* Sanitize stale off-center .jbk JB_NODE_LADDER nodes near this alcove (e.g. team_green_river N461/N481/N418!) */
    for (ni = 0; ni < jb_nav.num_nodes; ni++)
    {
        if (jb_nav.nodes[ni].type != JB_NODE_LADDER)
            continue;
        if (jb_nav.nodes[ni].origin[2] < z_bot - 28.0f || jb_nav.nodes[ni].origin[2] > z_top + 28.0f)
            continue;
        if (jb_dist2d(jb_nav.nodes[ni].origin, face_c) < 58.0f)
        {
            vec3_t diff, snapped;
            float lat, fr;
            VectorSubtract(jb_nav.nodes[ni].origin, face_c, diff);
            lat = diff[0] * tang[0] + diff[1] * tang[1];
            fr  = diff[0] * nrm[0]  + diff[1] * nrm[1];
            if (fr >= 0.0f && (fabsf(lat) > 3.5f || fr < 15.0f || fr > 22.0f))
            {
                VectorSet(snapped, face_c[0] + nrm[0] * 17.0f, face_c[1] + nrm[1] * 17.0f, jb_nav.nodes[ni].origin[2]);
                if (!(gi.pointcontents(snapped) & CONTENTS_SOLID) &&
                    gi.trace(jb_nav.nodes[ni].origin, vec3_origin, vec3_origin, snapped, NULL, MASK_SOLID).fraction >= 0.99f)
                {
                    VectorCopy(snapped, jb_nav.nodes[ni].origin);
                    jb_nav.dirty = true;
                }
            }
        }
    }

    /* Create/link centered graph nodes: approach (WATER) -> entry (LADDER) -> top (LADDER) -> dry (WALK) */
    na = JB_NavFindNearestNode(p_app, 32.0f, false, NULL);
    if (na < 0 || jb_nav.nodes[na].type == JB_NODE_LADDER)
        na = jb_nav_add_node(p_app, JB_NODE_WATER, JB_NF_VERIFIED);

    nb = -1;
    for (ni = 0; ni < jb_nav.num_nodes; ni++)
    {
        if (jb_nav.nodes[ni].type == JB_NODE_LADDER &&
            jb_dist2d(jb_nav.nodes[ni].origin, p_ent) < 12.0f &&
            fabsf(jb_nav.nodes[ni].origin[2] - p_ent[2]) < 28.0f)
        {
            nb = ni;
            break;
        }
    }
    if (nb < 0) nb = jb_nav_add_node(p_ent, JB_NODE_LADDER, JB_NF_VERIFIED);

    nt = -1;
    for (ni = 0; ni < jb_nav.num_nodes; ni++)
    {
        if (jb_nav.nodes[ni].type == JB_NODE_LADDER &&
            jb_dist2d(jb_nav.nodes[ni].origin, p_top) < 14.0f &&
            fabsf(jb_nav.nodes[ni].origin[2] - p_top[2]) < 32.0f)
        {
            nt = ni;
            break;
        }
    }
    if (nt < 0) nt = jb_nav_add_node(p_top, JB_NODE_LADDER, JB_NF_VERIFIED);

    nd = JB_NavFindNearestNode(p_dry, 40.0f, true, NULL);
    if (nd < 0 || jb_nav.nodes[nd].type == JB_NODE_LADDER || JB_NavNodeIsWater(nd))
        nd = jb_nav_add_node(p_dry, JB_NODE_WALK, JB_NF_VERIFIED);

    if (na >= 0 && nb >= 0 && nt >= 0 && nd >= 0)
    {
        int w_st = 0, d_st = 0;
        jb_nav_add_edge(na, nb, JB_EDGE_WALK, false);
        jb_nav_add_edge(nb, nt, JB_EDGE_LADDER, false);
        jb_nav_add_edge(nt, nd, JB_EDGE_LADDER, false);
        if (out_added_nodes_edges)
            *out_added_nodes_edges += 3;

        /* Stitch water approach node to nearby water nodes and dry landing to nearby dry bank nodes */
        for (ni = 0; ni < jb_nav.num_nodes; ni++)
        {
            if (ni == na || ni == nb || ni == nt || ni == nd || jb_nav.nodes[ni].type == JB_NODE_AIR)
                continue;
            if (w_st < 6 && JB_NavNodeIsWater(ni) && jb_nav.nodes[ni].type != JB_NODE_LADDER &&
                jb_dist2d(jb_nav.nodes[ni].origin, p_app) < 340.0f)
            {
                trace_t str = gi.trace(tv(jb_nav.nodes[ni].origin[0], jb_nav.nodes[ni].origin[1], wz - 12.0f),
                                       tv(-10.0f, -10.0f, -8.0f), tv(10.0f, 10.0f, 8.0f),
                                       p_app, NULL, MASK_SOLID);
                if (!str.startsolid && str.fraction >= 0.94f)
                {
                    jb_nav_add_edge(ni, na, JB_EDGE_WALK, false);
                    w_st++;
                }
            }
            if (d_st < 5 && !JB_NavNodeIsWater(ni) && jb_nav.nodes[ni].type != JB_NODE_LADDER &&
                jb_dist2d(jb_nav.nodes[ni].origin, p_dry) < 340.0f &&
                fabsf(jb_nav.nodes[ni].origin[2] - p_dry[2]) <= 40.0f &&
                jb_skeleton_edge_clear(p_dry, jb_nav.nodes[ni].origin))
            {
                jb_nav_add_edge(nd, ni, JB_EDGE_WALK, false);
                jb_nav_add_edge(ni, nd, JB_EDGE_WALK, false);
                d_st++;
            }
        }
    }

    ex = &jb_nav.water_exits[jb_nav.num_water_exits++];
    memset(ex, 0, sizeof(*ex));
    ex->is_ladder = true;
    ex->is_opaque = is_opaque;
    VectorCopy(p_app, ex->approach_pos);
    VectorCopy(p_ent, ex->entry_pos);
    VectorCopy(p_top, ex->top_pos);
    VectorCopy(p_dry, ex->dry_pos);
    VectorSet(ex->inward_dir, -nrm[0], -nrm[1], 0.0f);
    ex->water_z = wz;
    ex->half_width = half_w;
    ex->entry_node = nb;
    ex->dry_node = nd;
    return true;
}

/* Auto-sanitize stale .jbk water/ladder edges, detect opaque water, center canal ladders, and
 * register all BSP-verified water exits (both ladders and water-jumpable low banks/crates) on every map load! */
static void jb_nav_bridge_water_exits(void)
{
    static const float dirs8[8][2] = {
        { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 },
        { 0.707f, 0.707f }, { -0.707f, 0.707f }, { 0.707f, -0.707f }, { -0.707f, -0.707f }
    };
    int i, j, k, added_exits = 0, added_swim = 0, pruned_bad = 0, lad_exits = 0;

    jb_nav.has_opaque_water = false;
    jb_nav.num_water_exits = 0;

    if (!jb_nav.nodes || jb_nav.num_nodes <= 1)
        return;

    /* Pass 0: Refresh runtime node_in_water[] flags (ONLY deep/swimming water >22u depth — never shallow
     * ankle-deep walkable/shootable courtyards/aqueducts or dry pads surrounded by shallow water!) and
     * detect whether map has genuinely opaque deep water surfaces. */
    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        qboolean in_w = (jb_nav.nodes[i].type == JB_NODE_WATER &&
                         !JB_NavPointWaterIsShallow(jb_nav.nodes[i].origin, NULL, NULL)) ? true : false;
        if (!in_w && jb_nav.nodes[i].type != JB_NODE_LADDER && gi.pointcontents)
        {
            vec3_t p_low;
            VectorCopy(jb_nav.nodes[i].origin, p_low);
            p_low[2] -= 26.0f;
            if ((gi.pointcontents(jb_nav.nodes[i].origin) & MASK_WATER) ||
                (gi.pointcontents(p_low) & MASK_WATER))
            {
                if (!JB_NavPointWaterIsShallow(jb_nav.nodes[i].origin, NULL, NULL))
                    in_w = true;
            }
            else if (gi.trace)
            {
                vec3_t dn_end;
                trace_t tr_dn;
                VectorSet(dn_end, jb_nav.nodes[i].origin[0], jb_nav.nodes[i].origin[1], jb_nav.nodes[i].origin[2] - 160.0f);
                tr_dn = gi.trace(jb_nav.nodes[i].origin, vec3_origin, vec3_origin, dn_end, NULL, MASK_SOLID | MASK_WATER);
                if ((tr_dn.contents & MASK_WATER) || (gi.pointcontents(tr_dn.endpos) & MASK_WATER))
                {
                    if (!JB_NavPointWaterIsShallow(tr_dn.endpos, NULL, NULL))
                        in_w = true;
                }
                else if (!tr_dn.startsolid && tr_dn.fraction < 1.0f)
                {
                    /* Check for tiny low mid-river island surrounded on >=3 of 4 sides by DEEP water (e.g. team_green_river GL island) */
                    int sdir, wet_sides = 0;
                    for (sdir = 0; sdir < 4; sdir++)
                    {
                        vec3_t ss, se;
                        trace_t str;
                        VectorSet(ss, jb_nav.nodes[i].origin[0] + dirs8[sdir][0] * 56.0f,
                                      jb_nav.nodes[i].origin[1] + dirs8[sdir][1] * 56.0f,
                                      jb_nav.nodes[i].origin[2] + 8.0f);
                        VectorSet(se, ss[0], ss[1], tr_dn.endpos[2] - 28.0f);
                        str = gi.trace(ss, vec3_origin, vec3_origin, se, NULL, MASK_SOLID | MASK_WATER);
                        if (((str.contents & MASK_WATER) || (gi.pointcontents(str.endpos) & MASK_WATER)) &&
                            !JB_NavPointWaterIsShallow(str.endpos, NULL, NULL))
                            wet_sides++;
                    }
                    if (wet_sides >= 3)
                        in_w = true;
                }
            }
        }
        if (jb_nav.node_in_water)
            jb_nav.node_in_water[i] = in_w ? 1 : 0;
        if (in_w && !jb_nav.has_opaque_water && JB_NavPointWaterOpaque(jb_nav.nodes[i].origin, NULL))
            jb_nav.has_opaque_water = true;
    }

    /* Pass 1: Prune stale impossible Water -> High-Dry edges loaded from older .jbk files
     * (e.g. team_combat.jbk z=-46 -> z=+24 cliffs that PM_CheckSpecialMovement can never vault!) */
    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        int ei;
        if (!JB_NavNodeIsWater(i) || jb_nav.nodes[i].type == JB_NODE_LADDER)
            continue;
        for (ei = 0; ei < jb_nav.nodes[i].num_edges; ei++)
        {
            jb_edge_t *e = &jb_nav.nodes[i].edges[ei];
            int to = e->to;
            if (to < 0 || to >= jb_nav.num_nodes)
                continue;
            if (e->move_type == JB_EDGE_TELEPORT || (e->flags & JB_EF_PROTECTED))
                continue;
            if (JB_NavNodeIsWater(to) || jb_nav.nodes[to].type == JB_NODE_LADDER || jb_nav.nodes[to].type == JB_NODE_AIR)
                continue;
            if (jb_nav.nodes[to].origin[2] > jb_nav.nodes[i].origin[2] + 18.0f &&
                !JB_NavCanWaterJumpBetween(jb_nav.nodes[i].origin, jb_nav.nodes[to].origin, 220.0f))
            {
                jb_nav.nodes[i].edges[ei] = jb_nav.nodes[i].edges[jb_nav.nodes[i].num_edges - 1];
                jb_nav.nodes[i].num_edges--;
                ei--;
                pruned_bad++;
            }
        }
    }

    /* Pass 2: Discover & geometrically center ALL water-touching ladders (e.g. team_green_river's 4 recessed ladders!) */
    {
        int orig_n = jb_nav.num_nodes;
        for (i = 0; i < orig_n && jb_nav.num_water_exits < JB_MAX_WATER_EXITS; i++)
        {
            if (jb_nav.nodes[i].type == JB_NODE_LADDER)
            {
                /* Probe from all 4 cardinal sides toward this ladder node to find exact rung face */
                int d;
                for (d = 0; d < 4; d++)
                {
                    vec3_t s, e;
                    trace_t tr;
                    VectorSet(s, jb_nav.nodes[i].origin[0] + dirs8[d][0] * 32.0f,
                                 jb_nav.nodes[i].origin[1] + dirs8[d][1] * 32.0f,
                                 jb_nav.nodes[i].origin[2]);
                    VectorSet(e, jb_nav.nodes[i].origin[0] - dirs8[d][0] * 36.0f,
                                 jb_nav.nodes[i].origin[1] - dirs8[d][1] * 36.0f,
                                 jb_nav.nodes[i].origin[2]);
                    tr = gi.trace(s, vec3_origin, vec3_origin, e, NULL, CONTENTS_LADDER);
                    if (!tr.startsolid && tr.fraction < 1.0f && (tr.contents & CONTENTS_LADDER))
                    {
                        vec3_t nrm;
                        VectorCopy(tr.plane.normal, nrm);
                        nrm[2] = 0.0f;
                        if (VectorLength(nrm) < 0.2f)
                            VectorSet(nrm, dirs8[d][0], dirs8[d][1], 0.0f);
                        if (jb_water_register_ladder_exit(tr.endpos, nrm, &added_exits))
                            lad_exits++;
                    }
                }
            }
            else if (JB_NavNodeIsWater(i))
            {
                /* Radial sweep from water surface near water node to find even un-noded canal ladders */
                float wz = jb_nav.nodes[i].origin[2];
                int d;
                jb_water_find_surface_z(jb_nav.nodes[i].origin, &wz);
                for (d = 0; d < 8; d++)
                {
                    vec3_t s, e, hit_p, nrm;
                    trace_t tr, sol;
                    VectorSet(s, jb_nav.nodes[i].origin[0], jb_nav.nodes[i].origin[1], wz - 12.0f);
                    VectorSet(e, s[0] + dirs8[d][0] * 260.0f, s[1] + dirs8[d][1] * 260.0f, s[2]);
                    tr = gi.trace(s, tv(-12.0f, -12.0f, -8.0f), tv(12.0f, 12.0f, 8.0f), e, NULL, CONTENTS_LADDER);
                    if (tr.startsolid || tr.fraction >= 1.0f || !(tr.contents & CONTENTS_LADDER))
                        continue;
                    VectorSet(hit_p, tr.endpos[0] + dirs8[d][0] * 12.0f,
                                     tr.endpos[1] + dirs8[d][1] * 12.0f, tr.endpos[2]);
                    sol = gi.trace(s, vec3_origin, vec3_origin, hit_p, NULL, MASK_SOLID);
                    if (sol.fraction < 0.96f && !(sol.contents & CONTENTS_LADDER))
                        continue;
                    VectorCopy(tr.plane.normal, nrm);
                    nrm[2] = 0.0f;
                    if (VectorLength(nrm) < 0.2f)
                        VectorSet(nrm, -dirs8[d][0], -dirs8[d][1], 0.0f);
                    if (!jb_ladder_face_open(hit_p, nrm))
                        continue;
                    if (jb_water_register_ladder_exit(hit_p, nrm, &added_exits))
                        lad_exits++;
                }
            }
        }
    }

    /* Pass 2b: Stitch verified underwater trigger_push geysers (e.g. team_stackedwater twin pressurized
     * geysers launching from undercroft pool straight onto Central Deck!) to nearby deep-water & dry nodes
     * and register them in jb_nav.water_exits[] so swimmers escape rapidly via geysers! */
    {
        int pi, ni;
        for (pi = 0; pi < jb_nav.num_push_pads && jb_nav.num_water_exits < JB_MAX_WATER_EXITS; pi++)
        {
            int pn = jb_nav.push_pads[pi].pad_node;
            int ln = jb_nav.push_pads[pi].land_node;
            float wz = 0.0f;
            int w_st = 0, d_st = 0;
            jb_water_exit_t *ex;

            if (jb_nav.push_pads[pi].is_hazard || jb_nav.push_pads[pi].is_relay)
                continue;
            if (pn < 0 || pn >= jb_nav.num_nodes || ln < 0 || ln >= jb_nav.num_nodes)
                continue;
            if (!JB_NavNodeIsWater(pn) || JB_NavNodeIsWater(ln))
                continue;
            if (!jb_water_find_surface_z(jb_nav.nodes[pn].origin, &wz))
                wz = jb_nav.nodes[pn].origin[2] + 12.0f;

            /* Stitch geyser entry into deep-water pool & geyser landing into upper deck nodes */
            for (ni = 0; ni < jb_nav.num_nodes; ni++)
            {
                if (ni == pn || ni == ln || jb_nav.nodes[ni].type == JB_NODE_AIR)
                    continue;
                if (w_st < 8 && JB_NavNodeIsWater(ni) && jb_nav.nodes[ni].type != JB_NODE_LADDER &&
                    jb_dist2d(jb_nav.nodes[ni].origin, jb_nav.nodes[pn].origin) < 480.0f)
                {
                    trace_t str = gi.trace(jb_nav.nodes[ni].origin, tv(-10, -10, -8), tv(10, 10, 8),
                                           jb_nav.nodes[pn].origin, jb_nav.push_pads[pi].ent, MASK_SOLID);
                    if (!str.startsolid && str.fraction >= 0.94f)
                    {
                        jb_nav_add_edge(ni, pn, JB_EDGE_WALK, false);
                        added_exits++;
                        w_st++;
                    }
                }
                if (d_st < 6 && !JB_NavNodeIsWater(ni) && jb_nav.nodes[ni].type != JB_NODE_LADDER &&
                    jb_dist2d(jb_nav.nodes[ni].origin, jb_nav.nodes[ln].origin) < 380.0f &&
                    fabsf(jb_nav.nodes[ni].origin[2] - jb_nav.nodes[ln].origin[2]) <= 48.0f &&
                    jb_skeleton_edge_clear(jb_nav.nodes[ln].origin, jb_nav.nodes[ni].origin))
                {
                    jb_nav_add_edge(ln, ni, JB_EDGE_WALK, false);
                    jb_nav_add_edge(ni, ln, JB_EDGE_WALK, false);
                    added_exits += 2;
                    d_st++;
                }
            }

            ex = &jb_nav.water_exits[jb_nav.num_water_exits++];
            memset(ex, 0, sizeof(*ex));
            ex->is_ladder = false;
            ex->is_push_pad = true;
            ex->is_opaque = JB_NavPointWaterOpaque(jb_nav.nodes[pn].origin, NULL);
            VectorCopy(jb_nav.nodes[pn].origin, ex->approach_pos);
            VectorCopy(jb_nav.nodes[pn].origin, ex->entry_pos);
            VectorCopy(jb_nav.nodes[ln].origin, ex->top_pos);
            VectorCopy(jb_nav.nodes[ln].origin, ex->dry_pos);
            VectorSubtract(jb_nav.nodes[ln].origin, jb_nav.nodes[pn].origin, ex->inward_dir);
            ex->inward_dir[2] = 0.0f;
            if (VectorLength(ex->inward_dir) > 1.0f)
                VectorNormalize(ex->inward_dir);
            else
                VectorSet(ex->inward_dir, 1.0f, 0.0f, 0.0f);
            ex->water_z = wz;
            ex->half_width = 24.0f;
            ex->entry_node = pn;
            ex->dry_node = ln;
        }
    }

    /* Rebuild spatial grid in case Pass 2 snapped any off-center .jbk ladder nodes */
    jb_grid_rebuild();

    /* Pass 2c: Day-0 un-noded deep-pool rim discovery (e.g. moonpool basins / submerged pool stairs
     * bordered by dry pads or shallow ankle-deep courtyards with no entities placed inside the deep pool!).
     * Seeds verified JB_NODE_WATER rim nodes so Pass 3 registers unobstructed walk-out/swim-out exits
     * instead of forcing swimmers toward walls or behind-glass interior geysers! */
    {
        int orig_n = jb_nav.num_nodes;
        int added_rim = 0;
        for (j = 0; j < orig_n && added_rim < 12 && jb_nav.num_nodes < jb_nav.cap_nodes - 16; j++)
        {
            int d, ri;
            static const float rim_dists[2] = { 80.0f, 128.0f };
            if (JB_NavNodeIsWater(j) || jb_nav.nodes[j].type == JB_NODE_AIR ||
                jb_nav.nodes[j].type == JB_NODE_LADDER)
                continue;
            for (d = 0; d < 4 && added_rim < 12; d++)
            {
                for (ri = 0; ri < 2 && added_rim < 12; ri++)
                {
                    vec3_t hs, he, dn_e, wpt;
                    trace_t htr, dtr;
                    float wz = 0.0f;
                    int ni, dup_w = 0;

                    VectorSet(hs, jb_nav.nodes[j].origin[0], jb_nav.nodes[j].origin[1], jb_nav.nodes[j].origin[2] + 12.0f);
                    VectorSet(he, hs[0] + dirs8[d][0] * rim_dists[ri], hs[1] + dirs8[d][1] * rim_dists[ri], hs[2]);
                    htr = gi.trace(hs, tv(-8.0f, -8.0f, -4.0f), tv(8.0f, 8.0f, 12.0f), he, NULL, MASK_SOLID);
                    if (htr.startsolid || htr.fraction < 0.96f)
                        continue;

                    VectorSet(dn_e, he[0], he[1], he[2] - 144.0f);
                    dtr = gi.trace(he, vec3_origin, vec3_origin, dn_e, NULL, MASK_SOLID | MASK_WATER);
                    if (dtr.startsolid || dtr.fraction >= 1.0f ||
                        (dtr.contents & (CONTENTS_LAVA | CONTENTS_SLIME)) ||
                        !((dtr.contents & MASK_WATER) || (gi.pointcontents(dtr.endpos) & MASK_WATER)))
                        continue;
                    if (JB_NavPointWaterIsShallow(dtr.endpos, &wz, NULL))
                        continue;
                    if (!jb_water_find_surface_z(dtr.endpos, &wz))
                        wz = dtr.endpos[2];
                    VectorSet(wpt, he[0], he[1], wz - 12.0f);
                    if (!JB_NavCanWaterJumpBetween(wpt, jb_nav.nodes[j].origin, 160.0f))
                        continue;

                    for (ni = 0; ni < jb_nav.num_nodes; ni++)
                    {
                        if (JB_NavNodeIsWater(ni) && jb_nav.nodes[ni].type != JB_NODE_LADDER &&
                            fabsf(jb_nav.nodes[ni].origin[2] - wpt[2]) < 40.0f &&
                            jb_dist2d(jb_nav.nodes[ni].origin, wpt) < 140.0f)
                        {
                            dup_w = 1;
                            break;
                        }
                    }
                    if (!dup_w)
                    {
                        int nw = jb_nav_add_node(wpt, JB_NODE_WATER, JB_NF_VERIFIED);
                        if (nw >= 0)
                        {
                            if (jb_nav.node_in_water && nw < jb_nav.cap_nodes)
                                jb_nav.node_in_water[nw] = 1;
                            added_rim++;
                            added_exits++;
                        }
                    }
                    break;
                }
            }
        }
        if (added_rim > 0)
            jb_grid_rebuild();
    }

    /* Pass 3: Bridge verified water-jump bank/crate & shallow-shelf exits (team_combat, team_stackedwater, etc.) */
    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        qboolean is_water = JB_NavNodeIsWater(i);
        int best_dry[2] = { -1, -1 };
        float best_d[2] = { 215.0f, 215.0f };
        int ei;

        if (!is_water || jb_nav.nodes[i].type == JB_NODE_LADDER)
            continue;

        /* Find up to 2 nearest verified water-jumpable dry bank/crate nodes within 215u */
        for (j = 0; j < jb_nav.num_nodes; j++)
        {
            float d2d;
            if (j == i)
                continue;
            if (jb_nav.nodes[j].type == JB_NODE_AIR || jb_nav.nodes[j].type == JB_NODE_WATER ||
                jb_nav.nodes[j].type == JB_NODE_LADDER || JB_NavNodeIsWater(j))
                continue;
            d2d = jb_dist2d(jb_nav.nodes[i].origin, jb_nav.nodes[j].origin);
            if (d2d < 12.0f || d2d >= best_d[1])
                continue;
            if (!JB_NavCanWaterJumpBetween(jb_nav.nodes[i].origin, jb_nav.nodes[j].origin, 215.0f))
                continue;
            if (d2d < best_d[0])
            {
                best_d[1] = best_d[0];
                best_dry[1] = best_dry[0];
                best_d[0] = d2d;
                best_dry[0] = j;
            }
            else if (d2d < best_d[1])
            {
                best_d[1] = d2d;
                best_dry[1] = j;
            }
        }

        for (k = 0; k < 2; k++)
        {
            int dst = best_dry[k];
            qboolean exists = false;
            if (dst < 0)
                continue;
            for (ei = 0; ei < jb_nav.nodes[i].num_edges; ei++)
            {
                if (jb_nav.nodes[i].edges[ei].to == dst)
                {
                    exists = true;
                    break;
                }
            }
            if (!exists)
            {
                jb_nav_add_edge(i, dst, JB_EDGE_JUMP, false);
                added_exits++;
            }

            /* Register deduplicated bank/crate exit into runtime jb_nav.water_exits[]
             * Filter out isolated mid-river islands / dead-end wet ledges (e.g. team_green_river
             * GL island z=-37) that don't actually connect onward to dry land! */
            if (jb_nav.num_water_exits < JB_MAX_WATER_EXITS)
            {
                qboolean dup_ex = false;
                qboolean dry_continues = false;
                int xi, di;
                for (di = 0; di < jb_nav.nodes[dst].num_edges; di++)
                {
                    int nb2 = jb_nav.nodes[dst].edges[di].to;
                    if (nb2 >= 0 && nb2 < jb_nav.num_nodes && nb2 != i &&
                        !JB_NavNodeIsWater(nb2) && jb_nav.nodes[nb2].type != JB_NODE_AIR &&
                        jb_nav.nodes[dst].edges[di].move_type != JB_EDGE_JUMP &&
                        jb_nav.nodes[dst].edges[di].move_type != JB_EDGE_TRICK)
                    {
                        vec3_t mid_low;
                        mid_low[0] = 0.5f * (jb_nav.nodes[dst].origin[0] + jb_nav.nodes[nb2].origin[0]);
                        mid_low[1] = 0.5f * (jb_nav.nodes[dst].origin[1] + jb_nav.nodes[nb2].origin[1]);
                        mid_low[2] = 0.5f * (jb_nav.nodes[dst].origin[2] + jb_nav.nodes[nb2].origin[2]) - 40.0f;
                        if ((gi.pointcontents(mid_low) & MASK_WATER) &&
                            !JB_NavPointWaterIsShallow(mid_low, NULL, NULL))
                            continue;
                        if (jb_dist2d(jb_nav.nodes[dst].origin, jb_nav.nodes[nb2].origin) >= 100.0f)
                        {
                            dry_continues = true;
                            break;
                        }
                        {
                            int dj;
                            for (dj = 0; dj < jb_nav.nodes[nb2].num_edges; dj++)
                            {
                                int nb3 = jb_nav.nodes[nb2].edges[dj].to;
                                if (nb3 >= 0 && nb3 < jb_nav.num_nodes && nb3 != dst && nb3 != i &&
                                    !JB_NavNodeIsWater(nb3) && jb_nav.nodes[nb3].type != JB_NODE_AIR &&
                                    jb_dist2d(jb_nav.nodes[dst].origin, jb_nav.nodes[nb3].origin) >= 120.0f)
                                {
                                    dry_continues = true;
                                    break;
                                }
                            }
                        }
                        if (dry_continues)
                            break;
                    }
                }
                if (lad_exits > 0)
                {
                    float chk_wz = jb_nav.nodes[i].origin[2];
                    jb_water_find_surface_z(jb_nav.nodes[i].origin, &chk_wz);
                    if ((jb_nav.nodes[dst].origin[2] - chk_wz) < 30.0f)
                        dry_continues = false;
                }
                if (!dry_continues)
                    dup_ex = true;
                for (xi = 0; xi < jb_nav.num_water_exits && !dup_ex; xi++)
                {
                    if (!jb_nav.water_exits[xi].is_ladder &&
                        jb_dist2d(jb_nav.water_exits[xi].dry_pos, jb_nav.nodes[dst].origin) < 96.0f)
                    {
                        dup_ex = true;
                        break;
                    }
                }
                if (!dup_ex)
                {
                    float wz = jb_nav.nodes[i].origin[2];
                    vec3_t sa, sb, dir2d, in_dir, lip;
                    trace_t ltr;
                    qboolean opq;
                    jb_water_exit_t *ex;

                    jb_water_find_surface_z(jb_nav.nodes[i].origin, &wz);
                    opq = JB_NavPointWaterOpaque(jb_nav.nodes[i].origin, NULL);
                    if (opq)
                        jb_nav.has_opaque_water = true;

                    VectorSubtract(jb_nav.nodes[dst].origin, jb_nav.nodes[i].origin, dir2d);
                    dir2d[2] = 0.0f;
                    if (VectorLength(dir2d) > 1.0f)
                        VectorNormalize(dir2d);
                    else
                        VectorSet(dir2d, 1.0f, 0.0f, 0.0f);

                    VectorSet(sa, jb_nav.nodes[i].origin[0], jb_nav.nodes[i].origin[1], wz - 10.0f);
                    VectorSet(sb, jb_nav.nodes[dst].origin[0], jb_nav.nodes[dst].origin[1], wz - 10.0f);
                    ltr = gi.trace(sa, vec3_origin, vec3_origin, sb, NULL, MASK_SOLID);
                    if (ltr.fraction < 1.0f && VectorLength(ltr.plane.normal) > 0.5f && fabsf(ltr.plane.normal[2]) < 0.5f)
                    {
                        VectorSet(in_dir, -ltr.plane.normal[0], -ltr.plane.normal[1], 0.0f);
                        VectorNormalize(in_dir);
                        VectorCopy(ltr.endpos, lip);
                    }
                    else
                    {
                        VectorCopy(dir2d, in_dir);
                        VectorMA(jb_nav.nodes[dst].origin, -24.0f, in_dir, lip);
                        lip[2] = wz - 10.0f;
                    }

                    ex = &jb_nav.water_exits[jb_nav.num_water_exits++];
                    memset(ex, 0, sizeof(*ex));
                    ex->is_ladder = false;
                    ex->is_opaque = opq;
                    VectorSet(ex->approach_pos, lip[0] - in_dir[0] * 42.0f, lip[1] - in_dir[1] * 42.0f, wz - 8.0f);
                    VectorSet(ex->entry_pos,    lip[0] - in_dir[0] * 18.0f, lip[1] - in_dir[1] * 18.0f, wz - 8.0f);
                    VectorCopy(jb_nav.nodes[dst].origin, ex->top_pos);
                    VectorCopy(jb_nav.nodes[dst].origin, ex->dry_pos);
                    VectorCopy(in_dir, ex->inward_dir);
                    ex->water_z = wz;
                    ex->half_width = 32.0f;
                    ex->entry_node = i;
                    ex->dry_node = dst;
                }
            }
        }

        /* Ensure canal/basin water nodes connect cleanly to nearby open-water neighbors in all directions */
        if (jb_nav.nodes[i].num_edges < 4)
        {
            int linked = 0;
            for (j = 0; j < jb_nav.num_nodes && linked < 3; j++)
            {
                float d;
                qboolean exists = false;
                trace_t str;
                if (j == i)
                    continue;
                if (!JB_NavNodeIsWater(j))
                    continue;
                d = jb_dist2d(jb_nav.nodes[i].origin, jb_nav.nodes[j].origin);
                if (d < 24.0f || d > 280.0f)
                    continue;
                for (ei = 0; ei < jb_nav.nodes[i].num_edges; ei++)
                {
                    if (jb_nav.nodes[i].edges[ei].to == j)
                    {
                        exists = true;
                        break;
                    }
                }
                if (exists)
                    continue;
                str = gi.trace(jb_nav.nodes[i].origin, tv(-8.0f, -8.0f, -8.0f), tv(8.0f, 8.0f, 8.0f),
                               jb_nav.nodes[j].origin, NULL, MASK_SOLID);
                if (!str.startsolid && str.fraction >= 0.96f)
                {
                    jb_nav_add_edge(i, j, JB_EDGE_WALK, false);
                    jb_nav_add_edge(j, i, JB_EDGE_WALK, false);
                    added_swim++;
                    linked++;
                }
            }
        }
    }

    if (added_exits > 0 || added_swim > 0 || pruned_bad > 0 || lad_exits > 0)
    {
        jb_nav.dirty = true;
        gi.dprintf("Joybots: water nav ready for %s (%d exits [%d ladders], opaque=%d, +%d exit/+%d swim/-%d bad)\n",
                   jb_nav.mapname, jb_nav.num_water_exits, lad_exits,
                   jb_nav.has_opaque_water ? 1 : 0, added_exits, added_swim, pruned_bad);
    }
}

/* Pick the best verified water exit from current water position (favoring exits closer to goal_pos
 * and skipping recently tabooed exits). */
int JB_NavPickBestWaterExit(const edict_t *bot_ent, const jb_bot_t *b, const vec3_t goal_pos, qboolean require_opaque)
{
    int i, best = -1;
    float best_sc = 1e9f;
    float my_wz = 0.0f;
    qboolean have_wz;

    if (!bot_ent || jb_nav.num_water_exits <= 0)
        return -1;

    have_wz = jb_water_find_surface_z(bot_ent->s.origin, &my_wz);

    for (i = 0; i < jb_nav.num_water_exits; i++)
    {
        const jb_water_exit_t *ex = &jb_nav.water_exits[i];
        float d_me, d_goal = 0.0f, sc;

        if (require_opaque && !ex->is_opaque)
            continue;
        if (b && level.time < b->water_exit_taboo_until[i])
            continue;
        if (have_wz && fabsf(ex->water_z - my_wz) > 48.0f)
            continue;

        d_me = jb_dist2d(bot_ent->s.origin, ex->entry_pos);
        if (d_me > 1600.0f)
            continue;

        if (goal_pos)
            d_goal = jb_dist2d(ex->dry_pos, goal_pos);

        /* Primary: get out of water FAST (d_me); secondary: pick bank on the side toward macro goal */
        sc = d_me + d_goal * 0.25f;
        /* Strongly prefer an unobstructed swim lane over an exit hidden behind a solid/glass wall! */
        if (gi.trace)
        {
            vec3_t a, c;
            trace_t tr;
            VectorSet(a, bot_ent->s.origin[0], bot_ent->s.origin[1], have_wz ? (my_wz - 12.0f) : bot_ent->s.origin[2]);
            VectorSet(c, ex->approach_pos[0], ex->approach_pos[1], ex->water_z - 12.0f);
            tr = gi.trace(a, tv(-10.0f, -10.0f, -8.0f), tv(10.0f, 10.0f, 8.0f), c, (edict_t *)bot_ent, MASK_SOLID);
            if (tr.fraction < 0.90f)
                sc += (ex->is_push_pad && d_me > 160.0f) ? 2200.0f : 1800.0f;
        }
        if (sc < best_sc)
        {
            best_sc = sc;
            best = i;
        }
    }
    return best;
}

/* Demo-backed opaque-water sneaky escape planner (grounded in 13 real team_combat human matches):
 *   - Only triggers on maps with genuinely opaque water (SURF_TRANS33/66 absent) and verified dry exits.
 *   - Requires proximity (<=240u) to an opaque water entry and a dry exit 130..480u away that breaks
 *     enemy sightline and advances away from threat / toward dest_hint (friendly safe or health). */
qboolean JB_NavTryPlanOpaqueWaterEscape(edict_t *bot_ent, jb_bot_t *b, const vec3_t threat_pos, const vec3_t dest_hint)
{
    int i, best_entry = -1, best_exit = -1;
    float best_entry_d = 240.0f;
    float best_exit_sc = -1e9f;
    vec3_t entry_pt;
    float wz = 0.0f;

    if (!bot_ent || !b || !jb_nav.nodes || !jb_nav.has_opaque_water || jb_nav.num_water_exits <= 0)
        return false;
    if (b->water_escape_active || level.time < b->water_escape_cooldown)
        return false;

    /* Step 1: Find nearest reachable opaque water entry point within 240u */
    if (bot_ent->waterlevel >= 2 && JB_NavPointWaterOpaque(bot_ent->s.origin, &wz))
    {
        VectorCopy(bot_ent->s.origin, entry_pt);
        best_entry = -2; /* Already inside opaque water */
    }
    else
    {
        for (i = 0; i < jb_nav.num_nodes; i++)
        {
            float d2, dz;
            trace_t tr;
            if (!JB_NavNodeIsWater(i) || jb_nav.nodes[i].type == JB_NODE_LADDER)
                continue;
            d2 = jb_dist2d(bot_ent->s.origin, jb_nav.nodes[i].origin);
            if (d2 >= best_entry_d || d2 < 24.0f)
                continue;
            dz = jb_nav.nodes[i].origin[2] - bot_ent->s.origin[2];
            if (dz > 20.0f || dz < -160.0f)
                continue;
            if (!JB_NavPointWaterOpaque(jb_nav.nodes[i].origin, &wz))
                continue;
            /* Verify open drop/path toward the water edge (no solid wall between bot and canal) */
            tr = gi.trace(tv(bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] + 18.0f),
                          tv(-12.0f, -12.0f, -8.0f), tv(12.0f, 12.0f, 12.0f),
                          tv(jb_nav.nodes[i].origin[0], jb_nav.nodes[i].origin[1], bot_ent->s.origin[2] + 18.0f),
                          bot_ent, MASK_SOLID);
            if (tr.fraction < 0.88f)
                continue;
            best_entry_d = d2;
            best_entry = i;
            VectorCopy(jb_nav.nodes[i].origin, entry_pt);
        }
        if (best_entry < 0)
            return false;
        JB_NavPointWaterOpaque(entry_pt, &wz);
    }

    /* Step 2: Pick a verified dry exit from this opaque water body 130..480u away (matching human 115..450u swims!) */
    for (i = 0; i < jb_nav.num_water_exits; i++)
    {
        const jb_water_exit_t *ex = &jb_nav.water_exits[i];
        float swim_d, sc;
        trace_t sw_tr;

        if (!ex->is_opaque)
            continue;
        if (level.time < b->water_exit_taboo_until[i])
            continue;
        if (fabsf(ex->water_z - wz) > 40.0f)
            continue;

        swim_d = jb_dist2d(entry_pt, ex->entry_pos);
        if (swim_d < 120.0f || swim_d > 490.0f)
            continue;

        /* Verify clear underwater swim lane from entry to exit */
        sw_tr = gi.trace(tv(entry_pt[0], entry_pt[1], wz - 28.0f),
                         tv(-12.0f, -12.0f, -12.0f), tv(12.0f, 12.0f, 12.0f),
                         tv(ex->approach_pos[0], ex->approach_pos[1], wz - 28.0f),
                         bot_ent, MASK_SOLID);
        if (sw_tr.startsolid || sw_tr.fraction < 0.90f)
            continue;

        sc = 300.0f - fabsf(swim_d - 240.0f) * 0.45f;
        if (threat_pos)
        {
            float d_ex_thr = jb_dist2d(ex->dry_pos, threat_pos);
            float d_me_thr = jb_dist2d(bot_ent->s.origin, threat_pos);
            /* Strongly prefer exits that put distance between us and the attacker */
            sc += (d_ex_thr - d_me_thr) * 0.75f;
            if (d_ex_thr < 180.0f)
                sc -= 260.0f;
            /* Bonus if the dry exit breaks LOS to the threat */
            if (!JB_NavHasVisionLOS(tv(threat_pos[0], threat_pos[1], threat_pos[2] + 22.0f),
                                    tv(ex->dry_pos[0], ex->dry_pos[1], ex->dry_pos[2] + 20.0f),
                                    bot_ent, NULL))
                sc += 140.0f;
        }
        if (dest_hint)
        {
            float d_me_dst = jb_dist2d(bot_ent->s.origin, dest_hint);
            float d_ex_dst = jb_dist2d(ex->dry_pos, dest_hint);
            sc += (d_me_dst - d_ex_dst) * 0.55f;
        }

        if (sc > best_exit_sc)
        {
            best_exit_sc = sc;
            best_exit = i;
        }
    }

    if (best_exit < 0)
        return false;

    b->water_escape_active = true;
    b->water_escape_start = level.time;
    b->water_escape_water_z = wz;
    VectorCopy(entry_pt, b->water_escape_entry);
    VectorCopy(jb_nav.water_exits[best_exit].dry_pos, b->water_escape_exit);
    b->water_escape_exit_idx = best_exit;
    b->water_exit_idx = best_exit;
    b->water_exit_lock_until = level.time + 5.0f;
    b->water_exit_start_time = level.time;
    b->water_exit_start_z = bot_ent->s.origin[2];

    if (best_entry == -2)
    {
        b->water_escape_phase = JB_WESC_SUBMERGED;
        b->water_escape_until = level.time + 3.2f;
    }
    else
    {
        b->water_escape_phase = JB_WESC_ENTERING;
        b->water_escape_until = level.time + 4.4f;
    }
    b->path_len = 0;
    b->path_idx = 0;
    return true;
}

/* Discover tall vertical water columns (>=64u) connecting stacked floors (e.g. 3dmark_hw_b1
 * hallway water shafts z=3238..3363) and bridge them bidirectionally for BOTH swimming UP and diving DOWN! */
static void jb_nav_bridge_water_shafts(void)
{
    float min_x = 1e9f, min_y = 1e9f, max_x = -1e9f, max_y = -1e9f;
    float z_bands[10];
    int num_zb = 0, i, k, added = 0;
    vec3_t found_xy[16];
    int num_found = 0;
    float step_xy = 64.0f, px, py;

    if (!jb_nav.nodes || jb_nav.num_nodes <= 1)
        return;

    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        float x = jb_nav.nodes[i].origin[0], y = jb_nav.nodes[i].origin[1], z = jb_nav.nodes[i].origin[2];
        int duplicate = 0;
        if (x < min_x) min_x = x;
        if (x > max_x) max_x = x;
        if (y < min_y) min_y = y;
        if (y > max_y) max_y = y;
        for (k = 0; k < num_zb; k++)
        {
            if (fabsf(z_bands[k] - z) < 72.0f) { duplicate = 1; break; }
        }
        if (!duplicate && num_zb < 10)
            z_bands[num_zb++] = z;
    }
    if (max_x <= min_x || max_y <= min_y || num_zb == 0)
        return;

    /* Expand slightly to catch side-hallway shafts & keep total probes bounded (< 16000 calls, <0.5ms) */
    min_x -= 160.0f; max_x += 160.0f;
    min_y -= 160.0f; max_y += 160.0f;
    while (((max_x - min_x) / step_xy) * ((max_y - min_y) / step_xy) * (float)num_zb > 14000.0f && step_xy < 192.0f)
        step_xy += 32.0f;

    for (k = 0; k < num_zb && num_found < 16; k++)
    {
        static const float z_offs[2] = { -16.0f, -64.0f };
        int zo;
        for (zo = 0; zo < 2 && num_found < 16; zo++)
        {
            float probe_z = z_bands[k] + z_offs[zo];
            for (px = min_x; px <= max_x && num_found < 16; px += step_xy)
            {
                for (py = min_y; py <= max_y && num_found < 16; py += step_xy)
                {
                    vec3_t pt;
                    float wz_top, wz_bot, sz;
                    int fi;
                    qboolean dup = false;

                    VectorSet(pt, px, py, probe_z);
                    if (!(gi.pointcontents(pt) & MASK_WATER))
                        continue;
                    for (fi = 0; fi < num_found; fi++)
                    {
                        if (fabsf(found_xy[fi][0] - px) < 160.0f && fabsf(found_xy[fi][1] - py) < 160.0f)
                        {
                            dup = true;
                            break;
                        }
                    }
                    if (dup)
                        continue;

                    /* Measure vertical water column [wz_bot, wz_top] up to 440u (handles tall waterfalls & shafts),
                     * bridging tiny <=16u non-solid brush-stacking seams (e.g. 3dmark_hw_b1 z=3343..3345!) */
                    wz_top = probe_z;
                    for (sz = probe_z + 8.0f; sz <= probe_z + 440.0f; sz += 8.0f)
                    {
                        VectorSet(pt, px, py, sz);
                        if (gi.pointcontents(pt) & MASK_WATER)
                        {
                            wz_top = sz;
                        }
                        else if (!(gi.pointcontents(pt) & CONTENTS_SOLID) &&
                                 ((gi.pointcontents(tv(px, py, sz + 8.0f)) & MASK_WATER) ||
                                  (gi.pointcontents(tv(px, py, sz + 16.0f)) & MASK_WATER)))
                        {
                            continue;
                        }
                        else
                        {
                            break;
                        }
                    }
                    wz_bot = probe_z;
                    for (sz = probe_z - 8.0f; sz >= probe_z - 440.0f; sz -= 8.0f)
                    {
                        VectorSet(pt, px, py, sz);
                        if (gi.pointcontents(pt) & MASK_WATER)
                        {
                            wz_bot = sz;
                        }
                        else if (!(gi.pointcontents(pt) & CONTENTS_SOLID) &&
                                 ((gi.pointcontents(tv(px, py, sz - 8.0f)) & MASK_WATER) ||
                                  (gi.pointcontents(tv(px, py, sz - 16.0f)) & MASK_WATER)))
                        {
                            continue;
                        }
                        else
                        {
                            break;
                        }
                    }
                    if ((wz_top - wz_bot) < 64.0f)
                        continue;

                    /* Find solid floor at or beneath the bottom of the water column (handles BOTH
                     * floor-resting vertical shafts like 3dmark_hw_b1 z=3235..3363 AND hanging shafts!) */
                    {
                        vec3_t bs, be, bot_w_p, mid_p, top_p, bot_exit_p;
                        trace_t btr;
                        qboolean have_top = false, have_bot_exit = false;
                        float floor_below_z;
                        static const float dirs8[8][2] = {
                            { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 },
                            { 0.707f, 0.707f }, { -0.707f, 0.707f }, { 0.707f, -0.707f }, { -0.707f, -0.707f }
                        };
                        int d, r;

                        VectorSet(bs, px, py, wz_bot + 8.0f);
                        VectorSet(be, px, py, wz_bot - 168.0f);
                        btr = gi.trace(bs, vec3_origin, vec3_origin, be, NULL, MASK_SOLID);
                        if (btr.startsolid || btr.fraction >= 1.0f ||
                            (gi.pointcontents(btr.endpos) & (CONTENTS_LAVA | CONTENTS_SLIME)))
                            continue;
                        if (JB_NavPointInHazardPush(btr.endpos))
                            continue;
                        floor_below_z = btr.endpos[2];
                        VectorSet(bot_w_p, px, py, floor_below_z + 24.0f);
                        VectorSet(mid_p, px, py, wz_top - 16.0f);

                        /* Find an adjacent dry lower hallway exit around the bottom of the water shaft */
                        if ((wz_bot - floor_below_z) >= 20.0f)
                        {
                            /* Hanging water column with dry walkable floor directly underneath */
                            VectorCopy(bot_w_p, bot_exit_p);
                            have_bot_exit = true;
                        }
                        else
                        {
                            /* Floor-resting shaft (e.g. 3dmark_hw_b1): find open hallway floor adjacent to wz_bot */
                            for (r = 72; r <= 152 && !have_bot_exit; r += 24)
                            {
                                for (d = 0; d < 8 && !have_bot_exit; d++)
                                {
                                    vec3_t ts, te, cand;
                                    trace_t ttr, htr;
                                    float eff_fl_z;
                                    VectorSet(ts, px + dirs8[d][0] * (float)r, py + dirs8[d][1] * (float)r, wz_bot + 36.0f);
                                    if (gi.pointcontents(ts) & (CONTENTS_SOLID | MASK_WATER))
                                        continue;
                                    VectorCopy(ts, te); te[2] -= 112.0f;
                                    ttr = gi.trace(ts, vec3_origin, vec3_origin, te, NULL, MASK_SOLID | MASK_WATER);
                                    if (ttr.startsolid || ttr.fraction >= 1.0f ||
                                        (ttr.contents & (CONTENTS_LAVA | CONTENTS_SLIME)))
                                        continue;
                                    eff_fl_z = ttr.endpos[2];
                                    if (ttr.contents & MASK_WATER)
                                    {
                                        if (!JB_NavPointWaterIsShallow(ttr.endpos, NULL, &eff_fl_z))
                                            continue;
                                    }
                                    if (eff_fl_z - floor_below_z > 24.0f || eff_fl_z - floor_below_z < -76.0f)
                                        continue;
                                    VectorSet(cand, ts[0], ts[1], eff_fl_z + 24.0f);
                                    htr = gi.trace(tv(px, py, wz_bot + 24.0f), tv(-10, -10, -6), tv(10, 10, 12),
                                                   tv(cand[0], cand[1], wz_bot + 24.0f), NULL, MASK_SOLID);
                                    if (!htr.startsolid && htr.fraction >= 0.94f)
                                    {
                                        VectorCopy(cand, bot_exit_p);
                                        have_bot_exit = true;
                                    }
                                }
                            }
                            /* Column rising straight out of a surrounding deep-water pool (e.g. underwater base
                             * of tall floating vertical water columns rising >=144u into dry air above the pool):
                             * strictly reject flat horizontal rivers/canals (like team_green_river/team_combat)! */
                            if (!have_bot_exit && (wz_top - wz_bot) >= 144.0f)
                            {
                                int air_sides = 0;
                                for (d = 0; d < 4; d++)
                                {
                                    vec3_t side_hi;
                                    VectorSet(side_hi, px + dirs8[d][0] * 128.0f, py + dirs8[d][1] * 128.0f, wz_top - 24.0f);
                                    if (!(gi.pointcontents(side_hi) & MASK_WATER))
                                        air_sides++;
                                }
                                if (air_sides >= 2)
                                {
                                    for (d = 0; d < 4 && !have_bot_exit; d++)
                                    {
                                        vec3_t ps, pe;
                                        trace_t htr;
                                        VectorSet(ps, px, py, wz_bot + 36.0f);
                                        VectorSet(pe, px + dirs8[d][0] * 72.0f, py + dirs8[d][1] * 72.0f, wz_bot + 36.0f);
                                        if (gi.pointcontents(pe) & MASK_WATER)
                                        {
                                            htr = gi.trace(ps, tv(-10, -10, -8), tv(10, 10, 8), pe, NULL, MASK_SOLID);
                                            if (!htr.startsolid && htr.fraction >= 0.94f)
                                            {
                                                VectorCopy(bot_w_p, bot_exit_p);
                                                have_bot_exit = true;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        if (!have_bot_exit)
                            continue;

                        /* Find an adjacent dry or shallow walkable floor lip around the top of the water shaft */
                        for (r = 72; r <= 152 && !have_top; r += 24)
                        {
                            for (d = 0; d < 8 && !have_top; d++)
                            {
                                vec3_t ts, te, cand;
                                trace_t ttr, htr;
                                float eff_fl_z;
                                VectorSet(ts, px + dirs8[d][0] * (float)r, py + dirs8[d][1] * (float)r, wz_top + 28.0f);
                                VectorCopy(ts, te); te[2] -= 72.0f;
                                ttr = gi.trace(ts, vec3_origin, vec3_origin, te, NULL, MASK_SOLID | MASK_WATER);
                                if (ttr.startsolid || ttr.fraction >= 1.0f ||
                                    (ttr.contents & (CONTENTS_LAVA | CONTENTS_SLIME)))
                                    continue;
                                eff_fl_z = ttr.endpos[2];
                                if (ttr.contents & MASK_WATER)
                                {
                                    if (!JB_NavPointWaterIsShallow(ttr.endpos, NULL, &eff_fl_z))
                                        continue;
                                }
                                if (eff_fl_z - wz_top > 18.0f || eff_fl_z - wz_top < -44.0f)
                                    continue;
                                VectorSet(cand, ts[0], ts[1], eff_fl_z + 24.0f);
                                htr = gi.trace(tv(px, py, wz_top + 24.0f), tv(-10, -10, -6), tv(10, 10, 12),
                                               tv(cand[0], cand[1], cand[2] + 12.0f), NULL, MASK_SOLID);
                                if (!htr.startsolid && htr.fraction >= 0.96f)
                                {
                                    VectorCopy(cand, top_p);
                                    have_top = true;
                                }
                            }
                        }
                        if (!have_top)
                            continue;

                        VectorSet(found_xy[num_found], px, py, wz_top);
                        num_found++;

                        /* Seed & connect bot_exit <-> bot_w <-> mid_w <-> top_n + stitch both ends into floor graph */
                        {
                            int bot_ex = JB_NavFindNearestNode(bot_exit_p, 48.0f, true, NULL);
                            int bot_w = JB_NavFindNearestNode(bot_w_p, 40.0f, false, NULL);
                            int mid_w = JB_NavFindNearestNode(mid_p, 40.0f, false, NULL);
                            int top_n = JB_NavFindNearestNode(top_p, 56.0f, true, NULL);
                            int ni, b_st = 0, t_st = 0;
                            qboolean bot_ex_in_pool = (gi.pointcontents(bot_exit_p) & MASK_WATER) &&
                                                      !JB_NavPointWaterIsShallow(bot_exit_p, NULL, NULL);

                            if (bot_ex < 0) bot_ex = jb_nav_add_node(bot_exit_p, bot_ex_in_pool ? JB_NODE_WATER : JB_NODE_WALK, JB_NF_VERIFIED);
                            if (bot_w < 0)  bot_w  = jb_nav_add_node(bot_w_p, (wz_bot - floor_below_z >= 20.0f) ? JB_NODE_WALK : JB_NODE_WATER, JB_NF_VERIFIED);
                            if (mid_w < 0)  mid_w  = jb_nav_add_node(mid_p, JB_NODE_WATER, JB_NF_VERIFIED);
                            if (top_n < 0)  top_n  = jb_nav_add_node(top_p, JB_NODE_WALK, JB_NF_VERIFIED);
                            if (bot_ex < 0 || bot_w < 0 || mid_w < 0 || top_n < 0)
                                continue;

                            /* UP path (enter bottom of water shaft -> swim straight up -> exit onto top floor!) */
                            if ((wz_bot - floor_below_z) <= 88.0f)
                            {
                                if (bot_ex != bot_w)
                                    jb_nav_add_edge(bot_ex, bot_w, (bot_w_p[2] - bot_exit_p[2] > 18.0f) ? JB_EDGE_JUMP : JB_EDGE_WALK, false);
                                jb_nav_add_edge(bot_w, mid_w, JB_EDGE_JUMP, false);
                                jb_nav_add_edge(mid_w, top_n, JB_EDGE_JUMP, false);
                                added += 3;
                            }
                            /* DOWN path (drop/dive through water column -> exit into lower hallway!) */
                            jb_nav_add_edge(top_n, mid_w, JB_EDGE_DROP, false);
                            jb_nav_add_edge(mid_w, bot_w, JB_EDGE_DROP, false);
                            if (bot_ex != bot_w)
                                jb_nav_add_edge(bot_w, bot_ex, JB_EDGE_WALK, false);
                            added += 3;

                            for (ni = 0; ni < jb_nav.num_nodes; ni++)
                            {
                                if (ni == bot_ex || ni == bot_w || ni == mid_w || ni == top_n ||
                                    jb_nav.nodes[ni].type == JB_NODE_AIR || jb_nav.nodes[ni].type == JB_NODE_WATER)
                                    continue;
                                if (b_st < 5 && jb_dist2d(jb_nav.nodes[ni].origin, bot_exit_p) < 420.0f &&
                                    fabsf(jb_nav.nodes[ni].origin[2] - bot_exit_p[2]) <= 48.0f &&
                                    jb_skeleton_edge_clear(bot_exit_p, jb_nav.nodes[ni].origin))
                                {
                                    jb_nav_add_edge(bot_ex, ni, JB_EDGE_WALK, false);
                                    jb_nav_add_edge(ni, bot_ex, JB_EDGE_WALK, false);
                                    b_st++;
                                }
                                if (t_st < 5 && jb_dist2d(jb_nav.nodes[ni].origin, top_p) < 420.0f &&
                                    fabsf(jb_nav.nodes[ni].origin[2] - top_p[2]) <= 48.0f &&
                                    jb_skeleton_edge_clear(top_p, jb_nav.nodes[ni].origin))
                                {
                                    jb_nav_add_edge(top_n, ni, JB_EDGE_WALK, false);
                                    jb_nav_add_edge(ni, top_n, JB_EDGE_WALK, false);
                                    t_st++;
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    if (added > 0)
    {
        jb_nav.dirty = true;
        gi.dprintf("Joybots: bridged %d vertical water-shaft edges (%d shafts) for %s\n",
                   added, num_found, jb_nav.mapname);
    }
}

/* Discover un-noded CONTENTS_LADDER shafts near low-degree / item nodes (e.g. team_rival Heavy Armor
 * room ladder B1119 OR flush roof-edge side ladders like team_stackedwater container roofs!) and
 * bridge bottom -> top -> upper landing cleanly ONLY on their genuinely open front face. */
static int jb_bridge_ladder_from_hit(int src_node, const vec3_t raw_hit_p, const vec3_t raw_nrm)
{
    vec3_t nrm, tang, hit_p, p_bot, p_top, p_land;
    float t_min = 0.0f, t_max = 0.0f, t_mid, t;
    float z_bot, z_top, sz;
    int ni, nb, nt, nl, b_st = 0;

    VectorCopy(raw_nrm, nrm);
    nrm[2] = 0.0f;
    if (VectorLength(nrm) < 0.2f)
        return 0;
    VectorNormalize(nrm);
    VectorSet(tang, -nrm[1], nrm[0], 0.0f);

    if (!jb_ladder_face_open(raw_hit_p, nrm))
        return 0;

    /* Horizontally center hit_p on the open ladder face so bots climb dead-center on rungs! */
    for (t = 2.0f; t <= 64.0f; t += 2.0f)
    {
        trace_t tr = gi.trace(tv(raw_hit_p[0] + tang[0] * t + nrm[0] * 22.0f,
                                 raw_hit_p[1] + tang[1] * t + nrm[1] * 22.0f, raw_hit_p[2]),
                              vec3_origin, vec3_origin,
                              tv(raw_hit_p[0] + tang[0] * t - nrm[0] * 10.0f,
                                 raw_hit_p[1] + tang[1] * t - nrm[1] * 10.0f, raw_hit_p[2]),
                              NULL, MASK_SOLID | CONTENTS_LADDER);
        if (!tr.startsolid && tr.fraction < 1.0f && (tr.contents & CONTENTS_LADDER))
            t_max = t;
        else
            break;
    }
    for (t = -2.0f; t >= -64.0f; t -= 2.0f)
    {
        trace_t tr = gi.trace(tv(raw_hit_p[0] + tang[0] * t + nrm[0] * 22.0f,
                                 raw_hit_p[1] + tang[1] * t + nrm[1] * 22.0f, raw_hit_p[2]),
                              vec3_origin, vec3_origin,
                              tv(raw_hit_p[0] + tang[0] * t - nrm[0] * 10.0f,
                                 raw_hit_p[1] + tang[1] * t - nrm[1] * 10.0f, raw_hit_p[2]),
                              NULL, MASK_SOLID | CONTENTS_LADDER);
        if (!tr.startsolid && tr.fraction < 1.0f && (tr.contents & CONTENTS_LADDER))
            t_min = t;
        else
            break;
    }
    t_mid = 0.5f * (t_min + t_max);
    if ((t_max - t_min) < 18.0f)
        return 0; /* Reject thin 8..12u ladder brush side-edges; bridge ONLY the true >=20u front rung face! */
    {
        trace_t ctr = gi.trace(tv(raw_hit_p[0] + tang[0] * t_mid + nrm[0] * 24.0f,
                                  raw_hit_p[1] + tang[1] * t_mid + nrm[1] * 24.0f, raw_hit_p[2]),
                               vec3_origin, vec3_origin,
                               tv(raw_hit_p[0] + tang[0] * t_mid - nrm[0] * 12.0f,
                                  raw_hit_p[1] + tang[1] * t_mid - nrm[1] * 12.0f, raw_hit_p[2]),
                               NULL, MASK_SOLID | CONTENTS_LADDER);
        if (!ctr.startsolid && ctr.fraction < 1.0f && (ctr.contents & CONTENTS_LADDER))
            VectorCopy(ctr.endpos, hit_p);
        else
            VectorCopy(raw_hit_p, hit_p);
    }

    /* Skip if a JB_NODE_LADDER already exists on this ladder brush within 76u in 2D */
    for (ni = 0; ni < jb_nav.num_nodes; ni++)
    {
        if (jb_nav.nodes[ni].type == JB_NODE_LADDER &&
            jb_dist2d(jb_nav.nodes[ni].origin, hit_p) < 76.0f)
            return 0;
    }

    /* Measure full vertical ladder span [z_bot, z_top] from the open front face */
    z_bot = hit_p[2];
    for (sz = hit_p[2] - 12.0f; sz >= hit_p[2] - 340.0f; sz -= 12.0f)
    {
        trace_t lt = gi.trace(tv(hit_p[0] + nrm[0] * 20.0f, hit_p[1] + nrm[1] * 20.0f, sz),
                              vec3_origin, vec3_origin,
                              tv(hit_p[0] - nrm[0] * 10.0f, hit_p[1] - nrm[1] * 10.0f, sz),
                              NULL, MASK_SOLID | CONTENTS_LADDER);
        if (!lt.startsolid && lt.fraction < 1.0f && (lt.contents & CONTENTS_LADDER))
            z_bot = sz;
        else
            break;
    }
    z_top = hit_p[2];
    for (sz = hit_p[2] + 12.0f; sz <= hit_p[2] + 360.0f; sz += 12.0f)
    {
        trace_t lt = gi.trace(tv(hit_p[0] + nrm[0] * 20.0f, hit_p[1] + nrm[1] * 20.0f, sz),
                              vec3_origin, vec3_origin,
                              tv(hit_p[0] - nrm[0] * 10.0f, hit_p[1] - nrm[1] * 10.0f, sz),
                              NULL, MASK_SOLID | CONTENTS_LADDER);
        if (!lt.startsolid && lt.fraction < 1.0f && (lt.contents & CONTENTS_LADDER))
            z_top = sz;
        else
            break;
    }
    if ((z_top - z_bot) < 64.0f)
        return 0;

    /* Confirm mid-shaft front face is genuinely open (rejects wall-embedded artifacts) */
    if (!jb_ladder_face_open(tv(hit_p[0], hit_p[1], 0.5f * (z_bot + z_top)), nrm))
        return 0;

    VectorSet(p_bot, hit_p[0] + nrm[0] * 17.0f, hit_p[1] + nrm[1] * 17.0f, z_bot + 24.0f);
    {
        trace_t bftr = gi.trace(tv(p_bot[0], p_bot[1], z_bot + 36.0f), vec3_origin, vec3_origin,
                                tv(p_bot[0], p_bot[1], z_bot - 64.0f), NULL, MASK_SOLID);
        if (!bftr.startsolid && bftr.fraction < 1.0f)
            p_bot[2] = bftr.endpos[2] + 24.0f;
    }
    VectorSet(p_top, hit_p[0] + nrm[0] * 17.0f, hit_p[1] + nrm[1] * 17.0f, z_top + 16.0f);
    VectorSet(p_land, hit_p[0] - nrm[0] * 32.0f, hit_p[1] - nrm[1] * 32.0f, z_top + 24.0f);

    /* Verify dry unobstructed floor at top landing (forward past ladder, or lateral rim if railing/wall blocks forward!) */
    {
        trace_t fwd_tr = gi.trace(p_top, tv(-15, -15, -18), tv(15, 15, 44), p_land, NULL, MASK_PLAYERSOLID);
        trace_t ftr = gi.trace(tv(p_land[0], p_land[1], z_top + 28.0f), vec3_origin, vec3_origin,
                               tv(p_land[0], p_land[1], z_top - 48.0f), NULL, MASK_SOLID);
        if (fwd_tr.fraction < 0.70f || ftr.startsolid || ftr.fraction >= 1.0f)
        {
            float sgn;
            for (sgn = 1.0f; sgn >= -1.0f; sgn -= 2.0f)
            {
                vec3_t cand;
                trace_t str, sftr;
                VectorSet(cand, p_top[0] + tang[0] * (32.0f * sgn),
                                p_top[1] + tang[1] * (32.0f * sgn),
                                z_top + 16.0f);
                str = gi.trace(p_top, tv(-15, -15, -18), tv(15, 15, 44), cand, NULL, MASK_PLAYERSOLID);
                if (str.fraction >= 0.45f)
                {
                    sftr = gi.trace(str.endpos, tv(-15, -15, -24), tv(15, 15, 4),
                                    tv(str.endpos[0], str.endpos[1], str.endpos[2] - 48.0f), NULL, MASK_PLAYERSOLID);
                    if (!sftr.startsolid && sftr.fraction < 1.0f && sftr.plane.normal[2] >= 0.70f)
                    {
                        VectorCopy(sftr.endpos, p_land);
                        break;
                    }
                }
            }
        }
        else
        {
            p_land[2] = ftr.endpos[2] + 24.0f;
        }
    }

    nb = jb_nav_add_node(p_bot, JB_NODE_LADDER, JB_NF_VERIFIED);
    nt = jb_nav_add_node(p_top, JB_NODE_LADDER, JB_NF_VERIFIED);
    nl = JB_NavFindNearestNode(p_land, 48.0f, true, NULL);
    if (nl < 0) nl = jb_nav_add_node(p_land, JB_NODE_WALK, JB_NF_VERIFIED);
    if (nb < 0 || nt < 0 || nl < 0)
        return 0;

    if (src_node >= 0 && src_node < jb_nav.num_nodes &&
        fabsf(jb_nav.nodes[src_node].origin[2] - p_bot[2]) <= 48.0f &&
        jb_skeleton_edge_clear(jb_nav.nodes[src_node].origin, p_bot))
    {
        jb_nav_add_edge(src_node, nb, JB_EDGE_WALK, false);
        jb_nav_add_edge(nb, src_node, JB_EDGE_WALK, false);
    }
    jb_nav_add_edge(nb, nt, JB_EDGE_LADDER, false);
    jb_nav_add_edge(nt, nb, JB_EDGE_LADDER, false);
    jb_nav_add_edge(nt, nl, JB_EDGE_LADDER, false);
    jb_nav_add_edge(nl, nt, JB_EDGE_LADDER, false);

    /* Link BOTH bottom landing and upper landing to nearest same-floor nodes! */
    for (ni = 0; ni < jb_nav.num_nodes; ni++)
    {
        if (ni == nl || ni == nt || ni == nb || jb_nav.nodes[ni].type == JB_NODE_AIR)
            continue;
        if (b_st < 6 && jb_dist2d(jb_nav.nodes[ni].origin, p_bot) < 440.0f &&
            fabsf(jb_nav.nodes[ni].origin[2] - p_bot[2]) <= 44.0f &&
            jb_skeleton_edge_clear(p_bot, jb_nav.nodes[ni].origin))
        {
            jb_nav_add_edge(nb, ni, JB_EDGE_WALK, false);
            jb_nav_add_edge(ni, nb, JB_EDGE_WALK, false);
            b_st++;
        }
        if (jb_dist2d(jb_nav.nodes[ni].origin, p_land) < 420.0f &&
            fabsf(jb_nav.nodes[ni].origin[2] - p_land[2]) <= 40.0f &&
            jb_skeleton_edge_clear(p_land, jb_nav.nodes[ni].origin))
        {
            jb_nav_add_edge(nl, ni, JB_EDGE_WALK, false);
            jb_nav_add_edge(ni, nl, JB_EDGE_WALK, false);
        }
    }
    return 6;
}

static void jb_nav_bridge_unlinked_ladders(void)
{
    static const float dirs8[8][2] = {
        { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 },
        { 0.707f, 0.707f }, { -0.707f, 0.707f }, { 0.707f, -0.707f }, { -0.707f, -0.707f }
    };
    int i, d, added = 0;

    if (!jb_nav.nodes || jb_nav.num_nodes <= 1)
        return;

    /* Pass A: Horizontal sweep from ground/low-degree nodes to discover open-front ladders */
    for (i = 0; i < jb_nav.num_nodes && added < 36; i++)
    {
        if (jb_nav.nodes[i].type == JB_NODE_AIR || jb_nav.nodes[i].type == JB_NODE_LADDER)
            continue;
        if (jb_nav.nodes[i].num_edges > 3 && jb_nav.nodes[i].type != JB_NODE_ITEM)
            continue;

        for (d = 0; d < 8 && added < 36; d++)
        {
            vec3_t s, e, hit_p, nrm;
            trace_t tr, sol;

            VectorCopy(jb_nav.nodes[i].origin, s);
            s[2] += 16.0f;
            VectorSet(e, s[0] + dirs8[d][0] * 220.0f, s[1] + dirs8[d][1] * 220.0f, s[2]);
            tr = gi.trace(s, tv(-20, -20, -8), tv(20, 20, 24), e, NULL, CONTENTS_LADDER);
            if (tr.startsolid || tr.fraction >= 1.0f || !(tr.contents & CONTENTS_LADDER))
                continue;

            /* tr.endpos is the center of the ±20u sweep box; advance +20u along the ray onto the rung face! */
            VectorSet(hit_p, tr.endpos[0] + dirs8[d][0] * 20.0f,
                             tr.endpos[1] + dirs8[d][1] * 20.0f,
                             tr.endpos[2]);
            /* Verify NO solid wall stands between s and hit_p (prevents hitting ladder backs through walls!) */
            sol = gi.trace(s, vec3_origin, vec3_origin, hit_p, NULL, MASK_SOLID);
            if (sol.fraction < 0.96f && !(sol.contents & CONTENTS_LADDER))
                continue;

            VectorCopy(tr.plane.normal, nrm);
            nrm[2] = 0.0f;
            if (VectorLength(nrm) < 0.2f)
                VectorSet(nrm, -dirs8[d][0], -dirs8[d][1], 0.0f);
            VectorNormalize(nrm);

            added += jb_bridge_ladder_from_hit(i, hit_p, nrm);
        }
    }

    /* Pass B: Roof-edge flush ladder discovery (probe outward from elevated platforms/roofs to drop-off
     * rim, then trace back -dir 20u below roof floor with MASK_SOLID|CONTENTS_LADDER to hit the TRUE
     * outer rung face of roof-mounted side ladders!) */
    {
        int orig_n = jb_nav.num_nodes;
        for (i = 0; i < orig_n && added < 48; i++)
        {
            int d16;
            if (jb_nav.nodes[i].type == JB_NODE_AIR || jb_nav.nodes[i].type == JB_NODE_LADDER ||
                jb_nav.nodes[i].type == JB_NODE_WATER)
                continue;
            if (jb_nav.nodes[i].num_edges > 5 && jb_nav.nodes[i].type != JB_NODE_ITEM)
                continue;

            for (d16 = 0; d16 < 16 && added < 48; d16++)
            {
                float ang_rad = (float)d16 * (JB_PI / 8.0f);
                float dx = cosf(ang_rad), dy = sinf(ang_rad);
                float dist;
                float roof_z = jb_nav.nodes[i].origin[2] - 24.0f;

                for (dist = 32.0f; dist <= 200.0f; dist += 24.0f)
                {
                    vec3_t rim_p, f_end;
                    trace_t htr, ftr;
                    VectorSet(rim_p, jb_nav.nodes[i].origin[0] + dx * dist,
                                     jb_nav.nodes[i].origin[1] + dy * dist,
                                     jb_nav.nodes[i].origin[2] + 4.0f);
                    htr = gi.trace(jb_nav.nodes[i].origin, vec3_origin, vec3_origin, rim_p, NULL, MASK_SOLID);
                    if (htr.startsolid || htr.fraction < 1.0f)
                        break;
                    VectorSet(f_end, rim_p[0], rim_p[1], roof_z - 64.0f);
                    ftr = gi.trace(rim_p, vec3_origin, vec3_origin, f_end, NULL, MASK_SOLID);
                    if (ftr.startsolid)
                        break;
                    if (ftr.fraction >= 1.0f)
                    {
                        /* Found a >64u roof drop-off! Probe back toward wall 20u below roof floor for ladder face */
                        vec3_t probe_s, probe_e, nrm;
                        trace_t ltr;
                        VectorSet(probe_s, rim_p[0] + dx * 18.0f, rim_p[1] + dy * 18.0f, roof_z - 20.0f);
                        VectorSet(probe_e, rim_p[0] - dx * 48.0f, rim_p[1] - dy * 48.0f, roof_z - 20.0f);
                        ltr = gi.trace(probe_s, vec3_origin, vec3_origin, probe_e, NULL, MASK_SOLID | CONTENTS_LADDER);
                        if (!ltr.startsolid && ltr.fraction < 1.0f && (ltr.contents & CONTENTS_LADDER))
                        {
                            VectorCopy(ltr.plane.normal, nrm);
                            nrm[2] = 0.0f;
                            if (VectorLength(nrm) < 0.2f)
                                VectorSet(nrm, dx, dy, 0.0f);
                            VectorNormalize(nrm);
                            added += jb_bridge_ladder_from_hit(-1, ltr.endpos, nrm);
                        }
                        break;
                    }
                }
            }
        }
    }

    if (added > 0)
    {
        jb_nav.dirty = true;
        gi.dprintf("Joybots: bridged %d unlinked ladder edges for %s\n", added, jb_nav.mapname);
    }
}

/* =========================================================================
 * Level Init & Shutdown
 * ========================================================================= */
void JB_NavLevelInit(const char *mapname)
{
    int i;
    qboolean had_jbk;

    if (jb_nav.loaded && jb_nav.dirty)
        JB_NavSaveKnowledge();

    jb_nav_free_storage();
    memset(&jb_nav, 0, sizeof(jb_nav));
    memset(jb_trails, 0, sizeof(jb_trails));
    for (i = 0; i < MAX_CLIENTS; i++)
    {
        jb_trails[i].last_node = -1;
        jb_trails[i].prev_hop_takeoff_node = -1;
    }

    strncpy(jb_nav.mapname, mapname ? mapname : "", sizeof(jb_nav.mapname) - 1);
    for (i = 0; jb_nav.mapname[i]; i++)
    {
        if (jb_nav.mapname[i] >= 'A' && jb_nav.mapname[i] <= 'Z')
            jb_nav.mapname[i] = (char)(jb_nav.mapname[i] + 32);
    }

    JB_NavEstimateMapSize();
    jb_grid_rebuild();
    jb_nav.map_hash = jb_compute_map_hash(jb_nav.mapname);
    jb_nav.loaded = true;

    had_jbk = jb_nav_load_jbk(jb_nav.mapname, jb_nav.map_hash);
    if (!had_jbk)
    {
        /* Optional soft guideline from existing .nod if present; never required */
        jb_nav_load_nod_hints(jb_nav.mapname);
    }

    JB_NavLinkLiveItems();
    JB_CrashLevelInit();

    /* Build Day-0 multi-floor BSP entity skeleton on nav-less maps (!loaded_nod && !had_jbk) */
    if (!had_jbk && !jb_nav.loaded_nod)
    {
        jb_nav_seed_day0_skeleton();
    }
#ifdef JB_MOD_CRASH
    else
    {
        /* Re-link Crash site nodes if a .jbk was loaded (preserve probed open-entry portals on enclosed sites!) */
        for (i = 0; i < jb_nav.num_cr_bomb_sites; i++)
        {
            int k, best_en = -1;
            for (k = 0; k < jb_nav.cr_bomb_sites[i].num_entries; k++)
            {
                int en = JB_NavFindNearestNode(jb_nav.cr_bomb_sites[i].entry_pos[k], 260.0f, true, NULL);
                if (en < 0)
                    en = JB_NavFindNearestNode(jb_nav.cr_bomb_sites[i].entry_pos[k], 260.0f, false, NULL);
                jb_nav.cr_bomb_sites[i].entry_node[k] = en;
                if (best_en < 0 && en >= 0)
                    best_en = en;
            }
            if (jb_nav.cr_bomb_sites[i].enclosed && best_en >= 0)
                jb_nav.cr_bomb_sites[i].node = best_en;
            else
                jb_nav.cr_bomb_sites[i].node = JB_NavFindNearestNode(jb_nav.cr_bomb_sites[i].center, 220.0f, false, NULL);
        }
        for (i = 0; i < jb_nav.num_cr_vip_zones; i++)
        {
            int k, best_en = -1;
            for (k = 0; k < jb_nav.cr_vip_zones[i].num_entries; k++)
            {
                int en = JB_NavFindNearestNode(jb_nav.cr_vip_zones[i].entry_pos[k], 260.0f, true, NULL);
                if (en < 0)
                    en = JB_NavFindNearestNode(jb_nav.cr_vip_zones[i].entry_pos[k], 260.0f, false, NULL);
                jb_nav.cr_vip_zones[i].entry_node[k] = en;
                if (best_en < 0 && en >= 0)
                    best_en = en;
            }
            if (jb_nav.cr_vip_zones[i].enclosed && best_en >= 0)
                jb_nav.cr_vip_zones[i].node = best_en;
            else
                jb_nav.cr_vip_zones[i].node = JB_NavFindNearestNode(jb_nav.cr_vip_zones[i].center, 220.0f, false, NULL);
        }
    }
#endif

    /* Optional per-map demo-seeded trick-jump shortcuts (never required; deduplicated if already in .jbk) */
    jb_nav_load_jbt_tricks(jb_nav.mapname);

    /* Discover tall vertical water shafts (e.g. 3dmark_hw_b1 / waterfalls) & un-noded ladders (e.g. team_rival)
     * (Day-0 skeleton already ran these right before Step H objective bridging!) */
    if (had_jbk || jb_nav.loaded_nod)
    {
        jb_nav_bridge_water_shafts();
        jb_nav_bridge_unlinked_ladders();
    }

    /* Sanitize water/.jbk edges, center canal ladders, detect opaque water & register verified water exits */
    jb_nav_bridge_water_exits();

    jb_nav.last_save_time = level.time;
}

void JB_NavLevelShutdown(void)
{
    if (jb_nav.loaded && jb_nav.dirty)
        JB_NavSaveKnowledge();
    jb_nav.loaded = false;
    jb_nav.dirty = false;
    jb_nav_free_storage();
}

/* =========================================================================
 * ReaperBot Dynamic Trail Learning (Exact Ledge-Lip Takeoffs & Air Bends)
 * ========================================================================= */
typedef struct {
    qboolean    on_ladder;
    qboolean    startsolid;
    qboolean    thin_side_only;
    qboolean    has_z_bot;
    qboolean    has_z_top;
    vec3_t      ladder_dir;
    float       dist;
    float       lat_corr;
    float       z_bot;
    float       z_top;
} jb_ladder_info_t;

static qboolean jb_probe_ladder_info(edict_t *ent, qboolean force_stand_hull, jb_ladder_info_t *out)
{
    static const float card_x[4] = { 1.0f, -1.0f, 0.0f, 0.0f };
    static const float card_y[4] = { 0.0f, 0.0f, 1.0f, -1.0f };
    static const float lat_offs[7] = { -22.0f, -12.0f, -5.0f, 0.0f, 5.0f, 12.0f, 22.0f };
    vec3_t cand_dirs[5];
    int num_cands = 0, ci;
    vec3_t fwd, mins, maxs;
    qboolean found_startsolid = false;
    qboolean have_best = false;
    float best_score = -1e9f;
    jb_ladder_info_t best;

    memset(&best, 0, sizeof(best));
    if (out)
        memset(out, 0, sizeof(*out));
    if (!ent)
        return false;

    VectorCopy(ent->mins, mins);
    VectorCopy(ent->maxs, maxs);
    if (force_stand_hull && maxs[2] < 48.0f)
        maxs[2] = 48.0f;

    AngleVectors(ent->s.angles, fwd, NULL, NULL);
    fwd[2] = 0.0f;
    if (VectorLength(fwd) > 0.01f)
    {
        VectorNormalize(fwd);
        VectorCopy(fwd, cand_dirs[num_cands]);
        num_cands++;
    }
    for (ci = 0; ci < 4; ci++)
    {
        VectorSet(cand_dirs[num_cands], card_x[ci], card_y[ci], 0.0f);
        num_cands++;
    }

    /* Evaluate ALL candidate directions instead of early-returning on the first cardinal hit!
     * On freestanding thin ladders (e.g. bom_550hope 36x1u hatch ladder or 12x2u chain), checking
     * +-X before +-Y otherwise latches onto the 1u-thick razor side edge instead of the broad rung face. */
    for (ci = 0; ci < num_cands; ci++)
    {
        vec3_t end, ldir, nrm, tang;
        trace_t tr, tr_sol;
        float dist, sc;
        int breadth = 0, hits_neg = 0, hits_pos = 0, hit_ctr = 0;
        float lat_corr = 0.0f;
        qboolean jamb_blocked = false;

        qboolean use_core = false;
        vec3_t core_start, core_mins, core_maxs;

        VectorMA(ent->s.origin, 22.0f, cand_dirs[ci], end);
        tr = gi.trace(ent->s.origin, mins, maxs, end, ent, CONTENTS_LADDER);
        if (tr.fraction >= 1.0f || !(tr.contents & CONTENTS_LADDER))
            continue;
        if (tr.startsolid)
        {
            /* Standard wall-mounted ladders are 4..10u thick non-solid CONTENTS_LADDER brushes:
             * pressing against the wall puts the player's +-16u hull INSIDE the ladder (startsolid=true).
             * Stepping 12u back along -cand_dirs[ci] with a slightly inset +-12u hull ONLY exits
             * startsolid along the true face normal (perpendicular/enclosed shafts remain startsolid)! */
            trace_t tr_core;
            VectorSet(core_mins, -12.0f, -12.0f, mins[2]);
            VectorSet(core_maxs,  12.0f,  12.0f, maxs[2]);
            VectorMA(ent->s.origin, -12.0f, cand_dirs[ci], core_start);
            tr_core = gi.trace(core_start, core_mins, core_maxs, end, ent, CONTENTS_LADDER);
            if (!tr_core.startsolid && tr_core.fraction < 1.0f && (tr_core.contents & CONTENTS_LADDER))
            {
                tr = tr_core;
                use_core = true;
            }
            else
            {
                found_startsolid = true;
                continue;
            }
        }

        tr_sol = gi.trace(use_core ? core_start : ent->s.origin,
                          use_core ? core_mins : mins,
                          use_core ? core_maxs : maxs,
                          end, ent, MASK_SOLID);
        if (tr_sol.fraction < tr.fraction - 0.05f && !(tr_sol.contents & CONTENTS_LADDER))
            continue;

        /* On recessed water ladders (e.g. team_green_river 44u-wide, 5u-recessed alcoves!),
         * if the hull hits concrete on one side of the recess before touching the rungs,
         * do not falsely lock on_ladder while still off-center in water! */
        if (ent->waterlevel >= 1 && ent->velocity[2] < 40.0f &&
            VectorLength(tr.plane.normal) > 0.5f && fabsf(tr.plane.normal[2]) < 0.5f)
        {
            float sgn;
            VectorSet(nrm, tr.plane.normal[0], tr.plane.normal[1], 0.0f);
            VectorNormalize(nrm);
            VectorSet(tang, -nrm[1], nrm[0], 0.0f);
            for (sgn = -1.0f; sgn <= 1.0f; sgn += 2.0f)
            {
                vec3_t es, ee;
                trace_t tl, ts;
                VectorSet(es, ent->s.origin[0] + tang[0] * (13.0f * sgn),
                              ent->s.origin[1] + tang[1] * (13.0f * sgn), ent->s.origin[2]);
                VectorSet(ee, es[0] - nrm[0] * 38.0f, es[1] - nrm[1] * 38.0f, es[2]);
                tl = gi.trace(es, vec3_origin, vec3_origin, ee, ent, CONTENTS_LADDER);
                ts = gi.trace(es, vec3_origin, vec3_origin, ee, ent, MASK_SOLID);
                if (ts.fraction < 1.0f && !(ts.contents & CONTENTS_LADDER) &&
                    (tl.fraction >= 1.0f || ts.fraction < tl.fraction - 0.02f))
                {
                    jamb_blocked = true;
                    break;
                }
            }
        }
        if (jamb_blocked)
            continue;

        if (VectorLength(tr.plane.normal) > 0.5f && fabsf(tr.plane.normal[2]) < 0.5f)
        {
            VectorSet(ldir, -tr.plane.normal[0], -tr.plane.normal[1], 0.0f);
            VectorNormalize(ldir);
        }
        else
        {
            VectorCopy(cand_dirs[ci], ldir);
        }
        dist = use_core ? 0.0f : (tr.fraction * 22.0f);
        VectorSet(tang, -ldir[1], ldir[0], 0.0f);

        /* Measure lateral face breadth & centerline offset at an active rung height
         * (covers mid-shaft, elevated floating ladder bottoms near head height, and near-top rungs!) */
        {
            float z_cands[3];
            int zi, li;
            float reach = dist + 28.0f;
            z_cands[0] = ent->s.origin[2] + 8.0f;
            z_cands[1] = ent->s.origin[2] + 42.0f;
            z_cands[2] = ent->s.origin[2] - 20.0f;

            for (zi = 0; zi < 3; zi++)
            {
                int bn = 0, bp = 0, bc = 0;
                for (li = 0; li < 7; li++)
                {
                    vec3_t ps, pe;
                    trace_t pt;
                    VectorSet(ps, ent->s.origin[0] + tang[0] * lat_offs[li],
                                  ent->s.origin[1] + tang[1] * lat_offs[li],
                                  z_cands[zi]);
                    VectorMA(ps, reach, ldir, pe);
                    pt = gi.trace(ps, vec3_origin, vec3_origin, pe, ent, CONTENTS_LADDER);
                    if (pt.fraction < 1.0f && (pt.contents & CONTENTS_LADDER))
                    {
                        if (lat_offs[li] < -0.5f) bn++;
                        else if (lat_offs[li] > 0.5f) bp++;
                        else bc++;
                    }
                }
                if ((bn + bp + bc) > breadth)
                {
                    breadth = bn + bp + bc;
                    hits_neg = bn;
                    hits_pos = bp;
                    hit_ctr = bc;
                }
                if (breadth >= 3)
                    break;
            }
        }

        if (hits_pos > hits_neg)
            lat_corr = (hits_pos - hits_neg >= 2 || !hit_ctr) ? 0.36f : 0.22f;
        else if (hits_neg > hits_pos)
            lat_corr = (hits_neg - hits_pos >= 2 || !hit_ctr) ? -0.36f : -0.22f;

        /* Strongly prefer broad climbable faces (breadth >= 2) over 1-2u razor side edges! */
        sc = (breadth >= 2 ? 100.0f : 0.0f) + (float)breadth * 8.0f - dist * 1.8f;
        if (ci == 0)
            sc += 2.0f;

        if (!have_best || sc > best_score)
        {
            have_best = true;
            best_score = sc;
            best.on_ladder = true;
            VectorCopy(ldir, best.ladder_dir);
            best.dist = dist;
            best.lat_corr = lat_corr;
            best.thin_side_only = (breadth <= 1) ? true : false;
        }
    }

    if (have_best)
    {
        /* On dry ladders, probe local vertical ladder extents around the bot so we detect both
         * floating elevated bottom rungs (e.g. bom_550hope z=-224 above floor z=-288) and exact ladder top! */
        if (ent->waterlevel == 0 && VectorLength(best.ladder_dir) > 0.1f)
        {
            float reach = best.dist + 26.0f;
            float z_step;
            float top_hit = -1e9f, bot_hit = 1e9f;
            int hit_cnt = 0;

            for (z_step = -22.0f; z_step <= 46.0f; z_step += 8.0f)
            {
                vec3_t ps, pe;
                trace_t pt;
                VectorSet(ps, ent->s.origin[0], ent->s.origin[1], ent->s.origin[2] + z_step);
                VectorMA(ps, reach, best.ladder_dir, pe);
                pt = gi.trace(ps, tv(-12.0f, -12.0f, -2.0f), tv(12.0f, 12.0f, 2.0f), pe, ent, CONTENTS_LADDER);
                if (pt.startsolid || (pt.fraction < 1.0f && (pt.contents & CONTENTS_LADDER)))
                {
                    float hz = ent->s.origin[2] + z_step;
                    if (hz < bot_hit) bot_hit = hz;
                    if (hz > top_hit) top_hit = hz;
                    hit_cnt++;
                }
            }
            if (hit_cnt > 0)
            {
                if (bot_hit > ent->s.origin[2] - 18.0f)
                {
                    best.has_z_bot = true;
                    best.z_bot = bot_hit;
                }
                if (top_hit < ent->s.origin[2] + 38.0f)
                {
                    best.has_z_top = true;
                    best.z_top = top_hit;
                }
            }

            /* Confirm thin_side_only ONLY when the ladder truly has a wider perpendicular face
             * (prevents misclassifying a thin 2u vertical pole/rope!). */
            if (best.thin_side_only)
            {
                vec3_t tang, s1, e1;
                float sgn;
                qboolean wider_perp = false;
                VectorSet(tang, -best.ladder_dir[1], best.ladder_dir[0], 0.0f);
                for (sgn = -1.0f; sgn <= 1.0f && !wider_perp; sgn += 2.0f)
                {
                    float zt = best.has_z_bot ? (best.z_bot + 4.0f) : (ent->s.origin[2] + 8.0f);
                    VectorSet(s1, ent->s.origin[0] + best.ladder_dir[0] * (best.dist + 26.0f) + tang[0] * (18.0f * sgn),
                                  ent->s.origin[1] + best.ladder_dir[1] * (best.dist + 26.0f) + tang[1] * (18.0f * sgn),
                                  zt);
                    VectorSet(e1, s1[0] - tang[0] * (36.0f * sgn), s1[1] - tang[1] * (36.0f * sgn), zt);
                    {
                        trace_t pt = gi.trace(s1, vec3_origin, vec3_origin, e1, ent, CONTENTS_LADDER);
                        if (pt.fraction < 1.0f && (pt.contents & CONTENTS_LADDER))
                            wider_perp = true;
                    }
                }
                if (!wider_perp)
                    best.thin_side_only = false;
            }
        }

        if (out) *out = best;
        return true;
    }

    /* Inside a wide/enclosed CONTENTS_LADDER volume (e.g. team_green_river N403): return true with
     * zero ladder_dir so JB_NavSteer climbs smoothly along wish_dir instead of ramming +X into a shaft wall! */
    if (found_startsolid)
    {
        if (out)
        {
            out->on_ladder = true;
            out->startsolid = true;
        }
        return true;
    }
    return false;
}

static qboolean jb_is_on_ladder_ex(edict_t *ent, vec3_t ladder_dir_out)
{
    jb_ladder_info_t info;
    if (ladder_dir_out)
        VectorClear(ladder_dir_out);
    if (!jb_probe_ladder_info(ent, false, &info))
        return false;
    if (ladder_dir_out)
        VectorCopy(info.ladder_dir, ladder_dir_out);
    return true;
}

static qboolean jb_is_on_ladder(edict_t *ent)
{
    return jb_is_on_ladder_ex(ent, NULL);
}

/* Compute closest-point perpendicular deviation of P from straight segment A->B
 * (returns 2D lateral bend in perp2d_out and total 3D distance in return value) */
static float jb_point_seg_deviation(const vec3_t p, const vec3_t a, const vec3_t b, float *perp2d_out)
{
    vec3_t ab, ap, proj, diff;
    float ab2, t;

    VectorSubtract(b, a, ab);
    VectorSubtract(p, a, ap);
    ab2 = DotProduct(ab, ab);
    if (ab2 < 1.0f)
    {
        if (perp2d_out) *perp2d_out = jb_dist2d(p, a);
        return jb_dist3d(p, a);
    }
    t = DotProduct(ap, ab) / ab2;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    proj[0] = a[0] + t * ab[0];
    proj[1] = a[1] + t * ab[1];
    proj[2] = a[2] + t * ab[2];
    VectorSubtract(p, proj, diff);
    if (perp2d_out)
        *perp2d_out = sqrtf(diff[0] * diff[0] + diff[1] * diff[1]);
    return VectorLength(diff);
}

/* True iff a player can walk smoothly from a -> b via Kingpin's 18u STEPSIZE and walkable
 * sloped terrain/hills (distinguishes stairs, embankments & hill crests from >18u ledges/walls). */
static qboolean jb_can_walk_stairs_between(const vec3_t a, const vec3_t b, edict_t *ent)
{
    vec3_t cur, dir, up, fwd_end, dn_end, mins, maxs;
    float total2d, stepped = 0.0f;
    int iter;

    VectorSubtract(b, a, dir);
    dir[2] = 0.0f;
    total2d = VectorLength(dir);
    if (total2d < 12.0f)
        return (fabsf(b[2] - a[2]) <= 18.5f) ? true : false;
    VectorScale(dir, 1.0f / total2d, dir);

    VectorSet(mins, -14.0f, -14.0f, -24.0f);
    VectorSet(maxs,  14.0f,  14.0f,  32.0f);
    VectorCopy(a, cur);

    for (iter = 0; iter < 48 && stepped < total2d - 1.0f; iter++)
    {
        float seg = total2d - stepped;
        trace_t tr_fwd, tr_dn;
        if (seg > 12.0f) seg = 12.0f;

        VectorCopy(cur, up);
        up[2] += 18.0f;
        VectorMA(up, seg, dir, fwd_end);
        tr_fwd = gi.trace(up, mins, maxs, fwd_end, ent, MASK_PLAYERSOLID);
        if (tr_fwd.startsolid || tr_fwd.fraction < 0.85f)
            return false;

        VectorCopy(tr_fwd.endpos, dn_end);
        dn_end[2] -= 48.0f;
        tr_dn = gi.trace(tr_fwd.endpos, mins, maxs, dn_end, ent, MASK_PLAYERSOLID);
        if (tr_dn.fraction >= 1.0f || tr_dn.plane.normal[2] < 0.65f)
            return false;
        if (tr_dn.endpos[2] - cur[2] > 18.5f || tr_dn.endpos[2] - cur[2] < -28.0f)
            return false;

        VectorCopy(tr_dn.endpos, cur);
        stepped += seg;
    }

    return (jb_dist2d(cur, b) <= 28.0f && fabsf(cur[2] - b[2]) <= 24.0f) ? true : false;
}

static qboolean jb_can_jump_up_ledge(const vec3_t lo, const vec3_t hi, edict_t *ent)
{
    float dz, d2d;
    vec3_t head_end, lift_s, lift_e, hmins, hmaxs, tmins, tmaxs;
    trace_t tr_head, tr_top;

    if (!lo || !hi)
        return false;
    dz = hi[2] - lo[2];
    d2d = jb_dist2d(lo, hi);
    if (dz <= 18.0f || dz > 46.0f || d2d < 16.0f || d2d > 96.0f)
        return false;

    /* Verify vertical headroom above lo to clear the lip */
    VectorCopy(lo, head_end);
    head_end[2] += dz + 4.0f;
    VectorSet(hmins, -15.0f, -15.0f, -16.0f);
    VectorSet(hmaxs,  15.0f,  15.0f,  44.0f);
    tr_head = gi.trace((vec_t *)lo, hmins, hmaxs, head_end, ent, MASK_PLAYERSOLID);
    if (tr_head.startsolid || tr_head.fraction < 0.85f)
        return false;

    /* Verify lifted player hull clears horizontally from lo at hi.z onto hi */
    VectorSet(lift_s, lo[0], lo[1], hi[2] + 2.0f);
    VectorSet(lift_e, hi[0], hi[1], hi[2] + 2.0f);
    VectorSet(tmins, -15.0f, -15.0f, -22.0f);
    VectorSet(tmaxs,  15.0f,  15.0f,  34.0f);
    tr_top = gi.trace(lift_s, tmins, tmaxs, lift_e, ent, MASK_PLAYERSOLID);
    if (tr_top.startsolid)
        return false;
    if (tr_top.fraction >= 0.92f)
        return true;
    if (tr_top.ent && jb_is_untargeted_door(tr_top.ent))
        return true;
    return false;
}

static void jb_link_walk_pair(int from_node, int to_node, edict_t *ent)
{
    float d, d2d, dz;
    byte etype;
    qboolean rev_from_water, stair_reversible = false;

    if (!jb_nav.nodes || from_node < 0 || to_node < 0 || from_node == to_node)
        return;
    /* Never link into lethal trigger_hurt / moving hazard volumes */
    if (JB_NavPointInHazardPush(jb_nav.nodes[to_node].origin))
        return;
    d = jb_dist3d(jb_nav.nodes[from_node].origin, jb_nav.nodes[to_node].origin);
    if (d > 420.0f)
        return;
    d2d = jb_dist2d(jb_nav.nodes[from_node].origin, jb_nav.nodes[to_node].origin);
    dz = jb_nav.nodes[to_node].origin[2] - jb_nav.nodes[from_node].origin[2];
    /* Never create lethal non-water drop-off edges (> 260u down to dry floor) */
    if (dz < -260.0f && !JB_NavNodeIsWater(to_node))
        return;
    /* Allow verified water-jumps out onto low banks/crates, while rejecting sheer water-to-seawall climbs! */
    if (dz > 18.0f && JB_NavNodeIsWater(from_node))
    {
        if (JB_NavCanWaterJumpBetween(jb_nav.nodes[from_node].origin, jb_nav.nodes[to_node].origin, 220.0f))
            jb_nav_add_edge(from_node, to_node, JB_EDGE_JUMP, false);
        return;
    }

    rev_from_water = JB_NavNodeIsWater(to_node);

    /* Check if a downward staircase/ramp walk is genuinely climbable back up!
     * Require jb_can_walk_stairs_between on .nod maps AND for any steep drop (>48u, e.g. team_pv
     * stairwell railing drops N158->N162 dz=-64u!); only allow mild switchback stairs (dz >= -48u)
     * via jb_nod_edge_clear on nav-less maps! */
    if (dz < -18.0f && dz >= -108.0f && !rev_from_water && d2d >= fabsf(dz) * 0.85f)
    {
        if (jb_can_walk_stairs_between(jb_nav.nodes[to_node].origin, jb_nav.nodes[from_node].origin, ent) ||
            (!jb_nav.loaded_nod && dz >= -48.0f && d2d >= fabsf(dz) * 1.15f &&
             jb_nod_edge_clear(jb_nav.nodes[to_node].origin, jb_nav.nodes[from_node].origin)))
        {
            stair_reversible = true;
        }
    }

    /* Ground-walked transitions: NEVER drop a real walked staircase climb! Only classify steep sheer
     * 19..54u crate steps (d2d < dz*1.50f && !walkable stairs) as JB_EDGE_JUMP! */
    if (dz < -56.0f && !stair_reversible)
        etype = JB_EDGE_DROP;
    else if (dz > 18.0f)
    {
        /* Verify straight-line climbability so L-shaped stairwell corners never record wall-clipping
         * upward chord edges (e.g. mid-stair straight through the adjacent balcony wall!). */
        if (jb_can_walk_stairs_between(jb_nav.nodes[from_node].origin, jb_nav.nodes[to_node].origin, ent))
            etype = JB_EDGE_STEP;
        else if (dz <= 46.0f && jb_can_jump_up_ledge(jb_nav.nodes[from_node].origin, jb_nav.nodes[to_node].origin, ent))
            etype = JB_EDGE_JUMP;
        else if (dz <= 54.0f && d2d < dz * 0.80f)
            etype = JB_EDGE_JUMP;
        else
            return;
    }
    else if (fabsf(dz) > 10.0f)
        etype = JB_EDGE_STEP;
    else
        etype = JB_EDGE_WALK;

    /* Detect low-ceiling crouch tunnels/vents/ducts (standing blocked, crouched clear -> JB_EDGE_CROUCH!) */
    if ((etype == JB_EDGE_WALK || etype == JB_EDGE_STEP) &&
        fabsf(dz) <= 18.0f && d <= 260.0f && !rev_from_water && !JB_NavNodeIsWater(from_node) &&
        ((ent && ent->client && (ent->client->ps.pmove.pm_flags & PMF_DUCKED)) || JB_IsExplorePacifist()))
    {
        trace_t tr_st = gi.trace(jb_nav.nodes[from_node].origin, tv(-15.0f, -15.0f, -5.5f), tv(15.0f, 15.0f, 47.0f),
                                 jb_nav.nodes[to_node].origin, ent, MASK_PLAYERSOLID);
        if (tr_st.startsolid || tr_st.fraction < 0.96f)
        {
            trace_t tr_dk = gi.trace(jb_nav.nodes[from_node].origin, tv(-15.0f, -15.0f, -5.5f), tv(15.0f, 15.0f, 23.0f),
                                     jb_nav.nodes[to_node].origin, ent, MASK_PLAYERSOLID);
            if (!tr_dk.startsolid && tr_dk.fraction >= 0.98f)
                etype = JB_EDGE_CROUCH;
        }
    }

    jb_nav_add_edge(from_node, to_node, etype, false);
    if (etype == JB_EDGE_CROUCH)
    {
        jb_nav_add_edge(to_node, from_node, JB_EDGE_CROUCH, false);
    }
    else if (etype == JB_EDGE_WALK || etype == JB_EDGE_STEP)
    {
        if (rev_from_water && -dz > 20.0f)
        {
            if (JB_NavCanWaterJumpBetween(jb_nav.nodes[to_node].origin, jb_nav.nodes[from_node].origin, 220.0f))
                jb_nav_add_edge(to_node, from_node, JB_EDGE_JUMP, false);
            return;
        }
        /* Strictly within Kingpin STEPSIZE (|dz| <= 18u) flat dry-ground trails (incl. doors) AND
         * jb_can_walk_stairs_between-verified stairs are bidirectionally traversable! */
        if ((fabsf(dz) <= 18.0f && !rev_from_water) || stair_reversible)
        {
            jb_nav_add_edge(to_node, from_node, etype, false);
        }
        else if (dz > 18.0f && dz <= 108.0f)
        {
            /* Walking UP a staircase/step is always walkable BACK DOWN! */
            jb_nav_add_edge(to_node, from_node, JB_EDGE_STEP, false);
        }
        else if (dz < -18.0f && dz >= -46.0f && !rev_from_water && !JB_NavNodeIsWater(from_node) &&
                 jb_can_jump_up_ledge(jb_nav.nodes[to_node].origin, jb_nav.nodes[from_node].origin, ent))
        {
            /* Dropped down into a 19..46u sunken grate/recess (e.g. bom_ge_bunker_b3 z=-24 grate!) ->
             * link reverse JB_EDGE_JUMP edge right back up onto the surrounding floor! */
            jb_nav_add_edge(to_node, from_node, JB_EDGE_JUMP, false);
        }
        else
        {
            vec3_t a, b;
            trace_t rtr;
            VectorCopy(jb_nav.nodes[to_node].origin, a); a[2] += 18.0f;
            VectorCopy(jb_nav.nodes[from_node].origin, b); b[2] += 18.0f;
            rtr = gi.trace(a, vec3_origin, vec3_origin, b, ent, MASK_SOLID);
            if ((rtr.fraction == 1.0f || jb_is_untargeted_door(rtr.ent)) &&
                (fabsf(dz) <= 18.0f || (dz > 0.0f && dz <= 112.0f) ||
                 jb_can_walk_stairs_between(jb_nav.nodes[to_node].origin, jb_nav.nodes[from_node].origin, ent)))
                jb_nav_add_edge(to_node, from_node, etype, false);
        }
    }
}

/* Runtime trail auto-stitching: whenever a bot lays down a new ground breadcrumb (or visits a low-degree
 * node with <4 edges), stitch it bidirectionally to up to 4 nearby existing nodes within 280u so two
 * exploring teams meeting in a street or stairwell (e.g. team_rc N174<->N394, team_sr N224<->N62)
 * immediately fuse into a single connected graph! */
static void jb_stitch_nearby_nodes(int nid, edict_t *ent)
{
    int j, stitched = 0;
    vec3_t a;
    if (!jb_nav.nodes || nid < 0 || nid >= jb_nav.num_nodes)
        return;
    if (jb_nav.nodes[nid].type == JB_NODE_AIR || jb_nav.nodes[nid].type == JB_NODE_WATER)
        return;
    VectorCopy(jb_nav.nodes[nid].origin, a);
    if (gi.pointcontents(a) & MASK_WATER)
        return;

    for (j = 0; j < jb_nav.num_nodes && stitched < 6; j++)
    {
        float d, d2d, dz;
        vec3_t b;
        int ei;
        qboolean already = false;

        if (j == nid)
            continue;
        if (jb_nav.nodes[j].type == JB_NODE_AIR || jb_nav.nodes[j].type == JB_NODE_WATER)
            continue;
        VectorCopy(jb_nav.nodes[j].origin, b);
        d = jb_dist3d(a, b);
        if (d < 24.0f || d > 380.0f)
            continue;
        dz = b[2] - a[2];
        if (fabsf(dz) > 240.0f)
            continue;

        for (ei = 0; ei < jb_nav.nodes[nid].num_edges; ei++)
        {
            if (jb_nav.nodes[nid].edges[ei].to == j)
            {
                already = true;
                break;
            }
        }
        if (already)
            continue;
        if (gi.pointcontents(b) & MASK_WATER)
            continue;

        d2d = jb_dist2d(a, b);
        if (jb_nav.loaded_nod)
        {
            /* On verified .nod maps, ONLY stitch strictly flat (|dz|<=18u) direct-walkable chords
             * so cruising paths straighten cleanly WITHOUT ever creating fake vertical crate/ledge climbs! */
            if (fabsf(dz) <= 18.0f && d <= 320.0f && JB_NavCanWalkDirect(ent, a, b))
            {
                jb_nav_add_edge(nid, j, JB_EDGE_WALK, false);
                jb_nav_add_edge(j, nid, JB_EDGE_WALK, false);
                stitched++;
            }
            else if (JB_IsExplorePacifist() && fabsf(dz) <= 18.0f && d <= 240.0f)
            {
                trace_t tr_st = gi.trace(a, tv(-15.0f, -15.0f, -5.5f), tv(15.0f, 15.0f, 47.0f), b, ent, MASK_PLAYERSOLID);
                if (tr_st.startsolid || tr_st.fraction < 0.96f)
                {
                    trace_t tr_dk = gi.trace(a, tv(-15.0f, -15.0f, -5.5f), tv(15.0f, 15.0f, 23.0f), b, ent, MASK_PLAYERSOLID);
                    if (!tr_dk.startsolid && tr_dk.fraction >= 0.98f)
                    {
                        jb_nav_add_edge(nid, j, JB_EDGE_CROUCH, false);
                        jb_nav_add_edge(j, nid, JB_EDGE_CROUCH, false);
                        stitched++;
                    }
                }
            }
            continue;
        }

        if (JB_NavPointInHazardPush(a) || JB_NavPointInHazardPush(b))
            continue;

        if (d2d <= 120.0f && fabsf(dz) >= 44.0f && fabsf(dz) <= 240.0f)
        {
            const vec_t *lo = (dz > 0.0f) ? a : b;
            const vec_t *hi = (dz > 0.0f) ? b : a;
            if (jb_skeleton_ladder_clear(lo, hi))
            {
                jb_nav_add_edge(nid, j, JB_EDGE_LADDER, false);
                jb_nav_add_edge(j, nid, JB_EDGE_LADDER, false);
                stitched++;
                continue;
            }
        }

        if (fabsf(dz) <= 108.0f)
        {
            if (jb_skeleton_edge_clear(a, b))
            {
                byte et_ab = (dz > 14.0f) ? JB_EDGE_STEP : JB_EDGE_WALK;
                byte et_ba = (-dz > 14.0f) ? JB_EDGE_STEP : JB_EDGE_WALK;
                jb_nav_add_edge(nid, j, et_ab, false);
                jb_nav_add_edge(j, nid, et_ba, false);
                stitched++;
            }
            else if (fabsf(dz) <= 18.0f && d <= 240.0f)
            {
                trace_t tr_dk = gi.trace(a, tv(-15.0f, -15.0f, -5.5f), tv(15.0f, 15.0f, 23.0f), b, ent, MASK_PLAYERSOLID);
                if (!tr_dk.startsolid && tr_dk.fraction >= 0.98f)
                {
                    jb_nav_add_edge(nid, j, JB_EDGE_CROUCH, false);
                    jb_nav_add_edge(j, nid, JB_EDGE_CROUCH, false);
                    stitched++;
                }
            }
            else if (fabsf(dz) > 18.0f && fabsf(dz) <= 46.0f && d2d <= 150.0f)
            {
                /* Sunken grates / 19..46u jump-up ledges (e.g. bom_ge_bunker_b3 z=-24 grate!):
                 * verify real jump clearance up onto the higher lip and add JB_EDGE_JUMP! */
                if (dz > 18.0f && jb_can_jump_up_ledge(a, b, ent))
                {
                    jb_nav_add_edge(nid, j, JB_EDGE_JUMP, false);
                    jb_nav_add_edge(j, nid, JB_EDGE_STEP, false);
                    stitched++;
                }
                else if (dz < -18.0f && jb_can_jump_up_ledge(b, a, ent))
                {
                    jb_nav_add_edge(j, nid, JB_EDGE_JUMP, false);
                    jb_nav_add_edge(nid, j, JB_EDGE_STEP, false);
                    stitched++;
                }
            }
            else if (fabsf(dz) >= 24.0f && d2d >= fabsf(dz) * 0.60f)
            {
                /* Directionally verified stairs ONLY — NEVER use || to add an impossible upward cliff edge! */
                qboolean ab_ok = jb_can_walk_stairs_between(a, b, ent);
                qboolean ba_ok = jb_can_walk_stairs_between(b, a, ent);
                if (ab_ok)
                    jb_nav_add_edge(nid, j, (dz > 14.0f) ? JB_EDGE_STEP : JB_EDGE_WALK, false);
                if (ba_ok)
                    jb_nav_add_edge(j, nid, (-dz > 14.0f) ? JB_EDGE_STEP : JB_EDGE_WALK, false);
                if (ab_ok || ba_ok)
                    stitched++;
            }
        }
    }
}

void JB_NavRecordActor(edict_t *ent)
{
    int slot;
    jb_trail_t *tr;
    qboolean on_ground, on_ladder;
    int near_node;
    float spacing = 116.0f;
    byte ntype = JB_NODE_WALK;
    vec3_t pos;

    if (!JB_ModIsPlayerAlive(ent) || ent->movetype == MOVETYPE_NOCLIP)
        return;

    slot = (int)(ent - g_edicts - 1);
    if (slot < 0 || slot >= MAX_CLIENTS)
        return;

    tr = &jb_trails[slot];
    on_ground = (ent->groundentity != NULL);
    on_ladder = jb_is_on_ladder(ent);

    /* Detect teleport / respawn discontinuity immediately on every tick */
    if ((tr->last_node >= 0 || tr->in_air_arc) && jb_dist3d(ent->s.origin, tr->last_pos) > 360.0f)
    {
        tr->last_node = -1;
        tr->jumped_since_node = false;
        tr->in_air_arc = false;
        tr->air_was_jump = false;
        tr->num_air_samples = 0;
        tr->was_on_ground = on_ground;
        tr->was_on_ladder = on_ladder;
        VectorCopy(ent->s.origin, tr->last_pos);
        if (on_ground)
        {
            VectorCopy(ent->s.origin, tr->last_ground_pos);
            VectorCopy(ent->velocity, tr->last_ground_vel);
        }
        return;
    }
    VectorCopy(ent->s.origin, tr->last_pos);

    /* ---------------------------------------------------------------------
     * 1. Frame-accurate ledge-lip takeoff capture (was_on_ground && !on_ground)
     *    + run-up anchor selection (~160..240u behind takeoff) & launch vz
     * --------------------------------------------------------------------- */
    if (tr->was_on_ground && !on_ground && !on_ladder && ent->waterlevel == 0)
    {
        vec3_t v2d;
        float spd;
        int ri, best_ri = -1;
        float best_rsc = 1e9f;

        tr->in_air_arc = true;
        tr->air_was_jump = (ent->velocity[2] > 105.0f) ? true : false;
        tr->takeoff_time = level.time;
        tr->takeoff_vz = ent->velocity[2];
        tr->max_air_vz = ent->velocity[2];
        tr->num_air_samples = 0;

        /* Anchor takeoff right at the exact grounded ledge lip (1 tick before liftoff) */
        if (jb_dist3d(tr->last_ground_pos, ent->s.origin) <= 68.0f)
            VectorCopy(tr->last_ground_pos, tr->takeoff_pos);
        else
            VectorCopy(ent->s.origin, tr->takeoff_pos);

        VectorSet(v2d, ent->velocity[0], ent->velocity[1], 0.0f);
        spd = VectorLength(v2d);
        if (spd < 15.0f)
        {
            VectorSet(v2d, tr->last_ground_vel[0], tr->last_ground_vel[1], 0.0f);
            spd = VectorLength(v2d);
        }
        tr->takeoff_speed = spd;
        tr->takeoff_yaw = (spd > 15.0f) ? JB_AngleMod(vectoyaw(v2d)) : JB_AngleMod(ent->s.angles[YAW]);

        /* Pick aligned run-up anchor (~160..240u back) from recent ground ring buffer */
        VectorCopy(tr->takeoff_pos, tr->takeoff_runup);
        for (ri = 0; ri < tr->runup_ring_count && ri < JB_RUNUP_RING_LEN; ri++)
        {
            float age = level.time - tr->runup_ring_time[ri];
            vec3_t diff;
            float rd2d, rdz, ayaw, aerr, rsc;
            if (age < 0.08f || age > 1.35f)
                continue;
            VectorSubtract(tr->takeoff_pos, tr->runup_ring[ri], diff);
            rdz = fabsf(diff[2]);
            diff[2] = 0.0f;
            rd2d = VectorLength(diff);
            if (rd2d < 64.0f || rd2d > 280.0f || rdz > 96.0f)
                continue;
            ayaw = JB_AngleMod(vectoyaw(diff));
            aerr = fabsf(JB_AngleDiff(ayaw, tr->takeoff_yaw));
            if (aerr > 65.0f)
                continue;
            rsc = fabsf(rd2d - 200.0f) + aerr * 1.5f;
            if (rsc < best_rsc)
            {
                best_rsc = rsc;
                best_ri = ri;
            }
        }
        if (best_ri >= 0)
        {
            VectorCopy(tr->runup_ring[best_ri], tr->takeoff_runup);
        }
        else
        {
            float rad = tr->takeoff_yaw * (JB_PI / 180.0f);
            VectorSet(tr->takeoff_runup,
                      tr->takeoff_pos[0] - cosf(rad) * 180.0f,
                      tr->takeoff_pos[1] - sinf(rad) * 180.0f,
                      tr->takeoff_pos[2]);
        }

        if (jb_dist3d(ent->s.origin, tr->takeoff_pos) >= 8.0f)
        {
            VectorCopy(ent->s.origin, tr->air_samples[0]);
            tr->num_air_samples = 1;
        }
    }

    /* ---------------------------------------------------------------------
     * 2. While airborne: record trajectory points for peak / corner-bend analysis
     * --------------------------------------------------------------------- */
    if (tr->in_air_arc && !on_ground && !on_ladder && ent->waterlevel < 2)
    {
        if (ent->velocity[2] > 105.0f)
            tr->air_was_jump = true;
        if (ent->velocity[2] > tr->max_air_vz)
            tr->max_air_vz = ent->velocity[2];
        if (tr->num_air_samples < JB_MAX_AIR_SAMPLES)
        {
            if (tr->num_air_samples == 0 ||
                jb_dist3d(ent->s.origin, tr->air_samples[tr->num_air_samples - 1]) >= 12.0f)
            {
                VectorCopy(ent->s.origin, tr->air_samples[tr->num_air_samples]);
                tr->num_air_samples++;
            }
        }
        tr->was_on_ground = false;
        tr->was_on_ladder = false;
        return;
    }

    /* ---------------------------------------------------------------------
     * 3. On landing from an airborne arc: commit exact ledge-lip takeoff,
     *    conditional JB_NODE_AIR bend waypoint (blocked chord OR curved trick!),
     *    two-tap double-jump chains, and protected human JB_EDGE_TRICK shortcuts!
     * --------------------------------------------------------------------- */
    if (tr->in_air_arc && (on_ground || on_ladder || ent->waterlevel >= 2))
    {
        vec3_t a, b;
        float d3d, d2d, dz, flight_dt;

        VectorCopy(tr->takeoff_pos, a);
        VectorCopy(ent->s.origin, b);
        d3d = jb_dist3d(a, b);
        d2d = jb_dist2d(a, b);
        dz = b[2] - a[2];
        flight_dt = level.time - tr->takeoff_time;

        tr->in_air_arc = false;

        if (d3d >= 28.0f && d3d <= 640.0f && flight_dt >= 0.05f && flight_dt <= 4.5f)
        {
            vec3_t a_chk, b_chk, mid, mid_dn, chord_v;
            trace_t tr_ray, tr_hull, tr_gap;
            qboolean chord_blocked, has_gap, is_corner_wrap, is_curved_trick, is_real_jump, is_real_drop;
            qboolean is_double_chain = false;
            int best_s = -1, k;
            float best_score = 0.0f, best_perp2d = 0.0f, best_perp3d = 0.0f, bend_deg = 0.0f;

            /* Check whether MASK_SOLID blocks the straight takeoff -> landing chord */
            VectorCopy(a, a_chk); a_chk[2] += 20.0f;
            VectorCopy(b, b_chk); b_chk[2] += 20.0f;
            tr_ray = gi.trace(a_chk, vec3_origin, vec3_origin, b_chk, ent, MASK_SOLID);
            tr_hull = gi.trace(a_chk, tv(-10.0f, -10.0f, -4.0f), tv(10.0f, 10.0f, 20.0f), b_chk, ent, MASK_SOLID);
            chord_blocked = (tr_ray.fraction < 1.0f || tr_hull.fraction < 1.0f) ? true : false;

            /* Check whether a pit/gap exists underneath the jump chord */
            VectorScale(a, 0.5f, mid);
            VectorMA(mid, 0.5f, b, mid);
            mid[2] += 12.0f;
            VectorCopy(mid, mid_dn);
            mid_dn[2] -= 72.0f;
            tr_gap = gi.trace(mid, vec3_origin, vec3_origin, mid_dn, ent, MASK_SOLID);
            {
                float low_z = (a[2] < b[2]) ? a[2] : b[2];
                has_gap = (tr_gap.fraction == 1.0f || tr_gap.endpos[2] < low_z - 36.0f) ? true : false;
            }

            /* Find airborne peak / farthest point off the straight takeoff -> landing chord */
            for (k = 0; k < tr->num_air_samples; k++)
            {
                float perp2d = 0.0f, perp3d, sc;
                if (jb_dist3d(tr->air_samples[k], a) < 24.0f || jb_dist3d(tr->air_samples[k], b) < 24.0f)
                    continue;
                perp3d = jb_point_seg_deviation(tr->air_samples[k], a, b, &perp2d);
                sc = perp2d * 1.25f + perp3d * 0.55f;
                if (sc > best_score)
                {
                    best_score = sc;
                    best_perp2d = perp2d;
                    best_perp3d = perp3d;
                    best_s = k;
                }
            }

            /* Measure launch-to-landing heading bend for curved / spinning ramp jumps */
            VectorSubtract(b, a, chord_v);
            chord_v[2] = 0.0f;
            if (VectorLength(chord_v) >= 36.0f)
            {
                float chord_yaw = JB_AngleMod(vectoyaw(chord_v));
                bend_deg = fabsf(JB_AngleDiff(tr->takeoff_yaw, chord_yaw));
                if (best_s >= 0)
                {
                    vec3_t exit_v;
                    VectorSubtract(b, tr->air_samples[best_s], exit_v);
                    exit_v[2] = 0.0f;
                    if (VectorLength(exit_v) >= 24.0f)
                    {
                        float b2 = fabsf(JB_AngleDiff(tr->takeoff_yaw, JB_AngleMod(vectoyaw(exit_v))));
                        if (b2 > bend_deg)
                            bend_deg = b2;
                    }
                }
            }

            is_corner_wrap = (chord_blocked && best_s >= 0 && d2d >= 56.0f && best_perp3d >= 18.0f) ? true : false;
            /* Phase 1C: Commit JB_NODE_AIR bend waypoint for curved/spinning trick jumps even with clear chord! */
            is_curved_trick = (tr->air_was_jump && best_s >= 0 && d2d >= 56.0f &&
                               (best_perp2d >= 28.0f || bend_deg >= 50.0f) &&
                               (dz >= 26.0f || tr->max_air_vz >= 300.0f || (d2d >= 180.0f && dz >= -24.0f)))
                              ? true : false;

            /* Never record JB_EDGE_JUMP for a hop up walkable stairs (16-18u risers)! */
            if (tr->air_was_jump && !has_gap && !is_corner_wrap && !is_curved_trick &&
                jb_can_walk_stairs_between(a, b, ent))
            {
                is_real_jump = false;
            }
            else
            {
                is_real_jump = (tr->air_was_jump && (dz > 18.0f || has_gap || is_corner_wrap || is_curved_trick || d2d >= 130.0f)) ? true : false;
            }
            is_real_drop = (!tr->air_was_jump && (dz < -48.0f || is_corner_wrap)) ? true : false;

            /* Detect two-tap double-jump chain (<= 0.65s between hop 1 start and hop 2 takeoff) */
            if (tr->air_was_jump && tr->has_prev_hop &&
                (tr->takeoff_time - tr->prev_hop_land_t) <= 0.36f &&
                (tr->takeoff_time - tr->prev_hop_start_t) <= 0.65f &&
                tr->prev_hop_takeoff_node >= 0 && tr->prev_hop_takeoff_node < jb_nav.num_nodes)
            {
                float tot_dz = b[2] - tr->prev_hop_takeoff[2];
                float tot_d2d = jb_dist2d(tr->prev_hop_takeoff, b);
                if (tot_dz > 52.0f || (tot_d2d > 210.0f && tot_dz >= -24.0f))
                {
                    is_double_chain = true;
                    is_real_jump = true;
                }
            }

            if (is_real_jump || is_real_drop)
            {
                int takeoff_node, landing_node;
                byte etype = is_real_jump ? JB_EDGE_JUMP : JB_EDGE_DROP;
                qboolean is_trick_jump = false;
                byte trick_subtype = JB_TRICK_NONE;
                qboolean is_human = !JB_IsBot(ent);

                /* Anchor exact ledge-lip takeoff node (within 36u reuse radius so lip stays crisp!) */
                takeoff_node = JB_NavFindNearestNode(a, 36.0f, true, ent);
                if (takeoff_node < 0)
                    takeoff_node = jb_nav_add_node(a, is_real_jump ? JB_NODE_JUMP : JB_NODE_DROP, JB_NF_VERIFIED);
                else if (is_real_jump && jb_nav.nodes[takeoff_node].type == JB_NODE_WALK)
                    jb_nav.nodes[takeoff_node].type = JB_NODE_JUMP;

                if (takeoff_node >= 0 && tr->last_node >= 0 && tr->last_node != takeoff_node)
                    jb_link_walk_pair(tr->last_node, takeoff_node, ent);

                /* Anchor landing node */
                landing_node = JB_NavFindNearestNode(b, 48.0f, true, ent);
                if (landing_node < 0)
                {
                    byte ltype = on_ladder ? JB_NODE_LADDER : (ent->waterlevel >= 2 ? JB_NODE_WATER : JB_NODE_WALK);
                    landing_node = jb_nav_add_node(b, ltype, JB_NF_VERIFIED);
                }
                else
                {
                    jb_nav.nodes[landing_node].flags |= JB_NF_VERIFIED;
                    if (jb_nav.nodes[landing_node].visits < 60000)
                        jb_nav.nodes[landing_node].visits++;
                    jb_nav.nodes[landing_node].last_visit = level.time;
                }

                if (is_real_jump && !on_ladder && ent->waterlevel == 0 && tr->max_air_vz <= 520.0f)
                {
                    if (is_double_chain)
                    {
                        is_trick_jump = true;
                        trick_subtype = JB_TRICK_DOUBLE;
                    }
                    else if (is_curved_trick)
                    {
                        is_trick_jump = true;
                        trick_subtype = JB_TRICK_CURVED_RAMP;
                    }
                    else if ((tr->max_air_vz > 300.0f || dz > 52.0f) && dz <= 122.0f && dz >= -32.0f)
                    {
                        is_trick_jump = true;
                        trick_subtype = JB_TRICK_RAMP;
                    }
                    else if (d2d > 210.0f && dz >= -24.0f && tr->takeoff_speed >= 260.0f)
                    {
                        is_trick_jump = true;
                        trick_subtype = JB_TRICK_STRAFE;
                    }
                }

                if (is_trick_jump && landing_node >= 0)
                {
                    jb_trick_meta_t tmeta;
                    int t_from = is_double_chain ? tr->prev_hop_takeoff_node : takeoff_node;
                    int air_node = -1;

                    memset(&tmeta, 0, sizeof(tmeta));
                    tmeta.subtype = trick_subtype;
                    tmeta.from_jbt = 0;
                    if (is_double_chain)
                    {
                        VectorCopy(tr->prev_hop_runup, tmeta.runup_pos);
                        VectorCopy(tr->prev_hop_takeoff, tmeta.takeoff_pos);
                        VectorCopy(tr->prev_hop_land, tmeta.apex_pos);
                        VectorCopy(b, tmeta.landing_pos);
                        tmeta.launch_yaw = tr->prev_hop_yaw;
                        tmeta.launch_speed = tr->prev_hop_speed;
                        tmeta.launch_vz = tr->prev_hop_vz;
                    }
                    else
                    {
                        VectorCopy(tr->takeoff_runup, tmeta.runup_pos);
                        VectorCopy(a, tmeta.takeoff_pos);
                        if (best_s >= 0)
                            VectorCopy(tr->air_samples[best_s], tmeta.apex_pos);
                        else
                        {
                            VectorScale(a, 0.5f, tmeta.apex_pos);
                            VectorMA(tmeta.apex_pos, 0.5f, b, tmeta.apex_pos);
                            tmeta.apex_pos[2] += 36.0f;
                        }
                        VectorCopy(b, tmeta.landing_pos);
                        tmeta.launch_yaw = tr->takeoff_yaw;
                        tmeta.launch_speed = tr->takeoff_speed;
                        tmeta.launch_vz = tr->max_air_vz;
                    }
                    if (is_human && ent->client && ent->client->pers.netname[0])
                        jb_trick_add_performer_hash(&tmeta, JB_HashSlug(ent->client->pers.netname));

                    if ((is_corner_wrap || is_curved_trick || is_double_chain) &&
                        jb_dist3d(tmeta.apex_pos, tmeta.takeoff_pos) >= 24.0f &&
                        jb_dist3d(tmeta.apex_pos, b) >= 24.0f)
                    {
                        air_node = jb_nav_find_nearest_ex(tmeta.apex_pos, 48.0f, false, NULL, true);
                        if (air_node < 0)
                            air_node = jb_nav_add_node(tmeta.apex_pos, JB_NODE_AIR, JB_NF_VERIFIED);
                    }
                    if (t_from >= 0 && t_from != landing_node)
                        JB_NavAddTrickEdge(t_from, air_node, landing_node, &tmeta, is_human);
                }
                else if (takeoff_node >= 0 && landing_node >= 0 && takeoff_node != landing_node)
                {
                    if (is_corner_wrap || is_curved_trick)
                    {
                        /* Conditional mid-air bend node on blocked chord OR curved trick arc */
                        vec3_t air_pt, to_land;
                        int air_node;
                        float land_yaw;

                        VectorCopy(tr->air_samples[best_s], air_pt);
                        air_node = jb_nav_find_nearest_ex(air_pt, 48.0f, false, NULL, true);
                        if (air_node < 0)
                            air_node = jb_nav_add_node(air_pt, JB_NODE_AIR, JB_NF_VERIFIED);
                        else
                        {
                            jb_nav.nodes[air_node].flags |= JB_NF_VERIFIED;
                            if (jb_nav.nodes[air_node].visits < 60000)
                                jb_nav.nodes[air_node].visits++;
                            jb_nav.nodes[air_node].last_visit = level.time;
                        }

                        if (air_node >= 0 && air_node != takeoff_node && air_node != landing_node)
                        {
                            VectorSubtract(b, air_pt, to_land);
                            to_land[2] = 0.0f;
                            land_yaw = (VectorLength(to_land) > 4.0f) ? JB_AngleMod(vectoyaw(to_land)) : tr->takeoff_yaw;
                            jb_nav_add_edge_ex(takeoff_node, air_node, JB_EDGE_JUMP, false, tr->takeoff_yaw, tr->takeoff_speed);
                            jb_nav_add_edge_ex(air_node, landing_node, JB_EDGE_JUMP, false, land_yaw, tr->takeoff_speed);
                        }
                        else
                        {
                            jb_nav_add_edge_ex(takeoff_node, landing_node, etype, false, tr->takeoff_yaw, tr->takeoff_speed);
                        }
                    }
                    else
                    {
                        /* Unblocked jump/drop: direct lip -> landing edge with zero floating air spam */
                        jb_nav_add_edge_ex(takeoff_node, landing_node, etype, false, tr->takeoff_yaw, tr->takeoff_speed);
                    }
                }

                /* Save hop 1 metadata for potential two-tap double-jump chain (<= 0.65s) */
                if (tr->air_was_jump && !is_double_chain && on_ground && takeoff_node >= 0 && dz >= 8.0f && dz <= 58.0f)
                {
                    tr->has_prev_hop = true;
                    tr->prev_hop_start_t = tr->takeoff_time;
                    tr->prev_hop_land_t = level.time;
                    VectorCopy(tr->takeoff_runup, tr->prev_hop_runup);
                    VectorCopy(a, tr->prev_hop_takeoff);
                    VectorCopy(b, tr->prev_hop_land);
                    tr->prev_hop_yaw = tr->takeoff_yaw;
                    tr->prev_hop_speed = tr->takeoff_speed;
                    tr->prev_hop_vz = tr->max_air_vz;
                    tr->prev_hop_takeoff_node = takeoff_node;
                }
                else
                {
                    tr->has_prev_hop = false;
                }

                if (landing_node >= 0)
                {
                    tr->last_node = landing_node;
                    tr->jumped_since_node = false;
                    tr->last_sample_time = level.time;
                }
                tr->num_air_samples = 0;
                tr->air_was_jump = false;
                tr->was_on_ground = on_ground;
                tr->was_on_ladder = on_ladder;
                if (on_ground)
                {
                    VectorCopy(ent->s.origin, tr->last_ground_pos);
                    VectorCopy(ent->velocity, tr->last_ground_vel);
                }
                return;
            }
        }
        tr->has_prev_hop = false;
        tr->num_air_samples = 0;
        tr->air_was_jump = false;
    }

    /* Always refresh exact grounded lip position & run-up ring buffer while on ground */
    if (on_ground)
    {
        VectorCopy(ent->s.origin, tr->last_ground_pos);
        VectorCopy(ent->velocity, tr->last_ground_vel);
        if (level.time - tr->last_runup_sample_time >= 0.06f)
        {
            VectorCopy(ent->s.origin, tr->runup_ring[tr->runup_ring_head]);
            tr->runup_ring_time[tr->runup_ring_head] = level.time;
            tr->runup_ring_head = (tr->runup_ring_head + 1) % JB_RUNUP_RING_LEN;
            if (tr->runup_ring_count < JB_RUNUP_RING_LEN)
                tr->runup_ring_count++;
            tr->last_runup_sample_time = level.time;
        }
        if (tr->has_prev_hop && (level.time - tr->prev_hop_land_t) > 0.40f)
            tr->has_prev_hop = false;
    }

    /* Throttle ordinary walk / ladder / water breadcrumb sampling to ~5.5 Hz */
    if (level.time - tr->last_sample_time < 0.18f)
    {
        tr->was_on_ground = on_ground;
        tr->was_on_ladder = on_ladder;
        return;
    }
    tr->last_sample_time = level.time;

    /* Only drop normal trail nodes on stable ground, ladders, or water */
    if (!on_ground && !on_ladder && ent->waterlevel == 0)
    {
        tr->was_on_ground = false;
        tr->was_on_ladder = false;
        return;
    }

    VectorCopy(ent->s.origin, pos);
    if (on_ladder)
    {
        ntype = JB_NODE_LADDER;
        spacing = 64.0f;
    }
    else if (ent->waterlevel >= 2)
    {
        ntype = JB_NODE_WATER;
        spacing = 96.0f;
    }

    near_node = JB_NavFindNearestNode(pos, spacing, true, ent);
    {
        qboolean created_new = false;
        float prev_visit = 0.0f;
        if (near_node < 0)
        {
            near_node = jb_nav_add_node(pos, ntype, JB_NF_VERIFIED);
            created_new = (near_node >= 0) ? true : false;
        }
        else
        {
            prev_visit = jb_nav.nodes[near_node].last_visit;
            jb_nav.nodes[near_node].flags |= JB_NF_VERIFIED;
            if (jb_nav.nodes[near_node].visits < 60000)
                jb_nav.nodes[near_node].visits++;
            jb_nav.nodes[near_node].last_visit = level.time;
        }

        if (near_node >= 0 && tr->last_node >= 0 && near_node != tr->last_node)
        {
            if (on_ladder || tr->was_on_ladder || jb_nav.nodes[near_node].type == JB_NODE_LADDER)
                jb_nav_add_edge(tr->last_node, near_node, JB_EDGE_LADDER, false);
            else if (on_ground && ent->client && (ent->client->ps.pmove.pm_flags & PMF_DUCKED) &&
                     fabsf(jb_nav.nodes[near_node].origin[2] - jb_nav.nodes[tr->last_node].origin[2]) <= 22.0f &&
                     jb_dist3d(jb_nav.nodes[near_node].origin, jb_nav.nodes[tr->last_node].origin) <= 260.0f &&
                     (gi.trace(pos, tv(-15.0f, -15.0f, -24.0f), tv(15.0f, 15.0f, 47.0f), pos, ent, MASK_PLAYERSOLID).startsolid))
            {
                jb_nav_add_edge(tr->last_node, near_node, JB_EDGE_CROUCH, false);
                jb_nav_add_edge(near_node, tr->last_node, JB_EDGE_CROUCH, false);
            }
            else
                jb_link_walk_pair(tr->last_node, near_node, ent);
        }

        if (near_node >= 0 && !on_ladder && ntype == JB_NODE_WALK &&
            (created_new || (jb_nav.nodes[near_node].num_edges < 4 && (level.time - prev_visit) >= 2.0f)))
        {
            jb_stitch_nearby_nodes(near_node, ent);
        }
    }

    if (near_node >= 0)
    {
        tr->last_node = near_node;
        tr->jumped_since_node = false;
    }
    tr->was_on_ground = on_ground;
    tr->was_on_ladder = on_ladder;
}

/* =========================================================================
 * Honest Sight Discovery & Item Respawn Tracking
 * ========================================================================= */
void JB_NavScanSight(edict_t *bot_ent, jb_bot_t *b)
{
    vec3_t eye;
    int i;

    if (!bot_ent || !b)
        return;

    VectorCopy(bot_ent->s.origin, eye);
    eye[2] += bot_ent->viewheight;

    for (i = 0; i < jb_nav.num_items; i++)
    {
        jb_known_item_t *it = &jb_nav.items[i];
        float d;
        vec3_t target;
        trace_t tr;
        qboolean live_avail;

        if (!it->ent || !it->ent->inuse)
            continue;

        d = jb_dist3d(bot_ent->s.origin, it->origin);
        {
            float max_sight = (it->kind == JB_ITEM_HMG || it->kind == JB_ITEM_HMG_COOLING ||
                               it->kind == JB_ITEM_ARMOR_HEAVY) ? 1450.0f : 1150.0f;
            if (d > max_sight)
                continue;
        }

        if (!gi.inPVS(eye, it->origin))
            continue;

        VectorCopy(it->origin, target);
        target[2] += 14.0f;
        tr = gi.trace(eye, vec3_origin, vec3_origin, target, bot_ent, MASK_SOLID);
        if (tr.fraction < 1.0f && tr.ent != it->ent)
            continue;
        if (JB_NavLineBlockedByOpaqueWater(eye, target, bot_ent))
            continue;

        /* Bot genuinely sees this item/landmark! */
        if (!it->discovered)
        {
            it->discovered = 1;
            jb_nav.dirty = true;
        }
        b->item_seen[i] = 1;
        it->last_seen_time = level.time;

        /* Ensure a node sits close to discovered fixtures with strict same-floor LOS (<=104u vertical cap!) */
        if (it->nearest_node < 0 || it->nearest_node >= jb_nav.num_nodes)
        {
            int nid = JB_NavFindNearestNode(it->origin, 180.0f, true, it->ent);
            if (nid >= 0 && fabsf(jb_nav.nodes[nid].origin[2] - it->origin[2]) > 104.0f)
                nid = -1;
            if (nid < 0 && d < 160.0f && fabsf(bot_ent->s.origin[2] - it->origin[2]) <= 48.0f &&
                JB_NavCanWalkDirect(bot_ent, bot_ent->s.origin, it->origin))
            {
                nid = jb_nav_add_node(it->origin, JB_NODE_ITEM, JB_NF_VERIFIED);
            }
            it->nearest_node = nid;
        }

        if (it->kind == JB_ITEM_SAFE_DRAGONS || it->kind == JB_ITEM_SAFE_NIKKI || it->kind == JB_ITEM_CASH_SPAWN)
        {
            it->available = 1;
        }
        else
        {
            live_avail = (it->ent->solid != SOLID_NOT && !(it->ent->svflags & SVF_NOCLIENT));
            if (it->available && !live_avail)
            {
                /* Item was taken since we last saw it! Estimate respawn time. */
                it->next_expected_spawn = level.time + it->respawn_interval;
            }
            else if (!it->available && live_avail && it->next_expected_spawn > 0.0f)
            {
                /* Item respawned! */
                it->next_expected_spawn = 0.0f;
            }
            it->available = live_avail ? 1 : 0;
        }
    }
}

/* =========================================================================
 * Taboo Node Management (Prevents Retrying Broken/Blocked Spots)
 * ========================================================================= */
void JB_NavAddTaboo(jb_bot_t *b, int node, float duration)
{
    int i, slot = 0;
    float earliest = 1e9f;

    if (!b || node < 0)
        return;
    /* Never lock bots out of a canal/pit ladder exit for 20+ seconds! */
    if (jb_nav.nodes && node < jb_nav.num_nodes &&
        jb_nav.nodes[node].type == JB_NODE_LADDER && duration > 3.0f)
    {
        duration = 3.0f;
    }

    for (i = 0; i < JB_MAX_TABOO; i++)
    {
        if (b->taboo[i].node == node)
        {
            b->taboo[i].expire_time = level.time + duration;
            return;
        }
        if (b->taboo[i].expire_time < level.time)
        {
            slot = i;
            break;
        }
        if (b->taboo[i].expire_time < earliest)
        {
            earliest = b->taboo[i].expire_time;
            slot = i;
        }
    }
    b->taboo[slot].node = node;
    b->taboo[slot].expire_time = level.time + duration;
}

qboolean JB_NavIsTaboo(const jb_bot_t *b, int node)
{
    int i;
    if (!b || node < 0)
        return false;
    for (i = 0; i < JB_MAX_TABOO; i++)
    {
        if (b->taboo[i].node == node && b->taboo[i].expire_time > level.time)
            return true;
    }
    return false;
}

/* =========================================================================
 * Per-Bot Unreachable Goal Blacklist & Rolling Box-Trap Helper
 * ========================================================================= */
void JB_NavBlacklistGoal(jb_bot_t *b, int item_idx, edict_t *ent, const vec3_t pos, float duration)
{
    int i, slot = 0;
    float earliest = 1e9f;

    if (!b)
        return;

    for (i = 0; i < JB_MAX_BAD_GOALS; i++)
    {
        if (b->bad_goals[i].expire_time > level.time &&
            ((item_idx >= 0 && b->bad_goals[i].item_idx == item_idx) ||
             (ent && b->bad_goals[i].ent == ent) ||
             (pos && jb_dist3d(b->bad_goals[i].pos, pos) < 96.0f)))
        {
            b->bad_goals[i].expire_time = level.time + duration;
            return;
        }
        if (b->bad_goals[i].expire_time <= level.time)
        {
            slot = i;
            break;
        }
        if (b->bad_goals[i].expire_time < earliest)
        {
            earliest = b->bad_goals[i].expire_time;
            slot = i;
        }
    }

    b->bad_goals[slot].item_idx = item_idx;
    b->bad_goals[slot].ent = ent;
    if (pos)
        VectorCopy(pos, b->bad_goals[slot].pos);
    else
        VectorClear(b->bad_goals[slot].pos);
    b->bad_goals[slot].expire_time = level.time + duration;
}

qboolean JB_NavIsGoalBlacklisted(const jb_bot_t *b, int item_idx, const edict_t *ent, const vec3_t pos)
{
    int i;
    if (!b)
        return false;
    for (i = 0; i < JB_MAX_BAD_GOALS; i++)
    {
        if (b->bad_goals[i].expire_time <= level.time)
            continue;
        if (item_idx >= 0 && b->bad_goals[i].item_idx == item_idx)
            return true;
        if (ent && b->bad_goals[i].ent == ent)
            return true;
        if (pos && jb_dist3d(b->bad_goals[i].pos, pos) < 96.0f)
            return true;
    }
    return false;
}

void JB_NavResetBoxTrap(jb_bot_t *b, const vec3_t origin)
{
    if (!b)
        return;
    b->box_hist_head = 0;
    b->box_hist_count = 0;
    b->box_hist_time = level.time;
    if (origin)
        VectorCopy(origin, b->box_last_pos);
}

void JB_NavResetMacroLoop(jb_bot_t *b, const vec3_t origin)
{
    if (!b)
        return;
    b->macro_hist_head = 0;
    b->macro_hist_count = 0;
    b->macro_hist_time = level.time;
    b->goal_best_dist = 1e9f;
    b->goal_progress_time = level.time;
    if (origin)
        VectorCopy(origin, b->macro_last_pos);
}

/* Wide same-floor graph re-entry finder when a bot wanders into a sparsely-noded courtyard/room
 * (>220u from any nav node, so cur_node == -1 and A* cannot start): finds the best reachable
 * connected graph node up to 1200u away so A* can route the bot cleanly back out! */
int JB_NavFindGraphReentryNode(edict_t *bot_ent, const jb_bot_t *b, const vec3_t goal_pos, int goal_node)
{
    int i, best = -1;
    float best_sc = -1e9f;
    vec3_t eye;
    float cur_goal_d = 0.0f;

    if (!bot_ent || !jb_nav.nodes || jb_nav.num_nodes <= 0)
        return -1;

    VectorCopy(bot_ent->s.origin, eye);
    eye[2] += 18.0f;
    if (goal_pos)
        cur_goal_d = jb_dist3d(bot_ent->s.origin, goal_pos);

    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        const jb_node_t *nd = &jb_nav.nodes[i];
        float d2, dz, sc;
        vec3_t n_eye;
        trace_t tr;
        qboolean has_los;

        if (nd->type == JB_NODE_AIR || nd->num_edges <= 0)
            continue;
        if (!JB_NavEntInDeepWater(bot_ent) && nd->type == JB_NODE_WATER)
            continue;
        if (b && JB_NavIsTaboo(b, i))
            continue;

        dz = fabsf(nd->origin[2] - bot_ent->s.origin[2]);
        if (dz > 96.0f)
            continue;
        d2 = jb_dist2d(bot_ent->s.origin, nd->origin);
        if (d2 > 1200.0f)
            continue;

        VectorCopy(nd->origin, n_eye);
        n_eye[2] += 18.0f;
        has_los = false;
        if (gi.trace)
        {
            tr = gi.trace(eye, vec3_origin, vec3_origin, n_eye, bot_ent, MASK_SOLID);
            if (tr.fraction >= 0.96f)
                has_los = true;
            else if (tr.ent && tr.ent->inuse && tr.ent->classname &&
                     (!strcmp(tr.ent->classname, "func_door") || !strcmp(tr.ent->classname, "func_door_rotating")))
                has_los = true;
        }
        else
        {
            has_los = true;
        }
        if (!has_los && d2 > 480.0f)
            continue;

        sc = (has_los ? 600.0f : 0.0f) - d2 * 0.85f - dz * 2.0f + (float)nd->num_edges * 16.0f;
        if (has_los && d2 <= 520.0f && JB_NavCanWalkDirect(bot_ent, bot_ent->s.origin, nd->origin))
            sc += 240.0f;
        if (goal_pos && jb_dist3d(nd->origin, goal_pos) < cur_goal_d)
            sc += 110.0f;
        if (goal_node >= 0 && i == goal_node)
            sc += 180.0f;

        if (sc > best_sc)
        {
            best_sc = sc;
            best = i;
        }
    }
    return best;
}

/* =========================================================================
 * Fast A* Pathfinding over Dynamically Grown Graph + Soft .nod Hints
 * ========================================================================= */
static void heap_push(int *hsize, int node)
{
    int i;
    if (!jb_astar_heap_ensure(*hsize + 2))
        return;
    i = ++(*hsize);
    while (i > 1)
    {
        int p = i >> 1;
        if (astar_f[astar_heap[p]] <= astar_f[node])
            break;
        astar_heap[i] = astar_heap[p];
        i = p;
    }
    astar_heap[i] = node;
}

static int heap_pop(int *hsize)
{
    int top = astar_heap[1];
    int last = astar_heap[(*hsize)--];
    int i = 1;
    while ((i << 1) <= *hsize)
    {
        int c = i << 1;
        if (c + 1 <= *hsize && astar_f[astar_heap[c + 1]] < astar_f[astar_heap[c]])
            c++;
        if (astar_f[last] <= astar_f[astar_heap[c]])
            break;
        astar_heap[i] = astar_heap[c];
        i = c;
    }
    if (*hsize > 0)
        astar_heap[i] = last;
    return top;
}

int JB_NavFindPath(jb_bot_t *b, int start_node, int goal_node, int *out_path, int max_path)
{
    int hsize = 0;
    int expansions = 0;
    int max_expansions;
    int best_partial = start_node;
    float start_h, best_h = 1e9f;
    qboolean start_in_water, goal_in_water, allow_water;

    if (!jb_nav.nodes || start_node < 0 || goal_node < 0 ||
        start_node >= jb_nav.num_nodes || goal_node >= jb_nav.num_nodes)
        return 0;

    if (start_node == goal_node)
    {
        out_path[0] = goal_node;
        return 1;
    }

    start_in_water = JB_NavNodeIsWater(start_node);
    goal_in_water = JB_NavNodeIsWater(goal_node);
    allow_water = goal_in_water;
    if (!allow_water && b)
    {
        if (b->water_escape_active)
            allow_water = true;
        else if ((b->goal_type == JB_GOAL_ITEM || b->goal_type == JB_GOAL_BM_CASH_DROP) &&
                 gi.pointcontents && (gi.pointcontents(b->goal_pos) & MASK_WATER))
            allow_water = true;
    }

    if (!jb_astar_ensure_cap(jb_nav.num_nodes))
        return 0;
    if (!jb_astar_heap_ensure(jb_nav.num_nodes + 16))
        return 0;

    /* Scale expansion budget dynamically with graph size (>= 2500 for large multi-story maps) */
    max_expansions = jb_nav.num_nodes * 2;
    if (max_expansions < 2500) max_expansions = 2500;
    if (max_expansions > 24000) max_expansions = 24000;

    memset(astar_state, 0, (size_t)jb_nav.num_nodes);
    start_h = jb_dist3d(jb_nav.nodes[start_node].origin, jb_nav.nodes[goal_node].origin);
    astar_g[start_node] = 0.0f;
    astar_f[start_node] = start_h;
    astar_parent[start_node] = -1;
    astar_state[start_node] = 1;
    heap_push(&hsize, start_node);
    best_h = start_h;

    while (hsize > 0 && expansions < max_expansions)
    {
        int cur = heap_pop(&hsize);
        jb_node_t *cn;
        int i;

        if (astar_state[cur] == 2)
            continue;
        astar_state[cur] = 2;
        expansions++;

        if (cur == goal_node)
        {
            best_partial = cur;
            break;
        }

        cn = &jb_nav.nodes[cur];
        for (i = 0; i < cn->num_edges; i++)
        {
            jb_edge_t *e = &cn->edges[i];
            int nxt = e->to;
            float cost, ng, h;

            if (nxt < 0 || nxt >= jb_nav.num_nodes || astar_state[nxt] == 2)
                continue;
            /* Skip repeatedly failing edges (NEVER skip JB_EF_PROTECTED trick edges globally!) */
            if (!(e->flags & JB_EF_PROTECTED) &&
                ((e->is_hint && e->failures >= 2) ||
                 (!e->is_hint && e->failures >= 3 && e->failures >= e->successes * 2)))
                continue;

            cost = e->dist > 16.0f ? e->dist : 16.0f;
            if (e->move_type == JB_EDGE_TRICK)
            {
                const jb_trick_meta_t *tm = (e->trick_idx >= 0 && e->trick_idx < jb_nav.num_tricks)
                    ? &jb_nav.tricks[e->trick_idx] : NULL;
                if (b)
                {
                    if (e->trick_idx >= 0 && JB_NavIsTrickTaboo(b, e->trick_idx))
                        continue; /* Per-bot 15s whiff taboo -> cleanly take standard stairs */
                    if (JB_IsExplorePacifist())
                    {
                        /* Pacifist full-map explorers actively test and link trick jumps regardless of persona! */
                        cost *= 0.72f;
                    }
                    else
                    {
                        float mtech = b->profile.movement_tech;
                        qboolean is_sig = (tm && JB_NavTrickHasPerformer(tm, b->profile.slug)) ? true : false;
                        if (mtech < 0.35f && !is_sig)
                            continue; /* Grounded / low-tech personas take standard stairs */
                        if (tm && (tm->subtype == JB_TRICK_CURVED_RAMP || tm->subtype == JB_TRICK_DOUBLE) &&
                            mtech < 0.50f && !is_sig)
                            continue;
                        if (is_sig)
                            cost *= 0.68f; /* Strong preference for persona's own signature map tricks */
                        else if (mtech >= 0.60f && (!tm || tm->subtype != JB_TRICK_DOUBLE))
                            cost *= 0.80f; /* High movement-tech specialists actively use ramp/curved/gap shortcuts */
                        else
                            cost *= 1.10f;
                        /* Cash carriers banking home prefer reliable ramps/stairs over risky trick-jump whiffs */
                        if (b->goal_type == JB_GOAL_BM_DEPOSIT)
                            cost *= is_sig ? 1.35f : 2.20f;
                    }
                }
            }
            else
            {
                if (e->is_hint)
                    cost *= 1.65f; /* Prefer verified walked trails over .nod hints */
                if (e->failures > 0)
                    cost *= (1.0f + e->failures * 3.5f);
                if (JB_IsExplorePacifist())
                {
                    if (e->move_type == JB_EDGE_CROUCH || e->move_type == JB_EDGE_LADDER)
                        cost *= 0.72f;
                    else if (e->move_type == JB_EDGE_JUMP)
                        cost *= 0.74f;
                }
                else
                {
                    if (e->move_type == JB_EDGE_CROUCH)
                        cost *= 1.12f;
                    if (e->move_type == JB_EDGE_JUMP)
                        cost *= 1.15f;
                    if (e->move_type == JB_EDGE_LADDER)
                        cost *= 1.35f;
                }
            }
            if (b && JB_NavIsTaboo(b, nxt))
                cost += 2200.0f;

            /* Refuse routing through lethal trigger_hurt / moving train hazards or lethal >480u dry drops! */
            if (JB_NavPointInHazardPush(jb_nav.nodes[nxt].origin))
                continue;
            if (e->move_type == JB_EDGE_DROP &&
                (jb_nav.nodes[cur].origin[2] - jb_nav.nodes[nxt].origin[2]) > 480.0f &&
                !JB_NavNodeIsWater(nxt))
                continue;

            /* Penalize nav edges passing through active Molotov ground fire unless payoff justifies braving it */
            jb_refresh_fire_cache();
            if (jb_fire_count > 0)
            {
                edict_t *be = NULL;
                qboolean brave = false;
                if (b && g_edicts)
                {
                    int bslot = (int)(b - jb_bots);
                    if (bslot >= 0 && bslot < MAX_CLIENTS)
                    {
                        be = g_edicts + 1 + bslot;
                        brave = JB_ShouldBraveFire(be, b);
                    }
                }
                if (!brave)
                {
                    vec3_t mid_e;
                    VectorAdd(jb_nav.nodes[cur].origin, jb_nav.nodes[nxt].origin, mid_e);
                    VectorScale(mid_e, 0.5f, mid_e);
                    if (JB_NavPointNearFire(jb_nav.nodes[nxt].origin, 76.0f, NULL, NULL) ||
                        JB_NavPointNearFire(mid_e, 72.0f, NULL, NULL))
                    {
                        cost += 950.0f;
                    }
                }
            }

            /* Water-avoidance routing policy (demo-backed: humans use dry/bridge paths 98.7% on team_green_river!):
             *   - Strongly deter entering or swimming through water on dry-to-dry routes unless essential.
             *   - When already in water (start_in_water), reward immediate dry/ladder exits & penalize swimming along canal.
             *   - When goal itself is in water (e.g. dropped cash/item) or during deliberate opaque-water escape, relax penalty. */
            {
                qboolean cur_w = JB_NavNodeIsWater(cur);
                qboolean nxt_w = JB_NavNodeIsWater(nxt);
                qboolean climbing_out_lad = (cur_w && jb_nav.nodes[nxt].type == JB_NODE_LADDER &&
                                             jb_nav.nodes[nxt].origin[2] >= jb_nav.nodes[cur].origin[2] - 24.0f) ? true : false;
                if (!allow_water)
                {
                    if (!cur_w && nxt_w)
                    {
                        cost = cost * 4.5f + 1800.0f;
                    }
                    else if (cur_w && nxt_w)
                    {
                        if (climbing_out_lad)
                            cost *= 0.90f;
                        else if (start_in_water)
                            cost *= 1.65f;
                        else
                            cost = cost * 4.5f + 180.0f;
                    }
                    else if (cur_w && !nxt_w)
                    {
                        cost *= 0.85f;
                    }
                }
                else if (nxt_w && !climbing_out_lad)
                {
                    cost *= 1.12f;
                }
            }

            ng = astar_g[cur] + cost;
            if (astar_state[nxt] == 0 || ng < astar_g[nxt])
            {
                h = jb_dist3d(jb_nav.nodes[nxt].origin, jb_nav.nodes[goal_node].origin);
                astar_g[nxt] = ng;
                astar_f[nxt] = ng + h;
                astar_parent[nxt] = cur;
                astar_state[nxt] = 1;
                heap_push(&hsize, nxt);
                if (h < best_h)
                {
                    best_h = h;
                    best_partial = nxt;
                }
            }
        }
    }

    if (best_partial == start_node)
        return 0;
    /* Reject useless partial paths in disconnected graph islands (prevents wall-grinding toward unreachable rooms) */
    if (best_partial != goal_node && best_h > start_h * 0.85f && best_h > 220.0f)
        return 0;

    /* Reconstruct path into temporary reverse buffer */
    {
        int rev[JB_MAX_PATH];
        int len = 0;
        int p = best_partial;
        while (p >= 0 && len < JB_MAX_PATH)
        {
            rev[len++] = p;
            if (p == start_node)
                break;
            p = astar_parent[p];
        }
        /* Copy forward (skipping start_node if len > 1) */
        {
            int out_n = 0;
            int k = (len > 1 && rev[len - 1] == start_node) ? (len - 2) : (len - 1);
            for (; k >= 0 && out_n < max_path; k--)
                out_path[out_n++] = rev[k];
            return out_n;
        }
    }
}

/* =========================================================================
 * Hull-Verified Direct Walkability, Multi-Hop Path String-Pulling &
 * Stable Human Path Look-Ahead / Corner Pre-Aim
 * ========================================================================= */
qboolean JB_NavCanWalkDirect(edict_t *ent, const vec3_t from, const vec3_t to)
{
    float d2d, dz, low_z;
    vec3_t mins, maxs;
    trace_t tr;
    int steps, s;

    d2d = jb_dist2d(from, to);
    dz = to[2] - from[2];

    if (d2d < 12.0f)
        return (fabsf(dz) <= 22.0f) ? true : false;
    if (d2d > 480.0f)
        return false;

    if (dz > 18.5f || dz < -32.0f)
    {
        if (dz > 14.0f && dz <= 128.0f && d2d <= 440.0f)
            return jb_can_walk_stairs_between(from, to, ent);
        if (dz < -32.0f && dz >= -128.0f && d2d <= 440.0f && d2d >= fabsf(dz) * 0.90f)
            return jb_can_walk_stairs_between(from, to, ent);
        return false;
    }

    /* Full player-width hull sweep at step clearance (rejects fences, railings, narrow slits & wall corners) */
    VectorSet(mins, -14.0f, -14.0f, -5.5f);
    VectorSet(maxs,  14.0f,  14.0f, 32.0f);
    tr = gi.trace((vec_t *)from, mins, maxs, (vec_t *)to, ent, MASK_PLAYERSOLID);
    if (tr.startsolid || tr.fraction < 1.0f)
    {
        if (d2d <= 440.0f && (dz > 6.0f || (!tr.startsolid && tr.plane.normal[2] >= 0.60f)) &&
            jb_can_walk_stairs_between(from, to, ent))
            return true;
        /* Crouched passage fallback (48..71u tall safe openings, vents & ducts!) */
        if (fabsf(dz) <= 18.0f)
        {
            VectorSet(maxs, 14.0f, 14.0f, 22.0f);
            tr = gi.trace((vec_t *)from, mins, maxs, (vec_t *)to, ent, MASK_PLAYERSOLID);
            if (!tr.startsolid && tr.fraction >= 1.0f)
                goto floor_check_ok;
        }
        return false;
    }
floor_check_ok:

    /* Verify solid walkable floor continuity along the shortcut chord (never cut across pits/balconies!) */
    if (d2d >= 48.0f)
    {
        low_z = (from[2] < to[2]) ? from[2] : to[2];
        steps = (int)(d2d / 72.0f);
        if (steps < 1) steps = 1;
        if (steps > 6) steps = 6;
        for (s = 1; s <= steps; s++)
        {
            float t = (float)s / (float)(steps + 1);
            vec3_t pt, fs, fe;
            trace_t ftr;
            int cont;
            pt[0] = from[0] + t * (to[0] - from[0]);
            pt[1] = from[1] + t * (to[1] - from[1]);
            pt[2] = from[2] + t * (to[2] - from[2]);
            VectorCopy(pt, fs); fs[2] += 8.0f;
            VectorCopy(pt, fe); fe[2] -= 48.0f;
            ftr = gi.trace(fs, tv(-8.0f, -8.0f, -24.0f), tv(8.0f, 8.0f, 0.0f), fe, ent, MASK_SOLID | MASK_WATER);
            if (ftr.fraction >= 1.0f || ftr.plane.normal[2] < 0.65f)
                return false;
            if (ftr.endpos[2] < low_z - 32.0f)
                return false;
            cont = gi.pointcontents(ftr.endpos);
            if (cont & (CONTENTS_LAVA | CONTENTS_SLIME))
                return false;
            /* Never shortcut/string-pull dry/shallow-land paths across DEEP water canals (e.g. team_green_river!) */
            if ((!ent || !JB_NavEntInDeepWater(ent)) &&
                (!(gi.pointcontents((vec_t *)to) & MASK_WATER) || JB_NavPointWaterIsShallow(to, NULL, NULL)) &&
                ((ftr.contents & MASK_WATER) || (cont & MASK_WATER)) &&
                !JB_NavPointWaterIsShallow(ftr.endpos, NULL, NULL))
                return false;
        }
    }

    return true;
}

static qboolean jb_node_is_special_wp(int nid)
{
    byte t;
    if (!jb_nav.nodes || nid < 0 || nid >= jb_nav.num_nodes)
        return true;
    t = jb_nav.nodes[nid].type;
    return (t == JB_NODE_JUMP || t == JB_NODE_AIR || t == JB_NODE_LADDER ||
            t == JB_NODE_DROP || t == JB_NODE_WATER) ? true : false;
}

static qboolean jb_edge_is_special_move(int from, int to)
{
    jb_edge_t *e = jb_nav_find_edge(from, to);
    if (!e)
        return false;
    return (e->move_type == JB_EDGE_JUMP || e->move_type == JB_EDGE_TRICK ||
            e->move_type == JB_EDGE_DROP || e->move_type == JB_EDGE_LADDER ||
            e->move_type == JB_EDGE_CROUCH) ? true : false;
}

/* Multi-hop path string-pulling / shortcutting: eliminates redundant zigzag nodes on the same floor
 * whenever full player-width floor-continuous LOS is clear, while strictly preserving jump/air/ladder links! */
int JB_NavSmoothPath(edict_t *bot_ent, int *path, int path_len)
{
    int tmp[JB_MAX_PATH];
    int start_idx = 0;
    int out_n = 0;
    int anchor;

    if (!jb_nav.nodes || !path || path_len <= 1)
        return path_len;
    if (path_len > JB_MAX_PATH)
        path_len = JB_MAX_PATH;

    /* Pass 1: if grounded bot already has clear direct walkability past nearby redundant prefix nodes, skip them */
    if (bot_ent && bot_ent->groundentity)
    {
        int max_c = (path_len - 1 < 4) ? (path_len - 1) : 4;
        int cand;
        for (cand = max_c; cand >= 1; cand--)
        {
            qboolean blocked_special = false;
            int m;
            if (jb_node_is_special_wp(path[cand]))
                continue;
            for (m = 0; m < cand; m++)
            {
                if (jb_node_is_special_wp(path[m]) || jb_edge_is_special_move(path[m], path[m + 1]))
                {
                    blocked_special = true;
                    break;
                }
            }
            if (!blocked_special &&
                JB_NavCanWalkDirect(bot_ent, bot_ent->s.origin, jb_nav.nodes[path[cand]].origin))
            {
                start_idx = cand;
                break;
            }
        }
    }

    /* Pass 2: multi-hop string-pulling along the remaining chain */
    anchor = start_idx;
    tmp[out_n++] = path[anchor];
    while (anchor < path_len - 1 && out_n < JB_MAX_PATH)
    {
        int next = anchor + 1;
        if (!jb_node_is_special_wp(path[anchor]) && !jb_edge_is_special_move(path[anchor], path[anchor + 1]))
        {
            int max_c = (anchor + 5 < path_len - 1) ? (anchor + 5) : (path_len - 1);
            int cand;
            for (cand = max_c; cand >= anchor + 2; cand--)
            {
                qboolean blocked_special = false;
                int m;
                if (jb_nav.nodes[path[cand]].type == JB_NODE_AIR)
                    continue;
                for (m = anchor; m < cand; m++)
                {
                    if ((m > anchor && jb_node_is_special_wp(path[m])) ||
                        jb_edge_is_special_move(path[m], path[m + 1]))
                    {
                        blocked_special = true;
                        break;
                    }
                }
                if (!blocked_special &&
                    JB_NavCanWalkDirect(bot_ent, jb_nav.nodes[path[anchor]].origin, jb_nav.nodes[path[cand]].origin))
                {
                    next = cand;
                    break;
                }
            }
        }
        tmp[out_n++] = path[next];
        anchor = next;
    }

    memcpy(path, tmp, (size_t)out_n * sizeof(int));
    return out_n;
}

/* Compute a stable human look-ahead point (180..360u down the A* path) at eye height.
 * Automatically hugs the farthest visible corner/doorway tangent when the path bends out of sight! */
qboolean JB_NavComputeLookAhead(edict_t *bot_ent, const jb_bot_t *b, vec3_t fallback_pos, qboolean has_target, vec3_t look_pos_out, qboolean *corner_peek_out)
{
    vec3_t eye, prev_pt, last_vis, seg_dir;
    qboolean has_vis = false;
    qboolean hit_corner = false;
    float arc = 0.0f;
    float eye_h;
    int k, max_k;

    if (corner_peek_out)
        *corner_peek_out = false;
    if (!bot_ent || !b || !look_pos_out)
        return false;

    eye_h = (bot_ent->viewheight > 4) ? (float)bot_ent->viewheight : 22.0f;
    VectorCopy(bot_ent->s.origin, eye);
    eye[2] += eye_h;
    VectorCopy(bot_ent->s.origin, prev_pt);
    VectorClear(last_vis);
    VectorClear(seg_dir);

    if (jb_nav.nodes && b->path_len > 0 && b->path_idx < b->path_len)
    {
        max_k = b->path_idx + 10;
        if (max_k > b->path_len) max_k = b->path_len;

        for (k = b->path_idx; k < max_k && arc < 420.0f && !hit_corner; k++)
        {
            int wn = b->path[k];
            vec3_t wp, diff;
            float seg_len;
            int sub, nsub;

            if (wn < 0 || wn >= jb_nav.num_nodes)
                break;
            VectorCopy(jb_nav.nodes[wn].origin, wp);
            VectorSubtract(wp, prev_pt, diff);
            seg_len = VectorLength(diff);
            if (seg_len < 8.0f)
                continue;

            VectorScale(diff, 1.0f / seg_len, seg_dir);
            nsub = (int)(seg_len / 60.0f) + 1;
            if (nsub < 1) nsub = 1;
            if (nsub > 6) nsub = 6;

            for (sub = 1; sub <= nsub; sub++)
            {
                float frac = (float)sub / (float)nsub;
                float step_arc = arc + seg_len * frac;
                vec3_t sample_eye;
                trace_t tr;

                sample_eye[0] = prev_pt[0] + diff[0] * frac;
                sample_eye[1] = prev_pt[1] + diff[1] * frac;
                sample_eye[2] = prev_pt[2] + diff[2] * frac + eye_h;

                tr = gi.trace(eye, vec3_origin, vec3_origin, sample_eye, bot_ent, MASK_OPAQUE);
                if (tr.fraction >= 0.96f)
                {
                    VectorCopy(sample_eye, last_vis);
                    has_vis = true;
                }
                else
                {
                    /* Path bends around an upcoming corner/doorway! Pre-aim smoothly along corner tangent */
                    hit_corner = true;
                    if (corner_peek_out)
                        *corner_peek_out = true;
                    if (has_vis)
                    {
                        /* Blend slightly past the last visible corner point toward the emerging lane */
                        last_vis[0] = last_vis[0] * 0.72f + sample_eye[0] * 0.28f;
                        last_vis[1] = last_vis[1] * 0.72f + sample_eye[1] * 0.28f;
                        last_vis[2] = last_vis[2] * 0.80f + sample_eye[2] * 0.20f;
                    }
                    else
                    {
                        VectorCopy(sample_eye, last_vis);
                        has_vis = true;
                    }
                    break;
                }

                if (step_arc >= 320.0f && has_vis)
                {
                    arc = step_arc;
                    break;
                }
            }
            arc += seg_len;
            VectorCopy(wp, prev_pt);
        }

        /* Extend smoothly to final goal_pos if path ended nearby and goal is directly visible */
        if (!hit_corner && arc < 260.0f && has_target && jb_dist2d(fallback_pos, prev_pt) > 24.0f)
        {
            vec3_t g_eye;
            trace_t gtr;
            VectorCopy(fallback_pos, g_eye);
            g_eye[2] += eye_h;
            gtr = gi.trace(eye, vec3_origin, vec3_origin, g_eye, bot_ent, MASK_OPAQUE);
            if (gtr.fraction >= 0.96f)
            {
                VectorCopy(g_eye, last_vis);
                has_vis = true;
            }
        }
    }

    if (has_vis)
    {
        /* If look-ahead landed very close (<96u, e.g. right on a waypoint), project forward along segment
         * so crossing over a node NEVER whips the camera angle! */
        if (jb_dist2d(last_vis, bot_ent->s.origin) < 96.0f && VectorLength(seg_dir) > 0.1f)
        {
            vec3_t hdir;
            VectorSet(hdir, seg_dir[0], seg_dir[1], 0.0f);
            if (VectorLength(hdir) > 0.1f)
            {
                VectorNormalize(hdir);
                VectorMA(eye, 220.0f, hdir, last_vis);
            }
        }
        VectorCopy(last_vis, look_pos_out);
        return true;
    }

    if (has_target && jb_dist2d(fallback_pos, bot_ent->s.origin) >= 64.0f)
    {
        VectorCopy(fallback_pos, look_pos_out);
        look_pos_out[2] += eye_h;
        return true;
    }

    /* Already right on top of close pickup/target (<64u): hold current heading calmly instead of whipping! */
    if (has_target)
    {
        vec3_t cur_ang, cur_fwd;
        VectorSet(cur_ang, 0.0f, b->cur_angles[YAW], 0.0f);
        AngleVectors(cur_ang, cur_fwd, NULL, NULL);
        VectorMA(eye, 220.0f, cur_fwd, look_pos_out);
        look_pos_out[2] = eye[2];
        return true;
    }

    if (VectorLength((vec_t *)b->explore_dir) > 0.1f)
    {
        VectorMA(eye, 260.0f, (vec_t *)b->explore_dir, look_pos_out);
        look_pos_out[2] = eye[2];
        return true;
    }

    return false;
}

/* =========================================================================
 * ReaperBot Frontier Exploration Node Picker
 * ========================================================================= */
int JB_NavPickExplorationNode(edict_t *bot_ent, jb_bot_t *b)
{
    int i, best = -1, fallback = -1;
    float best_score = -1e9f, fallback_score = -1e9f;
    vec3_t view_ang, cur_fwd;
    qboolean pacifist = JB_IsExplorePacifist();
    int mc = maxclients ? (int)maxclients->value : 0;

    if (!jb_nav.nodes || jb_nav.num_nodes <= 1)
        return -1;
    if (mc > MAX_CLIENTS)
        mc = MAX_CLIENTS;

    VectorSet(view_ang, 0.0f, b->cur_angles[YAW], 0.0f);
    AngleVectors(view_ang, cur_fwd, NULL, NULL);
    cur_fwd[2] = 0.0f;
    VectorNormalize(cur_fwd);

    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        jb_node_t *n = &jb_nav.nodes[i];
        float d, dz, fwd_dot = 0.0f;
        float age, score;
        vec3_t to_n;

        if (n->type == JB_NODE_AIR)
            continue;
        if (JB_NavNodeIsWater(i) && !JB_NavEntInDeepWater(bot_ent) &&
            !(pacifist && n->visits == 0 && n->num_edges >= 1))
            continue;
        if (JB_NavPointInHazardPush(n->origin))
            continue;
        if (jb_nav.num_nodes >= 20 && n->num_edges <= 0)
            continue;
        d = jb_dist3d(bot_ent->s.origin, n->origin);
        dz = fabsf(n->origin[2] - bot_ent->s.origin[2]);

        /* Prefer long forward-flowing cross-map patrol legs; pacifist mode fans out across the ENTIRE 3D map! */
        if (pacifist)
        {
            if (d < 140.0f || d > 4400.0f)
                continue;
        }
        else if (d < (b->cr_is_wanderer ? 260.0f : 420.0f) || d > 2600.0f)
        {
            continue;
        }
        if (JB_NavIsTaboo(b, i))
            continue;

        age = level.time - n->last_visit;
        if (age > 60.0f) age = 60.0f;

        VectorSubtract(n->origin, bot_ent->s.origin, to_n);
        to_n[2] = 0.0f;
        if (VectorLength(to_n) > 8.0f)
        {
            VectorNormalize(to_n);
            fwd_dot = DotProduct(cur_fwd, to_n);
        }

        if (pacifist)
        {
            int mi;
            score = age * 2.8f - (float)n->visits * 18.0f + fwd_dot * 45.0f;
            if (n->visits == 0)
                score += 280.0f;
            else if (n->visits == 1)
                score += 140.0f;
            else if (n->visits == 2)
                score += 60.0f;
            if (n->num_edges <= 2)
                score += 125.0f; /* Map boundary / unexplored room / duct frontier */
            if (n->type == JB_NODE_LADDER && n->visits <= 3)
                score += 180.0f; /* Actively exercise ladders UP and DOWN */
            else if ((n->type == JB_NODE_JUMP || n->type == JB_NODE_DROP) && n->visits <= 3)
                score += 115.0f; /* Actively exercise jumps & drops */
            if (dz > 56.0f && n->visits <= 2)
                score += 85.0f; /* Vertical 3D diversity: rooftops, balconies, basements */

            /* Strong anti-clumping deconfliction so 12-16 pacifist bots spread into every corner! */
            for (mi = 0; mi < mc; mi++)
            {
                edict_t *tm = g_edicts + 1 + mi;
                jb_bot_t *tb = &jb_bots[mi];
                if (!tb->active || tm == bot_ent || !tm->inuse || tm->deadflag)
                    continue;
                if (jb_dist3d(n->origin, tb->goal_pos) < 340.0f)
                    score -= 300.0f;
                if (jb_dist3d(n->origin, tm->s.origin) < 220.0f)
                    score -= 160.0f;
            }
            score -= fabsf(d - 920.0f) * 0.015f;
        }
        /* Frontier bonus + strong forward-momentum continuity; wanderer heavily prioritizes unvisited & frontier nodes! */
        else if (b->cr_is_wanderer)
        {
            score = age * 2.5f - (float)n->visits * 14.0f + fwd_dot * 65.0f;
            if (n->visits == 0)
                score += 145.0f;
            else if (n->visits == 1)
                score += 55.0f;
            if (n->num_edges <= 2)
                score += 65.0f; /* Boundary / alternate corridor frontier! */
        }
        else
        {
            score = age * 2.2f - (float)n->visits * 4.5f + fwd_dot * 135.0f;
            if (fwd_dot < -0.35f)
                score -= 90.0f;
            if (n->visits == 0)
            {
                score += 40.0f;
                if (n->type == JB_NODE_ITEM)
                    score += 85.0f;
            }
            else if (n->num_edges >= 2)
            {
                score += 22.0f;
            }
            if (n->num_edges >= 1 && n->num_edges <= 2 && n->visits == 0)
                score += 28.0f;
        }
        if (!pacifist && (n->flags & JB_NF_VERIFIED))
            score += 10.0f;
        /* Sweet spot distance: long purposeful roam legs (~1040u; wanderers sweep mid/far rooms ~760u) */
        if (!pacifist)
        {
            score -= fabsf(d - (b->cr_is_wanderer ? 760.0f : 1040.0f)) * 0.032f;
            if (n->visits > 0 && dz > 140.0f)
                score -= (dz - 140.0f) * 0.08f;
        }
        score += (crandom() * 6.0f);

        if (d >= (pacifist ? 260.0f : (b->cr_is_wanderer ? 460.0f : 680.0f)))
        {
            if (score > best_score)
            {
                best_score = score;
                best = i;
            }
        }
        else if (score > fallback_score)
        {
            fallback_score = score;
            fallback = i;
        }
    }
    return (best >= 0) ? best : fallback;
}

/* =========================================================================
 * Anti-Spin Continuous Feeler Steering & Stuck Recovery
 * ========================================================================= */
/* Simulate Kingpin's PM_StepSlideMove (18u STEPSIZE + walkable slopes/hills) forward along fwd
 * to distinguish walkable staircases/ramps/hills (returns open fraction up to 1.0) from >18u walls. */
static float jb_stair_climb_fraction(edict_t *ent, vec3_t start, vec3_t fwd, float probe_dist, float init_frac)
{
    vec3_t cur, up, fwd_end, dn_end, mins, maxs;
    float climbed = 0.0f;
    float max_z = start[2];
    int iter;

    VectorSet(mins, -15.0f, -15.0f, -24.0f);
    VectorSet(maxs,  15.0f,  15.0f,  34.0f);
    VectorCopy(start, cur);

    for (iter = 0; iter < 10 && climbed < probe_dist - 1.0f; iter++)
    {
        float seg = probe_dist - climbed;
        trace_t tr_fwd, tr_dn;
        if (seg > 12.0f) seg = 12.0f;

        VectorCopy(cur, up);
        up[2] += 18.0f;
        VectorMA(up, seg, fwd, fwd_end);
        tr_fwd = gi.trace(up, mins, maxs, fwd_end, ent, MASK_PLAYERSOLID);
        if (tr_fwd.startsolid || tr_fwd.fraction < 0.85f)
            break;

        VectorCopy(tr_fwd.endpos, dn_end);
        dn_end[2] -= 48.0f;
        tr_dn = gi.trace(tr_fwd.endpos, mins, maxs, dn_end, ent, MASK_PLAYERSOLID);
        if (tr_dn.fraction >= 1.0f || tr_dn.plane.normal[2] < 0.65f)
            break;
        if (tr_dn.endpos[2] - cur[2] > 18.5f || tr_dn.endpos[2] - cur[2] < -26.0f)
            break;

        VectorCopy(tr_dn.endpos, cur);
        if (cur[2] > max_z)
            max_z = cur[2];
        climbed += seg;
    }

    if (max_z <= start[2] + 2.0f && climbed <= init_frac * probe_dist + 12.0f)
        return 0.0f; /* Did not actually climb a stair, ramp, or hill crest */
    return (probe_dist > 1.0f) ? (climbed / probe_dist) : 0.0f;
}

/* Exact Kingpin PM_CheckDuck crouch-passage detector: returns true when true standing height
 * (maxs[2]=47 => 71u) hits a low lintel/duct that clears cleanly while crouched (maxs[2]=23 => 47u)! */
static qboolean jb_probe_needs_crouch(edict_t *ent, float yaw_deg, float probe_dist, float *duck_frac_out)
{
    vec3_t ang, fwd, start, end, mins, maxs_stand, maxs_duck;
    trace_t tr_stand, tr_duck;

    if (duck_frac_out)
        *duck_frac_out = 0.0f;
    VectorSet(ang, 0.0f, yaw_deg, 0.0f);
    AngleVectors(ang, fwd, NULL, NULL);
    VectorCopy(ent->s.origin, start);
    VectorMA(start, probe_dist, fwd, end);

    VectorSet(mins, -15.0f, -15.0f, -5.5f);
    VectorSet(maxs_stand, 15.0f, 15.0f, 47.0f);
    tr_stand = gi.trace(start, mins, maxs_stand, end, ent, MASK_PLAYERSOLID);
    if (tr_stand.fraction >= 0.92f)
        return false;

    VectorSet(maxs_duck, 15.0f, 15.0f, 23.0f);
    tr_duck = gi.trace(start, mins, maxs_duck, end, ent, MASK_PLAYERSOLID);
    if (!tr_duck.startsolid && tr_duck.fraction > tr_stand.fraction + 0.14f && tr_duck.fraction >= 0.45f)
    {
        if (duck_frac_out)
            *duck_frac_out = tr_duck.fraction;
        return true;
    }
    return false;
}

static float jb_probe_dir_water(edict_t *ent, float yaw_deg, float probe_dist, qboolean *step_clear_out, qboolean *hazard_out, qboolean *water_drop_out, vec3_t hit_normal_out)
{
    vec3_t ang, fwd, start, end, mins, maxs;
    trace_t tr_body;
    float eff_frac;
    qboolean is_walkable_stairs = false;

    if (water_drop_out)
        *water_drop_out = false;

    VectorSet(ang, 0.0f, yaw_deg, 0.0f);
    AngleVectors(ang, fwd, NULL, NULL);

    /* Body sweep with 18.5u step clearance (use actual crouched maxs.z=23 when already PMF_DUCKED
     * so 58u crouch vents like vip_felicity_ext_b6 bathroom ducts never hit ceiling startsolid!) */
    {
        qboolean is_ducked = (ent && ent->client && (ent->client->ps.pmove.pm_flags & PMF_DUCKED)) ? true : false;
        VectorSet(mins, -15.0f, -15.0f, -5.5f);
        VectorSet(maxs,  15.0f,  15.0f, is_ducked ? 23.0f : 34.0f);
        VectorCopy(ent->s.origin, start);
        VectorMA(start, probe_dist, fwd, end);
        tr_body = gi.trace(start, mins, maxs, end, ent, MASK_PLAYERSOLID);
        eff_frac = tr_body.fraction;

        /* If blocked by a low 48..58u crouch-duct lintel/ceiling, check crouched clearance so feelers don't veer away! */
        if (!is_ducked && eff_frac < 0.85f && (tr_body.startsolid || tr_body.plane.normal[2] < 0.45f))
        {
            float duck_f = 0.0f;
            if (jb_probe_needs_crouch(ent, yaw_deg, probe_dist, &duck_f) && duck_f > eff_frac + 0.14f)
                eff_frac = duck_f;
        }
    }

    /* If a horizontal sweep hit a rising staircase OR sloped hill/embankment (normal.z >= 0.65!),
     * test true Kingpin 18u step-and-slope climbing so hills & stairs read WIDE OPEN (zero sideways
     * veering or oscillation at hill bases like bom_soviet_b1's train embankments!). */
    if (eff_frac < 0.85f && !tr_body.startsolid)
    {
        float stair_frac = jb_stair_climb_fraction(ent, start, fwd, probe_dist, eff_frac);
        if (stair_frac > eff_frac + 0.12f ||
            (tr_body.plane.normal[2] >= 0.65f && stair_frac >= eff_frac + 0.04f))
        {
            eff_frac = stair_frac;
            if (eff_frac > 1.0f) eff_frac = 1.0f;
            is_walkable_stairs = true;
        }
    }

    if (hit_normal_out)
    {
        if (!is_walkable_stairs && eff_frac < 1.0f)
            VectorCopy(tr_body.plane.normal, hit_normal_out);
        else
            VectorClear(hit_normal_out);
    }

    if (step_clear_out)
    {
        /* Exact 4-trace Kingpin jumpable-ledge test (18.5..45.5u lips, sunken grates, crates & tables):
         * 0. Never fire on walkable staircases!
         * 1. Stepping +18.5u above feet up to 44u forward MUST hit a steep face (<0.88 frac, normal.z < 0.45)
         * 2. Measure actual landing surface top 22u past the lip face -> rise must be in [18.5, 45.5]u!
         * 3. Verify headroom straight up for (rise + 4u) so low bunker ceilings don't false-reject 24u grates!
         * 4. Verify lifted jump hull clears over the measured lip height! */
        trace_t tr_up, tr_head, tr_top, tr_land;
        vec3_t up_end, head_end, top_end, land_s, land_e;
        *step_clear_out = false;

        if (!is_walkable_stairs)
        {
            VectorSet(mins, -15.0f, -15.0f, -5.5f);
            VectorSet(maxs,  15.0f,  15.0f, 34.0f);
            VectorMA(start, 44.0f, fwd, up_end);
            tr_up = gi.trace(start, mins, maxs, up_end, ent, MASK_PLAYERSOLID);

            if (tr_up.fraction < 0.88f && !tr_up.startsolid && tr_up.plane.normal[2] < 0.45f)
            {
                float hit_d = tr_up.fraction * 44.0f;
                float land_d = hit_d + 22.0f;
                if (land_d < 28.0f) land_d = 28.0f;
                VectorMA(start, land_d, fwd, land_s);
                land_s[2] += 26.0f;
                VectorCopy(land_s, land_e);
                land_e[2] -= 52.0f;
                vec3_t lmins, lmaxs;
                VectorSet(lmins, -10.0f, -10.0f, 0.0f);
                VectorSet(lmaxs,  10.0f,  10.0f, 4.0f);
                tr_land = gi.trace(land_s, lmins, lmaxs, land_e, ent, MASK_PLAYERSOLID);
                if (tr_land.fraction < 1.0f && !tr_land.startsolid && tr_land.plane.normal[2] >= 0.70f)
                {
                    float rise = tr_land.endpos[2] - (start[2] - 24.0f);
                    if (rise >= 18.5f && rise <= 45.5f)
                    {
                        float head_lift = rise + 6.0f;
                        float top_min_z = -24.0f + rise + 2.0f;
                        vec3_t hmins, hmaxs;
                        if (head_lift < 28.0f) head_lift = 28.0f;
                        if (head_lift > 44.0f) head_lift = 44.0f;
                        VectorCopy(start, head_end);
                        head_end[2] += head_lift;
                        VectorSet(hmins, -15.0f, -15.0f, 0.0f);
                        VectorSet(hmaxs,  15.0f,  15.0f, 44.0f);
                        tr_head = gi.trace(start, hmins, hmaxs, head_end, ent, MASK_PLAYERSOLID);
                        if (tr_head.fraction >= 0.86f && !tr_head.startsolid)
                        {
                            VectorSet(mins, -15.0f, -15.0f, top_min_z);
                            VectorSet(maxs,  15.0f,  15.0f, top_min_z + 44.0f);
                            VectorMA(start, land_d + 18.0f, fwd, top_end);
                            tr_top = gi.trace(start, mins, maxs, top_end, ent, MASK_PLAYERSOLID);
                            if (tr_top.fraction <= 0.84f || tr_top.startsolid)
                            {
                                VectorSet(maxs, 15.0f, 15.0f, top_min_z + 34.0f);
                                tr_top = gi.trace(start, mins, maxs, top_end, ent, MASK_PLAYERSOLID);
                            }
                            if (tr_top.fraction > 0.84f && !tr_top.startsolid)
                                *step_clear_out = true;
                        }
                    }
                }
            }
        }
    }

    if (hazard_out || water_drop_out)
    {
        float check_dists[2];
        int ci;
        if (hazard_out) *hazard_out = false;
        check_dists[0] = (48.0f * eff_frac < 28.0f) ? (48.0f * eff_frac) : 28.0f;
        check_dists[1] = 56.0f * eff_frac;

        for (ci = 0; ci < 2; ci++)
        {
            vec3_t drop_start, drop_end;
            trace_t tr_floor;
            int cont;
            if (ci == 1 && check_dists[1] <= check_dists[0] + 6.0f)
                continue;
            VectorMA(start, check_dists[ci], fwd, drop_start);
            drop_start[2] += 4.0f;
            VectorCopy(drop_start, drop_end);
            drop_end[2] -= 96.0f;
            tr_floor = gi.trace(drop_start, vec3_origin, vec3_origin, drop_end, ent, MASK_SOLID | MASK_WATER);
            cont = gi.pointcontents(tr_floor.endpos);
            if (water_drop_out && !JB_NavEntInDeepWater(ent) &&
                ((tr_floor.contents & MASK_WATER) || (cont & MASK_WATER)) &&
                !JB_NavPointWaterIsShallow(tr_floor.endpos, NULL, NULL))
            {
                *water_drop_out = true;
            }
            if ((cont & (CONTENTS_LAVA | CONTENTS_SLIME)) ||
                JB_NavPointInHazardPush(drop_start) ||
                JB_NavPointInHazardPush(tr_floor.endpos))
            {
                if (hazard_out) *hazard_out = true;
            }
            else if (tr_floor.fraction >= 1.0f && !tr_floor.startsolid)
            {
                /* Deep drop (>96u): check for lethal >260u dry drop, trigger_hurt pit, water canal, or sky fall */
                vec3_t deep_end;
                trace_t tr_deep;
                int hi, dcont;
                float drop_depth;
                VectorCopy(drop_start, deep_end);
                deep_end[2] -= 2800.0f;
                tr_deep = gi.trace(drop_start, vec3_origin, vec3_origin, deep_end, ent, MASK_SOLID | MASK_WATER);
                dcont = gi.pointcontents(tr_deep.endpos);
                drop_depth = drop_start[2] - tr_deep.endpos[2];
                if (water_drop_out && !JB_NavEntInDeepWater(ent) &&
                    ((tr_deep.contents & MASK_WATER) || (dcont & MASK_WATER)) &&
                    !JB_NavPointWaterIsShallow(tr_deep.endpos, NULL, NULL))
                {
                    *water_drop_out = true;
                }
                {
                    float max_drop = (ent && ent->health > 0 && ent->health <= 40) ? 320.0f : 480.0f;
                    if ((dcont & (CONTENTS_LAVA | CONTENTS_SLIME)) ||
                        JB_NavPointInHazardPush(tr_deep.endpos) ||
                        (!(tr_deep.contents & MASK_WATER) && !(dcont & MASK_WATER) && drop_depth > max_drop))
                    {
                        if (hazard_out) *hazard_out = true;
                    }
                    else if (hazard_out)
                    {
                        for (hi = 0; hi < jb_num_hurt_boxes; hi++)
                        {
                            if (!jb_hurt_boxes[hi].ent || !jb_hurt_boxes[hi].ent->inuse ||
                                jb_hurt_boxes[hi].ent->solid == SOLID_NOT)
                                continue;
                            if (drop_start[0] >= jb_hurt_boxes[hi].mins[0] - 14.0f &&
                                drop_start[0] <= jb_hurt_boxes[hi].maxs[0] + 14.0f &&
                                drop_start[1] >= jb_hurt_boxes[hi].mins[1] - 14.0f &&
                                drop_start[1] <= jb_hurt_boxes[hi].maxs[1] + 14.0f &&
                                jb_hurt_boxes[hi].maxs[2] >= tr_deep.endpos[2] - 16.0f &&
                                jb_hurt_boxes[hi].mins[2] <= drop_start[2] + 16.0f)
                            {
                                *hazard_out = true;
                                break;
                            }
                        }
                    }
                }
            }
            if (hazard_out && *hazard_out)
                break;
        }
    }

    return eff_frac;
}

static float jb_probe_dir_ex(edict_t *ent, float yaw_deg, float probe_dist, qboolean *step_clear_out, qboolean *hazard_out, vec3_t hit_normal_out)
{
    return jb_probe_dir_water(ent, yaw_deg, probe_dist, step_clear_out, hazard_out, NULL, hit_normal_out);
}

static float jb_probe_dir(edict_t *ent, float yaw_deg, float probe_dist, qboolean *step_clear_out, qboolean *hazard_out)
{
    return jb_probe_dir_water(ent, yaw_deg, probe_dist, step_clear_out, hazard_out, NULL, NULL);
}

static qboolean jb_bot_wants_water_now(const edict_t *ent, const jb_bot_t *b, const vec3_t desired_pos, qboolean has_target)
{
    if (!ent || JB_NavEntInDeepWater(ent))
        return true;
    if (b && b->water_escape_active)
        return true;
    if (has_target && desired_pos && gi.pointcontents &&
        (gi.pointcontents((vec_t *)desired_pos) & MASK_WATER) &&
        !JB_NavPointWaterIsShallow(desired_pos, NULL, NULL))
        return true;
    if (b && jb_nav.nodes)
    {
        if (b->cur_node >= 0 && b->cur_node < jb_nav.num_nodes && JB_NavNodeIsWater(b->cur_node))
            return true;
        if (b->path_len > 0 && b->path_idx < b->path_len)
        {
            if (JB_NavNodeIsWater(b->path[b->path_idx]))
                return true;
            if (b->path_idx + 1 < b->path_len && JB_NavNodeIsWater(b->path[b->path_idx + 1]))
                return true;
        }
    }
    return false;
}

static void jb_pick_escape_heading(edict_t *ent, jb_bot_t *b, float blocked_yaw, float duration, qboolean prefer_side)
{
    float best_f = -999.0f;
    float best_yaw = JB_AngleMod(blocked_yaw + ((rand() & 1) ? 115.0f : -115.0f));
    qboolean avoid_w = !jb_bot_wants_water_now(ent, b, NULL, false);
    int k;
    vec3_t ea;

    /* 12-ray 30-degree sweep finds narrow doorways & hallways reliably without hopping in place */
    for (k = 0; k < 12; k++)
    {
        float offset = (float)k * 30.0f;
        float y = JB_AngleMod(blocked_yaw + offset);
        qboolean haz = false, wdrop = false;
        float frac = jb_probe_dir_water(ent, y, 148.0f, NULL, &haz, avoid_w ? &wdrop : NULL, NULL);
        float ang_away = fabsf(JB_AngleDiff(y, blocked_yaw));
        float sc = frac * 1.75f;

        if (haz) sc -= 2.5f;
        if (wdrop) sc -= 2.1f;
        /* Strongly reject the blocked forward cone */
        if (ang_away < 50.0f) sc -= 1.35f;
        if (prefer_side && ang_away >= 65.0f && ang_away <= 125.0f)
            sc += 0.35f;
        else if (!prefer_side && ang_away >= 105.0f)
            sc += 0.32f; /* Back-out escape prefers open retreat angles */
        sc += crandom() * 0.08f;

        if (sc > best_f)
        {
            best_f = sc;
            best_yaw = y;
        }
    }

    VectorSet(ea, 0.0f, best_yaw, 0.0f);
    AngleVectors(ea, b->escape_dir, NULL, NULL);
    b->escape_dir[2] = 0.0f;
    VectorNormalize(b->escape_dir);
    b->escape_until = level.time + duration;
}

static void jb_update_stuck(edict_t *ent, jb_bot_t *b, float dt, qboolean trying_to_move, qboolean on_ladder, float wish_yaw)
{
    float moved;
    float elapsed = level.time - b->stuck_ref_time;
    qboolean in_water = JB_NavEntInDeepWater(ent);
    float reset_dist = in_water ? 14.0f : 28.0f;
    float stat_delay = 0.85f;
    float base_delay = in_water ? 0.35f : 0.15f;
    float st1_dur    = in_water ? 0.25f : 0.08f;
    float st2_dur    = in_water ? 0.55f : 0.42f;
    float st3_dur    = in_water ? 0.95f : 0.84f;

    if (!trying_to_move || ent->deadflag)
    {
        VectorCopy(ent->s.origin, b->stuck_ref_pos);
        b->stuck_ref_time = level.time;
        b->stuck_accum = 0.0f;
        b->stuck_stage = 0;
        JB_NavResetBoxTrap(b, ent->s.origin);
        JB_NavResetMacroLoop(b, ent->s.origin);
        return;
    }

    if (b->stuck_ref_time <= 0.0f)
    {
        VectorCopy(ent->s.origin, b->stuck_ref_pos);
        b->stuck_ref_time = level.time;
        JB_NavResetBoxTrap(b, ent->s.origin);
        JB_NavResetMacroLoop(b, ent->s.origin);
        return;
    }

    /* Rolling box-trap, tight-labyrinth node-loop & medium/wide-window corridor/courtyard oscillation detector!
     * Catches tight wall-grinds (1.8s), 2..4-node cycles, medium loops (5.2s), AND wide 400..1200u room orbits (10..14s)! */
    if (!on_ladder && !b->enemy)
    {
        qboolean node_loop_trapped = false;
        int loop_nodes[4] = { -1, -1, -1, -1 };
        int num_loop_nodes = 0;

        /* Track recent distinct cur_node transitions for 2..4-node corridor/room oscillation cycles */
        if (!in_water && b->cur_node >= 0 && jb_nav.nodes && b->cur_node < jb_nav.num_nodes)
        {
            int last_idx = (b->recent_node_head - 1 + JB_RECENT_NODES_LEN) % JB_RECENT_NODES_LEN;
            if (b->recent_node_count == 0 || b->recent_nodes[last_idx] != b->cur_node)
            {
                b->recent_nodes[b->recent_node_head] = b->cur_node;
                b->recent_node_times[b->recent_node_head] = level.time;
                b->recent_node_head = (b->recent_node_head + 1) % JB_RECENT_NODES_LEN;
                if (b->recent_node_count < JB_RECENT_NODES_LEN)
                    b->recent_node_count++;

                if (b->recent_node_count >= 6)
                {
                    int k, oldest_n = (b->recent_node_head - 6 + JB_RECENT_NODES_LEN) % JB_RECENT_NODES_LEN;
                    float span_t = level.time - b->recent_node_times[oldest_n];
                    if (span_t > 0.5f && span_t <= 8.5f)
                    {
                        for (k = 0; k < 6; k++)
                        {
                            int nidx = b->recent_nodes[(oldest_n + k) % JB_RECENT_NODES_LEN];
                            int j;
                            qboolean seen = false;
                            for (j = 0; j < num_loop_nodes; j++)
                            {
                                if (loop_nodes[j] == nidx) { seen = true; break; }
                            }
                            if (!seen)
                            {
                                if (num_loop_nodes < 3)
                                    loop_nodes[num_loop_nodes++] = nidx;
                                else
                                {
                                    num_loop_nodes = 4;
                                    break;
                                }
                            }
                        }
                        if (num_loop_nodes >= 2 && num_loop_nodes <= 3)
                            node_loop_trapped = true;
                    }
                }
                if (!node_loop_trapped && b->recent_node_count >= 8)
                {
                    int k, oldest_n = (b->recent_node_head - 8 + JB_RECENT_NODES_LEN) % JB_RECENT_NODES_LEN;
                    float span_t = level.time - b->recent_node_times[oldest_n];
                    num_loop_nodes = 0;
                    if (span_t > 1.0f && span_t <= 14.5f)
                    {
                        for (k = 0; k < 8; k++)
                        {
                            int nidx = b->recent_nodes[(oldest_n + k) % JB_RECENT_NODES_LEN];
                            int j;
                            qboolean seen = false;
                            for (j = 0; j < num_loop_nodes; j++)
                            {
                                if (loop_nodes[j] == nidx) { seen = true; break; }
                            }
                            if (!seen)
                            {
                                if (num_loop_nodes < 4)
                                    loop_nodes[num_loop_nodes++] = nidx;
                                else
                                {
                                    num_loop_nodes = 5;
                                    break;
                                }
                            }
                        }
                        if (num_loop_nodes >= 2 && num_loop_nodes <= 4)
                            node_loop_trapped = true;
                    }
                }
            }
        }

        /* 16-sample (1.0s interval) Macro-Loop / Wide-Orbit / Goal-Non-Progress Watchdog:
         * catches bots orbiting large 400..1200u rooms/courtyards without closing distance to their goal! */
        if (!in_water && !node_loop_trapped)
        {
            float cur_gd = jb_dist3d(ent->s.origin, b->goal_pos);
            if (b->macro_hist_count == 0 || jb_dist3d(b->goal_pos, b->goal_track_pos) > 160.0f)
            {
                VectorCopy(b->goal_pos, b->goal_track_pos);
                b->goal_best_dist = cur_gd;
                b->goal_progress_time = level.time;
            }
            else if (cur_gd < b->goal_best_dist - 64.0f)
            {
                b->goal_best_dist = cur_gd;
                b->goal_progress_time = level.time;
            }

            if (b->macro_hist_count == 0 || jb_dist3d(ent->s.origin, b->macro_last_pos) > 700.0f)
            {
                b->macro_hist_x[0] = ent->s.origin[0];
                b->macro_hist_y[0] = ent->s.origin[1];
                b->macro_hist_step[0] = 0.0f;
                b->macro_hist_head = 1;
                b->macro_hist_count = 1;
                b->macro_hist_time = level.time;
                VectorCopy(ent->s.origin, b->macro_last_pos);
            }
            else if (level.time - b->macro_hist_time >= 1.0f)
            {
                float step2d = jb_dist2d(ent->s.origin, b->macro_last_pos);
                int slot = b->macro_hist_head;
                b->macro_hist_x[slot] = ent->s.origin[0];
                b->macro_hist_y[slot] = ent->s.origin[1];
                b->macro_hist_step[slot] = step2d;
                b->macro_hist_head = (slot + 1) % JB_MACRO_HIST_LEN;
                if (b->macro_hist_count < JB_MACRO_HIST_LEN)
                    b->macro_hist_count++;
                b->macro_hist_time = level.time;
                VectorCopy(ent->s.origin, b->macro_last_pos);

                if (b->macro_hist_count >= 10)
                {
                    int k, nwin = (b->macro_hist_count >= 14) ? 14 : b->macro_hist_count;
                    int oldest = (b->macro_hist_head - nwin + JB_MACRO_HIST_LEN) % JB_MACRO_HIST_LEN;
                    int newest = (b->macro_hist_head - 1 + JB_MACRO_HIST_LEN) % JB_MACRO_HIST_LEN;
                    float min_x = 1e9f, max_x = -1e9f, min_y = 1e9f, max_y = -1e9f;
                    float sum_step = 0.0f, dx, dy, box_diag, net_disp;
                    float no_prog_dt = level.time - b->goal_progress_time;
                    qboolean no_goal_prog = (cur_gd > 140.0f && no_prog_dt >= 9.0f) ? true : false;

                    for (k = 0; k < nwin; k++)
                    {
                        int idx = (oldest + k) % JB_MACRO_HIST_LEN;
                        float px = b->macro_hist_x[idx];
                        float py = b->macro_hist_y[idx];
                        if (px < min_x) min_x = px;
                        if (px > max_x) max_x = px;
                        if (py < min_y) min_y = py;
                        if (py > max_y) max_y = py;
                        if (k > 0) sum_step += b->macro_hist_step[idx];
                    }
                    dx = max_x - min_x;
                    dy = max_y - min_y;
                    box_diag = sqrtf(dx * dx + dy * dy);
                    dx = b->macro_hist_x[newest] - b->macro_hist_x[oldest];
                    dy = b->macro_hist_y[newest] - b->macro_hist_y[oldest];
                    net_disp = sqrtf(dx * dx + dy * dy);

                    if ((no_goal_prog && sum_step > 750.0f && box_diag < 1200.0f &&
                         (net_disp < 220.0f || (net_disp / sum_step) < 0.14f)) ||
                        (no_goal_prog && no_prog_dt >= 13.0f && box_diag < 1200.0f && sum_step > 480.0f))
                    {
                        qboolean mandatory_obj = (b->goal_type == JB_GOAL_BM_DEPOSIT ||
                                                  b->goal_type == JB_GOAL_CR_VIP_ESCAPE ||
                                                  b->goal_type == JB_GOAL_CR_PLANT ||
                                                  b->goal_type == JB_GOAL_CR_DEFUSE ||
                                                  b->goal_type == JB_GOAL_CR_RETRIEVE_BOMB) ? true : false;
                        int goal_node = JB_NavFindNearestNode(b->goal_pos, 240.0f, true, b->goal_ent);
                        b->macro_loop_breaks++;
                        b->total_stuck_recoveries++;

                        if (mandatory_obj)
                        {
                            /* Never blacklist mandatory objective — clear stale taboos if over-tabooed so exits reopen! */
                            int ti, active_tab = 0;
                            for (ti = 0; ti < JB_MAX_TABOO; ti++)
                                if (b->taboo[ti].expire_time > level.time)
                                    active_tab++;
                            if (active_tab >= 4)
                            {
                                for (ti = 0; ti < JB_MAX_TABOO; ti++)
                                    b->taboo[ti].expire_time = 0.0f;
                            }
                            if (b->path_len > 0 && b->path_idx < b->path_len && b->cur_node >= 0)
                                JB_NavRecordEdgeResult(b->cur_node, b->path[b->path_idx], false);
                        }
                        else
                        {
                            if (b->cur_node >= 0)
                                JB_NavAddTaboo(b, b->cur_node, 28.0f);
                            if (goal_node >= 0)
                                JB_NavAddTaboo(b, goal_node, 26.0f);
                            JB_NavBlacklistGoal(b, b->goal_item_idx, b->goal_ent, b->goal_pos, 28.0f);
                            if (b->goal_type == JB_GOAL_FLANK)
                                JB_ClearFlankState(b);
                        }

                        b->path_len = 0;
                        b->path_idx = 0;
                        b->goal_lock_until = 0.0f;
                        b->next_goal_time = 0.0f;
                        b->next_path_time = 0.0f;
                        b->explore_lock_until = 0.0f;
                        b->recent_node_count = 0;
                        /* If off-graph inside a wide room/courtyard, point escape directly toward nearest re-entry node! */
                        {
                            int ren = (b->cur_node < 0)
                                      ? JB_NavFindGraphReentryNode(ent, b, b->goal_pos, goal_node) : -1;
                            if (ren >= 0 && jb_nav.nodes && ren < jb_nav.num_nodes)
                            {
                                vec3_t to_ren;
                                VectorSubtract(jb_nav.nodes[ren].origin, ent->s.origin, to_ren);
                                to_ren[2] = 0.0f;
                                if (VectorNormalize(to_ren) > 0.1f)
                                {
                                    VectorCopy(to_ren, b->escape_dir);
                                    b->escape_until = level.time + 1.35f;
                                }
                                else
                                {
                                    jb_pick_escape_heading(ent, b, wish_yaw, 1.45f, false);
                                }
                            }
                            else
                            {
                                jb_pick_escape_heading(ent, b, wish_yaw, 1.45f, false);
                            }
                        }
                        JB_NavResetBoxTrap(b, ent->s.origin);
                        JB_NavResetMacroLoop(b, ent->s.origin);
                        VectorCopy(ent->s.origin, b->stuck_ref_pos);
                        b->stuck_ref_time = level.time;
                        b->stuck_accum = 0.0f;
                        b->stuck_stage = 0;
                        return;
                    }
                }
            }
        }

        if (b->box_hist_count == 0 || jb_dist3d(ent->s.origin, b->box_last_pos) > 320.0f)
        {
            JB_NavResetBoxTrap(b, ent->s.origin);
            b->box_hist_x[0] = ent->s.origin[0];
            b->box_hist_y[0] = ent->s.origin[1];
            b->box_hist_step[0] = 0.0f;
            b->box_hist_head = 1;
            b->box_hist_count = 1;
            b->box_hist_time = level.time;
        }
        else if (node_loop_trapped || level.time - b->box_hist_time >= 0.20f)
        {
            qboolean is_box_trapped = node_loop_trapped;
            qboolean is_corridor_loop = node_loop_trapped;

            if (level.time - b->box_hist_time >= 0.20f)
            {
                float step2d = jb_dist2d(ent->s.origin, b->box_last_pos);
                int slot = b->box_hist_head;
                b->box_hist_x[slot] = ent->s.origin[0];
                b->box_hist_y[slot] = ent->s.origin[1];
                b->box_hist_step[slot] = step2d;
                b->box_hist_head = (slot + 1) % JB_BOX_HIST_LEN;
                if (b->box_hist_count < JB_BOX_HIST_LEN)
                    b->box_hist_count++;
                b->box_hist_time = level.time;
                VectorCopy(ent->s.origin, b->box_last_pos);
            }

            if (!is_box_trapped && b->box_hist_count >= (in_water ? 7 : 9))
            {
                int k, nwin = in_water ? ((b->box_hist_count >= 15) ? 15 : 7) : 9;
                int oldest = (b->box_hist_head - nwin + JB_BOX_HIST_LEN) % JB_BOX_HIST_LEN;
                int newest = (b->box_hist_head - 1 + JB_BOX_HIST_LEN) % JB_BOX_HIST_LEN;
                float min_x = 1e9f, max_x = -1e9f, min_y = 1e9f, max_y = -1e9f;
                float sum_step = 0.0f, dx, dy, box_diag, net_disp;

                for (k = 0; k < nwin; k++)
                {
                    int idx = (oldest + k) % JB_BOX_HIST_LEN;
                    float px = b->box_hist_x[idx];
                    float py = b->box_hist_y[idx];
                    if (px < min_x) min_x = px;
                    if (px > max_x) max_x = px;
                    if (py < min_y) min_y = py;
                    if (py > max_y) max_y = py;
                    if (k > 0) sum_step += b->box_hist_step[idx];
                }
                dx = max_x - min_x;
                dy = max_y - min_y;
                box_diag = sqrtf(dx * dx + dy * dy);
                dx = b->box_hist_x[newest] - b->box_hist_x[oldest];
                dy = b->box_hist_y[newest] - b->box_hist_y[oldest];
                net_disp = sqrtf(dx * dx + dy * dy);

                /* Swimming speed in Kingpin water is ~100-150 u/s: catch true canal wall-pins fast
                 * (last 7 samples / 1.4s < 38u, even after swimming openly!) BEFORE 1.5s hard-stalls,
                 * while keeping 100u/s open-river swimming (140u/1.4s, 300u/3.0s) 100% false-positive-free! */
                if (in_water)
                {
                    if (nwin >= 15 && box_diag < 72.0f)
                        is_box_trapped = true;
                    else
                    {
                        float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
                        int o7 = (b->box_hist_head - 7 + JB_BOX_HIST_LEN) % JB_BOX_HIST_LEN;
                        for (k = 0; k < 7; k++)
                        {
                            int idx = (o7 + k) % JB_BOX_HIST_LEN;
                            if (b->box_hist_x[idx] < x0) x0 = b->box_hist_x[idx];
                            if (b->box_hist_x[idx] > x1) x1 = b->box_hist_x[idx];
                            if (b->box_hist_y[idx] < y0) y0 = b->box_hist_y[idx];
                            if (b->box_hist_y[idx] > y1) y1 = b->box_hist_y[idx];
                        }
                        if (sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)) < 38.0f)
                            is_box_trapped = true;
                    }
                }
                else
                {
                    is_box_trapped = (box_diag < 130.0f ||
                                      (sum_step > 200.0f && (net_disp / sum_step) < 0.22f && box_diag < 175.0f)) ? true : false;
                }
            }

            /* Wider 5.2s (26-sample) labyrinth / small-room pacing detector (e.g. vip_felicity_ext_b6!) */
            if (!is_box_trapped && !in_water && b->box_hist_count >= 26)
            {
                int k, nwin = 26;
                int oldest = (b->box_hist_head - nwin + JB_BOX_HIST_LEN) % JB_BOX_HIST_LEN;
                int newest = (b->box_hist_head - 1 + JB_BOX_HIST_LEN) % JB_BOX_HIST_LEN;
                float min_x = 1e9f, max_x = -1e9f, min_y = 1e9f, max_y = -1e9f;
                float sum_step = 0.0f, dx, dy, box_diag, net_disp;

                for (k = 0; k < nwin; k++)
                {
                    int idx = (oldest + k) % JB_BOX_HIST_LEN;
                    float px = b->box_hist_x[idx];
                    float py = b->box_hist_y[idx];
                    if (px < min_x) min_x = px;
                    if (px > max_x) max_x = px;
                    if (py < min_y) min_y = py;
                    if (py > max_y) max_y = py;
                    if (k > 0) sum_step += b->box_hist_step[idx];
                }
                dx = max_x - min_x;
                dy = max_y - min_y;
                box_diag = sqrtf(dx * dx + dy * dy);
                dx = b->box_hist_x[newest] - b->box_hist_x[oldest];
                dy = b->box_hist_y[newest] - b->box_hist_y[oldest];
                net_disp = sqrtf(dx * dx + dy * dy);

                if (sum_step > 420.0f && box_diag < 340.0f && (net_disp / sum_step) < 0.20f)
                {
                    is_box_trapped = true;
                    is_corridor_loop = true;
                }
            }

            if (is_box_trapped)
            {
                /* Confirmed box-trap / labyrinth oscillation! Taboo trapped corridor nodes & backtrack cleanly! */
                int goal_node, li;
                qboolean mandatory_obj = (b->goal_type == JB_GOAL_BM_DEPOSIT ||
                                          b->goal_type == JB_GOAL_CR_VIP_ESCAPE ||
                                          b->goal_type == JB_GOAL_CR_PLANT ||
                                          b->goal_type == JB_GOAL_CR_DEFUSE ||
                                          b->goal_type == JB_GOAL_CR_RETRIEVE_BOMB) ? true : false;
                b->stuck_seconds += 0.20f;
                b->total_stuck_recoveries++;
                if (b->path_len > 0 && b->path_idx < b->path_len)
                {
                    int bad_node = b->path[b->path_idx];
                    if (b->cur_node >= 0)
                        JB_NavRecordEdgeResult(b->cur_node, bad_node, false);
                    if (!(in_water && jb_nav.nodes && bad_node >= 0 &&
                          bad_node < jb_nav.num_nodes && jb_nav.nodes[bad_node].type == JB_NODE_LADDER))
                        JB_NavAddTaboo(b, bad_node, 24.0f);
                }
                if (is_corridor_loop)
                {
                    if (b->cur_node >= 0)
                        JB_NavAddTaboo(b, b->cur_node, 28.0f);
                    if (b->prev_node >= 0)
                        JB_NavAddTaboo(b, b->prev_node, 28.0f);
                    for (li = 0; li < num_loop_nodes && li < 4; li++)
                    {
                        if (loop_nodes[li] >= 0)
                            JB_NavAddTaboo(b, loop_nodes[li], 28.0f);
                    }
                }
                goal_node = JB_NavFindNearestNode(b->goal_pos, 220.0f, true, b->goal_ent);
                /* NEVER blacklist own team's safe deposit, mandatory Crash objectives, or vertical pad/elevator pits */
                if (!mandatory_obj &&
                    !(!jb_nav.loaded_nod && b->goal_type == JB_GOAL_BM_RAID_SAFE) &&
                    !(!jb_nav.loaded_nod && (jb_nav.num_push_pads > 0 || jb_nav.num_elevators > 0) &&
                      b->goal_type == JB_GOAL_BM_CASH_DROP))
                {
                    float bl_dur = 26.0f;
                    if (goal_node >= 0 && !(!jb_nav.loaded_nod && b->goal_type == JB_GOAL_BM_CASH_DROP))
                        JB_NavAddTaboo(b, goal_node, 24.0f);
                    JB_NavBlacklistGoal(b, b->goal_item_idx, b->goal_ent, b->goal_pos, bl_dur);
                }
                if (b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items &&
                    jb_dist2d(ent->s.origin, b->goal_pos) < 180.0f &&
                    !JB_NavCanWalkDirect(ent, ent->s.origin, b->goal_pos))
                {
                    jb_nav.items[b->goal_item_idx].nearest_node = -1;
                }
                b->path_len = 0;
                b->path_idx = 0;
                b->goal_lock_until = 0.0f;
                b->next_goal_time = 0.0f;
                b->next_path_time = 0.0f;
                b->explore_lock_until = 0.0f;
                b->recent_node_count = 0;
                jb_pick_escape_heading(ent, b, wish_yaw, is_corridor_loop ? 1.45f : 1.05f, false);
                JB_NavResetBoxTrap(b, ent->s.origin);
                VectorCopy(ent->s.origin, b->stuck_ref_pos);
                b->stuck_ref_time = level.time;
                b->stuck_accum = 0.0f;
                b->stuck_stage = 0;
                return;
            }
        }
    }
    else
    {
        JB_NavResetBoxTrap(b, ent->s.origin);
        if (b->enemy && !JB_CombatShotBlockedByWorldGlass(ent, b->enemy))
            JB_NavResetMacroLoop(b, ent->s.origin);
    }

    /* Reset short-stall detector ONLY on real 2D horizontal movement (or real ladder climbing).
     * Water uses 14u reset (swim speed ~110 u/s vs 320 u/s on land) so open-river swimming never stalls! */
    moved = jb_dist2d(ent->s.origin, b->stuck_ref_pos);
    if (moved > reset_dist || (on_ladder && fabsf(ent->s.origin[2] - b->stuck_ref_pos[2]) > 28.0f))
    {
        VectorCopy(ent->s.origin, b->stuck_ref_pos);
        b->stuck_ref_time = level.time;
        b->stuck_accum = 0.0f;
        b->stuck_stage = 0;
        b->yaw_reversal_accum = 0.0f;
        return;
    }

    /* Never count active shootable-enemy combat dueling as wall-stuck
     * (enemies only visible behind unbreakable worldspawn glass NEVER freeze stuck recovery!). */
    if (b->enemy && b->enemy_lost_time <= 0.0f &&
        !JB_CombatShotBlockedByWorldGlass(ent, b->enemy))
    {
        VectorCopy(ent->s.origin, b->stuck_ref_pos);
        b->stuck_ref_time = level.time;
        b->stuck_accum = 0.0f;
        b->stuck_stage = 0;
        return;
    }

    /* Gate 4 telemetry: accumulate real 2D traversal stall time only when Stage 1 peel failed */
    if (elapsed >= stat_delay && !on_ladder)
        b->stuck_seconds += dt;

    /* Crisp zero-double-delay staged escape (land: 0.25/0.55/0.95s; water: 1.00/1.50/2.10s!) */
    if (elapsed >= base_delay)
    {
        b->stuck_accum += dt;
        if (b->stuck_accum >= st3_dur && b->stuck_stage < 3)
        {
            /* Stage 3: crouch-duck + back-out escape, taboo & blacklist goal, force fresh reachable goal */
            int goal_node;
            qboolean mandatory_obj = (b->goal_type == JB_GOAL_BM_DEPOSIT ||
                                      b->goal_type == JB_GOAL_CR_VIP_ESCAPE ||
                                      b->goal_type == JB_GOAL_CR_PLANT ||
                                      b->goal_type == JB_GOAL_CR_DEFUSE ||
                                      b->goal_type == JB_GOAL_CR_RETRIEVE_BOMB) ? true : false;
            b->stuck_stage = 3;
            b->total_stuck_recoveries++;
            if (b->path_len > 0 && b->path_idx < b->path_len)
            {
                int bad_node = b->path[b->path_idx];
                if (b->cur_node >= 0)
                    JB_NavRecordEdgeResult(b->cur_node, bad_node, false);
                if (!(in_water && jb_nav.nodes && bad_node >= 0 &&
                      bad_node < jb_nav.num_nodes && jb_nav.nodes[bad_node].type == JB_NODE_LADDER))
                    JB_NavAddTaboo(b, bad_node, 28.0f);
            }
            goal_node = JB_NavFindNearestNode(b->goal_pos, 220.0f, true, b->goal_ent);
            if (!mandatory_obj &&
                !(!jb_nav.loaded_nod && b->goal_type == JB_GOAL_BM_RAID_SAFE) &&
                !(!jb_nav.loaded_nod && (jb_nav.num_push_pads > 0 || jb_nav.num_elevators > 0) &&
                  b->goal_type == JB_GOAL_BM_CASH_DROP))
            {
                float bl_dur = 26.0f;
                if (goal_node >= 0 && !(!jb_nav.loaded_nod && b->goal_type == JB_GOAL_BM_CASH_DROP))
                    JB_NavAddTaboo(b, goal_node, 28.0f);
                JB_NavBlacklistGoal(b, b->goal_item_idx, b->goal_ent, b->goal_pos, bl_dur);
            }
            if (b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items &&
                jb_dist2d(ent->s.origin, b->goal_pos) < 180.0f &&
                !JB_NavCanWalkDirect(ent, ent->s.origin, b->goal_pos))
            {
                jb_nav.items[b->goal_item_idx].nearest_node = -1;
            }

            b->path_len = 0;
            b->path_idx = 0;
            b->goal_lock_until = 0.0f;
            b->next_goal_time = 0.0f;
            b->next_path_time = 0.0f;
            b->explore_lock_until = 0.0f;
            b->crouch_until = level.time + 0.45f;
            jb_pick_escape_heading(ent, b, wish_yaw, 1.00f, false);
            JB_NavResetBoxTrap(b, ent->s.origin);

            VectorCopy(ent->s.origin, b->stuck_ref_pos);
            b->stuck_ref_time = level.time;
            b->stuck_accum = 0.0f;
            b->stuck_stage = 0;
        }
        else if (b->stuck_accum >= st2_dur && b->stuck_stage < 2)
        {
            /* Stage 2: fail current edge, taboo waypoint, blacklist close unreachable goal, back-out cleanly */
            b->stuck_stage = 2;
            b->total_stuck_recoveries++;
            if (b->path_len > 0 && b->path_idx < b->path_len)
            {
                int bad_node = b->path[b->path_idx];
                if (b->cur_node >= 0)
                    JB_NavRecordEdgeResult(b->cur_node, bad_node, false);
                if (!(in_water && jb_nav.nodes && bad_node >= 0 &&
                      bad_node < jb_nav.num_nodes && jb_nav.nodes[bad_node].type == JB_NODE_LADDER))
                    JB_NavAddTaboo(b, bad_node, 20.0f);
            }
            if ((b->path_len == 0 || jb_dist2d(ent->s.origin, b->goal_pos) < 260.0f) &&
                b->goal_type != JB_GOAL_BM_DEPOSIT &&
                b->goal_type != JB_GOAL_CR_VIP_ESCAPE &&
                b->goal_type != JB_GOAL_CR_PLANT &&
                b->goal_type != JB_GOAL_CR_DEFUSE &&
                b->goal_type != JB_GOAL_CR_RETRIEVE_BOMB &&
                !(!jb_nav.loaded_nod && b->goal_type == JB_GOAL_BM_RAID_SAFE) &&
                !(!jb_nav.loaded_nod && (jb_nav.num_push_pads > 0 || jb_nav.num_elevators > 0) &&
                  b->goal_type == JB_GOAL_BM_CASH_DROP))
            {
                float bl_dur = 20.0f;
                JB_NavBlacklistGoal(b, b->goal_item_idx, b->goal_ent, b->goal_pos, bl_dur);
                b->next_goal_time = 0.0f;
            }
            b->path_len = 0;
            b->path_idx = 0;
            b->goal_lock_until = 0.0f;
            b->next_path_time = 0.0f;
            jb_pick_escape_heading(ent, b, wish_yaw, 0.80f, false);
        }
        else if (b->stuck_accum >= st1_dur && b->stuck_stage < 1)
        {
            /* Stage 1: instant lateral peel off wall/doorframe/minecart before real stall builds! */
            b->stuck_stage = 1;
            jb_pick_escape_heading(ent, b, wish_yaw, 0.60f, true);
        }
    }
}

static void jb_project_wish_to_ucmd(const jb_bot_t *b, const vec3_t wish_dir, float speed, usercmd_t *ucmd)
{
    vec3_t view_ang, fwd, right;
    VectorSet(view_ang, 0.0f, b->cur_angles[YAW], 0.0f);
    AngleVectors(view_ang, fwd, right, NULL);
    fwd[2] = 0.0f; VectorNormalize(fwd);
    right[2] = 0.0f; VectorNormalize(right);

    ucmd->forwardmove = (short)(DotProduct(wish_dir, fwd) * speed);
    ucmd->sidemove = (short)(DotProduct(wish_dir, right) * speed);
}

static qboolean jb_ent_is_crusher_mover(const edict_t *e)
{
    if (!e || !e->inuse)
        return false;
    if (e->classname &&
        (strcmp(e->classname, "func_door") == 0 ||
         strcmp(e->classname, "func_door_rotating") == 0 ||
         strcmp(e->classname, "func_plat") == 0 ||
         strcmp(e->classname, "func_train") == 0))
        return true;
    if (e->movetype == MOVETYPE_PUSH && e->solid == SOLID_BSP)
        return true;
    return false;
}

static qboolean jb_mover_is_descending(const edict_t *e)
{
    const edict_t *dm;
    if (!e || !e->inuse)
        return false;
    dm = (e->teammaster && e->teammaster->inuse) ? e->teammaster : e;
    if (e->velocity[2] < -4.0f || dm->velocity[2] < -4.0f)
        return true;
    if (dm->moveinfo.state == STATE_DOWN && dm->moveinfo.end_origin[2] > dm->moveinfo.start_origin[2] + 8.0f)
        return true;
    if (dm->moveinfo.state == STATE_UP && dm->moveinfo.end_origin[2] < dm->moveinfo.start_origin[2] - 8.0f)
        return true;
    return false;
}

static qboolean jb_point_in_mover_xy(const vec3_t pos, const edict_t *m, float pad)
{
    if (!m)
        return false;
    return (pos[0] >= m->absmin[0] - pad && pos[0] <= m->absmax[0] + pad &&
            pos[1] >= m->absmin[1] - pad && pos[1] <= m->absmax[1] + pad) ? true : false;
}

/* Detect descending vertical doors/plats/elevators/trains overhead or directly ahead
 * (prevents repeated `was squished` deaths on bom_carrier_b2 hangar lifts & blast doors!)
 * as well as swinging func_door_rotating panels. Returns true if wish_dir / base_speed was overridden. */
qboolean JB_NavAvoidCrusher(edict_t *bot_ent, jb_bot_t *b, vec3_t wish_dir, float *base_speed_io)
{
    vec3_t up_s, up_e;
    trace_t tr_up;

    if (!bot_ent || !b || !wish_dir || !base_speed_io || !gi.trace)
        return false;

    /* 1. Overhead descending crusher/elevator/door right above our head -> sprint OUT of its footprint! */
    VectorSet(up_s, bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] + 20.0f);
    VectorSet(up_e, bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] + 152.0f);
    tr_up = gi.trace(up_s, tv(-14.0f, -14.0f, 0.0f), tv(14.0f, 14.0f, 4.0f), up_e, bot_ent, MASK_SOLID);
    if (tr_up.fraction < 1.0f && tr_up.ent && jb_ent_is_crusher_mover(tr_up.ent) &&
        jb_mover_is_descending(tr_up.ent))
    {
        edict_t *mover = tr_up.ent;
        int k;
        float best_sc = -9999.0f;
        vec3_t best_dir;
        VectorSet(best_dir, 1.0f, 0.0f, 0.0f);

        for (k = 0; k < 8; k++)
        {
            float y = (float)k * 45.0f;
            vec3_t ang, dir, test_pt;
            qboolean haz = false;
            float frac = jb_probe_dir_water(bot_ent, y, 112.0f, NULL, &haz, NULL, NULL);
            float sc = frac * 2.0f;

            VectorSet(ang, 0.0f, y, 0.0f);
            AngleVectors(ang, dir, NULL, NULL);
            dir[2] = 0.0f;
            VectorNormalize(dir);

            VectorMA(bot_ent->s.origin, 72.0f * frac, dir, test_pt);
            if (!jb_point_in_mover_xy(test_pt, mover, 18.0f))
                sc += 2.4f; /* Leaves the descending crusher's XY footprint cleanly! */
            if (haz)
                sc -= 2.5f;
            if (VectorLength(wish_dir) > 0.1f)
                sc += DotProduct(dir, wish_dir) * 0.35f;

            if (sc > best_sc)
            {
                best_sc = sc;
                VectorCopy(dir, best_dir);
            }
        }

        VectorCopy(best_dir, wish_dir);
        *base_speed_io = 380.0f;
        b->anchor_hold_until = 0.0f;
        b->crouch_until = 0.0f;
        b->stuck_ref_time = level.time;
        b->stuck_accum = 0.0f;
        return true;
    }

    /* 2. Moving door / descending vertical crusher directly ahead along wish_dir -> step back or wait outside! */
    if (bot_ent->groundentity && *base_speed_io > 10.0f && VectorLength(wish_dir) > 0.1f)
    {
        vec3_t d_eye, d_end, hi_s, hi_e;
        trace_t dtr, htr;
        edict_t *hit_m = NULL;

        VectorSet(d_eye, bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] + 18.0f);
        VectorMA(d_eye, 52.0f, wish_dir, d_end);
        dtr = gi.trace(d_eye, vec3_origin, vec3_origin, d_end, bot_ent, MASK_SOLID);
        if (dtr.fraction < 1.0f && dtr.ent && jb_ent_is_crusher_mover(dtr.ent))
            hit_m = dtr.ent;

        if (!hit_m)
        {
            VectorSet(hi_s, bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] + 58.0f);
            VectorMA(hi_s, 64.0f, wish_dir, hi_e);
            htr = gi.trace(hi_s, vec3_origin, vec3_origin, hi_e, bot_ent, MASK_SOLID);
            if (htr.fraction < 1.0f && htr.ent && jb_ent_is_crusher_mover(htr.ent))
                hit_m = htr.ent;
        }

        if (hit_m)
        {
            edict_t *dm = (hit_m->teammaster && hit_m->teammaster->inuse) ? hit_m->teammaster : hit_m;
            if (hit_m->classname && strcmp(hit_m->classname, "func_door_rotating") == 0)
            {
                if (dm->moveinfo.state == STATE_UP || dm->moveinfo.state == STATE_DOWN)
                {
                    if (dtr.fraction < 0.55f)
                    {
                        VectorScale(wish_dir, -1.0f, wish_dir);
                        *base_speed_io = 165.0f;
                    }
                    else
                    {
                        /* Wait cleanly just outside the swinging panel arc instead of fleeing the doorway! */
                        *base_speed_io = 0.0f;
                    }
                    b->stuck_ref_time = level.time;
                    b->stuck_accum = 0.0f;
                    return true;
                }
            }
            else if (jb_mover_is_descending(hit_m))
            {
                if (jb_point_in_mover_xy(bot_ent->s.origin, hit_m, 16.0f))
                {
                    /* Inside footprint of a closing door/lift ahead -> back out fast! */
                    VectorScale(wish_dir, -1.0f, wish_dir);
                    *base_speed_io = 360.0f;
                }
                else
                {
                    /* Outside footprint -> back off slightly instead of walking under closing crusher! */
                    VectorScale(wish_dir, -1.0f, wish_dir);
                    *base_speed_io = 150.0f;
                }
                b->stuck_ref_time = level.time;
                b->stuck_accum = 0.0f;
                return true;
            }
        }
    }

    return false;
}

void JB_NavSteer(edict_t *bot_ent, jb_bot_t *b, float dt, vec3_t desired_pos, qboolean has_target, usercmd_t *ucmd, vec3_t wish_move_out)
{
    static const float feeler_offsets[9] = { 0.0f, -25.0f, 25.0f, -55.0f, 55.0f, -90.0f, 90.0f, -125.0f, 125.0f };
    vec3_t desired_copy;
    vec3_t to_target, wish_dir, ladder_dir;
    float desired_yaw, best_yaw, best_score = -9999.0f;
    float base_speed = 320.0f;
    qboolean want_jump = false;
    qboolean force_ledge_jump = false;
    qboolean approach_takeoff = false;
    qboolean center_ok = true;
    qboolean on_ladder;
    jb_ladder_info_t linfo;
    qboolean approaching_ladder = false;
    qboolean approaching_waterjump = false;
    qboolean just_left_ladder = false;
    qboolean just_left_ladder_dry = false;
    qboolean need_crouch_pass = false;
    qboolean escaping = (b->escape_until > level.time && VectorLength(b->escape_dir) > 0.1f);
    int i;

    if (desired_pos)
    {
        VectorCopy(desired_pos, desired_copy);
        desired_pos = desired_copy;
    }
    VectorClear(wish_dir);
    VectorClear(ladder_dir);
    memset(&linfo, 0, sizeof(linfo));
    if (!JB_BehavEnabled(JB_BEHAV_MOVE))
    {
        ucmd->forwardmove = 0;
        ucmd->sidemove = 0;
        ucmd->upmove = 0;
        b->stuck_ref_time = level.time;
        b->stuck_accum = 0.0f;
        JB_NavResetBoxTrap(b, bot_ent->s.origin);
        VectorClear(wish_move_out);
        return;
    }
    /* Probe with standing hull height when trying to climb UP so a briefly crouched bot
     * approaching an elevated floating ladder (e.g. bom_550hope z=-224 above floor z=-288)
     * still detects it, stands up, and latches cleanly! */
    {
        qboolean want_stand_lad = (has_target && desired_pos[2] > bot_ent->s.origin[2] + 24.0f) ? true : false;
        if (!want_stand_lad && jb_nav.nodes && b->path_len > 0 && b->path_idx < b->path_len)
        {
            int wn_chk = b->path[b->path_idx];
            if (wn_chk >= 0 && wn_chk < jb_nav.num_nodes && jb_nav.nodes[wn_chk].type == JB_NODE_LADDER)
                want_stand_lad = true;
        }
        on_ladder = jb_probe_ladder_info(bot_ent, want_stand_lad, &linfo);
        if (on_ladder)
            VectorCopy(linfo.ladder_dir, ladder_dir);
    }

    /* ---------------------------------------------------------------------
     * 0a. Active Water-Exit & Demo-Backed Opaque-Water Sneaky-Escape Control
     *     Handles:
     *       - Mid-waterjump vault continuation (PMF_TIME_WATERJUMP)
     *       - Opaque-water submerged dive (wl=3 below opaque surface to break LOS)
     *       - Recessed canal ladder alcove centerline alignment + rung climb (team_green_river!)
     *       - Exact PM_CheckSpecialMovement lip alignment + wl==1 PMF_JUMP_HELD release (team_combat!)
     * --------------------------------------------------------------------- */
    if (bot_ent->client && (bot_ent->client->ps.pmove.pm_flags & PMF_TIME_WATERJUMP))
    {
        vec3_t wj_dir;
        if (b->water_exit_idx >= 0 && b->water_exit_idx < jb_nav.num_water_exits)
            VectorSubtract(jb_nav.water_exits[b->water_exit_idx].dry_pos, bot_ent->s.origin, wj_dir);
        else if (has_target)
            VectorSubtract(desired_pos, bot_ent->s.origin, wj_dir);
        else
            AngleVectors(b->cur_angles, wj_dir, NULL, NULL);
        wj_dir[2] = 0.0f;
        if (VectorLength(wj_dir) > 2.0f)
            VectorNormalize(wj_dir);
        else
            VectorSet(wj_dir, 1.0f, 0.0f, 0.0f);
        b->waterjump_time = level.time;
        b->ideal_angles[YAW] = JB_AngleMod(vectoyaw(wj_dir));
        b->ideal_angles[PITCH] = 0.0f;
        b->gaze_mode = JB_GAZE_COMBAT;
        b->box_hist_time = level.time;
        VectorCopy(bot_ent->s.origin, b->box_last_pos);
        jb_project_wish_to_ucmd(b, wj_dir, 380.0f, ucmd);
        ucmd->upmove = 0;
        VectorCopy(wj_dir, wish_move_out);
        return;
    }

    if (b->water_escape_active && b->water_escape_phase == JB_WESC_SUBMERGED && bot_ent->waterlevel >= 1)
    {
        vec3_t sw_dir;
        float wz = b->water_escape_water_z;
        VectorSubtract(b->water_escape_exit, bot_ent->s.origin, sw_dir);
        sw_dir[2] = 0.0f;
        if (VectorLength(sw_dir) > 4.0f)
            VectorNormalize(sw_dir);
        else
            VectorSet(sw_dir, 1.0f, 0.0f, 0.0f);

        /* Dive cleanly below opaque surface (origin.z <= wz - 34u -> eyes & head 100% hidden!)
         * while swimming full speed toward our pre-verified dry exit! */
        jb_project_wish_to_ucmd(b, sw_dir, 380.0f, ucmd);
        if (bot_ent->waterlevel < 3 || bot_ent->s.origin[2] > wz - 34.0f)
            ucmd->upmove = -260;
        else if (bot_ent->s.origin[2] < wz - 56.0f)
            ucmd->upmove = 120;
        else
            ucmd->upmove = 0;

        b->ideal_angles[YAW] = JB_AngleMod(vectoyaw(sw_dir));
        b->ideal_angles[PITCH] = (bot_ent->waterlevel < 3) ? 28.0f : 0.0f;
        b->gaze_mode = JB_GAZE_ALERT;
        b->box_hist_time = level.time;
        VectorCopy(bot_ent->s.origin, b->box_last_pos);
        VectorCopy(sw_dir, wish_move_out);
        return;
    }

    if (!escaping &&
        b->water_exit_idx >= 0 && b->water_exit_idx < jb_nav.num_water_exits &&
        (!b->water_escape_active || b->water_escape_phase == JB_WESC_EXITING) &&
        !(bot_ent->waterlevel == 1 && bot_ent->groundentity &&
          JB_NavPointWaterIsShallow(bot_ent->s.origin, NULL, NULL)) &&
        (bot_ent->waterlevel >= 1 ||
         (!bot_ent->groundentity && jb_nav.water_exits[b->water_exit_idx].is_ladder &&
          bot_ent->s.origin[2] < jb_nav.water_exits[b->water_exit_idx].top_pos[2] + 8.0f &&
          jb_dist2d(bot_ent->s.origin, jb_nav.water_exits[b->water_exit_idx].entry_pos) < 88.0f)))
    {
        const jb_water_exit_t *ex = &jb_nav.water_exits[b->water_exit_idx];
        float d_ent = jb_dist2d(bot_ent->s.origin, ex->entry_pos);

        if (ex->is_push_pad && d_ent < 160.0f)
        {
            vec3_t to_pad;

            if (b->water_exit_start_time <= 0.0f || bot_ent->s.origin[2] > b->water_exit_start_z + 18.0f)
            {
                b->water_exit_start_time = level.time;
                b->water_exit_start_z = bot_ent->s.origin[2];
            }
            else if ((level.time - b->water_exit_start_time) > 2.6f)
            {
                b->water_exit_taboo_until[b->water_exit_idx] = level.time + 12.0f;
                b->water_exit_idx = -1;
                b->water_exit_lock_until = 0.0f;
                b->water_exit_start_time = 0.0f;
                b->path_len = 0;
                b->path_idx = 0;
                goto skip_water_exit_ctrl;
            }

            VectorSubtract(ex->entry_pos, bot_ent->s.origin, to_pad);
            to_pad[2] = 0.0f;
            if (VectorLength(to_pad) > 2.0f)
                VectorNormalize(to_pad);
            else
                VectorCopy(ex->inward_dir, to_pad);

            b->ideal_angles[YAW] = JB_AngleMod(vectoyaw(to_pad));
            b->ideal_angles[PITCH] = 0.0f;
            b->gaze_mode = JB_GAZE_COMBAT;
            b->box_hist_time = level.time;
            VectorCopy(bot_ent->s.origin, b->box_last_pos);
            jb_project_wish_to_ucmd(b, to_pad, 380.0f, ucmd);
            ucmd->upmove = (bot_ent->waterlevel >= 3 || bot_ent->s.origin[2] < ex->water_z - 14.0f) ? 260 : 120;
            VectorCopy(to_pad, wish_move_out);
            return;
        }
        else if (ex->is_ladder && d_ent < 140.0f)
        {
            vec3_t tang, rel, move_d;
            float lat, front_d, max_lat;

            /* Watchdog: if no Z climb progress after 2.4s at this ladder exit, taboo it & switch exits! */
            if (b->water_exit_start_time <= 0.0f || bot_ent->s.origin[2] > b->water_exit_start_z + 12.0f)
            {
                b->water_exit_start_time = level.time;
                b->water_exit_start_z = bot_ent->s.origin[2];
            }
            else if ((level.time - b->water_exit_start_time) > 2.4f)
            {
                b->water_exit_taboo_until[b->water_exit_idx] = level.time + 12.0f;
                b->water_exit_idx = -1;
                b->water_exit_lock_until = 0.0f;
                b->water_exit_start_time = 0.0f;
                b->path_len = 0;
                b->path_idx = 0;
                goto skip_water_exit_ctrl;
            }

            VectorSet(tang, -ex->inward_dir[1], ex->inward_dir[0], 0.0f);
            VectorSubtract(bot_ent->s.origin, ex->entry_pos, rel);
            lat = rel[0] * tang[0] + rel[1] * tang[1];
            front_d = -(rel[0] * ex->inward_dir[0] + rel[1] * ex->inward_dir[1]);
            /* Fit 32u player hull cleanly inside narrow recessed alcove (e.g. half_width=22 -> max_lat=5u!) */
            max_lat = ex->half_width - 17.0f;
            if (max_lat < 4.5f) max_lat = 4.5f;
            if (max_lat > 12.0f) max_lat = 12.0f;

            b->box_hist_time = level.time;
            VectorCopy(bot_ent->s.origin, b->box_last_pos);

            if (bot_ent->s.origin[2] >= ex->top_pos[2] - 10.0f)
            {
                /* Stage 3: Top-lip dismount straight onto dry canal bank! */
                VectorSubtract(ex->dry_pos, bot_ent->s.origin, move_d);
                move_d[2] = 0.0f;
                if (VectorLength(move_d) > 0.01f) VectorNormalize(move_d);
                else VectorCopy(ex->inward_dir, move_d);
                b->ladder_time = level.time;
                b->ideal_angles[YAW] = JB_AngleMod(vectoyaw((vec_t *)ex->inward_dir));
                b->ideal_angles[PITCH] = 0.0f;
                b->gaze_mode = JB_GAZE_COMBAT;
                jb_project_wish_to_ucmd(b, move_d, 380.0f, ucmd);
                ucmd->upmove = (bot_ent->s.origin[2] < ex->top_pos[2] + 1.0f) ? 320 : 0;
                VectorCopy(move_d, wish_move_out);
                return;
            }
            else if (fabsf(lat) > max_lat)
            {
                /* Stage 1: Critically-damped lateral alignment onto recessed ladder centerline!
                 * Uses lateral velocity damping (lat + lat_vel * 0.30) so water inertia never overshoots! */
                float lat_vel = bot_ent->velocity[0] * tang[0] + bot_ent->velocity[1] * tang[1];
                float lat_pred = lat + lat_vel * 0.30f;
                float lat_cmd = -lat_pred * 14.0f;
                float in_cmd;
                float move_spd;
                if (lat_cmd > 300.0f) lat_cmd = 300.0f;
                if (lat_cmd < -300.0f) lat_cmd = -300.0f;
                if (front_d < 16.0f)
                    in_cmd = -140.0f; /* Back slightly off concrete jamb while sliding to center */
                else if (front_d > 34.0f)
                    in_cmd = 180.0f;
                else
                    in_cmd = 0.0f;

                move_d[0] = tang[0] * lat_cmd + ex->inward_dir[0] * in_cmd;
                move_d[1] = tang[1] * lat_cmd + ex->inward_dir[1] * in_cmd;
                move_d[2] = 0.0f;
                move_spd = VectorLength(move_d);
                if (move_spd > 4.0f)
                {
                    VectorScale(move_d, 1.0f / move_spd, move_d);
                    if (move_spd > 340.0f) move_spd = 340.0f;
                    if (move_spd < 90.0f)  move_spd = 90.0f;
                }
                else
                {
                    VectorCopy(ex->inward_dir, move_d);
                    move_spd = 120.0f;
                }
                b->ladder_time = level.time;
                b->ideal_angles[YAW] = JB_AngleMod(vectoyaw((vec_t *)ex->inward_dir));
                b->ideal_angles[PITCH] = 0.0f;
                b->gaze_mode = JB_GAZE_COMBAT;
                jb_project_wish_to_ucmd(b, move_d, move_spd, ucmd);
                ucmd->upmove = (bot_ent->waterlevel >= 3) ? 240 : ((bot_ent->s.origin[2] < ex->water_z - 14.0f) ? 160 : 0);
                VectorCopy(move_d, wish_move_out);
                return;
            }
            else
            {
                /* Stage 2: Centered in alcove! Face rungs squarely, damp lateral drift, drive in & climb UP! */
                float lat_vel = bot_ent->velocity[0] * tang[0] + bot_ent->velocity[1] * tang[1];
                float lat_corr = -(lat + lat_vel * 0.28f) * 0.14f;
                if (lat_corr > 0.35f) lat_corr = 0.35f;
                if (lat_corr < -0.35f) lat_corr = -0.35f;
                move_d[0] = ex->inward_dir[0] + tang[0] * lat_corr;
                move_d[1] = ex->inward_dir[1] + tang[1] * lat_corr;
                move_d[2] = 0.0f;
                VectorNormalize(move_d);
                b->ladder_time = level.time;
                b->ideal_angles[YAW] = JB_AngleMod(vectoyaw((vec_t *)ex->inward_dir));
                b->ideal_angles[PITCH] = -22.0f;
                b->gaze_mode = JB_GAZE_COMBAT;
                jb_project_wish_to_ucmd(b, move_d, 380.0f, ucmd);
                ucmd->upmove = 400;
                VectorCopy(move_d, wish_move_out);
                return;
            }
        }
        else if (!ex->is_ladder && d_ent < 104.0f)
        {
            vec3_t to_dry, move_d;

            if (b->water_exit_start_time <= 0.0f || bot_ent->s.origin[2] > b->water_exit_start_z + 10.0f)
            {
                b->water_exit_start_time = level.time;
                b->water_exit_start_z = bot_ent->s.origin[2];
            }
            else if ((level.time - b->water_exit_start_time) > 2.2f)
            {
                b->water_exit_taboo_until[b->water_exit_idx] = level.time + 12.0f;
                b->water_exit_idx = -1;
                b->water_exit_lock_until = 0.0f;
                b->water_exit_start_time = 0.0f;
                b->path_len = 0;
                b->path_idx = 0;
                goto skip_water_exit_ctrl;
            }

            VectorSubtract(ex->dry_pos, bot_ent->s.origin, to_dry);
            to_dry[2] = 0.0f;
            if (VectorLength(to_dry) > 2.0f) VectorNormalize(to_dry);
            else VectorCopy(ex->inward_dir, to_dry);

            move_d[0] = ex->inward_dir[0] * 0.65f + to_dry[0] * 0.35f;
            move_d[1] = ex->inward_dir[1] * 0.65f + to_dry[1] * 0.35f;
            move_d[2] = 0.0f;
            if (VectorLength(move_d) > 0.1f) VectorNormalize(move_d);
            else VectorCopy(ex->inward_dir, move_d);

            b->waterjump_time = level.time;
            b->ideal_angles[YAW] = JB_AngleMod(vectoyaw((vec_t *)ex->inward_dir));
            b->ideal_angles[PITCH] = 0.0f;
            b->gaze_mode = JB_GAZE_COMBAT;
            b->box_hist_time = level.time;
            VectorCopy(bot_ent->s.origin, b->box_last_pos);
            jb_project_wish_to_ucmd(b, move_d, 380.0f, ucmd);

            if (bot_ent->waterlevel >= 3)
            {
                ucmd->upmove = 320;
            }
            else if (bot_ent->waterlevel == 2)
            {
                if (ex->dry_pos[2] - 24.0f <= ex->water_z + 2.0f)
                {
                    /* Shallow walkable shelf / submerged pool stairs: swim smoothly up & onto the shelf! */
                    ucmd->upmove = (bot_ent->s.origin[2] < ex->water_z - 4.0f) ? 260 : 80;
                }
                else
                {
                    /* Exact PM_CheckSpecialMovement vertical alignment for dry bank curb vault */
                    vec3_t s1, s2;
                    int c1, c2;
                    VectorMA(bot_ent->s.origin, 30.0f, (vec_t *)ex->inward_dir, s1);
                    s1[2] += 4.0f;
                    VectorCopy(s1, s2); s2[2] += 16.0f;
                    c1 = gi.pointcontents(s1);
                    c2 = gi.pointcontents(s2);
                    if ((c1 & CONTENTS_SOLID) && !c2)
                        ucmd->upmove = 240;
                    else if ((c1 & CONTENTS_SOLID) && (c2 & CONTENTS_SOLID))
                        ucmd->upmove = 320;
                    else
                        ucmd->upmove = (bot_ent->s.origin[2] < ex->water_z - 6.0f) ? 240 : 0;
                }
            }
            else
            {
                /* waterlevel == 1: release PMF_JUMP_HELD for 1 tick if stuck holding jump on shallow ledge! */
                if (bot_ent->groundentity && bot_ent->client &&
                    (bot_ent->client->ps.pmove.pm_flags & PMF_JUMP_HELD))
                    ucmd->upmove = 0;
                else
                    ucmd->upmove = 320;
            }
            VectorCopy(move_d, wish_move_out);
            return;
        }
        else
        {
            /* Still swimming toward the exit from farther away: arm watchdog fresh when we arrive */
            b->water_exit_start_time = level.time;
            b->water_exit_start_z = bot_ent->s.origin[2];
        }
    }
skip_water_exit_ctrl:

    /* ---------------------------------------------------------------------
     * 0. Active JB_EDGE_JUMP / JB_EDGE_TRICK lifecycle: double-jump second tap,
     *    landing/whiff classification & exact Q2 PM_AirAccelerate air-control
     * --------------------------------------------------------------------- */
    if (b->air_jumping)
    {
        qboolean is_trick = (b->trick_phase == JB_TPHASE_AIR || b->trick_phase == JB_TPHASE_DOUBLE_TAP) ? true : false;
        const jb_trick_meta_t *active_tm = (is_trick && b->trick_idx >= 0 && b->trick_idx < jb_nav.num_tricks)
            ? &jb_nav.tricks[b->trick_idx] : NULL;

        if (!bot_ent->groundentity)
            b->trick_jump_released = true;

        /* JB_TRICK_DOUBLE intermediate step touch: bypass 0.35s jump_cooldown and immediately fire tap #2! */
        if (b->trick_phase == JB_TPHASE_DOUBLE_TAP && !b->trick_double_fired &&
            b->trick_jump_released && bot_ent->groundentity && active_tm &&
            (level.time - b->jump_start_time) >= 0.08f && (level.time - b->jump_start_time) <= 0.72f)
        {
            float d_land = jb_dist2d(bot_ent->s.origin, active_tm->landing_pos);
            float d_step = jb_dist2d(bot_ent->s.origin, active_tm->apex_pos);
            if (d_step <= 105.0f && (d_land > 48.0f || bot_ent->s.origin[2] < active_tm->landing_pos[2] - 18.0f))
            {
                vec3_t to_l, wish_d;
                VectorSubtract(active_tm->landing_pos, bot_ent->s.origin, to_l);
                to_l[2] = 0.0f;
                if (VectorLength(to_l) > 4.0f)
                {
                    VectorNormalize(to_l);
                    VectorCopy(to_l, wish_d);
                }
                else
                {
                    vec3_t la;
                    VectorSet(la, 0.0f, b->jump_launch_yaw, 0.0f);
                    AngleVectors(la, wish_d, NULL, NULL);
                    wish_d[2] = 0.0f;
                    VectorNormalize(wish_d);
                }
                jb_project_wish_to_ucmd(b, wish_d, 380.0f, ucmd);
                ucmd->upmove = 280;
                b->jump_cooldown = 0.0f; /* Explicit double-jump second-tap cooldown bypass! */
                b->trick_double_fired = true;
                b->trick_jump_released = false;
                b->trick_phase = JB_TPHASE_AIR;
                if (b->path_len > 0 && b->path_idx < b->path_len &&
                    jb_nav.nodes && jb_nav.nodes[b->path[b->path_idx]].type == JB_NODE_AIR)
                {
                    b->prev_node = b->path[b->path_idx];
                    b->path_idx++;
                    b->last_path_idx = b->path_idx;
                    b->path_progress_time = level.time;
                }
                VectorCopy(wish_d, wish_move_out);
                return;
            }
        }

        if (on_ladder || bot_ent->waterlevel >= 2 || (level.time - b->jump_start_time) > (is_trick ? 2.6f : 3.2f))
        {
            if (is_trick && b->trick_idx >= 0)
            {
                b->trick_whiffs++;
                JB_NavRecordTrickResult(b, b->trick_idx, false);
                b->path_len = 0;
                b->path_idx = 0;
                b->next_path_time = 0.0f;
            }
            b->air_jumping = false;
            b->trick_phase = JB_TPHASE_NONE;
            b->trick_idx = -1;
        }
        else if (bot_ent->groundentity && (level.time - b->jump_start_time) > 0.14f)
        {
            qboolean landed_ok = false;
            if (jb_nav.nodes && b->jump_land_node >= 0 && b->jump_land_node < jb_nav.num_nodes)
            {
                float d2l = jb_dist2d(bot_ent->s.origin, jb_nav.nodes[b->jump_land_node].origin);
                float dzl = fabsf(bot_ent->s.origin[2] - jb_nav.nodes[b->jump_land_node].origin[2]);
                if ((is_trick && d2l < 110.0f && dzl < 40.0f) || (!is_trick && jb_dist3d(bot_ent->s.origin, jb_nav.nodes[b->jump_land_node].origin) < 115.0f))
                    landed_ok = true;
            }
            if (landed_ok)
            {
                JB_NavRecordEdgeResult(b->jump_from_node, b->jump_to_node, true);
                if (b->jump_to_node != b->jump_land_node)
                    JB_NavRecordEdgeResult(b->jump_to_node, b->jump_land_node, true);
                if (is_trick && b->trick_idx >= 0)
                {
                    b->tricks_landed++;
                    JB_NavRecordTrickResult(b, b->trick_idx, true);
                }
            }
            else if (is_trick && b->trick_idx >= 0)
            {
                /* Whiffed trick attempt: increment per-bot cap (1-2 tries -> 15s taboo), never prune protected edge! */
                b->trick_whiffs++;
                JB_NavRecordTrickResult(b, b->trick_idx, false);
                b->path_len = 0;
                b->path_idx = 0;
                b->next_path_time = 0.0f;
            }
            b->air_jumping = false;
            b->trick_phase = JB_TPHASE_NONE;
            b->trick_idx = -1;
        }
    }

    /* Reset stale RUNUP/LAUNCH trick phase if bot re-pathed away or timed out (>1.8s) */
    if ((b->trick_phase == JB_TPHASE_RUNUP || b->trick_phase == JB_TPHASE_LAUNCH) &&
        ((level.time - b->trick_phase_start) > 1.8f || escaping || on_ladder || b->path_len == 0))
    {
        if (b->trick_idx >= 0 && (level.time - b->trick_phase_start) > 1.8f)
        {
            b->trick_whiffs++;
            JB_NavRecordTrickResult(b, b->trick_idx, false);
            b->path_len = 0;
            b->path_idx = 0;
            b->next_path_time = 0.0f;
        }
        b->trick_phase = JB_TPHASE_NONE;
        b->trick_idx = -1;
    }

    /* Jump-pad (trigger_push) airborne ride: hold pure zero-drift flight heading through mid-air booster
     * relays (e.g. team_terra_firma_b12 23.5u-thin PAD#1!), NEVER air-brake or steer sideways while rising! */
    if (!bot_ent->groundentity && !on_ladder && bot_ent->waterlevel < 2 &&
        b->push_pad_time > 0.0f && (level.time - b->push_pad_time) < 2.40f)
    {
        vec3_t vel2d;
        float flight_age = level.time - b->push_pad_time;
        VectorSet(vel2d, bot_ent->velocity[0], bot_ent->velocity[1], 0.0f);
        if (VectorLength(vel2d) > 40.0f)
        {
            VectorNormalize(vel2d);
            VectorCopy(vel2d, wish_dir);
            /* Only gently nudge toward landing target AFTER apex (descending & >0.95s) so 2-stage mid-air
             * booster relays (PAD#1 / PAD#4) are hit dead-center with zero sideways drift! */
            if (has_target && bot_ent->velocity[2] < -40.0f && flight_age > 0.95f)
            {
                VectorSubtract(desired_pos, bot_ent->s.origin, to_target);
                to_target[2] = 0.0f;
                if (VectorLength(to_target) > 16.0f)
                {
                    VectorNormalize(to_target);
                    if (DotProduct(vel2d, to_target) > 0.35f)
                    {
                        wish_dir[0] = vel2d[0] * 0.78f + to_target[0] * 0.22f;
                        wish_dir[1] = vel2d[1] * 0.78f + to_target[1] * 0.22f;
                        wish_dir[2] = 0.0f;
                        VectorNormalize(wish_dir);
                    }
                }
            }
            jb_project_wish_to_ucmd(b, wish_dir, 320.0f, ucmd);
            ucmd->upmove = 0;
            VectorCopy(bot_ent->s.origin, b->stuck_ref_pos);
            b->stuck_ref_time = level.time;
            b->stuck_accum = 0.0f;
            b->stuck_stage = 0;
            JB_NavResetBoxTrap(b, bot_ent->s.origin);
            VectorCopy(wish_dir, wish_move_out);
            return;
        }
        else if (has_target && bot_ent->velocity[2] < 120.0f)
        {
            /* Pure vertical lift pad near apex -> smoothly steer horizontally onto landing ledge! */
            VectorSubtract(desired_pos, bot_ent->s.origin, to_target);
            to_target[2] = 0.0f;
            if (VectorLength(to_target) > 12.0f)
            {
                VectorNormalize(to_target);
                VectorCopy(to_target, wish_dir);
                jb_project_wish_to_ucmd(b, wish_dir, 300.0f, ucmd);
                ucmd->upmove = 0;
                VectorCopy(bot_ent->s.origin, b->stuck_ref_pos);
                b->stuck_ref_time = level.time;
                b->stuck_accum = 0.0f;
                b->stuck_stage = 0;
                JB_NavResetBoxTrap(b, bot_ent->s.origin);
                VectorCopy(wish_dir, wish_move_out);
                return;
            }
        }
    }

    /* Mid-air Quake 2 / Kingpin PM_AirAccelerate air-control steering through JB_NODE_AIR -> landing */
    if (!bot_ent->groundentity && !on_ladder && bot_ent->waterlevel < 2 && jb_nav.nodes &&
        (b->air_jumping || (b->path_len > 0 && b->path_idx < b->path_len &&
                            b->path[b->path_idx] >= 0 && b->path[b->path_idx] < jb_nav.num_nodes &&
                            jb_nav.nodes[b->path[b->path_idx]].type == JB_NODE_AIR)))
    {
        vec3_t air_target, vel2d, air_ang;
        float target_yaw, vel_yaw = b->jump_launch_yaw, turn_err = 0.0f, air_wish_yaw, spd2d;
        qboolean is_curved_trick = false;
        const jb_trick_meta_t *active_tm = (b->trick_idx >= 0 && b->trick_idx < jb_nav.num_tricks)
            ? &jb_nav.tricks[b->trick_idx] : NULL;

        if (active_tm && active_tm->subtype == JB_TRICK_CURVED_RAMP)
            is_curved_trick = true;

        if (b->path_len > 0 && b->path_idx < b->path_len &&
            b->path[b->path_idx] >= 0 && b->path[b->path_idx] < jb_nav.num_nodes)
        {
            VectorCopy(jb_nav.nodes[b->path[b->path_idx]].origin, air_target);
        }
        else if (b->jump_land_node >= 0 && b->jump_land_node < jb_nav.num_nodes)
        {
            VectorCopy(jb_nav.nodes[b->jump_land_node].origin, air_target);
        }
        else
        {
            VectorCopy(desired_pos, air_target);
        }

        VectorSubtract(air_target, bot_ent->s.origin, to_target);
        to_target[2] = 0.0f;
        target_yaw = (VectorLength(to_target) > 4.0f) ? JB_AngleMod(vectoyaw(to_target)) : b->jump_launch_yaw;

        VectorSet(vel2d, bot_ent->velocity[0], bot_ent->velocity[1], 0.0f);
        spd2d = VectorLength(vel2d);

        /* Exact Quake 2 / Kingpin PM_AirAccelerate physics (pmove.c:553):
         * wishspd is clamped to 30 u/s and accel applies ONLY when DotProduct(vel, wishdir) < 30!
         * Steering wishdir at vel_yaw +/- arccos(26 / spd2d) (~85..96 deg) turns tightly while gaining speed! */
        if (spd2d > 75.0f)
        {
            float ratio = 26.0f / spd2d;
            float opt_deg;
            if (ratio < 0.0f) ratio = 0.0f;
            if (ratio > 0.99f) ratio = 0.99f;
            opt_deg = acosf(ratio) * (180.0f / JB_PI);

            vel_yaw = JB_AngleMod(vectoyaw(vel2d));
            turn_err = JB_AngleDiff(target_yaw, vel_yaw);
            if (fabsf(turn_err) > 4.0f)
            {
                float steer_deg = opt_deg;
                if (fabsf(turn_err) > 45.0f && steer_deg < 96.0f)
                    steer_deg = 96.0f;
                else if (fabsf(turn_err) > 25.0f && steer_deg < 88.0f)
                    steer_deg = 88.0f;
                else if (fabsf(turn_err) < 15.0f)
                    steer_deg = opt_deg * (0.45f + 0.55f * (fabsf(turn_err) / 15.0f));
                air_wish_yaw = JB_AngleMod(vel_yaw + (turn_err > 0.0f ? steer_deg : -steer_deg));
            }
            else
            {
                air_wish_yaw = target_yaw;
            }
        }
        else
        {
            air_wish_yaw = target_yaw;
        }

        VectorSet(air_ang, 0.0f, air_wish_yaw, 0.0f);
        AngleVectors(air_ang, wish_dir, NULL, NULL);
        wish_dir[2] = 0.0f;
        VectorNormalize(wish_dir);

        /* Smooth curve-following view yaw sweep (vel_yaw -> target_yaw) instead of snapping to landing! */
        if (!b->enemy)
        {
            if (spd2d > 75.0f && (is_curved_trick || fabsf(turn_err) > 35.0f))
            {
                float lead = turn_err;
                if (lead > 55.0f)  lead = 55.0f;
                if (lead < -55.0f) lead = -55.0f;
                b->ideal_angles[YAW] = JB_AngleMod(vel_yaw + lead);
            }
            else
            {
                b->ideal_angles[YAW] = target_yaw;
            }
            b->ideal_angles[PITCH] = 0.0f;
        }

        jb_project_wish_to_ucmd(b, wish_dir, 380.0f, ucmd);
        ucmd->upmove = 0; /* Release jump immediately in air so PMF_JUMP_HELD clears for double-jumps */
        b->trick_jump_released = true;
        VectorCopy(wish_dir, wish_move_out);
        return;
    }

    /* Detect upcoming or active JB_EDGE_JUMP / JB_EDGE_TRICK on path:
     *   - JB_EDGE_TRICK: route to runup_pos if slow/misaligned, accelerate past 185u/s clamp to full speed,
     *     fire ramp-boosted or lip takeoff, and hand off to Q2 air-strafe / double-jump state machine! */
    if (!escaping && !b->air_jumping && !on_ladder && bot_ent->groundentity && bot_ent->waterlevel == 0 && jb_nav.nodes &&
        b->path_len > 0 && b->path_idx < b->path_len)
    {
        int n_takeoff = -1, n_next = -1, n_land = -1;
        jb_edge_t *je = NULL;
        qboolean at_takeoff_node = false;

        if (b->path_idx + 1 < b->path_len)
        {
            int a = b->path[b->path_idx];
            int nxt = b->path[b->path_idx + 1];
            jb_edge_t *cand = jb_nav_find_edge(a, nxt);
            if (cand && (cand->move_type == JB_EDGE_JUMP || cand->move_type == JB_EDGE_TRICK))
            {
                n_takeoff = a;
                n_next = nxt;
                je = cand;
                n_land = (jb_nav.nodes[nxt].type == JB_NODE_AIR && b->path_idx + 2 < b->path_len)
                         ? b->path[b->path_idx + 2] : nxt;
            }
        }
        if (!je)
        {
            int from_c = (b->prev_node >= 0) ? b->prev_node : b->cur_node;
            int nxt = b->path[b->path_idx];
            jb_edge_t *cand = jb_nav_find_edge(from_c, nxt);
            if (cand && (cand->move_type == JB_EDGE_JUMP || cand->move_type == JB_EDGE_TRICK))
            {
                n_takeoff = from_c;
                n_next = nxt;
                je = cand;
                at_takeoff_node = true;
                n_land = (jb_nav.nodes[nxt].type == JB_NODE_AIR && b->path_idx + 1 < b->path_len)
                         ? b->path[b->path_idx + 1] : nxt;
            }
        }

        if (je && n_takeoff >= 0 && n_next >= 0)
        {
            qboolean is_trick_edge = (je->move_type == JB_EDGE_TRICK) ? true : false;
            const jb_trick_meta_t *tm = (is_trick_edge && je->trick_idx >= 0 && je->trick_idx < jb_nav.num_tricks)
                ? &jb_nav.tricks[je->trick_idx] : NULL;
            float d_lip = jb_dist2d(bot_ent->s.origin, jb_nav.nodes[n_takeoff].origin);
            float dz_lip = fabsf(bot_ent->s.origin[2] - jb_nav.nodes[n_takeoff].origin[2]);
            float spd2d = sqrtf(bot_ent->velocity[0] * bot_ent->velocity[0] +
                                bot_ent->velocity[1] * bot_ent->velocity[1]);
            float req_spd;
            qboolean ready_to_launch = false;

            if (is_trick_edge)
            {
                /* Lift the 185 u/s clamp for JB_EDGE_TRICK! Require full run-up momentum! */
                float lspd = tm ? tm->launch_speed : je->launch_speed;
                req_spd = lspd * 0.80f;
                if (req_spd < 235.0f) req_spd = 235.0f;
                if (req_spd > 285.0f) req_spd = 285.0f;
            }
            else
            {
                req_spd = je->launch_speed * 0.55f;
                if (req_spd > 185.0f) req_spd = 185.0f;
            }

            if (d_lip < (is_trick_edge ? 260.0f : 160.0f) && dz_lip < 64.0f)
                approach_takeoff = true;

            /* JB_EDGE_TRICK run-up & acceleration phase (RUNUP -> LAUNCH) */
            if (is_trick_edge && tm && d_lip < 260.0f && dz_lip < 96.0f)
            {
                float d_run = jb_dist2d(bot_ent->s.origin, tm->runup_pos);
                vec3_t to_lip;
                float lip_yaw, align_err, vel_align = 180.0f;

                VectorSubtract(jb_nav.nodes[n_takeoff].origin, bot_ent->s.origin, to_lip);
                to_lip[2] = 0.0f;
                lip_yaw = (VectorLength(to_lip) > 8.0f) ? JB_AngleMod(vectoyaw(to_lip)) : tm->launch_yaw;
                align_err = fabsf(JB_AngleDiff(lip_yaw, tm->launch_yaw));
                if (spd2d > 40.0f)
                    vel_align = fabsf(JB_AngleDiff(JB_AngleMod(vectoyaw(bot_ent->velocity)), tm->launch_yaw));

                if (b->trick_idx != je->trick_idx || b->trick_phase == JB_TPHASE_NONE)
                {
                    b->trick_idx = je->trick_idx;
                    b->trick_from_node = n_takeoff;
                    b->trick_to_node = n_next;
                    b->trick_land_node = n_land;
                    b->trick_phase_start = level.time;
                    /* If standing slow/misaligned right on the lip AND runup_pos is directly walkable nearby, back out briefly
                     * (never U-turn backward down a ramp while actively carrying cash to deposit!) */
                    if (b->goal_type != JB_GOAL_BM_DEPOSIT &&
                        d_lip < 92.0f && (spd2d < req_spd * 0.78f || vel_align > 52.0f) &&
                        d_run > 48.0f && d_run <= 175.0f &&
                        jb_dist2d(tm->runup_pos, jb_nav.nodes[n_takeoff].origin) >= 72.0f &&
                        JB_NavCanWalkDirect(bot_ent, bot_ent->s.origin, tm->runup_pos))
                    {
                        b->trick_phase = JB_TPHASE_RUNUP;
                    }
                    else
                    {
                        b->trick_phase = JB_TPHASE_LAUNCH;
                    }
                }

                if (b->trick_phase == JB_TPHASE_RUNUP)
                {
                    if (d_run <= 52.0f || (d_lip >= 110.0f && align_err <= 32.0f) ||
                        (level.time - b->trick_phase_start) > 1.1f)
                    {
                        b->trick_phase = JB_TPHASE_LAUNCH;
                        b->trick_phase_start = level.time;
                    }
                    else
                    {
                        vec3_t to_r;
                        VectorSubtract(tm->runup_pos, bot_ent->s.origin, to_r);
                        to_r[2] = 0.0f;
                        if (VectorLength(to_r) > 6.0f)
                        {
                            VectorNormalize(to_r);
                            VectorCopy(to_r, wish_dir);
                            if (!b->enemy && level.time >= b->kill_linger_until)
                            {
                                b->ideal_angles[YAW] = JB_AngleMod(vectoyaw(wish_dir));
                                b->ideal_angles[PITCH] = 0.0f;
                            }
                            jb_project_wish_to_ucmd(b, wish_dir, 360.0f, ucmd);
                            ucmd->upmove = 0;
                            VectorCopy(wish_dir, wish_move_out);
                            return;
                        }
                    }
                }

                if (b->trick_phase == JB_TPHASE_LAUNCH)
                {
                    qboolean ramp_sub = (tm->subtype == JB_TRICK_RAMP || tm->subtype == JB_TRICK_CURVED_RAMP) ? true : false;
                    qboolean heading_ok = (vel_align <= 36.0f || align_err <= 32.0f) ? true : false;
                    /* Trigger ramp-boost takeoff ONLY when velocity/heading is aligned along launch_yaw! */
                    if (heading_ok &&
                        ((ramp_sub && d_lip <= 62.0f && dz_lip <= 48.0f && bot_ent->velocity[2] >= 70.0f && spd2d >= req_spd * 0.82f) ||
                         (d_lip <= (at_takeoff_node ? 52.0f : 42.0f) && dz_lip <= 42.0f &&
                          (spd2d >= req_spd || (d_lip <= 24.0f && spd2d >= 200.0f) || (level.time - b->trick_phase_start) > 1.2f))))
                    {
                        ready_to_launch = true;
                    }
                    else if (d_lip <= 48.0f && !heading_ok && (level.time - b->trick_phase_start) > 0.70f)
                    {
                        /* Overshot or arrived sideways at lip -> abort cleanly & take standard route! */
                        b->trick_whiffs++;
                        JB_NavRecordTrickResult(b, je->trick_idx, false);
                        b->trick_phase = JB_TPHASE_NONE;
                        b->trick_idx = -1;
                        b->path_len = 0;
                        b->path_idx = 0;
                        b->next_path_time = 0.0f;
                    }
                    else if (d_lip <= 155.0f && JB_NavCanWalkDirect(bot_ent, bot_ent->s.origin, jb_nav.nodes[n_takeoff].origin))
                    {
                        /* Direct clear sprint run-up to takeoff lip (never skip obstacle feelers around corners!) */
                        vec3_t run_ang;
                        float run_yaw = (d_lip > 36.0f) ? lip_yaw : tm->launch_yaw;
                        if (d_lip > 75.0f && spd2d >= 220.0f && spd2d < 310.0f)
                        {
                            /* Subtle 12 deg circle-strafe pre-curve when open to build Q2 speed */
                            float c_probe = jb_probe_dir(bot_ent, JB_AngleMod(run_yaw + 14.0f), 96.0f, NULL, NULL);
                            if (c_probe > 0.90f)
                                run_yaw = JB_AngleMod(run_yaw + 8.0f);
                        }
                        VectorSet(run_ang, 0.0f, run_yaw, 0.0f);
                        AngleVectors(run_ang, wish_dir, NULL, NULL);
                        wish_dir[2] = 0.0f;
                        VectorNormalize(wish_dir);
                        if (!b->enemy && level.time >= b->kill_linger_until)
                        {
                            b->ideal_angles[YAW] = run_yaw;
                            b->ideal_angles[PITCH] = 0.0f;
                        }
                        jb_project_wish_to_ucmd(b, wish_dir, 380.0f, ucmd);
                        ucmd->upmove = 0;
                        VectorCopy(wish_dir, wish_move_out);
                        return;
                    }
                }
            }
            else if (!is_trick_edge)
            {
                float dz_land = (n_land >= 0 && n_land < jb_nav.num_nodes)
                                ? (jb_nav.nodes[n_land].origin[2] - bot_ent->s.origin[2]) : 0.0f;
                if (je->launch_speed < 90.0f && dz_land > 24.0f && n_land >= 0 && n_land < jb_nav.num_nodes)
                {
                    /* Uphill .nod jump node (e.g. kpdm5 44u roof parapet N250->N251): wait until within
                     * real launch distance of the ledge (<=84u) instead of jumping 125u early on flat roof! */
                    float d_land_2d = jb_dist2d(bot_ent->s.origin, jb_nav.nodes[n_land].origin);
                    if (d_land_2d <= 84.0f && (d_lip <= 54.0f || d_land_2d <= 64.0f) &&
                        (spd2d >= 120.0f || d_land_2d <= 44.0f))
                        ready_to_launch = true;
                }
                else if (d_lip <= (at_takeoff_node ? 54.0f : 42.0f) && dz_lip <= 40.0f &&
                         (spd2d >= req_spd || d_lip <= 26.0f || je->launch_speed < 90.0f))
                {
                    ready_to_launch = true;
                }
            }
            else if (d_lip <= 44.0f && dz_lip <= 42.0f && (spd2d >= req_spd || d_lip <= 24.0f))
            {
                ready_to_launch = true;
            }

            if (ready_to_launch)
            {
                /* Safety belt for ordinary JB_EDGE_JUMP: never demote or cancel protected JB_EDGE_TRICK! */
                qboolean skip_stair_jump = false;
                if (!is_trick_edge)
                {
                    if (n_land >= 0 && n_land < jb_nav.num_nodes &&
                        jb_nav.nodes[n_next].type != JB_NODE_AIR &&
                        jb_can_walk_stairs_between(bot_ent->s.origin, jb_nav.nodes[n_land].origin, bot_ent))
                    {
                        je->move_type = JB_EDGE_STEP;
                        skip_stair_jump = true;
                    }
                    else
                    {
                        vec3_t head_end;
                        trace_t tr_head;
                        VectorCopy(bot_ent->s.origin, head_end);
                        head_end[2] += 40.0f;
                        tr_head = gi.trace(bot_ent->s.origin, tv(-15.0f, -15.0f, 0.0f), tv(15.0f, 15.0f, 46.0f), head_end, bot_ent, MASK_PLAYERSOLID);
                        if (tr_head.fraction < 0.85f || tr_head.startsolid)
                            skip_stair_jump = true;
                    }
                }

                if (!skip_stair_jump)
                {
                    vec3_t launch_ang, dir_next;
                    float lyaw;

                    VectorSubtract(jb_nav.nodes[n_next].origin, bot_ent->s.origin, dir_next);
                    dir_next[2] = 0.0f;
                    if (is_trick_edge && tm)
                    {
                        lyaw = tm->launch_yaw;
                        if (tm->subtype == JB_TRICK_RAMP || tm->subtype == JB_TRICK_STRAFE)
                        {
                            if (jb_nav.nodes[n_next].type != JB_NODE_AIR && VectorLength(dir_next) > 12.0f)
                            {
                                float dy = JB_AngleDiff(vectoyaw(dir_next), lyaw);
                                lyaw = JB_AngleMod(lyaw + dy * 0.35f);
                            }
                        }
                    }
                    else if (je->launch_speed > 20.0f)
                    {
                        lyaw = je->launch_yaw;
                        /* For straight jumps without an air bend, gently bias toward live target bearing */
                        if (jb_nav.nodes[n_next].type != JB_NODE_AIR && VectorLength(dir_next) > 12.0f)
                        {
                            float dy = JB_AngleDiff(vectoyaw(dir_next), lyaw);
                            lyaw = JB_AngleMod(lyaw + dy * 0.45f);
                        }
                    }
                    else
                    {
                        lyaw = (VectorLength(dir_next) > 4.0f) ? JB_AngleMod(vectoyaw(dir_next)) : b->cur_angles[YAW];
                    }

                    VectorSet(launch_ang, 0.0f, lyaw, 0.0f);
                    AngleVectors(launch_ang, wish_dir, NULL, NULL);
                    wish_dir[2] = 0.0f;
                    VectorNormalize(wish_dir);

                    if (!b->enemy && level.time >= b->kill_linger_until)
                    {
                        b->ideal_angles[YAW] = lyaw;
                        b->ideal_angles[PITCH] = 0.0f;
                    }

                    jb_project_wish_to_ucmd(b, wish_dir, 380.0f, ucmd);
                    ucmd->upmove = 280;
                    b->jump_cooldown = (is_trick_edge && tm && tm->subtype == JB_TRICK_DOUBLE) ? 0.0f : (level.time + 0.35f);

                    b->air_jumping = true;
                    b->jump_from_node = n_takeoff;
                    b->jump_to_node = n_next;
                    b->jump_land_node = n_land;
                    b->jump_launch_yaw = lyaw;
                    b->jump_launch_speed = je->launch_speed;
                    b->jump_start_time = level.time;
                    if (is_trick_edge)
                    {
                        b->tricks_attempted++;
                        b->trick_idx = je->trick_idx;
                        b->trick_from_node = n_takeoff;
                        b->trick_to_node = n_next;
                        b->trick_land_node = n_land;
                        b->trick_phase = (tm && tm->subtype == JB_TRICK_DOUBLE) ? JB_TPHASE_DOUBLE_TAP : JB_TPHASE_AIR;
                        b->trick_phase_start = level.time;
                        b->trick_jump_released = false;
                        b->trick_double_fired = false;
                    }
                    else
                    {
                        b->trick_phase = JB_TPHASE_NONE;
                        b->trick_idx = -1;
                    }

                    if (!at_takeoff_node)
                    {
                        b->prev_node = n_takeoff;
                        b->path_idx++;
                        b->last_path_idx = b->path_idx;
                        b->path_progress_time = level.time;
                    }

                    VectorCopy(wish_dir, wish_move_out);
                    return;
                }
            }
        }
    }

    /* Active escape lock breaks any tight corner/doorframe/spin immediately;
     * if our chosen escape ray itself runs into a second wall, re-pick an open ray immediately! */
    if (escaping)
    {
        float esc_yaw = vectoyaw(b->escape_dir);
        qboolean ehaz = false, ewdrop = false;
        qboolean avoid_w_esc = !jb_bot_wants_water_now(bot_ent, b, desired_pos, has_target);
        float ef = jb_probe_dir_water(bot_ent, esc_yaw, 52.0f, NULL, &ehaz, avoid_w_esc ? &ewdrop : NULL, NULL);
        if (ef < 0.25f || ehaz || ewdrop)
            jb_pick_escape_heading(bot_ent, b, esc_yaw, 0.65f, false);
        VectorCopy(b->escape_dir, wish_dir);
        desired_yaw = vectoyaw(wish_dir);
    }
    else if (has_target)
    {
        float d2d = jb_dist2d(desired_pos, bot_ent->s.origin);
        VectorSubtract(desired_pos, bot_ent->s.origin, to_target);
        if (VectorLength(to_target) > 12.0f)
        {
            float dz = to_target[2];
            to_target[2] = 0.0f;
            if (VectorLength(to_target) > 4.0f)
            {
                VectorNormalize(to_target);
                VectorCopy(to_target, wish_dir);
            }
            /* Jump onto an elevated table/crate/ledge (e.g. team_jf's 34u safe tables, elevated bags/items)
             * ONLY when our 4-trace geometric ledge test confirms a true 19..45u vertical step with headroom! */
            if (dz > 16.0f && dz <= 58.0f && d2d < 120.0f && VectorLength(wish_dir) > 0.1f)
            {
                qboolean ledge_ok = false, haz = false;
                jb_probe_dir(bot_ent, vectoyaw(wish_dir), 72.0f, &ledge_ok, &haz);
                if (ledge_ok && !haz)
                {
                    want_jump = true;
                    force_ledge_jump = true;
                }
            }
        }
        desired_yaw = (VectorLength(wish_dir) > 0.1f) ? vectoyaw(wish_dir) : b->cur_angles[YAW];
    }
    else
    {
        /* Pure ReaperBot corridor curiosity steering when no graph target exists yet
         * (with mild open-corridor compass bias toward b->goal_pos on nav-less maps so bots converge
         * smoothly on mid-map cash & remote vault switches without ever nose-grinding walls!) */
        if (b->explore_lock_until < level.time || VectorLength(b->explore_dir) < 0.1f)
        {
            float best_open = -1.0f;
            float pick_yaw = b->cur_angles[YAW];
            float cur_heading = (VectorLength(b->explore_dir) > 0.1f) ? vectoyaw(b->explore_dir) : b->cur_angles[YAW];
            qboolean has_compass = (b->goal_type != JB_GOAL_EXPLORE && jb_dist2d(bot_ent->s.origin, b->goal_pos) > 120.0f) ? true : false;
            float compass_yaw = cur_heading;
            int k;
            if (has_compass)
            {
                vec3_t to_g;
                VectorSubtract(b->goal_pos, bot_ent->s.origin, to_g);
                to_g[2] = 0.0f;
                compass_yaw = JB_AngleMod(vectoyaw(to_g));
            }
            for (k = 0; k < 8; k++)
            {
                float y = JB_AngleMod(cur_heading + k * 45.0f);
                qboolean step_e = false, haz = false, wdrop = false;
                qboolean avoid_w = (!JB_NavEntInDeepWater(bot_ent) && !b->water_escape_active) ? true : false;
                float f = jb_probe_dir_water(bot_ent, y, 240.0f, JB_IsExplorePacifist() ? &step_e : NULL, &haz, avoid_w ? &wdrop : NULL, NULL);
                float turn_pen = fabsf(JB_AngleDiff(y, cur_heading)) / 180.0f;
                /* Strong forward-momentum preference + gentle compass bias ONLY on genuinely open corridors (>=180u)! */
                float sc = f * 1.55f - turn_pen * 0.50f + crandom() * 0.12f;
                if (has_compass && f >= 0.75f)
                    sc += cosf(JB_AngleDiff(y, compass_yaw) * (JB_PI / 180.0f)) * 0.26f;
                if (JB_IsExplorePacifist() && bot_ent->waterlevel == 0 && !haz && !wdrop)
                {
                    float duck_e = 0.0f;
                    if (step_e)
                        sc += 0.95f; /* Actively explore jumpable crates/ledges/railings */
                    else if (jb_probe_needs_crouch(bot_ent, y, 72.0f, &duck_e) && duck_e >= 0.55f)
                        sc += 1.35f; /* Actively explore low vents/crawlspaces/ducts */
                }
                if (haz) sc -= 2.0f;
                if (wdrop) sc -= 2.0f;
                if (sc > best_open)
                {
                    best_open = sc;
                    pick_yaw = y;
                }
            }
            {
                vec3_t ea;
                VectorSet(ea, 0.0f, pick_yaw, 0.0f);
                AngleVectors(ea, b->explore_dir, NULL, NULL);
                b->explore_dir[2] = 0.0f;
                VectorNormalize(b->explore_dir);
                b->explore_lock_until = level.time + 1.8f + random() * 1.4f;
            }
        }
        VectorCopy(b->explore_dir, wish_dir);
        desired_yaw = vectoyaw(wish_dir);
    }

    /* NEVER re-latch onto a stuck ladder edge while an active escape maneuver is running! */
    if (on_ladder && escaping)
        on_ladder = false;

    /* Check ladder climbing ONLY when actually intending to climb/descend (or in water / already airborne on rungs!).
     * Prevents grounded bots brushing past a wall ladder (e.g. green_river N381 at z=24) or just stepping onto
     * a top hatch rim from latching nose-first back onto the rungs! */
    if (on_ladder)
    {
        qboolean want_ladder = (bot_ent->waterlevel >= 2 ||
                                (bot_ent->waterlevel == 1 && !JB_NavPointWaterIsShallow(bot_ent->s.origin, NULL, NULL)) ||
                                !bot_ent->groundentity) ? true : false;
        if (!want_ladder && has_target && fabsf(desired_pos[2] - bot_ent->s.origin[2]) > 28.0f)
            want_ladder = true;
        if (!want_ladder && jb_nav.nodes && b->path_len > 0 && b->path_idx < b->path_len)
        {
            int wn = b->path[b->path_idx];
            if (wn >= 0 && wn < jb_nav.num_nodes && jb_nav.nodes[wn].type == JB_NODE_LADDER)
            {
                /* If we JUST stepped solidly onto the top floor at/above this ladder node, release! */
                if (!(bot_ent->groundentity && b->ladder_time > 0.0f &&
                      (level.time - b->ladder_time) < 1.0f &&
                      bot_ent->s.origin[2] >= jb_nav.nodes[wn].origin[2] - 8.0f &&
                      fabsf(desired_pos[2] - bot_ent->s.origin[2]) <= 24.0f))
                    want_ladder = true;
            }
        }
        if (!want_ladder && JB_IsExplorePacifist() && level.time >= b->escape_until)
        {
            /* Pacifist full-map explorers actively climb ladders they encounter to map both landings! */
            want_ladder = true;
        }
        /* Just stepped solidly onto the top deck/parapet lip after climbing -> release cleanly instead of re-latching! */
        if (bot_ent->groundentity && !JB_NavEntInDeepWater(bot_ent) &&
            b->ladder_was_climbing && b->ladder_fwd_clear &&
            b->ladder_time > 0.0f && (level.time - b->ladder_time) < 1.0f &&
            linfo.has_z_top && bot_ent->s.origin[2] >= linfo.z_top + 18.0f)
        {
            want_ladder = false;
        }
        if (!want_ladder)
            on_ladder = false;
    }
    if (!on_ladder && bot_ent->groundentity && !JB_NavEntInDeepWater(bot_ent) &&
        b->ladder_time > 0.0f && (level.time - b->ladder_time) > 0.25f)
    {
        b->ladder_was_climbing = false;
    }

    /* If grounded and ONLY touching a razor-thin <=2u side edge of a freestanding ladder
     * (e.g. bom_550hope 36x1u hatch ladder), step smoothly around onto its open broad face
     * instead of trying to climb the razor edge! */
    if (on_ladder && linfo.thin_side_only && bot_ent->groundentity && !JB_NavEntInDeepWater(bot_ent) &&
        VectorLength(ladder_dir) > 0.1f)
    {
        vec3_t tang, best_side_d;
        float sgn, best_fsc = -1e9f;
        qboolean found_front = false;
        VectorSet(tang, -ladder_dir[1], ladder_dir[0], 0.0f);
        VectorClear(best_side_d);
        for (sgn = 1.0f; sgn >= -1.0f; sgn -= 2.0f)
        {
            vec3_t s_pt, e_pt, cand_sd;
            trace_t tl, ts;
            float zt = linfo.has_z_bot ? (linfo.z_bot + 4.0f) : (bot_ent->s.origin[2] + 8.0f);
            VectorScale(tang, sgn, cand_sd);
            /* Probe with player-width hull (-15..+15) so solid back rails (e.g. bom_550hope b#1387/1388)
             * that allow a point ray through the middle are properly rejected in favor of the open front face! */
            VectorSet(s_pt, bot_ent->s.origin[0] + ladder_dir[0] * (linfo.dist + 26.0f) + tang[0] * (32.0f * sgn),
                            bot_ent->s.origin[1] + ladder_dir[1] * (linfo.dist + 26.0f) + tang[1] * (32.0f * sgn),
                            zt);
            VectorSet(e_pt, s_pt[0] - tang[0] * (36.0f * sgn), s_pt[1] - tang[1] * (36.0f * sgn), zt);
            tl = gi.trace(s_pt, tv(-15, -15, -2), tv(15, 15, 24), e_pt, bot_ent, CONTENTS_LADDER);
            ts = gi.trace(s_pt, tv(-15, -15, -2), tv(15, 15, 24), e_pt, bot_ent, MASK_SOLID);
            if (!tl.startsolid && tl.fraction < 1.0f && (tl.contents & CONTENTS_LADDER) &&
                !ts.startsolid && (ts.fraction >= tl.fraction - 0.005f || (ts.contents & CONTENTS_LADDER)))
            {
                float fsc = (ts.fraction - tl.fraction) * 20.0f;
                if (VectorLength(wish_dir) > 0.1f)
                    fsc += DotProduct(cand_sd, wish_dir) * 2.0f;
                if (fsc > best_fsc)
                {
                    best_fsc = fsc;
                    VectorCopy(cand_sd, best_side_d);
                    found_front = true;
                }
            }
        }
        if (found_front)
        {
            vec3_t wrap_d;
            b->crouch_until = 0.0f;
            wrap_d[0] = best_side_d[0] * 0.85f + ladder_dir[0] * 0.45f;
            wrap_d[1] = best_side_d[1] * 0.85f + ladder_dir[1] * 0.45f;
            wrap_d[2] = 0.0f;
            VectorNormalize(wrap_d);
            b->ideal_angles[YAW] = JB_AngleMod(vectoyaw(wrap_d));
            b->ideal_angles[PITCH] = 0.0f;
            b->gaze_mode = JB_GAZE_COMBAT;
            jb_project_wish_to_ucmd(b, wrap_d, 340.0f, ucmd);
            ucmd->upmove = 0;
            VectorCopy(wrap_d, wish_move_out);
            return;
        }
    }

    if (on_ladder)
    {
        vec3_t climb_dir, tang, side_dir;
        qboolean in_water_lad = (bot_ent->waterlevel >= 2 ||
                                 (bot_ent->waterlevel == 1 && !JB_NavPointWaterIsShallow(bot_ent->s.origin, NULL, NULL))) ? true : false;
        /* Parapet top guard: a roof waypoint sitting <=52u below z_top behind a 32u parapet is NOT
         * a request to climb back down a >=72u ladder shaft! */
        qboolean parapet_top_wp = (linfo.has_z_top &&
                                   bot_ent->s.origin[2] >= linfo.z_top - 24.0f &&
                                   desired_pos[2] >= linfo.z_top - 52.0f &&
                                   (b->ladder_was_climbing ||
                                    (linfo.has_z_bot && (linfo.z_top - linfo.z_bot) >= 72.0f))) ? true : false;
        /* NEVER descend while submerged/wading in canal water — always climb straight out! */
        qboolean descending = (!in_water_lad && has_target && !parapet_top_wp &&
                               desired_pos[2] < bot_ent->s.origin[2] - 24.0f) ? true : false;
        qboolean has_higher_wp = (jb_nav.nodes && b->path_len > 0 && b->path_idx + 1 < b->path_len &&
                                  b->path[b->path_idx + 1] >= 0 && b->path[b->path_idx + 1] < jb_nav.num_nodes &&
                                  jb_nav.nodes[b->path[b->path_idx + 1]].origin[2] > desired_pos[2] + 32.0f) ? true : false;
        qboolean near_top = (!descending && !has_higher_wp && has_target &&
                             desired_pos[2] >= bot_ent->s.origin[2] - 12.0f &&
                             (desired_pos[2] - bot_ent->s.origin[2]) < 44.0f &&
                             VectorLength(wish_dir) > 0.1f) ? true : false;
        qboolean geom_near_top = (!descending && !in_water_lad && linfo.has_z_top &&
                                  bot_ent->s.origin[2] >= linfo.z_top - 4.0f) ? true : false;
        qboolean fwd_clear = true;
        qboolean side_dismounting = false;
        float side_floor_z = 0.0f;
        float lad_stall_lim = in_water_lad ? 0.70f : 1.35f;

        if (!in_water_lad && JB_IsExplorePacifist() && !has_target && !bot_ent->groundentity)
        {
            /* Free-roaming pacifist explorer mid-ladder: descend if blocked overhead, climb up otherwise! */
            vec3_t top_chk;
            trace_t tr_top;
            VectorCopy(bot_ent->s.origin, top_chk);
            top_chk[2] += 48.0f;
            tr_top = gi.trace(bot_ent->s.origin, tv(-15, -15, -24), tv(15, 15, 34), top_chk, bot_ent, MASK_PLAYERSOLID);
            if (tr_top.fraction < 0.35f)
                descending = true;
        }

        VectorClear(side_dir);
        VectorSet(tang, -ladder_dir[1], ladder_dir[0], 0.0f);

        /* Geometric top-of-ladder blocked-forward check (e.g. bom_550hope 3-sided guardrail hatch vs
         * flush wall & 32u parapet ladders): trace ABOVE z_top (z_top + 26, mins.z = -22 -> bottom >= z_top + 4)
         * so flush wall lips never false-positive as guardrails, while real top guardrails still trigger
         * lateral rim dismount! Also probe 72u down so roofs behind 32u parapets count as walkable landings! */
        if ((geom_near_top || near_top) && !descending && !in_water_lad && VectorLength(ladder_dir) > 0.1f)
        {
            vec3_t f_start, f_end, f_down;
            trace_t f_tr, f_flr;
            fwd_clear = false;

            VectorCopy(bot_ent->s.origin, f_start);
            if (linfo.has_z_top && f_start[2] < linfo.z_top + 26.0f)
                f_start[2] = linfo.z_top + 26.0f;
            VectorMA(f_start, 36.0f, ladder_dir, f_end);
            f_tr = gi.trace(f_start, tv(-15, -15, -22), tv(15, 15, 44), f_end, bot_ent, MASK_PLAYERSOLID);
            if (!f_tr.startsolid && f_tr.fraction >= 0.72f)
            {
                vec3_t f_up;
                VectorSet(f_up, f_tr.endpos[0], f_tr.endpos[1], f_tr.endpos[2] + 12.0f);
                VectorSet(f_down, f_tr.endpos[0], f_tr.endpos[1], f_tr.endpos[2] - 72.0f);
                f_flr = gi.trace(f_up, tv(-15, -15, -24), tv(15, 15, 4), f_down, bot_ent, MASK_PLAYERSOLID);
                if (!f_flr.startsolid && f_flr.fraction < 1.0f && f_flr.plane.normal[2] >= 0.70f)
                    fwd_clear = true;
            }

            if (!fwd_clear)
            {
                float best_ssc = -1e9f;
                float sgn;
                vec3_t s_start;
                VectorCopy(bot_ent->s.origin, s_start);
                if (linfo.has_z_top && s_start[2] < linfo.z_top + 10.0f)
                    s_start[2] = linfo.z_top + 10.0f;
                for (sgn = 1.0f; sgn >= -1.0f; sgn -= 2.0f)
                {
                    vec3_t cand_d, s_end, s_up, s_down;
                    trace_t s_tr, s_flr;
                    VectorScale(tang, sgn, cand_d);
                    VectorMA(s_start, 36.0f, cand_d, s_end);
                    /* -18u mins.z matches Kingpin's 18u STEPSIZE inside kp_pmove_step_slide() on ladders! */
                    s_tr = gi.trace(s_start, tv(-15, -15, -18), tv(15, 15, 44), s_end, bot_ent, MASK_PLAYERSOLID);
                    if (s_tr.startsolid || s_tr.fraction < 0.35f)
                        continue;
                    VectorSet(s_up, s_tr.endpos[0], s_tr.endpos[1], s_tr.endpos[2] + 18.0f);
                    VectorSet(s_down, s_tr.endpos[0], s_tr.endpos[1], s_tr.endpos[2] - 44.0f);
                    s_flr = gi.trace(s_up, tv(-15, -15, -24), tv(15, 15, 4), s_down, bot_ent, MASK_PLAYERSOLID);
                    if (!s_flr.startsolid && s_flr.fraction < 1.0f && s_flr.plane.normal[2] >= 0.70f)
                    {
                        float ssc = s_tr.fraction * 10.0f;
                        if (VectorLength(wish_dir) > 0.1f)
                            ssc += DotProduct(cand_d, wish_dir) * 20.0f;
                        /* Bonus if walking back (-ladder_dir) along this rim toward the open hatch exit is clear */
                        {
                            vec3_t exit_e;
                            trace_t e_tr;
                            exit_e[0] = s_flr.endpos[0] - ladder_dir[0] * 48.0f;
                            exit_e[1] = s_flr.endpos[1] - ladder_dir[1] * 48.0f;
                            exit_e[2] = s_flr.endpos[2];
                            e_tr = gi.trace(s_flr.endpos, tv(-15, -15, -18), tv(15, 15, 44), exit_e, bot_ent, MASK_PLAYERSOLID);
                            ssc += e_tr.fraction * 12.0f;
                        }
                        if (ssc > best_ssc)
                        {
                            best_ssc = ssc;
                            VectorCopy(cand_d, side_dir);
                            side_floor_z = s_flr.endpos[2] - 24.0f; /* floor surface Z */
                            side_dismounting = true;
                        }
                    }
                }
            }
        }

        /* Never stay crouched while climbing/approaching a ladder! */
        b->crouch_until = 0.0f;

        /* Reset ladder stall timer on monotonic vertical progress — OR on horizontal top-dismount slide
         * progress — OR while still turning squarely onto the rungs during the initial latch ticks! */
        {
            float lad_yaw = (VectorLength(ladder_dir) > 0.1f) ? vectoyaw(ladder_dir) : b->cur_angles[YAW];
            float yaw_err = fabsf(JB_AngleDiff(lad_yaw, b->cur_angles[YAW]));
            qboolean made_progress = false;
            if (side_dismounting)
            {
                if (jb_dist2d(bot_ent->s.origin, b->stuck_ref_pos) >= 6.0f ||
                    bot_ent->s.origin[2] > b->stuck_ref_pos[2] + 8.0f)
                    made_progress = true;
            }
            else if (!descending)
            {
                if (bot_ent->s.origin[2] > b->stuck_ref_pos[2] + (in_water_lad ? 8.0f : 12.0f) ||
                    (bot_ent->groundentity && linfo.dist > 5.0f && jb_dist2d(bot_ent->s.origin, b->stuck_ref_pos) >= 8.0f))
                    made_progress = true;
            }
            else
            {
                if (bot_ent->s.origin[2] < b->stuck_ref_pos[2] - 12.0f)
                    made_progress = true;
            }

            if (made_progress)
            {
                VectorCopy(bot_ent->s.origin, b->stuck_ref_pos);
                b->stuck_ref_time = level.time;
                b->stuck_accum = 0.0f;
                b->stuck_stage = 0;
                JB_NavResetBoxTrap(b, bot_ent->s.origin);
            }
            else if (b->stuck_ref_time > 0.0f &&
                     (level.time - b->stuck_ref_time) > (yaw_err > 35.0f ? (lad_stall_lim + 0.45f) : lad_stall_lim))
            {
                float ly = lad_yaw;
                b->stuck_stage++;
                b->total_stuck_recoveries++;
                if (in_water_lad && b->stuck_stage == 1 && VectorLength(ladder_dir) > 0.1f)
                {
                    /* Grazing edge of canal ladder: slide TANGENTIALLY parallel to wall toward ladder center
                     * (+ slight off-wall pullback) instead of pushing nose-first back into the concrete wall! */
                    float tsign = 1.0f;
                    if (VectorLength(wish_dir) > 0.1f && DotProduct(tang, wish_dir) < 0.0f)
                        tsign = -1.0f;
                    b->escape_dir[0] = tang[0] * tsign * 0.90f - ladder_dir[0] * 0.30f;
                    b->escape_dir[1] = tang[1] * tsign * 0.90f - ladder_dir[1] * 0.30f;
                    b->escape_dir[2] = 0.0f;
                    if (VectorLength(b->escape_dir) > 0.05f)
                        VectorNormalize(b->escape_dir);
                    b->escape_until = level.time + 0.42f;
                }
                else
                {
                    jb_pick_escape_heading(bot_ent, b, ly, 0.75f, false);
                    if (b->path_len > 0 && b->path_idx < b->path_len)
                        JB_NavAddTaboo(b, b->path[b->path_idx], 2.5f);
                    b->path_len = 0;
                    b->path_idx = 0;
                }
                b->stuck_ref_time = level.time;
                VectorCopy(bot_ent->s.origin, b->stuck_ref_pos);
                on_ladder = false;
            }
        }

        if (on_ladder)
        {
            float lad_yaw = (VectorLength(ladder_dir) > 0.1f) ? JB_AngleMod(vectoyaw(ladder_dir)) : desired_yaw;
            float yaw_err = fabsf(JB_AngleDiff(lad_yaw, b->cur_angles[YAW]));
            qboolean high_bottom_rung = (!in_water_lad && !descending && bot_ent->groundentity &&
                                         linfo.has_z_bot && linfo.z_bot > bot_ent->s.origin[2] + 12.0f) ? true : false;

            if (side_dismounting)
            {
                /* Check if our hull is ALREADY over solid rim floor -> release cleanly onto rim! */
                trace_t under_tr = gi.trace(bot_ent->s.origin, tv(-15, -15, -24), tv(15, 15, 4),
                                            tv(bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] - 18.0f),
                                            bot_ent, MASK_PLAYERSOLID);
                if (bot_ent->groundentity && !under_tr.startsolid && under_tr.fraction < 1.0f &&
                    under_tr.plane.normal[2] >= 0.70f && under_tr.endpos[2] >= side_floor_z + 16.0f)
                {
                    on_ladder = false;
                }
                else
                {
                    /* Slide sideways onto the open East/West rim while keeping yaw squarely into ladder_dir
                     * so Kingpin pml.ladder stays 100% locked! Brake early (origin.z >= floor+10 while vz > 80)
                     * so upward inertia settles cleanly at origin.z = floor+26..30, NEVER overshooting z_top+24! */
                    qboolean hold_z = (bot_ent->s.origin[2] >= side_floor_z + 24.0f ||
                                       (bot_ent->s.origin[2] >= side_floor_z + 10.0f && bot_ent->velocity[2] > 80.0f) ||
                                       (linfo.has_z_top && bot_ent->s.origin[2] >= linfo.z_top + 16.0f))
                                      ? true : false;
                    b->ladder_time = level.time;
                    if (bot_ent->s.origin[2] < side_floor_z + 10.0f)
                    {
                        climb_dir[0] = ladder_dir[0] * 0.85f + side_dir[0] * 0.35f;
                        climb_dir[1] = ladder_dir[1] * 0.85f + side_dir[1] * 0.35f;
                        climb_dir[2] = 0.0f;
                        VectorNormalize(climb_dir);
                        ucmd->upmove = 400;
                        b->ideal_angles[PITCH] = -24.0f;
                    }
                    else
                    {
                        climb_dir[0] = side_dir[0] * 0.92f + ladder_dir[0] * 0.39f;
                        climb_dir[1] = side_dir[1] * 0.92f + ladder_dir[1] * 0.39f;
                        climb_dir[2] = 0.0f;
                        VectorNormalize(climb_dir);
                        ucmd->upmove = hold_z ? 0 : 400;
                        b->ideal_angles[PITCH] = hold_z ? 0.0f : -18.0f;
                    }
                    b->ideal_angles[YAW] = lad_yaw;
                    b->gaze_mode = JB_GAZE_COMBAT;
                    VectorCopy(climb_dir, wish_move_out);
                    jb_project_wish_to_ucmd(b, climb_dir, 380.0f, ucmd);
                    return;
                }
            }

            if (on_ladder)
            {
                qboolean brake_top = (!descending && !in_water_lad && linfo.has_z_top && fwd_clear &&
                                      (bot_ent->s.origin[2] >= linfo.z_top + 20.0f ||
                                       (bot_ent->s.origin[2] >= linfo.z_top + 12.0f && bot_ent->velocity[2] > 60.0f)))
                                     ? true : false;

                b->ladder_time = level.time;
                if (VectorLength(ladder_dir) > 0.1f)
                    VectorCopy(ladder_dir, b->last_ladder_dir);
                if (linfo.has_z_top)
                    b->last_ladder_top_z = linfo.z_top;
                b->ladder_was_climbing = (!descending) ? true : false;
                b->ladder_fwd_clear = fwd_clear;

                if (VectorLength(ladder_dir) > 0.1f)
                {
                    VectorCopy(ladder_dir, climb_dir);
                    if (in_water_lad && VectorLength(wish_dir) > 0.1f)
                    {
                        /* Stay firmly square into ladder rungs while climbing out of water (0.85) */
                        climb_dir[0] = ladder_dir[0] * 0.85f + wish_dir[0] * 0.15f;
                        climb_dir[1] = ladder_dir[1] * 0.85f + wish_dir[1] * 0.15f;
                        climb_dir[2] = 0.0f;
                        if (VectorLength(climb_dir) > 0.05f)
                            VectorNormalize(climb_dir);
                        else
                            VectorCopy(ladder_dir, climb_dir);
                    }
                    else if (!in_water_lad && !(geom_near_top && fwd_clear) && fabsf(linfo.lat_corr) > 0.05f)
                    {
                        /* Self-center laterally onto narrow ladder rungs mid-shaft (NEVER blend sideways wish_dir
                         * near top — sv_easy_ladders=1 kicks any non-zero sidemove sideways at 64 u/s off 44u ladders!) */
                        float lc = linfo.lat_corr;
                        if (lc > 0.28f) lc = 0.28f;
                        if (lc < -0.28f) lc = -0.28f;
                        climb_dir[0] = ladder_dir[0] + tang[0] * lc;
                        climb_dir[1] = ladder_dir[1] + tang[1] * lc;
                        climb_dir[2] = 0.0f;
                        VectorNormalize(climb_dir);
                    }
                }
                else
                {
                    VectorCopy(wish_dir, climb_dir);
                }

                /* Never bunny-jump prematurely 15-20u away from a dry ladder while still grounded!
                 * Walk smoothly onto contact (dist <= 5u) first so Kingpin's 1u pml.ladder trace latches
                 * cleanly — or execute a crisp vertical hop onto an elevated floating bottom rung!
                 * At open top lips (brake_top), drop upmove=0 so PM_StepSlideMove steps smoothly onto the
                 * top deck without launching +30u vertically into air! */
                if (descending)
                {
                    ucmd->upmove = -260;
                }
                else if (brake_top)
                {
                    ucmd->upmove = 0;
                }
                else if (in_water_lad || !bot_ent->groundentity)
                {
                    ucmd->upmove = 400;
                }
                else if (high_bottom_rung && linfo.dist <= 16.0f && yaw_err < 35.0f)
                {
                    ucmd->upmove = 400;
                }
                else if (linfo.dist <= 5.0f && yaw_err < 45.0f)
                {
                    ucmd->upmove = 400;
                }
                else
                {
                    ucmd->upmove = 0;
                }

                VectorCopy(climb_dir, wish_move_out);
                /* Full-power drive into ladder rungs; at open top lips or when square on dry rungs,
                 * force sidemove=0 so kpded2 sv_easy_ladders=1 keeps tan_max=28 instead of 64 u/s sideways drift! */
                if (!in_water_lad && !descending && VectorLength(ladder_dir) > 0.1f &&
                    ((geom_near_top && fwd_clear && yaw_err < 35.0f) ||
                     (fabsf(linfo.lat_corr) <= 0.05f && yaw_err < 22.0f)))
                {
                    ucmd->forwardmove = (geom_near_top || brake_top) ? 400 : 340;
                    ucmd->sidemove = 0;
                }
                else
                {
                    jb_project_wish_to_ucmd(b, climb_dir, (near_top || geom_near_top || in_water_lad) ? 380.0f : 320.0f, ucmd);
                }
                /* Kingpin PM_CheckSpecialMovement requires cmd->angles[YAW] (flatforward 1u trace!) to face
                 * the ladder rungs to set pml.ladder=true, and kp_pmove_add_currents climbs UP at pitch <= -15!
                 * Use JB_GAZE_COMBAT so turning onto the ladder face completes in ~0.15s instead of 1.0s! */
                if (in_water_lad)
                {
                    b->ideal_angles[YAW] = lad_yaw;
                    b->ideal_angles[PITCH] = -20.0f;
                    b->gaze_mode = JB_GAZE_COMBAT;
                }
                else if (!b->enemy || b->enemy_lost_time > 0.0f)
                {
                    b->ideal_angles[YAW] = lad_yaw;
                    b->ideal_angles[PITCH] = descending ? 20.0f : (brake_top ? 0.0f : -24.0f);
                    b->gaze_mode = JB_GAZE_COMBAT;
                }
                return;
            }
        }
    }

    /* Note: real door/button activation via Cmd_Activate_f is handled cleanly in JB_BrainThink
     * after smooth gaze alignment so doors and remote vault switches open reliably on all 26 maps! */

    /* 9-ray context feeler steering + doorway alignment + wall-normal tangent slide +
     * corridor centering repulsion.
     * STRICT GAZE DECOUPLING: feelers/tangents/centering affect ONLY wish_dir (projected onto
     * forwardmove/sidemove), NEVER b->ideal_angles — ZERO camera jerk on walls or doorways! */
    best_yaw = desired_yaw;
    {
        qboolean near_safe = (has_target && !escaping &&
                              (b->goal_type == JB_GOAL_BM_DEPOSIT || b->goal_type == JB_GOAL_BM_RAID_SAFE) &&
                              jb_dist2d(bot_ent->s.origin, desired_pos) < 150.0f &&
                              fabsf(desired_pos[2] - bot_ent->s.origin[2]) < 72.0f);
        qboolean near_takeoff = (has_target && !escaping &&
                                 approach_takeoff && jb_dist2d(bot_ent->s.origin, desired_pos) < 84.0f);
        qboolean run_feelers = !escaping;
        qboolean blocked_behind_rail = false;
        int best_feeler_idx = 0;

        /* Detect canal/pit ladder approach, water-jumpable dock ledges (<=64u rise), and top-lip ladder dismount:
         * feelers/wall-tangent slide/corridor centering MUST NOT steer bots away from a ladder wall or bank lip! */
        if (has_target && !escaping)
        {
            float d2_lad = jb_dist2d(bot_ent->s.origin, desired_pos);
            if (jb_nav.nodes && b->path_len > 0 && b->path_idx < b->path_len && d2_lad < 160.0f)
            {
                int wn = b->path[b->path_idx];
                byte et = JB_EDGE_WALK;
                if (wn >= 0 && wn < jb_nav.num_nodes &&
                    (jb_nav.nodes[wn].type == JB_NODE_LADDER ||
                     (b->prev_node >= 0 && JB_NavGetEdgeInfo(b->prev_node, wn, &et, NULL, NULL) && et == JB_EDGE_LADDER)))
                {
                    approaching_ladder = true;
                }
                /* Learned JB_EDGE_CROUCH tunnel/duct edge on active A* path -> proactively duck
                 * (EXCEPT when approaching a ladder to climb — never duck under floating ladder rungs!) */
                if (!approaching_ladder && !JB_NavEntInDeepWater(bot_ent) && wn >= 0 && wn < jb_nav.num_nodes &&
                    ((b->prev_node >= 0 && JB_NavGetEdgeInfo(b->prev_node, wn, &et, NULL, NULL) && et == JB_EDGE_CROUCH) ||
                     (b->path_idx + 1 < b->path_len &&
                      JB_NavGetEdgeInfo(wn, b->path[b->path_idx + 1], &et, NULL, NULL) && et == JB_EDGE_CROUCH &&
                      d2_lad < 96.0f)))
                {
                    need_crouch_pass = true;
                    b->crouch_until = level.time + 0.40f;
                    want_jump = false;
                    force_ledge_jump = false;
                }
                /* Jumping straight UP into a hanging vertical water shaft (e.g. 3dmark_hw_b1 hallway shafts!) */
                if (!approaching_ladder && !JB_NavEntInDeepWater(bot_ent) && bot_ent->groundentity &&
                    wn >= 0 && wn < jb_nav.num_nodes && jb_nav.nodes[wn].type == JB_NODE_WATER &&
                    d2_lad < 64.0f &&
                    jb_nav.nodes[wn].origin[2] > bot_ent->s.origin[2] + 18.0f &&
                    jb_nav.nodes[wn].origin[2] < bot_ent->s.origin[2] + 200.0f)
                {
                    approaching_ladder = true;
                    center_ok = false;
                    want_jump = true;
                    force_ledge_jump = true;
                }
                /* Also drive dead-center onto flush trigger_push jump pads and vertical elevators without rim deflection! */
                if (!approaching_ladder && wn >= 0 && wn < jb_nav.num_nodes && d2_lad < 140.0f &&
                    ((b->path_idx + 1 < b->path_len &&
                      ((JB_NavGetEdgeInfo(wn, b->path[b->path_idx + 1], &et, NULL, NULL) && et == JB_EDGE_TELEPORT) ||
                       JB_NavFindElevatorForEdge(wn, b->path[b->path_idx + 1]) >= 0)) ||
                     (b->prev_node >= 0 && JB_NavFindElevatorForEdge(b->prev_node, wn) >= 0)))
                {
                    near_takeoff = true;
                    center_ok = false;
                }
            }
            if (!approaching_ladder &&
                (bot_ent->waterlevel >= 2 ||
                 (bot_ent->waterlevel == 1 && !JB_NavPointWaterIsShallow(bot_ent->s.origin, NULL, NULL))) &&
                d2_lad < 175.0f &&
                !(gi.pointcontents(desired_pos) & MASK_WATER))
            {
                /* Verified Kingpin PM_CheckSpecialMovement water-jump onto low bank/crate/barge
                 * (handles BOTH surface swimming AND deep river-bottom nodes while rejecting sheer seawalls!) */
                if (JB_NavCanWaterJumpBetween(bot_ent->s.origin, desired_pos, 190.0f))
                {
                    approaching_ladder = true;
                    approaching_waterjump = true;
                    b->waterjump_time = level.time;
                    b->ideal_angles[YAW] = desired_yaw;
                    b->ideal_angles[PITCH] = 0.0f;
                    if (base_speed < 340.0f)
                        base_speed = 340.0f;
                }
            }
            if (!approaching_waterjump && bot_ent->waterlevel >= 2)
            {
                /* Exact PM_CheckSpecialMovement 2-point lip probe: if chest is right against a water-jumpable
                 * bank lip in desired_yaw (±45 deg), face squarely into the wall so PMF_TIME_WATERJUMP fires! */
                static const float wj_offs[3] = { 0.0f, 35.0f, -35.0f };
                int wi;
                for (wi = 0; wi < 3; wi++)
                {
                    float cy = JB_AngleMod(desired_yaw + wj_offs[wi]);
                    vec3_t ca, cf, s1, s2, s3;
                    VectorSet(ca, 0.0f, cy, 0.0f);
                    AngleVectors(ca, cf, NULL, NULL);
                    cf[2] = 0.0f; VectorNormalize(cf);
                    VectorMA(bot_ent->s.origin, 30.0f, cf, s1);
                    s1[2] += 4.0f;
                    VectorCopy(s1, s2); s2[2] += 16.0f;
                    VectorCopy(s1, s3); s3[2] += 36.0f;
                    if ((gi.pointcontents(s1) & CONTENTS_SOLID) &&
                        !gi.pointcontents(s2) && !gi.pointcontents(s3))
                    {
                        approaching_ladder = true;
                        approaching_waterjump = true;
                        b->waterjump_time = level.time;
                        desired_yaw = cy;
                        best_yaw = cy;
                        VectorCopy(cf, wish_dir);
                        b->ideal_angles[YAW] = cy;
                        b->ideal_angles[PITCH] = 0.0f;
                        if (base_speed < 340.0f)
                            base_speed = 340.0f;
                        break;
                    }
                }
            }
            /* Dry-ladder airborne top-dismount carry-through (works with real kpded2 pm_airaccelerate=0!):
             * When feet clear z_top, pml.ladder & jb_probe_ladder_info both drop to false simultaneously.
             * Commit 100% pure +last_ladder_dir (sidemove=0, forwardmove=400, upmove=0) for up to 0.70s
             * until grounded on top — works on flush wall ledges AND 32u parapets even when next waypoint
             * is sideways, behind the ladder, or 32u lower on the roof! */
            if (b->ladder_was_climbing && b->ladder_fwd_clear &&
                b->ladder_time > 0.0f && (level.time - b->ladder_time) < 0.70f &&
                !bot_ent->groundentity && bot_ent->waterlevel == 0 &&
                VectorLength(b->last_ladder_dir) > 0.1f &&
                bot_ent->s.origin[2] >= b->last_ladder_top_z - 16.0f)
            {
                just_left_ladder = true;
                just_left_ladder_dry = true;
                VectorCopy(b->last_ladder_dir, wish_dir);
                desired_yaw = JB_AngleMod(vectoyaw(b->last_ladder_dir));
                best_yaw = desired_yaw;
                base_speed = 400.0f;
                if (!b->enemy || b->enemy_lost_time > 0.0f)
                {
                    b->ideal_angles[YAW] = best_yaw;
                    b->ideal_angles[PITCH] = 0.0f;
                    b->gaze_mode = JB_GAZE_COMBAT;
                }
            }
            else if (b->ladder_time > 0.0f && (level.time - b->ladder_time) < 0.40f &&
                     !bot_ent->groundentity &&
                     desired_pos[2] >= bot_ent->s.origin[2] - 16.0f)
            {
                just_left_ladder = true; /* Keep driving forward & up over the top lip while still airborne! */
            }
        }
        /* Also engage dry-ladder airborne top-dismount even if !has_target (e.g. free exploration) */
        if (!just_left_ladder && !escaping && b->ladder_was_climbing && b->ladder_fwd_clear &&
            b->ladder_time > 0.0f && (level.time - b->ladder_time) < 0.70f &&
            !bot_ent->groundentity && bot_ent->waterlevel == 0 &&
            VectorLength(b->last_ladder_dir) > 0.1f &&
            bot_ent->s.origin[2] >= b->last_ladder_top_z - 16.0f)
        {
            just_left_ladder = true;
            just_left_ladder_dry = true;
            VectorCopy(b->last_ladder_dir, wish_dir);
            desired_yaw = JB_AngleMod(vectoyaw(b->last_ladder_dir));
            best_yaw = desired_yaw;
            base_speed = 400.0f;
            if (!b->enemy || b->enemy_lost_time > 0.0f)
            {
                b->ideal_angles[YAW] = best_yaw;
                b->ideal_angles[PITCH] = 0.0f;
                b->gaze_mode = JB_GAZE_COMBAT;
            }
        }

        if (near_takeoff || just_left_ladder)
        {
            run_feelers = false;
            if (just_left_ladder)
                center_ok = false;
        }
        else if (approaching_ladder)
        {
            /* Disable feelers on clean ladder approach, EXCEPT when approaching a freestanding ladder
             * from behind its solid rails (non-ladder solid wall blocks direct approach -> steer around!). */
            if (bot_ent->waterlevel == 0 && has_target && VectorLength(wish_dir) > 0.1f)
            {
                vec3_t chk_e;
                trace_t tr_s, tr_l;
                VectorMA(bot_ent->s.origin, 56.0f, wish_dir, chk_e);
                tr_s = gi.trace(bot_ent->s.origin, tv(-16, -16, -5.5f), tv(16, 16, 46.0f), chk_e, bot_ent, MASK_SOLID);
                tr_l = gi.trace(bot_ent->s.origin, tv(-16, -16, -5.5f), tv(16, 16, 46.0f), chk_e, bot_ent, CONTENTS_LADDER);
                if (tr_s.fraction < 0.90f && !(tr_s.contents & CONTENTS_LADDER) &&
                    (tr_l.fraction >= 1.0f || tr_s.fraction < tr_l.fraction - 0.04f))
                    blocked_behind_rail = true;
            }
            if (!blocked_behind_rail)
                run_feelers = false;
            center_ok = false;
        }
        else if (near_safe)
        {
            qboolean step0 = false, haz0 = false;
            float frac0 = jb_probe_dir_ex(bot_ent, desired_yaw, 88.0f, &step0, &haz0, NULL);
            if (bot_ent->waterlevel == 0 && jb_probe_needs_crouch(bot_ent, desired_yaw, 64.0f, NULL))
            {
                /* Low crouch doorway into safe (e.g. team_rival Dragons safe!) -> duck straight in! */
                need_crouch_pass = true;
                b->crouch_until = level.time + 0.35f;
                want_jump = false;
                run_feelers = false;
            }
            else if (step0 && !haz0)
            {
                /* Safe sits on a jumpable countertop/crate -> charge straight onto it and jump up! */
                want_jump = true;
                force_ledge_jump = true;
                run_feelers = false;
            }
            else if (frac0 > 0.62f && !haz0)
            {
                /* Clear path directly into the safe bag -> drive straight in! */
                run_feelers = false;
            }
        }

        if (run_feelers)
        {
            vec3_t hit_n0;
            qboolean step0 = false, haz0 = false, wdrop0 = false;
            qboolean avoid_w = !jb_bot_wants_water_now(bot_ent, b, desired_pos, has_target);
            qboolean avoid_shaft_drop = (bot_ent->groundentity && bot_ent->waterlevel == 0 &&
                                         b->ladder_time > 0.0f && (level.time - b->ladder_time) < 1.8f &&
                                         (!has_target || desired_pos[2] >= bot_ent->s.origin[2] - 32.0f)) ? true : false;
            float frac0;
            float pref_side = (level.time < b->feeler_side_until) ? b->last_feeler_side : 0.0f;
            qboolean client_ahead = false;

            frac0 = jb_probe_dir_water(bot_ent, desired_yaw, 96.0f, &step0, &haz0, avoid_w ? &wdrop0 : NULL, hit_n0);
            if (blocked_behind_rail)
            {
                /* Clip straight feeler against full standing height (maxs.z=46) so floating back rails
                 * above maxs.z=34 (e.g. bom_550hope z=-224) are seen as solid obstructions to route around! */
                vec3_t ha, hf, he;
                trace_t htr;
                VectorSet(ha, 0.0f, desired_yaw, 0.0f);
                AngleVectors(ha, hf, NULL, NULL);
                VectorMA(bot_ent->s.origin, 96.0f, hf, he);
                htr = gi.trace(bot_ent->s.origin, tv(-16, -16, -5.5f), tv(16, 16, 46.0f), he, bot_ent, MASK_SOLID);
                if (htr.fraction < frac0)
                {
                    frac0 = htr.fraction;
                    VectorCopy(htr.plane.normal, hit_n0);
                }
            }
            if (avoid_shaft_drop && !haz0)
            {
                vec3_t fa, ff, ds, de;
                trace_t dtr;
                VectorSet(fa, 0.0f, desired_yaw, 0.0f);
                AngleVectors(fa, ff, NULL, NULL);
                VectorMA(bot_ent->s.origin, 28.0f, ff, ds);
                VectorSet(de, ds[0], ds[1], ds[2] - 88.0f);
                dtr = gi.trace(ds, tv(-14, -14, -24), tv(14, 14, 4), de, bot_ent, MASK_PLAYERSOLID);
                if (!dtr.startsolid && dtr.fraction >= 1.0f)
                    haz0 = true;
            }

            if (frac0 <= 0.65f)
                center_ok = false;

            /* Right-hand passing convention when meeting another player/bot in a narrow doorway/hallway! */
            if (frac0 < 0.72f)
            {
                vec3_t ca, cf, ce;
                trace_t ctr;
                VectorSet(ca, 0.0f, desired_yaw, 0.0f);
                AngleVectors(ca, cf, NULL, NULL);
                VectorMA(bot_ent->s.origin, 84.0f, cf, ce);
                ctr = gi.trace(bot_ent->s.origin, tv(-15.0f, -15.0f, -5.5f), tv(15.0f, 15.0f, 34.0f), ce, bot_ent, MASK_PLAYERSOLID);
                if (ctr.fraction < 1.0f && ctr.ent && ctr.ent->client)
                {
                    client_ahead = true;
                    pref_side = -1.0f; /* Q2 right is negative yaw offset -> both bots pass cleanly! */
                }
            }

            {
                qboolean best_is_ledge = false;
                qboolean best_is_crouch = false;
                qboolean best_hits_fire = false;
                qboolean pac_mode = JB_IsExplorePacifist();
                qboolean avoid_fire = false;
                qboolean inside_fire_now = false;
                vec3_t near_fire_p;
                float near_fire_d = 99999.0f;

                jb_refresh_fire_cache();
                if (jb_fire_count > 0)
                {
                    inside_fire_now = JB_NavPointNearFire(bot_ent->s.origin, 42.0f, near_fire_p, &near_fire_d);
                    avoid_fire = !JB_ShouldBraveFire(bot_ent, b);
                }

                for (i = 0; i < 9; i++)
                {
                    float y = JB_AngleMod(desired_yaw + feeler_offsets[i]);
                    qboolean step_ok = false, haz = false, wdrop = false, fire_haz = false;
                    qboolean is_ledge_f = false, is_crouch_f = false;
                    float frac = (i == 0) ? frac0 : jb_probe_dir_water(bot_ent, y, 96.0f, &step_ok, &haz, avoid_w ? &wdrop : NULL, NULL);
                    if (i > 0 && blocked_behind_rail)
                    {
                        vec3_t ha, hf, he;
                        trace_t htr;
                        VectorSet(ha, 0.0f, y, 0.0f);
                        AngleVectors(ha, hf, NULL, NULL);
                        VectorMA(bot_ent->s.origin, 96.0f, hf, he);
                        htr = gi.trace(bot_ent->s.origin, tv(-16, -16, -5.5f), tv(16, 16, 46.0f), he, bot_ent, MASK_SOLID);
                        if (htr.fraction < frac)
                            frac = htr.fraction;
                    }
                    float align = cosf(feeler_offsets[i] * (JB_PI / 180.0f));
                    float sc = frac * 1.48f + align * 0.68f;
                    if (i == 0)
                    {
                        step_ok = step0;
                        haz = haz0;
                        wdrop = wdrop0;
                    }
                    else if (avoid_shaft_drop && !haz)
                    {
                        /* Right after climbing out of a floor hatch onto a narrow rim (e.g. bom_550hope),
                         * penalize cutting diagonally back over the 288u open shaft hole! */
                        vec3_t fa, ff, ds, de;
                        trace_t dtr;
                        VectorSet(fa, 0.0f, y, 0.0f);
                        AngleVectors(fa, ff, NULL, NULL);
                        VectorMA(bot_ent->s.origin, 28.0f, ff, ds);
                        VectorSet(de, ds[0], ds[1], ds[2] - 88.0f);
                        dtr = gi.trace(ds, tv(-14, -14, -24), tv(14, 14, 4), de, bot_ent, MASK_PLAYERSOLID);
                        if (!dtr.startsolid && dtr.fraction >= 1.0f)
                            haz = true;
                    }

                    /* Molotov ground fire avoidance: steer laterally around flames unless payoff warrants braving them */
                    if (avoid_fire && !inside_fire_now)
                    {
                        vec3_t fa, ff, p1, p2;
                        VectorSet(fa, 0.0f, y, 0.0f);
                        AngleVectors(fa, ff, NULL, NULL);
                        VectorMA(bot_ent->s.origin, 38.0f * frac, ff, p1);
                        VectorMA(bot_ent->s.origin, 76.0f * frac, ff, p2);
                        if (JB_NavPointNearFire(p1, 70.0f, NULL, NULL) || JB_NavPointNearFire(p2, 70.0f, NULL, NULL))
                            fire_haz = true;
                    }

                    if (haz)
                        sc -= 2.5f;
                    if (fire_haz)
                        sc -= 2.35f;
                    if (wdrop)
                        sc -= 1.85f;
                    if (i == 0 && frac > 0.78f && !haz && !wdrop && !fire_haz)
                        sc += 0.42f; /* Strong bias to keep straight when clear -> zero zigzagging! */
                    /* Pass-side commitment hysteresis prevents alternating left/right around pillars/crates/teammates */
                    if (i > 0 && pref_side != 0.0f)
                    {
                        float side_s = (feeler_offsets[i] > 0.0f) ? 1.0f : -1.0f;
                        if (side_s == pref_side)
                            sc += client_ahead ? ((frac0 < 0.45f) ? 0.65f : 0.40f) : 0.22f;
                    }
                    if ((i <= 4) && step_ok && !haz && !wdrop && !fire_haz && !escaping)
                    {
                        is_ledge_f = true;
                        sc += (i == 0) ? (pac_mode ? 1.65f : 1.45f) : (i <= 2 ? 1.35f : 1.10f);
                    }
                    else if ((pac_mode || (frac0 < 0.72f && !b->enemy)) &&
                             i <= 4 && !step_ok && !haz && !wdrop && !fire_haz && !escaping && bot_ent->waterlevel == 0)
                    {
                        float duck_f = 0.0f;
                        if (jb_probe_needs_crouch(bot_ent, y, 72.0f, &duck_f) && duck_f >= 0.55f)
                        {
                            is_crouch_f = true;
                            sc += 1.55f; /* Actively crawl into low vents/ducts/crawlspaces! */
                        }
                    }
                    if (sc > best_score)
                    {
                        best_score = sc;
                        best_yaw = y;
                        best_feeler_idx = i;
                        best_is_ledge = is_ledge_f;
                        best_is_crouch = is_crouch_f;
                        best_hits_fire = fire_haz;
                    }
                }
                if (best_is_ledge)
                {
                    want_jump = true;
                    force_ledge_jump = true;
                }
                else if (best_is_crouch)
                {
                    need_crouch_pass = true;
                    b->crouch_until = level.time + 0.55f;
                    want_jump = false;
                    force_ledge_jump = false;
                }
                else if (!escaping && !inside_fire_now && !best_hits_fire &&
                         ((wdrop0 && best_feeler_idx >= 7) ||
                          (best_feeler_idx >= 5 && best_score < 0.72f &&
                           (wdrop0 ||
                            (frac0 < 0.35f &&
                             !JB_NavFindBlockingDoor(bot_ent, b, wish_dir, wish_dir, NULL, NULL, NULL))))))
                {
                    /* Cul-de-sac / dead-end-to-deep-water tunnel mouth (walls on both sides, deep water
                     * drop or solid wall ahead forcing +-125 deg retreat): commit to a clean 360 deg
                     * back-out all the way out of the tunnel instead of ping-ponging at the lip! */
                    jb_pick_escape_heading(bot_ent, b, desired_yaw, (wdrop0 && best_feeler_idx >= 7) ? 1.15f : 0.85f, false);
                    best_yaw = JB_AngleMod(vectoyaw(b->escape_dir));
                    escaping = true;
                    if (b->path_len > 0)
                        b->next_path_time = level.time + 0.55f;
                }
                /* If standing right inside active fire, dash straight OUT away from the flame patch! */
                if (inside_fire_now)
                {
                    vec3_t away_f;
                    VectorSubtract(bot_ent->s.origin, near_fire_p, away_f);
                    away_f[2] = 0.0f;
                    if (VectorLength(away_f) > 2.0f)
                    {
                        VectorNormalize(away_f);
                        best_yaw = JB_AngleMod(vectoyaw(away_f));
                    }
                }
                /* If narrow chokepoint is completely walled off by Molotov flames and we shouldn't brave it,
                 * hold briefly outside fire radius (flames expire in 3-5s) instead of walking straight into fire! */
                else if (avoid_fire && best_hits_fire)
                {
                    vec3_t f_near;
                    float fd = 99999.0f;
                    if (JB_NavPointNearFire(bot_ent->s.origin, 110.0f, f_near, &fd))
                    {
                        if (fd < 62.0f)
                        {
                            vec3_t back_f;
                            VectorSubtract(bot_ent->s.origin, f_near, back_f);
                            back_f[2] = 0.0f;
                            if (VectorLength(back_f) > 2.0f)
                            {
                                VectorNormalize(back_f);
                                best_yaw = JB_AngleMod(vectoyaw(back_f));
                            }
                        }
                        else
                        {
                            /* Wait calmly outside the fire radius without triggering wall-stuck */
                            ucmd->forwardmove = 0;
                            ucmd->sidemove = 0;
                            ucmd->upmove = 0;
                            b->stuck_ref_time = level.time;
                            b->stuck_accum = 0.0f;
                            JB_NavResetBoxTrap(b, bot_ent->s.origin);
                            VectorClear(wish_move_out);
                            return;
                        }
                    }
                }
            }

            /* Doorway alignment: when straight-ahead grazes a doorframe/jamb (0.16..0.80), probe fine
             * center-finding offsets (-18, -10, +10, +18 deg) so bots thread narrow Kingpin doorways cleanly! */
            if (frac0 < 0.80f && frac0 > 0.16f && !step0 && !haz0)
            {
                static const float door_offsets[4] = { -10.0f, 10.0f, -18.0f, 18.0f };
                int di;
                for (di = 0; di < 4; di++)
                {
                    float dy = JB_AngleMod(desired_yaw + door_offsets[di]);
                    qboolean dhaz = false, dwdrop = false;
                    float dfrac = jb_probe_dir_water(bot_ent, dy, 84.0f, NULL, &dhaz, avoid_w ? &dwdrop : NULL, NULL);
                    if (!dhaz && !dwdrop && dfrac >= 0.88f)
                    {
                        float dalign = cosf(door_offsets[di] * (JB_PI / 180.0f));
                        float dsc = dfrac * 1.56f + dalign * 0.74f + 0.25f;
                        float dside = (door_offsets[di] > 0.0f) ? 1.0f : -1.0f;
                        if (pref_side != 0.0f && dside == pref_side)
                            dsc += 0.16f;
                        if (dsc > best_score)
                        {
                            best_score = dsc;
                            best_yaw = dy;
                            best_feeler_idx = -1;
                            b->last_feeler_side = dside;
                            b->feeler_side_until = level.time + 0.50f;
                        }
                    }
                }
            }

            /* Wall-normal tangent slide: whenever straight-ahead hits a vertical wall (NOT a jumpable ledge
             * and NOT a walkable hill/slope with normal.z >= 0.60!), slide smoothly along wall tangents! */
            if (frac0 < 0.55f && !step0 && !force_ledge_jump && hit_n0[2] < 0.60f &&
                (hit_n0[0] * hit_n0[0] + hit_n0[1] * hit_n0[1]) > 0.16f)
            {
                int side;
                for (side = 0; side < 2; side++)
                {
                    vec3_t tang;
                    float tyaw, tfrac, talign, cur_align, tsc, tside;
                    qboolean thaz = false, twdrop = false;
                    if (side == 0)
                    {
                        tang[0] = -hit_n0[1];
                        tang[1] =  hit_n0[0];
                    }
                    else
                    {
                        tang[0] =  hit_n0[1];
                        tang[1] = -hit_n0[0];
                    }
                    tang[2] = 0.0f;
                    /* Slight outward push off the wall normal so we don't snag wall trim/frames */
                    tang[0] += hit_n0[0] * 0.20f;
                    tang[1] += hit_n0[1] * 0.20f;
                    tyaw = JB_AngleMod(vectoyaw(tang));
                    tfrac = jb_probe_dir_water(bot_ent, tyaw, 96.0f, NULL, &thaz, avoid_w ? &twdrop : NULL, NULL);
                    talign = cosf(JB_AngleDiff(tyaw, desired_yaw) * (JB_PI / 180.0f));
                    cur_align = cosf(JB_AngleDiff(tyaw, b->cur_angles[YAW]) * (JB_PI / 180.0f));
                    tside = (JB_AngleDiff(tyaw, desired_yaw) >= 0.0f) ? 1.0f : -1.0f;
                    tsc = tfrac * 1.62f + talign * 0.58f + cur_align * 0.22f;
                    if (pref_side != 0.0f && tside == pref_side)
                        tsc += 0.18f;
                    if (thaz) tsc -= 2.5f;
                    if (twdrop) tsc -= 1.85f;
                    if (tsc > best_score)
                    {
                        best_score = tsc;
                        best_yaw = tyaw;
                        best_feeler_idx = -2;
                        b->last_feeler_side = tside;
                        b->feeler_side_until = level.time + 0.55f;
                    }
                }
            }

            /* Update pass-side hysteresis when deflecting around a local obstacle */
            if (best_feeler_idx > 0)
            {
                b->last_feeler_side = (feeler_offsets[best_feeler_idx] > 0.0f) ? 1.0f : -1.0f;
                b->feeler_side_until = level.time + 0.65f;
            }
            else if (best_feeler_idx == 0 && frac0 > 0.82f)
            {
                b->feeler_side_until = 0.0f;
            }
        }
    }

    /* Compute intended speed first so anti-spin & stuck detector NEVER misfire on slow arrivals or safe bags! */
    base_speed = approach_takeoff ? 380.0f : (335.0f * b->profile.move_pace);
    if (base_speed > 400.0f) base_speed = 400.0f;
    if (base_speed < 280.0f) base_speed = 280.0f;

    if (has_target && !escaping && !approach_takeoff && !force_ledge_jump && !approaching_ladder && !just_left_ladder &&
        (b->path_len == 0 || b->path_idx >= b->path_len - 1))
    {
        float d_final = jb_dist2d(desired_pos, bot_ent->s.origin);
        float dz_final = fabsf(desired_pos[2] - bot_ent->s.origin[2]);
        qboolean is_wait_pad = (b->goal_type == JB_GOAL_ITEM &&
                                b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items &&
                                !jb_nav.items[b->goal_item_idx].available &&
                                (level.time - b->goal_start_time) < 2.2f);
        if (is_wait_pad && d_final < 28.0f && dz_final < 48.0f)
        {
            base_speed = 0.0f; /* Waiting briefly (<=2.2s hard cap) for imminent power respawn */
        }
    }

    /* Anti-spin movement oscillation detector: ONLY fires on dry land when truly pinned (<28u move),
     * and ALWAYS picks a verified 12-ray open escape heading instead of locking the blocked best_yaw! */
    if (!escaping && base_speed >= 200.0f && !JB_NavEntInDeepWater(bot_ent))
    {
        float ref_yaw = (b->smooth_wish_yaw != 0.0f) ? b->smooth_wish_yaw : desired_yaw;
        float delta_steer = JB_AngleDiff(best_yaw, ref_yaw);
        float sign = (delta_steer > 28.0f) ? 1.0f : ((delta_steer < -28.0f) ? -1.0f : 0.0f);
        if (sign != 0.0f && b->last_yaw_sign != 0.0f && sign != b->last_yaw_sign &&
            jb_dist2d(bot_ent->s.origin, b->stuck_ref_pos) < 28.0f)
        {
            b->yaw_reversal_accum += 1.0f;
            if (b->yaw_reversal_accum >= 5.0f)
            {
                b->total_spin_breaks++;
                jb_pick_escape_heading(bot_ent, b, desired_yaw, 0.70f, false);
                b->yaw_reversal_accum = 0.0f;
            }
        }
        else
        {
            b->yaw_reversal_accum -= dt * 2.0f;
            if (b->yaw_reversal_accum < 0.0f) b->yaw_reversal_accum = 0.0f;
        }
        if (sign != 0.0f)
            b->last_yaw_sign = sign;
        b->smooth_wish_yaw = JB_AngleMod(ref_yaw + delta_steer * 0.45f);
    }

    /* Convert steered yaw to world wish_dir */
    {
        vec3_t sa;
        VectorSet(sa, 0.0f, best_yaw, 0.0f);
        AngleVectors(sa, wish_dir, NULL, NULL);
        wish_dir[2] = 0.0f;
        VectorNormalize(wish_dir);
    }

    /* Update stuck detector ONLY when genuinely trying to traverse (never during intentional wait/combat,
     * floor-cash scoop, or actively touching a Bagman safe bag for deposit/steal ticks!) */
    {
        qboolean touching_safe_bag = (has_target && !force_ledge_jump &&
                                      (b->goal_type == JB_GOAL_BM_DEPOSIT || b->goal_type == JB_GOAL_BM_RAID_SAFE) &&
                                      jb_dist2d(bot_ent->s.origin, desired_pos) < 68.0f &&
                                      fabsf(desired_pos[2] - bot_ent->s.origin[2]) < 56.0f);
        qboolean trying_traverse = (base_speed >= 140.0f) &&
                                   !touching_safe_bag &&
                                   !just_left_ladder &&
                                   !(b->enemy && b->enemy_lost_time <= 0.0f) &&
                                   !(b->crouch_until > level.time && b->stuck_stage == 0 && (level.time - b->stuck_ref_time) < 1.0f);
        jb_update_stuck(bot_ent, b, dt, trying_traverse, on_ladder, desired_yaw);
    }
    if (!force_ledge_jump && b->escape_until > level.time && VectorLength(b->escape_dir) > 0.1f)
    {
        /* If escaping/stuck in water right next to a water-jumpable bank lip, vault straight out! */
        qboolean did_wj_esc = false;
        if (bot_ent->waterlevel >= 2)
        {
            int ci;
            for (ci = 0; ci < 8; ci++)
            {
                float cy = JB_AngleMod(desired_yaw + (float)ci * 45.0f);
                vec3_t ca, cf, s1, s2, s3;
                VectorSet(ca, 0.0f, cy, 0.0f);
                AngleVectors(ca, cf, NULL, NULL);
                cf[2] = 0.0f; VectorNormalize(cf);
                VectorMA(bot_ent->s.origin, 30.0f, cf, s1);
                s1[2] += 4.0f;
                VectorCopy(s1, s2); s2[2] += 16.0f;
                VectorCopy(s1, s3); s3[2] += 36.0f;
                if ((gi.pointcontents(s1) & CONTENTS_SOLID) &&
                    !gi.pointcontents(s2) && !gi.pointcontents(s3))
                {
                    approaching_waterjump = true;
                    approaching_ladder = true;
                    center_ok = false;
                    b->waterjump_time = level.time;
                    b->escape_until = 0.0f;
                    VectorCopy(cf, wish_dir);
                    best_yaw = cy;
                    b->ideal_angles[YAW] = cy;
                    b->ideal_angles[PITCH] = 0.0f;
                    base_speed = 340.0f;
                    did_wj_esc = true;
                    break;
                }
            }
        }
        /* If stuck against a jumpable 19..45u sunken grate/block/ledge (e.g. bom_ge_bunker_b3 z=-24 grate!),
         * sweep 8 headings around desired_yaw for a clearable lip, face it & jump straight out! */
        if (!did_wj_esc)
        {
            qboolean found_ledge_esc = false;
            float ledge_yaw = desired_yaw;
            if (b->stuck_stage >= 1 && bot_ent->groundentity && !JB_NavEntInDeepWater(bot_ent))
            {
                static const float esc_offs[8] = { 0.0f, 45.0f, -45.0f, 90.0f, -90.0f, 135.0f, -135.0f, 180.0f };
                int li;
                for (li = 0; li < 8; li++)
                {
                    float cy = JB_AngleMod(desired_yaw + esc_offs[li]);
                    qboolean step_esc = false, haz_esc = false;
                    float f_esc = jb_probe_dir(bot_ent, cy, 56.0f, &step_esc, &haz_esc);
                    if (f_esc < 0.85f && step_esc && !haz_esc)
                    {
                        ledge_yaw = cy;
                        found_ledge_esc = true;
                        break;
                    }
                }
            }
            if (found_ledge_esc)
            {
                vec3_t la;
                VectorSet(la, 0.0f, ledge_yaw, 0.0f);
                AngleVectors(la, wish_dir, NULL, NULL);
                wish_dir[2] = 0.0f;
                VectorNormalize(wish_dir);
                best_yaw = ledge_yaw;
                want_jump = true;
                force_ledge_jump = true;
                base_speed = 380.0f;
                b->escape_until = 0.0f;
            }
            else
            {
                /* Immediately switch wish_dir on the very frame stuck recovery triggers! */
                VectorCopy(b->escape_dir, wish_dir);
                best_yaw = vectoyaw(wish_dir);
                want_jump = false;
                if (base_speed < 280.0f)
                    base_speed = 295.0f;
            }
        }
    }

    /* Corridor centering & lateral wall-clearance repulsion (ONLY when cruising down open corridor,
     * ONLY affects wish_dir -> sidemove/forwardmove, NEVER touches b->ideal_angles!) */
    if (center_ok && !force_ledge_jump && !approach_takeoff)
    {
        float l90 = jb_probe_dir(bot_ent, JB_AngleMod(best_yaw + 90.0f), 44.0f, NULL, NULL);
        float r90 = jb_probe_dir(bot_ent, JB_AngleMod(best_yaw - 90.0f), 44.0f, NULL, NULL);
        float l32 = jb_probe_dir(bot_ent, JB_AngleMod(best_yaw + 32.0f), 62.0f, NULL, NULL);
        float r32 = jb_probe_dir(bot_ent, JB_AngleMod(best_yaw - 32.0f), 62.0f, NULL, NULL);
        float left_c = 0.55f * l90 + 0.45f * l32;
        float right_c = 0.55f * r90 + 0.45f * r32;
        float push = 0.0f;

        if (left_c < 0.56f && right_c > left_c + 0.14f)
            push = (0.56f - left_c) * 0.72f;  /* Push right (away from close left wall) */
        else if (right_c < 0.56f && left_c > right_c + 0.14f)
            push = -(0.56f - right_c) * 0.72f; /* Push left (away from close right wall) */

        if (push > 0.34f) push = 0.34f;
        if (push < -0.34f) push = -0.34f;

        if (fabsf(push) > 0.02f)
        {
            float pside = (push > 0.0f) ? 1.0f : -1.0f;
            if (level.time < b->center_push_until && b->center_push_side != 0.0f && pside != b->center_push_side)
            {
                push = 0.0f; /* Hysteresis prevents corridor-centering left/right flicker */
            }
            else
            {
                b->center_push_side = pside;
                b->center_push_until = level.time + 0.45f;
            }
        }

        if (fabsf(push) > 0.02f)
        {
            vec3_t right_v;
            /* Right vector in Q2 XY plane for unit wish_dir=(wx,wy): (wy, -wx, 0) */
            VectorSet(right_v, wish_dir[1], -wish_dir[0], 0.0f);
            VectorMA(wish_dir, push, right_v, wish_dir);
            wish_dir[2] = 0.0f;
            VectorNormalize(wish_dir);
        }
    }

    /* If exploring freely and blocked ahead, immediately pick a fresh corridor heading */
    if (!has_target && !escaping && best_score < 0.55f)
        b->explore_lock_until = 0.0f;

    /* Evade descending elevators/doors/plats/trains & swinging rotating doors (prevents bom_carrier_b2 squishes!) */
    if (JB_NavAvoidCrusher(bot_ent, b, wish_dir, &base_speed))
    {
        /* Crusher evasion overrides cautious walking/anchor pauses */
        b->human_urgent_evade = true;
    }

    /* Automatic low-ceiling crouch detector (48..71u tall vents, safe doors & ducts on any map!)
     * NEVER auto-crouch when approaching a ladder to climb — otherwise floating ladders whose bottom
     * rungs start 64u off the floor (e.g. bom_550hope z=-224 above z=-288) trick bots into crawling
     * right underneath the ladder without ever being able to grab it! */
    if (approaching_ladder && has_target && desired_pos[2] > bot_ent->s.origin[2] + 20.0f)
    {
        need_crouch_pass = false;
        b->crouch_until = 0.0f;
    }
    if (!need_crouch_pass && !approaching_ladder && !JB_NavEntInDeepWater(bot_ent) && !b->air_jumping && !approach_takeoff)
    {
        qboolean ladder_ahead_up = false;
        if (has_target && desired_pos[2] > bot_ent->s.origin[2] + 24.0f)
        {
            vec3_t la, lf, le;
            trace_t ltr;
            VectorSet(la, 0.0f, best_yaw, 0.0f);
            AngleVectors(la, lf, NULL, NULL);
            VectorMA(bot_ent->s.origin, 64.0f, lf, le);
            ltr = gi.trace(bot_ent->s.origin, tv(-15, -15, -5.5f), tv(15, 15, 47.0f), le, bot_ent, CONTENTS_LADDER);
            if (ltr.startsolid || (ltr.fraction < 1.0f && (ltr.contents & CONTENTS_LADDER)))
                ladder_ahead_up = true;
        }
        if (!ladder_ahead_up && jb_probe_needs_crouch(bot_ent, best_yaw, 64.0f, NULL))
        {
            need_crouch_pass = true;
        }
        else if (bot_ent->client && (bot_ent->client->ps.pmove.pm_flags & PMF_DUCKED))
        {
            trace_t tr_up = gi.trace(bot_ent->s.origin, tv(-15, -15, -24), tv(15, 15, 47.0f),
                                     bot_ent->s.origin, bot_ent, MASK_PLAYERSOLID);
            if (tr_up.startsolid || tr_up.allsolid)
                need_crouch_pass = true;
        }
        if (need_crouch_pass)
        {
            b->crouch_until = level.time + 0.35f;
            want_jump = false;
            force_ledge_jump = false;
        }
    }

#ifdef JB_MOD_CRASH
    /* Single-life Crash tactical pacing (fair spawn-distance earshot model):
     * While no enemy could feasibly have sprinted from enemy spawn into footstep earshot
     * (and we have not legitimately seen/heard/been hurt by an enemy), sprint out of spawn
     * at full run speed with zero precautionary sneaking/walking!
     * Once an enemy could feasibly be within earshot (or we sense a genuine threat),
     * resume normal tactical caution / quiet stalking. */
    if (!JB_IsExplorePacifist() && !escaping && bot_ent->groundentity && bot_ent->waterlevel == 0 && !b->air_jumping && !force_ledge_jump)
    {
        qboolean safe_sprint = JB_CrashCanSprintOutOfSpawn(bot_ent, b);
        qboolean urgent_move = (b->goal_type == JB_GOAL_CR_DEFUSE ||
                                b->goal_type == JB_GOAL_CR_PLANT ||
                                b->goal_type == JB_GOAL_CR_RETRIEVE_BOMB ||
                                b->goal_type == JB_GOAL_CR_VIP_ESCAPE ||
                                b->goal_type == JB_GOAL_CR_ESCORT_VIP ||
                                b->goal_type == JB_GOAL_RETREAT ||
                                bot_ent->crashType == CRASH_VIP) ? true : false;
        qboolean close_hot_threat = (b->threat_time > 0.0f && (level.time - b->threat_time) < 2.8f &&
                                     jb_dist3d(bot_ent->s.origin, b->threat_pos) < 300.0f) ? true : false;
        qboolean holding_throw = (bot_ent->client && bot_ent->client->pers.weapon &&
                                  bot_ent->client->pers.weapon->pickup_name &&
                                  (!Q_stricmp(bot_ent->client->pers.weapon->pickup_name, "grenade") ||
                                   !Q_stricmp(bot_ent->client->pers.weapon->pickup_name, "molotov"))) ? true : false;

        if (safe_sprint)
        {
            if (base_speed > 0.0f && base_speed < 380.0f)
                base_speed = 380.0f;
        }
        else if (!b->enemy && !urgent_move && !holding_throw && b->stuck_accum < 0.10f)
        {
            qboolean tactical_sneak = close_hot_threat;
            if (!tactical_sneak &&
                (b->profile.cr_patience >= 0.62f || b->profile.bm_raid_stealth >= 0.58f) &&
                (b->goal_type == JB_GOAL_FLANK || b->goal_type == JB_GOAL_HUNT ||
                 b->goal_type == JB_GOAL_CR_ESCORT_BOMBER || b->goal_type == JB_GOAL_CR_ASSASSINATE_VIP))
            {
                tactical_sneak = true;
            }
            if (tactical_sneak)
            {
                float cap_spd = 185.0f;
                if (base_speed > cap_spd)
                    base_speed = cap_spd;
            }
        }
    }
#endif

    if (just_left_ladder_dry)
    {
        /* Pure forward drive along last_ladder_dir over the top lip with zero sideways drift */
        jb_project_wish_to_ucmd(b, wish_dir, 400.0f, ucmd);
        if (fabsf(JB_AngleDiff(best_yaw, b->cur_angles[YAW])) < 25.0f)
        {
            ucmd->forwardmove = 400;
            ucmd->sidemove = 0;
        }
    }
    else
    {
        jb_project_wish_to_ucmd(b, wish_dir, base_speed, ucmd);
    }

    /* Jump / crouch / swim / corridor travel-hop / ladder top-lip vault vertical controls */
    if (just_left_ladder_dry)
    {
        ucmd->upmove = 0; /* Settle smoothly onto the top landing under gravity while driving pure forward! */
    }
    else if (just_left_ladder || approaching_waterjump || (approaching_ladder && bot_ent->waterlevel >= 1))
    {
        /* Prevent PMF_JUMP_HELD deadlock in shallow water (waterlevel == 1 on groundentity)! */
        if (bot_ent->waterlevel == 1 && bot_ent->groundentity && bot_ent->client &&
            (bot_ent->client->ps.pmove.pm_flags & PMF_JUMP_HELD))
            ucmd->upmove = 0;
        else
            ucmd->upmove = 320; /* Full-power water-jump onto dock/bank / ladder latch / vault cleanly over top lip */
    }
    else if (bot_ent->waterlevel >= 2 && has_target &&
             desired_pos[2] < bot_ent->s.origin[2] - 24.0f &&
             (bot_ent->air_finished <= 0.0f || bot_ent->air_finished > level.time + 3.0f))
    {
        ucmd->upmove = -280; /* Intentional dive DOWN through vertical water shafts (e.g. 3dmark_hw_b1!) */
    }
    else if (bot_ent->waterlevel >= 3)
    {
        ucmd->upmove = 280; /* Clean fast surface swim when fully submerged so bots never drown */
    }
    else if (bot_ent->waterlevel >= 2 ||
             (bot_ent->waterlevel >= 1 && !JB_NavPointWaterIsShallow(bot_ent->s.origin, NULL, NULL) &&
              has_target && desired_pos[2] > bot_ent->s.origin[2] + 8.0f))
    {
        ucmd->upmove = 240; /* Smooth open-river surface swim without bobbing into overheads */
    }
    else if (need_crouch_pass)
    {
        ucmd->upmove = (JB_MOD_IS_CRASH() || JB_IsExplorePacifist()) ? -400 : -200;
    }
    else if ((b->crouch_until > level.time || b->crouch_tap_until > level.time) &&
             !(bot_ent->client && bot_ent->client->pers.weapon && bot_ent->client->pers.weapon->pickup_name &&
               (!Q_stricmp(bot_ent->client->pers.weapon->pickup_name, "grenade") ||
                !Q_stricmp(bot_ent->client->pers.weapon->pickup_name, "molotov"))))
    {
        ucmd->upmove = (JB_MOD_IS_CRASH() || JB_IsExplorePacifist()) ? -400 : -200;
    }
    else if (want_jump && JB_BehavEnabled(JB_BEHAV_JUMPPADS) && b->jump_cooldown < level.time && bot_ent->groundentity &&
             (force_ledge_jump || b->stuck_accum < 0.25f))
    {
        if (bot_ent->client && (bot_ent->client->ps.pmove.pm_flags & PMF_JUMP_HELD))
        {
            ucmd->upmove = 0; /* Release PMF_JUMP_HELD for 1 tick so next tick launches cleanly */
        }
        else
        {
            ucmd->upmove = 280;
            b->jump_cooldown = level.time + (force_ledge_jump ? 0.45f : 0.95f);
        }
    }
    else if (JB_BehavEnabled(JB_BEHAV_JUMPPADS) && !b->enemy && b->profile.jump_rate >= 0.14f &&
#ifdef JB_MOD_CRASH
             bot_ent->crashType != CRASH_VIP &&
             (JB_CrashCanSprintOutOfSpawn(bot_ent, b) ||
              (level.time >= b->cr_cautious_until &&
               (b->threat_time <= 0.0f || (level.time - b->threat_time) > 6.5f))) &&
#endif
             bot_ent->groundentity && bot_ent->waterlevel == 0 && !escaping && !approach_takeoff &&
             b->stuck_accum < 0.10f && b->jump_cooldown < level.time && base_speed >= 280.0f && center_ok)
    {
        /* Corridor travel hops for high-jump personas on clear flat straightaways (>=260u clearance) */
        float spd2d = sqrtf(bot_ent->velocity[0] * bot_ent->velocity[0] + bot_ent->velocity[1] * bot_ent->velocity[1]);
        if (spd2d > 220.0f && random() < (b->profile.jump_rate - 0.10f) * 0.045f)
        {
            qboolean step_h = false, haz_h = false;
            if (jb_probe_dir(bot_ent, best_yaw, 260.0f, &step_h, &haz_h) >= 0.95f && !haz_h)
            {
                ucmd->upmove = 270;
                b->jump_cooldown = level.time + 1.60f + random() * 1.0f;
            }
        }
        else
        {
            ucmd->upmove = 0;
        }
    }
    else
    {
        ucmd->upmove = 0;
    }

    VectorCopy(wish_dir, wish_move_out);
}

/* =========================================================================
 * Universal Human Biomechanical Movement Limiter
 *   Single choke point applied to EVERY bot's final usercmd_t right before
 *   ClientThink (DM, Bagman & Crash):
 *     1. Strict Kingpin keyboard bounds [-400, +400] on all axes.
 *     2. Lateral (A<->D) minimum commitment hold (0.34s ground / 0.24s water-air)
 *        + mandatory 1-tick neutral finger-release coast beat on full reversals
 *        + bounded lateral acceleration slew -> makes left/right vibration
 *        mathematically impossible!
 *     3. Forward/back (W<->S) reversal hold (0.28s) + neutral coast beat
 *        (bypassing hold-lock ONLY for immediate overhead crusher / grenade dodge).
 *     4. Human crouch-toggle floor (0.26s, never blocking low vents/bomb plant-defuse),
 *        ground jump cadence floor (0.16s, preserving real human double-jumps),
 *        and smooth water vertical swim reversal (0.25s, never blocking low-air surface).
 * ========================================================================= */
void JB_ResetHumanMoveLimits(jb_bot_t *b)
{
    if (!b)
        return;
    b->last_strafe_flip_time = 0.0f;
    b->yield_side = 0.0f;
    b->yield_side_until = 0.0f;
    b->center_push_side = 0.0f;
    b->center_push_until = 0.0f;
    b->human_prev_fwd = 0;
    b->human_prev_side = 0;
    b->human_prev_up = 0;
    b->human_side_sign = 0;
    b->human_side_commit_time = 0.0f;
    b->human_fwd_sign = 0;
    b->human_fwd_commit_time = 0.0f;
    b->human_crouch_state = 0;
    b->human_crouch_time = 0.0f;
    b->human_jump_time = 0.0f;
    b->human_swim_sign = 0;
    b->human_swim_time = 0.0f;
    b->human_urgent_evade = false;
}

static int jb_clamp_cmd_axis(int v)
{
    if (v > 400)  return 400;
    if (v < -400) return -400;
    return v;
}

void JB_ApplyHumanMovementLimits(edict_t *bot_ent, jb_bot_t *b, float dt, usercmd_t *ucmd)
{
    qboolean urgent, on_ladder_now, in_deep_water, air_trick, mandatory_crouch;
    int raw_s, raw_f, raw_u;
    int want_s_sign, want_f_sign;
    float min_side_hold, min_fwd_hold;
    int max_side_slew, max_fwd_slew;

    if (!b || !ucmd)
        return;
    if (!bot_ent || bot_ent->deadflag)
    {
        JB_ResetHumanMoveLimits(b);
        return;
    }

    if (dt < 0.01f) dt = 0.01f;
    if (dt > 0.15f) dt = 0.15f;

    urgent = b->human_urgent_evade;
    b->human_urgent_evade = false;

    raw_f = jb_clamp_cmd_axis((int)ucmd->forwardmove);
    raw_s = jb_clamp_cmd_axis((int)ucmd->sidemove);
    raw_u = jb_clamp_cmd_axis((int)ucmd->upmove);

    on_ladder_now = (b->ladder_time > 0.0f && (level.time - b->ladder_time) <= 0.15f) ? true : false;
    in_deep_water = JB_NavEntInDeepWater(bot_ent);
    air_trick = (b->air_jumping || b->trick_phase != JB_TPHASE_NONE) ? true : false;
    mandatory_crouch = (b->cr_planting || b->cr_defusing) ? true : false;

    /* 1. Lateral (A <-> D) human reversal cadence, finger-release neutral beat & slew ceiling */
    want_s_sign = (raw_s >= 48) ? 1 : ((raw_s <= -48) ? -1 : 0);
    min_side_hold = (in_deep_water || air_trick) ? 0.24f : 0.34f;
    max_side_slew = (int)(2800.0f * dt);
    if (max_side_slew < 160) max_side_slew = 160;
    if (max_side_slew > 300) max_side_slew = 300;

    if (want_s_sign != 0 && b->human_side_sign != 0 && want_s_sign != b->human_side_sign)
    {
        if (!urgent && (level.time - b->human_side_commit_time) < min_side_hold)
        {
            /* Too fast for a human A<->D reversal -> lift finger to neutral coast (zero vibration!) */
            raw_s = 0;
            want_s_sign = 0;
        }
        else if (abs((int)b->human_prev_side) >= 90)
        {
            /* Mandatory 1-tick key-release coast beat between opposite lateral keys */
            raw_s = 0;
            want_s_sign = 0;
        }
    }
    if (raw_s != 0)
    {
        /* Smooth ramp-in (instant release to 0 is always allowed like lifting a finger off A/D) */
        int prev_s = (int)b->human_prev_side;
        if (raw_s > prev_s + max_side_slew) raw_s = prev_s + max_side_slew;
        if (raw_s < prev_s - max_side_slew) raw_s = prev_s - max_side_slew;
        raw_s = jb_clamp_cmd_axis(raw_s);
        want_s_sign = (raw_s >= 48) ? 1 : ((raw_s <= -48) ? -1 : 0);
    }
    if (want_s_sign != 0)
    {
        if (b->human_side_sign == 0 || want_s_sign != b->human_side_sign)
        {
            b->human_side_sign = want_s_sign;
            b->human_side_commit_time = level.time;
        }
    }
    else if (b->human_side_sign != 0 && (level.time - b->human_side_commit_time) >= min_side_hold)
    {
        b->human_side_sign = 0;
    }

    /* 2. Forward / Back (W <-> S) human reversal cadence & finger-release neutral beat */
    want_f_sign = (raw_f >= 48) ? 1 : ((raw_f <= -48) ? -1 : 0);
    min_fwd_hold = in_deep_water ? 0.22f : 0.28f;
    max_fwd_slew = (int)(3200.0f * dt);
    if (max_fwd_slew < 180) max_fwd_slew = 180;
    if (max_fwd_slew > 340) max_fwd_slew = 340;

    if (want_f_sign != 0 && b->human_fwd_sign != 0 && want_f_sign != b->human_fwd_sign)
    {
        if (!urgent && (level.time - b->human_fwd_commit_time) < min_fwd_hold)
        {
            raw_f = 0;
            want_f_sign = 0;
        }
        else if (!urgent && abs((int)b->human_prev_fwd) >= 140)
        {
            raw_f = 0;
            want_f_sign = 0;
        }
    }
    if (raw_f != 0 && !urgent)
    {
        int prev_f = (int)b->human_prev_fwd;
        if (raw_f > prev_f + max_fwd_slew) raw_f = prev_f + max_fwd_slew;
        if (raw_f < prev_f - max_fwd_slew) raw_f = prev_f - max_fwd_slew;
        raw_f = jb_clamp_cmd_axis(raw_f);
        want_f_sign = (raw_f >= 48) ? 1 : ((raw_f <= -48) ? -1 : 0);
    }
    if (want_f_sign != 0)
    {
        if (b->human_fwd_sign == 0 || want_f_sign != b->human_fwd_sign)
        {
            b->human_fwd_sign = want_f_sign;
            b->human_fwd_commit_time = level.time;
        }
    }
    else if (b->human_fwd_sign != 0 && (level.time - b->human_fwd_commit_time) >= min_fwd_hold)
    {
        b->human_fwd_sign = 0;
    }

    /* 3. Vertical (Space Jump / Ctrl Crouch / Deep-Water Swim) human cadence limits */
    if (in_deep_water && !on_ladder_now)
    {
        int want_sw = (raw_u >= 50) ? 1 : ((raw_u <= -50) ? -1 : 0);
        qboolean low_air = (bot_ent->air_finished > 0.0f && bot_ent->air_finished < level.time + 4.5f) ? true : false;
        if (want_sw != 0 && b->human_swim_sign != 0 && want_sw != b->human_swim_sign &&
            !(low_air && want_sw > 0) && (level.time - b->human_swim_time) < 0.25f)
        {
            raw_u = 0;
            want_sw = 0;
        }
        if (want_sw != 0 && want_sw != b->human_swim_sign)
        {
            b->human_swim_sign = want_sw;
            b->human_swim_time = level.time;
        }
        else if (want_sw == 0 && b->human_swim_sign != 0 && (level.time - b->human_swim_time) >= 0.25f)
        {
            b->human_swim_sign = 0;
        }
    }
    else if (!on_ladder_now)
    {
        /* Crouch toggle floor (0.26s): prevents 10Hz crouch-spam while preserving vents & bomb plant/defuse */
        int want_cr = (raw_u < -50) ? 1 : 0;
        qboolean duct_crouch = (want_cr == 1 && b->crouch_until > level.time && (b->crouch_until - level.time) >= 0.25f) ? true : false;
        if (want_cr != b->human_crouch_state && !mandatory_crouch && !duct_crouch &&
            b->human_crouch_time > 0.0f && (level.time - b->human_crouch_time) < 0.26f)
        {
            if (b->human_crouch_state)
                raw_u = JB_MOD_IS_CRASH() ? -400 : -200;
            else if (raw_u < 0)
                raw_u = 0;
        }
        else if (want_cr != b->human_crouch_state)
        {
            b->human_crouch_state = want_cr;
            b->human_crouch_time = level.time;
        }

        /* Ground jump cadence floor (0.16s): prevents 10Hz pogo jitter while keeping 0.18..0.22s double-jumps */
        if (bot_ent->groundentity && raw_u > 50)
        {
            if (b->human_jump_time > 0.0f && (level.time - b->human_jump_time) < 0.16f)
                raw_u = 0;
            else
                b->human_jump_time = level.time;
        }
    }

    ucmd->forwardmove = (short)raw_f;
    ucmd->sidemove = (short)raw_s;
    ucmd->upmove = (short)raw_u;
    b->human_prev_fwd = ucmd->forwardmove;
    b->human_prev_side = ucmd->sidemove;
    b->human_prev_up = ucmd->upmove;
}
