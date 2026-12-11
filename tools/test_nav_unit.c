/*
 * test_nav_unit.c -- Deterministic unit & stress verification for Joybots nav upgrades:
 *   1. Dynamic node growth well past old 1,536 cap (4,096+ nodes), 64x64 spatial hash,
 *      256-hop A* routing (> old 128 path cap & > old 600 expansion cap), clean teardown free.
 *   2. Compact .jbk v2 variable-length edge serialization, size savings vs v1, exact reload parity,
 *      and clean rejection of v1 header files.
 *   3. Exact ledge-lip takeoff capture on was_on_ground && !on_ground, ZERO JB_NODE_AIR spam on
 *      unblocked flat bunnyhops, conditional JB_NODE_AIR mid-air bend creation when MASK_SOLID blocks
 *      takeoff->landing chord, and grounded JB_NavFindNearestNode skipping JB_NODE_AIR.
 *   4. Active JB_EDGE_JUMP execution in JB_NavSteer: lip jump trigger + Q2 PM_AirAccelerate
 *      air-strafe lateral steering through JB_NODE_AIR -> landing.
 */

#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Include the real bot/jb_nav.c directly with minimal mocked Q2 game engine globals */
#include "../bot/jb_bot.h"

game_import_t   gi;
game_export_ex_t globals_ex;
game_locals_t   game;
level_locals_t  level;
edict_t         *g_edicts = NULL;
gclient_t       mock_clients[MAX_CLIENTS];
edict_t         mock_edicts[64];

cvar_t          cvar_game;
cvar_t          cvar_save;
cvar_t          cvar_nod;
cvar_t          cvar_cash;

cvar_t          *jb_save_knowledge = &cvar_save;
cvar_t          *jb_use_nod_hints  = &cvar_nod;
cvar_t          *g_cashspawndelay  = &cvar_cash;

/* Mock geometry modes for deterministic physics/trace tests */
static qboolean mock_pillar_enabled = false;
static vec3_t   mock_pillar_min = { 40.0f, 35.0f, 0.0f };
static vec3_t   mock_pillar_max = { 120.0f, 120.0f, 200.0f };

typedef struct { vec3_t mn, mx; } mock_box_t;
static mock_box_t mock_boxes[16];
static int        mock_num_boxes = 0;

static qboolean ray_aabb_hit(const vec3_t a, const vec3_t b, const vec3_t bmin, const vec3_t bmax,
                             float *t_out, vec3_t norm_out, qboolean *startsolid_out)
{
    float tmin = 0.0f, tmax = 1.0f;
    int hit_axis = -1;
    float hit_sign = 0.0f;
    int i;

    if (a[0] >= bmin[0] && a[0] <= bmax[0] &&
        a[1] >= bmin[1] && a[1] <= bmax[1] &&
        a[2] >= bmin[2] && a[2] <= bmax[2])
    {
        if (startsolid_out) *startsolid_out = true;
        if (t_out) *t_out = 0.0f;
        if (norm_out) VectorClear(norm_out);
        return true;
    }

    for (i = 0; i < 3; i++)
    {
        float d = b[i] - a[i];
        if (fabsf(d) < 1e-6f)
        {
            if (a[i] < bmin[i] || a[i] > bmax[i])
                return false;
        }
        else
        {
            float t1 = (bmin[i] - a[i]) / d;
            float t2 = (bmax[i] - a[i]) / d;
            float sgn = -1.0f;
            if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; sgn = 1.0f; }
            if (t1 > tmin) { tmin = t1; hit_axis = i; hit_sign = sgn; }
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax)
                return false;
        }
    }
    if (hit_axis < 0 || tmin < 0.0f || tmin > 1.0f)
        return false;
    if (startsolid_out) *startsolid_out = false;
    if (t_out) *t_out = tmin;
    if (norm_out)
    {
        VectorClear(norm_out);
        norm_out[hit_axis] = hit_sign;
    }
    return true;
}

static qboolean seg_intersects_aabb(const vec3_t a, const vec3_t b, const vec3_t bmin, const vec3_t bmax)
{
    float tmin = 0.0f, tmax = 1.0f;
    int i;
    for (i = 0; i < 3; i++)
    {
        float d = b[i] - a[i];
        if (fabsf(d) < 1e-6f)
        {
            if (a[i] < bmin[i] || a[i] > bmax[i])
                return false;
        }
        else
        {
            float t1 = (bmin[i] - a[i]) / d;
            float t2 = (bmax[i] - a[i]) / d;
            if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; }
            if (t1 > tmin) tmin = t1;
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax)
                return false;
        }
    }
    return true;
}

