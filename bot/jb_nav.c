/*
 * jb_nav.c -- ReaperBot-inspired exploration, verified trail learning,
 *             soft .nod hinting, persistent .jbk map knowledge, A* routing,
 *             and dt-independent zero-spin feeler steering.
 */

#include "jb_bot.h"
#include <math.h>
#include <stdio.h>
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
 * Spatial Grid Hash for O(1) Nearest-Node Lookup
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
    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        int c = jb_grid_cell(jb_nav.nodes[i].origin[0], jb_nav.nodes[i].origin[1]);
        jb_nav.grid_next[i] = jb_nav.grid_head[c];
        jb_nav.grid_head[c] = (short)i;
    }
}

static void jb_grid_insert(int idx)
{
    int c = jb_grid_cell(jb_nav.nodes[idx].origin[0], jb_nav.nodes[idx].origin[1]);
    jb_nav.grid_next[idx] = jb_nav.grid_head[c];
    jb_nav.grid_head[c] = (short)idx;
}

/* =========================================================================
 * Node & Edge Graph Operations
 * ========================================================================= */
static int jb_nav_add_node(vec3_t pos, byte type, byte flags)
{
    jb_node_t *n;
    int idx;

    if (jb_nav.num_nodes >= JB_MAX_NODES)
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
    if (from < 0 || from >= jb_nav.num_nodes || to < 0 || to >= jb_nav.num_nodes)
        return NULL;
    n = &jb_nav.nodes[from];
    for (i = 0; i < n->num_edges; i++)
    {
        if (n->edges[i].to == to)
            return &n->edges[i];
    }
    return NULL;
}

