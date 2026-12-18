/*
 * jb_crash.c -- Phase 2 Crash Squad 0.6 Tactical AI (Bomb + VIP + Crash DM + Radio).
 *
 * Compiled into BOTH DLLs:
 *   - Under -DJB_MOD_CRASH: full Crash Squad 0.6 Bomb/VIP/Loadout/Scope/Radio/Unlock AI.
 *   - Under MonkeyMod (default): lightweight no-op stubs so shared bot/*.c links cleanly
 *     with zero MonkeyMod runtime overhead.
 */

#include "jb_bot.h"
#include <math.h>
#include <string.h>

#ifdef JB_MOD_CRASH

/* Team-shared radio command memory (1=Crash Squad, 2=Crenshaw Mafia) */
typedef struct {
    int         order;
    edict_t     *sender;
    qboolean    from_human;
    vec3_t      pos;
    vec3_t      fwd;
    float       expire_time;
} jb_cr_radio_state_t;

/* Per-team recent-radio ring buffer for radius-based chatter deduplication */
typedef struct {
    int         team;
    int         category;
    edict_t     *sender;
    qboolean    from_human;
    qboolean    is_global;
    vec3_t      origin;
    vec3_t      target_origin;
    float       time;
} jb_cr_radio_entry_t;

static jb_cr_radio_state_t jb_cr_radio[3];
static jb_cr_radio_entry_t jb_cr_radio_ring[JB_CR_RADIO_RING];
static int                 jb_cr_radio_ring_head = 0;
static float               jb_cr_vip_hurt_time = 0.0f;
static edict_t             *jb_cr_vip_attacker = NULL;
static vec3_t              jb_cr_vip_last_pos;
static float               jb_cr_vip_last_seen_time = 0.0f;
static float               jb_cr_round_start_time = 0.0f;
static float               jb_cr_move_start_time = 0.0f;
static int                 jb_cr_team_bomb_site = -1;
static vec3_t              jb_cr_team_spawns[3][JB_CR_MAX_TEAM_SPAWNS];
static int                 jb_cr_num_team_spawns[3];

/* =========================================================================
 * Helpers
 * ========================================================================= */
static float jb_cr_dist2d(const vec3_t a, const vec3_t b)
{
    float dx = a[0] - b[0];
    float dy = a[1] - b[1];
    return (float)sqrt(dx * dx + dy * dy);
}

static float jb_cr_dist3d(const vec3_t a, const vec3_t b)
{
    vec3_t d;
    VectorSubtract(a, b, d);
    return VectorLength(d);
}

static void jb_cr_brush_floor_center(const edict_t *e, vec3_t out)
{
    vec3_t top, bot;
    trace_t tr;

    out[0] = 0.5f * (e->absmin[0] + e->absmax[0]);
    out[1] = 0.5f * (e->absmin[1] + e->absmax[1]);
    out[2] = e->absmin[2] + 24.0f;

    VectorCopy(out, top);
    top[2] = e->absmax[2] - 8.0f;
    if (top[2] < out[2]) top[2] = out[2] + 16.0f;
    VectorCopy(out, bot);
    bot[2] = e->absmin[2] - 96.0f;

    tr = gi.trace(top, vec3_origin, vec3_origin, bot, (edict_t *)e, MASK_SOLID);
    if (tr.fraction < 1.0f && !tr.startsolid)
        out[2] = tr.endpos[2] + 24.0f;
}

static qboolean jb_cr_point_in_box(const vec3_t p, const vec3_t mins, const vec3_t maxs, float pad)
{
    return (p[0] >= mins[0] - pad && p[0] <= maxs[0] + pad &&
            p[1] >= mins[1] - pad && p[1] <= maxs[1] + pad &&
            p[2] >= mins[2] - pad - 24.0f && p[2] <= maxs[2] + pad + 24.0f);
}

static qboolean jb_cr_weapon_ammo_counts(const edict_t *ent, const char *weap_name, const char *ammo_name,
                                         int *clip_out, int *inv_out)
{
    gitem_t *it, *am;
    int clip_idx, clip = 0, inv_ammo = 0;

    if (clip_out) *clip_out = 0;
    if (inv_out)  *inv_out = 0;
    if (!ent || !ent->client || !weap_name)
        return false;
    it = FindItem((char *)weap_name);
    if (!it)
        return false;
    if (ent->client->pers.inventory[ITEM_INDEX(it)] <= 0)
        return false;
    if (!ammo_name || !ammo_name[0])
    {
        if (clip_out) *clip_out = ent->client->pers.inventory[ITEM_INDEX(it)];
        return true;
    }

    am = FindItem((char *)ammo_name);
    if (am)
        inv_ammo = ent->client->pers.inventory[ITEM_INDEX(am)];
    clip_idx = QweryClipIndex(it);
    if (clip_idx >= 0 && clip_idx < MAX_WEAPONS)
        clip = ent->client->pers.weapon_clip[clip_idx];
    if (clip_out) *clip_out = clip;
    if (inv_out)  *inv_out = inv_ammo;
    return (clip + inv_ammo) > 0;
}

static qboolean jb_cr_has_weapon_ammo(const edict_t *ent, const char *weap_name, const char *ammo_name)
{
    return jb_cr_weapon_ammo_counts(ent, weap_name, ammo_name, NULL, NULL);
}

static qboolean jb_cr_holding_weapon(const edict_t *ent, const char *pickup_name)
{
    if (!ent || !ent->client || !ent->client->pers.weapon || !ent->client->pers.weapon->pickup_name)
        return false;
    return (Q_stricmp(ent->client->pers.weapon->pickup_name, pickup_name) == 0);
}

static qboolean jb_cr_is_sniper_weapon(const edict_t *ent)
{
    return (jb_cr_holding_weapon(ent, "awsm") || jb_cr_holding_weapon(ent, "msg90"));
}

static edict_t *jb_cr_find_bomb_ent(qboolean armed_only, qboolean unarmed_only)
{
    edict_t *e = NULL;
    while ((e = G_Find(e, FOFS(classname), "weapon_bomb")) != NULL)
    {
        if (!e->inuse)
            continue;
        if (armed_only && !e->armed)
            continue;
        if (unarmed_only && e->armed)
            continue;
        return e;
    }
    return NULL;
}

/* =========================================================================
 * General Walkable Entry-Portal Probing for Enclosed Objectives
 * (Trucks, helicopters, booths, rooms with solid exterior walls on 1-3 sides)
 * ========================================================================= */
static qboolean jb_cr_ent_is_openable_door(const edict_t *e)
{
    if (!e || !e->inuse || !e->classname)
        return false;
    if (strcmp(e->classname, "func_door") != 0 && strcmp(e->classname, "func_door_rotating") != 0)
        return false;
    if ((e->activate_flags & ACTIVATE_GENERAL) || !e->targetname || e->key == -1)
        return true;
    return false;
}

static void jb_cr_probe_site_entries(jb_cr_site_t *site)
{
    static const float side_nx[4] = {  1.0f, -1.0f,  0.0f,  0.0f };
    static const float side_ny[4] = {  0.0f,  0.0f,  1.0f, -1.0f };
    static const float tang_fracs[5] = { 0.0f, -0.25f, 0.25f, -0.35f, 0.35f };
    static const float ext_dists[3]  = { 64.0f, 104.0f, 136.0f };
    float cx, cy, sx, sy, inner_z;
    int sd, blocked_sides = 0;

    if (!site)
        return;

    site->enclosed = false;
    site->num_entries = 0;
    {
        int k;
        for (k = 0; k < JB_MAX_SITE_ENTRIES; k++)
            site->entry_node[k] = -1;
    }

    if (!gi.trace)
        return;

    cx = 0.5f * (site->absmin[0] + site->absmax[0]);
    cy = 0.5f * (site->absmin[1] + site->absmax[1]);
    sx = site->absmax[0] - site->absmin[0];
    sy = site->absmax[1] - site->absmin[1];
    if (sx < 16.0f || sy < 16.0f)
        return;

    /* Find true interior floor standing Z inside trigger (e.g. truck bed or helicopter cabin floor) */
    inner_z = site->center[2];
    {
        vec3_t fs, fe;
        trace_t ftr;
        VectorSet(fs, cx, cy, site->absmax[2] - 4.0f);
        VectorSet(fe, cx, cy, site->absmin[2] - 48.0f);
        ftr = gi.trace(fs, tv(-10.0f, -10.0f, 0.0f), tv(10.0f, 10.0f, 4.0f), fe, site->ent, MASK_SOLID);
        if (!ftr.startsolid && ftr.fraction < 1.0f && ftr.plane.normal[2] >= 0.70f)
            inner_z = ftr.endpos[2] + 24.0f;
    }

    for (sd = 0; sd < 4; sd++)
    {
        float nx = side_nx[sd], ny = side_ny[sd];
        float tx = -ny, ty = nx;
        float face_span = (nx != 0.0f) ? sy : sx;
        float face_half = 0.5f * ((nx != 0.0f) ? sx : sy);
        int ti, di;
        qboolean found_side = false;
        float best_sc = -1e9f;
        vec3_t best_ext, best_in;
        qboolean best_jump = false, best_door = false;

        VectorClear(best_ext);
        VectorClear(best_in);

        for (ti = 0; ti < 5; ti++)
        {
            float t_off = tang_fracs[ti] * face_span;
            float max_off = (face_span > 44.0f) ? (0.5f * face_span - 18.0f) : 0.0f;
            float fx, fy;
            vec3_t in_pt;
            float in_z = inner_z;

            if (t_off > max_off)  t_off = max_off;
            if (t_off < -max_off) t_off = -max_off;
            if (ti > 0 && fabsf(t_off) < 8.0f)
                continue;

            fx = cx + nx * face_half + tx * t_off;
            fy = cy + ny * face_half + ty * t_off;

            /* Interior point inset 24u inside this face along inward normal (-nx, -ny) */
            {
                float inset = (face_half > 28.0f) ? 24.0f : (face_half * 0.6f);
                vec3_t ifs, ife;
                trace_t iftr;
                VectorSet(in_pt, fx - nx * inset, fy - ny * inset, in_z);
                VectorSet(ifs, in_pt[0], in_pt[1], site->absmax[2] - 4.0f);
                VectorSet(ife, in_pt[0], in_pt[1], site->absmin[2] - 48.0f);
                iftr = gi.trace(ifs, tv(-10.0f, -10.0f, 0.0f), tv(10.0f, 10.0f, 4.0f), ife, site->ent, MASK_SOLID);
                if (!iftr.startsolid && iftr.fraction < 1.0f && iftr.plane.normal[2] >= 0.70f)
                    in_pt[2] = iftr.endpos[2] + 24.0f;
            }

            for (di = 0; di < 3; di++)
            {
                float ed = ext_dists[di];
                vec3_t ext_top, ext_bot, ext_pos, h_start, h_end;
                trace_t flr, head, tr_in;
                float rise, sc;
                qboolean has_door = false, lat_open = false;

                VectorSet(ext_top, fx + nx * ed, fy + ny * ed,
                          (site->absmax[2] > in_pt[2] + 32.0f ? site->absmax[2] : in_pt[2] + 32.0f));
                VectorSet(ext_bot, ext_top[0], ext_top[1], in_pt[2] - 96.0f);
                flr = gi.trace(ext_top, tv(-15.0f, -15.0f, -24.0f), tv(15.0f, 15.0f, 4.0f),
                               ext_bot, site->ent, MASK_PLAYERSOLID);
                if (flr.startsolid || flr.fraction >= 1.0f || flr.plane.normal[2] < 0.70f)
                    continue;
                if (gi.pointcontents && (gi.pointcontents(flr.endpos) & (CONTENTS_LAVA | CONTENTS_SLIME | MASK_WATER)))
                    continue;

                VectorCopy(flr.endpos, ext_pos);
                /* Standing/crouched headroom at exterior approach point */
                head = gi.trace(ext_pos, tv(-15.0f, -15.0f, -22.0f), tv(15.0f, 15.0f, 34.0f),
                                ext_pos, site->ent, MASK_PLAYERSOLID);
                if (head.startsolid || head.allsolid)
                    continue;

                rise = in_pt[2] - ext_pos[2];
                if (rise > 45.5f || rise < -120.0f)
                    continue;

                /* Test horizontal player-width passability FROM ext_pos INTO in_pt at clear entry Z */
                VectorCopy(ext_pos, h_start);
                VectorCopy(in_pt, h_end);
                if (rise > 18.0f)
                {
                    /* Jumping up into a raised vehicle/cabin: raise hull to landing Z to clear threshold lip */
                    h_start[2] = in_pt[2];
                    h_end[2] = in_pt[2];
                }
                else
                {
                    float z_hi = (ext_pos[2] > in_pt[2]) ? ext_pos[2] : in_pt[2];
                    h_start[2] = z_hi;
                    h_end[2] = z_hi;
                }

                /* Also confirm we can actually rise up to h_start[2] at ext_pos without hitting an awning/ceiling */
                if (h_start[2] > ext_pos[2] + 4.0f)
                {
                    trace_t up_tr = gi.trace(ext_pos, tv(-15.0f, -15.0f, -20.0f), tv(15.0f, 15.0f, 32.0f),
                                             h_start, site->ent, MASK_PLAYERSOLID);
                    if (up_tr.startsolid || up_tr.fraction < 0.90f)
                        continue;
                }

                tr_in = gi.trace(h_start, tv(-15.0f, -15.0f, -20.0f), tv(15.0f, 15.0f, 32.0f),
                                 h_end, site->ent, MASK_PLAYERSOLID);
                if (tr_in.startsolid)
                    continue;
                if (tr_in.fraction < 0.90f)
                {
                    /* Allow pass-through ONLY if blocked by an openable func_door / func_door_rotating
                     * AND the space behind that door into the trigger interior is genuinely clear! */
                    if (jb_cr_ent_is_openable_door(tr_in.ent))
                    {
                        trace_t tr_after = gi.trace(h_start, tv(-15.0f, -15.0f, -20.0f), tv(15.0f, 15.0f, 32.0f),
                                                    h_end, tr_in.ent, MASK_PLAYERSOLID);
                        if (tr_after.startsolid || tr_after.fraction < 0.90f)
                            continue;
                        has_door = true;
                    }
                    else
                    {
                        continue;
                    }
                }

                /* Check lateral approach openness at ext_pos (prefers points outside flanking open rear doors!) */
                {
                    vec3_t lp, rp;
                    trace_t tl, tr_r;
                    VectorSet(lp, ext_pos[0] + tx * 36.0f, ext_pos[1] + ty * 36.0f, ext_pos[2]);
                    VectorSet(rp, ext_pos[0] - tx * 36.0f, ext_pos[1] - ty * 36.0f, ext_pos[2]);
                    tl   = gi.trace(ext_pos, tv(-14.0f, -14.0f, -16.0f), tv(14.0f, 14.0f, 32.0f), lp, site->ent, MASK_PLAYERSOLID);
                    tr_r = gi.trace(ext_pos, tv(-14.0f, -14.0f, -16.0f), tv(14.0f, 14.0f, 32.0f), rp, site->ent, MASK_PLAYERSOLID);
                    if (!tl.startsolid && tl.fraction >= 0.85f && !tr_r.startsolid && tr_r.fraction >= 0.85f)
                        lat_open = true;
                }

                sc = (has_door ? 40.0f : 120.0f) + (lat_open ? 45.0f : 0.0f) - fabsf(t_off) * 0.15f - ed * 0.20f;
                if (rise > 18.0f)
                    sc -= rise * 0.35f;

                if (sc > best_sc)
                {
                    best_sc = sc;
                    VectorCopy(ext_pos, best_ext);
                    VectorCopy(in_pt, best_in);
                    best_jump = (rise > 18.0f) ? true : false;
                    best_door = has_door;
                    found_side = true;
                }
            }
        }

        if (found_side && site->num_entries < JB_MAX_SITE_ENTRIES)
        {
            int ei = site->num_entries++;
            VectorCopy(best_ext, site->entry_pos[ei]);
            VectorCopy(best_in, site->entry_inner[ei]);
            VectorSet(site->entry_in_dir[ei], -nx, -ny, 0.0f);
            site->entry_needs_jump[ei] = best_jump;
            site->entry_has_door[ei] = best_door;
            site->entry_node[ei] = JB_NavFindNearestNode(best_ext, 260.0f, true, NULL);
            if (site->entry_node[ei] < 0)
                site->entry_node[ei] = JB_NavFindNearestNode(best_ext, 260.0f, false, NULL);
        }
        else
        {
            blocked_sides++;
        }
    }

    if (blocked_sides >= 1 && site->num_entries > 0)
    {
        int best_en = -1, k;
        site->enclosed = true;
        for (k = 0; k < site->num_entries; k++)
        {
            if (site->entry_node[k] >= 0)
            {
                best_en = site->entry_node[k];
                break;
            }
        }
        /* For enclosed triggers (e.g. truck/heli), site->node MUST point to the open doorway/back
         * rather than a closer nav node sitting behind a solid exterior side wall! */
        if (best_en >= 0)
            site->node = best_en;
    }
}

qboolean JB_CrashResolveSiteTarget(const edict_t *bot_ent, const jb_cr_site_t *site,
                                   vec3_t out_pos, int *out_node, qboolean *out_needs_jump)
{
    int k, best_k = -1;
    float best_sc = 1e9f;

    if (out_needs_jump) *out_needs_jump = false;
    if (!site)
        return false;

    if (!site->enclosed || site->num_entries <= 0 || !bot_ent)
    {
        if (out_pos) VectorCopy(site->center, out_pos);
        if (out_node) *out_node = site->node;
        return false;
    }

    /* Already inside trigger bounds -> drive directly to center! */
    if (jb_cr_point_in_box(bot_ent->s.origin, site->absmin, site->absmax, 6.0f))
    {
        if (out_pos) VectorCopy(site->center, out_pos);
        if (out_node) *out_node = -1;
        return true;
    }

    for (k = 0; k < site->num_entries; k++)
    {
        float d = jb_cr_dist3d(bot_ent->s.origin, site->entry_pos[k]);
        float sc = d + (site->entry_has_door[k] ? 32.0f : 0.0f);
        if (sc < best_sc)
        {
            best_sc = sc;
            best_k = k;
        }
    }
    if (best_k < 0)
    {
        if (out_pos) VectorCopy(site->center, out_pos);
        if (out_node) *out_node = site->node;
        return false;
    }

    /* Check if bot is ALREADY positioned cleanly in front of this open entry portal:
     * if aligned within the doorway corridor, step/jump straight into entry_inner;
     * otherwise route around solid exterior walls to entry_pos first! */
    {
        vec3_t rel;
        float along_out, lat_err, dz;
        VectorSubtract(bot_ent->s.origin, site->entry_inner[best_k], rel);
        along_out = -(rel[0] * site->entry_in_dir[best_k][0] + rel[1] * site->entry_in_dir[best_k][1]);
        lat_err = fabsf(rel[0] * (-site->entry_in_dir[best_k][1]) + rel[1] * site->entry_in_dir[best_k][0]);
        dz = fabsf(bot_ent->s.origin[2] - site->entry_pos[best_k][2]);

        if (along_out >= -16.0f && along_out <= 148.0f && lat_err <= 36.0f && dz <= 56.0f)
        {
            if (out_pos) VectorCopy(site->entry_inner[best_k], out_pos);
            if (out_node) *out_node = -1;
            if (out_needs_jump) *out_needs_jump = site->entry_needs_jump[best_k];
            return true;
        }
    }

    if (out_pos) VectorCopy(site->entry_pos[best_k], out_pos);
    if (out_node) *out_node = site->entry_node[best_k];
    if (out_needs_jump) *out_needs_jump = false;
    return true;
}

/* =========================================================================
 * Level Init & Landmark Discovery (trigger_bomb, trigger_vip, trigger_unlock)
 * ========================================================================= */