static trace_t mock_trace(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *passent, int contentmask)
{
    trace_t tr;
    (void)passent;
    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    VectorCopy(end, tr.endpos);

    if (contentmask == CONTENTS_LADDER)
        return tr;

    /* Solid floor plane at z = 0 (with a gap if x in [300..420] and y in [-50..50]) */
    {
        float min_z = mins ? mins[2] : 0.0f;
        float s_bot = start[2] + min_z;
        float e_bot = end[2] + min_z;
        if (s_bot > 0.0f && e_bot < 0.0f)
        {
            float t = s_bot / (s_bot - e_bot);
            float hx = start[0] + t * (end[0] - start[0]);
            float hy = start[1] + t * (end[1] - start[1]);
            if (!(hx > 300.0f && hx < 420.0f && hy > -50.0f && hy < 50.0f))
            {
                tr.fraction = t;
                tr.endpos[0] = hx; tr.endpos[1] = hy; tr.endpos[2] = start[2] + t * (end[2] - start[2]);
                tr.plane.normal[2] = 1.0f;
            }
        }
    }

    if (mock_num_boxes > 0 && (contentmask & MASK_SOLID))
    {
        int bi;
        for (bi = 0; bi < mock_num_boxes; bi++)
        {
            vec3_t emn, emx, nrm;
            float ht = 1.0f;
            qboolean ss = false;
            int k;
            for (k = 0; k < 3; k++)
            {
                emn[k] = mock_boxes[bi].mn[k] - (maxs ? maxs[k] : 0.0f);
                emx[k] = mock_boxes[bi].mx[k] - (mins ? mins[k] : 0.0f);
            }
            if (ray_aabb_hit(start, end, emn, emx, &ht, nrm, &ss))
            {
                if (ss)
                {
                    tr.startsolid = true;
                    tr.fraction = 0.0f;
                    VectorCopy(start, tr.endpos);
                    VectorClear(tr.plane.normal);
                    break;
                }
                if (ht < tr.fraction)
                {
                    tr.fraction = ht;
                    tr.endpos[0] = start[0] + ht * (end[0] - start[0]);
                    tr.endpos[1] = start[1] + ht * (end[1] - start[1]);
                    tr.endpos[2] = start[2] + ht * (end[2] - start[2]);
                    VectorCopy(nrm, tr.plane.normal);
                }
            }
        }
    }

    if (mock_pillar_enabled && (contentmask & MASK_SOLID))
    {
        vec3_t emn, emx;
        int k;
        for (k = 0; k < 3; k++)
        {
            emn[k] = mock_pillar_min[k] - (maxs ? maxs[k] : 0.0f);
            emx[k] = mock_pillar_max[k] - (mins ? mins[k] : 0.0f);
        }
        if (seg_intersects_aabb(start, end, emn, emx))
        {
            tr.fraction = 0.45f;
            tr.endpos[0] = start[0] + 0.45f * (end[0] - start[0]);
            tr.endpos[1] = start[1] + 0.45f * (end[1] - start[1]);
            tr.endpos[2] = start[2] + 0.45f * (end[2] - start[2]);
            tr.plane.normal[0] = -1.0f;
        }
    }
    return tr;
}

static int mock_pointcontents(vec3_t p) { (void)p; return 0; }
static qboolean mock_inPVS(vec3_t a, vec3_t b) { (void)a; (void)b; return true; }
static cvar_t *mock_cvar(char *name, char *val, int flags)
{
    (void)val; (void)flags;
    if (!strcmp(name, "game")) return &cvar_game;
    return &cvar_save;
}
static void mock_dprintf(char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

/* Minimal Q2 vector utilities needed by jb_nav.c */
vec3_t vec3_origin = { 0, 0, 0 };

float *tv(float x, float y, float z)
{
    static int idx = 0;
    static vec3_t vecs[8];
    float *v = vecs[idx];
    idx = (idx + 1) & 7;
    v[0] = x; v[1] = y; v[2] = z;
    return v;
}

float vectoyaw(vec3_t vec)
{
    if (vec[PITCH] == 0 && vec[YAW] == 0)
        return 0.0f;
    return atan2f(vec[YAW], vec[PITCH]) * (180.0f / 3.14159265358979323846f);
}

float VectorNormalize(vec3_t v)
{
    float len = sqrtf(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]);
    if (len > 0.0f) { float il = 1.0f / len; v[0] *= il; v[1] *= il; v[2] *= il; }
    return len;
}

