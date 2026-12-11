/*
 * jb_nav.c -- ReaperBot-inspired exploration, verified trail learning,
 *             soft .nod hinting, persistent .jbk map knowledge, A* routing,
 *             and dt-independent zero-spin feeler steering.
 */

#include "jb_bot.h"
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

#define JB_PI 3.14159265358979323846f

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

static void jb_nav_add_edge_ex(int from, int to, byte move_type, qboolean is_hint, float launch_yaw, float launch_speed)
{
    jb_node_t *n;
    jb_edge_t *e;
    float d, max_d;

    if (!jb_nav.nodes || from < 0 || to < 0 || from == to ||
        from >= jb_nav.num_nodes || to >= jb_nav.num_nodes)
        return;

    d = jb_dist3d(jb_nav.nodes[from].origin, jb_nav.nodes[to].origin);
    max_d = (move_type == JB_EDGE_JUMP || move_type == JB_EDGE_DROP) ? 660.0f : 520.0f;
    if (d < 4.0f || d > max_d)
        return;

    e = jb_nav_find_edge(from, to);
    if (e)
    {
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
        /* Replace worst failing hint edge if available */
        int i, worst = -1;
        for (i = 0; i < n->num_edges; i++)
        {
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
    e->successes = is_hint ? 0 : 1;
    e->failures = 0;
    e->dist = d;
    e->launch_yaw = JB_AngleMod(launch_yaw);
    e->launch_speed = launch_speed;
    if (!is_hint)
        jb_nav.dirty = true;
}

static void jb_nav_add_edge(int from, int to, byte move_type, qboolean is_hint)
{
    jb_nav_add_edge_ex(from, to, move_type, is_hint, 0.0f, 0.0f);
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
        if (e->failures < 1000)
            e->failures++;
        /* Prune dead .nod hint links that repeatedly fail traversal */
        if (e->is_hint && e->failures >= 3)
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
                /* Weight vertical separation higher for grounded nodes so bots don't snap across floors */
                d2 = diff[0] * diff[0] + diff[1] * diff[1] + (diff[2] * diff[2] * (allow_air_only ? 1.0f : 3.0f));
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

        if (kind == JB_ITEM_SAFE_DRAGONS)
        {
            jb_nav.has_safe[1] = true;
            VectorCopy(e->s.origin, jb_nav.safe_pos[1]);
            jb_nav.safe_ent[1] = e;
        }
        else if (kind == JB_ITEM_SAFE_NIKKI)
        {
            jb_nav.has_safe[2] = true;
            VectorCopy(e->s.origin, jb_nav.safe_pos[2]);
            jb_nav.safe_ent[2] = e;
        }

        /* Project ceiling/chute dm_cashspawn down to the walkable floor where cash actually lands! */
        VectorCopy(e->s.origin, item_pos);
        if (kind == JB_ITEM_CASH_SPAWN)
        {
            vec3_t drop_end;
            trace_t dtr;
            VectorCopy(e->s.origin, drop_end);
            drop_end[2] -= 1024.0f;
            dtr = gi.trace(e->s.origin, tv(-8, -8, -8), tv(8, 8, 8), drop_end, e, MASK_SOLID);
            if (dtr.fraction < 1.0f && !dtr.startsolid)
            {
                VectorCopy(dtr.endpos, item_pos);
                item_pos[2] += 24.0f;
            }
        }

        /* Try matching an already persisted item from .jbk */
        for (j = 0; j < jb_nav.num_items; j++)
        {
            if (jb_nav.items[j].kind == kind && jb_dist3d(jb_nav.items[j].origin, item_pos) < 48.0f)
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
            it->nearest_node = JB_NavFindNearestNode(item_pos, 220.0f, true, e);
            if (it->nearest_node < 0)
                it->nearest_node = JB_NavFindNearestNode(item_pos, 220.0f, false, NULL);
            /* Honest discovery: starts undiscovered unless already persisted from prior match!
             * Exception: team safes are known at spawn (just like human HUD/base briefing). */
            it->discovered = (kind == JB_ITEM_SAFE_DRAGONS || kind == JB_ITEM_SAFE_NIKKI) ? 1 : 0;
            it->available = 1;
            strncpy(it->classname, e->classname, sizeof(it->classname) - 1);
            it->ent = e;
        }
        else if (matched >= 0)
        {
            jb_nav.items[matched].ent = e;
            jb_nav.items[matched].available = 1;
            jb_nav.items[matched].next_expected_spawn = 0.0f;
            if (jb_nav.items[matched].nearest_node < 0)
            {
                int nn = JB_NavFindNearestNode(item_pos, 220.0f, true, e);
                if (nn < 0) nn = JB_NavFindNearestNode(item_pos, 220.0f, false, NULL);
                jb_nav.items[matched].nearest_node = nn;
            }
        }
    }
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
    float span_x, span_y, area_k, avg_spread, score;
    int rec_dm, rec_team;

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
    area_k = (span_x * span_y) / 1000000.0f; /* millions of sq units */

    /* Combine playable footprint, spawn spread, and spawn density cleanly */
    score = sqrtf(area_k > 0.1f ? area_k : 0.1f) * 1.65f + (avg_spread / 560.0f) + (n_spawns * 0.11f);

    /* Typical Kingpin ranges:
     * Tiny 1v1/duel map (1v1_01_01 / kpdm1): score ~3.2 -> 4-5 DM, 2v2 BM
     * Medium pub map (kpdm2 / team_stack):   score ~6.2 -> 7-8 DM, 3v3-4v4 BM
     * Large BM map (team_2estate / kpdm5):   score ~9.0 -> 10-12 DM, 5v5-6v6 BM
     */
    rec_dm = (int)(score + 1.4f);
    if (rec_dm < 4) rec_dm = 4;
    if (rec_dm > 12) rec_dm = 12;

    rec_team = (int)((score + 0.8f) * 0.5f);
    if (rec_team < 2) rec_team = 2;
    if (rec_team > 6) rec_team = 6;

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
    unsigned short  successes;
    unsigned short  failures;
    unsigned short  pad;
    float           dist;
    float           launch_yaw;
    float           launch_speed;
} jbk_edge_v2_t;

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
            jbk_edge_v2_t de;
            const jb_edge_t *src = &jb_nav.nodes[i].edges[j];
            memset(&de, 0, sizeof(de));
            de.to = src->to;
            de.move_type = src->move_type;
            de.is_hint = src->is_hint;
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

    fclose(f);
    jb_nav.dirty = false;
    jb_nav.last_save_time = level.time;
    gi.dprintf("Joybots: saved map knowledge v%d %s (%d nodes, %d edges, %d fixtures)\n",
               JB_JBK_VERSION, path, jb_nav.num_nodes, total_edges, jb_nav.num_items);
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
            jbk_edge_v2_t de;
            if (fread(&de, sizeof(de), 1, f) != 1)
                break;
            if (kept < JB_MAX_EDGES && de.to >= 0 && de.to < hdr.num_nodes && de.to != i)
            {
                jb_edge_t *dst = &jb_nav.nodes[i].edges[kept++];
                dst->to = de.to;
                dst->move_type = de.move_type;
                dst->is_hint = de.is_hint;
                dst->successes = de.successes;
                dst->failures = de.failures;
                dst->dist = de.dist;
                dst->launch_yaw = de.launch_yaw;
                dst->launch_speed = de.launch_speed;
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
        jb_nav.items[i].nearest_node = (di.nearest_node >= 0 && di.nearest_node < jb_nav.num_nodes) ? di.nearest_node : -1;
        jb_nav.items[i].respawn_interval = di.respawn_interval;
        strncpy(jb_nav.items[i].classname, di.classname, sizeof(jb_nav.items[i].classname) - 1);
    }

    fclose(f);
    jb_grid_rebuild();
    gi.dprintf("Joybots: loaded persistent knowledge v%d %s (%d nodes, cap=%d, %d fixtures)\n",
               JB_JBK_VERSION, path, jb_nav.num_nodes, jb_nav.cap_nodes, jb_nav.num_items);
    return true;
}