void JB_CrashLevelInit(void)
{
    int i;

    jb_nav.num_cr_bomb_sites = 0;
    jb_nav.num_cr_vip_zones = 0;
    jb_nav.num_cr_unlocks = 0;
    memset(jb_cr_radio, 0, sizeof(jb_cr_radio));
    memset(jb_cr_radio_ring, 0, sizeof(jb_cr_radio_ring));
    jb_cr_radio_ring_head = 0;
    jb_cr_vip_hurt_time = 0.0f;
    jb_cr_vip_attacker = NULL;
    VectorClear(jb_cr_vip_last_pos);
    jb_cr_vip_last_seen_time = 0.0f;
    jb_cr_round_start_time = level.time;
    jb_cr_move_start_time = level.time;
    jb_cr_team_bomb_site = -1;
    memset(jb_cr_num_team_spawns, 0, sizeof(jb_cr_num_team_spawns));

    if (!g_edicts)
        return;

    for (i = 1; i < globals.num_edicts; i++)
    {
        edict_t *e = &g_edicts[i];
        if (!e->inuse || !e->classname)
            continue;

        if (Q_stricmp(e->classname, "trigger_bomb") == 0)
        {
            vec3_t ctr;
            int k;
            qboolean dup = false;
            jb_cr_brush_floor_center(e, ctr);
            /* Merge overlapping trigger_bomb brushes into distinct bomb sites */
            for (k = 0; k < jb_nav.num_cr_bomb_sites; k++)
            {
                if (jb_cr_dist3d(ctr, jb_nav.cr_bomb_sites[k].center) < 160.0f)
                {
                    /* Expand site bounding box so any point inside cluster counts */
                    int a;
                    for (a = 0; a < 3; a++)
                    {
                        if (e->absmin[a] < jb_nav.cr_bomb_sites[k].absmin[a])
                            jb_nav.cr_bomb_sites[k].absmin[a] = e->absmin[a];
                        if (e->absmax[a] > jb_nav.cr_bomb_sites[k].absmax[a])
                            jb_nav.cr_bomb_sites[k].absmax[a] = e->absmax[a];
                    }
                    dup = true;
                    break;
                }
            }
            if (!dup && jb_nav.num_cr_bomb_sites < JB_MAX_CR_SITES)
            {
                int idx = jb_nav.num_cr_bomb_sites++;
                memset(&jb_nav.cr_bomb_sites[idx], 0, sizeof(jb_nav.cr_bomb_sites[idx]));
                jb_nav.cr_bomb_sites[idx].ent = e;
                VectorCopy(ctr, jb_nav.cr_bomb_sites[idx].center);
                VectorCopy(e->absmin, jb_nav.cr_bomb_sites[idx].absmin);
                VectorCopy(e->absmax, jb_nav.cr_bomb_sites[idx].absmax);
                jb_nav.cr_bomb_sites[idx].node = JB_NavFindNearestNode(ctr, 192.0f, false, NULL);
            }
        }
        else if (Q_stricmp(e->classname, "trigger_vip") == 0)
        {
            vec3_t ctr;
            int k;
            qboolean dup = false;
            jb_cr_brush_floor_center(e, ctr);
            for (k = 0; k < jb_nav.num_cr_vip_zones; k++)
            {
                if (jb_cr_dist3d(ctr, jb_nav.cr_vip_zones[k].center) < 160.0f)
                {
                    dup = true;
                    break;
                }
            }
            if (!dup && jb_nav.num_cr_vip_zones < JB_MAX_CR_SITES)
            {
                int idx = jb_nav.num_cr_vip_zones++;
                memset(&jb_nav.cr_vip_zones[idx], 0, sizeof(jb_nav.cr_vip_zones[idx]));
                jb_nav.cr_vip_zones[idx].ent = e;
                VectorCopy(ctr, jb_nav.cr_vip_zones[idx].center);
                VectorCopy(e->absmin, jb_nav.cr_vip_zones[idx].absmin);
                VectorCopy(e->absmax, jb_nav.cr_vip_zones[idx].absmax);
                jb_nav.cr_vip_zones[idx].node = JB_NavFindNearestNode(ctr, 192.0f, false, NULL);
            }
        }
        else if (Q_stricmp(e->classname, "trigger_unlock") == 0 && e->target && e->target[0])
        {
            edict_t *door = G_Find(NULL, FOFS(targetname), e->target);
            if (door && jb_nav.num_cr_unlocks < JB_MAX_CR_UNLOCKS)
            {
                int idx = jb_nav.num_cr_unlocks++;
                jb_nav.cr_unlocks[idx].trig_ent = e;
                jb_nav.cr_unlocks[idx].door_ent = door;
                jb_cr_brush_floor_center(e, jb_nav.cr_unlocks[idx].trig_center);
                jb_cr_brush_floor_center(door, jb_nav.cr_unlocks[idx].door_center);
            }
        }
        else if (Q_stricmp(e->classname, "info_crash_start") == 0 ||
                 Q_stricmp(e->classname, "info_vip_start") == 0)
        {
            if (jb_cr_num_team_spawns[1] < JB_CR_MAX_TEAM_SPAWNS)
            {
                int sidx = jb_cr_num_team_spawns[1]++;
                VectorCopy(e->s.origin, jb_cr_team_spawns[1][sidx]);
            }
        }
        else if (Q_stricmp(e->classname, "info_gang_start") == 0)
        {
            if (jb_cr_num_team_spawns[2] < JB_CR_MAX_TEAM_SPAWNS)
            {
                int sidx = jb_cr_num_team_spawns[2]++;
                VectorCopy(e->s.origin, jb_cr_team_spawns[2][sidx]);
            }
        }
    }

    /* Fallback for DM/teamplay maps that place team spawns via styled info_player_deathmatch */
    if (jb_cr_num_team_spawns[1] == 0 || jb_cr_num_team_spawns[2] == 0)
    {
        for (i = 1; i < globals.num_edicts; i++)
        {
            edict_t *e = &g_edicts[i];
            if (!e->inuse || !e->classname)
                continue;
            if (Q_stricmp(e->classname, "info_player_deathmatch") != 0)
                continue;
            if (e->style == 1 && jb_cr_num_team_spawns[1] < JB_CR_MAX_TEAM_SPAWNS)
            {
                int sidx = jb_cr_num_team_spawns[1]++;
                VectorCopy(e->s.origin, jb_cr_team_spawns[1][sidx]);
            }
            else if (e->style == 2 && jb_cr_num_team_spawns[2] < JB_CR_MAX_TEAM_SPAWNS)
            {
                int sidx = jb_cr_num_team_spawns[2]++;
                VectorCopy(e->s.origin, jb_cr_team_spawns[2][sidx]);
            }
        }
    }

    /* Probe walkable perimeter entry portals for all bomb sites & VIP zones (handles trucks/helicopters/booths) */
    for (i = 0; i < jb_nav.num_cr_bomb_sites; i++)
        jb_cr_probe_site_entries(&jb_nav.cr_bomb_sites[i]);
    for (i = 0; i < jb_nav.num_cr_vip_zones; i++)
        jb_cr_probe_site_entries(&jb_nav.cr_vip_zones[i]);

    gi.dprintf("Joybots Crash: gametype=%d (%s) | bomb_sites=%d vip_zones=%d unlocks=%d spawns=%d/%d\n",
               level.crash_gametype,
               (level.crash_gametype == BOMB_MAP) ? "BOMB" :
               (level.crash_gametype == VIP_MAP ? "VIP" : "DM"),
               jb_nav.num_cr_bomb_sites, jb_nav.num_cr_vip_zones, jb_nav.num_cr_unlocks,
               jb_cr_num_team_spawns[1], jb_cr_num_team_spawns[2]);
}

/* =========================================================================
 * Round Lifecycle & Event Hooks
 * ========================================================================= */
void JB_CrashOnRoundStart(void)
{
    int i;
    int mc = (maxclients && maxclients->value > 0) ? (int)maxclients->value : 0;
    if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;

    memset(jb_cr_radio, 0, sizeof(jb_cr_radio));
    memset(jb_cr_radio_ring, 0, sizeof(jb_cr_radio_ring));
    jb_cr_radio_ring_head = 0;
    jb_cr_vip_hurt_time = 0.0f;
    jb_cr_vip_attacker = NULL;
    VectorClear(jb_cr_vip_last_pos);
    jb_cr_vip_last_seen_time = 0.0f;
    jb_cr_round_start_time = level.time;
    jb_cr_move_start_time = level.time;
    jb_cr_team_bomb_site = (jb_nav.num_cr_bomb_sites > 0) ? (rand() % jb_nav.num_cr_bomb_sites) : -1;

    for (i = 0; i < mc; i++)
    {
        edict_t *ent = g_edicts + 1 + i;
        jb_bot_t *b = &jb_bots[i];
        if (!b->active)
            continue;

        b->enemy = NULL;
        b->last_attacker = NULL;
        b->enemy_seen_time = 0.0f;
        b->enemy_first_seen = 0.0f;
        b->enemy_acq_delay = 0.0f;
        b->enemy_lost_time = 0.0f;
        b->last_seen_enemy = NULL;
        b->last_seen_enemy_time = 0.0f;
        b->ladder_was_climbing = false;
        b->ladder_fwd_clear = false;
        b->goal_type = JB_GOAL_EXPLORE;
        b->goal_lock_until = 0.0f;
        b->next_goal_time = level.time + 0.15f + random() * 0.25f;
        b->path_len = 0;
        b->path_idx = 0;
        b->cur_node = -1;
        b->prev_node = -1;
        b->stuck_accum = 0.0f;
        b->escape_until = 0.0f;
        b->burst_on_until = 0.0f;
        b->burst_off_until = 0.0f;
        b->next_weap_switch = 0.0f;
        b->target_switch_until = 0.0f;
        b->strafe_lag_until = 0.0f;
        b->cover_duck_until = 0.0f;
        b->crouch_until = 0.0f;
        b->crouch_tap_until = 0.0f;
        b->next_crouch_tap_time = 0.0f;
        b->ff_blocked_time = 0.0f;
        b->activate_target = NULL;
        b->activate_until = 0.0f;
        b->opening_door_target = NULL;
        b->opening_door_until = 0.0f;
        b->last_throw_time = 0.0f;
        b->breakable_target = NULL;
        b->breakable_until = 0.0f;
        b->denial_target = NULL;
        b->denial_until = 0.0f;
        b->cr_planting = false;
        b->cr_defusing = false;
        b->cr_is_wanderer = false;
        b->cr_low_cover_state = 0;
        b->cr_cautious_until = 0.0f;
        b->cr_cover_peek_until = 0.0f;
        b->cr_cover_duck_hold_until = 0.0f;
        b->cr_site_sweep_until = 0.0f;
        b->cr_target_site = -1;
        b->cr_scope_until = 0.0f;
        b->cr_unlock_until = 0.0f;
        b->cr_vip_progress_dist = 99999.0f;
        b->cr_vip_progress_time = level.time;
        b->cr_hold_callout_until = 0.0f;
        b->anchor_hold_until = 0.0f;
        b->recent_node_head = 0;
        b->recent_node_count = 0;
        b->flank_partner = -1;
        b->flank_reached_wp = false;
        b->flank_until = 0.0f;
        b->cr_next_radio_time = level.time + 3.0f + random() * 5.0f;
        b->cr_grenade_cooldown = level.time + 4.0f + random() * 4.0f;
        b->threat_time = 0.0f;
        b->last_hurt_time = 0.0f;

        if (ent->inuse && ent->client)
        {
            JB_CrashSetScope(ent, false);
            VectorCopy(ent->s.origin, b->stuck_ref_pos);
            VectorCopy(ent->s.origin, b->last_frame_pos);
            b->stuck_ref_time = level.time;
            JB_NavResetBoxTrap(b, ent->s.origin);
            JB_NavResetMacroLoop(b, ent->s.origin);
        }
    }
}

void JB_CrashOnRoundEnd(int roundover_type)
{
    int i, winning_team = 0;
    int mc = (maxclients && maxclients->value > 0) ? (int)maxclients->value : 0;
    edict_t *talker = NULL;
    if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;

    switch (roundover_type)
    {
    case BOMB_DEFUSED:
    case VIP_ESCAPED:
    case TEAM_2_DEAD:
#ifdef TIMELIMIT_HIT_BOM
    case TIMELIMIT_HIT_BOM:
#endif
        winning_team = 1;
        break;
    case TARGET_BOMBED:
    case VIP_KILLED:
    case TEAM_1_DEAD:
#ifdef TIMELIMIT_HIT_VIP
    case TIMELIMIT_HIT_VIP:
#endif
        winning_team = 2;
        break;
#ifdef TIMELIMIT_HIT
    case TIMELIMIT_HIT:
        winning_team = (level.crash_gametype == VIP_MAP) ? 2 : 1;
        break;
#endif
    default:
        winning_team = 0;
        break;
    }

    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        jb_bot_t *b = &jb_bots[i];
        if (!b->active || !e->inuse || !e->client)
            continue;

        b->cr_planting = false;
        b->cr_defusing = false;
        JB_CrashSetScope(e, false);

        if (roundover_type == VIP_ESCAPED && e->crashType == CRASH_VIP)
            b->cr_vip_escapes++;

        if (winning_team > 0 && e->client->pers.team == winning_team && !talker && random() < 0.45f)
            talker = e;
    }

    if (talker)
    {
        if (roundover_type == VIP_ESCAPED || roundover_type == VIP_KILLED)
            JB_QueueTaunt(talker, JB_T_CR_VIP, 0.70f);
        else
            JB_QueueTaunt(talker, JB_T_CR_ROUNDWIN, 0.55f);
    }
}

static int jb_cr_channel_to_cat(const char *channel, qboolean *is_global_out,
                                float *radius_out, float *cooldown_out)
{
    qboolean is_global = false;
    float radius = 900.0f;
    float cooldown = 10.0f;
    int cat = JB_CR_RADIO_NONE;

    if (!channel || !channel[0])
        return JB_CR_RADIO_NONE;

    if (!Q_stricmp(channel, "follow") || !Q_stricmp(channel, "stay"))
    {
        cat = JB_CR_RADIO_FOLLOW;
        radius = 1000.0f;
        cooldown = 12.0f;
    }
    else if (!Q_stricmp(channel, "cover"))
    {
        cat = JB_CR_RADIO_COVER;
        radius = 900.0f;
        cooldown = 10.0f;
    }
    else if (!Q_stricmp(channel, "hold"))
    {
        cat = JB_CR_RADIO_HOLD;
        is_global = true;
        radius = 1800.0f;
        cooldown = 24.0f;
    }
    else if (!Q_stricmp(channel, "icenemy") || !Q_stricmp(channel, "kill"))
    {
        cat = JB_CR_RADIO_ICENEMY;
        radius = 1100.0f;
        cooldown = 12.0f;
    }
    else if (!Q_stricmp(channel, "letsgo"))
    {
        cat = JB_CR_RADIO_LETSGO;
        is_global = true;
        radius = 9999.0f;
        cooldown = 12.0f;
    }
    else if (!Q_stricmp(channel, "clear"))
    {
        cat = JB_CR_RADIO_CLEAR;
        radius = 900.0f;
        cooldown = 10.0f;
    }
    else if (!Q_stricmp(channel, "yes"))
    {
        cat = JB_CR_RADIO_YES;
        radius = 900.0f;
        cooldown = 8.0f;
    }
    else if (!Q_stricmp(channel, "no"))
    {
        cat = JB_CR_RADIO_NO;
        radius = 900.0f;
        cooldown = 8.0f;
    }

    if (is_global_out) *is_global_out = is_global;
    if (radius_out)    *radius_out = radius;
    if (cooldown_out)  *cooldown_out = cooldown;
    return cat;
}

static void jb_cr_record_radio_ring(int team, int cat, edict_t *sender, qboolean from_human,
                                    qboolean is_global, const vec3_t origin, const vec3_t target_origin)
{
    jb_cr_radio_entry_t *ent = &jb_cr_radio_ring[jb_cr_radio_ring_head];
    jb_cr_radio_ring_head = (jb_cr_radio_ring_head + 1) % JB_CR_RADIO_RING;
    ent->team = team;
    ent->category = cat;
    ent->sender = sender;
    ent->from_human = from_human;
    ent->is_global = is_global;
    VectorCopy(origin, ent->origin);
    VectorCopy(target_origin, ent->target_origin);
    ent->time = level.time;
}

qboolean JB_CrashRadioShouldSuppress(edict_t *bot_ent, const char *channel)
{
    qboolean is_global = false;
    float radius = 900.0f, cooldown = 10.0f;
    int cat, team, i;

    if (!bot_ent || !bot_ent->inuse || !bot_ent->client || !channel || !channel[0])
        return false;
    team = bot_ent->client->pers.team;
    if (team != 1 && team != 2)
        return false;

    cat = jb_cr_channel_to_cat(channel, &is_global, &radius, &cooldown);
    if (cat == JB_CR_RADIO_NONE)
        return false;

    for (i = 0; i < JB_CR_RADIO_RING; i++)
    {
        const jb_cr_radio_entry_t *e = &jb_cr_radio_ring[i];
        float age;
        if (e->team != team || e->category != cat || e->time <= 0.0f)
            continue;
        age = level.time - e->time;
        if (age < 0.0f || age > cooldown)
            continue;
        if (e->is_global || is_global)
            return true;
        if (jb_cr_dist3d(bot_ent->s.origin, e->origin) <= radius ||
            jb_cr_dist3d(bot_ent->s.origin, e->target_origin) <= radius)
            return true;
    }
    return false;
}

void JB_CrashOnBombPlanted(edict_t *planter, edict_t *bomb_ent)
{
    int i;
    int mc = (maxclients && maxclients->value > 0) ? (int)maxclients->value : 0;
    vec3_t bpos;
    if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;

    if (bomb_ent)
        VectorCopy(bomb_ent->s.origin, bpos);
    else if (planter)
        VectorCopy(planter->s.origin, bpos);
    else
        VectorClear(bpos);

    /* Record global objective alert in both teams' radio ring buffers so bots share awareness without spam */
    jb_cr_record_radio_ring(1, JB_CR_RADIO_BOMB_PLANTED, planter, false, true, bpos, bpos);
    jb_cr_record_radio_ring(2, JB_CR_RADIO_BOMB_PLANTED, planter, false, true, bpos, bpos);

    if (planter && planter->client)
        gi.dprintf("Joybots Crash: %s planted the bomb!\n", planter->client->pers.netname);
    if (planter && JB_IsBot(planter))
    {
        jb_bot_t *pb = JB_GetBot(planter);
        if (pb)
        {
            pb->cr_planting = false;
            pb->cr_plants_done++;
            JB_QueueTaunt(planter, JB_T_CR_PLANT, 0.65f);
        }
    }

    /* Immediately wake all alive bots on both teams to rotate / defend planted bomb */
    for (i = 0; i < mc; i++)
    {
        jb_bot_t *b = &jb_bots[i];
        if (!b->active) continue;
        b->goal_lock_until = 0.0f;
        b->next_goal_time = level.time + 0.05f;
    }
}

void JB_CrashOnBombDefused(edict_t *defuser)
{
    if (defuser && defuser->client)
        gi.dprintf("Joybots Crash: %s defused the bomb!\n", defuser->client->pers.netname);
    if (defuser && JB_IsBot(defuser))
    {
        jb_bot_t *db = JB_GetBot(defuser);
        if (db)
        {
            db->cr_defusing = false;
            db->cr_defuses_done++;
            JB_QueueTaunt(defuser, JB_T_CR_DEFUSE, 0.85f);
        }
    }
}

void JB_CrashOnRadio(edict_t *sender, const char *channel)
{
    int team, ord = JB_CR_RADIO_NONE, i;
    int mc = (maxclients && maxclients->value > 0) ? (int)maxclients->value : 0;
    qboolean from_human, is_global = false;
    float radius = 900.0f, cooldown = 10.0f;
    vec3_t fwd, target_origin;

    if (!sender || !sender->inuse || !sender->client || !channel || !channel[0])
        return;
    team = sender->client->pers.team;
    if (team != 1 && team != 2)
        return;

    ord = jb_cr_channel_to_cat(channel, &is_global, &radius, &cooldown);
    if (ord == JB_CR_RADIO_NONE)
        return;

    from_human = !JB_IsBot(sender);
    AngleVectors(sender->client->v_angle, fwd, NULL, NULL);
    VectorCopy(sender->s.origin, target_origin);
    if (JB_IsBot(sender))
    {
        jb_bot_t *sb = JB_GetBot(sender);
        if (sb && sb->enemy && sb->enemy_lost_time <= 1.0f)
            VectorCopy(sb->enemy_last_pos, target_origin);
        else if (ord == JB_CR_RADIO_ICENEMY)
            VectorMA(sender->s.origin, 260.0f, fwd, target_origin);
    }
    else if (ord == JB_CR_RADIO_ICENEMY)
    {
        VectorMA(sender->s.origin, 260.0f, fwd, target_origin);
    }

    /* Always record into per-team radio ring buffer so teammates in radius absorb & don't repeat it! */
    jb_cr_record_radio_ring(team, ord, sender, from_human, is_global, sender->s.origin, target_origin);

    /* Don't let a bot's own ambient callout overwrite an active human teammate's tactical order */
    if (from_human || !(jb_cr_radio[team].from_human && level.time < jb_cr_radio[team].expire_time))
    {
        if (ord == JB_CR_RADIO_FOLLOW || ord == JB_CR_RADIO_COVER || ord == JB_CR_RADIO_HOLD ||
            ord == JB_CR_RADIO_ICENEMY || ord == JB_CR_RADIO_LETSGO || ord == JB_CR_RADIO_CLEAR)
        {
            jb_cr_radio[team].order = ord;
            jb_cr_radio[team].sender = sender;
            jb_cr_radio[team].from_human = from_human;
            VectorCopy(target_origin, jb_cr_radio[team].pos);
            VectorCopy(fwd, jb_cr_radio[team].fwd);
            jb_cr_radio[team].expire_time = level.time + (from_human ? 16.0f : 9.0f);
        }
    }

    /* Propagate shared tactical awareness to alive teammate bots within radius (or team-wide for human/global) */
    if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;
    {
        float notify_r = (from_human || is_global) ? 2800.0f : radius;
        for (i = 0; i < mc; i++)
        {
            edict_t *e = g_edicts + 1 + i;
            jb_bot_t *b = &jb_bots[i];
            float d_send;
            if (e == sender || !b->active || !JB_ModIsPlayerAlive(e) || e->client->pers.team != team)
                continue;
            d_send = jb_cr_dist3d(e->s.origin, sender->s.origin);
            if (d_send > notify_r)
                continue;

            /* Teammates in radius absorb situational awareness from human OR bot radio callouts */
            if (ord == JB_CR_RADIO_ICENEMY || ord == JB_CR_RADIO_COVER)
            {
                if (!b->enemy || b->enemy_lost_time > 0.0f)
                {
                    VectorCopy(target_origin, b->threat_pos);
                    b->threat_time = level.time;
                }
                if (b->cr_cautious_until < level.time + 2.0f)
                    b->cr_cautious_until = level.time + 2.0f;
            }
            else if (ord == JB_CR_RADIO_HOLD)
            {
                if (b->cr_cautious_until < level.time + 1.8f)
                    b->cr_cautious_until = level.time + 1.8f;
            }

            /* Human teammate orders immediately wake nearby bots to re-evaluate tactical goals */
            if (from_human && !b->cr_planting && !b->cr_defusing)
            {
                b->goal_lock_until = 0.0f;
                b->next_goal_time = 0.0f;
                b->anchor_hold_until = 0.0f;
            }
        }
    }
    (void)cooldown;
}