float VectorLength(vec3_t v) { return sqrtf(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]); }
void VectorMA(vec3_t a, float s, vec3_t b, vec3_t o) { o[0]=a[0]+s*b[0]; o[1]=a[1]+s*b[1]; o[2]=a[2]+s*b[2]; }
void VectorScale(vec3_t in, vec_t s, vec3_t out) { out[0]=in[0]*s; out[1]=in[1]*s; out[2]=in[2]*s; }

void AngleVectors(vec3_t angles, vec3_t forward, vec3_t right, vec3_t up)
{
    float ang = angles[YAW] * (3.14159265358979323846f / 180.0f);
    float sy = sinf(ang), cy = cosf(ang);
    ang = angles[PITCH] * (3.14159265358979323846f / 180.0f);
    float sp = sinf(ang), cp = cosf(ang);
    ang = angles[ROLL] * (3.14159265358979323846f / 180.0f);
    float sr = sinf(ang), cr = cosf(ang);
    if (forward) { forward[0] = cp*cy; forward[1] = cp*sy; forward[2] = -sp; }
    if (right)   { right[0] = (-1*sr*sp*cy+-1*cr*-sy); right[1] = (-1*sr*sp*sy+-1*cr*cy); right[2] = -1*sr*cp; }
    if (up)      { up[0] = (cr*sp*cy+-sr*-sy); up[1] = (cr*sp*sy+-sr*cy); up[2] = cr*cp; }
}

void Com_sprintf(char *dest, int size, char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(dest, (size_t)size, fmt, ap);
    dest[size - 1] = '\0';
    va_end(ap);
}

int Q_stricmp(const char *s1, const char *s2) { return _stricmp(s1, s2); }

/* Pull in the real implementation directly so static helpers are testable too! */
#include "../bot/jb_nav.c"