/* =========================================================================
 * Optional Soft .nod Hint Loader (ACEBot v4 read-only guideline)
 * ========================================================================= */
typedef struct {
    vec3_t  origin;
    short   type;
} jb_ace_node_t;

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

                /* Reject impossible vertical jumps & wall-clipping .nod hint edges,
                 * while allowing clean stairs/ramps/step-ups (trace at upper head clearance!) */
                if (etype != JB_EDGE_LADDER && dz > 56.0f)
                    continue;
                if (etype != JB_EDGE_LADDER)
                {
                    float top_z = (a[2] > b[2] ? a[2] : b[2]) + 36.0f;
                    vec3_t a_hi, b_hi;
                    VectorSet(a_hi, a[0], a[1], top_z);
                    VectorSet(b_hi, b[0], b[1], top_z);
                    /* Check vertical headroom at lower node + horizontal clearance across stair/step */
                    a[2] += 24.0f;
                    tr = gi.trace(a, vec3_origin, vec3_origin, a_hi, NULL, MASK_SOLID);
                    if (tr.fraction < 1.0f)
                        continue;
                    tr = gi.trace(a_hi, vec3_origin, vec3_origin, b_hi, NULL, MASK_SOLID);
                    if (tr.fraction < 1.0f)
                        continue;
                }

                jb_nav_add_edge(remap[i], remap[j], etype, true);
                imported_edges++;
            }
        }
    }

    free(ace_nodes);
    free(remap);
    free(row);
    fclose(f);

    gi.dprintf("Joybots: imported %s as soft guideline (+%d hint nodes, %d hint links)\n",
               path, imported_nodes, imported_edges);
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
        jb_trails[i].last_node = -1;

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

    /* Seed initial verified anchor nodes at spawn points & safes so day-0 exploration starts cleanly */
    if (jb_nav.num_nodes == 0)
    {
        for (i = 1; i < globals.num_edicts && jb_nav.num_nodes < 64; i++)
        {
            edict_t *e = &g_edicts[i];
            if (!e->inuse || !e->classname)
                continue;
            if (strncmp(e->classname, "info_player_", 12) == 0)
            {
                if (JB_NavFindNearestNode(e->s.origin, 80.0f, false, NULL) < 0)
                    jb_nav_add_node(e->s.origin, JB_NODE_WALK, JB_NF_VERIFIED);
            }
        }
    }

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
static qboolean jb_is_on_ladder(edict_t *ent)
{
    vec3_t fwd, end;
    trace_t tr;
    AngleVectors(ent->s.angles, fwd, NULL, NULL);
    fwd[2] = 0.0f;
    VectorNormalize(fwd);
    VectorMA(ent->s.origin, 22.0f, fwd, end);
    tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, CONTENTS_LADDER);
    return (tr.fraction < 1.0f && (tr.contents & CONTENTS_LADDER)) ? true : false;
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
    float d, dz;
    byte etype;

    if (!jb_nav.nodes || from_node < 0 || to_node < 0 || from_node == to_node)
        return;
    d = jb_dist3d(jb_nav.nodes[from_node].origin, jb_nav.nodes[to_node].origin);
    if (d > 420.0f)
        return;
    dz = jb_nav.nodes[to_node].origin[2] - jb_nav.nodes[from_node].origin[2];
    /* Ground-walked transitions (including climbing stairs/ramps!) NEVER emit JB_EDGE_JUMP! */
    if (dz < -56.0f) etype = JB_EDGE_DROP;
    else if (fabsf(dz) > 10.0f) etype = JB_EDGE_STEP;
    else etype = JB_EDGE_WALK;

    jb_nav_add_edge(from_node, to_node, etype, false);
    if (etype == JB_EDGE_WALK || etype == JB_EDGE_STEP)
    {
        vec3_t a, b;
        trace_t rtr;
        VectorCopy(jb_nav.nodes[to_node].origin, a); a[2] += 18.0f;
        VectorCopy(jb_nav.nodes[from_node].origin, b); b[2] += 18.0f;
        rtr = gi.trace(a, vec3_origin, vec3_origin, b, ent, MASK_SOLID);
        if (rtr.fraction == 1.0f && (fabsf(dz) <= 22.0f || (dz > 0.0f && dz <= 112.0f) ||
            jb_can_walk_stairs_between(jb_nav.nodes[to_node].origin, jb_nav.nodes[from_node].origin, ent)))
            jb_nav_add_edge(to_node, from_node, etype, false);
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
     * --------------------------------------------------------------------- */
    if (tr->was_on_ground && !on_ground && !on_ladder && ent->waterlevel == 0)
    {
        vec3_t v2d;
        float spd;

        tr->in_air_arc = true;
        tr->air_was_jump = (ent->velocity[2] > 105.0f) ? true : false;
        tr->takeoff_time = level.time;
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
     *    conditional JB_NODE_AIR bend waypoint (ONLY if MASK_SOLID blocks chord!),
     *    and landing node with verified launch yaw/speed!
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
            vec3_t a_chk, b_chk, mid, mid_dn;
            trace_t tr_ray, tr_hull, tr_gap;
            qboolean chord_blocked, has_gap, is_corner_wrap, is_real_jump, is_real_drop;
            int best_s = -1, k;
            float best_score = 0.0f, best_perp3d = 0.0f;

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
                    best_perp3d = perp3d;
                    best_s = k;
                }
            }

            is_corner_wrap = (chord_blocked && best_s >= 0 && d2d >= 56.0f && best_perp3d >= 18.0f) ? true : false;
            /* Never record JB_EDGE_JUMP for a hop up walkable stairs (16-18u risers)! */
            if (tr->air_was_jump && !has_gap && !is_corner_wrap &&
                jb_can_walk_stairs_between(a, b, ent))
            {
                is_real_jump = false;
            }
            else
            {
                is_real_jump = (tr->air_was_jump && (dz > 18.0f || has_gap || is_corner_wrap || d2d >= 130.0f)) ? true : false;
            }
            is_real_drop = (!tr->air_was_jump && (dz < -48.0f || is_corner_wrap)) ? true : false;

            if (is_real_jump || is_real_drop)
            {
                int takeoff_node, landing_node;
                byte etype = is_real_jump ? JB_EDGE_JUMP : JB_EDGE_DROP;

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

                if (takeoff_node >= 0 && landing_node >= 0 && takeoff_node != landing_node)
                {
                    if (is_corner_wrap)
                    {
                        /* Conditional mid-air bend node ONLY when MASK_SOLID blocks straight chord! */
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
        tr->num_air_samples = 0;
        tr->air_was_jump = false;
    }

    /* Always refresh exact grounded lip position every tick while on ground */
    if (on_ground)
    {
        VectorCopy(ent->s.origin, tr->last_ground_pos);
        VectorCopy(ent->velocity, tr->last_ground_vel);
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
    if (near_node < 0)
    {
        near_node = jb_nav_add_node(pos, ntype, JB_NF_VERIFIED);
    }
    else
    {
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
        if (d > 1150.0f)
            continue;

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

        /* Ensure a node sits close to discovered fixtures with clear LOS so A* routes on the right floor */
        if (it->nearest_node < 0 || it->nearest_node >= jb_nav.num_nodes)
        {
            int nid = JB_NavFindNearestNode(it->origin, 180.0f, true, it->ent);
            if (nid < 0 && d < 180.0f)
                nid = jb_nav_add_node(it->origin, JB_NODE_ITEM, JB_NF_VERIFIED);
            if (nid < 0)
                nid = JB_NavFindNearestNode(it->origin, 180.0f, false, NULL);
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
    float best_h = 1e9f;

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
    astar_g[start_node] = 0.0f;
    astar_f[start_node] = jb_dist3d(jb_nav.nodes[start_node].origin, jb_nav.nodes[goal_node].origin);
    astar_parent[start_node] = -1;
    astar_state[start_node] = 1;
    heap_push(&hsize, start_node);
    best_h = astar_f[start_node];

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

            cost = e->dist > 16.0f ? e->dist : 16.0f;
            if (e->is_hint)
                cost *= 1.65f; /* Prefer verified walked trails over .nod hints */
            if (e->failures > 0)
                cost *= (1.0f + e->failures * 1.25f);
            if (e->move_type == JB_EDGE_JUMP)
                cost *= 1.15f;
            if (e->move_type == JB_EDGE_LADDER)
                cost *= 1.35f;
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
 * ReaperBot Frontier Exploration Node Picker
 * ========================================================================= */
int JB_NavPickExplorationNode(edict_t *bot_ent, jb_bot_t *b)
{
    int i, best = -1;
    float best_score = -1e9f;

    if (!jb_nav.nodes || jb_nav.num_nodes <= 1)
        return -1;

    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        jb_node_t *n = &jb_nav.nodes[i];
        float d;
        float age, score;

        if (n->type == JB_NODE_AIR)
            continue;
        d = jb_dist3d(bot_ent->s.origin, n->origin);

        if (d < 160.0f || d > 2200.0f)
            continue;
        if (JB_NavIsTaboo(b, i))
            continue;

        age = level.time - n->last_visit;
        if (age > 60.0f) age = 60.0f;

        /* Frontier bonus: nodes with fewer outgoing edges or fewer visits are unexplored edges of the map */
        score = age * 2.2f - (float)n->visits * 4.5f;
        if (n->num_edges <= 2)
            score += 45.0f;
        if (!(n->flags & JB_NF_VERIFIED))
            score += 20.0f; /* Encourage exploring unverified .nod hint areas to verify or prune them */
        /* Sweet spot distance: far enough to roam, close enough to reach quickly */
        score -= fabsf(d - 650.0f) * 0.04f;
        score += (crandom() * 14.0f);

        if (score > best_score)
        {
            best_score = score;
            best = i;
        }
    }
    return best;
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
        if (cont & (CONTENTS_LAVA | CONTENTS_SLIME))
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

    for (k = 0; k < 8; k++)
    {
        float offset = (float)k * 45.0f;
        float y = JB_AngleMod(blocked_yaw + offset);
        qboolean haz = false;
        float frac = jb_probe_dir(ent, y, 160.0f, NULL, &haz);
        float ang_away = fabsf(JB_AngleDiff(y, blocked_yaw));
        float sc = frac * 1.6f;

        if (haz) sc -= 2.5f;
        /* Strongly reject the blocked forward cone */
        if (ang_away < 50.0f) sc -= 1.25f;
        if (prefer_side && ang_away >= 65.0f && ang_away <= 125.0f)
            sc += 0.35f;
        else if (!prefer_side && ang_away >= 110.0f)
            sc += 0.30f; /* Back-out escape prefers open retreat angles */
        sc += crandom() * 0.10f;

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

    if (!trying_to_move || ent->deadflag)
    {
        VectorCopy(ent->s.origin, b->stuck_ref_pos);
        b->stuck_ref_time = level.time;
        b->stuck_accum = 0.0f;
        b->stuck_stage = 0;
        return;
    }

    if (b->stuck_ref_time <= 0.0f)
    {
        VectorCopy(ent->s.origin, b->stuck_ref_pos);
        b->stuck_ref_time = level.time;
        return;
    }

    /* Reset stuck ONLY on real 2D horizontal movement (or real ladder climbing).
     * NEVER reset on jump Z height — otherwise hopping in place hides stuck state forever! */
    moved = jb_dist2d(ent->s.origin, b->stuck_ref_pos);
    if (moved > 36.0f || (on_ladder && fabsf(ent->s.origin[2] - b->stuck_ref_pos[2]) > 32.0f))
    {
        VectorCopy(ent->s.origin, b->stuck_ref_pos);
        b->stuck_ref_time = level.time;
        b->stuck_accum = 0.0f;
        b->stuck_stage = 0;
        b->yaw_reversal_accum = 0.0f;
        return;
    }

    if (elapsed >= 0.25f)
    {
        b->stuck_accum += dt;
        if (b->stuck_accum >= 1.25f && b->stuck_stage < 3)
        {
            /* Stage 3: crouch-duck + back-out escape, taboo goal, force fresh exploration */
            int goal_node;
            b->stuck_stage = 3;
            b->total_stuck_recoveries++;
            if (b->path_len > 0 && b->path_idx < b->path_len)
            {
                int bad_node = b->path[b->path_idx];
                if (b->cur_node >= 0)
                    JB_NavRecordEdgeResult(b->cur_node, bad_node, false);
                JB_NavAddTaboo(b, bad_node, 24.0f);
            }
            goal_node = JB_NavFindNearestNode(b->goal_pos, 220.0f, false, NULL);
            if (goal_node >= 0)
                JB_NavAddTaboo(b, goal_node, 24.0f);

            b->path_len = 0;
            b->path_idx = 0;
            b->goal_lock_until = 0.0f;
            b->next_goal_time = 0.0f;
            b->explore_lock_until = 0.0f;
            b->crouch_until = level.time + 0.55f;
            jb_pick_escape_heading(ent, b, wish_yaw, 1.15f, false);

            VectorCopy(ent->s.origin, b->stuck_ref_pos);
            b->stuck_ref_time = level.time;
            b->stuck_accum = 0.0f;
            b->stuck_stage = 0;
        }
        else if (b->stuck_accum >= 0.65f && b->stuck_stage < 2)
        {
            /* Stage 2: fail current edge, taboo waypoint, pick clearest open back-out ray (ZERO hopping!) */
            b->stuck_stage = 2;
            b->total_stuck_recoveries++;
            if (b->path_len > 0 && b->path_idx < b->path_len)
            {
                int bad_node = b->path[b->path_idx];
                if (b->cur_node >= 0)
                    JB_NavRecordEdgeResult(b->cur_node, bad_node, false);
                JB_NavAddTaboo(b, bad_node, 16.0f);
            }
            b->path_len = 0;
            b->path_idx = 0;
            b->goal_lock_until = 0.0f;
            b->next_path_time = 0.0f;
            jb_pick_escape_heading(ent, b, wish_yaw, 0.90f, false);
        }
        else if (b->stuck_accum >= 0.25f && b->stuck_stage < 1)
        {
            /* Stage 1: peel cleanly off wall/doorframe/corner via lateral slide (ZERO hopping in place!) */
            b->stuck_stage = 1;
            jb_pick_escape_heading(ent, b, wish_yaw, 0.45f, true);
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
    vec3_t to_target, wish_dir;
    float desired_yaw, best_yaw, best_score = -9999.0f;
    float base_speed;
    qboolean want_jump = false;
    qboolean force_ledge_jump = false;
    qboolean approach_takeoff = false;
    qboolean on_ladder = jb_is_on_ladder(bot_ent);
    qboolean escaping = (b->escape_until > level.time && VectorLength(b->escape_dir) > 0.1f);
    int i;

    VectorClear(wish_dir);

    /* ---------------------------------------------------------------------
     * 0. Active JB_EDGE_JUMP lifecycle: landing completion + Q2 air-control
     * --------------------------------------------------------------------- */
    if (b->air_jumping)
    {
        if (on_ladder || bot_ent->waterlevel >= 2 || (level.time - b->jump_start_time) > 3.2f)
        {
            b->air_jumping = false;
        }
        else if (bot_ent->groundentity && (level.time - b->jump_start_time) > 0.12f)
        {
            /* Landed cleanly — credit verified jump edge if we reached the landing zone */
            if (jb_nav.nodes && b->jump_land_node >= 0 && b->jump_land_node < jb_nav.num_nodes &&
                jb_dist3d(bot_ent->s.origin, jb_nav.nodes[b->jump_land_node].origin) < 115.0f)
            {
                JB_NavRecordEdgeResult(b->jump_from_node, b->jump_to_node, true);
                if (b->jump_to_node != b->jump_land_node)
                    JB_NavRecordEdgeResult(b->jump_to_node, b->jump_land_node, true);
            }
            b->air_jumping = false;
        }
    }

    /* Mid-air Quake 2 / Kingpin air-control steering through JB_NODE_AIR -> landing */
    if (!bot_ent->groundentity && !on_ladder && bot_ent->waterlevel < 2 && jb_nav.nodes &&
        (b->air_jumping || (b->path_len > 0 && b->path_idx < b->path_len &&
                            b->path[b->path_idx] >= 0 && b->path[b->path_idx] < jb_nav.num_nodes &&
                            jb_nav.nodes[b->path[b->path_idx]].type == JB_NODE_AIR)))
    {
        vec3_t air_target, vel2d, air_ang;
        float target_yaw, vel_yaw, turn_err, air_wish_yaw, spd2d;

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

        /* Quake 2 / Kingpin PM_AirAccelerate clamps wishspd to 30u/s: pressing ~perpendicular
         * to current velocity toward the turn side maximizes lateral curve around corners! */
        if (spd2d > 75.0f)
        {
            vel_yaw = JB_AngleMod(vectoyaw(vel2d));
            turn_err = JB_AngleDiff(target_yaw, vel_yaw);
            if (fabsf(turn_err) > 5.0f)
            {
                float offset = turn_err * 2.2f;
                if (offset > 92.0f)  offset = 92.0f;
                if (offset < -92.0f) offset = -92.0f;
                air_wish_yaw = JB_AngleMod(vel_yaw + offset);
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

        /* Smoothly look into the air-strafe turn when not aiming at an enemy */
        if (!b->enemy)
        {
            b->ideal_angles[YAW] = target_yaw;
            b->ideal_angles[PITCH] = 0.0f;
        }

        jb_project_wish_to_ucmd(b, wish_dir, 380.0f, ucmd);
        ucmd->upmove = 0;
        VectorCopy(wish_dir, wish_move_out);
        return;
    }

    /* Detect upcoming or active JB_EDGE_JUMP on path: run up at speed & trigger crisp takeoff at lip! */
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
            if (cand && cand->move_type == JB_EDGE_JUMP)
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
            if (cand && cand->move_type == JB_EDGE_JUMP)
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
            float d_lip = jb_dist2d(bot_ent->s.origin, jb_nav.nodes[n_takeoff].origin);
            float dz_lip = fabsf(bot_ent->s.origin[2] - jb_nav.nodes[n_takeoff].origin[2]);
            float spd2d = sqrtf(bot_ent->velocity[0] * bot_ent->velocity[0] +
                                bot_ent->velocity[1] * bot_ent->velocity[1]);
            float req_spd = je->launch_speed * 0.55f;
            if (req_spd > 185.0f) req_spd = 185.0f;

            if (d_lip < 160.0f && dz_lip < 48.0f)
                approach_takeoff = true;

            if (d_lip <= (at_takeoff_node ? 54.0f : 42.0f) && dz_lip <= 40.0f &&
                (spd2d >= req_spd || d_lip <= 26.0f || je->launch_speed < 90.0f))
            {
                /* Safety belt: never execute a bogus jump edge on walkable stairs or under low overhangs! */
                qboolean skip_stair_jump = false;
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

                if (!skip_stair_jump)
                {
                vec3_t launch_ang, dir_next;
                float lyaw;

                VectorSubtract(jb_nav.nodes[n_next].origin, bot_ent->s.origin, dir_next);
                dir_next[2] = 0.0f;
                if (je->launch_speed > 20.0f)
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
                b->jump_cooldown = level.time + 0.35f;

                b->air_jumping = true;
                b->jump_from_node = n_takeoff;
                b->jump_to_node = n_next;
                b->jump_land_node = n_land;
                b->jump_launch_yaw = lyaw;
                b->jump_launch_speed = je->launch_speed;
                b->jump_start_time = level.time;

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
        /* Pure ReaperBot corridor curiosity steering when no graph target exists yet */
        if (b->explore_lock_until < level.time || VectorLength(b->explore_dir) < 0.1f)
        {
            float best_open = -1.0f;
            float pick_yaw = b->cur_angles[YAW];
            float cur_heading = (VectorLength(b->explore_dir) > 0.1f) ? vectoyaw(b->explore_dir) : b->cur_angles[YAW];
            int k;
            for (k = 0; k < 8; k++)
            {
                float y = JB_AngleMod(cur_heading + k * 45.0f);
                qboolean haz = false;
                float f = jb_probe_dir(bot_ent, y, 240.0f, NULL, &haz);
                float turn_pen = fabsf(JB_AngleDiff(y, cur_heading)) / 180.0f;
                /* Strong forward-momentum preference so bots walk smoothly down corridors instead of dithering */
                float sc = f * 1.4f - turn_pen * 0.55f + crandom() * 0.15f;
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

    /* Check ladder climbing directly */
    if (on_ladder)
    {
        b->ladder_time = level.time;
        if (has_target && desired_pos[2] < bot_ent->s.origin[2] - 24.0f)
            ucmd->upmove = -240;
        else
            ucmd->upmove = 300;
        VectorCopy(wish_dir, wish_move_out);
        /* Drive steadily into ladder so Pmove climbs smoothly without stalling */
        {
            vec3_t fwd, right;
            float fdot;
            AngleVectors(bot_ent->client->v_angle, fwd, right, NULL);
            fwd[2] = 0.0f; VectorNormalize(fwd);
            right[2] = 0.0f; VectorNormalize(right);
            fdot = DotProduct(wish_dir, fwd);
            ucmd->forwardmove = (short)((fdot > 0.2f ? fdot : 0.75f) * 260.0f);
            ucmd->sidemove = (short)(DotProduct(wish_dir, right) * 180.0f);
        }
        if (!b->enemy)
        {
            b->ideal_angles[YAW] = desired_yaw;
            b->ideal_angles[PITCH] = (has_target && desired_pos[2] < bot_ent->s.origin[2] - 24.0f) ? 35.0f : -45.0f;
        }
        return;
    }

    /* Open use-activated Kingpin doors cleanly when approaching them */
    {
        vec3_t fwd, eye_s, eye_e;
        trace_t dtr;
        VectorSet(eye_s, bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] + 18.0f);
        AngleVectors(b->cur_angles, fwd, NULL, NULL);
        VectorMA(eye_s, 56.0f, fwd, eye_e);
        dtr = gi.trace(eye_s, vec3_origin, vec3_origin, eye_e, bot_ent, MASK_SOLID);
        if (dtr.fraction < 1.0f && dtr.ent && dtr.ent->classname &&
            (!strncmp(dtr.ent->classname, "func_door", 9) || !strcmp(dtr.ent->classname, "func_button")))
        {
            ucmd->buttons |= BUTTON_ACTIVATE;
        }
    }

    /* 9-ray context feeler steering + wall-normal tangent sliding around walls, corners, and tables.
     * Special care for elevated Bagman safes (like team_jf's 34u countertops): ALWAYS probe straight
     * ahead for a jumpable table so bots hop cleanly up onto the safe instead of stalling against it! */
    best_yaw = desired_yaw;
    {
        qboolean near_safe = (has_target && !escaping &&
                              (b->goal_type == JB_GOAL_BM_DEPOSIT || b->goal_type == JB_GOAL_BM_RAID_SAFE) &&
                              jb_dist2d(bot_ent->s.origin, desired_pos) < 150.0f &&
                              fabsf(desired_pos[2] - bot_ent->s.origin[2]) < 72.0f);
        qboolean near_takeoff = (has_target && !escaping &&
                                 approach_takeoff && jb_dist2d(bot_ent->s.origin, desired_pos) < 84.0f);
        qboolean run_feelers = true;

        if (near_takeoff)
        {
            run_feelers = false;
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
                    sc += 0.38f; /* Strong bias to keep straight when clear -> zero zigzagging! */
                if (i == 0 && step_ok && !haz && !escaping && b->stuck_accum < 0.65f)
                {
                    want_jump = true;
                    force_ledge_jump = true;
                    sc += 1.20f; /* Commit straight onto jumpable crate/table instead of veering away! */
                }
                if (sc > best_score)
                {
                    best_score = sc;
                    best_yaw = y;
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
                    tang[0] += hit_n0[0] * 0.18f;
                    tang[1] += hit_n0[1] * 0.18f;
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
                    }
                }
            }
        }
    }

    /* Anti-spin yaw oscillation detector: if steering keeps flipping left/right in place, lock heading */
    {
        float delta_steer = JB_AngleDiff(best_yaw, b->cur_angles[YAW]);
        float sign = (delta_steer > 12.0f) ? 1.0f : ((delta_steer < -12.0f) ? -1.0f : 0.0f);
        if (sign != 0.0f && b->last_yaw_sign != 0.0f && sign != b->last_yaw_sign)
        {
            b->yaw_reversal_accum += 1.0f;
            if (b->yaw_reversal_accum >= 4.0f && jb_dist2d(bot_ent->s.origin, b->stuck_ref_pos) < 48.0f)
            {
                vec3_t ea;
                b->total_spin_breaks++;
                VectorSet(ea, 0.0f, best_yaw, 0.0f);
                AngleVectors(ea, b->escape_dir, NULL, NULL);
                b->escape_dir[2] = 0.0f;
                VectorNormalize(b->escape_dir);
                b->escape_until = level.time + 0.9f;
                b->yaw_reversal_accum = 0.0f;
            }
        }
        else
        {
            b->yaw_reversal_accum -= dt * 1.5f;
            if (b->yaw_reversal_accum < 0.0f) b->yaw_reversal_accum = 0.0f;
        }
        if (sign != 0.0f)
            b->last_yaw_sign = sign;
    }

    /* Convert steered yaw to world wish_dir */
    {
        vec3_t sa;
        VectorSet(sa, 0.0f, best_yaw, 0.0f);
        AngleVectors(sa, wish_dir, NULL, NULL);
        wish_dir[2] = 0.0f;
        VectorNormalize(wish_dir);
    }

    /* Update stuck detector & apply zero-hop lateral/back-out recovery
     * (never cancel an active verified jump up onto a crate/safe table!) */
    jb_update_stuck(bot_ent, b, dt, true, on_ladder, desired_yaw);
    if (!force_ledge_jump && b->escape_until > level.time && VectorLength(b->escape_dir) > 0.1f)
    {
        /* Immediately switch wish_dir on the very frame stuck recovery triggers! */
        VectorCopy(b->escape_dir, wish_dir);
        best_yaw = vectoyaw(wish_dir);
        want_jump = false;
    }

    /* If exploring freely and blocked ahead, immediately pick a fresh corridor heading */
    if (!has_target && best_score < 0.55f)
        b->explore_lock_until = 0.0f;

    /* Look along steered travel path when not aiming at an enemy
     * (or briefly verifying a fresh kill during kill_linger_until!) */
    if (!b->enemy && level.time >= b->kill_linger_until)
    {
        b->ideal_angles[YAW] = best_yaw;
        if (has_target)
        {
            float d2d = jb_dist2d(desired_pos, bot_ent->s.origin);
            float dz = desired_pos[2] - bot_ent->s.origin[2];
            if (d2d > 48.0f)
            {
                float p = -atan2f(dz, d2d) * (180.0f / JB_PI);
                if (p > 25.0f) p = 25.0f;
                if (p < -25.0f) p = -25.0f;
                b->ideal_angles[PITCH] = p;
            }
            else
            {
                b->ideal_angles[PITCH] = 0.0f;
            }
        }
        else
        {
            b->ideal_angles[PITCH] = 0.0f;
        }
    }

    /* Decoupled projection onto bot's actual view orientation! */
    base_speed = approach_takeoff ? 380.0f : (320.0f * b->profile.move_pace);
    if (base_speed > 400.0f) base_speed = 400.0f;
    if (base_speed < 240.0f) base_speed = 240.0f;

    jb_project_wish_to_ucmd(b, wish_dir, base_speed, ucmd);

    /* Jump / crouch / swim vertical controls */
    if (bot_ent->waterlevel >= 2)
    {
        ucmd->upmove = 240; /* Swim to surface */
    }
    else if (b->crouch_until > level.time)
    {
        ucmd->upmove = -200;
    }
    else if (want_jump && b->jump_cooldown < level.time && bot_ent->groundentity &&
             (force_ledge_jump ? (b->stuck_accum < 0.75f) : (b->stuck_accum < 0.25f)))
    {
        ucmd->upmove = 280;
        b->jump_cooldown = level.time + (force_ledge_jump ? 0.55f : 0.95f);
    }
    else
    {
        ucmd->upmove = 0;
    }

    VectorCopy(wish_dir, wish_move_out);
}