/* =========================================================================
 * Live Crash Team Sitrep (scans ALL alive humans + bots)
 * ========================================================================= */
void JB_CrashBuildSitrep(edict_t *bot_ent, jb_bot_t *b, jb_crash_sitrep_t *out)
{
    int i, s;
    int mc = (maxclients && maxclients->value > 0) ? (int)maxclients->value : 0;
    int my_team;
    edict_t *armed_bomb, *drop_bomb;

    memset(out, 0, sizeof(*out));
    out->gametype = level.crash_gametype;
    /* Keep round-movement clock anchored at exact end of Crash pre-round hold (3s when crash_round_hold=1, 1s when 0) */
    {
        int hold_frames = Crash_RoundHoldFrames();
        if (level.modeset == STARTINGMATCH)
        {
            jb_cr_move_start_time = level.time + (float)hold_frames * FRAMETIME;
        }
        else if (level.modeset == MATCH && level.startframe > 0 && level.framenum < level.startframe + hold_frames)
        {
            jb_cr_move_start_time = level.time + (float)(level.startframe + hold_frames - level.framenum) * FRAMETIME;
        }
    }
    if (!bot_ent || !bot_ent->client || !g_edicts)
        return;
    my_team = bot_ent->client->pers.team;
    if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;
    (void)b;

    armed_bomb = jb_cr_find_bomb_ent(true, false);
    drop_bomb = jb_cr_find_bomb_ent(false, true);
    out->planted_bomb = armed_bomb;
    out->dropped_bomb = drop_bomb;
    if (armed_bomb)
    {
        float elapsed = (float)(level.framenum - armed_bomb->armframe) * 0.1f;
        VectorCopy(armed_bomb->s.origin, out->bomb_pos);
        out->bomb_fuse_rem = 60.0f - elapsed;
        if (out->bomb_fuse_rem < 0.0f) out->bomb_fuse_rem = 0.0f;
    }
    else if (drop_bomb)
    {
        VectorCopy(drop_bomb->s.origin, out->bomb_pos);
    }

    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        qboolean alive;
        int t;

        if (!e->inuse || !e->client || e->client->pers.connected <= 0)
            continue;
        t = e->client->pers.team;
        if (t != 1 && t != 2)
            continue;

        alive = JB_ModIsPlayerAlive(e);
        if (t == my_team)
        {
            out->total_my++;
            if (alive) out->alive_my++;
        }
        else
        {
            out->total_enemy++;
            if (alive) out->alive_enemy++;
        }

        if (!alive)
            continue;

        if (e->crashType == CRASH_BOMBHOLDER)
        {
            out->bomb_carrier = e;
            out->bomb_carrier_human = !JB_IsBot(e);
        }
        if (e->crashType == CRASH_VIP)
        {
            out->vip_ent = e;
            out->vip_is_human = !JB_IsBot(e);
            VectorCopy(e->s.origin, out->vip_pos);
            out->vip_dist_to_escape = 99999.0f;
            for (s = 0; s < jb_nav.num_cr_vip_zones; s++)
            {
                float d = jb_cr_dist3d(e->s.origin, jb_nav.cr_vip_zones[s].center);
                if (d < out->vip_dist_to_escape)
                    out->vip_dist_to_escape = d;
            }
        }

        if (t == my_team && e != bot_ent)
        {
            if (JB_IsBot(e))
            {
                jb_bot_t *mb = JB_GetBot(e);
                if (mb)
                {
                    if (mb->goal_type == JB_GOAL_CR_DEFUSE || mb->cr_defusing)
                    {
                        out->mates_defusing++;
                        if (!out->defuser_ent) out->defuser_ent = e;
                    }
                    if (mb->goal_type == JB_GOAL_CR_ESCORT_VIP || mb->goal_type == JB_GOAL_CR_ESCORT_BOMBER)
                        out->mates_escorting++;
                    if (mb->goal_type == JB_GOAL_CR_HOLD_SITE &&
                        mb->cr_target_site >= 0 && mb->cr_target_site < jb_nav.num_cr_bomb_sites)
                        out->mates_at_site[mb->cr_target_site]++;
                }
            }
            else
            {
                /* Human teammate live state inference */
                if (armed_bomb && jb_cr_dist3d(e->s.origin, armed_bomb->s.origin) < 72.0f &&
                    (e->deactivate_frame > level.framenum - 10 || jb_cr_holding_weapon(e, "defuse")))
                {
                    out->mates_defusing++;
                    out->defuser_ent = e;
                }
                for (s = 0; s < jb_nav.num_cr_bomb_sites; s++)
                {
                    if (jb_cr_dist3d(e->s.origin, jb_nav.cr_bomb_sites[s].center) < 320.0f)
                        out->mates_at_site[s]++;
                }
            }
        }
    }

    if ((my_team == 1 || my_team == 2) &&
        jb_cr_radio[my_team].order != JB_CR_RADIO_NONE &&
        level.time < jb_cr_radio[my_team].expire_time &&
        jb_cr_radio[my_team].sender &&
        JB_ModIsPlayerAlive(jb_cr_radio[my_team].sender))
    {
        out->radio_order = jb_cr_radio[my_team].order;
        out->radio_sender = jb_cr_radio[my_team].sender;
        VectorCopy(jb_cr_radio[my_team].pos, out->radio_pos);
        out->radio_expire = jb_cr_radio[my_team].expire_time;
    }
}

/* =========================================================================
 * Locked Door (`trigger_unlock`) Check
 * ========================================================================= */
qboolean JB_CrashCheckLockedDoor(edict_t *bot_ent, jb_bot_t *b, edict_t *door_ent)
{
    int i;
    if (!bot_ent || !b || !door_ent || door_ent->key != -1)
        return false;

    for (i = 0; i < jb_nav.num_cr_unlocks; i++)
    {
        if (jb_nav.cr_unlocks[i].door_ent == door_ent &&
            jb_nav.cr_unlocks[i].trig_ent && jb_nav.cr_unlocks[i].trig_ent->inuse)
        {
            VectorCopy(jb_nav.cr_unlocks[i].trig_center, b->cr_unlock_pos);
            b->cr_unlock_until = level.time + 6.0f;
            b->goal_lock_until = 0.0f;
            b->next_goal_time = level.time;
            return true;
        }
    }
    return false;
}

/* =========================================================================
 * Fair Round-Start Spawn-Distance Earshot Sprint Timing
 * (Uses ONLY static enemy team spawn origins + round_elapsed + bot's own
 * legitimate sensory state; NEVER peeks at live enemy coordinates!)
 * ========================================================================= */
float JB_CrashGetRoundElapsed(void)
{
    if (level.time <= jb_cr_move_start_time)
        return 0.0f;
    return level.time - jb_cr_move_start_time;
}

float JB_CrashMinEnemySpawnDist(const vec3_t pos, int my_team)
{
    int enemy_team = (my_team == 1) ? 2 : ((my_team == 2) ? 1 : 0);
    int i;
    float best = 1e9f;

    if (!pos || enemy_team == 0 || jb_cr_num_team_spawns[enemy_team] <= 0)
        return -1.0f;

    for (i = 0; i < jb_cr_num_team_spawns[enemy_team]; i++)
    {
        float d = jb_cr_dist3d(pos, jb_cr_team_spawns[enemy_team][i]);
        if (d < best)
            best = d;
    }
    return best;
}

float JB_CrashFeasibleEnemyDist(const vec3_t pos, int my_team)
{
    float min_d = JB_CrashMinEnemySpawnDist(pos, my_team);
    if (min_d < 0.0f)
        return -1.0f;
    return min_d - (JB_CR_ENEMY_SPRINT_SPD * JB_CrashGetRoundElapsed());
}

qboolean JB_CrashCanSprintOutOfSpawn(const edict_t *bot_ent, const jb_bot_t *b)
{
    int team;
    float feasible_d;

    if (!bot_ent || !bot_ent->client || !b)
        return false;
    team = bot_ent->client->pers.team;
    if (team != 1 && team != 2)
        return false;

    /* Any genuine non-omniscient enemy contact/sound/damage immediately ends blind round-start sprint */
    if (b->enemy != NULL)
        return false;
    if (b->threat_time > 0.0f && (level.time - b->threat_time) < 5.0f)
        return false;
    if (b->last_hurt_time > 0.0f && (level.time - b->last_hurt_time) < 5.0f)
        return false;

    feasible_d = JB_CrashFeasibleEnemyDist(bot_ent->s.origin, team);
    if (feasible_d < 0.0f)
        return false;

    return (feasible_d > JB_CR_FOOTSTEP_EARSHOT) ? true : false;
}

/* =========================================================================
 * Tactical Caution Helpers (Threat Proximity, Teammate Cover, Low Obstacles,
 * Unknown-Level Familiarity & Per-Team Wanderer Assignment)
 * ========================================================================= */
static qboolean jb_cr_point_los(const vec3_t a, const vec3_t b, edict_t *passent)
{
    trace_t tr;
    if (gi.inPVS && !gi.inPVS((vec_t *)a, (vec_t *)b))
        return false;
    tr = gi.trace((vec_t *)a, vec3_origin, vec3_origin, (vec_t *)b, passent, MASK_OPAQUE);
    return (tr.fraction >= 0.96f) ? true : false;
}

int JB_CrashCountCoveringTeammates(const edict_t *bot_ent, const vec3_t point, float radius)
{
    int i, cnt = 0, my_team;
    int mc = (maxclients && maxclients->value > 0) ? (int)maxclients->value : 0;

    if (!bot_ent || !bot_ent->client || !g_edicts)
        return 0;
    my_team = bot_ent->client->pers.team;
    if (my_team != 1 && my_team != 2)
        return 0;
    if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;

    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (e == bot_ent || !JB_ModIsPlayerAlive(e))
            continue;
        if (e->client->pers.team != my_team)
            continue;
        if (jb_cr_dist3d(e->s.origin, point) <= radius)
        {
            /* Exclude a teammate who is themselves defenselessly kneeling to plant/defuse */
            if (JB_IsBot(e))
            {
                jb_bot_t *mb = JB_GetBot(e);
                if (mb && (mb->cr_planting || mb->cr_defusing))
                    continue;
            }
            cnt++;
        }
    }
    return cnt;
}

qboolean JB_CrashHasNearbyEnemyThreat(const edict_t *bot_ent, const jb_bot_t *b, const vec3_t point,
                                      float radius, float *closest_dist_out, qboolean *visible_out)
{
    int i, my_team;
    int mc = (maxclients && maxclients->value > 0) ? (int)maxclients->value : 0;
    float closest = 99999.0f;
    qboolean found = false, vis = false;
    vec3_t my_eye;

    if (closest_dist_out) *closest_dist_out = 99999.0f;
    if (visible_out)      *visible_out = false;
    if (!bot_ent || !bot_ent->client || !g_edicts)
        return false;
    my_team = bot_ent->client->pers.team;
    if (my_team != 1 && my_team != 2)
        return false;
    if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;

    VectorCopy(bot_ent->s.origin, my_eye);
    my_eye[2] += (bot_ent->viewheight > 4) ? (float)bot_ent->viewheight : 18.0f;

    /* 1. Currently tracked enemy (visible or very recently seen near point) */
    if (b && b->enemy && JB_ModIsPlayerAlive(b->enemy))
    {
        float d_pt = jb_cr_dist3d(b->enemy->s.origin, point);
        float d_me = jb_cr_dist3d(b->enemy->s.origin, bot_ent->s.origin);
        float d_min = (d_pt < d_me) ? d_pt : d_me;
        if (b->enemy_lost_time <= 0.0f)
        {
            if (d_min < closest) closest = d_min;
            vis = true;
            found = true;
        }
        else if (d_pt <= radius && (level.time - b->enemy_seen_time) < 5.0f)
        {
            if (d_pt < closest) closest = d_pt;
            found = true;
        }
    }

    /* 2. Recently-seen enemy / acoustic gunfire / radio threat near the site/bomb */
    if (b)
    {
        if (b->enemy_seen_time > 0.0f && (level.time - b->enemy_seen_time) < 5.0f)
        {
            float d = jb_cr_dist3d(b->enemy_last_pos, point);
            if (d <= radius)
            {
                if (d < closest) closest = d;
                found = true;
            }
        }
        if (b->threat_time > 0.0f && (level.time - b->threat_time) < 5.0f)
        {
            float d = jb_cr_dist3d(b->threat_pos, point);
            if (d <= radius)
            {
                if (d < closest) closest = d;
                found = true;
            }
        }
        if (b->last_hurt_time > 0.0f && (level.time - b->last_hurt_time) < 3.0f)
        {
            found = true;
            if (closest > 450.0f) closest = 450.0f;
        }
    }

    /* 3. Scan live enemies directly visible or audibly active right inside the site radius */
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        float d_pt, d_me, d_min;
        vec3_t e_pos;
        qboolean ducked;

        if (!JB_ModIsPlayerAlive(e) || e->client->pers.team == my_team)
            continue;
        if (e->client->pers.team != 1 && e->client->pers.team != 2)
            continue;

        d_pt = jb_cr_dist3d(e->s.origin, point);
        d_me = jb_cr_dist3d(e->s.origin, bot_ent->s.origin);
        d_min = (d_pt < d_me) ? d_pt : d_me;
        if (d_min > radius + 160.0f)
            continue;

        ducked = (e->client->ps.pmove.pm_flags & PMF_DUCKED) ? true : false;
        VectorCopy(e->s.origin, e_pos);
        e_pos[2] += ducked ? 10.0f : 18.0f;

        if (jb_cr_point_los(my_eye, e_pos, (edict_t *)bot_ent))
        {
            if (d_min < closest) closest = d_min;
            vis = true;
            found = true;
        }
        else if (d_pt <= radius * 0.65f)
        {
            float spd2d = (float)sqrt(e->velocity[0] * e->velocity[0] + e->velocity[1] * e->velocity[1]);
            if (e->client->weaponstate == WEAPON_FIRING || (!ducked && spd2d > 155.0f))
            {
                if (d_pt < closest) closest = d_pt;
                found = true;
            }
        }
    }

    /* 4. Teammate shared enemy intel near point (within last 3.5s) */
    for (i = 0; i < mc; i++)
    {
        edict_t *te = g_edicts + 1 + i;
        jb_bot_t *tb;
        if (te == bot_ent || !JB_ModIsPlayerAlive(te) || te->client->pers.team != my_team)
            continue;
        if (!JB_IsBot(te))
            continue;
        tb = JB_GetBot(te);
        if (!tb) continue;
        if (tb->enemy && tb->enemy_lost_time <= 0.5f)
        {
            float d = jb_cr_dist3d(tb->enemy_last_pos, point);
            if (d <= radius)
            {
                if (d < closest) closest = d;
                found = true;
            }
        }
    }

    if (closest_dist_out) *closest_dist_out = closest;
    if (visible_out)      *visible_out = vis;
    return found;
}

qboolean JB_CrashShouldDeferPlant(edict_t *bot_ent, jb_bot_t *b, const jb_crash_sitrep_t *sr, const vec3_t site_pos)
{
    int cover_mates;
    float threat_d = 99999.0f;
    qboolean enemy_vis = false, has_threat;

    if (!bot_ent || !b || !sr)
        return false;
    if (sr->alive_enemy <= 0)
        return false;

    cover_mates = JB_CrashCountCoveringTeammates(bot_ent, site_pos, 500.0f);
    has_threat = JB_CrashHasNearbyEnemyThreat(bot_ent, b, site_pos, 900.0f, &threat_d, &enemy_vis);
    if (!has_threat)
        return false;

    /* Visible enemy: defer & fight if solo, hurt, or enemy is within active firefight range! */
    if (enemy_vis)
    {
        if (cover_mates == 0 && threat_d < 1100.0f)
            return true;
        if (threat_d < 720.0f || (level.time - b->last_hurt_time) < 2.0f)
            return true;
    }

    /* Recent nearby enemy (no direct LOS yet): solo planter sweeps/clears instead of kneeling defenseless! */
    if (cover_mates == 0 && threat_d <= 900.0f)
        return true;

    /* Even with cover, don't kneel if enemy is practically on top of the site or actively hitting us */
    if (threat_d < 360.0f || (level.time - b->last_hurt_time) < 2.0f)
        return true;

    return false;
}

qboolean JB_CrashShouldDeferDefuse(edict_t *bot_ent, jb_bot_t *b, const jb_crash_sitrep_t *sr, const vec3_t bomb_pos)
{
    int cover_mates;
    float threat_d = 99999.0f;
    qboolean enemy_vis = false, has_threat;

    if (!bot_ent || !b || !sr)
        return false;
    if (sr->alive_enemy <= 0)
        return false;

    cover_mates = JB_CrashCountCoveringTeammates(bot_ent, bomb_pos, 500.0f);
    has_threat = JB_CrashHasNearbyEnemyThreat(bot_ent, b, bomb_pos, 900.0f, &threat_d, &enemy_vis);

    /* Desperate last-second override (< 8.0s fuse): stick if no enemy has clear LOS, OR if covered! */
    if (sr->bomb_fuse_rem < 8.0f)
    {
        if (!enemy_vis)
            return false;
        if (cover_mates >= 1 && (level.time - b->last_hurt_time) >= 1.5f)
            return false;
        return true;
    }

    if (!has_threat)
        return false;

    /* Visible enemy with plenty of fuse: abort/defer and clear threat first! */
    if (enemy_vis)
    {
        if (cover_mates == 0)
            return true;
        if (threat_d < 520.0f || (level.time - b->last_hurt_time) < 2.0f)
            return true;
    }

    /* Recently spotted/heard enemy in site area without cover -> sweep/clear first! */
    if (cover_mates == 0 && threat_d <= 900.0f)
        return true;

    /* Covered defuser: still abort if enemy is right on top of bomb or shooting us directly */
    if (threat_d < 340.0f || (level.time - b->last_hurt_time) < 2.0f)
        return true;

    return false;
}

/* Classify waist-high / low obstacle cover between bot and enemy:
 *   0 = open / no low obstacle immediately in front
 *   1 = low obstacle blocks waist/legs while crouched eye still clears to enemy -> crouch-fire!
 *   2 = waist-high obstacle blocks crouched eye while standing eye clears over it -> peek/duck! */