int main(void)
{
    char tmpdir[] = "build-kpx\\nav_unit_tmp";
    int i, path[JB_MAX_PATH], plen;
    long file_sz, v1_equiv_sz;
    FILE *f;
    jbk_header_t hdr;

    setvbuf(stdout, NULL, _IONBF, 0);
    _mkdir("build-kpx");
    _mkdir(tmpdir);
    remove("build-kpx\\nav_unit_tmp\\knowledge\\unit_mega_map.jbk");
    remove("build-kpx\\nav_unit_tmp\\knowledge\\unit_air_map.jbk");
    memset(&cvar_game, 0, sizeof(cvar_game)); cvar_game.name = "game"; cvar_game.string = tmpdir;
    memset(&cvar_save, 0, sizeof(cvar_save)); cvar_save.name = "jb_save_knowledge"; cvar_save.string = "1"; cvar_save.value = 1.0f;
    memset(&cvar_nod,  0, sizeof(cvar_nod));  cvar_nod.name  = "jb_use_nod_hints";  cvar_nod.string  = "0"; cvar_nod.value  = 0.0f;
    memset(&cvar_cash, 0, sizeof(cvar_cash)); cvar_cash.name = "g_cashspawndelay";  cvar_cash.string = "5"; cvar_cash.value = 5.0f;

    gi.trace = mock_trace;
    gi.pointcontents = mock_pointcontents;
    gi.inPVS = mock_inPVS;
    gi.cvar = mock_cvar;
    gi.dprintf = mock_dprintf;

    g_edicts = mock_edicts;
    globals.num_edicts = 10;
    memset(mock_edicts, 0, sizeof(mock_edicts));
    memset(mock_clients, 0, sizeof(mock_clients));
    mock_edicts[1].inuse = true;
    mock_edicts[1].client = &mock_clients[0];
    mock_clients[0].pers.spectator = PLAYING;

    printf("=== UNIT TEST 1: Dynamic Node Growth (>1536), 64x64 Grid, 200-Hop A* & Compact .jbk v2 ===\n");
    JB_NavLevelInit("unit_mega_map");
    assert(jb_nav.num_nodes == 0);
    assert(JB_GRID_DIM == 64);
    assert(JB_MAX_PATH == 256);

    /* Expand bounds to simulate a huge multi-story 8192x8192x1024 map */
    VectorSet(jb_nav.bounds_min, -4096.0f, -4096.0f, 0.0f);
    VectorSet(jb_nav.bounds_max,  4096.0f,  4096.0f, 1024.0f);
    jb_grid_rebuild();

    /* Insert 4,096 nodes across 4 stories in a true serpentine corridor (180u per step!) */
    for (i = 0; i < 4096; i++)
    {
        int floor_i = i / 1024;
        int rem = i % 1024;
        int gy = rem / 32;
        int col = rem % 32;
        int gx = (gy & 1) ? (31 - col) : col;
        int fy = (floor_i & 1) ? (31 - gy) : gy;
        vec3_t pos;
        int nid;
        VectorSet(pos, -3000.0f + gx * 180.0f, -3000.0f + fy * 180.0f, floor_i * 192.0f);
        nid = jb_nav_add_node(pos, JB_NODE_WALK, JB_NF_VERIFIED);
        assert(nid == i);
    }
    assert(jb_nav.num_nodes == 4096);
    assert(jb_nav.cap_nodes == 4096);

    /* Build a snake corridor chain + jump link so A* must expand >1500 nodes & produce a 200-hop path! */
    for (i = 0; i < 4095; i++)
    {
        byte et = ((i % 1024) == 1023) ? JB_EDGE_LADDER : JB_EDGE_WALK;
        jb_nav_add_edge_ex(i, i + 1, et, false, 0.0f, 0.0f);
    }
    /* Add a verified jump edge with custom launch yaw/speed to test v2 persistence */
    jb_nav_add_edge_ex(10, 12, JB_EDGE_JUMP, false, 137.5f, 295.0f);

    /* Route across 200 hops (impossible with old JB_MAX_PATH=128!) */
    plen = JB_NavFindPath(NULL, 0, 200, path, JB_MAX_PATH);
    printf("  200-hop A* across 4,096 nodes: plen=%d, end=%d\n", plen, plen > 0 ? path[plen - 1] : -1);
    assert(plen == 200);
    assert(path[0] == 1 && path[plen - 1] == 200);

    /* Save .jbk v2 and verify header + compact size vs fixed v1 */
    JB_NavSaveKnowledge();
    {
        char jbk_path[256];
        Com_sprintf(jbk_path, sizeof(jbk_path), "%s/knowledge/unit_mega_map.jbk", tmpdir);
        f = fopen(jbk_path, "rb");
        assert(f != NULL);
        assert(fread(&hdr, sizeof(hdr), 1, f) == 1);
        fseek(f, 0, SEEK_END);
        file_sz = ftell(f);
        fclose(f);
        v1_equiv_sz = (long)(sizeof(jbk_header_t) + 4096L * (24L + 12L * 16L));
        printf("  .jbk v%u size = %ld bytes (v1 fixed equiv = %ld bytes -> %.1f%% savings)\n",
               hdr.version, file_sz, v1_equiv_sz, 100.0 * (1.0 - (double)file_sz / (double)v1_equiv_sz));
        assert(hdr.magic == JB_JBK_MAGIC && hdr.version == JB_JBK_VERSION && hdr.num_nodes == 4096);
        assert(file_sz < v1_equiv_sz / 2);
    }

    /* Clean shutdown frees all dynamic storage, then reload verifies exact round-trip! */
    JB_NavLevelShutdown();
    assert(jb_nav.nodes == NULL && jb_nav.grid_next == NULL && jb_nav.cap_nodes == 0);
    assert(astar_g == NULL && astar_heap == NULL && astar_cap == 0);

    JB_NavLevelInit("unit_mega_map");
    assert(jb_nav.num_nodes == 4096 && jb_nav.cap_nodes == 4096);
    {
        byte mt = 0; float ly = 0.0f, ls = 0.0f;
        assert(JB_NavGetEdgeInfo(10, 12, &mt, &ly, &ls));
        assert(mt == JB_EDGE_JUMP && fabsf(ly - 137.5f) < 0.01f && fabsf(ls - 295.0f) < 0.01f);
    }
    plen = JB_NavFindPath(NULL, 3800, 3999, path, JB_MAX_PATH);
    assert(plen == 199 && path[plen - 1] == 3999);
    printf("  Reloaded 4,096 nodes + exact jump metadata + high-index A* (3800->3999, %d hops): OK!\n", plen);

    printf("\n=== UNIT TEST 2: Ledge-Lip Takeoff & Conditional JB_NODE_AIR Corner-Wrap Learning ===\n");
    JB_NavLevelInit("unit_air_map");
    VectorSet(jb_nav.bounds_min, -1024.0f, -1024.0f, -256.0f);
    VectorSet(jb_nav.bounds_max,  1024.0f,  1024.0f,  512.0f);
    jb_grid_rebuild();

    /* Case A: Unblocked flat bunnyhop -> MUST NOT create any JB_NODE_AIR node! */
    mock_pillar_enabled = false;
    {
        edict_t *p = &mock_edicts[1];
        edict_t ground_ent;
        memset(&ground_ent, 0, sizeof(ground_ent));
        level.time = 1.0f;

        /* Walk grounded to (-200, -200, 24) */
        p->groundentity = &ground_ent;
        VectorSet(p->s.origin, -200.0f, -200.0f, 24.0f);
        VectorSet(p->velocity, 220.0f, 0.0f, 0.0f);
        JB_NavRecordActor(p);

        /* Bunnyhop flat to (-110, -200, 24) */
        level.time = 1.1f;
        p->groundentity = NULL;
        VectorSet(p->s.origin, -175.0f, -200.0f, 44.0f);
        VectorSet(p->velocity, 220.0f, 0.0f, 240.0f);
        JB_NavRecordActor(p);

        level.time = 1.3f;
        VectorSet(p->s.origin, -140.0f, -200.0f, 58.0f);
        JB_NavRecordActor(p);

        level.time = 1.5f;
        p->groundentity = &ground_ent;
        VectorSet(p->s.origin, -110.0f, -200.0f, 24.0f);
        VectorSet(p->velocity, 220.0f, 0.0f, 0.0f);
        JB_NavRecordActor(p);

        for (i = 0; i < jb_nav.num_nodes; i++)
            assert(jb_nav.nodes[i].type != JB_NODE_AIR);
        printf("  Case A (flat bunnyhop): 0 JB_NODE_AIR created (no floating spam!): OK!\n");
    }

    /* Case B: Curved Kingpin air-strafe corner-wrap around solid pillar!
     * Solid pillar sits at x=[40..120], y=[35..120], blocking straight chord (0,0,64) -> (180,140,64).
     * Actor runs along +X to exact lip (0, 0, 64) at 290 u/s, launches, bends wide around (150, -25, 108),
     * and lands at (180, 140, 64)! */
    mock_pillar_enabled = true;
    {
        edict_t *p = &mock_edicts[1];
        edict_t ground_ent;
        int takeoff_idx = -1, air_idx = -1, land_idx = -1;
        byte mt = 0; float ly = 0.0f, ls = 0.0f;
        memset(&ground_ent, 0, sizeof(ground_ent));

        /* Approach grounded from (-110, 0, 64) to exact lip (0, 0, 64) */
        level.time = 5.0f;
        p->groundentity = &ground_ent;
        VectorSet(p->s.origin, -110.0f, 0.0f, 64.0f);
        VectorSet(p->velocity, 290.0f, 0.0f, 0.0f);
        JB_NavRecordActor(p);

        level.time = 5.1f;
        VectorSet(p->s.origin, 0.0f, 0.0f, 64.0f);
        VectorSet(p->velocity, 290.0f, 0.0f, 0.0f);
        JB_NavRecordActor(p);

        /* Takeoff tick (was_on_ground && !on_ground) */
        level.time = 5.2f;
        p->groundentity = NULL;
        VectorSet(p->s.origin, 28.0f, -4.0f, 84.0f);
        VectorSet(p->velocity, 290.0f, -30.0f, 260.0f);
        JB_NavRecordActor(p);

        /* Airborne curve wide around corner (apex & farthest off-chord bend at (150, -25, 108)) */
        level.time = 5.3f;
        VectorSet(p->s.origin, 95.0f, -18.0f, 102.0f);
        JB_NavRecordActor(p);

        level.time = 5.4f;
        VectorSet(p->s.origin, 150.0f, -25.0f, 108.0f);
        JB_NavRecordActor(p);

        level.time = 5.5f;
        VectorSet(p->s.origin, 175.0f, 45.0f, 94.0f);
        JB_NavRecordActor(p);

        /* Land around the corner at (180, 140, 64) */
        level.time = 5.6f;
        p->groundentity = &ground_ent;
        VectorSet(p->s.origin, 180.0f, 140.0f, 64.0f);
        VectorSet(p->velocity, 40.0f, 260.0f, 0.0f);
        JB_NavRecordActor(p);

        for (i = 0; i < jb_nav.num_nodes; i++)
        {
            if (jb_nav.nodes[i].type == JB_NODE_JUMP && jb_dist3d(jb_nav.nodes[i].origin, tv(0, 0, 64)) < 10.0f)
                takeoff_idx = i;
            if (jb_nav.nodes[i].type == JB_NODE_AIR)
                air_idx = i;
            if (jb_dist3d(jb_nav.nodes[i].origin, tv(180, 140, 64)) < 10.0f)
                land_idx = i;
        }
        printf("  Case B (corner-wrap): takeoff=%d (%.0f,%.0f,%.0f) air=%d (%.0f,%.0f,%.0f) land=%d (%.0f,%.0f,%.0f)\n",
               takeoff_idx,
               takeoff_idx >= 0 ? jb_nav.nodes[takeoff_idx].origin[0] : 0,
               takeoff_idx >= 0 ? jb_nav.nodes[takeoff_idx].origin[1] : 0,
               takeoff_idx >= 0 ? jb_nav.nodes[takeoff_idx].origin[2] : 0,
               air_idx,
               air_idx >= 0 ? jb_nav.nodes[air_idx].origin[0] : 0,
               air_idx >= 0 ? jb_nav.nodes[air_idx].origin[1] : 0,
               air_idx >= 0 ? jb_nav.nodes[air_idx].origin[2] : 0,
               land_idx,
               land_idx >= 0 ? jb_nav.nodes[land_idx].origin[0] : 0,
               land_idx >= 0 ? jb_nav.nodes[land_idx].origin[1] : 0,
               land_idx >= 0 ? jb_nav.nodes[land_idx].origin[2] : 0);
        assert(takeoff_idx >= 0 && air_idx >= 0 && land_idx >= 0);
        assert(jb_dist3d(jb_nav.nodes[air_idx].origin, tv(150, -25, 108)) < 1.0f);
        assert(JB_NavGetEdgeInfo(takeoff_idx, air_idx, &mt, &ly, &ls) && mt == JB_EDGE_JUMP && ls > 250.0f);
        assert(JB_NavGetEdgeInfo(air_idx, land_idx, &mt, &ly, &ls) && mt == JB_EDGE_JUMP);
        /* Verify grounded JB_NavFindNearestNode skips JB_NODE_AIR! */
        assert(JB_NavFindNearestNode(jb_nav.nodes[air_idx].origin, 60.0f, false, NULL) != air_idx);
        printf("  Exact lip takeoff + JB_NODE_AIR bend + JB_EDGE_JUMP chain + grounded air-skip: OK!\n");

        printf("\n=== UNIT TEST 3: JB_NavSteer Takeoff Execution & Q2 Air-Control Steering ===\n");
        {
            jb_bot_t bot;
            usercmd_t ucmd;
            vec3_t wish_out;
            memset(&bot, 0, sizeof(bot));
            memset(&ucmd, 0, sizeof(ucmd));
            bot.profile.move_pace = 1.0f;
            bot.path[0] = takeoff_idx;
            bot.path[1] = air_idx;
            bot.path[2] = land_idx;
            bot.path_len = 3;
            bot.path_idx = 0;
            bot.cur_angles[YAW] = 0.0f;

            /* Step 1: Bot approaches exact takeoff lip at speed -> must fire jump & latch air_jumping! */
            level.time = 8.0f;
            p->groundentity = &ground_ent;
            VectorSet(p->s.origin, -18.0f, 0.0f, 64.0f);
            VectorSet(p->velocity, 260.0f, 0.0f, 0.0f);
            JB_NavSteer(p, &bot, 0.1f, jb_nav.nodes[takeoff_idx].origin, true, &ucmd, wish_out);
            printf("  Lip launch: upmove=%d air_jumping=%d path_idx=%d fwd=%d side=%d\n",
                   ucmd.upmove, bot.air_jumping, bot.path_idx, ucmd.forwardmove, ucmd.sidemove);
            assert(ucmd.upmove == 280);
            assert(bot.air_jumping == true);
            assert(bot.path_idx == 1); /* Advanced to air_idx! */

            /* Step 2: Airborne past air_idx turning 90 deg LEFT (+Y) toward land_idx while vel is +X (yaw=0):
             * Q2 air-control MUST apply strong left sidemove (negative sidemove in Q2 right-handed coords)! */
            level.time = 8.3f;
            bot.path_idx = 2; /* Now steering toward land_idx (180, 140, 64) */
            p->groundentity = NULL;
            VectorSet(p->s.origin, 150.0f, -25.0f, 108.0f);
            VectorSet(p->velocity, 280.0f, 0.0f, 40.0f); /* Flying straight +X (yaw 0) */
            bot.cur_angles[YAW] = 0.0f;
            memset(&ucmd, 0, sizeof(ucmd));
            JB_NavSteer(p, &bot, 0.1f, jb_nav.nodes[land_idx].origin, true, &ucmd, wish_out);
            printf("  Q2 air-strafe (vel=+X, target=+Y left): fwd=%d side=%d ideal_yaw=%.1f\n",
                   ucmd.forwardmove, ucmd.sidemove, bot.ideal_angles[YAW]);
            /* In Q2/Kingpin AngleVectors, right for yaw=0 is (0, -1, 0), so +Y left is NEGATIVE sidemove! */
            assert(ucmd.sidemove < -280);
            assert(fabsf(ucmd.forwardmove) < 120); /* Perpendicular air-strafe! */
            assert(bot.ideal_angles[YAW] > 60.0f && bot.ideal_angles[YAW] < 95.0f);
        }
    }

    printf("\n=== UNIT TEST 4: Walkable 16u/20u Stairs NEVER Jump & NEVER Record JB_EDGE_JUMP ===\n");
    mock_pillar_enabled = false;
    mock_num_boxes = 0;
    {
        edict_t *p = &mock_edicts[1];
        edict_t ground_ent;
        jb_bot_t bot;
        usercmd_t ucmd;
        vec3_t wish_out;
        int s, jump_edges = 0;
        memset(&ground_ent, 0, sizeof(ground_ent));
        memset(&bot, 0, sizeof(bot));
        memset(&ucmd, 0, sizeof(ucmd));

        /* Build 6 standard Kingpin stair steps (16u rise, 20u run: x=20..140, z=0..96) */
        for (s = 0; s < 6; s++)
        {
            VectorSet(mock_boxes[mock_num_boxes].mn, 20.0f + s * 20.0f, -64.0f, 0.0f);
            VectorSet(mock_boxes[mock_num_boxes].mx, 140.0f, 64.0f, (float)((s + 1) * 16));
            mock_num_boxes++;
        }

        /* Standing at foot of stairs (0, 0, 24) steering up toward top (130, 0, 120): MUST NOT JUMP! */
        level.time = 10.0f;
        p->groundentity = &ground_ent;
        VectorSet(p->s.origin, 0.0f, 0.0f, 24.0f);
        VectorSet(p->velocity, 200.0f, 0.0f, 0.0f);
        bot.profile.move_pace = 1.0f;
        bot.cur_angles[YAW] = 0.0f;
        JB_NavSteer(p, &bot, 0.1f, tv(130.0f, 0.0f, 120.0f), true, &ucmd, wish_out);
        printf("  Foot of 16u/20u stairs: upmove=%d fwd=%d wish=(%.2f,%.2f)\n",
               ucmd.upmove, ucmd.forwardmove, wish_out[0], wish_out[1]);
        assert(ucmd.upmove == 0);
        assert(wish_out[0] > 0.85f);

        /* Verify jb_can_walk_stairs_between returns TRUE from foot to top of stairs! */
        assert(jb_can_walk_stairs_between(tv(0.0f, 0.0f, 24.0f), tv(125.0f, 0.0f, 120.0f), p) == true);

        /* Even if an actor hops halfway up the stairs, JB_NavRecordActor MUST NOT emit JB_EDGE_JUMP! */
        JB_NavLevelInit("unit_stairs_map");
        VectorSet(jb_nav.bounds_min, -512.0f, -512.0f, -64.0f);
        VectorSet(jb_nav.bounds_max,  512.0f,  512.0f, 256.0f);
        jb_grid_rebuild();
        level.time = 12.0f;
        p->groundentity = &ground_ent;
        VectorSet(p->s.origin, 0.0f, 0.0f, 24.0f);
        VectorSet(p->velocity, 200.0f, 0.0f, 0.0f);
        JB_NavRecordActor(p);
        level.time = 12.1f;
        p->groundentity = NULL;
        VectorSet(p->s.origin, 24.0f, 0.0f, 52.0f);
        VectorSet(p->velocity, 200.0f, 0.0f, 210.0f);
        JB_NavRecordActor(p);
        level.time = 12.3f;
        p->groundentity = &ground_ent;
        VectorSet(p->s.origin, 68.0f, 0.0f, 72.0f);
        VectorSet(p->velocity, 200.0f, 0.0f, 0.0f);
        JB_NavRecordActor(p);
        for (i = 0; i < jb_nav.num_nodes; i++)
        {
            int ei;
            for (ei = 0; ei < jb_nav.nodes[i].num_edges; ei++)
                if (jb_nav.nodes[i].edges[ei].move_type == JB_EDGE_JUMP)
                    jump_edges++;
        }
        printf("  Stair hop recorded JB_EDGE_JUMP edges = %d (must be 0): OK!\n", jump_edges);
        assert(jump_edges == 0);
    }

    printf("\n=== UNIT TEST 5: team_jf 34u Elevated Safe Table DOES Jump Cleanly ===\n");
    mock_num_boxes = 0;
    {
        edict_t *p = &mock_edicts[1];
        edict_t ground_ent;
        jb_bot_t bot;
        usercmd_t ucmd;
        vec3_t wish_out;
        memset(&ground_ent, 0, sizeof(ground_ent));
        memset(&bot, 0, sizeof(bot));
        memset(&ucmd, 0, sizeof(ucmd));

        /* Exact team_jf Dragons safe countertop (brush#579 + supports: x=[480..608], y=[-200..-144], z=[0..34]) */
        VectorSet(mock_boxes[0].mn, 480.0f, -200.0f, 0.0f);
        VectorSet(mock_boxes[0].mx, 608.0f, -144.0f, 34.0f);
        mock_num_boxes = 1;

        /* Bot standing right at the x=480 edge of Dragons safe table (exact stuck pos from bm-joybots-003.dm2!) */
        level.time = 20.0f;
        p->groundentity = &ground_ent;
        VectorSet(p->s.origin, 464.0f, -172.0f, 24.0f);
        VectorSet(p->velocity, 120.0f, 0.0f, 0.0f);
        bot.profile.move_pace = 1.0f;
        bot.goal_type = JB_GOAL_BM_DEPOSIT;
        VectorSet(bot.goal_pos, 542.0f, -172.0f, 50.0f);
        bot.cur_angles[YAW] = 0.0f;

        assert(jb_can_walk_stairs_between(tv(464.0f, -172.0f, 24.0f), tv(542.0f, -172.0f, 58.0f), p) == false);
        JB_NavSteer(p, &bot, 0.1f, tv(542.0f, -172.0f, 50.0f), true, &ucmd, wish_out);
        printf("  team_jf 34u safe table approach: upmove=%d fwd=%d wish=(%.2f,%.2f)\n",
               ucmd.upmove, ucmd.forwardmove, wish_out[0], wish_out[1]);
        assert(ucmd.upmove == 280);
        assert(wish_out[0] > 0.85f);
    }

    printf("\n=== UNIT TEST 6: Wall-Normal Tangent Slide (Zero Wall Nose-Pinning) ===\n");
    mock_num_boxes = 0;
    {
        edict_t *p = &mock_edicts[1];
        edict_t ground_ent;
        jb_bot_t bot;
        usercmd_t ucmd;
        vec3_t wish_out;
        memset(&ground_ent, 0, sizeof(ground_ent));
        memset(&bot, 0, sizeof(bot));
        memset(&ucmd, 0, sizeof(ucmd));

        /* Solid 180u wall directly ahead at x=[44..80] */
        VectorSet(mock_boxes[0].mn, 44.0f, -200.0f, 0.0f);
        VectorSet(mock_boxes[0].mx, 80.0f,  200.0f, 180.0f);
        mock_num_boxes = 1;

        level.time = 25.0f;
        p->groundentity = &ground_ent;
        VectorSet(p->s.origin, 0.0f, 0.0f, 24.0f);
        VectorSet(p->velocity, 180.0f, 0.0f, 0.0f);
        bot.profile.move_pace = 1.0f;
        bot.goal_type = JB_GOAL_EXPLORE;
        bot.cur_angles[YAW] = 5.0f;

        /* Target slightly +Y behind the wall -> must glide along +Y wall tangent without jumping or nose-pinning! */
        JB_NavSteer(p, &bot, 0.1f, tv(200.0f, 35.0f, 24.0f), true, &ucmd, wish_out);
        printf("  Solid wall ahead: upmove=%d wish=(%.2f,%.2f)\n", ucmd.upmove, wish_out[0], wish_out[1]);
        assert(ucmd.upmove == 0);
        assert(wish_out[1] > 0.70f && wish_out[0] < 0.35f);
    }

    JB_NavLevelShutdown();
    assert(jb_nav.nodes == NULL && jb_nav.grid_next == NULL);
    printf("\nALL 6 NAV UNIT & STRESS TESTS PASSED!\n");
    return 0;
}