static void jb_nav_add_edge(int from, int to, byte move_type, qboolean is_hint)
{
    jb_node_t *n;
    jb_edge_t *e;
    float d;

    if (from < 0 || to < 0 || from == to || from >= jb_nav.num_nodes || to >= jb_nav.num_nodes)
        return;

    d = jb_dist3d(jb_nav.nodes[from].origin, jb_nav.nodes[to].origin);
    if (d < 4.0f || d > 520.0f)
        return;

    e = jb_nav_find_edge(from, to);
    if (e)
    {
        if (!is_hint)
        {
            e->is_hint = 0;
            e->move_type = move_type;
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

    e->to = (short)to;
    e->move_type = move_type;
    e->is_hint = is_hint ? 1 : 0;
    e->successes = is_hint ? 0 : 1;
    e->failures = 0;
    e->dist = d;
    if (!is_hint)
        jb_nav.dirty = true;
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

int JB_NavFindNearestNode(vec3_t pos, float max_dist, qboolean require_los, edict_t *passent)
{
    int cx, cy, dx, dy;
    float minx = jb_nav.bounds_min[0] - 512.0f;
    float miny = jb_nav.bounds_min[1] - 512.0f;
    float spanx = (jb_nav.bounds_max[0] - jb_nav.bounds_min[0]) + 1024.0f;
    float spany = (jb_nav.bounds_max[1] - jb_nav.bounds_min[1]) + 1024.0f;
    int best = -1;
    float best_d2 = max_dist * max_dist;
    int radius_cells;

    if (jb_nav.num_nodes <= 0)
        return -1;

    if (spanx < 512.0f) spanx = 4096.0f;
    if (spany < 512.0f) spany = 4096.0f;
    cx = (int)(((pos[0] - minx) / spanx) * JB_GRID_DIM);
    cy = (int)(((pos[1] - miny) / spany) * JB_GRID_DIM);
    if (cx < 0) cx = 0; if (cx >= JB_GRID_DIM) cx = JB_GRID_DIM - 1;
    if (cy < 0) cy = 0; if (cy >= JB_GRID_DIM) cy = JB_GRID_DIM - 1;

    radius_cells = (int)(max_dist / (spanx / JB_GRID_DIM)) + 1;
    if (radius_cells > 4) radius_cells = 4;

    for (dy = -radius_cells; dy <= radius_cells; dy++)
    {
        int ny = cy + dy;
        if (ny < 0 || ny >= JB_GRID_DIM) continue;
        for (dx = -radius_cells; dx <= radius_cells; dx++)
        {
            int nx = cx + dx;
            short idx;
            if (nx < 0 || nx >= JB_GRID_DIM) continue;
            for (idx = jb_nav.grid_head[ny * JB_GRID_DIM + nx]; idx >= 0; idx = jb_nav.grid_next[idx])
            {
                vec3_t diff;
                float d2;
                VectorSubtract(jb_nav.nodes[idx].origin, pos, diff);
                /* Weight vertical separation higher so bots don't snap to nodes on another floor */
                d2 = diff[0] * diff[0] + diff[1] * diff[1] + (diff[2] * diff[2] * 3.0f);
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
            it->nearest_node = (short)JB_NavFindNearestNode(item_pos, 220.0f, true, e);
            if (it->nearest_node < 0)
                it->nearest_node = (short)JB_NavFindNearestNode(item_pos, 220.0f, false, NULL);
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
                jb_nav.items[matched].nearest_node = (short)nn;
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
 * Persistent .jbk Binary Save / Load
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
    unsigned short  visits;
    int             num_edges;
    jb_edge_t       edges[JB_MAX_EDGES];
} jbk_node_disk_t;

typedef struct {
    float           origin[3];
    byte            kind;
    byte            team;
    byte            weapon_slot;
    byte            armor_slot;
    byte            discovered;
    short           nearest_node;
    float           respawn_interval;
    char            classname[32];
} jbk_item_disk_t;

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
    int i;

    if (!jb_nav.loaded || !jb_nav.mapname[0] || !jb_save_knowledge || jb_save_knowledge->value <= 0)
        return;
    if (jb_nav.num_nodes <= 0 && jb_nav.num_items <= 0)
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
        jbk_node_disk_t dn;
        VectorCopy(jb_nav.nodes[i].origin, dn.origin);
        dn.type = jb_nav.nodes[i].type;
        dn.flags = jb_nav.nodes[i].flags;
        dn.visits = jb_nav.nodes[i].visits;
        dn.num_edges = jb_nav.nodes[i].num_edges;
        memcpy(dn.edges, jb_nav.nodes[i].edges, sizeof(dn.edges));
        fwrite(&dn, sizeof(dn), 1, f);
    }

    for (i = 0; i < jb_nav.num_items; i++)
    {
        jbk_item_disk_t di;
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
    gi.dprintf("Joybots: saved map knowledge %s (%d nodes, %d fixtures)\n", path, jb_nav.num_nodes, jb_nav.num_items);
}

static qboolean jb_nav_load_jbk(const char *mapname, unsigned int expected_hash)
{
    char gamedir[64], path[MAX_QPATH];
    FILE *f;
    jbk_header_t hdr;
    int i;

    jb_get_gamedir(gamedir, sizeof(gamedir));
    Com_sprintf(path, sizeof(path), "%s/knowledge/%s.jbk", gamedir, mapname);
    f = fopen(path, "rb");
    if (!f)
        return false;

    if (fread(&hdr, sizeof(hdr), 1, f) != 1 ||
        hdr.magic != JB_JBK_MAGIC ||
        hdr.version != JB_JBK_VERSION)
    {
        fclose(f);
        return false;
    }

    if (hdr.map_hash != expected_hash)
    {
        gi.dprintf("Joybots: map %s changed (hash mismatch), resetting stale .jbk knowledge\n", mapname);
        fclose(f);
        return false;
    }

    if (hdr.num_nodes < 0 || hdr.num_nodes > JB_MAX_NODES ||
        hdr.num_items < 0 || hdr.num_items > JB_MAX_ITEMS_KNOWN)
    {
        fclose(f);
        return false;
    }

    jb_nav.num_nodes = hdr.num_nodes;
    for (i = 0; i < hdr.num_nodes; i++)
    {
        jbk_node_disk_t dn;
        if (fread(&dn, sizeof(dn), 1, f) != 1)
        {
            jb_nav.num_nodes = i;
            break;
        }
        memset(&jb_nav.nodes[i], 0, sizeof(jb_nav.nodes[i]));
        VectorCopy(dn.origin, jb_nav.nodes[i].origin);
        jb_nav.nodes[i].type = dn.type;
        jb_nav.nodes[i].flags = dn.flags;
        jb_nav.nodes[i].visits = dn.visits;
        jb_nav.nodes[i].num_edges = (dn.num_edges > JB_MAX_EDGES) ? JB_MAX_EDGES : dn.num_edges;
        memcpy(jb_nav.nodes[i].edges, dn.edges, sizeof(dn.edges));
    }

    jb_nav.num_items = hdr.num_items;
    for (i = 0; i < hdr.num_items; i++)
    {
        jbk_item_disk_t di;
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
        jb_nav.items[i].nearest_node = di.nearest_node;
        jb_nav.items[i].respawn_interval = di.respawn_interval;
        strncpy(jb_nav.items[i].classname, di.classname, sizeof(jb_nav.items[i].classname) - 1);
    }

    fclose(f);
    jb_grid_rebuild();
    gi.dprintf("Joybots: loaded persistent knowledge %s (%d nodes, %d fixtures)\n", path, jb_nav.num_nodes, jb_nav.num_items);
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
    short *remap = NULL;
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
        num_ace <= 0 || num_ace > 1500)
    {
        fclose(f);
        return;
    }

    ace_nodes = (jb_ace_node_t *)malloc((size_t)num_ace * sizeof(jb_ace_node_t));
    remap = (short *)malloc((size_t)num_ace * sizeof(short));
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
            remap[i] = (short)existing;
        }
        else
        {
            int nid = jb_nav_add_node(pos, ntype, JB_NF_NOD_HINT);
            remap[i] = (short)nid;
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
}

/* =========================================================================
 * ReaperBot Dynamic Trail Learning (Records BOTH Humans and Bots!)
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
    if (level.time - tr->last_sample_time < 0.18f)
        return;
    tr->last_sample_time = level.time;

    on_ground = (ent->groundentity != NULL);
    on_ladder = jb_is_on_ladder(ent);
    if (!on_ground && ent->velocity[2] > 130.0f)
        tr->jumped_since_node = true;

    /* Detect teleport / respawn discontinuity */
    if (tr->last_node >= 0 && jb_dist3d(ent->s.origin, tr->last_pos) > 360.0f)
    {
        tr->last_node = -1;
        tr->jumped_since_node = false;
    }
    VectorCopy(ent->s.origin, tr->last_pos);

    /* Only drop nodes on stable ground, ladders, or water (never mid-air!) */
    if (!on_ground && !on_ladder && ent->waterlevel == 0)
        return;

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
    else if (tr->jumped_since_node)
    {
        ntype = JB_NODE_JUMP;
        spacing = 80.0f;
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
        float d = jb_dist3d(jb_nav.nodes[tr->last_node].origin, jb_nav.nodes[near_node].origin);
        if (d <= 420.0f)
        {
            float dz = jb_nav.nodes[near_node].origin[2] - jb_nav.nodes[tr->last_node].origin[2];
            byte etype = JB_EDGE_WALK;
            if (on_ladder || tr->was_on_ladder || jb_nav.nodes[near_node].type == JB_NODE_LADDER)
                etype = JB_EDGE_LADDER;
            else if (tr->jumped_since_node || dz > 24.0f)
                etype = JB_EDGE_JUMP;
            else if (dz < -56.0f)
                etype = JB_EDGE_DROP;
            else if (fabsf(dz) > 10.0f)
                etype = JB_EDGE_STEP;

            jb_nav_add_edge(tr->last_node, near_node, etype, false);

            /* Automatically add reverse edge for clean walkable flat/step transitions */
            if (etype == JB_EDGE_WALK || etype == JB_EDGE_STEP)
            {
                vec3_t a, b;
                trace_t rtr;
                VectorCopy(jb_nav.nodes[near_node].origin, a); a[2] += 18.0f;
                VectorCopy(jb_nav.nodes[tr->last_node].origin, b); b[2] += 18.0f;
                rtr = gi.trace(a, vec3_origin, vec3_origin, b, ent, MASK_SOLID);
                if (rtr.fraction == 1.0f && fabsf(dz) <= 22.0f)
                    jb_nav_add_edge(near_node, tr->last_node, etype, false);
            }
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
            it->nearest_node = (short)nid;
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
 * Fast A* Pathfinding over Learned Graph + Soft .nod Hints
 * ========================================================================= */
static float    astar_g[JB_MAX_NODES];
static float    astar_f[JB_MAX_NODES];
static short    astar_parent[JB_MAX_NODES];
static byte     astar_state[JB_MAX_NODES]; /* 0=unvisited, 1=open, 2=closed */
static short    astar_heap[JB_MAX_NODES + 1];

static void heap_push(int *hsize, short node)
{
    int i = ++(*hsize);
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

static short heap_pop(int *hsize)
{
    short top = astar_heap[1];
    short last = astar_heap[(*hsize)--];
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

int JB_NavFindPath(jb_bot_t *b, int start_node, int goal_node, short *out_path, int max_path)
{
    int hsize = 0;
    int expansions = 0;
    short best_partial = (short)start_node;
    float best_h = 1e9f;

    if (start_node < 0 || goal_node < 0 ||
        start_node >= jb_nav.num_nodes || goal_node >= jb_nav.num_nodes)
        return 0;

    if (start_node == goal_node)
    {
        out_path[0] = (short)goal_node;
        return 1;
    }

    memset(astar_state, 0, (size_t)jb_nav.num_nodes);
    astar_g[start_node] = 0.0f;
    astar_f[start_node] = jb_dist3d(jb_nav.nodes[start_node].origin, jb_nav.nodes[goal_node].origin);
    astar_parent[start_node] = -1;
    astar_state[start_node] = 1;
    heap_push(&hsize, (short)start_node);
    best_h = astar_f[start_node];

    while (hsize > 0 && expansions < 600)
    {
        short cur = heap_pop(&hsize);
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
            short nxt = e->to;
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
        short rev[JB_MAX_PATH];
        int len = 0;
        short p = best_partial;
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

    if (jb_nav.num_nodes <= 1)
        return -1;

    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        jb_node_t *n = &jb_nav.nodes[i];
        float d = jb_dist3d(bot_ent->s.origin, n->origin);
        float age, score;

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
static float jb_probe_dir(edict_t *ent, float yaw_deg, float probe_dist, qboolean *step_clear_out, qboolean *hazard_out)
{
    vec3_t ang, fwd, start, end, mins, maxs;
    trace_t tr_body;

    VectorSet(ang, 0.0f, yaw_deg, 0.0f);
    AngleVectors(ang, fwd, NULL, NULL);

    /* Body sweep with 18u step clearance so stairs/curbs read as open! */
    VectorSet(mins, -15.0f, -15.0f, -6.0f);
    VectorSet(maxs,  15.0f,  15.0f, 34.0f);
    VectorCopy(ent->s.origin, start);
    VectorMA(start, probe_dist, fwd, end);
    tr_body = gi.trace(start, mins, maxs, end, ent, MASK_PLAYERSOLID);

    if (step_clear_out)
    {
        /* Detect ONLY a true jumpable ledge (19..42u tall, ABOVE Kingpin's 18u STEPSIZE)
         * with clear full-body landing space above it — NEVER fire on stairs, slopes, or walls! */
        trace_t tr_shin, tr_jump;
        vec3_t shin_end, jump_end;
        *step_clear_out = false;

        VectorSet(mins, -14.0f, -14.0f, -4.0f);
        VectorSet(maxs,  14.0f,  14.0f, 14.0f);
        VectorMA(start, 44.0f, fwd, shin_end);
        tr_shin = gi.trace(start, mins, maxs, shin_end, ent, MASK_PLAYERSOLID);

        if (tr_shin.fraction < 0.78f && tr_shin.plane.normal[2] < 0.45f)
        {
            VectorSet(mins, -15.0f, -15.0f, 22.0f);
            VectorSet(maxs,  15.0f,  15.0f, 62.0f);
            VectorMA(start, 68.0f, fwd, jump_end);
            tr_jump = gi.trace(start, mins, maxs, jump_end, ent, MASK_PLAYERSOLID);
            if (tr_jump.fraction > 0.88f && !tr_jump.startsolid)
                *step_clear_out = true;
        }
    }

    if (hazard_out)
    {
        vec3_t drop_start, drop_end;
        trace_t tr_floor;
        int cont;
        *hazard_out = false;
        VectorMA(start, 48.0f * tr_body.fraction, fwd, drop_start);
        drop_start[2] += 4.0f;
        VectorCopy(drop_start, drop_end);
        drop_end[2] -= 96.0f;
        tr_floor = gi.trace(drop_start, vec3_origin, vec3_origin, drop_end, ent, MASK_SOLID | MASK_WATER);
        cont = gi.pointcontents(tr_floor.endpos);
        if (cont & (CONTENTS_LAVA | CONTENTS_SLIME))
            *hazard_out = true;
    }

    return tr_body.fraction;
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
    if (moved > 44.0f || (on_ladder && fabsf(ent->s.origin[2] - b->stuck_ref_pos[2]) > 36.0f))
    {
        VectorCopy(ent->s.origin, b->stuck_ref_pos);
        b->stuck_ref_time = level.time;
        b->stuck_accum = 0.0f;
        b->stuck_stage = 0;
        b->yaw_reversal_accum = 0.0f;
        return;
    }

    if (elapsed >= 0.35f)
    {
        b->stuck_accum += dt;
        if (b->stuck_accum >= 1.75f && b->stuck_stage < 3)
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
            b->crouch_until = level.time + 0.65f;
            jb_pick_escape_heading(ent, b, wish_yaw, 1.40f, false);

            VectorCopy(ent->s.origin, b->stuck_ref_pos);
            b->stuck_ref_time = level.time;
            b->stuck_accum = 0.0f;
            b->stuck_stage = 0;
        }
        else if (b->stuck_accum >= 0.90f && b->stuck_stage < 2)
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
            jb_pick_escape_heading(ent, b, wish_yaw, 1.20f, false);
        }
        else if (b->stuck_accum >= 0.35f && b->stuck_stage < 1)
        {
            /* Stage 1: peel cleanly off doorframe/crate/corner via lateral slide (ZERO hopping in place!) */
            b->stuck_stage = 1;
            jb_pick_escape_heading(ent, b, wish_yaw, 0.55f, true);
        }
    }
}

void JB_NavSteer(edict_t *bot_ent, jb_bot_t *b, float dt, vec3_t desired_pos, qboolean has_target, usercmd_t *ucmd, vec3_t wish_move_out)
{
    static const float feeler_offsets[7] = { 0.0f, -25.0f, 25.0f, -55.0f, 55.0f, -88.0f, 88.0f };
    vec3_t to_target, wish_dir;
    float desired_yaw, best_yaw, best_score = -9999.0f;
    float base_speed;
    qboolean want_jump = false;
    qboolean on_ladder = jb_is_on_ladder(bot_ent);
    qboolean escaping = (b->escape_until > level.time && VectorLength(b->escape_dir) > 0.1f);
    int i;

    VectorClear(wish_dir);

    /* Active escape lock breaks any tight corner/doorframe/spin immediately */
    if (escaping)
    {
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
            /* Only jump toward an elevated waypoint if it's genuinely within single-jump ledge height
             * (22..50u), close (<92u), NOT stuck, and has clear jumpable ledge space ahead! */
            if (dz > 22.0f && dz <= 50.0f && d2d < 92.0f &&
                b->stuck_accum < 0.25f && VectorLength(wish_dir) > 0.1f)
            {
                qboolean ledge_ok = false, haz = false;
                jb_probe_dir(bot_ent, vectoyaw(wish_dir), 72.0f, &ledge_ok, &haz);
                if (ledge_ok && !haz)
                    want_jump = true;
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

    /* 7-ray context feeler steering around walls, doorways, crates, and hazards.
     * Exception: when directly touching a Bagman safe within 140u, walk straight into the safe trigger
     * instead of deflecting off the safe's backing wall! */
    best_yaw = desired_yaw;
    if (!(has_target && !escaping &&
          (b->goal_type == JB_GOAL_BM_DEPOSIT || b->goal_type == JB_GOAL_BM_RAID_SAFE) &&
          jb_dist2d(bot_ent->s.origin, desired_pos) < 140.0f &&
          fabsf(desired_pos[2] - bot_ent->s.origin[2]) < 64.0f))
    {
        for (i = 0; i < 7; i++)
        {
            float y = JB_AngleMod(desired_yaw + feeler_offsets[i]);
            qboolean step_ok = false, haz = false;
            float frac = jb_probe_dir(bot_ent, y, 96.0f, &step_ok, &haz);
            float align = cosf(feeler_offsets[i] * (JB_PI / 180.0f));
            float sc = frac * 1.40f + align * 0.72f;

            if (haz)
                sc -= 2.5f;
            if (i == 0 && frac > 0.78f && !haz)
                sc += 0.35f; /* Strong bias to keep straight when clear -> zero zigzagging! */
            if (i == 0 && step_ok && !haz && !escaping && b->stuck_accum < 0.25f)
                want_jump = true;
            if (sc > best_score)
            {
                best_score = sc;
                best_yaw = y;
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

    /* Update stuck detector & apply zero-hop lateral/back-out recovery */
    jb_update_stuck(bot_ent, b, dt, true, on_ladder, desired_yaw);
    if (b->escape_until > level.time && VectorLength(b->escape_dir) > 0.1f)
    {
        /* Immediately switch wish_dir on the very frame stuck recovery triggers! */
        VectorCopy(b->escape_dir, wish_dir);
        best_yaw = vectoyaw(wish_dir);
        want_jump = false;
    }

    /* If exploring freely and blocked ahead, immediately pick a fresh corridor heading */
    if (!has_target && best_score < 0.55f)
        b->explore_lock_until = 0.0f;

    /* Look along steered travel path when not aiming at an enemy */
    if (!b->enemy)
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
    base_speed = 320.0f * b->profile.move_pace;
    if (base_speed > 400.0f) base_speed = 400.0f;
    if (base_speed < 240.0f) base_speed = 240.0f;

    {
        vec3_t view_ang, fwd, right;
        VectorSet(view_ang, 0.0f, b->cur_angles[YAW], 0.0f);
        AngleVectors(view_ang, fwd, right, NULL);
        fwd[2] = 0.0f; VectorNormalize(fwd);
        right[2] = 0.0f; VectorNormalize(right);

        ucmd->forwardmove = (short)(DotProduct(wish_dir, fwd) * base_speed);
        ucmd->sidemove = (short)(DotProduct(wish_dir, right) * base_speed);
    }

    /* Jump / crouch / swim vertical controls */
    if (bot_ent->waterlevel >= 2)
    {
        ucmd->upmove = 240; /* Swim to surface */
    }
    else if (b->crouch_until > level.time)
    {
        ucmd->upmove = -200;
    }
    else if (want_jump && b->jump_cooldown < level.time && bot_ent->groundentity && b->stuck_accum < 0.25f)
    {
        ucmd->upmove = 280;
        b->jump_cooldown = level.time + 0.95f;
    }
    else
    {
        ucmd->upmove = 0;
    }

    VectorCopy(wish_dir, wish_move_out);
}