int JB_CrashClassifyLowCover(edict_t *bot_ent, const edict_t *enemy)
{
    vec3_t to_e, waist_s, waist_e, crouch_s, stand_s, targ;
    float dist, probe_d;
    trace_t tr_w, tr_c, tr_s;
    qboolean ducked_e;

    if (!bot_ent || !enemy || !bot_ent->groundentity)
        return 0;

    VectorSubtract(enemy->s.origin, bot_ent->s.origin, to_e);
    dist = VectorLength(to_e);
    if (dist < 110.0f || dist > 1400.0f)
        return 0;

    to_e[2] = 0.0f;
    if (VectorNormalize(to_e) < 0.1f)
        return 0;

    probe_d = (dist - 32.0f < 135.0f) ? (dist - 32.0f) : 135.0f;
    if (probe_d < 28.0f)
        return 0;

    VectorCopy(bot_ent->s.origin, waist_s);
    waist_s[2] += 4.0f;
    VectorMA(waist_s, probe_d, to_e, waist_e);
    tr_w = gi.trace(waist_s, vec3_origin, vec3_origin, waist_e, bot_ent, MASK_SOLID);
    if (tr_w.fraction >= 1.0f || tr_w.startsolid || tr_w.ent == enemy || (tr_w.fraction * probe_d) < 18.0f)
        return 0;

    ducked_e = (enemy->client && (enemy->client->ps.pmove.pm_flags & PMF_DUCKED)) ? true : false;
    VectorCopy(enemy->s.origin, targ);
    targ[2] += ducked_e ? 10.0f : 18.0f;

    VectorCopy(bot_ent->s.origin, crouch_s);
    crouch_s[2] += 14.0f;
    tr_c = gi.trace(crouch_s, vec3_origin, vec3_origin, targ, bot_ent, MASK_OPAQUE);
    if (tr_c.fraction >= 0.96f)
        return 1; /* Low cover blocks lower body while crouched eye clears -> crouch-fire! */

    VectorCopy(bot_ent->s.origin, stand_s);
    stand_s[2] += 22.0f;
    tr_s = gi.trace(stand_s, vec3_origin, vec3_origin, targ, bot_ent, MASK_OPAQUE);
    if (tr_s.fraction >= 0.96f)
        return 2; /* Waist-high cover blocks crouch, clears standing -> peek-shoot & duck behind cover! */

    return 0;
}

/* Probe nearby cover / corner (88..152u) that breaks enemy LOS from crouched height */
qboolean JB_CrashFindNearbyCover(edict_t *bot_ent, const edict_t *enemy, vec3_t out_pos)
{
    static const float ang_offs[8] = { 90.0f, -90.0f, 125.0f, -125.0f, 155.0f, -155.0f, 180.0f, 60.0f };
    static const float dists[2] = { 88.0f, 152.0f };
    vec3_t to_e, e_eye, mins, maxs;
    float base_yaw;
    int r, i;

    if (!bot_ent || !enemy)
        return false;

    VectorSubtract(enemy->s.origin, bot_ent->s.origin, to_e);
    to_e[2] = 0.0f;
    if (VectorLength(to_e) < 36.0f)
        return false;
    base_yaw = (float)(atan2(to_e[1], to_e[0]) * (180.0 / 3.14159265358979323846));

    VectorCopy(enemy->s.origin, e_eye);
    e_eye[2] += (enemy->viewheight > 4) ? (float)enemy->viewheight : 20.0f;
    VectorSet(mins, -15.0f, -15.0f, -20.0f);
    VectorSet(maxs, 15.0f, 15.0f, 28.0f);

    for (r = 0; r < 2; r++)
    {
        for (i = 0; i < 8; i++)
        {
            float rad = (base_yaw + ang_offs[i]) * (float)(3.14159265358979323846 / 180.0);
            vec3_t cand, cand_eye;
            trace_t move_tr, los_tr;

            cand[0] = bot_ent->s.origin[0] + (float)cos(rad) * dists[r];
            cand[1] = bot_ent->s.origin[1] + (float)sin(rad) * dists[r];
            cand[2] = bot_ent->s.origin[2];

            move_tr = gi.trace(bot_ent->s.origin, mins, maxs, cand, bot_ent, MASK_PLAYERSOLID);
            if (move_tr.fraction < 0.55f || move_tr.startsolid)
                continue;
            VectorCopy(move_tr.endpos, cand);

            /* Avoid stepping into water or off a steep ledge */
            if (bot_ent->waterlevel == 0)
            {
                vec3_t down;
                trace_t dtr;
                VectorSet(down, cand[0], cand[1], cand[2] - 120.0f);
                dtr = gi.trace(cand, tv(-10.0f, -10.0f, -2.0f), tv(10.0f, 10.0f, 2.0f),
                               down, bot_ent, MASK_SOLID | MASK_WATER);
                if (dtr.fraction >= 0.99f || (dtr.contents & MASK_WATER) ||
                    (gi.pointcontents && (gi.pointcontents(dtr.endpos) & MASK_WATER)))
                    continue;
            }

            VectorCopy(cand, cand_eye);
            cand_eye[2] += 14.0f; /* Check crouched cover concealment */
            los_tr = gi.trace(cand_eye, vec3_origin, vec3_origin, e_eye, bot_ent, MASK_OPAQUE);
            if (los_tr.fraction < 0.95f)
            {
                VectorCopy(cand, out_pos);
                return true;
            }
        }
    }
    return false;
}

/* Unknown-level familiarity detector: true when map is sparsely mapped or lightly explored */
qboolean JB_CrashIsMapUnfamiliar(void)
{
    int i, low_vis = 0, total_vis = 0;

    if (!jb_nav.nodes || jb_nav.num_nodes < 100)
        return true;

    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        if (jb_nav.nodes[i].visits <= 1)
            low_vis++;
        total_vis += (int)jb_nav.nodes[i].visits;
    }

    if (((float)low_vis / (float)jb_nav.num_nodes) > 0.50f)
        return true;
    if (!jb_nav.loaded_nod && ((float)total_vis / (float)jb_nav.num_nodes) < 2.0f)
        return true;
    return false;
}

/* Assign at least 1 alive non-VIP, non-bomb-carrier explorer ("wanderer") per team on unfamiliar maps */
static void jb_cr_update_team_wanderer(int team, const jb_crash_sitrep_t *sr)
{
    int i, mc = (maxclients && maxclients->value > 0) ? (int)maxclients->value : 0;
    int alive_team = 0, cur_wanderer = -1, best_slot = -1;
    float best_sc = -1e9f;

    if ((team != 1 && team != 2) || !g_edicts)
        return;
    if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;

    if (!JB_CrashIsMapUnfamiliar())
    {
        for (i = 0; i < mc; i++)
        {
            edict_t *e = g_edicts + 1 + i;
            if (jb_bots[i].active && e->inuse && e->client && e->client->pers.team == team)
                jb_bots[i].cr_is_wanderer = false;
        }
        return;
    }

    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (JB_ModIsPlayerAlive(e) && e->client->pers.team == team)
            alive_team++;
    }

    /* Require >= 3 alive on Crash Squad in VIP mode (VIP + >=1 escort + wanderer), >= 2 in Bomb, >= 1 in DM
     * so the VIP is NEVER abandoned by its sole bodyguard on an unfamiliar map! */
    {
        int min_team = 2;
        if (sr && sr->gametype == DM_MAP)
            min_team = 1;
        else if (sr && sr->gametype == VIP_MAP && team == 1 && sr->vip_ent)
            min_team = 3;
        else if (sr && sr->gametype == VIP_MAP && team == 2)
            min_team = 4; /* Keep Mafia focused on defending VIP exits & intercepting VIP! */
        if (alive_team < min_team)
        {
            for (i = 0; i < mc; i++)
            {
                edict_t *e = g_edicts + 1 + i;
                if (jb_bots[i].active && e->inuse && e->client && e->client->pers.team == team)
                    jb_bots[i].cr_is_wanderer = false;
            }
            return;
        }
    }

    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        jb_bot_t *ob = &jb_bots[i];
        qboolean eligible;
        if (!ob->active || !e->inuse || !e->client || e->client->pers.team != team)
            continue;
        eligible = (JB_ModIsPlayerAlive(e) &&
                    e->crashType == CRASH_NORMAL &&
                    !ob->cr_planting && !ob->cr_defusing) ? true : false;
        if (!eligible)
        {
            ob->cr_is_wanderer = false;
            continue;
        }
        if (ob->cr_is_wanderer)
        {
            if (cur_wanderer < 0)
                cur_wanderer = i;
            else
                ob->cr_is_wanderer = false;
        }
        {
            float sc = ob->profile.dm_roam_bias + (1.0f - ob->profile.cr_patience) * 0.65f - (float)i * 0.001f;
            if (sc > best_sc)
            {
                best_sc = sc;
                best_slot = i;
            }
        }
    }

    if (cur_wanderer < 0 && best_slot >= 0)
        jb_bots[best_slot].cr_is_wanderer = true;
}

/* =========================================================================
 * Continuous Utility Tactical Goal Selection (Bomb + VIP + Human Radio)
 * ========================================================================= */
static qboolean jb_cr_pick_overwatch_point(const vec3_t anchor, float min_r, float max_r,
                                           const jb_bot_t *b, vec3_t out_pos)
{
    int i, best = -1;
    float best_sc = -1e9f;

    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        const jb_node_t *nd = &jb_nav.nodes[i];
        float d, sc;
        trace_t tr;
        vec3_t eye, targ;

        if (nd->type == JB_NODE_AIR || nd->type == JB_NODE_LADDER)
            continue;
        d = jb_cr_dist3d(nd->origin, anchor);
        if (d < min_r || d > max_r)
            continue;

        VectorCopy(nd->origin, eye);
        eye[2] += 22.0f;
        VectorCopy(anchor, targ);
        targ[2] += 16.0f;
        tr = gi.trace(eye, vec3_origin, vec3_origin, targ, NULL, MASK_OPAQUE);
        sc = (tr.fraction >= 0.96f) ? 60.0f : 0.0f;
        sc -= (float)fabs(d - 0.5f * (min_r + max_r)) * 0.12f;
        sc += (nd->origin[2] - anchor[2]) * 0.15f;
        sc += (float)sin((double)(i * 1.73f + b->decision_seed)) * 12.0f;

        if (sc > best_sc)
        {
            best_sc = sc;
            best = i;
        }
    }

    if (best >= 0)
    {
        VectorCopy(jb_nav.nodes[best].origin, out_pos);
        return true;
    }
    VectorCopy(anchor, out_pos);
    return false;
}

static qboolean jb_cr_pick_persona_zone(const jb_bot_t *b, vec3_t out_pos)
{
    int i;
    float best_sc = -1.0f;
    const jb_persona_t *p = &b->profile;

    for (i = 0; i < p->cr_num_zones; i++)
    {
        const jb_map_zone_t *z = &p->cr_zones[i];
        float sc;
        if (Q_stricmp(z->mapname, level.mapname) != 0)
            continue;
        sc = z->weight + random() * 0.25f;
        if (sc > best_sc)
        {
            best_sc = sc;
            out_pos[0] = z->x;
            out_pos[1] = z->y;
            out_pos[2] = z->z;
        }
    }
    return (best_sc > 0.0f);
}

