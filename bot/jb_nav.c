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

#define JB_PI 3.14159265358979323846f

static qboolean jb_nod_edge_clear(const vec3_t a, const vec3_t b);
static qboolean jb_can_walk_stairs_between(const vec3_t a, const vec3_t b, edict_t *ent);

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

    if (needed <= jb_nav.cap_nodes && jb_nav.nodes && jb_nav.grid_next)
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
    jb_grid_insert(idx);
    if (flags & JB_NF_VERIFIED)
        jb_nav.dirty = true;
    return idx;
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
        if (strncmp(e->classname, "info_player_", 12) == 0)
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

    VectorScale(jb_nav.push_pads[start_pi].movedir, jb_nav.push_pads[start_pi].speed * 10.0f, vel);

    for (step = 0; step < 90; step++)
    {
        vec3_t next_pos;
        trace_t tr;

        next_pos[0] = pos[0] + vel[0] * dt;
        next_pos[1] = pos[1] + vel[1] * dt;
        next_pos[2] = pos[2] + (vel[2] - 0.5f * grav * dt) * dt;
        vel[2] -= grav * dt;

        tr = gi.trace(pos, (vec_t *)pmins, (vec_t *)pmaxs, next_pos, jb_nav.push_pads[start_pi].ent, MASK_SOLID | MASK_WATER);
        if (tr.startsolid)
            return false;

        if (tr.fraction < 1.0f)
        {
            if ((tr.contents & (MASK_WATER | CONTENTS_LAVA | CONTENTS_SLIME)) ||
                (gi.pointcontents(tr.endpos) & (MASK_WATER | CONTENTS_LAVA | CONTENTS_SLIME)))
            {
                if (tr.contents & (CONTENTS_LAVA | CONTENTS_SLIME))
                {
                    if (out_hit_hazard) *out_hit_hazard = true;
                }
                return false;
            }
            if (tr.plane.normal[2] >= 0.7f && step >= 3)
            {
                VectorCopy(tr.endpos, out_land_pos);
                return true;
            }
            /* Glancing wall/ceiling brush hit: slide velocity along plane just like Q2 PM_StepSlideMove */
            {
                float vn = DotProduct(vel, tr.plane.normal);
                if (vn < 0.0f)
                    VectorMA(vel, -vn, tr.plane.normal, vel);
                VectorCopy(tr.endpos, pos);
            }
        }
        else
        {
            VectorCopy(next_pos, pos);
        }

        /* Check lethal trigger_hurt overlap along the ballistic arc */
        for (hi = 1; hi < globals.num_edicts; hi++)
        {
            edict_t *he = &g_edicts[hi];
            if (!he->inuse || !he->classname || he->dmg < 50 || strcmp(he->classname, "trigger_hurt") != 0)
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
         * while overlapping any trigger_push volume (handles BOTH long wind-tunnels like embm_b10
         * AND discrete 2-stage mid-air booster relays like terra_firma PAD#5->#1 & PAD#3->#4!) */
        for (pj = 0; pj < jb_nav.num_push_pads; pj++)
        {
            if (jb_nav.push_pads[pj].is_hazard)
                continue;
            if (pos[0] + pmaxs[0] >= jb_nav.push_pads[pj].mins[0] && pos[0] + pmins[0] <= jb_nav.push_pads[pj].maxs[0] &&
                pos[1] + pmaxs[1] >= jb_nav.push_pads[pj].mins[1] && pos[1] + pmins[1] <= jb_nav.push_pads[pj].maxs[1] &&
                pos[2] + pmaxs[2] >= jb_nav.push_pads[pj].mins[2] && pos[2] + pmins[2] <= jb_nav.push_pads[pj].maxs[2])
            {
                VectorScale(jb_nav.push_pads[pj].movedir, jb_nav.push_pads[pj].speed * 10.0f, vel);
                break;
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
                if (!he->inuse || !he->classname || strcmp(he->classname, "trigger_hurt") != 0)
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
                VectorCopy(te->s.origin, src_p);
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

            /* Place pad node at standing player origin at pad entrance (floor+24 for tall shafts, maxs+18 for flush pads!) */
            VectorCopy(jb_nav.push_pads[pi].center, pad_p);
            pad_h = jb_nav.push_pads[pi].maxs[2] - jb_nav.push_pads[pi].mins[2];
            pad_p[2] = (pad_h <= 24.0f) ? (jb_nav.push_pads[pi].maxs[2] + 18.0f)
                                        : (jb_nav.push_pads[pi].mins[2] + 24.0f);
            if (pad_p[2] < jb_nav.push_pads[pi].mins[2] + 24.0f)
                pad_p[2] = jb_nav.push_pads[pi].mins[2] + 24.0f;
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
                /* Keep jump-pad node dead-center inside the trigger_push AABB (<=14u — NEVER snap 47u
                 * outside onto an adjacent .nod node like team_embm_b10 N182 short of *14!) */
                n_pad = JB_NavFindNearestNode(pad_p, 14.0f, true, jb_nav.push_pads[pi].ent);
                if (n_pad < 0)
                    n_pad = jb_nav_add_node(pad_p, JB_NODE_WALK, JB_NF_VERIFIED);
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
                        if (ni != n_land && jb_dist2d(jb_nav.nodes[ni].origin, pad_p) < 380.0f &&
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

                jb_nav_add_edge(bn, tn, JB_EDGE_TELEPORT, false);
                jb_nav_add_edge(tn, bn, JB_EDGE_TELEPORT, false);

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
        for (i = 1; i < globals.num_edicts; i++)
        {
            edict_t *e = &g_edicts[i];
            if (!e->inuse || !e->classname)
                continue;

            /* Index lethal trigger_hurt / fire / electric volumes for hazard avoidance */
            if (jb_num_hurt_boxes < JB_MAX_HURT_BOXES &&
                strncmp(e->classname, "trigger_hurt", 12) == 0 &&
                e->solid != SOLID_NOT &&
                (e->absmax[0] > e->absmin[0] || e->absmax[1] > e->absmin[1]))
            {
                jb_hurt_boxes[jb_num_hurt_boxes].ent = e;
                VectorCopy(e->absmin, jb_hurt_boxes[jb_num_hurt_boxes].mins);
                VectorCopy(e->absmax, jb_hurt_boxes[jb_num_hurt_boxes].maxs);
                jb_num_hurt_boxes++;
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
    /* Probe steer_dir FIRST (pre-feeler intent!) so feeler wall-slides never blind bots to closed doors (team_sr/pv/rc!) */
    for (pass = 0; pass < 3 && !hit; pass++)
    {
        if (pass == 0)
        {
            if (!steer_dir || VectorLength((vec_t *)steer_dir) <= 0.1f)
                continue;
            VectorMA(eye_s, 132.0f, (vec_t *)steer_dir, eye_e);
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
            VectorMA(eye_s, 120.0f, fwd, eye_e);
        }
        else
        {
            if (!wish_dir || VectorLength((vec_t *)wish_dir) <= 0.1f)
                continue;
            VectorMA(eye_s, 112.0f, (vec_t *)wish_dir, eye_e);
        }
        dtr = gi.trace(eye_s, vec3_origin, vec3_origin, eye_e, bot_ent, MASK_SOLID);
        if (dtr.fraction < 1.0f && dtr.ent && dtr.ent->inuse && dtr.ent->classname &&
            (strcmp(dtr.ent->classname, "func_door") == 0 || strcmp(dtr.ent->classname, "func_door_rotating") == 0))
        {
            hit = dtr.ent;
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
        if (pos[0] >= jb_hurt_boxes[i].mins[0] - 12.0f && pos[0] <= jb_hurt_boxes[i].maxs[0] + 12.0f &&
            pos[1] >= jb_hurt_boxes[i].mins[1] - 12.0f && pos[1] <= jb_hurt_boxes[i].maxs[1] + 12.0f &&
            pos[2] >= jb_hurt_boxes[i].mins[2] - 16.0f && pos[2] <= jb_hurt_boxes[i].maxs[2] + 16.0f)
            return true;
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

qboolean JB_NavFindBlockingBreakable(edict_t *bot_ent, const vec3_t steer_dir, edict_t **out_ent, vec3_t out_center)
{
    vec3_t eye_s, eye_e;
    trace_t tr;

    if (out_ent) *out_ent = NULL;
    if (!bot_ent || !steer_dir || VectorLength((vec_t *)steer_dir) <= 0.1f)
        return false;

    VectorSet(eye_s, bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] + 18.0f);
    VectorMA(eye_s, 128.0f, (vec_t *)steer_dir, eye_e);
    tr = gi.trace(eye_s, vec3_origin, vec3_origin, eye_e, bot_ent, MASK_SHOT);
    if (tr.fraction < 1.0f && tr.ent && tr.ent->inuse && tr.ent->classname &&
        strcmp(tr.ent->classname, "func_explosive") == 0 &&
        tr.ent->takedamage == DAMAGE_YES && tr.ent->health > 0 && tr.ent->health <= 200)
    {
        if (out_ent) *out_ent = tr.ent;
        if (out_center)
        {
            if (tr.ent->absmax[0] > tr.ent->absmin[0] || tr.ent->absmax[1] > tr.ent->absmin[1])
            {
                VectorAdd(tr.ent->absmin, tr.ent->absmax, out_center);
                VectorScale(out_center, 0.5f, out_center);
            }
            else
            {
                VectorCopy(tr.endpos, out_center);
            }
        }
        return true;
    }
    return false;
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

    if (!origin || !goal_pos || jb_nav.num_push_pads <= 0)
        return -1;

    for (i = 0; i < jb_nav.num_push_pads; i++)
    {
        float d, dz, entry_z, pad_h, align = 0.0f, sc;
        vec3_t to_g, hdir;

        if (jb_nav.push_pads[i].is_hazard || jb_nav.push_pads[i].is_relay)
            continue;
        if (jb_nav.push_pads[i].movedir[2] < 0.18f)
            continue; /* Only upward jump pads / lifts */
        pad_h = jb_nav.push_pads[i].maxs[2] - jb_nav.push_pads[i].mins[2];
        entry_z = (pad_h <= 24.0f) ? (jb_nav.push_pads[i].maxs[2] + 18.0f)
                                   : (jb_nav.push_pads[i].mins[2] + 24.0f);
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
        if (n->type == JB_NODE_AIR || (n->type == JB_NODE_WATER && bot_ent->waterlevel == 0))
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
    /* If already standing at a brand-new unexplored corridor tip, return -1 so JB_NavSteer keeps
     * pushing forward down the open hallway instead of turning backward to an earlier node! */
    if (jb_nav.nodes[b->cur_node].num_edges <= 2 && jb_nav.nodes[b->cur_node].visits <= 2)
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
        if (!e->inuse || !e->classname)
            continue;
        if (strncmp(e->classname, "info_player_", 12) == 0)
        {
            relevant = true;
            if (n_spawns < 128)
            {
                VectorCopy(e->s.origin, spawns[n_spawns]);
                n_spawns++;
            }
        }
        else if (strcmp(e->classname, "dm_safebag") == 0 ||
                 strcmp(e->classname, "dm_cashspawn") == 0 ||
                 strncmp(e->classname, "weapon_", 7) == 0 ||
                 strncmp(e->classname, "item_armor", 10) == 0 ||
                 strncmp(e->classname, "item_health", 11) == 0)
        {
            relevant = true;
        }
        if (relevant)
        {
            int k;
            for (k = 0; k < 3; k++)
            {
                if (e->s.origin[k] < bmin[k]) bmin[k] = e->s.origin[k];
                if (e->s.origin[k] > bmax[k]) bmax[k] = e->s.origin[k];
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

    /* Combine playable footprint, 2D spawn spread, capped spawn count & multi-floor vertical volume */
    cap_sp = (n_spawns < 50) ? n_spawns : 50;
    score = sqrtf(area_k > 0.1f ? area_k : 0.1f) * 1.75f +
            (avg_spread / 480.0f) +
            ((float)cap_sp * 0.095f) +
            vol_bonus * 0.65f;

    /* Minimum-viable player count (keep maps lively without crowding out humans):
     * Tiny / compact (10th_street, team_stack, team_fucked_2018): score ~3.0..8.5   -> 3-4 DM, 2v2 BM
     * Medium (team_ships_ahoy_b4, green_river, jf, kpdm5):        score ~9.3..11.5  -> 5-6 DM, 3v3 BM
     * Large (towers, embm_b10, rival):                            score ~11.5..14.0 -> 6-7 DM, 3v3-4v4 BM
     * Huge (team_2estate*, pv, sr, rc):                           score ~14.1..18.6 -> 7-8 DM, 4v4-5v5 BM
     */
    rec_dm = (int)(score * 0.50f + 0.5f);
    if (rec_dm < 3) rec_dm = 3;
    if (rec_dm > 8) rec_dm = 8;

    rec_team = (int)(score * 0.30f + 0.10f);
    if (rec_team < 2) rec_team = 2;
    if (rec_team > 5) rec_team = 5;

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

    /* Reject non-ladder upward climbs (>20u) that start in water OR cross over open canal water
     * (e.g. team_green_river central barge N320 z=-36 -> west bank N199 z=24 over the canal)! */
    if (dz > 20.0f)
    {
        vec3_t a_low;
        static const float fracs[2] = { 0.35f, 0.65f };
        int fi;

        VectorCopy(a, a_low);
        a_low[2] -= 22.0f;
        if ((gi.pointcontents((vec_t *)a) & MASK_WATER) || (gi.pointcontents(a_low) & MASK_WATER))
            return false;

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
     * following rising staircases and ramps under low ceilings */
    VectorCopy(a, sa); sa[2] += 22.0f;
    VectorCopy(b, sb); sb[2] += 22.0f;
    tr = gi.trace(sa, tv(-8.0f, -8.0f, -6.0f), tv(8.0f, 8.0f, 12.0f), sb, NULL, MASK_SOLID);
    if (tr.fraction == 1.0f && !tr.startsolid)
        return true;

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
                 * like team_jf Dragons/Nikki HMG balconies while rejecting sheer cliffs, water-to-bank walls & walls!) */
                if (etype != JB_EDGE_LADDER)
                {
                    if (dz > 20.0f && jb_nav.nodes[remap[i]].type == JB_NODE_WATER)
                        continue;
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
    return (!e->targetname || e->key == -1) ? true : false;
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
        me[2] -= 104.0f;
        ftr = gi.trace(ms, vec3_origin, vec3_origin, me, NULL, MASK_SOLID | MASK_WATER);
        if (ftr.startsolid || ftr.fraction >= 1.0f)
            return false;
        if ((ftr.contents & MASK_WATER) || (gi.pointcontents(ftr.endpos) & MASK_WATER))
            return false;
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
        return -1;

    VectorCopy(tr.endpos, p);
    p[2] += 24.0f;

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
#define JB_BRIDGE_MAX_CELLS 4096
#define JB_BRIDGE_HT_SIZE   8192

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
    tr_dn = gi.trace(dn_s, tv(-10.0f, -10.0f, 0.0f), tv(10.0f, 10.0f, 8.0f), dn_e, NULL, MASK_SOLID | MASK_WATER);
    if (tr_dn.startsolid || tr_dn.fraction >= 1.0f)
        return false;
    if ((tr_dn.contents & (MASK_WATER | CONTENTS_LAVA | CONTENTS_SLIME)) ||
        (gi.pointcontents(tr_dn.endpos) & (MASK_WATER | CONTENTS_LAVA | CONTENTS_SLIME)))
        return false;

    nz = tr_dn.endpos[2] + 24.0f;
    if (nz - cur[2] > 54.0f || nz - cur[2] < -68.0f)
        return false;

    VectorSet(hd_s, nx, ny, nz - 10.0f);
    VectorSet(hd_e, nx, ny, nz + 24.0f);
    tr_hd = gi.trace(hd_s, tv(-10.0f, -10.0f, 0.0f), tv(10.0f, 10.0f, 4.0f), hd_e, NULL, MASK_SOLID);
    if (tr_hd.startsolid || (tr_hd.fraction < 1.0f && !jb_is_untargeted_door(tr_hd.ent)))
        return false;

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
            float ng, nf;

            if (!jb_grid_step_ok(c->pos, nx, ny, &nz))
                continue;
            nix = (int)floorf(nx / JB_BRIDGE_STEP);
            niy = (int)floorf(ny / JB_BRIDGE_STEP);
            niz = (int)floorf(nz / JB_BRIDGE_STEP);
            ng = c->g + JB_BRIDGE_STEP + fabsf(nz - c->pos[2]) * 0.5f;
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

            if (d_prev >= 140.0f || (turned && d_prev >= 56.0f) || (fabsf(dz_prev) >= 36.0f && d_prev >= 48.0f) || k == 0)
            {
                int bn = JB_NavFindNearestNode(cur_p, 44.0f, false, NULL);
                if (bn < 0 && jb_nav.num_nodes < 420)
                    bn = jb_nav_add_node(cur_p, JB_NODE_WALK, JB_NF_VERIFIED);
                if (bn >= 0 && bn != prev_n)
                {
                    float dz_e = jb_nav.nodes[bn].origin[2] - jb_nav.nodes[prev_n].origin[2];
                    jb_nav_add_edge(prev_n, bn, (dz_e > 14.0f) ? JB_EDGE_STEP : JB_EDGE_WALK, true);
                    jb_nav_add_edge(bn, prev_n, (-dz_e > 14.0f) ? JB_EDGE_STEP : JB_EDGE_WALK, true);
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
            jb_nav_add_edge(prev_n, hit_node, (dz_f > 14.0f) ? JB_EDGE_STEP : JB_EDGE_WALK, true);
            jb_nav_add_edge(hit_node, prev_n, (-dz_f > 14.0f) ? JB_EDGE_STEP : JB_EDGE_WALK, true);
            if (out_edges) (*out_edges) += 2;
        }
    }
    return hit_node;
}

static void jb_nav_bridge_disconnected_objectives(int *out_edges)
{
    static int comp[512];
    static int comp_size[512];
    int keys[12];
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
            if (!e->inuse || !e->classname || strncmp(e->classname, "info_player_", 12) != 0)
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
    if (nkeys < 10 && jb_nav.num_nodes > 0)
        keys[nkeys++] = 0; /* First spawn node */

    for (a = 0; a < nkeys && bridges < 8 && jb_nav.num_nodes < 420; a++)
    {
        for (b = a + 1; b < nkeys && bridges < 8 && jb_nav.num_nodes < 420; b++)
        {
            int n = (jb_nav.num_nodes < 512) ? jb_nav.num_nodes : 512;
            int ka = keys[a], kb = keys[b];
            if (ka < 0 || ka >= n || kb < 0 || kb >= n || ka == kb)
                continue;
            jb_compute_bidir_components(comp, comp_size, 512);
            if (comp[ka] == comp[kb])
                continue;
            if (jb_trace_walk_bridge(ka, comp, comp_size, n, comp[kb], 1, jb_nav.nodes[kb].origin, 2200, out_edges) >= 0)
            {
                bridges++;
            }
            else if (jb_trace_walk_bridge(kb, comp, comp_size, n, comp[ka], 1, jb_nav.nodes[ka].origin, 1800, out_edges) >= 0)
            {
                bridges++;
            }
        }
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
        if (strncmp(e->classname, "info_player_", 12) == 0)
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

    /* F. Auto-link mutually walkable pairs in two distance bands (<=280u local, then 280..500u stairs/halls) */
    for (pass = 0; pass < 2; pass++)
    {
        float min_d = (pass == 0) ? 0.0f   : 280.0f;
        float max_d = (pass == 0) ? 280.0f : 500.0f;
        for (i = 0; i < jb_nav.num_nodes; i++)
        {
            if (pass == 1 && jb_nav.nodes[i].num_edges >= JB_MAX_EDGES - 2)
                continue;
            for (j = i + 1; j < jb_nav.num_nodes; j++)
            {
                float d, dz;
                if (pass == 1 && jb_nav.nodes[j].num_edges >= JB_MAX_EDGES - 2)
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

    /* Build Day-0 multi-floor BSP entity skeleton on nav-less maps (!loaded_nod && !had_jbk) */
    if (!had_jbk && !jb_nav.loaded_nod)
    {
        jb_nav_seed_day0_skeleton();
    }

    /* Optional per-map demo-seeded trick-jump shortcuts (never required; deduplicated if already in .jbk) */
    jb_nav_load_jbt_tricks(jb_nav.mapname);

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
static qboolean jb_is_on_ladder_ex(edict_t *ent, vec3_t ladder_dir_out)
{
    static const float card_x[4] = { 1.0f, -1.0f, 0.0f, 0.0f };
    static const float card_y[4] = { 0.0f, 0.0f, 1.0f, -1.0f };
    vec3_t fwd, end, ldir;
    trace_t tr, tr_sol;
    qboolean found_startsolid = false;
    int k;

    if (ladder_dir_out)
        VectorClear(ladder_dir_out);

    AngleVectors(ent->s.angles, fwd, NULL, NULL);
    fwd[2] = 0.0f;
    if (VectorLength(fwd) > 0.01f)
    {
        VectorNormalize(fwd);
        VectorMA(ent->s.origin, 22.0f, fwd, end);
        tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, CONTENTS_LADDER);
        if (tr.fraction < 1.0f && (tr.contents & CONTENTS_LADDER))
        {
            if (tr.startsolid)
            {
                found_startsolid = true;
            }
            else
            {
                tr_sol = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, MASK_SOLID);
                if (tr_sol.fraction >= tr.fraction - 0.05f || (tr_sol.contents & CONTENTS_LADDER))
                {
                    if (VectorLength(tr.plane.normal) > 0.5f && fabsf(tr.plane.normal[2]) < 0.5f)
                    {
                        VectorSet(ldir, -tr.plane.normal[0], -tr.plane.normal[1], 0.0f);
                        VectorNormalize(ldir);
                        if (ladder_dir_out) VectorCopy(ldir, ladder_dir_out);
                    }
                    return true;
                }
            }
        }
    }

    /* Check all 4 cardinal directions too so decoupled gaze never misses a ladder (e.g. green_river canal!) */
    for (k = 0; k < 4; k++)
    {
        VectorSet(fwd, card_x[k], card_y[k], 0.0f);
        VectorMA(ent->s.origin, 22.0f, fwd, end);
        tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, CONTENTS_LADDER);
        if (tr.fraction < 1.0f && (tr.contents & CONTENTS_LADDER))
        {
            if (tr.startsolid)
            {
                found_startsolid = true;
                continue;
            }
            tr_sol = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, MASK_SOLID);
            if (tr_sol.fraction >= tr.fraction - 0.05f || (tr_sol.contents & CONTENTS_LADDER))
            {
                if (VectorLength(tr.plane.normal) > 0.5f && fabsf(tr.plane.normal[2]) < 0.5f)
                {
                    VectorSet(ldir, -tr.plane.normal[0], -tr.plane.normal[1], 0.0f);
                    VectorNormalize(ldir);
                    if (ladder_dir_out) VectorCopy(ldir, ladder_dir_out);
                }
                return true;
            }
        }
    }
    /* Inside a wide/enclosed CONTENTS_LADDER volume (e.g. team_green_river N403): return true with
     * zero ladder_dir_out so JB_NavSteer climbs smoothly along wish_dir instead of ramming +X into a shaft wall! */
    if (found_startsolid)
        return true;
    return false;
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

/* True iff a player can walk smoothly from a -> b via Kingpin's 18u STEPSIZE
 * without ever needing to jump (distinguishes stairs/ramps from >18u ledges/gaps). */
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

    for (iter = 0; iter < 20 && stepped < total2d - 1.0f; iter++)
    {
        float seg = total2d - stepped;
        trace_t tr_fwd, tr_dn;
        if (seg > 20.0f) seg = 20.0f;

        VectorCopy(cur, up);
        up[2] += 18.0f;
        VectorMA(up, seg, dir, fwd_end);
        tr_fwd = gi.trace(up, mins, maxs, fwd_end, ent, MASK_PLAYERSOLID);
        if (tr_fwd.startsolid || tr_fwd.fraction < 0.85f)
            return false;

        VectorCopy(tr_fwd.endpos, dn_end);
        dn_end[2] -= 42.0f;
        tr_dn = gi.trace(tr_fwd.endpos, mins, maxs, dn_end, ent, MASK_PLAYERSOLID);
        if (tr_dn.fraction >= 1.0f || tr_dn.plane.normal[2] < 0.65f)
            return false;
        if (tr_dn.endpos[2] - cur[2] > 18.5f)
            return false;

        VectorCopy(tr_dn.endpos, cur);
        stepped += seg;
    }

    return (jb_dist2d(cur, b) <= 28.0f && fabsf(cur[2] - b[2]) <= 24.0f) ? true : false;
}

static void jb_link_walk_pair(int from_node, int to_node, edict_t *ent)
{
    float d, d2d, dz;
    byte etype;
    qboolean rev_from_water, stair_reversible = false;

    if (!jb_nav.nodes || from_node < 0 || to_node < 0 || from_node == to_node)
        return;
    d = jb_dist3d(jb_nav.nodes[from_node].origin, jb_nav.nodes[to_node].origin);
    if (d > 420.0f)
        return;
    d2d = jb_dist2d(jb_nav.nodes[from_node].origin, jb_nav.nodes[to_node].origin);
    dz = jb_nav.nodes[to_node].origin[2] - jb_nav.nodes[from_node].origin[2];
    /* Never record a non-ladder walk/step edge climbing >20u out of water onto a sheer bank! */
    if (dz > 20.0f &&
        (jb_nav.nodes[from_node].type == JB_NODE_WATER ||
         (gi.pointcontents(jb_nav.nodes[from_node].origin) & MASK_WATER)))
        return;

    rev_from_water = (jb_nav.nodes[to_node].type == JB_NODE_WATER ||
                      (gi.pointcontents(jb_nav.nodes[to_node].origin) & MASK_WATER)) ? true : false;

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
        /* Standard Q2/Kingpin staircases are 45 deg (16u rise / 16u run -> d2d == dz, e.g. team_pv N159->N158);
         * ONLY tag steeper sheer climbs (< 0.80 slope) that fail stairs check as JB_EDGE_JUMP! */
        if (dz <= 54.0f && d2d < dz * 0.80f &&
            !jb_can_walk_stairs_between(jb_nav.nodes[from_node].origin, jb_nav.nodes[to_node].origin, ent))
            etype = JB_EDGE_JUMP;
        else
            etype = JB_EDGE_STEP;
    }
    else if (fabsf(dz) > 10.0f)
        etype = JB_EDGE_STEP;
    else
        etype = JB_EDGE_WALK;

    jb_nav_add_edge(from_node, to_node, etype, false);
    if (etype == JB_EDGE_WALK || etype == JB_EDGE_STEP)
    {
        if (rev_from_water && -dz > 20.0f)
            return;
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
            continue;
        }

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

    if (!ent || !ent->inuse || !ent->client || ent->deadflag || ent->movetype == MOVETYPE_NOCLIP)
        return;
    if (ent->client->pers.spectator != PLAYING)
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

    if (!jb_nav.nodes || start_node < 0 || goal_node < 0 ||
        start_node >= jb_nav.num_nodes || goal_node >= jb_nav.num_nodes)
        return 0;

    if (start_node == goal_node)
    {
        out_path[0] = goal_node;
        return 1;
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
                    float mtech = b->profile.movement_tech;
                    qboolean is_sig = (tm && JB_NavTrickHasPerformer(tm, b->profile.slug)) ? true : false;
                    if (e->trick_idx >= 0 && JB_NavIsTrickTaboo(b, e->trick_idx))
                        continue; /* Per-bot 15s whiff taboo -> cleanly take standard stairs */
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
            else
            {
                if (e->is_hint)
                    cost *= 1.65f; /* Prefer verified walked trails over .nod hints */
                if (e->failures > 0)
                    cost *= (1.0f + e->failures * 3.5f);
                if (e->move_type == JB_EDGE_JUMP)
                    cost *= 1.15f;
                if (e->move_type == JB_EDGE_LADDER)
                    cost *= 1.35f;
            }
            if (b && JB_NavIsTaboo(b, nxt))
                cost += 2200.0f;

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
        if (dz > 14.0f && dz <= 128.0f && d2d <= 360.0f)
            return jb_can_walk_stairs_between(from, to, ent);
        return false;
    }

    /* Full player-width hull sweep at step clearance (rejects fences, railings, narrow slits & wall corners) */
    VectorSet(mins, -14.0f, -14.0f, -5.5f);
    VectorSet(maxs,  14.0f,  14.0f, 32.0f);
    tr = gi.trace((vec_t *)from, mins, maxs, (vec_t *)to, ent, MASK_PLAYERSOLID);
    if (tr.startsolid || tr.fraction < 1.0f)
    {
        if (dz > 6.0f && d2d <= 360.0f && jb_can_walk_stairs_between(from, to, ent))
            return true;
        return false;
    }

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
            e->move_type == JB_EDGE_DROP || e->move_type == JB_EDGE_LADDER) ? true : false;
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

    if (!jb_nav.nodes || jb_nav.num_nodes <= 1)
        return -1;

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

        if (n->type == JB_NODE_AIR || (n->type == JB_NODE_WATER && bot_ent->waterlevel == 0))
            continue;
        if (JB_NavPointInHazardPush(n->origin))
            continue;
        if (jb_nav.num_nodes >= 20 && n->num_edges <= 0)
            continue;
        d = jb_dist3d(bot_ent->s.origin, n->origin);
        dz = fabsf(n->origin[2] - bot_ent->s.origin[2]);

        /* Prefer long forward-flowing cross-map patrol legs (>=680u, fallback 420u) -> high path_eff & low gsw! */
        if (d < 420.0f || d > 2600.0f)
            continue;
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

        /* Frontier bonus + strong forward-momentum continuity (prevents 180-deg hairpin U-turns on
         * compact maps like team_stack/team_jf/kpdm5 -> high 3s path_eff!) */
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
        if (n->flags & JB_NF_VERIFIED)
            score += 10.0f;
        /* Sweet spot distance: long purposeful roam legs (~1040u) */
        score -= fabsf(d - 1040.0f) * 0.032f;
        if (n->visits > 0 && dz > 140.0f)
            score -= (dz - 140.0f) * 0.08f;
        score += (crandom() * 6.0f);

        if (d >= 680.0f)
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
/* Simulate Kingpin's PM_StepSlideMove (18u STEPSIZE) forward along fwd to distinguish
 * walkable staircases/ramps (returns open fraction up to 1.0) from >18u ledges/walls (returns 0). */
static float jb_stair_climb_fraction(edict_t *ent, vec3_t start, vec3_t fwd, float probe_dist)
{
    vec3_t cur, up, fwd_end, dn_end, mins, maxs;
    float climbed = 0.0f;
    int iter;

    VectorSet(mins, -15.0f, -15.0f, -24.0f);
    VectorSet(maxs,  15.0f,  15.0f,  34.0f);
    VectorCopy(start, cur);

    for (iter = 0; iter < 5 && climbed < probe_dist - 1.0f; iter++)
    {
        float seg = probe_dist - climbed;
        trace_t tr_fwd, tr_dn;
        if (seg > 22.0f) seg = 22.0f;

        VectorCopy(cur, up);
        up[2] += 18.0f;
        VectorMA(up, seg, fwd, fwd_end);
        tr_fwd = gi.trace(up, mins, maxs, fwd_end, ent, MASK_PLAYERSOLID);
        if (tr_fwd.startsolid || tr_fwd.fraction < 0.85f)
            break;

        VectorCopy(tr_fwd.endpos, dn_end);
        dn_end[2] -= 42.0f;
        tr_dn = gi.trace(tr_fwd.endpos, mins, maxs, dn_end, ent, MASK_PLAYERSOLID);
        if (tr_dn.fraction >= 1.0f || tr_dn.plane.normal[2] < 0.65f)
            break;
        if (tr_dn.endpos[2] - cur[2] > 18.5f)
            break;

        VectorCopy(tr_dn.endpos, cur);
        climbed += seg;
    }

    if (cur[2] <= start[2] + 4.0f)
        return 0.0f; /* Did not actually climb any stair/ramp steps */
    return (probe_dist > 1.0f) ? (climbed / probe_dist) : 0.0f;
}

static float jb_probe_dir_ex(edict_t *ent, float yaw_deg, float probe_dist, qboolean *step_clear_out, qboolean *hazard_out, vec3_t hit_normal_out)
{
    vec3_t ang, fwd, start, end, mins, maxs;
    trace_t tr_body;
    float eff_frac;
    qboolean is_walkable_stairs = false;

    VectorSet(ang, 0.0f, yaw_deg, 0.0f);
    AngleVectors(ang, fwd, NULL, NULL);

    /* Body sweep with 18.5u step clearance (just above Kingpin's 18u STEPSIZE) */
    VectorSet(mins, -15.0f, -15.0f, -5.5f);
    VectorSet(maxs,  15.0f,  15.0f, 34.0f);
    VectorCopy(ent->s.origin, start);
    VectorMA(start, probe_dist, fwd, end);
    tr_body = gi.trace(start, mins, maxs, end, ent, MASK_PLAYERSOLID);
    eff_frac = tr_body.fraction;

    /* If a horizontal sweep hit a rising staircase (step #2/#3), test true Kingpin 18u step-climbing
     * so walkable staircases read WIDE OPEN (zero sideways veering into stair rails, zero stair jumping!) */
    if (eff_frac < 0.85f && !tr_body.startsolid && tr_body.plane.normal[2] < 0.45f)
    {
        float stair_frac = jb_stair_climb_fraction(ent, start, fwd, probe_dist);
        if (stair_frac > eff_frac + 0.12f)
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
        /* Exact 4-trace Kingpin jumpable-ledge test:
         * 0. Never fire on walkable staircases!
         * 1. Stepping +18.5u above feet for 22u forward MUST hit a steep face (<0.72 frac, normal.z < 0.45)
         * 2. Headroom straight up (+42u) must be clear: NEVER jump under staircase overhangs/ceilings!
         * 3. Lifted jump hull (+40u above feet, 50u forward) must clear over the obstacle!
         * 4. Landing floor check 30u ahead must find solid walkable top 18.5..45u above feet
         *    (e.g. team_jf's 34u safe tables, crates, boxes)! */
        trace_t tr_up, tr_head, tr_top, tr_land;
        vec3_t up_end, head_end, top_end, land_s, land_e;
        *step_clear_out = false;

        if (!is_walkable_stairs)
        {
            VectorSet(mins, -15.0f, -15.0f, -5.5f);
            VectorSet(maxs,  15.0f,  15.0f, 34.0f);
            VectorMA(start, 22.0f, fwd, up_end);
            tr_up = gi.trace(start, mins, maxs, up_end, ent, MASK_PLAYERSOLID);

            if (tr_up.fraction < 0.72f && !tr_up.startsolid && tr_up.plane.normal[2] < 0.45f)
            {
                VectorCopy(start, head_end);
                head_end[2] += 42.0f;
                tr_head = gi.trace(start, tv(-15.0f, -15.0f, 0.0f), tv(15.0f, 15.0f, 46.0f), head_end, ent, MASK_PLAYERSOLID);
                if (tr_head.fraction >= 0.88f && !tr_head.startsolid)
                {
                    VectorSet(mins, -15.0f, -15.0f, 16.0f);
                    VectorSet(maxs,  15.0f,  15.0f, 60.0f);
                    VectorMA(start, 50.0f, fwd, top_end);
                    tr_top = gi.trace(start, mins, maxs, top_end, ent, MASK_PLAYERSOLID);
                    if (tr_top.fraction > 0.84f && !tr_top.startsolid)
                    {
                        VectorMA(start, 30.0f, fwd, land_s);
                        land_s[2] += 18.0f;
                        VectorCopy(land_s, land_e);
                        land_e[2] -= 44.0f;
                        tr_land = gi.trace(land_s, tv(-10.0f, -10.0f, 0.0f), tv(10.0f, 10.0f, 4.0f), land_e, ent, MASK_PLAYERSOLID);
                        if (tr_land.fraction < 1.0f && !tr_land.startsolid && tr_land.plane.normal[2] >= 0.70f)
                        {
                            float rise = tr_land.endpos[2] - (start[2] - 24.0f);
                            if (rise >= 18.5f && rise <= 45.0f)
                                *step_clear_out = true;
                        }
                    }
                }
            }
        }
    }

    if (hazard_out)
    {
        vec3_t drop_start, drop_end;
        trace_t tr_floor;
        int cont;
        *hazard_out = false;
        VectorMA(start, 48.0f * eff_frac, fwd, drop_start);
        drop_start[2] += 4.0f;
        VectorCopy(drop_start, drop_end);
        drop_end[2] -= 96.0f;
        tr_floor = gi.trace(drop_start, vec3_origin, vec3_origin, drop_end, ent, MASK_SOLID | MASK_WATER);
        cont = gi.pointcontents(tr_floor.endpos);
        if ((cont & (CONTENTS_LAVA | CONTENTS_SLIME)) || JB_NavPointInHazardPush(drop_start))
            *hazard_out = true;
    }

    return eff_frac;
}

static float jb_probe_dir(edict_t *ent, float yaw_deg, float probe_dist, qboolean *step_clear_out, qboolean *hazard_out)
{
    return jb_probe_dir_ex(ent, yaw_deg, probe_dist, step_clear_out, hazard_out, NULL);
}

static void jb_pick_escape_heading(edict_t *ent, jb_bot_t *b, float blocked_yaw, float duration, qboolean prefer_side)
{
    float best_f = -999.0f;
    float best_yaw = JB_AngleMod(blocked_yaw + ((rand() & 1) ? 115.0f : -115.0f));
    int k;
    vec3_t ea;

    /* 12-ray 30-degree sweep finds narrow doorways & hallways reliably without hopping in place */
    for (k = 0; k < 12; k++)
    {
        float offset = (float)k * 30.0f;
        float y = JB_AngleMod(blocked_yaw + offset);
        qboolean haz = false;
        float frac = jb_probe_dir(ent, y, 148.0f, NULL, &haz);
        float ang_away = fabsf(JB_AngleDiff(y, blocked_yaw));
        float sc = frac * 1.75f;

        if (haz) sc -= 2.5f;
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
    qboolean in_water = (ent->waterlevel >= 1) ? true : false;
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
        return;
    }

    if (b->stuck_ref_time <= 0.0f)
    {
        VectorCopy(ent->s.origin, b->stuck_ref_pos);
        b->stuck_ref_time = level.time;
        JB_NavResetBoxTrap(b, ent->s.origin);
        return;
    }

    /* Rolling 2.2s box-trap & oscillation detector (catches 30x170u wall-grinds and cash sawtooths
     * where instant speed is 150-400 u/s so naive short-window displacement checks reset forever!) */
    if (!on_ladder && !b->enemy)
    {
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
        else if (level.time - b->box_hist_time >= 0.20f)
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

            if (b->box_hist_count >= (in_water ? 7 : 9))
            {
                int k, nwin = in_water ? ((b->box_hist_count >= 15) ? 15 : 7) : 9;
                int oldest = (b->box_hist_head - nwin + JB_BOX_HIST_LEN) % JB_BOX_HIST_LEN;
                int newest = (b->box_hist_head - 1 + JB_BOX_HIST_LEN) % JB_BOX_HIST_LEN;
                float min_x = 1e9f, max_x = -1e9f, min_y = 1e9f, max_y = -1e9f;
                float sum_step = 0.0f, dx, dy, box_diag, net_disp;
                qboolean is_box_trapped = false;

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

                if (is_box_trapped)
                {
                    /* Confirmed box-trap / wall-oscillation! Break out BEFORE 3.0s & blacklist offending goal! */
                    int goal_node;
                    b->stuck_seconds += 0.20f;
                    b->total_stuck_recoveries++;
                    if (b->path_len > 0 && b->path_idx < b->path_len)
                    {
                        int bad_node = b->path[b->path_idx];
                        if (b->cur_node >= 0)
                            JB_NavRecordEdgeResult(b->cur_node, bad_node, false);
                        if (!(ent->waterlevel >= 1 && jb_nav.nodes && bad_node >= 0 &&
                              bad_node < jb_nav.num_nodes && jb_nav.nodes[bad_node].type == JB_NODE_LADDER))
                            JB_NavAddTaboo(b, bad_node, 24.0f);
                    }
                    goal_node = JB_NavFindNearestNode(b->goal_pos, 220.0f, true, b->goal_ent);
                    /* NEVER blacklist own team's safe deposit or vertical pad/elevator cash-drop pits (team_embm_b10);
                     * on flat nav-less maps allow blacklisting JB_GOAL_BM_CASH_DROP so stuck bots try fresh routes! */
                    if (b->goal_type != JB_GOAL_BM_DEPOSIT &&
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
                    jb_pick_escape_heading(ent, b, wish_yaw, 1.05f, false);
                    JB_NavResetBoxTrap(b, ent->s.origin);
                    VectorCopy(ent->s.origin, b->stuck_ref_pos);
                    b->stuck_ref_time = level.time;
                    b->stuck_accum = 0.0f;
                    b->stuck_stage = 0;
                    return;
                }
            }
        }
    }
    else
    {
        JB_NavResetBoxTrap(b, ent->s.origin);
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

    /* Never count active visible-enemy combat dueling as wall-stuck! */
    if (b->enemy && b->enemy_lost_time <= 0.0f)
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
            b->stuck_stage = 3;
            b->total_stuck_recoveries++;
            if (b->path_len > 0 && b->path_idx < b->path_len)
            {
                int bad_node = b->path[b->path_idx];
                if (b->cur_node >= 0)
                    JB_NavRecordEdgeResult(b->cur_node, bad_node, false);
                if (!(ent->waterlevel >= 1 && jb_nav.nodes && bad_node >= 0 &&
                      bad_node < jb_nav.num_nodes && jb_nav.nodes[bad_node].type == JB_NODE_LADDER))
                    JB_NavAddTaboo(b, bad_node, 28.0f);
            }
            goal_node = JB_NavFindNearestNode(b->goal_pos, 220.0f, true, b->goal_ent);
            if (b->goal_type != JB_GOAL_BM_DEPOSIT &&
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
                if (!(ent->waterlevel >= 1 && jb_nav.nodes && bad_node >= 0 &&
                      bad_node < jb_nav.num_nodes && jb_nav.nodes[bad_node].type == JB_NODE_LADDER))
                    JB_NavAddTaboo(b, bad_node, 20.0f);
            }
            if ((b->path_len == 0 || jb_dist2d(ent->s.origin, b->goal_pos) < 260.0f) &&
                b->goal_type != JB_GOAL_BM_DEPOSIT &&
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

void JB_NavSteer(edict_t *bot_ent, jb_bot_t *b, float dt, vec3_t desired_pos, qboolean has_target, usercmd_t *ucmd, vec3_t wish_move_out)
{
    static const float feeler_offsets[9] = { 0.0f, -25.0f, 25.0f, -55.0f, 55.0f, -90.0f, 90.0f, -125.0f, 125.0f };
    vec3_t to_target, wish_dir, ladder_dir;
    float desired_yaw, best_yaw, best_score = -9999.0f;
    float base_speed;
    qboolean want_jump = false;
    qboolean force_ledge_jump = false;
    qboolean approach_takeoff = false;
    qboolean center_ok = true;
    qboolean on_ladder;
    qboolean approaching_ladder = false;
    qboolean just_left_ladder = false;
    qboolean escaping = (b->escape_until > level.time && VectorLength(b->escape_dir) > 0.1f);
    int i;

    VectorClear(wish_dir);
    VectorClear(ladder_dir);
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
    on_ladder = jb_is_on_ladder_ex(bot_ent, ladder_dir);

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
    if (!escaping && !b->air_jumping && !on_ladder && bot_ent->groundentity && jb_nav.nodes &&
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
        if (jb_probe_dir(bot_ent, esc_yaw, 52.0f, NULL, NULL) < 0.25f)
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
                qboolean haz = false;
                float f = jb_probe_dir(bot_ent, y, 240.0f, NULL, &haz);
                float turn_pen = fabsf(JB_AngleDiff(y, cur_heading)) / 180.0f;
                /* Strong forward-momentum preference + gentle compass bias ONLY on genuinely open corridors (>=180u)! */
                float sc = f * 1.55f - turn_pen * 0.50f + crandom() * 0.12f;
                if (has_compass && f >= 0.75f)
                    sc += cosf(JB_AngleDiff(y, compass_yaw) * (JB_PI / 180.0f)) * 0.26f;
                if (haz) sc -= 2.0f;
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
     * Prevents grounded bots brushing past a wall ladder (e.g. green_river N381 at z=24) from latching nose-first! */
    if (on_ladder)
    {
        qboolean want_ladder = (bot_ent->waterlevel >= 1 || !bot_ent->groundentity) ? true : false;
        if (!want_ladder && has_target && fabsf(desired_pos[2] - bot_ent->s.origin[2]) > 28.0f)
            want_ladder = true;
        if (!want_ladder && jb_nav.nodes && b->path_len > 0 && b->path_idx < b->path_len)
        {
            int wn = b->path[b->path_idx];
            if (wn >= 0 && wn < jb_nav.num_nodes && jb_nav.nodes[wn].type == JB_NODE_LADDER)
                want_ladder = true;
        }
        if (!want_ladder)
            on_ladder = false;
    }

    if (on_ladder)
    {
        vec3_t climb_dir;
        qboolean in_water_lad = (bot_ent->waterlevel >= 1) ? true : false;
        /* NEVER descend while submerged/wading in canal water — always climb straight out! */
        qboolean descending = (!in_water_lad && has_target && desired_pos[2] < bot_ent->s.origin[2] - 24.0f) ? true : false;
        qboolean has_higher_wp = (jb_nav.nodes && b->path_len > 0 && b->path_idx + 1 < b->path_len &&
                                  b->path[b->path_idx + 1] >= 0 && b->path[b->path_idx + 1] < jb_nav.num_nodes &&
                                  jb_nav.nodes[b->path[b->path_idx + 1]].origin[2] > desired_pos[2] + 32.0f) ? true : false;
        qboolean near_top = (!descending && !has_higher_wp && has_target &&
                             desired_pos[2] >= bot_ent->s.origin[2] - 12.0f &&
                             (desired_pos[2] - bot_ent->s.origin[2]) < 44.0f &&
                             VectorLength(wish_dir) > 0.1f) ? true : false;
        float lad_stall_lim = in_water_lad ? 0.70f : 0.85f;
        /* Reset ladder stall timer ONLY on monotonic directional vertical climb progress (never on
         * up/down oscillation bobbing at a ladder top/edge, e.g. team_stack (406,378,269)!) */
        if (!descending
                ? (bot_ent->s.origin[2] > b->stuck_ref_pos[2] + (in_water_lad ? 8.0f : 14.0f))
                : (bot_ent->s.origin[2] < b->stuck_ref_pos[2] - 14.0f))
        {
            VectorCopy(bot_ent->s.origin, b->stuck_ref_pos);
            b->stuck_ref_time = level.time;
            b->stuck_accum = 0.0f;
            b->stuck_stage = 0;
            JB_NavResetBoxTrap(b, bot_ent->s.origin);
        }
        else if (b->stuck_ref_time > 0.0f && (level.time - b->stuck_ref_time) > lad_stall_lim)
        {
            float ly = (VectorLength(ladder_dir) > 0.1f) ? vectoyaw(ladder_dir) : b->cur_angles[YAW];
            b->stuck_stage++;
            b->total_stuck_recoveries++;
            if (in_water_lad && b->stuck_stage == 1 && VectorLength(ladder_dir) > 0.1f)
            {
                /* Grazing edge of canal ladder: slide TANGENTIALLY parallel to wall toward ladder center
                 * (+ slight off-wall pullback) instead of pushing nose-first back into the concrete wall! */
                vec3_t tang;
                float tsign = 1.0f;
                VectorSet(tang, -ladder_dir[1], ladder_dir[0], 0.0f);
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

        if (on_ladder)
        {
            b->ladder_time = level.time;
            ucmd->upmove = descending ? -260 : 400;
            if (VectorLength(ladder_dir) > 0.1f)
            {
                VectorCopy(ladder_dir, climb_dir);
                if (VectorLength(wish_dir) > 0.1f && (near_top || in_water_lad))
                {
                    /* Stay firmly square into ladder rungs while climbing out of water (0.85),
                     * and blend toward dry-bank wish_dir when vaulting over the top lip (0.55)! */
                    float w_lad = near_top ? 0.55f : 0.85f;
                    float w_wish = 1.0f - w_lad;
                    climb_dir[0] = ladder_dir[0] * w_lad + wish_dir[0] * w_wish;
                    climb_dir[1] = ladder_dir[1] * w_lad + wish_dir[1] * w_wish;
                    climb_dir[2] = 0.0f;
                    if (VectorLength(climb_dir) > 0.05f)
                        VectorNormalize(climb_dir);
                    else
                        VectorCopy(ladder_dir, climb_dir);
                }
            }
            else
            {
                VectorCopy(wish_dir, climb_dir);
            }
            VectorCopy(climb_dir, wish_move_out);
            /* Full-power drive into ladder rungs so PM_LadderMove / PM_WaterMove climbs out cleanly! */
            jb_project_wish_to_ucmd(b, climb_dir, (near_top || in_water_lad) ? 360.0f : 310.0f, ucmd);
            /* Kingpin PM_CheckSpecialMovement requires cmd->angles[YAW] (flatforward 1u trace!) to face
             * the ladder rungs to set pml.ladder=true — align yaw squarely into rungs whenever not
             * actively shooting a live visible enemy (including remembered enemy_lost_time > 0)! */
            if (in_water_lad)
            {
                b->ideal_angles[YAW] = (VectorLength(ladder_dir) > 0.1f)
                                       ? JB_AngleMod(vectoyaw(ladder_dir)) : desired_yaw;
                b->ideal_angles[PITCH] = -16.0f;
                b->gaze_mode = JB_GAZE_ALERT;
            }
            else if (!b->enemy || b->enemy_lost_time > 0.0f)
            {
                b->ideal_angles[YAW] = (VectorLength(climb_dir) > 0.1f)
                                       ? JB_AngleMod(vectoyaw(climb_dir)) : desired_yaw;
                b->ideal_angles[PITCH] = descending ? 16.0f : -16.0f;
                b->gaze_mode = JB_GAZE_ALERT;
            }
            return;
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
            if (!approaching_ladder && bot_ent->waterlevel >= 1 && d2_lad < 120.0f)
            {
                float dz_w = desired_pos[2] - bot_ent->s.origin[2];
                if (dz_w > 16.0f && dz_w <= 64.0f)
                {
                    /* ONLY disable feelers for an actual low jumpable dock/barge lip — NEVER when facing
                     * a sheer concrete canal seawall (e.g. team_green_river East wall x=88)! */
                    vec3_t lip_s, lip_e, ldir;
                    trace_t tr_lip;
                    VectorSubtract(desired_pos, bot_ent->s.origin, ldir);
                    ldir[2] = 0.0f;
                    if (VectorLength(ldir) > 4.0f)
                    {
                        VectorNormalize(ldir);
                        VectorSet(lip_s, bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] + 58.0f);
                        VectorMA(lip_s, 64.0f, ldir, lip_e);
                        tr_lip = gi.trace(lip_s, tv(-12.0f, -12.0f, 0.0f), tv(12.0f, 12.0f, 12.0f), lip_e, bot_ent, MASK_SOLID);
                        if (!tr_lip.startsolid && tr_lip.fraction >= 0.85f)
                            approaching_ladder = true; /* Verified jumpable barge/dock lip */
                    }
                }
            }
            if (b->ladder_time > 0.0f && (level.time - b->ladder_time) < 0.40f &&
                desired_pos[2] >= bot_ent->s.origin[2] - 16.0f)
            {
                just_left_ladder = true; /* Keep driving forward & up over the top lip onto the dry bank! */
            }
        }

        if (near_takeoff || approaching_ladder || just_left_ladder)
        {
            run_feelers = false;
            if (approaching_ladder || just_left_ladder)
                center_ok = false;
        }
        else if (near_safe)
        {
            qboolean step0 = false, haz0 = false;
            float frac0 = jb_probe_dir_ex(bot_ent, desired_yaw, 88.0f, &step0, &haz0, NULL);
            if (step0 && !haz0)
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
            qboolean step0 = false, haz0 = false;
            float frac0 = jb_probe_dir_ex(bot_ent, desired_yaw, 96.0f, &step0, &haz0, hit_n0);
            float pref_side = (level.time < b->feeler_side_until) ? b->last_feeler_side : 0.0f;
            qboolean client_ahead = false;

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

            for (i = 0; i < 9; i++)
            {
                float y = JB_AngleMod(desired_yaw + feeler_offsets[i]);
                qboolean step_ok = false, haz = false;
                float frac = (i == 0) ? frac0 : jb_probe_dir(bot_ent, y, 96.0f, &step_ok, &haz);
                float align = cosf(feeler_offsets[i] * (JB_PI / 180.0f));
                float sc = frac * 1.48f + align * 0.68f;
                if (i == 0)
                {
                    step_ok = step0;
                    haz = haz0;
                }

                if (haz)
                    sc -= 2.5f;
                if (i == 0 && frac > 0.78f && !haz)
                    sc += 0.42f; /* Strong bias to keep straight when clear -> zero zigzagging! */
                /* Pass-side commitment hysteresis prevents alternating left/right around pillars/crates/teammates */
                if (i > 0 && pref_side != 0.0f)
                {
                    float side_s = (feeler_offsets[i] > 0.0f) ? 1.0f : -1.0f;
                    if (side_s == pref_side)
                        sc += client_ahead ? ((frac0 < 0.45f) ? 0.65f : 0.40f) : 0.22f;
                }
                if (i == 0 && step_ok && !haz && !escaping && b->stuck_accum < 0.65f)
                {
                    want_jump = true;
                    force_ledge_jump = true;
                    sc += 1.25f; /* Commit straight onto jumpable crate/table instead of veering away! */
                }
                if (sc > best_score)
                {
                    best_score = sc;
                    best_yaw = y;
                    best_feeler_idx = i;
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
                    qboolean dhaz = false;
                    float dfrac = jb_probe_dir(bot_ent, dy, 84.0f, NULL, &dhaz);
                    if (!dhaz && dfrac >= 0.88f)
                    {
                        float dalign = cosf(door_offsets[di] * (JB_PI / 180.0f));
                        float dsc = dfrac * 1.56f + dalign * 0.74f + 0.25f;
                        if (dsc > best_score)
                        {
                            best_score = dsc;
                            best_yaw = dy;
                            best_feeler_idx = -1;
                        }
                    }
                }
            }

            /* Wall-normal tangent slide: whenever straight-ahead hits a vertical wall (NOT a jumpable ledge!),
             * evaluate both wall-parallel tangents so bots glide smoothly along walls instead of pinning nose-first! */
            if (frac0 < 0.55f && !step0 && (hit_n0[0] * hit_n0[0] + hit_n0[1] * hit_n0[1]) > 0.16f)
            {
                int side;
                for (side = 0; side < 2; side++)
                {
                    vec3_t tang;
                    float tyaw, tfrac, talign, cur_align, tsc;
                    qboolean thaz = false;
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
                    tfrac = jb_probe_dir(bot_ent, tyaw, 96.0f, NULL, &thaz);
                    talign = cosf(JB_AngleDiff(tyaw, desired_yaw) * (JB_PI / 180.0f));
                    cur_align = cosf(JB_AngleDiff(tyaw, b->cur_angles[YAW]) * (JB_PI / 180.0f));
                    tsc = tfrac * 1.62f + talign * 0.58f + cur_align * 0.22f;
                    if (thaz) tsc -= 2.5f;
                    if (tsc > best_score)
                    {
                        best_score = tsc;
                        best_yaw = tyaw;
                        best_feeler_idx = -2;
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
    if (!escaping && base_speed >= 200.0f && bot_ent->waterlevel == 0)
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
        /* If Stage 1 snagged on a jumpable 20..44u block/crate (e.g. mineycrafta_b1 / team_fucked_2018),
         * hop cleanly up over it instead of sliding laterally into neighboring blocks! */
        qboolean step_esc = false, haz_esc = false;
        if (b->stuck_stage == 1 && bot_ent->groundentity && bot_ent->waterlevel == 0 &&
            jb_probe_dir(bot_ent, desired_yaw, 56.0f, &step_esc, &haz_esc) < 0.70f &&
            step_esc && !haz_esc)
        {
            want_jump = true;
            force_ledge_jump = true;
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

    /* Step back slightly if standing right in front of an outward-opening Kingpin func_door_rotating! */
    if (bot_ent->groundentity && !escaping && VectorLength(wish_dir) > 0.1f)
    {
        vec3_t d_eye, d_end;
        trace_t dtr;
        VectorSet(d_eye, bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] + 18.0f);
        VectorMA(d_eye, 46.0f, wish_dir, d_end);
        dtr = gi.trace(d_eye, vec3_origin, vec3_origin, d_end, bot_ent, MASK_SOLID);
        if (dtr.fraction < 1.0f && dtr.ent && dtr.ent->inuse && dtr.ent->classname &&
            strcmp(dtr.ent->classname, "func_door_rotating") == 0)
        {
            edict_t *dm = (dtr.ent->teammaster && dtr.ent->teammaster->inuse) ? dtr.ent->teammaster : dtr.ent;
            if (dm->moveinfo.state == STATE_UP || dm->moveinfo.state == STATE_DOWN)
            {
                VectorScale(wish_dir, -1.0f, wish_dir);
                base_speed = 160.0f;
                b->stuck_ref_time = level.time;
                b->stuck_accum = 0.0f;
            }
        }
    }

    jb_project_wish_to_ucmd(b, wish_dir, base_speed, ucmd);

    /* Jump / crouch / swim / corridor travel-hop / ladder top-lip vault vertical controls */
    if (just_left_ladder || (approaching_ladder && bot_ent->waterlevel >= 1))
    {
        ucmd->upmove = 320; /* Full-power water-jump onto dock / ladder latch / vault cleanly over top lip */
    }
    else if (bot_ent->waterlevel >= 3)
    {
        ucmd->upmove = 280; /* Clean fast surface swim when fully submerged so bots never drown */
    }
    else if (bot_ent->waterlevel >= 2 ||
             (bot_ent->waterlevel >= 1 && has_target && desired_pos[2] > bot_ent->s.origin[2] + 8.0f))
    {
        ucmd->upmove = 240; /* Smooth open-river surface swim without bobbing into overheads */
    }
    else if (b->crouch_until > level.time || b->crouch_tap_until > level.time)
    {
        ucmd->upmove = -200;
    }
    else if (want_jump && JB_BehavEnabled(JB_BEHAV_JUMPPADS) && b->jump_cooldown < level.time && bot_ent->groundentity &&
             (force_ledge_jump ? (b->stuck_accum < 0.75f) : (b->stuck_accum < 0.25f)))
    {
        ucmd->upmove = 280;
        b->jump_cooldown = level.time + (force_ledge_jump ? 0.55f : 0.95f);
    }
    else if (JB_BehavEnabled(JB_BEHAV_JUMPPADS) && !b->enemy && b->profile.jump_rate >= 0.14f &&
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