qboolean JB_CrashSelectGoal(edict_t *bot_ent, jb_bot_t *b, const jb_crash_sitrep_t *sr)
{
    const jb_persona_t *p = &b->profile;
    int my_team = bot_ent->client->pers.team;
    int s;
    vec3_t target_pos;
    int goal = JB_GOAL_EXPLORE;
    edict_t *goal_ent = NULL;
    float lock_dur = 2.5f;

    /* Pacifist full-map exploration debug mode: skip all Crash combat/site/objective goals! */
    if (JB_IsExplorePacifist())
    {
        JB_ClearFlankState(b);
        b->cr_planting = false;
        b->cr_defusing = false;
        b->cr_target_site = -1;
        b->anchor_hold_until = 0.0f;
        return false;
    }

    /* Keep per-team unknown-level explorer ("wanderer") assignment fresh */
    jb_cr_update_team_wanderer(my_team, sr);

    /* 0. Locked door detour (`trigger_unlock`) */
    if (level.time < b->cr_unlock_until)
    {
        if (jb_cr_dist2d(bot_ent->s.origin, b->cr_unlock_pos) < 36.0f)
        {
            b->cr_unlock_until = 0.0f;
        }
        else
        {
            b->goal_type = JB_GOAL_EXPLORE;
            b->goal_ent = NULL;
            b->goal_item_idx = -1;
            VectorCopy(b->cr_unlock_pos, b->goal_pos);
            b->goal_lock_until = level.time + 1.2f;
            return true;
        }
    }

    /* 1. Active human (or VIP/Bomber) radio orders (follow / cover / hold / icenemy) for teammates */
    if (sr->radio_order != JB_CR_RADIO_NONE &&
        sr->radio_sender && sr->radio_sender != bot_ent &&
        (jb_cr_radio[my_team].from_human || sr->radio_sender->crashType != CRASH_NORMAL) &&
        bot_ent->crashType == CRASH_NORMAL &&
        !b->cr_planting && !b->cr_defusing)
    {
        float d_rad = jb_cr_dist3d(bot_ent->s.origin, sr->radio_sender->s.origin);
        if (d_rad < 2800.0f)
        {
            if (sr->radio_order == JB_CR_RADIO_FOLLOW || sr->radio_order == JB_CR_RADIO_COVER)
            {
                vec3_t fwd, side, spot;
                float off = (sr->radio_order == JB_CR_RADIO_FOLLOW) ? -120.0f : 110.0f;
                AngleVectors(sr->radio_sender->client->v_angle, fwd, side, NULL);
                VectorMA(sr->radio_sender->s.origin, off, fwd, spot);
                VectorMA(spot, ((bot_ent - g_edicts) & 1) ? 72.0f : -72.0f, side, spot);
                b->goal_type = (sr->gametype == VIP_MAP) ? JB_GOAL_CR_ESCORT_VIP : JB_GOAL_CR_ESCORT_BOMBER;
                b->goal_ent = sr->radio_sender;
                b->goal_item_idx = -1;
                VectorCopy(spot, b->goal_pos);
                b->goal_lock_until = level.time + 1.8f;
                b->cr_radio_obeyed++;
                return true;
            }
            if (sr->radio_order == JB_CR_RADIO_HOLD && d_rad < 1200.0f)
            {
                b->goal_type = JB_GOAL_CR_HOLD_SITE;
                b->goal_ent = NULL;
                b->goal_item_idx = -1;
                VectorCopy(bot_ent->s.origin, b->goal_pos);
                b->anchor_hold_until = level.time + 6.0f;
                b->goal_lock_until = level.time + 3.0f;
                b->cr_radio_obeyed++;
                return true;
            }
            if (sr->radio_order == JB_CR_RADIO_ICENEMY && d_rad < 2000.0f && !sr->planted_bomb)
            {
                b->goal_type = JB_GOAL_HUNT;
                b->goal_ent = NULL;
                b->goal_item_idx = -1;
                VectorCopy(sr->radio_pos, b->goal_pos);
                b->goal_lock_until = level.time + 2.5f;
                b->cr_radio_obeyed++;
                return true;
            }
        }
    }

    /* 1a. Sustained defensive hold commitment after calling "Hold this ground":
     *     Once a bot calls "hold", genuinely hold that ground until the hold timer expires
     *     (broken ONLY by active combat, urgent bomb defuse/dropped-bomb recovery, or VIP under fire)! */
    if (level.time < b->cr_hold_callout_until && bot_ent->crashType == CRASH_NORMAL &&
        !b->cr_planting && !b->cr_defusing)
    {
        qboolean urgent_break = false;
        if (b->enemy && b->enemy_lost_time <= 0.0f)
            urgent_break = true;
        else if (sr->gametype == BOMB_MAP && my_team == 1 && sr->planted_bomb &&
                 (sr->mates_defusing == 0 || sr->bomb_fuse_rem < 18.0f))
            urgent_break = true;
        else if (sr->gametype == BOMB_MAP && my_team == 2 && sr->dropped_bomb && !sr->planted_bomb &&
                 jb_cr_dist3d(bot_ent->s.origin, sr->dropped_bomb->s.origin) < 420.0f)
            urgent_break = true;
        else if (sr->gametype == VIP_MAP && my_team == 1 && jb_cr_vip_attacker &&
                 (level.time - jb_cr_vip_hurt_time) < 4.0f && JB_ModIsPlayerAlive(jb_cr_vip_attacker))
            urgent_break = true;

        if (urgent_break)
        {
            b->cr_hold_callout_until = 0.0f;
        }
        else
        {
            if (b->goal_type != JB_GOAL_CR_GUARD_BOMB && b->goal_type != JB_GOAL_CR_COVER_DEFUSE)
                b->goal_type = JB_GOAL_CR_HOLD_SITE;
            b->goal_item_idx = -1;
            VectorCopy(b->cr_hold_callout_pos, b->goal_pos);
            b->anchor_hold_until = b->cr_hold_callout_until;
            b->goal_lock_until = level.time + 1.5f;
            return true;
        }
    }

    /* 1b. Unknown-level explorer ("wanderer") role:
     *     When the level isn't well known yet, at least 1 non-VIP, non-bomber bot per team explores
     *     low-visit / unexplored areas and alternate corridors (still fighting enemies encountered,
     *     and yielding for urgent < 18s bomb defuse or close dropped-bomb recovery!). */
    if (b->cr_is_wanderer && bot_ent->crashType == CRASH_NORMAL && !b->cr_planting && !b->cr_defusing)
    {
        qboolean urgent_obj = false;
        if (sr->gametype == BOMB_MAP && my_team == 1 && sr->planted_bomb &&
            (sr->bomb_fuse_rem < 18.0f || (sr->mates_defusing == 0 && sr->alive_my <= 2)))
            urgent_obj = true;
        if (sr->gametype == BOMB_MAP && my_team == 2 && sr->dropped_bomb && !sr->planted_bomb &&
            jb_cr_dist3d(bot_ent->s.origin, sr->dropped_bomb->s.origin) < 420.0f)
            urgent_obj = true;

        if (!urgent_obj)
        {
            int exp_node = JB_NavPickExplorationNode(bot_ent, b);
            b->goal_type = JB_GOAL_EXPLORE;
            b->goal_ent = NULL;
            b->goal_item_idx = -1;
            if (exp_node >= 0 && jb_nav.nodes && exp_node < jb_nav.num_nodes)
            {
                VectorCopy(jb_nav.nodes[exp_node].origin, b->goal_pos);
                b->goal_lock_until = level.time + 3.2f;
                return true;
            }
            /* Day-0 empty graph: fall back to jb_brain.c frontier curiosity explorer */
            return false;
        }
    }

    /* =====================================================================
     * BOMB SCENARIO (BOMB_MAP)
     * ===================================================================== */
    if (sr->gametype == BOMB_MAP && JB_BehavEnabled(JB_BEHAV_CR_BOMB) && jb_nav.num_cr_bomb_sites > 0)
    {
        if (my_team == 2) /* Crenshaw Mafia (Attackers / Planters) */
        {
            /* 1) Dropped bomb recovery -> top priority! */
            if (sr->dropped_bomb && !sr->planted_bomb)
            {
                b->goal_type = JB_GOAL_CR_RETRIEVE_BOMB;
                b->goal_ent = sr->dropped_bomb;
                b->goal_item_idx = -1;
                VectorCopy(sr->dropped_bomb->s.origin, b->goal_pos);
                b->goal_lock_until = level.time + 1.5f;
                return true;
            }

            /* 2) Bomb already planted -> guard bomb & deny defusers (back off < 6s fuse!) */
            if (sr->planted_bomb)
            {
                vec3_t gpos;
                float min_r = (sr->bomb_fuse_rem < 6.0f) ? 440.0f : 180.0f;
                float max_r = (sr->bomb_fuse_rem < 6.0f) ? 760.0f : 480.0f;
                jb_cr_pick_overwatch_point(sr->bomb_pos, min_r, max_r, b, gpos);
                b->goal_type = JB_GOAL_CR_GUARD_BOMB;
                b->goal_ent = sr->planted_bomb;
                b->goal_item_idx = -1;
                VectorCopy(gpos, b->goal_pos);
                b->goal_lock_until = level.time + 2.2f;
                return true;
            }

            /* 3) Bomb Carrier -> clear nearby solo site threat first, else navigate to chosen trigger_bomb site and plant! */
            if (bot_ent->crashType == CRASH_BOMBHOLDER)
            {
                if (level.time < b->cr_site_sweep_until && b->threat_time > 0.0f &&
                    (level.time - b->threat_time) < 6.0f)
                {
                    b->goal_type = JB_GOAL_HUNT;
                    b->goal_ent = NULL;
                    b->goal_item_idx = -1;
                    VectorCopy(b->threat_pos, b->goal_pos);
                    b->goal_lock_until = level.time + 1.2f;
                    return true;
                }
                if (b->cr_target_site < 0 || b->cr_target_site >= jb_nav.num_cr_bomb_sites)
                {
                    int best_s = (jb_cr_team_bomb_site >= 0 && jb_cr_team_bomb_site < jb_nav.num_cr_bomb_sites)
                                 ? jb_cr_team_bomb_site : 0;
                    float best_d = 1e9f;
                    for (s = 0; s < jb_nav.num_cr_bomb_sites; s++)
                    {
                        float d = jb_cr_dist3d(bot_ent->s.origin, jb_nav.cr_bomb_sites[s].center);
                        /* Bias slightly toward team's chosen site while preferring reachable ones */
                        if (s == jb_cr_team_bomb_site) d *= 0.80f;
                        if (d < best_d) { best_d = d; best_s = s; }
                    }
                    b->cr_target_site = best_s;
                    jb_cr_team_bomb_site = best_s;
                }

                b->goal_type = JB_GOAL_CR_PLANT;
                b->goal_ent = jb_nav.cr_bomb_sites[b->cr_target_site].ent;
                b->goal_item_idx = -1;
                JB_CrashResolveSiteTarget(bot_ent, &jb_nav.cr_bomb_sites[b->cr_target_site],
                                          b->goal_pos, NULL, NULL);
                b->goal_lock_until = level.time + 2.5f;
                return true;
            }

            /* 4) Non-carrier Mafia -> entry-frag ahead of bomber OR launch partnered alternate-route flank! */
            {
                int site = (jb_cr_team_bomb_site >= 0 && jb_cr_team_bomb_site < jb_nav.num_cr_bomb_sites)
                           ? jb_cr_team_bomb_site : 0;

                if (b->goal_type == JB_GOAL_FLANK && JB_StepFlankGoal(bot_ent, b))
                    return true;

                /* Once bomber has >=1 escort on main push, extra/flanking Mafia pair up on an alternate lane! */
                if (sr->alive_my >= 3 && sr->mates_escorting >= 1 &&
                    (p->cr_aggression >= 0.48f || p->dm_roam_bias >= 0.48f || sr->mates_escorting >= 2))
                {
                    if (JB_TryAssignFlankDuo(bot_ent, b, jb_nav.cr_bomb_sites[site].center, 16.0f))
                        return true;
                }

                if (sr->bomb_carrier && sr->bomb_carrier != bot_ent)
                {
                    vec3_t to_site, lead;
                    float d_bs;
                    VectorSubtract(jb_nav.cr_bomb_sites[site].center, sr->bomb_carrier->s.origin, to_site);
                    d_bs = VectorNormalize(to_site);
                    if (d_bs > 240.0f && p->cr_aggression < 0.72f)
                    {
                        VectorMA(sr->bomb_carrier->s.origin, 180.0f, to_site, lead);
                        VectorCopy(lead, target_pos);
                    }
                    else
                    {
                        VectorCopy(jb_nav.cr_bomb_sites[site].center, target_pos);
                    }
                }
                else
                {
                    VectorCopy(jb_nav.cr_bomb_sites[site].center, target_pos);
                }

                b->goal_type = JB_GOAL_CR_ESCORT_BOMBER;
                b->goal_ent = sr->bomb_carrier;
                b->goal_item_idx = -1;
                VectorCopy(target_pos, b->goal_pos);
                b->goal_lock_until = level.time + 2.0f;
                return true;
            }
        }
        else if (my_team == 1) /* Crash Squad (Defenders / Defusers) */
        {
            /* 1) Bomb planted -> immediate retake & 1 defuser + cover teammates! */
            if (sr->planted_bomb)
            {
                qboolean should_defuse = false;
                float my_d = jb_cr_dist3d(bot_ent->s.origin, sr->bomb_pos);

                if (b->cr_defusing || b->goal_type == JB_GOAL_CR_DEFUSE)
                {
                    should_defuse = true;
                }
                else if (sr->mates_defusing == 0)
                {
                    /* Check if we are the highest-priority alive Crash bot to claim defuse */
                    int i;
                    int mc = (maxclients && maxclients->value > 0) ? (int)maxclients->value : 0;
                    float my_sc = (1200.0f - my_d) + p->cr_defuse_drive * 220.0f;
                    qboolean i_am_best = true;
                    if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;
                    for (i = 0; i < mc; i++)
                    {
                        edict_t *e = g_edicts + 1 + i;
                        jb_bot_t *ob;
                        float od, osc;
                        if (e == bot_ent || !JB_ModIsPlayerAlive(e) || e->client->pers.team != 1)
                            continue;
                        if (!JB_IsBot(e))
                            continue;
                        ob = JB_GetBot(e);
                        if (!ob) continue;
                        od = jb_cr_dist3d(e->s.origin, sr->bomb_pos);
                        osc = (1200.0f - od) + ob->profile.cr_defuse_drive * 220.0f;
                        if (osc > my_sc + 15.0f)
                        {
                            i_am_best = false;
                            break;
                        }
                    }
                    if (i_am_best || sr->alive_my <= 1 || sr->bomb_fuse_rem < 16.0f)
                        should_defuse = true;
                }

                if (should_defuse)
                {
                    if (level.time < b->cr_site_sweep_until && sr->bomb_fuse_rem >= 10.0f &&
                        b->threat_time > 0.0f && (level.time - b->threat_time) < 6.0f)
                    {
                        b->goal_type = JB_GOAL_HUNT;
                        b->goal_ent = NULL;
                        b->goal_item_idx = -1;
                        VectorCopy(b->threat_pos, b->goal_pos);
                        b->goal_lock_until = level.time + 1.2f;
                        return true;
                    }
                    b->goal_type = JB_GOAL_CR_DEFUSE;
                    b->goal_ent = sr->planted_bomb;
                    b->goal_item_idx = -1;
                    VectorCopy(sr->bomb_pos, b->goal_pos);
                    b->goal_lock_until = level.time + 2.0f;
                    return true;
                }
                else
                {
                    vec3_t cov_pos;
                    jb_cr_pick_overwatch_point(sr->bomb_pos, 150.0f, 380.0f, b, cov_pos);
                    b->goal_type = JB_GOAL_CR_COVER_DEFUSE;
                    b->goal_ent = sr->planted_bomb;
                    b->goal_item_idx = -1;
                    VectorCopy(cov_pos, b->goal_pos);
                    b->goal_lock_until = level.time + 1.8f;
                    return true;
                }
            }

            /* 2) Pre-plant -> keep 1-2 Crash Squad site anchors while letting other teammates roam & partner-flank! */
            {
                int total_site_anchors = 0;
                int max_anchors = (jb_nav.num_cr_bomb_sites >= 2 && sr->alive_my >= 3) ? 2 : 1;
                qboolean already_anchoring = (b->goal_type == JB_GOAL_CR_HOLD_SITE &&
                                              b->cr_target_site >= 0 && b->cr_target_site < jb_nav.num_cr_bomb_sites)
                                             ? true : false;
                qboolean should_roam = false;
                vec3_t roam_pos;

                if (b->goal_type == JB_GOAL_FLANK && JB_StepFlankGoal(bot_ent, b))
                    return true;

                for (s = 0; s < jb_nav.num_cr_bomb_sites; s++)
                    total_site_anchors += sr->mates_at_site[s];

                if (sr->alive_my >= 2)
                {
                    if (total_site_anchors >= max_anchors)
                        should_roam = true;
                    else if (!already_anchoring && total_site_anchors >= 1 && sr->alive_my >= 3 &&
                             p->cr_aggression >= 0.56f && p->cr_patience < 0.62f)
                        should_roam = true;
                }

                if (should_roam)
                {
                    qboolean have_roam_target = false;
                    int roam_goal_type = JB_GOAL_EXPLORE;

                    b->cr_target_site = -1;
                    b->anchor_hold_until = 0.0f;

                    /* Roam priority 1: flank/hunt a recent enemy threat or teammate contact */
                    if (b->threat_time > 0.0f && (level.time - b->threat_time) < 8.0f &&
                        jb_cr_dist3d(bot_ent->s.origin, b->threat_pos) > 140.0f)
                    {
                        VectorCopy(b->threat_pos, roam_pos);
                        roam_goal_type = JB_GOAL_HUNT;
                        have_roam_target = true;
                    }
                    else
                    {
                        int ti, mc_t = (maxclients && maxclients->value > 0) ? (int)maxclients->value : 0;
                        if (mc_t > MAX_CLIENTS) mc_t = MAX_CLIENTS;
                        for (ti = 0; ti < mc_t; ti++)
                        {
                            edict_t *te = g_edicts + 1 + ti;
                            jb_bot_t *tb;
                            if (te == bot_ent || !JB_ModIsPlayerAlive(te) || te->client->pers.team != 1 || !JB_IsBot(te))
                                continue;
                            tb = JB_GetBot(te);
                            if (tb && tb->enemy && tb->enemy_lost_time <= 1.0f)
                            {
                                VectorCopy(tb->enemy_last_pos, roam_pos);
                                roam_goal_type = JB_GOAL_HUNT;
                                have_roam_target = true;
                                break;
                            }
                        }
                    }

                    /* Roam priority 2: push a mined forward chokepoint / mid zone */
                    if (!have_roam_target && jb_cr_pick_persona_zone(b, roam_pos) &&
                        jb_cr_dist3d(bot_ent->s.origin, roam_pos) > 220.0f)
                    {
                        roam_goal_type = JB_GOAL_HUNT;
                        have_roam_target = true;
                    }

                    /* Roam priority 3: patrol/push active map exploration nodes away from bomb sites */
                    if (!have_roam_target)
                    {
                        int exp_node = JB_NavPickExplorationNode(bot_ent, b);
                        if (exp_node >= 0 && jb_nav.nodes && exp_node < jb_nav.num_nodes)
                        {
                            VectorCopy(jb_nav.nodes[exp_node].origin, roam_pos);
                            roam_goal_type = JB_GOAL_EXPLORE;
                            have_roam_target = true;
                        }
                    }

                    /* Prefer partnered alternate-route flanking when multiple Crash Squad roamers are active! */
                    if (have_roam_target && sr->alive_my >= 3 && total_site_anchors >= 1 &&
                        (p->cr_aggression >= 0.45f || p->dm_roam_bias >= 0.45f) &&
                        jb_cr_dist3d(bot_ent->s.origin, roam_pos) > 260.0f)
                    {
                        if (JB_TryAssignFlankDuo(bot_ent, b, roam_pos, 14.0f))
                            return true;
                    }

                    if (have_roam_target)
                    {
                        b->goal_type = roam_goal_type;
                        b->goal_ent = NULL;
                        b->goal_item_idx = -1;
                        VectorCopy(roam_pos, b->goal_pos);
                        b->goal_lock_until = level.time + 3.2f;
                        return true;
                    }
                    /* Empty graph fallback: let jb_brain.c frontier explorer push mid/chokepoints! */
                    return false;
                }

                {
                    int best_s = 0;
                    float best_sc = -1e9f;

                    for (s = 0; s < jb_nav.num_cr_bomb_sites; s++)
                    {
                        float d = jb_cr_dist3d(bot_ent->s.origin, jb_nav.cr_bomb_sites[s].center);
                        float team_need = (sr->mates_at_site[s] == 0) ? 140.0f : (75.0f / (float)(sr->mates_at_site[s] + 1));
                        float sc = team_need * (0.75f + 0.50f * p->cr_patience) - d * 0.045f;
                        sc += (float)sin((double)(s * 2.1f + b->decision_seed)) * 18.0f;
                        if (sc > best_sc)
                        {
                            best_sc = sc;
                            best_s = s;
                        }
                    }

                    b->cr_target_site = best_s;
                    jb_cr_pick_overwatch_point(jb_nav.cr_bomb_sites[best_s].center, 110.0f, 340.0f, b, target_pos);

                    b->goal_type = JB_GOAL_CR_HOLD_SITE;
                    b->goal_ent = jb_nav.cr_bomb_sites[best_s].ent;
                    b->goal_item_idx = -1;
                    VectorCopy(target_pos, b->goal_pos);
                    b->anchor_hold_until = level.time + 4.0f + p->cr_patience * 3.5f;
                    b->goal_lock_until = level.time + 3.0f;
                    return true;
                }
            }
        }
    }

    /* =====================================================================
     * VIP SCENARIO (VIP_MAP)
     * ===================================================================== */
    if (sr->gametype == VIP_MAP && JB_BehavEnabled(JB_BEHAV_CR_VIP) && jb_nav.num_cr_vip_zones > 0)
    {
        /* Pick best VIP extraction zone: strongly prefer a graph-pathable zone over an unreachable one! */
        int best_v = 0;
        float best_vd = 1e9f;
        int my_node = (jb_nav.num_cr_vip_zones > 1)
                      ? JB_NavFindNearestNode(bot_ent->s.origin, 220.0f, false, NULL) : -1;
        for (s = 0; s < jb_nav.num_cr_vip_zones; s++)
        {
            float d = jb_cr_dist3d(bot_ent->s.origin, jb_nav.cr_vip_zones[s].center);
            if (jb_nav.num_cr_vip_zones > 1 && my_node >= 0 && jb_nav.cr_vip_zones[s].node >= 0)
            {
                int tmp_path[JB_MAX_PATH];
                int plen = JB_NavFindPath(b, my_node, jb_nav.cr_vip_zones[s].node, tmp_path, JB_MAX_PATH);
                /* JB_NavFindPath may return a partial frontier path when goal_node is disconnected;
                 * require the path endpoint to actually reach cr_vip_zones[s].node! */
                if (my_node != jb_nav.cr_vip_zones[s].node &&
                    (plen <= 0 || tmp_path[plen - 1] != jb_nav.cr_vip_zones[s].node))
                    d += 8000.0f; /* Unreachable on current nav graph -> prefer pathable extraction zone! */
            }
            if (d < best_vd) { best_vd = d; best_v = s; }
        }

        if (bot_ent->crashType == CRASH_VIP) /* We ARE the VIP! */
        {
            /* Empirical Crash VIP caution: hide behind alive Crash Squad bodyguards unless
             * the escape path is clear / VIP is close to extraction / no teammates remain! */
            int i, alive_guards = 0;
            int mc = (maxclients && maxclients->value > 0) ? (int)maxclients->value : 0;
            vec3_t esc_pos, to_esc, guard_center, lead_guard_pos;
            float vip_to_esc, best_guard_prog = -1e9f, nearest_guard_d = 1e9f;
            edict_t *lead_guard = NULL, *nearest_guard = NULL;
            qboolean enemy_vis = (b->enemy && b->enemy_lost_time <= 0.0f) ? true : false;
            qboolean recent_hurt = ((level.time - b->last_hurt_time) < 3.5f || bot_ent->health < 75) ? true : false;
            qboolean enemy_near_route = false;
            qboolean threat_near_vip = false;
            float threat_d = 99999.0f;

            if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;
            JB_CrashResolveSiteTarget(bot_ent, &jb_nav.cr_vip_zones[best_v], esc_pos, NULL, NULL);
            VectorSubtract(esc_pos, bot_ent->s.origin, to_esc);
            vip_to_esc = VectorNormalize(to_esc);
            VectorClear(guard_center);
            VectorCopy(bot_ent->s.origin, lead_guard_pos);

            for (i = 0; i < mc; i++)
            {
                edict_t *e = g_edicts + 1 + i;
                vec3_t rel;
                float dg, prog;
                if (e == bot_ent || !JB_ModIsPlayerAlive(e) || e->client->pers.team != 1)
                    continue;
                alive_guards++;
                VectorAdd(guard_center, e->s.origin, guard_center);
                dg = jb_cr_dist3d(bot_ent->s.origin, e->s.origin);
                if (dg < nearest_guard_d)
                {
                    nearest_guard_d = dg;
                    nearest_guard = e;
                }
                VectorSubtract(e->s.origin, bot_ent->s.origin, rel);
                prog = DotProduct(rel, to_esc);
                if (prog > best_guard_prog)
                {
                    best_guard_prog = prog;
                    lead_guard = e;
                    VectorCopy(e->s.origin, lead_guard_pos);
                }
            }
            if (alive_guards > 0)
                VectorScale(guard_center, 1.0f / (float)alive_guards, guard_center);

            threat_near_vip = JB_CrashHasNearbyEnemyThreat(bot_ent, b, bot_ent->s.origin, 850.0f, &threat_d, &enemy_vis);
            if (threat_near_vip)
                enemy_near_route = true;
            else
            {
                /* Also check midpoint along VIP -> escape route for known enemy threats */
                vec3_t mid_pt;
                VectorMA(bot_ent->s.origin, vip_to_esc * 0.5f, to_esc, mid_pt);
                if (JB_CrashHasNearbyEnemyThreat(bot_ent, b, mid_pt, 620.0f, NULL, NULL))
                    enemy_near_route = true;
            }

            {
                float round_elapsed = (jb_cr_round_start_time > 0.0f && level.time >= jb_cr_round_start_time)
                                      ? (level.time - jb_cr_round_start_time) : 0.0f;
                qboolean vip_stalled = false;
                qboolean guard_screening_ahead = (lead_guard && best_guard_prog >= 110.0f && nearest_guard_d < 560.0f) ? true : false;
                qboolean urgent_exit;

                /* Track forward progress toward escape so VIP NEVER stalls waiting for idle teammates! */
                if (b->cr_vip_progress_dist <= 0.0f || b->cr_vip_progress_dist > 90000.0f ||
                    vip_to_esc < b->cr_vip_progress_dist - 48.0f)
                {
                    b->cr_vip_progress_dist = vip_to_esc;
                    b->cr_vip_progress_time = level.time;
                }
                else if (level.time - b->cr_vip_progress_time >= 3.5f)
                {
                    vip_stalled = true;
                }

                /* Progressive urgency: commit decisively to exit when alone, close, clear, stalled, or round runs on! */
                urgent_exit = (alive_guards == 0 ||
                               vip_to_esc < 720.0f ||
                               round_elapsed >= 45.0f ||
                               vip_stalled ||
                               !enemy_near_route) ? true : false;

                /* Under direct enemy fire/LOS or hurt with an alive bodyguard: retreat cleanly behind guard! */
                if ((enemy_vis || recent_hurt) && nearest_guard)
                {
                    vec3_t shelter, away;
                    const edict_t *threat_ent = (b->enemy && JB_ModIsPlayerAlive(b->enemy)) ? b->enemy : jb_cr_vip_attacker;
                    if (threat_ent && JB_CrashFindNearbyCover(bot_ent, threat_ent, shelter) &&
                        jb_cr_dist3d(shelter, nearest_guard->s.origin) < nearest_guard_d + 160.0f)
                    {
                        VectorCopy(shelter, b->goal_pos);
                    }
                    else
                    {
                        if (threat_ent)
                            VectorSubtract(nearest_guard->s.origin, threat_ent->s.origin, away);
                        else
                            VectorNegate(to_esc, away);
                        away[2] = 0.0f;
                        if (VectorNormalize(away) < 0.1f)
                            VectorNegate(to_esc, away);
                        VectorMA(nearest_guard->s.origin, 145.0f, away, shelter);
                        shelter[2] = nearest_guard->s.origin[2];
                        VectorCopy(shelter, b->goal_pos);
                    }
                    b->goal_type = JB_GOAL_RETREAT;
                    b->goal_ent = nearest_guard;
                    b->goal_item_idx = -1;
                    b->cr_cautious_until = level.time + 2.0f;
                    b->goal_lock_until = level.time + 1.2f;
                    return true;
                }

                /* Known threat on route ahead while a lead guard is genuinely screening well ahead:
                 * pace closely behind lead guard (ONLY if moving forward toward exit, never backing up!) */
                if (!urgent_exit && guard_screening_ahead && enemy_near_route && best_guard_prog > 140.0f)
                {
                    vec3_t trail_pt;
                    VectorMA(lead_guard_pos, -95.0f, to_esc, trail_pt);
                    trail_pt[2] = lead_guard_pos[2];
                    if (jb_cr_dist3d(trail_pt, esc_pos) < vip_to_esc - 24.0f)
                    {
                        b->goal_type = JB_GOAL_CR_VIP_ESCAPE;
                        b->goal_ent = lead_guard;
                        b->goal_item_idx = -1;
                        VectorCopy(trail_pt, b->goal_pos);
                        b->goal_lock_until = level.time + 1.2f;
                        return true;
                    }
                }

                /* Path ahead is clear (or no guard screening ahead / urgent): progress continuously to exit! */
                b->goal_type = JB_GOAL_CR_VIP_ESCAPE;
                b->goal_ent = jb_nav.cr_vip_zones[best_v].ent;
                b->goal_item_idx = -1;
                VectorCopy(esc_pos, b->goal_pos);
                b->goal_lock_until = level.time + 1.5f;
                return true;
            }
        }
        else if (my_team == 1) /* Crash Squad Escorts */
        {
            /* If VIP was just attacked, peel straight onto VIP's attacker! */
            if (jb_cr_vip_attacker && (level.time - jb_cr_vip_hurt_time) < 4.0f &&
                JB_ModIsPlayerAlive(jb_cr_vip_attacker))
            {
                b->goal_type = JB_GOAL_HUNT;
                b->goal_ent = jb_cr_vip_attacker;
                b->goal_item_idx = -1;
                VectorCopy(jb_cr_vip_attacker->s.origin, b->goal_pos);
                b->goal_lock_until = level.time + 2.0f;
                return true;
            }

            if (sr->vip_ent && sr->vip_ent != bot_ent)
            {
                vec3_t esc_pos, escort_pt;
                float d_to_vip, d_me_esc, d_ve;

                JB_CrashResolveSiteTarget(bot_ent, &jb_nav.cr_vip_zones[best_v], esc_pos, NULL, NULL);

                if (b->goal_type == JB_GOAL_FLANK && JB_StepFlankGoal(bot_ent, b))
                    return true;

                /* With >=2 Crash Squad escorts already screening the VIP, extra teammates partner-flank! */
                if (sr->alive_my >= 4 && sr->mates_escorting >= 2 &&
                    (p->cr_aggression >= 0.48f || p->dm_roam_bias >= 0.50f))
                {
                    if (JB_TryAssignFlankDuo(bot_ent, b, esc_pos, 14.0f))
                        return true;
                }

                d_to_vip = jb_cr_dist3d(bot_ent->s.origin, sr->vip_pos);
                d_me_esc = jb_cr_dist3d(bot_ent->s.origin, esc_pos);
                d_ve = jb_cr_dist3d(sr->vip_pos, esc_pos);

                /* Anti-deadlock escort leadership:
                 * Point scout & nearby guards actively push AHEAD along the actual corridor route to esc_pos
                 * so they clear Mafia ahead of the VIP instead of waiting around for the VIP to move first! */
                if (sr->mates_escorting == 0)
                {
                    if (d_to_vip > 640.0f && d_me_esc + 180.0f < d_ve)
                    {
                        /* Got far ahead of VIP -> hold/sweep midpoint ahead of VIP so we don't abandon him */
                        escort_pt[0] = sr->vip_pos[0] * 0.45f + esc_pos[0] * 0.55f;
                        escort_pt[1] = sr->vip_pos[1] * 0.45f + esc_pos[1] * 0.55f;
                        escort_pt[2] = sr->vip_pos[2] * 0.45f + esc_pos[2] * 0.55f;
                    }
                    else
                    {
                        /* Push straight along A* path toward extraction zone ahead of VIP! */
                        VectorCopy(esc_pos, escort_pt);
                    }
                }
                else if (d_to_vip > 420.0f && d_me_esc >= d_ve - 80.0f)
                {
                    /* Secondary guard far behind VIP -> catch up toward VIP's forward lane */
                    escort_pt[0] = sr->vip_pos[0] * 0.72f + esc_pos[0] * 0.28f;
                    escort_pt[1] = sr->vip_pos[1] * 0.72f + esc_pos[1] * 0.28f;
                    escort_pt[2] = sr->vip_pos[2] * 0.72f + esc_pos[2] * 0.28f;
                }
                else if (d_to_vip > 560.0f && d_me_esc + 160.0f < d_ve)
                {
                    /* Secondary guard far ahead -> screen closer to VIP's forward approach */
                    escort_pt[0] = sr->vip_pos[0] * 0.60f + esc_pos[0] * 0.40f;
                    escort_pt[1] = sr->vip_pos[1] * 0.60f + esc_pos[1] * 0.40f;
                    escort_pt[2] = sr->vip_pos[2] * 0.60f + esc_pos[2] * 0.40f;
                }
                else
                {
                    /* Actively clear forward route toward extraction ahead of VIP */
                    VectorCopy(esc_pos, escort_pt);
                }

                b->goal_type = JB_GOAL_CR_ESCORT_VIP;
                b->goal_ent = sr->vip_ent;
                b->goal_item_idx = -1;
                VectorCopy(escort_pt, b->goal_pos);
                b->goal_lock_until = level.time + 1.5f;
                return true;
            }
        }
        else if (my_team == 2) /* Crenshaw Mafia Assassins */
        {
            vec3_t ambush_pt, vip_intel_pos;
            float vip_intel_age = 999.0f;
            qboolean have_vip_intel = JB_CrashGetVipIntel(vip_intel_pos, &vip_intel_age);
            int my_slot = (int)(bot_ent - g_edicts - 1);
            int my_rank = 0, alive_mafia = 0, mi;
            int mc = (maxclients && maxclients->value > 0) ? (int)maxclients->value : 0;
            int assigned_v = best_v;
            if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;

            /* Rank alive Mafia players deterministically so bots split cleanly across VIP exits & intercept lanes */
            for (mi = 0; mi < mc; mi++)
            {
                edict_t *me = g_edicts + 1 + mi;
                if (!JB_ModIsPlayerAlive(me) || me->client->pers.team != 2)
                    continue;
                if (mi < my_slot)
                    my_rank++;
                alive_mafia++;
            }
            if (jb_nav.num_cr_vip_zones > 1)
                assigned_v = my_rank % jb_nav.num_cr_vip_zones;

            /* Live VIP sighting/damage intel (<10s) OR VIP pushing close to escape:
             * break flank/roam immediately and converge to intercept & assassinate the VIP! */
            if (sr->vip_ent && (have_vip_intel || sr->vip_dist_to_escape < 720.0f ||
                jb_cr_dist3d(bot_ent->s.origin, sr->vip_pos) < 620.0f))
            {
                vec3_t vpos, esc_c, intercept_pt;
                int esc_v = 0;
                float best_ed = 1e9f;
                float d_me_vip;

                if (have_vip_intel)
                    VectorCopy(vip_intel_pos, vpos);
                else
                    VectorCopy(sr->vip_pos, vpos);

                for (s = 0; s < jb_nav.num_cr_vip_zones; s++)
                {
                    float d = jb_cr_dist3d(vpos, jb_nav.cr_vip_zones[s].center);
                    if (d < best_ed) { best_ed = d; esc_v = s; }
                }
                JB_CrashResolveSiteTarget(bot_ent, &jb_nav.cr_vip_zones[esc_v], esc_c, NULL, NULL);
                d_me_vip = jb_cr_dist3d(bot_ent->s.origin, vpos);

                /* Break any stale flank away from VIP when VIP location is known */
                if (b->goal_type == JB_GOAL_FLANK)
                    JB_ClearFlankState(b);

                /* Split Mafia response: nearby/even-ranked assassins rush & flank VIP directly,
                 * while cutoff assassins block the vector between VIP and the nearest trigger_vip exit! */
                if (d_me_vip < 850.0f || (my_rank % 2) == 0 || alive_mafia <= 2)
                {
                    VectorCopy(vpos, ambush_pt);
                }
                else if (best_ed < 760.0f)
                {
                    /* VIP nearing extraction -> tight ambush right on the escape zone approach! */
                    jb_cr_pick_overwatch_point(esc_c, 96.0f, 320.0f, b, ambush_pt);
                }
                else
                {
                    /* Intercept vector between VIP and nearest trigger_vip */
                    intercept_pt[0] = vpos[0] * 0.55f + esc_c[0] * 0.45f;
                    intercept_pt[1] = vpos[1] * 0.55f + esc_c[1] * 0.45f;
                    intercept_pt[2] = vpos[2] * 0.55f + esc_c[2] * 0.45f;
                    jb_cr_pick_overwatch_point(intercept_pt, 60.0f, 340.0f, b, ambush_pt);
                }

                b->goal_type = JB_GOAL_CR_ASSASSINATE_VIP;
                b->goal_ent = sr->vip_ent;
                b->goal_item_idx = -1;
                VectorCopy(ambush_pt, b->goal_pos);
                b->goal_lock_until = level.time + 1.4f;
                return true;
            }

            if (b->goal_type == JB_GOAL_FLANK && JB_StepFlankGoal(bot_ent, b))
                return true;

            /* Pre-contact VIP defense:
             * - Guarantee tight exit coverage on EVERY trigger_vip zone (ranks < num_vip_zones or even ranks)
             * - Push forward choke approaches between Crash Squad spawn & trigger_vip with remaining assassins! */
            {
                vec3_t esc_c;
                JB_CrashResolveSiteTarget(bot_ent, &jb_nav.cr_vip_zones[assigned_v], esc_c, NULL, NULL);

                if (my_rank < jb_nav.num_cr_vip_zones || (my_rank % 2) == 0 || alive_mafia <= 2)
                {
                    /* Tight overwatch covering this trigger_vip escape zone so VIP cannot walk in uncontested */
                    jb_cr_pick_overwatch_point(esc_c, 110.0f, 360.0f, b, ambush_pt);
                }
                else if (jb_cr_num_team_spawns[1] > 0)
                {
                    /* Forward choke intercept between Crash Squad spawn and assigned VIP exit */
                    vec3_t cs_avg, choke_pt;
                    int si;
                    VectorClear(cs_avg);
                    for (si = 0; si < jb_cr_num_team_spawns[1]; si++)
                        VectorAdd(cs_avg, jb_cr_team_spawns[1][si], cs_avg);
                    VectorScale(cs_avg, 1.0f / (float)jb_cr_num_team_spawns[1], cs_avg);
                    choke_pt[0] = esc_c[0] * 0.62f + cs_avg[0] * 0.38f;
                    choke_pt[1] = esc_c[1] * 0.62f + cs_avg[1] * 0.38f;
                    choke_pt[2] = esc_c[2] * 0.62f + cs_avg[2] * 0.38f;
                    jb_cr_pick_overwatch_point(choke_pt, 100.0f, 420.0f, b, ambush_pt);
                }
                else if (sr->alive_my >= 4 && (p->cr_aggression >= 0.55f || p->dm_roam_bias >= 0.55f))
                {
                    if (JB_TryAssignFlankDuo(bot_ent, b, esc_c, 14.0f))
                        return true;
                    jb_cr_pick_overwatch_point(esc_c, 140.0f, 420.0f, b, ambush_pt);
                }
                else
                {
                    jb_cr_pick_overwatch_point(esc_c, 140.0f, 420.0f, b, ambush_pt);
                }
            }

            b->goal_type = JB_GOAL_CR_ASSASSINATE_VIP;
            b->goal_ent = sr->vip_ent;
            b->goal_item_idx = -1;
            VectorCopy(ambush_pt, b->goal_pos);
            b->goal_lock_until = level.time + 2.0f;
            return true;
        }
    }

    /* =====================================================================
     * CRASH DM / FALLBACK TEAMPLAY PARTNERED FLANKING
     * ===================================================================== */
    if (sr->gametype == DM_MAP && (my_team == 1 || my_team == 2) && sr->alive_my >= 2)
    {
        if (b->goal_type == JB_GOAL_FLANK && JB_StepFlankGoal(bot_ent, b))
            return true;
        if (b->threat_time > 0.0f && (level.time - b->threat_time) < 8.0f &&
            jb_cr_dist3d(bot_ent->s.origin, b->threat_pos) > 280.0f &&
            (p->cr_aggression >= 0.48f || p->dm_roam_bias >= 0.52f))
        {
            if (JB_TryAssignFlankDuo(bot_ent, b, b->threat_pos, 14.0f))
                return true;
        }
    }

    (void)goal;
    (void)goal_ent;
    (void)lock_dur;
    return false;
}

/* =========================================================================
 * Crouched 4s Plant, Crouched 7s Defuse & Anti-VIP-Blocking Execution
 * Returns true if this function takes full movement/attack control this tick.
 * ========================================================================= */
qboolean JB_CrashApplyObjectiveControls(edict_t *bot_ent, jb_bot_t *b, const jb_crash_sitrep_t *sr,
                                        float dt, usercmd_t *ucmd)
{
    if (JB_IsExplorePacifist())
    {
        b->cr_planting = false;
        b->cr_defusing = false;
        return false;
    }

    /* 1) Active Crouched 4.0-Second Bomb Plant (Mafia CRASH_BOMBHOLDER) */
    if (sr->gametype == BOMB_MAP && JB_BehavEnabled(JB_BEHAV_CR_BOMB) &&
        bot_ent->crashType == CRASH_BOMBHOLDER && !level.bomb_activated &&
        b->goal_type == JB_GOAL_CR_PLANT &&
        b->cr_target_site >= 0 && b->cr_target_site < jb_nav.num_cr_bomb_sites)
    {
        qboolean in_site = jb_cr_point_in_box(bot_ent->s.origin,
                                              jb_nav.cr_bomb_sites[b->cr_target_site].absmin,
                                              jb_nav.cr_bomb_sites[b->cr_target_site].absmax,
                                              12.0f) ||
                           (bot_ent->at_target_frame > level.framenum - 6) ||
                           (jb_cr_dist2d(bot_ent->s.origin, jb_nav.cr_bomb_sites[b->cr_target_site].center) < 38.0f &&
                            (float)fabs(bot_ent->s.origin[2] - jb_nav.cr_bomb_sites[b->cr_target_site].center[2]) < 56.0f);

        if (in_site)
        {
            /* Reluctant to kneel defenseless when enemies are in the area (especially solo without cover!) */
            qboolean defer_plant = JB_CrashShouldDeferPlant(bot_ent, b, sr, jb_nav.cr_bomb_sites[b->cr_target_site].center);
            if (!defer_plant)
            {
                gitem_t *bomb_it = FindItem("bomb");
                b->cr_planting = true;
                b->stuck_accum = 0.0f;
                b->stuck_ref_time = level.time;
                VectorCopy(bot_ent->s.origin, b->stuck_ref_pos);
                JB_CrashSetScope(bot_ent, false);

                if (bomb_it && !jb_cr_holding_weapon(bot_ent, "bomb") && bot_ent->client->newweapon != bomb_it)
                    Use_Weapon(bot_ent, bomb_it);

                /* If slightly outside exact brush, drift softly toward center while crouched */
                ucmd->forwardmove = 0;
                ucmd->sidemove = 0;
                ucmd->upmove = -400; /* Hold PMF_DUCKED continuously! */
                if (bot_ent->at_target_frame <= level.framenum - 4)
                {
                    vec3_t to_c, fwd, right;
                    VectorSubtract(jb_nav.cr_bomb_sites[b->cr_target_site].center, bot_ent->s.origin, to_c);
                    to_c[2] = 0.0f;
                    if (VectorNormalize(to_c) > 10.0f)
                    {
                        AngleVectors(b->cur_angles, fwd, right, NULL);
                        ucmd->forwardmove = (short)(DotProduct(to_c, fwd) * 140.0f);
                        ucmd->sidemove = (short)(DotProduct(to_c, right) * 140.0f);
                    }
                }

                if (jb_cr_holding_weapon(bot_ent, "bomb") &&
                    (bot_ent->client->ps.pmove.pm_flags & PMF_DUCKED))
                {
                    ucmd->buttons |= BUTTON_ATTACK;
                }

                /* Calmly watch approach while planting */
                JB_SmoothAnglesEx(b, dt, JB_GAZE_ALERT, 160.0f);
                return true;
            }
            else
            {
                /* Deferred/aborted plant due to nearby threat: pull real weapon immediately & sweep/fight! */
                b->cr_planting = false;
                b->cr_cautious_until = level.time + 2.0f;
                if (jb_cr_holding_weapon(bot_ent, "bomb"))
                {
                    float ed = b->enemy ? jb_cr_dist3d(bot_ent->s.origin, b->enemy->s.origin) : 400.0f;
                    b->next_weap_switch = 0.0f;
                    JB_CrashSelectWeapon(bot_ent, b, ed);
                }
                if (!b->enemy && b->threat_time > 0.0f && (level.time - b->threat_time) < 5.0f &&
                    level.time >= b->cr_site_sweep_until)
                {
                    b->cr_site_sweep_until = level.time + 3.0f;
                    b->goal_lock_until = 0.0f;
                    b->next_goal_time = 0.0f;
                }
            }
        }
    }
    b->cr_planting = false;

    /* 2) Active Crouched 7.0-Second Bomb Defuse (Crash Squad Team 1) */
    if (sr->gametype == BOMB_MAP && JB_BehavEnabled(JB_BEHAV_CR_BOMB) &&
        bot_ent->client->pers.team == 1 && sr->planted_bomb &&
        b->goal_type == JB_GOAL_CR_DEFUSE)
    {
        float d2d = jb_cr_dist2d(bot_ent->s.origin, sr->bomb_pos);
        float dz = (float)fabs(bot_ent->s.origin[2] - sr->bomb_pos[2]);

        if (d2d <= 48.0f && dz <= 52.0f)
        {
            qboolean defer_defuse = JB_CrashShouldDeferDefuse(bot_ent, b, sr, sr->bomb_pos);

            if (!defer_defuse)
            {
                gitem_t *def_it = FindItem("defuse");
                vec3_t to_b, angs, fwd, right, flat_ang;

                b->cr_defusing = true;
                b->stuck_accum = 0.0f;
                b->stuck_ref_time = level.time;
                VectorCopy(bot_ent->s.origin, b->stuck_ref_pos);
                JB_CrashSetScope(bot_ent, false);

                if (def_it && !jb_cr_holding_weapon(bot_ent, "defuse") && bot_ent->client->newweapon != def_it)
                    Use_Weapon(bot_ent, def_it);

                VectorSubtract(sr->bomb_pos, bot_ent->s.origin, to_b);
                vectoangles(to_b, angs);
                b->ideal_angles[YAW] = angs[YAW];
                b->ideal_angles[PITCH] = 28.0f;
                b->ideal_angles[ROLL] = 0.0f;
                JB_SmoothAnglesEx(b, dt, JB_GAZE_ALERT, 220.0f);

                ucmd->forwardmove = 0;
                ucmd->sidemove = 0;
                ucmd->upmove = -400; /* Must hold PMF_DUCKED for full 70 frames! */

                /* Stay physically overlapping the armed bomb (-15..15 bbox) so deactivate_frame stays fresh */
                if (d2d > 10.0f || bot_ent->deactivate_frame <= level.framenum - 4)
                {
                    to_b[2] = 0.0f;
                    if (VectorNormalize(to_b) > 2.0f)
                    {
                        VectorSet(flat_ang, 0.0f, b->cur_angles[YAW], 0.0f);
                        AngleVectors(flat_ang, fwd, right, NULL);
                        ucmd->forwardmove = (short)(DotProduct(to_b, fwd) * 240.0f);
                        ucmd->sidemove = (short)(DotProduct(to_b, right) * 240.0f);
                    }
                }

                if (jb_cr_holding_weapon(bot_ent, "defuse") &&
                    (bot_ent->client->ps.pmove.pm_flags & PMF_DUCKED))
                {
                    ucmd->buttons |= BUTTON_ATTACK;
                }
                return true;
            }
            else
            {
                /* Deferred/aborted defuse due to nearby threat: pull real weapon immediately & fight/clear! */
                b->cr_defusing = false;
                b->cr_cautious_until = level.time + 2.0f;
                if (jb_cr_holding_weapon(bot_ent, "defuse"))
                {
                    float ed = b->enemy ? jb_cr_dist3d(bot_ent->s.origin, b->enemy->s.origin) : 400.0f;
                    b->next_weap_switch = 0.0f;
                    JB_CrashSelectWeapon(bot_ent, b, ed);
                }
                if (!b->enemy && b->threat_time > 0.0f && (level.time - b->threat_time) < 5.0f &&
                    level.time >= b->cr_site_sweep_until)
                {
                    b->cr_site_sweep_until = level.time + 3.0f;
                    b->goal_lock_until = 0.0f;
                    b->next_goal_time = 0.0f;
                }
            }
        }
    }
    b->cr_defusing = false;

    /* 3) Anti-VIP Doorway Blocking (for Crash Squad escorts) */
    if (sr->gametype == VIP_MAP && bot_ent->client->pers.team == 1 &&
        bot_ent->crashType != CRASH_VIP && sr->vip_ent && sr->vip_ent != bot_ent)
    {
        float dv = jb_cr_dist2d(bot_ent->s.origin, sr->vip_pos);
        if (dv < 82.0f && (float)fabs(bot_ent->s.origin[2] - sr->vip_pos[2]) < 56.0f)
        {
            vec3_t vip_fwd, vip_to_me, my_right, away;
            AngleVectors(sr->vip_ent->client->v_angle, vip_fwd, NULL, NULL);
            VectorSubtract(bot_ent->s.origin, sr->vip_pos, vip_to_me);
            vip_to_me[2] = 0.0f;
            if (VectorNormalize(vip_to_me) > 1.0f && DotProduct(vip_fwd, vip_to_me) > 0.25f)
            {
                /* Step briskly off the VIP's center line! */
                AngleVectors(b->cur_angles, NULL, my_right, NULL);
                away[0] = -vip_fwd[1]; away[1] = vip_fwd[0]; away[2] = 0.0f;
                if (DotProduct(away, vip_to_me) < 0.0f)
                    VectorNegate(away, away);
                ucmd->sidemove = (short)(DotProduct(away, my_right) * 380.0f);
            }
        }
    }

    return false;
}

/* =========================================================================
 * Crash Weapon & Scope Selection (VIP Deagle-First, Persona cr_w_*, Safe Throws,
 * Anti-Juggling Switch Cooldown & Loaded-Clip Preference)
 * ========================================================================= */
static void jb_cr_update_scope(edict_t *bot_ent, jb_bot_t *b, float enemy_dist)
{
    if (jb_cr_is_sniper_weapon(bot_ent))
    {
        if (b->enemy && b->enemy_lost_time <= 0.0f && enemy_dist >= 460.0f && bot_ent->groundentity)
        {
            JB_CrashSetScope(bot_ent, true);
            b->cr_scope_until = level.time + 1.8f;
        }
        else if (enemy_dist < 360.0f || level.time > b->cr_scope_until)
        {
            JB_CrashSetScope(bot_ent, false);
        }
    }
    else if (bot_ent->scope)
    {
        JB_CrashSetScope(bot_ent, false);
    }
}

qboolean JB_CrashSelectWeapon(edict_t *bot_ent, jb_bot_t *b, float enemy_dist)
{
    const jb_persona_t *p = &b->profile;
    const char *best_name = NULL;
    float best_score = -1.0f;
    gitem_t *it, *cur_w;
    int ws, cur_clip = 0, cur_inv = 0;
    qboolean in_combat = (b->enemy && b->enemy_lost_time <= 0.0f) ? true : false;
    qboolean emergency_switch = false;
    qboolean holding_throwable = false;

    /* Never interrupt an active bomb plant or bomb defuse! */
    if (b->cr_planting || b->cr_defusing)
        return true;

    cur_w = bot_ent->client->pers.weapon;
    ws = bot_ent->client->weaponstate;

    /* VIP (`CRASH_VIP`): ALWAYS Desert Eagle primary, Crowbar only if completely out of ammo! */
    if (bot_ent->crashType == CRASH_VIP)
    {
        JB_CrashSetScope(bot_ent, false);
        if (jb_cr_has_weapon_ammo(bot_ent, "desert", "desertAmmo"))
            best_name = "desert";
        else
            best_name = "Crowbar";
        it = FindItem((char *)best_name);
        if (it && cur_w != it && bot_ent->client->newweapon != it)
        {
            Use_Weapon(bot_ent, it);
            b->next_weap_switch = level.time + 1.25f;
        }
        return true;
    }

    /* Check whether current weapon is unusable/empty (emergency) vs still activating/throwing/reloading */
    if (!cur_w || !cur_w->pickup_name ||
        !Q_stricmp(cur_w->pickup_name, "bomb") || !Q_stricmp(cur_w->pickup_name, "defuse") ||
        !Q_stricmp(cur_w->pickup_name, "Pipe") || !Q_stricmp(cur_w->pickup_name, "Crowbar"))
    {
        emergency_switch = true;
    }
    else if (!Q_stricmp(cur_w->pickup_name, "grenade") || !Q_stricmp(cur_w->pickup_name, "molotov"))
    {
        if (bot_ent->client->pers.inventory[ITEM_INDEX(cur_w)] <= 0)
            emergency_switch = true;
        else
            holding_throwable = true;
    }
    else
    {
        int ci = QweryClipIndex(cur_w);
        if (ci >= 0 && ci < MAX_WEAPONS)
            cur_clip = bot_ent->client->pers.weapon_clip[ci];
        if (cur_w->ammo && cur_w->ammo[0])
        {
            gitem_t *am = FindItem(cur_w->ammo);
            if (am) cur_inv = bot_ent->client->pers.inventory[ITEM_INDEX(am)];
        }
        else if (bot_ent->client->ammo_index > 0)
        {
            cur_inv = bot_ent->client->pers.inventory[bot_ent->client->ammo_index];
        }
        if (cur_clip <= 0 && cur_inv <= 0)
            emergency_switch = true;
    }

    /* Never cancel an active throwable windup, weapon activation/drop, or recent quick-swap!
     * Fixes the dry-clip weapon-juggling livelock where sv_reload_cancel kept flipping guns every tick! */
    if (!emergency_switch)
    {
        qboolean is_reloading = (ws == WEAPON_RELOADING || ws == WEAPON_RELOAD_CYCLE ||
                                 ws == WEAPON_RELOADING_SPISTOL) ? true : false;
        if (holding_throwable && (ws == WEAPON_FIRING || level.time < b->next_weap_switch))
        {
            jb_cr_update_scope(bot_ent, b, enemy_dist);
            return true;
        }
        if (ws == WEAPON_ACTIVATING || ws == WEAPON_DROPPING)
        {
            jb_cr_update_scope(bot_ent, b, enemy_dist);
            return true;
        }
        if (level.time < b->next_weap_switch)
        {
            jb_cr_update_scope(bot_ent, b, enemy_dist);
            return true;
        }
        /* Never cancel an active reload unless close combat (< 320u), reload-cancel is enabled,
         * AND our current clip is still dry (so we can swap to a loaded backup gun only)! */
        if (is_reloading && (!in_combat || enemy_dist >= 320.0f || cur_clip > 0 ||
                             !(sv_reload_cancel && sv_reload_cancel->value > 0)))
        {
            jb_cr_update_scope(bot_ent, b, enemy_dist);
            return true;
        }
    }

    /* Evaluate owned Crash weapons using persona cr_w_* x smooth range curve x loaded-clip readiness */
    {
        typedef struct {
            const char *weap;
            const char *ammo;
            int         slot;
        } cr_weap_cand_t;

        static const cr_weap_cand_t cands[8] = {
            { "m4a1",     "m4a1Ammo",  JB_CR_W_M4A1 },
            { "dragunov", "dragAmmo",  JB_CR_W_DRAGUNOV },
            { "mp5",      "mp5Ammo",   JB_CR_W_MP5 },
            { "uzi",      "uziAmmo",   JB_CR_W_UZI },
            { "msg90",    "msg90Ammo", JB_CR_W_MSG90 },
            { "awsm",     "awsmAmmo",  JB_CR_W_AWSM },
            { "Shotgun",  "Shells",    JB_CR_W_SHOTGUN },
            { "pistol",   "Bullets",   JB_CR_W_PISTOL }
        };
        int k;
        qboolean cur_is_reloading = (ws == WEAPON_RELOADING || ws == WEAPON_RELOAD_CYCLE ||
                                     ws == WEAPON_RELOADING_SPISTOL) ? true : false;
        int best_clip = 0;

        for (k = 0; k < 8; k++)
        {
            float wpref, sc, rmult = 1.0f;
            int c_clip = 0, c_inv = 0;
            qboolean is_cur;

            if (!jb_cr_weapon_ammo_counts(bot_ent, cands[k].weap, cands[k].ammo, &c_clip, &c_inv))
                continue;

            is_cur = jb_cr_holding_weapon(bot_ent, cands[k].weap);

            /* Never cancel an active reload to switch to ANOTHER dry-clip weapon! */
            if (!emergency_switch && cur_is_reloading && !is_cur && c_clip <= 0)
                continue;

            /* Smooth distance curves (no sharp step cliffs that induce swap jitter) */
            switch (cands[k].slot)
            {
            case JB_CR_W_M4A1:
            case JB_CR_W_DRAGUNOV:
                rmult = (enemy_dist < 160.0f) ? 0.96f : ((enemy_dist < 1150.0f) ? 1.24f : 1.02f);
                break;
            case JB_CR_W_MP5:
            case JB_CR_W_UZI:
                if (enemy_dist <= 380.0f) rmult = 1.22f;
                else if (enemy_dist >= 720.0f) rmult = 0.68f;
                else rmult = 1.22f - ((enemy_dist - 380.0f) / 340.0f) * 0.54f;
                break;
            case JB_CR_W_MSG90:
            case JB_CR_W_AWSM:
                if (enemy_dist >= 640.0f) rmult = (cands[k].slot == JB_CR_W_AWSM) ? 1.72f : 1.62f;
                else if (enemy_dist <= 280.0f) rmult = 0.24f;
                else rmult = 0.24f + ((enemy_dist - 280.0f) / 360.0f) * 1.40f;
                break;
            case JB_CR_W_SHOTGUN:
                if (enemy_dist <= 220.0f) rmult = 1.52f;
                else if (enemy_dist >= 540.0f) rmult = 0.22f;
                else rmult = 1.52f - ((enemy_dist - 220.0f) / 320.0f) * 1.30f;
                break;
            case JB_CR_W_PISTOL:
                rmult = 0.34f;
                break;
            default:
                break;
            }

            wpref = p->cr_w[cands[k].slot];
            if (wpref < 0.04f) wpref = 0.04f;
            sc = (0.35f + wpref * 1.90f) * rmult;

            /* Active firefight readiness: NEVER switch from a loaded gun back to a dry-clip gun mid-duel! */
            if (in_combat)
            {
                if (c_clip > 0)
                    sc *= 1.45f;
                else
                    sc *= 0.10f;
            }

            /* Strong hysteresis prevents mid-duel weapon flip-flopping */
            if (is_cur)
                sc *= (in_combat && c_clip <= 0) ? 1.05f : 1.32f;

            if (sc > best_score)
            {
                best_score = sc;
                best_name = cands[k].weap;
                best_clip = c_clip;
            }
        }

        /* Safe opportunistic Grenade (Team 1) / Molotov (Team 2) throw check (disabled in pacifist mode!) */
        if (!JB_IsExplorePacifist() && in_combat && !cur_is_reloading && level.time > b->cr_grenade_cooldown &&
            enemy_dist >= 300.0f && enemy_dist <= 680.0f)
        {
            const char *proj = (bot_ent->client->pers.team == 1) ? "grenade" : "molotov";
            int pslot = (bot_ent->client->pers.team == 1) ? JB_CR_W_GRENADE : JB_CR_W_MOLOTOV;
            float safe_r = (bot_ent->client->pers.team == 1) ? 350.0f : 260.0f;
            if (jb_cr_has_weapon_ammo(bot_ent, proj, NULL) && random() < (0.04f + p->cr_w[pslot] * 0.35f))
            {
                /* Verify clear forward+arc hull clearance (no wall/crate/doorframe/ceiling bounce) & no teammate near blast/fire! */
                vec3_t eye, targ, dir_t, throw_ang;
                trace_t tr;
                qboolean friendly_near = false;
                int i, mc = (maxclients && maxclients->value > 0) ? (int)maxclients->value : 0;
                if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;

                VectorCopy(bot_ent->s.origin, eye); eye[2] += (float)bot_ent->viewheight;
                VectorCopy(b->enemy->s.origin, targ); targ[2] += 16.0f + enemy_dist * 0.14f;
                VectorSubtract(targ, eye, dir_t);
                vectoangles(dir_t, throw_ang);
                tr = gi.trace(eye, vec3_origin, vec3_origin, b->enemy->s.origin, bot_ent, MASK_SOLID);

                for (i = 0; i < mc; i++)
                {
                    edict_t *te = g_edicts + 1 + i;
                    if (!JB_ModIsPlayerAlive(te) || te->client->pers.team != bot_ent->client->pers.team)
                        continue;
                    if (jb_cr_dist3d(te->s.origin, b->enemy->s.origin) < safe_r)
                    {
                        friendly_near = true;
                        break;
                    }
                }

                if (!friendly_near && tr.fraction >= 0.85f && JB_ThrowArcClear(bot_ent, throw_ang, enemy_dist))
                {
                    best_name = proj;
                    best_clip = 1;
                    b->cr_grenade_cooldown = level.time + 14.0f;
                }
            }
        }

        if (!best_name)
            best_name = "Pipe";

        it = FindItem((char *)best_name);
        if (it && cur_w != it && bot_ent->client->newweapon != it)
        {
            qboolean is_throw = (!Q_stricmp(best_name, "grenade") || !Q_stricmp(best_name, "molotov")) ? true : false;
            float cd = is_throw ? 2.80f : ((best_clip <= 0 && !is_throw) ? 3.20f : (cur_is_reloading ? 2.50f : 1.40f));
            JB_CrashSetScope(bot_ent, false);
            if (is_throw)
            {
                /* Clear combat crouch timers when switching to molotov/grenade so bots don't crouch on equip! */
                b->cr_low_cover_state = 0;
                b->crouch_tap_until = 0.0f;
                b->cover_duck_until = 0.0f;
                b->crouch_until = 0.0f;
            }
            Use_Weapon(bot_ent, it);
            b->next_weap_switch = level.time + cd;
        }
    }

    jb_cr_update_scope(bot_ent, b, enemy_dist);
    return true;
}

/* =========================================================================
 * Target Priority Bonus (VIP assassination, bomber/defuser denial, VIP protection)
 * ========================================================================= */
float JB_CrashGetTargetBonus(const edict_t *bot_ent, const jb_bot_t *b, const edict_t *cand)
{
    float bonus = 0.0f;
    if (!bot_ent || !cand || !bot_ent->client || !cand->client)
        return 0.0f;
    (void)b;

    /* Mafia assassins heavily prioritize the VIP over escorts whenever visible & hittable! */
    if (cand->crashType == CRASH_VIP && bot_ent->client->pers.team == 2)
        bonus += 1500.0f;

    /* Crash Squad heavily prioritizes the bomb carrier & active planters! */
    if (cand->crashType == CRASH_BOMBHOLDER && bot_ent->client->pers.team == 1)
        bonus += 170.0f;

    /* Mafia defenders prioritize anyone crouched/defusing the planted bomb! */
    if (level.bomb_activated && bot_ent->client->pers.team == 2 &&
        (cand->deactivate_frame > level.framenum - 10 || jb_cr_holding_weapon(cand, "defuse")))
        bonus += 240.0f;

    /* Crash Squad escorts peel immediately onto whoever just hurt the VIP! */
    if (bot_ent->client->pers.team == 1 && jb_cr_vip_attacker == cand &&
        (level.time - jb_cr_vip_hurt_time) < 4.5f)
        bonus += 210.0f;

    return bonus;
}

/* =========================================================================
 * Contextual Bot Radio Callouts (throttled, goal-consistent & radius-deduplicated!)
 * ========================================================================= */
qboolean JB_CrashCanCallHold(const edict_t *bot_ent, const jb_bot_t *b, const jb_crash_sitrep_t *sr)
{
    if (!bot_ent || !b || !sr || !bot_ent->client)
        return false;
    if (bot_ent->crashType != CRASH_NORMAL)
        return false;
    if (b->cr_planting || b->cr_defusing)
        return false;
    if (b->enemy && b->enemy_lost_time <= 0.0f)
        return false;
    if (b->goal_type != JB_GOAL_CR_HOLD_SITE &&
        b->goal_type != JB_GOAL_CR_GUARD_BOMB &&
        b->goal_type != JB_GOAL_CR_COVER_DEFUSE)
        return false;
    /* Must actually be AT/near the defensive post (NEVER yell "Hold this ground" while running out of spawn!) */
    if (jb_cr_dist3d(bot_ent->s.origin, b->goal_pos) > 240.0f)
        return false;
    /* If bomb is planted and we're Crash Squad, only hold if explicitly covering a defuser */
    if (sr->gametype == BOMB_MAP && bot_ent->client->pers.team == 1 &&
        sr->planted_bomb && b->goal_type != JB_GOAL_CR_COVER_DEFUSE)
        return false;
    return true;
}

static qboolean jb_cr_try_emit_radio(edict_t *bot_ent, jb_bot_t *b, const char *chan, float next_cd)
{
    int team = (bot_ent && bot_ent->client) ? bot_ent->client->pers.team : 0;
    qboolean urgent_vip = (bot_ent && bot_ent->crashType == CRASH_VIP && chan && !Q_stricmp(chan, "cover")) ? true : false;
    int ri;

    if (JB_CrashRadioShouldSuppress(bot_ent, chan))
    {
        /* Teammate within radius already reported this -> absorb silently & delay next radio check */
        b->cr_next_radio_time = level.time + 7.5f;
        return false;
    }
    if (!urgent_vip && (team == 1 || team == 2))
    {
        for (ri = 0; ri < JB_CR_RADIO_RING; ri++)
        {
            const jb_cr_radio_entry_t *e = &jb_cr_radio_ring[ri];
            if (e->team == team && !e->from_human && e->time > 0.0f &&
                (level.time - e->time) >= 0.0f && (level.time - e->time) < 6.5f)
            {
                /* Calm team-wide bot radio pacing so multiple teammates don't talk over each other */
                b->cr_next_radio_time = level.time + 5.0f;
                return false;
            }
        }
    }
    JB_CrashRadio(bot_ent, chan);
    b->cr_radio_sent++;
    b->cr_next_radio_time = level.time + next_cd;
    return true;
}

void JB_CrashUpdateRadioEmit(edict_t *bot_ent, jb_bot_t *b, const jb_crash_sitrep_t *sr)
{
    if (JB_IsExplorePacifist())
        return;
    if (!bot_ent || !b || !sr || level.time < b->cr_next_radio_time || level.roundover)
        return;
    if (jb_chat && jb_chat->value <= 0)
        return;

    /* VIP calling for escort when moving out or taking fire */
    if (bot_ent->crashType == CRASH_VIP)
    {
        if ((level.time - b->last_hurt_time) < 1.2f)
        {
            jb_cr_try_emit_radio(bot_ent, b, "cover", 14.0f);
            return;
        }
        if (sr->alive_my > 1 && (level.time - jb_cr_round_start_time) < 8.0f && random() < 0.08f)
        {
            jb_cr_try_emit_radio(bot_ent, b, "follow", 18.0f);
            return;
        }
    }

    /* Planting or defusing -> ask teammates for cover */
    if ((b->cr_planting || b->cr_defusing) && sr->alive_my > 1 && random() < 0.20f)
    {
        jb_cr_try_emit_radio(bot_ent, b, "cover", 15.0f);
        return;
    }

    /* Fresh enemy contact callout (deduplicated across nearby teammates!) */
    if (b->enemy && b->enemy_lost_time <= 0.0f && sr->alive_my > 1 && random() < 0.035f)
    {
        jb_cr_try_emit_radio(bot_ent, b, "icenemy", 26.0f + random() * 14.0f);
        return;
    }

    /* Sustained defensive hold callout ("Hold this ground"):
     * ONLY emitted when genuinely on-site in a holding posture, and immediately locks a real hold timer! */
    if (sr->alive_my > 1 && level.time >= b->cr_hold_callout_until &&
        JB_CrashCanCallHold(bot_ent, b, sr) && random() < 0.02f)
    {
        if (jb_cr_try_emit_radio(bot_ent, b, "hold", 34.0f + random() * 16.0f))
        {
            float hold_dur = 7.5f + b->profile.cr_patience * 3.5f;
            b->cr_hold_callout_until = level.time + hold_dur;
            VectorCopy(b->goal_pos, b->cr_hold_callout_pos);
            b->anchor_hold_until = b->cr_hold_callout_until;
            b->goal_lock_until = level.time + 5.0f;
        }
        return;
    }

    /* Round-start pushout callout: moving/escorting/flanking bots call "letsgo", NEVER "hold"! */
    if (sr->alive_my > 1 && (level.time - jb_cr_round_start_time) > 2.5f &&
        (level.time - jb_cr_round_start_time) < 9.0f && !JB_CrashCanCallHold(bot_ent, b, sr) &&
        random() < 0.025f)
    {
        jb_cr_try_emit_radio(bot_ent, b, "letsgo", 30.0f + random() * 12.0f);
        return;
    }
}

void JB_CrashNoteVipSeen(const edict_t *spotter, const edict_t *vip)
{
    qboolean fresh;
    if (!spotter || !spotter->client || !vip || vip->crashType != CRASH_VIP)
        return;
    if (spotter->client->pers.team != 2 || !JB_ModIsPlayerAlive(vip))
        return;

    fresh = (jb_cr_vip_last_seen_time <= 0.0f || (level.time - jb_cr_vip_last_seen_time) > 3.0f) ? true : false;
    VectorCopy(vip->s.origin, jb_cr_vip_last_pos);
    jb_cr_vip_last_seen_time = level.time;

    /* On fresh VIP sighting, wake nearby/mid-map Mafia assassins to immediately intercept! */
    if (fresh && g_edicts)
    {
        int i, mc = (maxclients && maxclients->value > 0) ? (int)maxclients->value : 0;
        if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;
        for (i = 0; i < mc; i++)
        {
            edict_t *e = g_edicts + 1 + i;
            jb_bot_t *ob = &jb_bots[i];
            if (!ob->active || !JB_ModIsPlayerAlive(e) || e->client->pers.team != 2)
                continue;
            ob->goal_lock_until = 0.0f;
            ob->next_goal_time = 0.0f;
            ob->anchor_hold_until = 0.0f;
        }
    }
}

qboolean JB_CrashGetVipIntel(vec3_t out_pos, float *age_out)
{
    float age;
    if (jb_cr_vip_last_seen_time <= 0.0f)
        return false;
    age = level.time - jb_cr_vip_last_seen_time;
    if (age < 0.0f || age > 10.0f)
        return false;
    if (out_pos) VectorCopy(jb_cr_vip_last_pos, out_pos);
    if (age_out) *age_out = age;
    return true;
}

void JB_CrashNoteVipHurt(edict_t *vip, edict_t *attacker)
{
    if (!vip || vip->crashType != CRASH_VIP || !attacker || !attacker->client)
        return;
    if (attacker->client->pers.team == vip->client->pers.team)
        return;
    jb_cr_vip_hurt_time = level.time;
    jb_cr_vip_attacker = attacker;
    JB_CrashNoteVipSeen(attacker, vip);
}

void JB_CrashGetStats(int *plants, int *defuses, int *vip_escapes, int *radio_sent, int *radio_obeyed)
{
    int i, pl = 0, df = 0, ve = 0, rs = 0, ro = 0;
    for (i = 0; i < MAX_CLIENTS; i++)
    {
        pl += jb_bots[i].cr_plants_done;
        df += jb_bots[i].cr_defuses_done;
        ve += jb_bots[i].cr_vip_escapes;
        rs += jb_bots[i].cr_radio_sent;
        ro += jb_bots[i].cr_radio_obeyed;
    }
    if (plants) *plants = pl;
    if (defuses) *defuses = df;
    if (vip_escapes) *vip_escapes = ve;
    if (radio_sent) *radio_sent = rs;
    if (radio_obeyed) *radio_obeyed = ro;
}

#else /* MonkeyMod build — zero-overhead no-op stubs */

void JB_CrashLevelInit(void) {}
void JB_CrashOnRoundStart(void) {}
void JB_CrashOnRoundEnd(int roundover_type) { (void)roundover_type; }
void JB_CrashOnBombPlanted(edict_t *planter, edict_t *bomb_ent) { (void)planter; (void)bomb_ent; }
void JB_CrashOnBombDefused(edict_t *defuser) { (void)defuser; }
void JB_CrashOnRadio(edict_t *sender, const char *channel) { (void)sender; (void)channel; }
qboolean JB_CrashRadioShouldSuppress(edict_t *bot_ent, const char *channel)
{
    (void)bot_ent; (void)channel;
    return false;
}
qboolean JB_CrashIsMapUnfamiliar(void) { return false; }
float JB_CrashGetRoundElapsed(void) { return 0.0f; }
float JB_CrashMinEnemySpawnDist(const vec3_t pos, int my_team) { (void)pos; (void)my_team; return -1.0f; }
float JB_CrashFeasibleEnemyDist(const vec3_t pos, int my_team) { (void)pos; (void)my_team; return -1.0f; }
qboolean JB_CrashCanSprintOutOfSpawn(const edict_t *bot_ent, const jb_bot_t *b) { (void)bot_ent; (void)b; return false; }
qboolean JB_CrashHasNearbyEnemyThreat(const edict_t *bot_ent, const jb_bot_t *b, const vec3_t point,
                                      float radius, float *closest_dist_out, qboolean *visible_out)
{
    (void)bot_ent; (void)b; (void)point; (void)radius;
    if (closest_dist_out) *closest_dist_out = 99999.0f;
    if (visible_out)      *visible_out = false;
    return false;
}
int JB_CrashCountCoveringTeammates(const edict_t *bot_ent, const vec3_t point, float radius)
{
    (void)bot_ent; (void)point; (void)radius;
    return 0;
}
qboolean JB_CrashShouldDeferPlant(edict_t *bot_ent, jb_bot_t *b, const jb_crash_sitrep_t *sr, const vec3_t site_pos)
{
    (void)bot_ent; (void)b; (void)sr; (void)site_pos;
    return false;
}
qboolean JB_CrashShouldDeferDefuse(edict_t *bot_ent, jb_bot_t *b, const jb_crash_sitrep_t *sr, const vec3_t bomb_pos)
{
    (void)bot_ent; (void)b; (void)sr; (void)bomb_pos;
    return false;
}
int JB_CrashClassifyLowCover(edict_t *bot_ent, const edict_t *enemy)
{
    (void)bot_ent; (void)enemy;
    return 0;
}
qboolean JB_CrashFindNearbyCover(edict_t *bot_ent, const edict_t *enemy, vec3_t out_pos)
{
    (void)bot_ent; (void)enemy; (void)out_pos;
    return false;
}
void JB_CrashBuildSitrep(edict_t *bot_ent, jb_bot_t *b, jb_crash_sitrep_t *out)
{
    (void)bot_ent; (void)b;
    if (out) memset(out, 0, sizeof(*out));
}
qboolean JB_CrashSelectGoal(edict_t *bot_ent, jb_bot_t *b, const jb_crash_sitrep_t *sr)
{
    (void)bot_ent; (void)b; (void)sr;
    return false;
}
qboolean JB_CrashApplyObjectiveControls(edict_t *bot_ent, jb_bot_t *b, const jb_crash_sitrep_t *sr,
                                        float dt, usercmd_t *ucmd)
{
    (void)bot_ent; (void)b; (void)sr; (void)dt; (void)ucmd;
    return false;
}
qboolean JB_CrashSelectWeapon(edict_t *bot_ent, jb_bot_t *b, float enemy_dist)
{
    (void)bot_ent; (void)b; (void)enemy_dist;
    return false;
}
float JB_CrashGetTargetBonus(const edict_t *bot_ent, const jb_bot_t *b, const edict_t *cand)
{
    (void)bot_ent; (void)b; (void)cand;
    return 0.0f;
}
qboolean JB_CrashCheckLockedDoor(edict_t *bot_ent, jb_bot_t *b, edict_t *door_ent)
{
    (void)bot_ent; (void)b; (void)door_ent;
    return false;
}
qboolean JB_CrashCanCallHold(const edict_t *bot_ent, const jb_bot_t *b, const jb_crash_sitrep_t *sr)
{
    (void)bot_ent; (void)b; (void)sr;
    return false;
}
qboolean JB_CrashResolveSiteTarget(const edict_t *bot_ent, const jb_cr_site_t *site,
                                   vec3_t out_pos, int *out_node, qboolean *out_needs_jump)
{
    (void)bot_ent;
    if (out_needs_jump) *out_needs_jump = false;
    if (site)
    {
        if (out_pos) VectorCopy(site->center, out_pos);
        if (out_node) *out_node = site->node;
    }
    return false;
}
void JB_CrashUpdateRadioEmit(edict_t *bot_ent, jb_bot_t *b, const jb_crash_sitrep_t *sr)
{
    (void)bot_ent; (void)b; (void)sr;
}
void JB_CrashNoteVipHurt(edict_t *vip, edict_t *attacker) { (void)vip; (void)attacker; }
void JB_CrashNoteVipSeen(const edict_t *spotter, const edict_t *vip) { (void)spotter; (void)vip; }
qboolean JB_CrashGetVipIntel(vec3_t out_pos, float *age_out)
{
    (void)out_pos;
    if (age_out) *age_out = 999.0f;
    return false;
}
void JB_CrashGetStats(int *plants, int *defuses, int *vip_escapes, int *radio_sent, int *radio_obeyed)
{
    if (plants) *plants = 0;
    if (defuses) *defuses = 0;
    if (vip_escapes) *vip_escapes = 0;
    if (radio_sent) *radio_sent = 0;
    if (radio_obeyed) *radio_obeyed = 0;
}

#endif /* JB_MOD_CRASH */

/* =========================================================================
 * Shared Partnered Flanking & Alternate-Route Duo Coordination
 * (Compiled into BOTH Crash and MonkeyMod DLLs!)
 * ========================================================================= */
static float jb_flank_dist3d(const vec3_t a, const vec3_t b)
{
    float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return (float)sqrt(dx * dx + dy * dy + dz * dz);
}

void JB_ClearFlankState(jb_bot_t *b)
{
    int pslot;
    if (!b)
        return;
    pslot = b->flank_partner;
    b->flank_partner = -1;
    b->flank_reached_wp = false;
    b->flank_until = 0.0f;
    if (pslot >= 0 && pslot < MAX_CLIENTS && jb_bots[pslot].active)
    {
        if (jb_bots[pslot].flank_partner >= 0 && &jb_bots[jb_bots[pslot].flank_partner] == b)
            jb_bots[pslot].flank_partner = -1;
    }
}

static qboolean jb_flank_pick_alt_waypoint(edict_t *bot_ent, const jb_bot_t *b,
                                           const vec3_t primary_target, vec3_t out_wp)
{
    vec3_t axis, perp, team_ctr;
    float axis_len, side_sign = 1.0f;
    int my_team, i, mc, mate_cnt = 0;
    int best_node = -1;
    float best_sc = -1e9f;

    if (!bot_ent || !b || !bot_ent->client || !primary_target)
        return false;

    VectorSubtract(primary_target, bot_ent->s.origin, axis);
    axis[2] = 0.0f;
    axis_len = VectorLength(axis);
    if (axis_len < 64.0f)
    {
        vec3_t vang;
        VectorSet(vang, 0.0f, b->cur_angles[YAW], 0.0f);
        AngleVectors(vang, axis, NULL, NULL);
        axis[2] = 0.0f;
        VectorNormalize(axis);
        axis_len = 520.0f;
    }
    else
    {
        VectorScale(axis, 1.0f / axis_len, axis);
    }
    VectorSet(perp, -axis[1], axis[0], 0.0f);

    /* Compute teammates' main corridor centroid so the flank lane picks the OPPOSITE side! */
    my_team = bot_ent->client->pers.team;
    VectorClear(team_ctr);
    mc = (maxclients && maxclients->value > 0) ? (int)maxclients->value : 0;
    if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (e == bot_ent || !JB_ModIsPlayerAlive(e) || e->client->pers.team != my_team)
            continue;
        if (b->flank_partner == i)
            continue;
        VectorAdd(team_ctr, e->s.origin, team_ctr);
        mate_cnt++;
    }
    if (mate_cnt > 0)
    {
        vec3_t rel_tm;
        float tm_lat;
        VectorScale(team_ctr, 1.0f / (float)mate_cnt, team_ctr);
        VectorSubtract(team_ctr, bot_ent->s.origin, rel_tm);
        tm_lat = rel_tm[0] * perp[0] + rel_tm[1] * perp[1];
        if (fabsf(tm_lat) > 48.0f)
            side_sign = (tm_lat > 0.0f) ? -1.0f : 1.0f;
        else
            side_sign = (sinf(b->decision_seed + level.time * 0.07f) >= 0.0f) ? 1.0f : -1.0f;
    }
    else
    {
        side_sign = (sinf(b->decision_seed + level.time * 0.07f) >= 0.0f) ? 1.0f : -1.0f;
    }

    if (jb_nav.nodes && jb_nav.num_nodes >= 4)
    {
        for (i = 0; i < jb_nav.num_nodes; i++)
        {
            const jb_node_t *nd = &jb_nav.nodes[i];
            vec3_t rel;
            float proj, lat, dself, dtarg, sc;

            if (nd->type == JB_NODE_AIR || nd->type == JB_NODE_WATER || nd->num_edges <= 0)
                continue;
            if (JB_NavIsTaboo(b, i) || JB_NavPointInHazardPush(nd->origin))
                continue;

            dself = jb_flank_dist3d(bot_ent->s.origin, nd->origin);
            if (dself < 180.0f || dself > 2200.0f)
                continue;

            VectorSubtract(nd->origin, bot_ent->s.origin, rel);
            proj = rel[0] * axis[0] + rel[1] * axis[1];
            lat  = rel[0] * perp[0] + rel[1] * perp[1];

            /* Want an off-axis forward/mid flank node (not backwards behind spawn and not dead-center!) */
            if (proj < -60.0f || proj > axis_len + 260.0f)
                continue;
            if (fabsf(lat) < 140.0f)
                continue;

            dtarg = jb_flank_dist3d(nd->origin, primary_target);
            sc = 220.0f;
            /* Peak lateral flank offset around 360..640u off main corridor */
            sc += (fabsf(lat) <= 680.0f) ? (fabsf(lat) * 0.45f) : (306.0f - (fabsf(lat) - 680.0f) * 0.25f);
            if (lat * side_sign > 0.0f)
                sc += 110.0f; /* Away from main teammate pack! */
            if (mate_cnt > 0)
            {
                float d_pack = jb_flank_dist3d(nd->origin, team_ctr);
                sc += (d_pack > 750.0f ? 750.0f : d_pack) * 0.14f;
            }
            sc -= fabsf(proj - axis_len * 0.55f) * 0.18f;
            sc -= dtarg * 0.08f;
            if (nd->num_edges >= 2)
                sc += 25.0f;

            if (sc > best_sc)
            {
                best_sc = sc;
                best_node = i;
            }
        }
    }

    if (best_node >= 0)
    {
        VectorCopy(jb_nav.nodes[best_node].origin, out_wp);
        return true;
    }

    /* Fallback geometric off-axis flank waypoint when graph is sparse/unpopulated */
    {
        float lat_off = axis_len * 0.45f;
        vec3_t mid, cand;
        if (lat_off < 220.0f) lat_off = 220.0f;
        if (lat_off > 460.0f) lat_off = 460.0f;
        VectorMA(bot_ent->s.origin, axis_len * 0.55f, axis, mid);
        mid[2] = bot_ent->s.origin[2];
        VectorMA(mid, side_sign * lat_off, perp, cand);
        if (gi.trace)
        {
            trace_t tr = gi.trace(mid, tv(-14.0f, -14.0f, -16.0f), tv(14.0f, 14.0f, 32.0f), cand, bot_ent, MASK_SOLID);
            VectorCopy(tr.endpos, out_wp);
        }
        else
        {
            VectorCopy(cand, out_wp);
        }
        return true;
    }
}

/* Assign an alternate-route flank strategy and pair up an eligible alive teammate as a flank partner! */
qboolean JB_TryAssignFlankDuo(edict_t *bot_ent, jb_bot_t *b, const vec3_t primary_target, float duration)
{
    int my_slot, my_team, i, mc;
    int best_partner = -1;
    float best_partner_sc = -1e9f;
    vec3_t wp;

    if (!bot_ent || !b || !bot_ent->client || !primary_target || JB_IsExplorePacifist())
        return false;
    my_team = bot_ent->client->pers.team;
    if (my_team != 1 && my_team != 2)
        return false;
    if (JB_CrashIsVIP(bot_ent) || JB_CrashIsBombHolder(bot_ent) || b->cr_planting || b->cr_defusing)
        return false;

    my_slot = (int)(bot_ent - g_edicts - 1);
    if (my_slot < 0 || my_slot >= MAX_CLIENTS)
        return false;

    if (duration < 6.0f) duration = 12.0f;

    /* Preserve an existing healthy duo if already paired and active */
    if (b->flank_partner >= 0 && b->flank_partner < MAX_CLIENTS && b->flank_partner != my_slot &&
        level.time < b->flank_until)
    {
        edict_t *pe = g_edicts + 1 + b->flank_partner;
        jb_bot_t *pb = &jb_bots[b->flank_partner];
        if (pb->active && JB_ModIsPlayerAlive(pe) && pe->client->pers.team == my_team &&
            pb->flank_partner == my_slot)
        {
            b->goal_type = JB_GOAL_FLANK;
            b->goal_ent = NULL;
            b->goal_item_idx = -1;
            if (b->flank_reached_wp)
                VectorCopy(b->flank_target, b->goal_pos);
            else
                VectorCopy(b->flank_wp, b->goal_pos);
            b->goal_lock_until = level.time + 2.5f;
            return true;
        }
    }

    if (!jb_flank_pick_alt_waypoint(bot_ent, b, primary_target, wp))
        return false;

    JB_ClearFlankState(b);
    VectorCopy(wp, b->flank_wp);
    VectorCopy(primary_target, b->flank_target);
    b->flank_reached_wp = false;
    b->flank_until = level.time + duration;
    b->cr_target_site = -1;
    b->anchor_hold_until = 0.0f;

    /* Look for an eligible alive bot teammate to pair as our flank buddy! */
    mc = (maxclients && maxclients->value > 0) ? (int)maxclients->value : 0;
    if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;
    for (i = 0; i < mc; i++)
    {
        edict_t *te = g_edicts + 1 + i;
        jb_bot_t *tb = &jb_bots[i];
        float d_tm, sc;

        if (i == my_slot || !tb->active || !JB_ModIsPlayerAlive(te))
            continue;
        if (te->client->pers.team != my_team)
            continue;
        if (JB_CrashIsVIP(te) || JB_CrashIsBombHolder(te) || tb->cr_planting || tb->cr_defusing)
            continue;
        /* Never steal sole site anchors, active defusers, or high-cash Bagman carriers */
        if (tb->goal_type == JB_GOAL_CR_HOLD_SITE || tb->goal_type == JB_GOAL_CR_DEFUSE ||
            tb->goal_type == JB_GOAL_CR_PLANT || tb->goal_type == JB_GOAL_CR_VIP_ESCAPE ||
            tb->goal_type == JB_GOAL_BM_DEPOSIT || tb->goal_type == JB_GOAL_BM_DEFEND_SAFE)
            continue;
        if (te->client->pers.bagcash > 0 || te->client->pers.currentcash >= 40)
            continue;
        /* Skip teammates already paired in another active flank duo */
        if (tb->flank_partner >= 0 && tb->flank_partner != my_slot && level.time < tb->flank_until)
            continue;

        d_tm = jb_flank_dist3d(bot_ent->s.origin, te->s.origin);
        if (d_tm > 1100.0f)
            continue;

        sc = 500.0f - d_tm * 0.35f + tb->profile.cr_aggression * 80.0f + tb->profile.dm_roam_bias * 60.0f;
        if (tb->goal_type == JB_GOAL_EXPLORE || tb->goal_type == JB_GOAL_HUNT || tb->goal_type == JB_GOAL_MAP_ZONE)
            sc += 90.0f;
        if (sc > best_partner_sc)
        {
            best_partner_sc = sc;
            best_partner = i;
        }
    }

    if (best_partner >= 0)
    {
        jb_bot_t *pb = &jb_bots[best_partner];
        JB_ClearFlankState(pb);
        b->flank_partner = best_partner;
        pb->flank_partner = my_slot;
        VectorCopy(wp, pb->flank_wp);
        VectorCopy(primary_target, pb->flank_target);
        pb->flank_reached_wp = false;
        pb->flank_until = b->flank_until;
        pb->cr_target_site = -1;
        pb->anchor_hold_until = 0.0f;
        pb->goal_type = JB_GOAL_FLANK;
        pb->goal_ent = NULL;
        pb->goal_item_idx = -1;
        VectorCopy(wp, pb->goal_pos);
        pb->goal_lock_until = level.time + 3.0f;
        pb->next_path_time = 0.0f;
    }

    b->goal_type = JB_GOAL_FLANK;
    b->goal_ent = NULL;
    b->goal_item_idx = -1;
    VectorCopy(wp, b->goal_pos);
    b->goal_lock_until = level.time + 3.0f;
    b->next_path_time = 0.0f;
    return true;
}

/* Advance a two-stage flank (Stage 1: alternate-route flank_wp -> Stage 2: pinch flank_target).
 * Keeps paired flank partners synchronized when pivoting onto the target! Returns true while flank continues. */
qboolean JB_StepFlankGoal(edict_t *bot_ent, jb_bot_t *b)
{
    edict_t *pe = NULL;
    jb_bot_t *pb = NULL;

    if (!bot_ent || !b || b->goal_type != JB_GOAL_FLANK || JB_IsExplorePacifist())
        return false;

    if (level.time >= b->flank_until)
    {
        JB_ClearFlankState(b);
        return false;
    }

    /* Validate live flank partner; if partner died or broke off, finish the flank cleanly solo */
    if (b->flank_partner >= 0 && b->flank_partner < MAX_CLIENTS)
    {
        pe = g_edicts + 1 + b->flank_partner;
        pb = &jb_bots[b->flank_partner];
        if (!pb->active || !JB_ModIsPlayerAlive(pe) ||
            pe->client->pers.team != bot_ent->client->pers.team ||
            pb->goal_type != JB_GOAL_FLANK)
        {
            b->flank_partner = -1;
            pe = NULL;
            pb = NULL;
        }
    }

    if (!b->flank_reached_wp)
    {
        qboolean self_at_wp = (jb_flank_dist3d(bot_ent->s.origin, b->flank_wp) < 165.0f) ? true : false;
        qboolean partner_at_wp = (pe && jb_flank_dist3d(pe->s.origin, b->flank_wp) < 165.0f) ? true : false;
        if (self_at_wp || partner_at_wp)
        {
            b->flank_reached_wp = true;
            if (pb)
            {
                pb->flank_reached_wp = true;
                VectorCopy(pb->flank_target, pb->goal_pos);
                pb->next_path_time = 0.0f;
            }
            VectorCopy(b->flank_target, b->goal_pos);
            b->next_path_time = 0.0f;
        }
        else
        {
            VectorCopy(b->flank_wp, b->goal_pos);
        }
    }
    else
    {
        if (jb_flank_dist3d(bot_ent->s.origin, b->flank_target) < 150.0f)
        {
            JB_ClearFlankState(b);
            return false;
        }
        VectorCopy(b->flank_target, b->goal_pos);
    }

    b->goal_lock_until = level.time + 1.8f;
    return true;
}
