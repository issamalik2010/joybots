/*
 * jb_brain.c -- Utility AI with commitment hysteresis, HMG/cooling/armor/health
 *               prioritization, honest item discovery & respawn timing,
 *               ReaperBot exploration drive, and distinct DM vs. Bagman tactics.
 */

#include "jb_bot.h"
#include "../g_func.h"
#include <math.h>
#include <string.h>

/* =========================================================================
 * Inventory & State Queries (exact MonkeyMod 2.0 semantics)
 * ========================================================================= */
static qboolean jb_is_bagman(void)
{
    if (JB_MOD_IS_CRASH())
        return false;
    if (!teamplay || teamplay->value <= 0)
        return false;
    if ((int)teamplay->value == TM_GANGBANG)
        return false;
    return (jb_nav.has_safe[1] || jb_nav.has_safe[2]) ? true : false;
}

static int jb_inv_count(const edict_t *ent, const char *pickup_name)
{
    gitem_t *it;
    if (!ent || !ent->client)
        return 0;
    it = FindItem((char *)pickup_name);
    if (!it)
        return 0;
    return ent->client->pers.inventory[ITEM_INDEX(it)];
}

qboolean JB_BotHasHMG(const edict_t *ent)
{
    return jb_inv_count(ent, "Heavy machinegun") > 0;
}

qboolean JB_BotHasHMGCooling(const edict_t *ent)
{
    if (!ent || !ent->client)
        return false;
    return (ent->client->pers.pistol_mods & WEAPON_MOD_COOLING_JACKET) ? true : false;
}

int JB_BotArmorSlotValue(const edict_t *ent, int slot)
{
    int v = 0;
    if (slot == 0)
    {
        v = jb_inv_count(ent, "Helmet Armor Heavy");
        if (v <= 0) v = jb_inv_count(ent, "Helmet Armor");
    }
    else if (slot == 1)
    {
        v = jb_inv_count(ent, "Jacket Armor Heavy");
        if (v <= 0) v = jb_inv_count(ent, "Jacket Armor");
    }
    else
    {
        v = jb_inv_count(ent, "Legs Armor Heavy");
        if (v <= 0) v = jb_inv_count(ent, "Legs Armor");
    }
    return v;
}

static qboolean jb_has_heavy_armor_slot(const edict_t *ent, int slot)
{
    if (slot == 0) return jb_inv_count(ent, "Helmet Armor Heavy") > 0;
    if (slot == 1) return jb_inv_count(ent, "Jacket Armor Heavy") > 0;
    return jb_inv_count(ent, "Legs Armor Heavy") > 0;
}

int JB_BotArmorTotal(const edict_t *ent)
{
    return JB_BotArmorSlotValue(ent, 0) +
           JB_BotArmorSlotValue(ent, 1) +
           JB_BotArmorSlotValue(ent, 2);
}

int JB_BotTotalCash(const edict_t *ent)
{
    if (!ent || !ent->client)
        return 0;
    return ent->client->pers.currentcash + ent->client->pers.bagcash;
}

static qboolean jb_is_dropped_raided_bag(const edict_t *e)
{
    if (!e || !e->inuse || e->solid == SOLID_NOT || (e->svflags & SVF_NOCLIENT))
        return false;
    if (e->currentcash >= 0)
        return false;
    if (e->classname && strncmp(e->classname, "item_cash", 9) == 0)
        return true;
    if (e->item && e->item->pickup_name &&
        (!strcmp(e->item->pickup_name, "Cash") ||
         !strcmp(e->item->pickup_name, "Small Cash Bag") ||
         !strcmp(e->item->pickup_name, "Large Cash Bag")))
        return true;
    return false;
}

static float jb_weapon_ammo_ratio(const edict_t *ent, int wslot)
{
    int cur = 0, mx = 100;
    if (!ent || !ent->client)
        return 1.0f;
#ifdef JB_MOD_CRASH
    (void)wslot;
    (void)cur;
    (void)mx;
    return 1.0f;
#else
    switch (wslot)
    {
    case JB_W_HMG:
        cur = jb_inv_count(ent, "308cal");
        mx = ent->client->pers.max_slugs > 0 ? ent->client->pers.max_slugs : 90;
        break;
    case JB_W_TOMMY:
    case JB_W_PISTOL:
        cur = jb_inv_count(ent, "Bullets");
        mx = ent->client->pers.max_bullets > 0 ? ent->client->pers.max_bullets : 200;
        break;
    case JB_W_SHOTGUN:
        cur = jb_inv_count(ent, "Shells");
        mx = ent->client->pers.max_shells > 0 ? ent->client->pers.max_shells : 100;
        break;
    case JB_W_BAZOOKA:
        cur = jb_inv_count(ent, "Rockets");
        mx = ent->client->pers.max_rockets > 0 ? ent->client->pers.max_rockets : 25;
        break;
    case JB_W_FLAME:
        cur = jb_inv_count(ent, "Gas");
        mx = ent->client->pers.max_cells > 0 ? ent->client->pers.max_cells : 200;
        break;
    case JB_W_GRENADE:
        cur = jb_inv_count(ent, "Grenades");
        mx = ent->client->pers.max_grenades > 0 ? ent->client->pers.max_grenades : 12;
        break;
    default:
        return 1.0f;
    }
    return (float)cur / (float)(mx > 0 ? mx : 1);
#endif
}

static qboolean jb_owns_weapon_slot(const edict_t *ent, int wslot)
{
    switch (wslot)
    {
    case JB_W_HMG:      return jb_inv_count(ent, "Heavy machinegun") > 0;
    case JB_W_TOMMY:    return jb_inv_count(ent, "Tommygun") > 0;
    case JB_W_SHOTGUN:  return jb_inv_count(ent, "Shotgun") > 0;
    case JB_W_BAZOOKA:  return jb_inv_count(ent, "Bazooka") > 0;
    case JB_W_FLAME:    return jb_inv_count(ent, "FlameThrower") > 0;
    case JB_W_GRENADE:  return jb_inv_count(ent, "Grenade Launcher") > 0;
    case JB_W_PISTOL:   return jb_inv_count(ent, "Pistol") > 0 || jb_inv_count(ent, "SPistol") > 0;
    default:            return true;
    }
}

static qboolean jb_map_has_special_safe(void)
{
    int si, di;
    if (!jb_nav.loaded_nod)
        return true;
    for (si = 0; si < jb_nav.num_safes; si++)
    {
        if (jb_nav.safes[si].num_openers > 0)
            return true;
        for (di = 0; di < jb_nav.safes[si].num_doors; di++)
        {
            if (!jb_nav.safes[si].doors[di].blocks_in_bottom)
                return true;
        }
    }
    return false;
}

static qboolean jb_map_has_shootable_crusher(void)
{
    int si, di, oi;
    for (si = 0; si < jb_nav.num_safes; si++)
    {
        qboolean has_open_crusher = false;
        for (di = 0; di < jb_nav.safes[si].num_doors; di++)
        {
            if (!jb_nav.safes[si].doors[di].blocks_in_bottom)
            {
                has_open_crusher = true;
                break;
            }
        }
        if (!has_open_crusher)
            continue;
        for (oi = 0; oi < jb_nav.safes[si].num_openers; oi++)
        {
            if (jb_nav.safes[si].openers[oi].shootable &&
                jb_nav.safes[si].openers[oi].ent && jb_nav.safes[si].openers[oi].ent->inuse)
                return true;
        }
    }
    return false;
}

static qboolean jb_point_sees_shootable_btn(const vec3_t eye, edict_t *btn, edict_t *passent)
{
    float mid_x, mid_y, mid_z, dx_in, dy_in, xf, yf;
    vec3_t probe;
    trace_t tr;

    if (!btn || !btn->inuse || btn->takedamage != DAMAGE_YES)
        return false;
    mid_x = 0.5f * (btn->absmin[0] + btn->absmax[0]);
    mid_y = 0.5f * (btn->absmin[1] + btn->absmax[1]);
    mid_z = 0.5f * (btn->absmin[2] + btn->absmax[2]);
    dx_in = (btn->absmax[0] - btn->absmin[0]) * 0.25f;
    dy_in = (btn->absmax[1] - btn->absmin[1]) * 0.25f;
    if (dx_in > 4.0f) dx_in = 4.0f;
    if (dy_in > 4.0f) dy_in = 4.0f;
    xf = (eye[0] < mid_x) ? (btn->absmin[0] + dx_in) : (btn->absmax[0] - dx_in);
    yf = (eye[1] < mid_y) ? (btn->absmin[1] + dy_in) : (btn->absmax[1] - dy_in);

    if (eye[0] < btn->absmin[0] || eye[0] > btn->absmax[0])
    {
        VectorSet(probe, xf, mid_y, btn->absmax[2] - 6.0f);
        if (VectorDistance((vec_t *)eye, probe) < 2050.0f && gi.inPVS((vec_t *)eye, probe))
        {
            tr = gi.trace((vec_t *)eye, vec3_origin, vec3_origin, probe, passent, MASK_SHOT);
            if (tr.ent == btn)
                return true;
        }
    }
    if (eye[1] < btn->absmin[1] || eye[1] > btn->absmax[1])
    {
        VectorSet(probe, mid_x, yf, btn->absmax[2] - 6.0f);
        if (VectorDistance((vec_t *)eye, probe) < 2050.0f && gi.inPVS((vec_t *)eye, probe))
        {
            tr = gi.trace((vec_t *)eye, vec3_origin, vec3_origin, probe, passent, MASK_SHOT);
            if (tr.ent == btn)
                return true;
        }
    }
    return false;
}

/* =========================================================================
 * Goal Names, Dominant Style Helper & Live Team + Match Sitrep
 * ========================================================================= */
const char *JB_GoalTypeName(int goal_type)
{
    switch (goal_type)
    {
    case JB_GOAL_EXPLORE:        return "EXPLORE";
    case JB_GOAL_ITEM:           return "ITEM";
    case JB_GOAL_HUNT:           return "HUNT";
    case JB_GOAL_RETREAT:        return "RETREAT";
    case JB_GOAL_BM_CASH_DROP:   return "CASH_DROP";
    case JB_GOAL_BM_DEPOSIT:     return "DEPOSIT";
    case JB_GOAL_BM_RAID_SAFE:   return "RAID_SAFE";
    case JB_GOAL_BM_DEFEND_SAFE: return "DEFEND_SAFE";
    case JB_GOAL_BM_INTERCEPT:   return "INTERCEPT";
    case JB_GOAL_MAP_ZONE:       return "MAP_ZONE";
    case JB_GOAL_BM_ESCORT:      return "ESCORT";
    case JB_GOAL_BM_ANCHOR:      return "ANCHOR";
    case JB_GOAL_CR_PLANT:           return "CR_PLANT";
    case JB_GOAL_CR_ESCORT_BOMBER:   return "CR_ESCORT_BOMBER";
    case JB_GOAL_CR_GUARD_BOMB:      return "CR_GUARD_BOMB";
    case JB_GOAL_CR_DEFUSE:          return "CR_DEFUSE";
    case JB_GOAL_CR_COVER_DEFUSE:    return "CR_COVER_DEFUSE";
    case JB_GOAL_CR_RETRIEVE_BOMB:   return "CR_RETRIEVE_BOMB";
    case JB_GOAL_CR_VIP_ESCAPE:      return "CR_VIP_ESCAPE";
    case JB_GOAL_CR_ESCORT_VIP:      return "CR_ESCORT_VIP";
    case JB_GOAL_CR_ASSASSINATE_VIP: return "CR_ASSASSINATE_VIP";
    case JB_GOAL_CR_HOLD_SITE:       return "CR_HOLD_SITE";
    case JB_GOAL_FLANK:              return "FLANK";
    default:                     return "UNKNOWN";
    }
}

int JB_BotDominantStyleIndex(const jb_persona_t *p)
{
    float vals[4];
    int best = 0, i;
    if (!p)
        return 0;
    vals[0] = p->bm_slay_drive;
    vals[1] = p->bm_cash_drive;
    vals[2] = p->bm_raid_drive;
    vals[3] = p->bm_anchor_bias;
    for (i = 1; i < 4; i++)
    {
        if (vals[i] > vals[best])
            best = i;
    }
    return best;
}

static float jb_bot_goal_jitter(const jb_bot_t *b, int salt)
{
    float x = sinf((b ? b->decision_seed : 1.0f) * 13.7f + (float)salt * 4.3f + floorf(level.time * 0.12f) * 1.9f);
    return 1.0f + x * 0.07f; /* Subtle +-7% organic decision variance */
}

void JB_BrainBuildTeamSitrep(edict_t *bot_ent, jb_bot_t *b, jb_team_sitrep_t *out)
{
    int i, mc;
    int my_team = (bot_ent && bot_ent->client) ? bot_ent->client->pers.team : 0;
    int enemy_team = (my_team == 1) ? 2 : 1;
    qboolean bagman = jb_is_bagman();
    float best_carrier_score = -1.0f;
    (void)b;

    memset(out, 0, sizeof(*out));
    out->match_time_remaining = -1.0f;

    if (!bot_ent || !bot_ent->client)
        return;

    mc = maxclients ? (int)maxclients->value : 0;
    if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;

    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        jb_bot_t *ob;
        int e_team;
        qboolean is_bot;

        if (!e->inuse || !e->client || e->deadflag || e->health <= 0)
            continue;
        if (e->client->pers.spectator != PLAYING)
            continue;
        e_team = e->client->pers.team;

        if (teamplay && teamplay->value)
        {
            if (e_team == enemy_team)
            {
                out->enemy_team_size++;
                continue;
            }
            if (e_team != my_team)
                continue;
        }
        else
        {
            if (e != bot_ent)
                out->enemy_team_size++;
            continue;
        }

        out->team_size++;
        if (jb_owns_weapon_slot(e, JB_W_HMG))
            out->mates_with_hmg++;

        if (e == bot_ent)
            continue;

        is_bot = JB_IsBot(e);
        ob = is_bot ? JB_GetBot(e) : NULL;

        if (is_bot && ob)
        {
            if (ob->goal_type == JB_GOAL_BM_CASH_DROP)
                out->mates_at_cash++;
            else if (ob->goal_type == JB_GOAL_BM_RAID_SAFE)
                out->mates_raiding++;
            else if (ob->goal_type == JB_GOAL_BM_DEFEND_SAFE)
            {
                out->mates_guarding_safe++;
                if (jb_map_has_shootable_crusher())
                    out->mates_crusher_overwatch++;
            }
            else if (ob->goal_type == JB_GOAL_BM_ANCHOR)
            {
                out->mates_anchoring++;
                if (jb_nav.has_safe[my_team] && VectorDistance(ob->goal_pos, jb_nav.safe_pos[my_team]) < 900.0f)
                    out->mates_guarding_safe++;
                if (jb_map_has_shootable_crusher())
                    out->mates_crusher_overwatch++;
            }
            else if (ob->goal_type == JB_GOAL_BM_DEPOSIT)
                out->mates_depositing++;
            else if (ob->goal_type == JB_GOAL_BM_ESCORT)
                out->mates_escorting++;
        }
        else if (bagman)
        {
            /* Infer live human teammate intent from world position, cash & velocity! */
            int ci;
            qboolean counted_cash = false;
            int h_bag = e->client->pers.bagcash;
            int h_cur = e->client->pers.currentcash;

            if (h_bag == 0)
            {
                for (ci = 0; ci < jb_nav.num_items; ci++)
                {
                    if (jb_nav.items[ci].kind == JB_ITEM_CASH_SPAWN &&
                        VectorDistance(e->s.origin, jb_nav.items[ci].origin) < 380.0f)
                    {
                        out->mates_at_cash++;
                        counted_cash = true;
                        break;
                    }
                }
            }
            if (!counted_cash && jb_nav.has_safe[enemy_team] &&
                VectorDistance(e->s.origin, jb_nav.safe_pos[enemy_team]) < 560.0f)
            {
                out->mates_raiding++;
            }
            if (h_bag == 0 && jb_nav.has_safe[my_team] && JB_BotHasRealWeapon(e) &&
                VectorDistance(e->s.origin, jb_nav.safe_pos[my_team]) < 540.0f)
            {
                out->mates_guarding_safe++;
            }
            if (h_bag >= 60 || h_cur >= 80)
                out->mates_depositing++;
        }

        /* Track friendly high-value bag carrier for opportunistic anti-body-block escort */
        if (bagman && (my_team == 1 || my_team == 2) && jb_nav.has_safe[my_team])
        {
            int bc = e->client->pers.bagcash;
            int tc = bc + e->client->pers.currentcash;
            if (bc >= 80)
            {
                float d_me = VectorDistance(bot_ent->s.origin, e->s.origin);
                float d_home = VectorDistance(e->s.origin, jb_nav.safe_pos[my_team]);
                if (d_home > 180.0f && d_me < 900.0f)
                {
                    float csc = (float)bc + (is_bot ? 0.0f : 140.0f) - d_me * 0.20f;
                    if (csc > best_carrier_score)
                    {
                        best_carrier_score = csc;
                        out->friendly_carrier = e;
                        out->friendly_carrier_is_human = !is_bot;
                        out->friendly_carrier_cash = tc;
                        VectorCopy(e->s.origin, out->friendly_carrier_pos);
                    }
                }
            }
        }
    }

    if (bagman && (my_team == 1 || my_team == 2))
    {
        float clim = (cashlimit && cashlimit->value > 0.0f) ? cashlimit->value : 0.0f;
        float tlim = (timelimit && timelimit->value > 0.0f) ? timelimit->value : 0.0f;
        out->score_diff = team_cash[my_team] - team_cash[enemy_team];

        if (clim > 0.0f)
        {
            out->cash_ratio_my = (float)team_cash[my_team] / clim;
            out->cash_ratio_enemy = (float)team_cash[enemy_team] / clim;
        }
        if (tlim > 0.0f)
        {
#ifdef JB_MOD_MMOD21
            float elapsed = (float)level.modeframe * FRAMETIME;
#else
            float elapsed = level.time - (float)level.startframe * FRAMETIME;
#endif
            if (elapsed < 0.0f) elapsed = level.time;
            out->match_time_remaining = tlim * 60.0f - elapsed;
            if (out->match_time_remaining < 0.0f)
                out->match_time_remaining = 0.0f;
        }

        out->broke_cash_push = (team_cash[my_team] < 100 && team_cash[enemy_team] < 100) ? true : false;
        out->desperate_raid_surge = (team_cash[enemy_team] >= 40 &&
            ((out->match_time_remaining >= 0.0f && out->match_time_remaining <= 90.0f && out->score_diff < 0) ||
             (out->cash_ratio_enemy >= 0.72f))) ? true : false;
        out->late_lead_protect = (!out->desperate_raid_surge &&
            ((out->match_time_remaining >= 0.0f && out->match_time_remaining <= 90.0f && out->score_diff >= 150) ||
             (out->cash_ratio_my >= 0.75f))) ? true : false;
    }
}

/* =========================================================================
 * Helper: Safe-Camper-Safe Overwatch / Anchor Vantage Selection
 *   Strictly >= 280u outside friendly safe (ZERO MOD_SAFECAMPER deaths!),
 *   honors 3D map_zone3d favorites, high_ground_bias, & crusher balconies!
 * ========================================================================= */
static qboolean jb_pick_anchor_vantage_pos(edict_t *bot_ent, jb_bot_t *b, int team,
                                           qboolean prefer_crusher, vec3_t out_pos)
{
    int i, best_node = -1;
    float best_sc = -1e9f;
    float map_mid_z = 0.5f * (jb_nav.bounds_min[2] + jb_nav.bounds_max[2]);
    qboolean has_safe = ((team == 1 || team == 2) && jb_nav.has_safe[team]) ? true : false;

    if (!jb_nav.nodes || jb_nav.num_nodes < 12)
        return false;

    /* 1. Try persona's mined 3D favorite map_zone3d spots first (strictly outside safe-camper radius!) */
    if (!prefer_crusher)
    {
        for (i = 0; i < b->profile.num_zones; i++)
        {
            vec3_t zp;
            int znode;
            float sc, d_self;
            if (Q_stricmp(b->profile.zones[i].mapname, jb_nav.mapname) != 0)
                continue;
            VectorSet(zp, b->profile.zones[i].x, b->profile.zones[i].y,
                      b->profile.zones[i].has_z ? b->profile.zones[i].z : bot_ent->s.origin[2]);
            znode = JB_NavFindNearestNode(zp, 240.0f, false, NULL);
            if (znode < 0 || znode >= jb_nav.num_nodes)
                continue;
            if (jb_nav.nodes[znode].type == JB_NODE_AIR || jb_nav.nodes[znode].type == JB_NODE_WATER)
                continue;
            if (JB_NavIsTaboo(b, znode) || JB_NavPointInHazardPush(jb_nav.nodes[znode].origin))
                continue;
            if (JB_NavIsGoalBlacklisted(b, -1, NULL, jb_nav.nodes[znode].origin))
                continue;
            if (has_safe && VectorDistance(jb_nav.nodes[znode].origin, jb_nav.safe_pos[team]) < 285.0f)
                continue; /* Strictly outside MOD_SAFECAMPER radius! */
            d_self = VectorDistance(bot_ent->s.origin, jb_nav.nodes[znode].origin);
            if (d_self > 1650.0f)
                continue;
            sc = 220.0f + b->profile.zones[i].weight * 520.0f - d_self * 0.14f + crandom() * 35.0f;
            if (sc > best_sc)
            {
                best_sc = sc;
                best_node = znode;
            }
        }
    }

    /* 2. Evaluate high-sightline choke / high-ground / safe-approach / crusher overlook nodes */
    for (i = 0; i < jb_nav.num_nodes; i++)
    {
        float d_self, sc, z_rel;
        if (jb_nav.nodes[i].type == JB_NODE_AIR || jb_nav.nodes[i].type == JB_NODE_WATER)
            continue;
        if (jb_nav.num_nodes >= 25 && jb_nav.nodes[i].num_edges < 2)
            continue;
        if (JB_NavIsTaboo(b, i) || JB_NavPointInHazardPush(jb_nav.nodes[i].origin))
            continue;
        if (JB_NavIsGoalBlacklisted(b, -1, NULL, jb_nav.nodes[i].origin))
            continue;
        if (has_safe && VectorDistance(jb_nav.nodes[i].origin, jb_nav.safe_pos[team]) < 285.0f)
            continue; /* Guaranteed zero MOD_SAFECAMPER! */

        d_self = VectorDistance(bot_ent->s.origin, jb_nav.nodes[i].origin);
        if (d_self > (prefer_crusher ? 1750.0f : 1250.0f))
            continue;

        sc = 120.0f + (float)jb_nav.nodes[i].num_edges * 14.0f - d_self * 0.12f + crandom() * 30.0f;
        /* Vertical high-ground affinity (e.g. Killa/elfor/SaintRat take upper decks; MrDamage/n@m stay low) */
        z_rel = (jb_nav.nodes[i].origin[2] - map_mid_z) / 140.0f;
        if (z_rel > 1.5f) z_rel = 1.5f;
        if (z_rel < -1.5f) z_rel = -1.5f;
        sc += z_rel * (b->profile.high_ground_bias - 0.50f) * 160.0f;

        if (has_safe)
        {
            float d_safe = VectorDistance(jb_nav.nodes[i].origin, jb_nav.safe_pos[team]);
            if (d_safe >= 320.0f && d_safe <= 980.0f)
                sc += 65.0f * b->profile.bm_safe_defense;
        }

        if (prefer_crusher)
        {
            vec3_t eye_n;
            int si, sees_cnt = 0;
            VectorCopy(jb_nav.nodes[i].origin, eye_n);
            eye_n[2] += 28.0f;
            for (si = 0; si < jb_nav.num_safes; si++)
            {
                int oi = JB_NavFindSafeOpener(eye_n, si, false, true);
                if (oi >= 0 && jb_point_sees_shootable_btn(eye_n, jb_nav.safes[si].openers[oi].ent, bot_ent))
                {
                    sees_cnt++;
                    sc += (jb_nav.safes[si].team == team) ? 420.0f : 280.0f;
                }
            }
            if (sees_cnt >= 2)
                sc += 180.0f;
        }

        if (sc > best_sc)
        {
            best_sc = sc;
            best_node = i;
        }
    }

    if (best_node >= 0)
    {
        VectorCopy(jb_nav.nodes[best_node].origin, out_pos);
        return true;
    }
    return false;
}

/* =========================================================================
 * Helper: Safe Defense Perimeter Point (avoids MOD_SAFECAMPER kill radius!)
 * ========================================================================= */
static qboolean jb_pick_safe_guard_pos(edict_t *bot_ent, jb_bot_t *b, int team, vec3_t out_pos)
{
    int i, best_node = -1, fallback_node = -1;
    float best_sc = -1e9f, fallback_sc = -1e9f;
    vec3_t safe_p, view_ang, cur_fwd;
    qboolean has_crusher = jb_map_has_shootable_crusher();
    float max_guard_d = has_crusher ? 1850.0f : 1150.0f;

    if (team != 1 && team != 2)
        return false;
    if (!jb_nav.has_safe[team])
        return false;
    VectorCopy(jb_nav.safe_pos[team], safe_p);
    VectorSet(view_ang, 0.0f, b->cur_angles[YAW], 0.0f);
    AngleVectors(view_ang, cur_fwd, NULL, NULL);
    cur_fwd[2] = 0.0f;
    VectorNormalize(cur_fwd);

    for (i = 0; jb_nav.nodes && i < jb_nav.num_nodes; i++)
    {
        float d, d_self, fwd_dot = 0.0f;
        float sc;
        vec3_t to_n;
        if (jb_nav.nodes[i].type == JB_NODE_AIR || jb_nav.nodes[i].type == JB_NODE_WATER)
            continue;
        if (jb_nav.num_nodes >= 25 && jb_nav.nodes[i].num_edges < 2)
            continue; /* Never patrol into 1-edge dead-end crate pockets (fixes team_stack defender reversals/stucks!) */
        if (JB_NavPointInHazardPush(jb_nav.nodes[i].origin))
            continue;
        d = VectorDistance(jb_nav.nodes[i].origin, safe_p);
        if (d < 220.0f || d > max_guard_d)
            continue;
        if (JB_NavIsTaboo(b, i))
            continue;
        if (JB_NavIsGoalBlacklisted(b, -1, NULL, jb_nav.nodes[i].origin))
            continue;
        d_self = VectorDistance(jb_nav.nodes[i].origin, bot_ent->s.origin);
        if (d_self < (has_crusher ? 340.0f : 360.0f))
            continue; /* Rotate to a clean forward perimeter leg (>=500u preferred, >=360u fallback on non-crusher maps)! */
        VectorSubtract(jb_nav.nodes[i].origin, bot_ent->s.origin, to_n);
        to_n[2] = 0.0f;
        if (VectorLength(to_n) > 8.0f)
        {
            VectorNormalize(to_n);
            fwd_dot = DotProduct(cur_fwd, to_n);
        }
        sc = 620.0f - fabsf(d - (has_crusher ? 1150.0f : 520.0f)) * (has_crusher ? 0.35f : 1.0f) +
             fwd_dot * 185.0f + crandom() * 40.0f;
        if (!has_crusher && fwd_dot < -0.15f)
            sc -= 200.0f; /* Strongly prefer continuous forward loop over hairpin perimeter reversals! */
        else if (fwd_dot < -0.30f)
            sc -= 160.0f;
        if (jb_nav.nodes[i].flags & JB_NF_VERIFIED)
            sc += 40.0f;
        /* Sightline to safe is ideal for intercepting raiders */
        {
            vec3_t a, c;
            trace_t tr;
            VectorCopy(jb_nav.nodes[i].origin, a); a[2] += 28.0f;
            VectorCopy(safe_p, c); c[2] += 24.0f;
            tr = gi.trace(a, vec3_origin, vec3_origin, c, bot_ent, MASK_SOLID);
            if (tr.fraction == 1.0f)
                sc += 95.0f;

            /* On crusher-denial maps (e.g. team_embm_b10), strongly prefer elevated sniper balconies /
             * central-deck overwatch nodes with clear MASK_SHOT LOS to shootable crusher buttons! */
            if (has_crusher)
            {
                int si, sees_cnt = 0;
                for (si = 0; si < jb_nav.num_safes; si++)
                {
                    int oi = JB_NavFindSafeOpener(a, si, false, true);
                    if (oi >= 0 && jb_point_sees_shootable_btn(a, jb_nav.safes[si].openers[oi].ent, bot_ent))
                    {
                        sees_cnt++;
                        sc += (jb_nav.safes[si].team == team) ? 380.0f : 260.0f;
                    }
                }
                if (sees_cnt >= 2)
                    sc += 180.0f; /* Dual-crusher overlook (e.g. upper sniper balcony or central island!) */
            }
        }
        if (d_self >= (has_crusher ? 460.0f : 500.0f))
        {
            if (sc > best_sc)
            {
                best_sc = sc;
                best_node = i;
            }
        }
        else if (sc > fallback_sc)
        {
            fallback_sc = sc;
            fallback_node = i;
        }
    }

    if (best_node < 0)
        best_node = fallback_node;
    if (best_node >= 0)
    {
        VectorCopy(jb_nav.nodes[best_node].origin, out_pos);
        return true;
    }

    return false;
}

/* =========================================================================
 * Reachability & Vertical-Aware Distance Helpers
 * ========================================================================= */
static float jb_eff_dist(const vec3_t a, const vec3_t b)
{
    float dx = a[0] - b[0];
    float dy = a[1] - b[1];
    float dz = fabsf(a[2] - b[2]);
    return sqrtf(dx * dx + dy * dy) + dz * 3.8f;
}

static float jb_dist2d_brain(const vec3_t a, const vec3_t b)
{
    float dx = a[0] - b[0];
    float dy = a[1] - b[1];
    return sqrtf(dx * dx + dy * dy);
}

/* Estimate reachability of an item/fixture so bots prefer connected, same-floor/pathable goals
 * and NEVER obsess over a wall-divided shotgun 52u away or an un-noded upper-floor HMG! */
static float jb_goal_reachability_mult(edict_t *bot_ent, const jb_bot_t *b, const vec3_t target_pos, const edict_t *target_ent, int nearest_node)
{
    float dz = fabsf(target_pos[2] - bot_ent->s.origin[2]);
    float d2d = jb_dist2d_brain(bot_ent->s.origin, target_pos);

    if (nearest_node >= 0 && nearest_node < jb_nav.num_nodes)
    {
        if (JB_NavIsTaboo(b, nearest_node))
            return 0.0f;
        if (fabsf(jb_nav.nodes[nearest_node].origin[2] - target_pos[2]) > 104.0f)
            return 0.0f; /* Never chase a wrong-floor-snapped item (fixes team_jf z=209 balcony under-circling!) */
        if (jb_nav.num_nodes >= 25 && jb_nav.nodes[nearest_node].num_edges <= 0 && d2d > 200.0f)
            return 0.22f;
        /* If standing very close on the wrong floor or behind a solid wall with NO direct path, verify node */
        if (d2d < 140.0f && dz > 56.0f && b->cur_node == nearest_node)
            return 0.0f;
        return 1.0f;
    }

    /* No linked nav node near this item yet: never chase across floors or through a close solid wall! */
    if (dz > 64.0f)
        return 0.0f;
    if (d2d < 280.0f)
    {
        vec3_t eye, dst;
        trace_t tr;
        VectorCopy(bot_ent->s.origin, eye); eye[2] += bot_ent->viewheight;
        VectorCopy(target_pos, dst); dst[2] += 14.0f;
        tr = gi.trace(eye, vec3_origin, vec3_origin, dst, bot_ent, MASK_SOLID);
        if ((tr.fraction < 0.94f && tr.ent != target_ent) ||
            JB_NavLineBlockedByOpaqueWater(eye, dst, bot_ent))
            return 0.0f;
    }
    if (jb_nav.num_nodes >= 30 && d2d > 360.0f)
        return 0.35f;
    return 1.0f;
}

/* =========================================================================
 * Utility Goal Scoring (DM + Bagman + Honest Discovery + Hysteresis)
 * ========================================================================= */
static void jb_evaluate_goals(edict_t *bot_ent, jb_bot_t *b)
{
    qboolean bagman = jb_is_bagman();
    qboolean weapons_stay = (dmflags && ((int)dmflags->value & DF_WEAPONS_STAY)) ? true : false;
    int my_team = bot_ent->client->pers.team;
    int enemy_team = (my_team == 1) ? 2 : 1;
    qboolean has_hmg = JB_BotHasHMG(bot_ent);
    qboolean has_cool = JB_BotHasHMGCooling(bot_ent);
    qboolean has_gun = JB_BotHasRealWeapon(bot_ent);
    int hp = bot_ent->health;
    int total_cash = JB_BotTotalCash(bot_ent);
    int bag_cash = bot_ent->client->pers.bagcash;
    int cur_cash = bot_ent->client->pers.currentcash;
    qboolean special_safe = bagman ? jb_map_has_special_safe() : false;
    float dep_thr = (b->profile.bm_deposit_threshold > 0.0f) ? b->profile.bm_deposit_threshold : 40.0f;
    float dep_greedy = (b->profile.bm_deposit_greedy > 0.0f) ? b->profile.bm_deposit_greedy : 65.0f;
    float eff_cash = (float)cur_cash + (float)bag_cash * 1.45f;
    qboolean deposit_locked = (bagman && total_cash > 0 &&
                               b->goal_type == JB_GOAL_BM_DEPOSIT &&
                               level.time < b->goal_lock_until) ? true : false;
    const float *w_prefs = bagman ? b->profile.w_bm : b->profile.w_dm;

    int best_type = JB_GOAL_EXPLORE;
    float best_score = 32.0f; /* Baseline ReaperBot curiosity exploration drive */
    int best_item_idx = -1;
    edict_t *best_ent = NULL;
    vec3_t best_pos, cur_fwd;
    int discovered_power_items = 0;
    int total_hmgs = 0, discovered_hmgs = 0;
    qboolean team_has_hmg = has_hmg;
    jb_team_sitrep_t sitrep;
    qboolean allow_loot = JB_BehavEnabled(JB_BEHAV_LOOT);
    qboolean allow_bm = JB_BehavEnabled(JB_BEHAV_BAGMAN);
    qboolean allow_anchor = JB_BehavEnabled(JB_BEHAV_ANCHOR);
    qboolean fresh_spawn = ((level.time - b->spawn_time) < 7.5f) ? true : false;
    qboolean has_death_mem = (b->last_death_time > 0.0f && (level.time - b->last_death_time) < 11.0f) ? true : false;
    int i;

    /* Pacifist full-map exploration mode: ignore all combat/loot/objective goals and fan out across 3D map! */
    if (JB_IsExplorePacifist())
    {
        int enode = JB_NavPickExplorationNode(bot_ent, b);
        JB_ClearFlankState(b);
        b->goal_type = JB_GOAL_EXPLORE;
        b->goal_score = 100.0f;
        b->goal_item_idx = -1;
        b->goal_ent = NULL;
        if (jb_nav.nodes && enode >= 0 && enode < jb_nav.num_nodes)
            VectorCopy(jb_nav.nodes[enode].origin, b->goal_pos);
        else
            VectorCopy(bot_ent->s.origin, b->goal_pos);
        b->goal_start_time = level.time;
        b->goal_lock_until = level.time + 7.5f;
        b->next_path_time = 0.0f;
        return;
    }

    JB_BrainBuildTeamSitrep(bot_ent, b, &sitrep);
    team_has_hmg = (has_hmg || sitrep.mates_with_hmg > 0) ? true : false;

    if (dep_thr < (special_safe ? 25.0f : 30.0f)) dep_thr = special_safe ? 25.0f : 30.0f;
    if (dep_thr > 60.0f) dep_thr = 60.0f;
    if (dep_greedy < dep_thr + 20.0f) dep_greedy = dep_thr + 20.0f;
    if (dep_greedy > 105.0f) dep_greedy = 105.0f;

    VectorCopy(bot_ent->s.origin, best_pos);

    /* Forward heading for anti-U-turn cruising momentum */
    {
        vec3_t vel2d, vang;
        VectorSet(vel2d, bot_ent->velocity[0], bot_ent->velocity[1], 0.0f);
        if (VectorLength(vel2d) > 80.0f)
        {
            VectorNormalize(vel2d);
            VectorCopy(vel2d, cur_fwd);
        }
        else
        {
            VectorSet(vang, 0.0f, b->cur_angles[YAW], 0.0f);
            AngleVectors(vang, cur_fwd, NULL, NULL);
            cur_fwd[2] = 0.0f;
            if (VectorLength(cur_fwd) > 0.01f)
                VectorNormalize(cur_fwd);
        }
    }

    /* Boost exploration early when key map fixtures (especially HMGs!) aren't discovered yet */
    for (i = 0; i < jb_nav.num_items; i++)
    {
        if (jb_nav.items[i].kind == JB_ITEM_HMG)
        {
            total_hmgs++;
            if (jb_nav.items[i].discovered)
                discovered_hmgs++;
        }
        if (jb_nav.items[i].discovered &&
            (jb_nav.items[i].kind == JB_ITEM_HMG ||
             jb_nav.items[i].kind == JB_ITEM_HMG_COOLING ||
             jb_nav.items[i].kind == JB_ITEM_ARMOR_HEAVY ||
             jb_nav.items[i].kind == JB_ITEM_CASH_SPAWN))
        {
            discovered_power_items++;
        }
    }
    if (total_hmgs > 0 && discovered_hmgs == 0 && has_gun && total_cash < 40 &&
        (!bagman || (b->profile.bm_slay_drive >= 0.65f && sitrep.mates_at_cash > 0)))
        best_score = 275.0f;
    else if (discovered_power_items < 3 && !bagman)
        best_score = 82.0f;
    else if (jb_nav.num_nodes < 35 && !bagman)
        best_score = 54.0f;

    /* ---------------------------------------------------------------------
     * 1. Score all HONESTLY DISCOVERED permanent fixtures (HMG, Cooling, Armor, Health, Weapons, Ammo, Cash Drops)
     * --------------------------------------------------------------------- */
    for (i = 0; i < jb_nav.num_items; i++)
    {
        jb_known_item_t *it = &jb_nav.items[i];
        float d, eff_d, score = 0.0f, dist_factor, reach_mult;
        float pre_window = 2.2f;
        qboolean timing_respawn = false;

        if (!it->ent || !it->ent->inuse)
            continue;
        if (it->kind == JB_ITEM_CASH_SPAWN && !allow_bm)
            continue;
        if (it->kind != JB_ITEM_CASH_SPAWN && !allow_loot)
            continue;
        if (JB_NavIsGoalBlacklisted(b, i, it->ent, it->origin))
            continue;

        /* Urgent opportunistic weapon sight check when only holding Pistol/Pipe */
        if (!it->discovered)
        {
            if (!has_gun && (it->kind == JB_ITEM_HMG || (it->kind == JB_ITEM_WEAPON &&
                it->weapon_slot != JB_W_PISTOL && it->weapon_slot != JB_W_PIPE)) &&
                it->ent->solid != SOLID_NOT && !(it->ent->svflags & SVF_NOCLIENT) &&
                fabsf(it->origin[2] - bot_ent->s.origin[2]) <= 96.0f &&
                VectorDistance(bot_ent->s.origin, it->origin) < 680.0f &&
                gi.inPVS(bot_ent->s.origin, it->origin))
            {
                vec3_t eye, dst;
                trace_t ltr;
                VectorCopy(bot_ent->s.origin, eye); eye[2] += bot_ent->viewheight;
                VectorCopy(it->origin, dst); dst[2] += 12.0f;
                ltr = gi.trace(eye, vec3_origin, vec3_origin, dst, bot_ent, MASK_OPAQUE);
                if ((ltr.fraction >= 0.94f || ltr.ent == it->ent) &&
                    !JB_NavLineBlockedByOpaqueWater(eye, dst, bot_ent))
                {
                    it->discovered = 1;
                    it->available = 1;
                }
            }
            if (!it->discovered)
                continue;
        }

        if (it->kind == JB_ITEM_CASH_SPAWN && level.time < b->cash_spot_cooldown_until &&
            jb_dist2d_brain(it->origin, b->cash_spot_cooldown_pos) < 120.0f)
        {
            continue;
        }

        reach_mult = jb_goal_reachability_mult(bot_ent, b, it->origin, it->ent, it->nearest_node);
        if (reach_mult <= 0.0f && it->kind == JB_ITEM_CASH_SPAWN && jb_nav.num_nodes < 120)
            reach_mult = 0.85f;
        if (reach_mult <= 0.0f)
            continue;

        d = VectorDistance(bot_ent->s.origin, it->origin);

        /* Pro Quake/Kingpin item timing: high item_camp_bias rotates early from afar (~4.8s out),
         * matched to travel time so the bot arrives right as the item spawns instead of freezing 5s on an empty pad! */
        if (it->kind == JB_ITEM_HMG || it->kind == JB_ITEM_HMG_COOLING || it->kind == JB_ITEM_ARMOR_HEAVY)
        {
            float max_pre = 2.0f + b->profile.item_camp_bias * 2.8f;
            float travel_est = d / 265.0f;
            float pad_slack = 0.55f + b->profile.item_camp_bias * 0.65f; /* <= 1.20s wait on arrival */
            pre_window = travel_est + pad_slack;
            if (pre_window > max_pre)
                pre_window = max_pre;
        }

        if (!it->available)
        {
            if ((it->kind == JB_ITEM_HMG || it->kind == JB_ITEM_HMG_COOLING || it->kind == JB_ITEM_ARMOR_HEAVY) &&
                !sitrep.desperate_raid_surge &&
                it->next_expected_spawn > 0.0f &&
                (it->next_expected_spawn - level.time) <= pre_window &&
                (it->next_expected_spawn - level.time) >= -0.35f)
            {
                timing_respawn = true;
            }
            else
            {
                continue;
            }
        }
        if (it->kind == JB_ITEM_CASH_SPAWN ||
            (it->nearest_node >= 0 &&
             (it->kind == JB_ITEM_HMG || it->kind == JB_ITEM_HMG_COOLING || it->kind == JB_ITEM_ARMOR_HEAVY)))
        {
            eff_d = jb_dist2d_brain(bot_ent->s.origin, it->origin) + fabsf(it->origin[2] - bot_ent->s.origin[2]) * 1.15f;
        }
        else
        {
            eff_d = jb_eff_dist(bot_ent->s.origin, it->origin);
        }
        dist_factor = 1.0f / (1.0f + eff_d / 820.0f);

        switch (it->kind)
        {
        case JB_ITEM_HMG:
            if (!has_hmg)
            {
                float slay_aff = 0.88f + 0.32f * b->profile.bm_slay_drive;
                score = (has_gun ? 185.0f : 360.0f) * b->profile.hmg_priority * (bagman ? slay_aff : 1.0f);
                if (!has_gun && eff_d < 780.0f)
                {
                    score += 290.0f * (1.0f - eff_d / 920.0f);
                    dist_factor = 1.0f / (1.0f + eff_d / 1400.0f);
                }
                if (has_cool) score += 45.0f;
                if (fresh_spawn) score *= (0.82f + 0.42f * b->profile.rearm_discipline);
                if (bagman && !team_has_hmg && !sitrep.desperate_raid_surge &&
                    bag_cash == 0 && (float)cur_cash < dep_greedy && !(special_safe && total_cash >= 10))
                {
                    int hmg_chasers = 0, mi;
                    for (mi = 0; mi < (int)maxclients->value; mi++)
                    {
                        edict_t *tm = g_edicts + 1 + mi;
                        jb_bot_t *tb;
                        if (tm == bot_ent || !tm->inuse || !tm->client || tm->deadflag ||
                            tm->client->pers.team != my_team)
                            continue;
                        tb = JB_GetBot(tm);
                        if (tb && tb->goal_type == JB_GOAL_ITEM && tb->goal_item_idx == i)
                            hmg_chasers++;
                    }
                    if (hmg_chasers == 0)
                    {
                        /* Continuous slay_drive pulls slayers first while still letting others contest if needed */
                        float contest_bonus = (special_safe ? 130.0f : 280.0f) * (0.45f + 0.85f * b->profile.bm_slay_drive);
                        score += contest_bonus;
                        dist_factor = 1.0f / (1.0f + eff_d / (special_safe ? 2400.0f : 2800.0f));
                    }
                }
            }
            else if (!weapons_stay && jb_weapon_ammo_ratio(bot_ent, JB_W_HMG) < 0.45f)
            {
                score = 88.0f * b->profile.hmg_priority;
            }
            break;

        case JB_ITEM_HMG_COOLING:
            if (!has_cool)
            {
                score = 132.0f * b->profile.hmg_priority * (0.78f + 0.44f * b->profile.item_camp_bias);
                if (has_hmg) score += 55.0f;
                if (fresh_spawn) score *= (0.80f + 0.45f * b->profile.rearm_discipline);
            }
            break;

        case JB_ITEM_ARMOR_HEAVY:
            {
                int cur_a = JB_BotArmorSlotValue(bot_ent, it->armor_slot);
                qboolean already_heavy = jb_has_heavy_armor_slot(bot_ent, it->armor_slot);
                if (!already_heavy || cur_a < 155)
                {
                    float deficit = (200.0f - (float)cur_a) / 200.0f;
                    score = (72.0f + deficit * 76.0f) * (0.80f + 0.40f * b->profile.item_camp_bias);
                    if (it->armor_slot == 1) score += 16.0f;
                    if (bagman && total_cash >= 60) score += 20.0f;
                    if (fresh_spawn) score *= (0.78f + 0.50f * b->profile.rearm_discipline);
                }
            }
            break;

        case JB_ITEM_ARMOR_LIGHT:
            {
                int cur_a = JB_BotArmorSlotValue(bot_ent, it->armor_slot);
                if (!jb_has_heavy_armor_slot(bot_ent, it->armor_slot) && cur_a < 25)
                {
                    float deficit = (100.0f - (float)cur_a) / 100.0f;
                    score = 38.0f + deficit * 42.0f;
                }
            }
            break;

        case JB_ITEM_HEALTH:
            if (hp < 62)
            {
                float missing = (float)(bot_ent->max_health - hp) / 100.0f;
                score = missing * 125.0f;
                if (hp < 50) score += 45.0f;
                if (hp < 30) score += 70.0f;
                if (hp < (int)b->profile.retreat_hp) score += 35.0f;
                if (bagman && total_cash >= 60) score += 25.0f;
            }
            break;

        case JB_ITEM_WEAPON:
            if (it->weapon_slot == JB_W_PISTOL || it->weapon_slot == JB_W_PIPE)
            {
                score = 0.0f;
            }
            else if (!jb_owns_weapon_slot(bot_ent, it->weapon_slot))
            {
                float wpref = (it->weapon_slot < JB_W_COUNT) ? w_prefs[it->weapon_slot] : 0.1f;
                if (!has_gun)
                {
                    /* Underarmed survival priority: ALWAYS grab a nearby Shotgun/Tommy/Bazooka/etc.
                     * over running to a distant cash drop or dueling with a Pistol! */
                    score = 335.0f * (0.85f + wpref * 1.15f);
                    if (eff_d < 760.0f)
                        score += 275.0f * (1.0f - eff_d / 900.0f);
                    dist_factor = 1.0f / (1.0f + eff_d / 1350.0f);
                }
                else if (wpref >= 0.35f)
                {
                    float base_w = has_hmg ? (bagman ? 20.0f : 34.0f) : (bagman ? 34.0f : 50.0f);
                    score = base_w * (0.55f + wpref * 2.4f);
                }
            }
            else if (!weapons_stay && jb_weapon_ammo_ratio(bot_ent, it->weapon_slot) < 0.22f)
            {
                score = bagman ? 38.0f : 52.0f;
            }
            break;

        case JB_ITEM_AMMO:
            if (jb_owns_weapon_slot(bot_ent, it->weapon_slot))
            {
                float ratio = jb_weapon_ammo_ratio(bot_ent, it->weapon_slot);
                if (ratio < (bagman ? 0.24f : 0.30f))
                {
                    score = (1.0f - ratio) * (bagman ? 58.0f : 76.0f);
                    if (it->weapon_slot == JB_W_HMG && has_hmg)
                        score *= 1.30f;
                }
            }
            break;

        case JB_ITEM_CASH_SPAWN:
            if (bagman && cur_cash < MAX_CASH_PLAYER)
            {
                /* Continuous Utility = (Team Need + Match Urgency) * Personal bm_cash_drive * Deconfliction */
                float team_need = 155.0f;
                float aff_mult = 0.65f + 0.85f * b->profile.bm_cash_drive;
                float deconf = 1.0f;

                if (sitrep.mates_at_cash == 0)
                    team_need += 95.0f; /* Zero cash coverage pulls even slayers/anchors naturally! */
                if (sitrep.team_size <= 3)
                    team_need += 42.0f; /* Small teams flex aggressively onto cash */
                if (sitrep.broke_cash_push)
                    team_need += 95.0f; /* Kick-start early match economy */
                if (team_cash[enemy_team] < 40)
                    team_need += 32.0f; /* Nothing to raid yet */

                if (sitrep.mates_at_cash == 1 && sitrep.team_size >= 4)
                    deconf = (b->profile.bm_cash_drive >= 0.65f) ? 0.92f : 0.72f;
                else if (sitrep.mates_at_cash == 2)
                    deconf = (b->profile.bm_cash_drive >= 0.70f) ? 0.74f : 0.50f;
                else if (sitrep.mates_at_cash >= 3)
                    deconf = 0.36f;

                score = team_need * aff_mult * deconf;

                if (sitrep.desperate_raid_surge)
                    score *= 0.42f; /* Clutch trailing -> surge enemy safe instead of farming $20 bills */
                if (!has_gun)
                    score *= (jb_map_has_shootable_crusher() && b->profile.bm_cash_drive >= 0.60f) ? 0.85f : 0.60f;
                if (bag_cash > 0)
                    score *= 0.20f;
                else if ((float)cur_cash >= dep_greedy)
                    score *= 0.20f;
                else if ((float)cur_cash >= dep_thr)
                {
                    float g_t = ((float)cur_cash - dep_thr) / (dep_greedy - dep_thr);
                    score *= (0.65f - 0.45f * g_t);
                }
                dist_factor = 1.0f / (1.0f + eff_d / 3800.0f);
            }
            break;

        default:
            break;
        }

        if (score <= 0.0f)
            continue;

        if (timing_respawn)
            score *= (0.78f + 0.30f * b->profile.item_camp_bias);

        if (!bagman)
            score *= (0.75f + 0.45f * b->profile.dm_item_greed);

        /* Suppress optional side-looting during clutch desperation raid surge! */
        if (sitrep.desperate_raid_surge && it->kind != JB_ITEM_CASH_SPAWN &&
            !(it->kind == JB_ITEM_HEALTH && hp < 45) && !(!has_gun && (it->kind == JB_ITEM_WEAPON || it->kind == JB_ITEM_HMG)))
        {
            score *= 0.40f;
        }

        /* Anti-feed death memory: avoid blindly running right back into a fresh killzone for optional loot */
        if (has_death_mem && it->kind != JB_ITEM_CASH_SPAWN &&
            VectorDistance(it->origin, b->last_death_pos) < 280.0f &&
            !(it->kind == JB_ITEM_HEALTH && hp < 40))
        {
            score *= 0.50f;
        }

        /* Anti-U-turn forward-momentum continuity + BSP-verified item_route_bias along forward corridors! */
        if (it->kind == JB_ITEM_ARMOR_LIGHT || it->kind == JB_ITEM_AMMO ||
            (it->kind == JB_ITEM_WEAPON && has_gun) ||
            (it->kind == JB_ITEM_HMG && has_gun && team_has_hmg) ||
            (it->kind == JB_ITEM_HEALTH && hp >= 40) ||
            ((it->kind == JB_ITEM_ARMOR_HEAVY || it->kind == JB_ITEM_HMG_COOLING) && has_gun))
        {
            vec3_t to_it;
            float fdot = 0.0f;
            VectorSubtract(it->origin, bot_ent->s.origin, to_it);
            to_it[2] = 0.0f;
            if (VectorLength(to_it) > 48.0f)
            {
                VectorNormalize(to_it);
                fdot = DotProduct(cur_fwd, to_it);
                if (fdot > 0.30f)
                {
                    score *= 1.25f;
                    if (it->kind == JB_ITEM_ARMOR_HEAVY || it->kind == JB_ITEM_HMG_COOLING)
                        score *= (1.0f + 0.35f * b->profile.item_route_bias);
                }
                else if (fdot < -0.10f)
                {
                    score *= 0.20f;
                }
            }
            if (it->kind == JB_ITEM_ARMOR_HEAVY && fdot <= 0.45f)
            {
                int total_a = JB_BotArmorSlotValue(bot_ent, 0) +
                              JB_BotArmorSlotValue(bot_ent, 1) +
                              JB_BotArmorSlotValue(bot_ent, 2);
                if (total_a >= 150)
                    score *= 0.42f;
            }
        }

        score *= dist_factor * reach_mult * jb_bot_goal_jitter(b, 100 + i);

        /* Avoid jumping into water for low-priority non-essential items (keep full pull for cash/HMG/heavy armor/needed health/first gun!) */
        if (bot_ent->waterlevel == 0 &&
            ((gi.pointcontents(it->origin) & MASK_WATER) ||
             (it->nearest_node >= 0 && JB_NavNodeIsWater(it->nearest_node))))
        {
            qboolean essential_water_item =
                (it->kind == JB_ITEM_CASH_SPAWN ||
                 it->kind == JB_ITEM_HMG ||
                 it->kind == JB_ITEM_HMG_COOLING ||
                 it->kind == JB_ITEM_ARMOR_HEAVY ||
                 (it->kind == JB_ITEM_HEALTH && hp < 60) ||
                 (!has_gun && it->kind == JB_ITEM_WEAPON &&
                  it->weapon_slot != JB_W_PISTOL && it->weapon_slot != JB_W_PIPE)) ? true : false;
            if (!essential_water_item)
                score *= 0.42f;
        }

        /* Cash-carrier commitment */
        if (bagman &&
            !(it->kind == JB_ITEM_HEALTH && hp < 45) &&
            !(it->kind == JB_ITEM_HMG && !team_has_hmg && !has_hmg && bag_cash == 0 && (float)cur_cash < dep_greedy) &&
            !(!has_gun && (it->kind == JB_ITEM_WEAPON || it->kind == JB_ITEM_HMG)))
        {
            if (deposit_locked)
                score *= 0.45f;
            else if (bag_cash > 0 || eff_cash >= dep_greedy)
                score *= 0.48f;
        }

        if ((b->goal_type == JB_GOAL_ITEM || b->goal_type == JB_GOAL_BM_CASH_DROP) &&
            b->goal_item_idx == i && level.time < b->goal_lock_until)
        {
            score *= 1.45f;
        }

        if (score > best_score)
        {
            best_score = score;
            best_type = (it->kind == JB_ITEM_CASH_SPAWN) ? JB_GOAL_BM_CASH_DROP : JB_GOAL_ITEM;
            best_item_idx = i;
            best_ent = it->ent;
            VectorCopy(it->origin, best_pos);
        }
        (void)d;
    }

    /* ---------------------------------------------------------------------
     * 2. Scan nearby VISIBLE & REACHABLE loose cash rolls/bags and dropped real weapons!
     * --------------------------------------------------------------------- */
    for (i = 1; i < globals.num_edicts; i++)
    {
        edict_t *e = &g_edicts[i];
        float d, eff_d, sc = 0.0f;
        qboolean is_cash = false;
        if (!e->inuse || e->solid == SOLID_NOT || (e->svflags & SVF_NOCLIENT))
            continue;
        if (JB_NavIsGoalBlacklisted(b, -1, e, e->s.origin))
            continue;

        if (bagman)
        {
            if (e->classname && strncmp(e->classname, "item_cash", 9) == 0)
                is_cash = true;
            else if (e->currentcash != 0 && e->item && e->item->pickup_name &&
                     (!strcmp(e->item->pickup_name, "Cash") ||
                      !strcmp(e->item->pickup_name, "Small Cash Bag") ||
                      !strcmp(e->item->pickup_name, "Large Cash Bag")))
                is_cash = true;
        }

        if (is_cash)
        {
            qboolean goes_to_bag = (e->currentcash < 0);
            if (!allow_bm) continue;
            /* Live floor auto-calibration: if a resting chute-dropped cash roll (NOT a dead player's
             * dropped bill!) sits directly below an un-projected/elevated dm_cashspawn (>48u higher
             * within 120u XY, on dry/shallow ground), snap the cash drop down to the real floor! */
            if (e->currentcash > 0 && e->groundentity != NULL &&
                !(e->spawnflags & DROPPED_PLAYER_ITEM) &&
                (!(gi.pointcontents(e->s.origin) & MASK_WATER) ||
                 JB_NavPointWaterIsShallow(e->s.origin, NULL, NULL)))
            {
                int ci;
                for (ci = 0; ci < jb_nav.num_items; ci++)
                {
                    jb_known_item_t *cit = &jb_nav.items[ci];
                    if (cit->kind != JB_ITEM_CASH_SPAWN)
                        continue;
                    if (cit->ent && cit->origin[2] < cit->ent->s.origin[2] - 24.0f)
                        continue; /* Already projected down onto floor below chute */
                    if (jb_dist2d_brain(cit->origin, e->s.origin) < 120.0f &&
                        (cit->origin[2] - e->s.origin[2]) > 48.0f)
                    {
                        int new_nn;
                        VectorCopy(e->s.origin, cit->origin);
                        cit->origin[2] += 12.0f;
                        new_nn = JB_NavFindNearestNode(cit->origin, 280.0f, true, e);
                        if (new_nn < 0)
                            new_nn = JB_NavFindNearestNode(cit->origin, 380.0f, false, NULL);
                        if (new_nn >= 0)
                            cit->nearest_node = new_nn;
                        jb_nav.dirty = true;
                    }
                }
            }
            if (goes_to_bag && bag_cash >= MAX_BAGCASH_PLAYER) continue;
            if (!goes_to_bag && cur_cash >= MAX_CASH_PLAYER) continue;
            /* Dry/shallow-ground bots should not stall staring at submerged loose bills in deep water! */
            if (!goes_to_bag && !JB_NavEntInDeepWater(bot_ent) &&
                (gi.pointcontents(e->s.origin) & MASK_WATER) &&
                !JB_NavPointWaterIsShallow(e->s.origin, NULL, NULL))
                continue;
            d = VectorDistance(bot_ent->s.origin, e->s.origin);
            if (d > (goes_to_bag ? 1350.0f : 980.0f)) continue;
            if (!gi.inPVS(bot_ent->s.origin, e->s.origin)) continue;
            /* Verify same-floor solid/glass-blocked LOS or connected nearby nav node! */
            {
                vec3_t eye, dst;
                trace_t ltr;
                int nn = -1;
                VectorCopy(bot_ent->s.origin, eye); eye[2] += bot_ent->viewheight;
                VectorCopy(e->s.origin, dst); dst[2] += 12.0f;
                ltr = gi.trace(eye, vec3_origin, vec3_origin, dst, bot_ent, MASK_SOLID);
                if (JB_NavLineBlockedByOpaqueWater(eye, dst, bot_ent))
                    continue;
                if (ltr.fraction < 0.94f && ltr.ent != e)
                {
                    if (goes_to_bag && d > 980.0f)
                        continue; /* Beyond 980u, only chase dropped raided bags we actually see cleanly */
                    nn = JB_NavFindNearestNode(e->s.origin, 160.0f, true, e);
                    if (nn < 0 || JB_NavIsTaboo(b, nn) || (jb_nav.num_nodes >= 25 && jb_nav.nodes[nn].num_edges <= 0))
                        continue;
                }
                else if (fabsf(e->s.origin[2] - bot_ent->s.origin[2]) > 72.0f ||
                         (!JB_NavEntInDeepWater(bot_ent) && !JB_NavCanWalkDirect(bot_ent, bot_ent->s.origin, e->s.origin)))
                {
                    nn = JB_NavFindNearestNode(e->s.origin, 160.0f, true, e);
                    if (nn < 0 || JB_NavIsTaboo(b, nn) || (jb_nav.num_nodes >= 25 && jb_nav.nodes[nn].num_edges <= 0))
                        continue;
                }
            }
            eff_d = jb_eff_dist(bot_ent->s.origin, e->s.origin);
            if (goes_to_bag)
            {
                /* Dropped raided cash bag on the ground: top recovery priority so bots grab & return it! */
                int bag_val = -e->currentcash;
                if (bag_val < 20)  bag_val = 20;
                if (bag_val > 200) bag_val = 200;
                sc = (620.0f + (float)bag_val * 1.35f) / (1.0f + eff_d / 950.0f);
                if (d <= 420.0f)
                    sc += 160.0f;
                if (bag_cash > 0)
                {
                    /* Already carrying bag cash: scoop another dropped bag right in front if room, else keep banking */
                    if (d > 320.0f)
                        sc *= 0.40f;
                    else if (bag_cash > 120)
                        sc *= 0.65f;
                }
            }
            else
            {
                sc = 195.0f / (1.0f + eff_d / 560.0f);
                /* Smart nearby loose-cash cleanup: quickly sidestep to scoop bills within 300u when pocket room exists! */
                if (d <= 300.0f)
                    sc += 48.0f;
                {
                    float fdot = 0.0f;
                    if (d > 96.0f)
                    {
                        vec3_t to_c;
                        VectorSubtract(e->s.origin, bot_ent->s.origin, to_c);
                        to_c[2] = 0.0f;
                        if (VectorLength(to_c) > 48.0f)
                        {
                            VectorNormalize(to_c);
                            fdot = DotProduct(cur_fwd, to_c);
                            if (fdot > 0.35f) sc *= 1.18f;
                            else if (fdot < -0.10f) sc *= 0.20f;
                        }
                    }
                    /* High-cash / committed banking carriers only scoop loose cash directly in stride (<220u ahead)! */
                    if ((deposit_locked || bag_cash > 0 || (float)cur_cash >= dep_greedy) &&
                        !(d < 220.0f && (d <= 96.0f || fdot > 0.35f)))
                    {
                        sc *= 0.28f;
                    }
                }
            }
        }
        else if (allow_loot && e->classname && (e->spawnflags & (DROPPED_ITEM | DROPPED_PLAYER_ITEM)) &&
                 strncmp(e->classname, "weapon_", 7) == 0 &&
                 strcmp(e->classname, "weapon_pistol") != 0 &&
                 strcmp(e->classname, "weapon_crowbar") != 0)
        {
            qboolean is_hmg_drop = (strcmp(e->classname, "weapon_heavymachinegun") == 0);
            if ((is_hmg_drop && !has_hmg) || !has_gun)
            {
                vec3_t eye, dst;
                trace_t ltr;
                if (!JB_NavEntInDeepWater(bot_ent) &&
                    (gi.pointcontents(e->s.origin) & MASK_WATER) &&
                    !JB_NavPointWaterIsShallow(e->s.origin, NULL, NULL))
                    continue;
                d = VectorDistance(bot_ent->s.origin, e->s.origin);
                if (d > 820.0f) continue;
                if (fabsf(e->s.origin[2] - bot_ent->s.origin[2]) > 72.0f) continue;
                if (!gi.inPVS(bot_ent->s.origin, e->s.origin)) continue;
                VectorCopy(bot_ent->s.origin, eye); eye[2] += bot_ent->viewheight;
                VectorCopy(e->s.origin, dst); dst[2] += 12.0f;
                ltr = gi.trace(eye, vec3_origin, vec3_origin, dst, bot_ent, MASK_SOLID);
                if ((ltr.fraction < 0.94f && ltr.ent != e) ||
                    JB_NavLineBlockedByOpaqueWater(eye, dst, bot_ent))
                    continue;
                eff_d = jb_eff_dist(bot_ent->s.origin, e->s.origin);
                sc = (is_hmg_drop ? (260.0f * b->profile.hmg_priority) : 295.0f) / (1.0f + eff_d / 900.0f);
                if (!has_gun && eff_d < 760.0f)
                    sc += 285.0f * (1.0f - eff_d / 900.0f);
            }
        }

        if (sc > 0.0f && b->goal_type == JB_GOAL_ITEM && b->goal_ent == e && level.time < b->goal_lock_until)
            sc *= 1.42f;

        if (sc > best_score)
        {
            best_score = sc;
            best_type = JB_GOAL_ITEM;
            best_item_idx = -1;
            best_ent = e;
            VectorCopy(e->s.origin, best_pos);
        }
    }

    /* ---------------------------------------------------------------------
     * 3. Bagman Continuous Utility Objectives (Deposit, Intercept, Raid, Escort, Anchor/Overwatch)
     * --------------------------------------------------------------------- */
    if (bagman && allow_bm && (my_team == 1 || my_team == 2))
    {
        /* 3a. BANK AT FRIENDLY SAFE — smooth empirical cash-return escalation + match-point/buzzer spike! */
        if (total_cash > 0 && jb_nav.has_safe[my_team])
        {
            vec3_t dep_pos;
            edict_t *dep_ent = NULL;
            float dist_home, dep_sc;
            qboolean winning_bank = false;

            JB_NavPickBestSafe(bot_ent, b, my_team, dep_pos, &dep_ent);
            dist_home = jb_eff_dist(bot_ent->s.origin, dep_pos);
            dep_sc = JB_BotComputeDepositScore(&b->profile, cur_cash, bag_cash, hp, dist_home,
                                               special_safe, (team_cash[my_team] == 0) ? true : false,
                                               (level.time < b->cash_spot_cooldown_until) ? true : false);

            /* Match-point & buzzer-beater banking spike for EVERY personality! */
            if (cashlimit && cashlimit->value > 0.0f &&
                (team_cash[my_team] + total_cash) >= (int)cashlimit->value)
            {
                winning_bank = true;
            }
            else if (sitrep.match_time_remaining >= 0.0f && sitrep.match_time_remaining <= 45.0f &&
                     sitrep.score_diff <= 0 &&
                     (team_cash[my_team] + total_cash) >= team_cash[enemy_team])
            {
                winning_bank = true;
            }
            if (winning_bank)
                dep_sc += 480.0f;

            /* Grace while physically standing on enemy safe topping off a $200 bag */
            if (!winning_bank && b->goal_type == JB_GOAL_BM_RAID_SAFE && bag_cash > 0 &&
                bag_cash < MAX_BAGCASH_PLAYER - 10 && team_cash[enemy_team] >= 20 && hp >= 50 &&
                VectorDistance(bot_ent->s.origin, b->goal_pos) < 140.0f)
            {
                dep_sc *= 0.30f;
            }

            if (jb_map_has_shootable_crusher() && total_cash >= 20 && dep_sc > 0.0f)
                dep_sc += 75.0f;

            /* On locked-vault special_safe maps (e.g. team_pv), cap simultaneous sub-threshold banking queue */
            if (!winning_bank && special_safe && !jb_map_has_shootable_crusher() &&
                !deposit_locked && bag_cash == 0 && (float)cur_cash < dep_thr &&
                sitrep.mates_depositing >= 2)
            {
                dep_sc *= 0.20f;
            }

            if (!winning_bank && !special_safe && !deposit_locked && bag_cash == 0 && (float)cur_cash < dep_thr && hp >= 65)
            {
                vec3_t to_safe;
                VectorSubtract(dep_pos, bot_ent->s.origin, to_safe);
                to_safe[2] = 0.0f;
                if (VectorLength(to_safe) > 120.0f)
                {
                    VectorNormalize(to_safe);
                    if (DotProduct(cur_fwd, to_safe) < -0.15f)
                        dep_sc *= 0.42f;
                }
            }

            if (dep_sc > 0.0f)
            {
                if (deposit_locked)
                    dep_sc *= 1.55f;
                if (dep_sc > best_score)
                {
                    best_score = dep_sc;
                    best_type = JB_GOAL_BM_DEPOSIT;
                    best_item_idx = -1;
                    best_ent = dep_ent;
                    VectorCopy(dep_pos, best_pos);
                }
            }
        }

        /* 3b. AGGRESSIVE BAG-RAIDER INTERCEPTION (personally spotted raiders AND team safe-raid alarm!) */
        {
            edict_t *seen_r = b->seen_raider_ent;
            edict_t *alarm_r = jb_nav.safe_raider[my_team];
            qboolean seen_ok = (seen_r && seen_r->inuse && !seen_r->deadflag && seen_r->client &&
                                seen_r->client->pers.team == enemy_team &&
                                seen_r->client->pers.bagcash > 0 &&
                                b->seen_raider_time > 0.0f &&
                                (level.time - b->seen_raider_time) < 14.0f) ? true : false;
            qboolean alarm_ok = (jb_nav.safe_raid_time[my_team] > 0.0f &&
                                 (level.time - jb_nav.safe_raid_time[my_team]) < 16.0f &&
                                 alarm_r && alarm_r->inuse && !alarm_r->deadflag && alarm_r->client &&
                                 alarm_r->client->pers.team == enemy_team &&
                                 alarm_r->client->pers.bagcash > 0) ? true : false;
            edict_t *raider = NULL;
            qboolean was_seen = false;

            if (seen_ok && alarm_ok)
            {
                float ds = VectorDistance(bot_ent->s.origin, seen_r->s.origin);
                float da = VectorDistance(bot_ent->s.origin, alarm_r->s.origin);
                if (seen_r == alarm_r || ds <= da + 320.0f)
                {
                    raider = seen_r;
                    was_seen = true;
                }
                else
                {
                    raider = alarm_r;
                }
            }
            else if (seen_ok)
            {
                raider = seen_r;
                was_seen = true;
            }
            else if (alarm_ok)
            {
                raider = alarm_r;
            }

            if (raider)
            {
                float d = VectorDistance(bot_ent->s.origin, raider->s.origin);
                int r_bag = raider->client->pers.bagcash;
                qboolean armed_ok = (has_gun || (was_seen && d <= 560.0f && hp >= 40)) ? true : false;
                float max_chase_d = has_gun
                    ? (1300.0f + b->profile.bm_thief_chase * 900.0f +
                       ((was_seen || r_bag >= 100 || sitrep.late_lead_protect) ? 400.0f : 0.0f))
                    : 560.0f;

                if (armed_ok && d <= max_chase_d)
                {
                    float stakes = 1.0f;
                    float int_sc;
                    if (sitrep.late_lead_protect) stakes += 0.25f;
                    if (r_bag >= 100) stakes += 0.20f;
                    if (r_bag >= 160) stakes += 0.20f;

                    if (was_seen)
                    {
                        int_sc = (500.0f + b->profile.bm_safe_defense * 85.0f + b->profile.bm_thief_chase * 110.0f) *
                                 stakes / (1.0f + d / 1650.0f);
                        if (d < 700.0f)
                            int_sc += 125.0f;
                    }
                    else
                    {
                        int_sc = (360.0f + b->profile.bm_safe_defense * 95.0f + b->profile.bm_thief_chase * 115.0f) *
                                 stakes / (1.0f + d / 1400.0f);
                    }

                    if (bag_cash > 0) int_sc *= 0.18f;
                    else if (deposit_locked || eff_cash >= dep_greedy) int_sc *= 0.48f;
                    else if (eff_cash >= dep_thr) int_sc *= 0.85f;
                    if (b->goal_type == JB_GOAL_BM_INTERCEPT && b->goal_ent == raider && level.time < b->goal_lock_until)
                        int_sc *= 1.35f;
                    int_sc *= jb_bot_goal_jitter(b, 302);
                    if (int_sc > best_score)
                    {
                        best_score = int_sc;
                        best_type = JB_GOAL_BM_INTERCEPT;
                        best_item_idx = -1;
                        best_ent = raider;
                        VectorCopy(raider->s.origin, best_pos);
                    }
                }
            }
        }

        /* 3c. CONTINUOUS SAFE RAID (Team Need + Match Urgency * bm_raid_drive * Deconfliction + Clutch Surge!) */
        if (jb_nav.has_safe[enemy_team] &&
            team_cash[enemy_team] >= 40 &&
            bag_cash < MAX_BAGCASH_PLAYER - 20 &&
            hp >= (sitrep.desperate_raid_surge ? 30 : 45) &&
            has_gun)
        {
            vec3_t raid_pos;
            edict_t *raid_ent = NULL;
            if (JB_NavPickBestSafe(bot_ent, b, enemy_team, raid_pos, &raid_ent) &&
                !JB_NavIsGoalBlacklisted(b, -1, raid_ent, raid_pos))
            {
                float d = VectorDistance(bot_ent->s.origin, raid_pos);
                float team_need = 140.0f;
                float aff_mult = 0.42f + 0.96f * b->profile.bm_raid_drive;
                float deconf = 1.0f;
                float raid_sc;

                if (sitrep.mates_raiding == 0) team_need += 68.0f;
                if (sitrep.team_size <= 3)     team_need += 36.0f;
                if (team_cash[enemy_team] >= 150) team_need += 35.0f;
                if (team_cash[enemy_team] >= 300) team_need += 30.0f;
                if (sitrep.score_diff < -100)
                {
                    float def_boost = (float)(-sitrep.score_diff - 100) * 0.14f;
                    if (def_boost > 75.0f) def_boost = 75.0f;
                    team_need += def_boost;
                }

                if (!sitrep.desperate_raid_surge)
                {
                    if (sitrep.mates_raiding == 1 && sitrep.team_size >= 4)
                        deconf = (b->profile.bm_raid_drive >= 0.65f) ? 0.92f : 0.72f;
                    else if (sitrep.mates_raiding == 2)
                        deconf = (b->profile.bm_raid_drive >= 0.70f) ? 0.75f : 0.52f;
                    else if (sitrep.mates_raiding >= 3)
                        deconf = 0.40f;
                }

                raid_sc = (team_need * aff_mult * deconf) / (1.0f + d / 1750.0f);
                if (has_hmg) raid_sc += 22.0f;

                /* Clutch trailing or enemy >= 72% cashlimit -> TEAM-WIDE DESPERATION RAID SURGE (all personalities!) */
                if (sitrep.desperate_raid_surge)
                {
                    float surge = 310.0f / (1.0f + d / 2400.0f);
                    if (raid_sc < surge) raid_sc = surge;
                    raid_sc += 95.0f;
                }
                else if (sitrep.late_lead_protect)
                {
                    /* Protecting a comfortable late lead -> dial down reckless deep raids */
                    raid_sc *= 0.58f;
                }

                if (bag_cash > 0 && !(b->goal_type == JB_GOAL_BM_RAID_SAFE && d < 160.0f))
                    raid_sc *= 0.15f;
                else if (eff_cash >= dep_greedy)
                    raid_sc *= 0.25f;
                else if (eff_cash >= dep_thr)
                    raid_sc *= 0.55f;
                if (deposit_locked)
                    raid_sc *= 0.45f;
                if (b->goal_type == JB_GOAL_BM_RAID_SAFE && level.time < b->goal_lock_until)
                    raid_sc *= 1.45f;
                raid_sc *= jb_bot_goal_jitter(b, 303);

                if (raid_sc > best_score)
                {
                    best_score = raid_sc;
                    best_type = JB_GOAL_BM_RAID_SAFE;
                    best_item_idx = -1;
                    best_ent = raid_ent;
                    VectorCopy(raid_pos, best_pos);
                }
            }
        }

        /* 3c-flank: In 4v4+ Bagman when a teammate is already raiding directly, stealthy non-carrier
         *           raiders can pair up on an alternate flank route to pinch the enemy safe! */
        if (best_type == JB_GOAL_BM_RAID_SAFE && sitrep.team_size >= 4 && sitrep.mates_raiding >= 1 &&
            bag_cash == 0 && (float)cur_cash < dep_thr && !deposit_locked && !sitrep.desperate_raid_surge &&
            b->profile.bm_raid_stealth >= 0.48f && JB_TryAssignFlankDuo(bot_ent, b, best_pos, 18.0f))
        {
            b->goal_start_time = level.time;
            b->next_path_time = 0.0f;
            return;
        }

        /* 3d. ANTI-BODY-BLOCK FRIENDLY CARRIER ESCORT (especially screening human bag carriers!) */
        if (sitrep.friendly_carrier && sitrep.friendly_carrier->inuse && !sitrep.friendly_carrier->deadflag &&
            has_gun && hp >= 50 && bag_cash == 0 && (float)cur_cash < dep_thr &&
            sitrep.mates_escorting < 2 && jb_nav.has_safe[my_team])
        {
            float d_car = VectorDistance(bot_ent->s.origin, sitrep.friendly_carrier_pos);
            if (d_car < 720.0f)
            {
                vec3_t to_home, right_h, screen_pos;
                float esc_sc;
                VectorSubtract(jb_nav.safe_pos[my_team], sitrep.friendly_carrier_pos, to_home);
                to_home[2] = 0.0f;
                if (VectorLength(to_home) > 16.0f)
                {
                    VectorNormalize(to_home);
                    VectorSet(right_h, to_home[1], -to_home[0], 0.0f);
                    /* Screen 240u ahead & offset 120u on flank so we NEVER body-block carrier in doorways! */
                    VectorMA(sitrep.friendly_carrier_pos, 240.0f, to_home, screen_pos);
                    VectorMA(screen_pos, (b->strafe_dir >= 0.0f ? 110.0f : -110.0f), right_h, screen_pos);
                    screen_pos[2] = sitrep.friendly_carrier_pos[2];
                    {
                        int snode = JB_NavFindNearestNode(screen_pos, 220.0f, false, NULL);
                        if (snode >= 0 && snode < jb_nav.num_nodes)
                            VectorCopy(jb_nav.nodes[snode].origin, screen_pos);
                    }
                    esc_sc = (155.0f + (sitrep.friendly_carrier_is_human ? 75.0f : 25.0f) +
                              b->profile.bm_slay_drive * 55.0f) / (1.0f + d_car / 780.0f);
                    if (has_hmg) esc_sc += 30.0f;
                    if (sitrep.mates_escorting >= 1) esc_sc *= 0.55f;
                    if (b->goal_type == JB_GOAL_BM_ESCORT && level.time < b->goal_lock_until)
                        esc_sc *= 1.30f;
                    esc_sc *= jb_bot_goal_jitter(b, 304);
                    if (esc_sc > best_score)
                    {
                        best_score = esc_sc;
                        best_type = JB_GOAL_BM_ESCORT;
                        best_item_idx = -1;
                        best_ent = sitrep.friendly_carrier;
                        VectorCopy(screen_pos, best_pos);
                    }
                }
            }
        }

        /* 3e. BOUNDED SAFE-CAMPER-SAFE OVERWATCH / ANCHORING (JB_GOAL_BM_ANCHOR)
         *     Natural for slayers & anchors in 4v4+ (when teammates cover cash/raids) or protecting a rich safe;
         *     strictly suppressed during clutch desperation raid surges! */
        if (allow_anchor && !sitrep.desperate_raid_surge && hp >= 55 &&
            bag_cash == 0 && (float)cur_cash < dep_thr && !deposit_locked)
        {
            qboolean crusher_map = jb_map_has_shootable_crusher();
            qboolean need_crusher_watch = (crusher_map && sitrep.mates_crusher_overwatch == 0) ? true : false;
            qboolean is_anchor_persona = (b->profile.bm_anchor_bias >= 0.48f) ? true : false;
            qboolean can_anchor = ((has_hmg || (has_gun && (sitrep.late_lead_protect || b->profile.bm_anchor_bias >= 0.62f)) || need_crusher_watch) &&
                                   ((is_anchor_persona && sitrep.team_size >= 4) ||
                                    sitrep.late_lead_protect || need_crusher_watch));
            if (can_anchor)
            {
                vec3_t anchor_p;
                qboolean have_anchor = false;
                if (b->goal_type == JB_GOAL_BM_ANCHOR && level.time < b->goal_lock_until &&
                    !JB_NavIsGoalBlacklisted(b, -1, NULL, b->goal_pos) &&
                    (!jb_nav.has_safe[my_team] || VectorDistance(b->goal_pos, jb_nav.safe_pos[my_team]) >= 275.0f))
                {
                    VectorCopy(b->goal_pos, anchor_p);
                    have_anchor = true;
                }
                else
                {
                    have_anchor = jb_pick_anchor_vantage_pos(bot_ent, b, my_team, need_crusher_watch, anchor_p);
                }

                if (have_anchor)
                {
                    float anch_aff = b->profile.bm_anchor_bias * 0.78f + b->profile.bm_slay_drive * 0.30f;
                    float anch_sc = (need_crusher_watch ? 215.0f : 65.0f) + anch_aff * (need_crusher_watch ? 70.0f : 115.0f);

                    if (has_hmg) anch_sc += 34.0f;
                    if (sitrep.late_lead_protect) anch_sc += 72.0f;
                    else if (team_cash[my_team] >= 250) anch_sc += 24.0f;

                    /* In 4v4+ when cash & raids are already covered, true anchors hold/patrol HMG lanes! */
                    if (sitrep.team_size >= 4 && (sitrep.mates_at_cash > 0 || sitrep.mates_raiding > 0))
                        anch_sc += 38.0f * (0.4f + b->profile.bm_anchor_bias);
                    else if (sitrep.team_size <= 3 && !need_crusher_watch && !sitrep.late_lead_protect)
                        anch_sc *= 0.42f;

                    if (sitrep.mates_anchoring >= 2 && !sitrep.late_lead_protect)
                        anch_sc *= 0.48f;
                    else if (sitrep.mates_anchoring >= 1 && !sitrep.late_lead_protect && b->profile.bm_anchor_bias < 0.55f)
                        anch_sc *= 0.72f;

                    if (crusher_map && !need_crusher_watch && sitrep.mates_crusher_overwatch >= 1 &&
                        b->goal_type != JB_GOAL_BM_ANCHOR)
                    {
                        anch_sc *= 0.35f; /* Max 1 crusher-balcony overwatch per team on team_embm_b10 */
                    }

                    if (b->goal_type == JB_GOAL_BM_ANCHOR && level.time < b->goal_lock_until)
                        anch_sc *= 1.38f;
                    anch_sc *= jb_bot_goal_jitter(b, 305);

                    if (anch_sc > best_score)
                    {
                        best_score = anch_sc;
                        best_type = JB_GOAL_BM_ANCHOR;
                        best_item_idx = -1;
                        best_ent = NULL;
                        VectorCopy(anchor_p, best_pos);
                    }
                }
            }
        }
    }

    /* ---------------------------------------------------------------------
     * 4. Persona 3D Map-Zone Affinity, Chasing (chase_bias) & Revenge Hunting (revenge_drive)
     * --------------------------------------------------------------------- */
    if (has_gun && hp >= (int)b->profile.retreat_hp)
    {
        /* 4a. Chase recently seen enemy (duration scaled by chase_bias; post-respawn revenge hunt boost!) */
        float chase_dur = 1.6f + b->profile.chase_bias * 5.6f; /* ~1.6s anchors -> ~7.2s persistent chasers */
        qboolean revenge_active = (b->last_killer_ent && b->last_killer_ent->inuse && !b->last_killer_ent->deadflag &&
                                   b->last_killer_ent->client && level.time < b->revenge_until &&
                                   b->profile.revenge_drive >= 0.45f &&
                                   (!bagman || (bag_cash == 0 && (float)cur_cash < dep_thr && !sitrep.desperate_raid_surge))) ? true : false;

        if ((!bagman || (b->profile.chase_bias >= 0.72f && bag_cash == 0 && (float)cur_cash < dep_thr &&
                         !sitrep.desperate_raid_surge && b->enemy &&
                         !JB_CombatShotBlockedByWorldGlass(bot_ent, b->enemy) &&
                         VectorDistance(bot_ent->s.origin, b->enemy_last_pos) < 680.0f &&
                         fabsf(b->enemy_last_pos[2] - bot_ent->s.origin[2]) < 112.0f &&
                         (level.time - b->enemy_seen_time) < 2.6f)) &&
            b->enemy && b->enemy->inuse && !b->enemy->deadflag &&
            (level.time - b->enemy_seen_time) < chase_dur)
        {
            float hunt_sc = (bagman ? 48.0f : 56.0f) + (bagman ? b->profile.aggression : b->profile.dm_aggression) * 85.0f +
                            b->profile.chase_bias * 42.0f;
            if (revenge_active && b->enemy == b->last_killer_ent)
                hunt_sc += 55.0f * b->profile.revenge_drive;
            if (bagman && total_cash >= 60)
                hunt_sc *= (1.0f - b->profile.bm_carrier_caution * 0.65f);
            if (b->goal_type == JB_GOAL_HUNT && level.time < b->goal_lock_until)
                hunt_sc *= 1.38f;
            hunt_sc *= jb_bot_goal_jitter(b, 401);
            if (hunt_sc > best_score)
            {
                best_score = hunt_sc;
                best_type = JB_GOAL_HUNT;
                best_item_idx = -1;
                best_ent = b->enemy;
                VectorCopy(b->enemy_last_pos, best_pos);
            }
        }
        else if (!bagman && revenge_active && VectorDistance(bot_ent->s.origin, b->last_killer_ent->s.origin) < 1200.0f)
        {
            float rev_sc = 62.0f + b->profile.revenge_drive * 68.0f;
            if (rev_sc > best_score)
            {
                best_score = rev_sc;
                best_type = JB_GOAL_HUNT;
                best_item_idx = -1;
                best_ent = b->last_killer_ent;
                VectorCopy(b->last_killer_ent->s.origin, best_pos);
            }
        }

        /* 4b. Demo-mined 3D per-map favorite zone bias (true 3D x/y/z + high_ground_bias + anti-feed!) */
        for (i = 0; i < b->profile.num_zones; i++)
        {
            if (Q_stricmp(b->profile.zones[i].mapname, jb_nav.mapname) == 0)
            {
                vec3_t zp;
                float d, zsc;
                int znode;
                VectorSet(zp, b->profile.zones[i].x, b->profile.zones[i].y,
                          b->profile.zones[i].has_z ? b->profile.zones[i].z : bot_ent->s.origin[2]);
                znode = JB_NavFindNearestNode(zp, 240.0f, false, NULL);
                if (znode >= 0 && znode < jb_nav.num_nodes)
                {
                    if (JB_NavIsTaboo(b, znode) || JB_NavNodeIsWater(znode))
                        continue;
                    VectorCopy(jb_nav.nodes[znode].origin, zp);
                }
                else if (jb_nav.num_nodes >= 25)
                {
                    continue;
                }
                if (gi.pointcontents(zp) & MASK_WATER)
                    continue;
                if (JB_NavIsGoalBlacklisted(b, -1, NULL, zp))
                    continue;
                d = VectorDistance(bot_ent->s.origin, zp);
                if (d > 520.0f && d < 1900.0f)
                {
                    vec3_t to_z;
                    float anchor_scale = bagman ? (0.80f + 0.35f * b->profile.bm_anchor_bias)
                                                : (0.85f + 0.35f * b->profile.bm_anchor_bias);
                    zsc = (((bagman ? 46.0f : 68.0f) + b->profile.zones[i].weight * 78.0f) * anchor_scale) /
                          (1.0f + d / 950.0f);
                    if (has_death_mem && VectorDistance(zp, b->last_death_pos) < 280.0f)
                        zsc *= 0.45f;
                    if (sitrep.desperate_raid_surge)
                        zsc *= 0.30f;
                    VectorSubtract(zp, bot_ent->s.origin, to_z);
                    to_z[2] = 0.0f;
                    if (VectorLength(to_z) > 64.0f)
                    {
                        float fdot;
                        VectorNormalize(to_z);
                        fdot = DotProduct(cur_fwd, to_z);
                        if (fdot > 0.35f) zsc *= 1.18f;
                        else if (fdot < -0.25f) zsc *= 0.58f;
                    }
                    if (b->goal_type == JB_GOAL_MAP_ZONE && level.time < b->goal_lock_until &&
                        VectorDistance(zp, b->goal_pos) < 96.0f)
                    {
                        zsc *= 1.26f;
                    }
                    zsc *= jb_bot_goal_jitter(b, 450 + i);
                    if (zsc > best_score)
                    {
                        best_score = zsc;
                        best_type = JB_GOAL_MAP_ZONE;
                        best_item_idx = -1;
                        best_ent = NULL;
                        VectorCopy(zp, best_pos);
                    }
                }
            }
        }
    }

    /* ---------------------------------------------------------------------
     * 5. ReaperBot Frontier Exploration Fallback (STRICT ANTI-THRASHING COMMITMENT!)
     * --------------------------------------------------------------------- */
    if (best_type == JB_GOAL_EXPLORE)
    {
        if (b->goal_type == JB_GOAL_EXPLORE &&
            level.time < b->goal_lock_until &&
            VectorDistance(bot_ent->s.origin, b->goal_pos) > 130.0f &&
            !JB_NavIsGoalBlacklisted(b, -1, NULL, b->goal_pos))
        {
            /* Keep our committed exploration waypoint until arrival or timeout — ZERO 0.5s backtracking! */
            VectorCopy(b->goal_pos, best_pos);
        }
        else
        {
            int enode = JB_NavPickExplorationNode(bot_ent, b);
            if (jb_nav.nodes && enode >= 0 && enode < jb_nav.num_nodes)
                VectorCopy(jb_nav.nodes[enode].origin, best_pos);
        }
    }

    /* Commit chosen goal ONLY after verifying graph pathability (prevents 0.1s dead-goal thrashing!) */
    {
        qboolean same_goal = false;
        qboolean is_power_item = (best_item_idx >= 0 && best_item_idx < jb_nav.num_items &&
                                  (jb_nav.items[best_item_idx].kind == JB_ITEM_HMG ||
                                   jb_nav.items[best_item_idx].kind == JB_ITEM_HMG_COOLING ||
                                   jb_nav.items[best_item_idx].kind == JB_ITEM_ARMOR_HEAVY));
        float lock_dur = (best_type == JB_GOAL_BM_DEPOSIT) ? 18.0f :
                         ((best_type == JB_GOAL_BM_INTERCEPT) ? 14.0f :
                          ((best_type == JB_GOAL_EXPLORE || best_type == JB_GOAL_BM_RAID_SAFE ||
                            best_type == JB_GOAL_BM_DEFEND_SAFE || best_type == JB_GOAL_BM_ANCHOR ||
                            best_type == JB_GOAL_MAP_ZONE || is_power_item) ? 16.0f : 13.0f));

        if (best_type == b->goal_type)
        {
            if (best_type == JB_GOAL_EXPLORE)
                same_goal = true; /* Continuing a multi-leg roam patrol is ONE cohesive macro goal! */
            else if (best_item_idx >= 0 && best_item_idx == b->goal_item_idx)
                same_goal = true;
            else if (best_ent != NULL && best_ent == b->goal_ent)
                same_goal = true;
            else if (best_item_idx < 0 && best_ent == NULL && VectorDistance(best_pos, b->goal_pos) <= 220.0f)
                same_goal = true;
        }
        if (!same_goal &&
            (best_type == JB_GOAL_ITEM || best_type == JB_GOAL_BM_CASH_DROP) &&
            (b->goal_type == JB_GOAL_ITEM || b->goal_type == JB_GOAL_BM_CASH_DROP) &&
            VectorDistance(best_pos, b->goal_pos) <= 620.0f)
        {
            /* Scooping adjacent floor bills or co-located room loot is ONE cohesive macro objective! */
            same_goal = true;
        }

        if (!same_goal)
        {
            /* Don't penalize cleanly completing a Bagman cash deposit as "goal thrashing";
             * all premature/mid-goal flips remain strictly counted in goal_switches! */
            if (b->goal_start_time > 0.0f &&
                !(b->goal_type == JB_GOAL_BM_DEPOSIT && total_cash <= 0))
                b->goal_switches++;
            b->goal_type = best_type;
            b->goal_score = best_score;
            b->goal_item_idx = best_item_idx;
            b->goal_ent = best_ent;
            VectorCopy(best_pos, b->goal_pos);
            b->goal_start_time = level.time;
            b->goal_lock_until = level.time + lock_dur;
            b->next_path_time = 0.0f; /* Trigger fresh A* plan immediately */
        }
        else
        {
            b->goal_type = best_type;
            b->goal_score = best_score;
            b->goal_item_idx = best_item_idx;
            b->goal_ent = best_ent;
            VectorCopy(best_pos, b->goal_pos);
            b->goal_lock_until = level.time + lock_dur;
            b->next_path_time = 0.0f;
        }
    }
}

/* Wrapper that verifies candidate pathability before committing so unreachable goals never inflate goal_switches */
static void jb_pick_pathable_goal(edict_t *bot_ent, jb_bot_t *b)
{
    int attempt;
    int prev_switches = b->goal_switches;
    int prev_type = b->goal_type;
    int prev_item = b->goal_item_idx;
    edict_t *prev_ent = b->goal_ent;
    vec3_t prev_pos;
    float prev_start = b->goal_start_time;

    VectorCopy(b->goal_pos, prev_pos);

    for (attempt = 0; attempt < 3; attempt++)
    {
        int cand_node = -1;
        int tmp_path[JB_MAX_PATH];
        int tmp_len;

        /* Reset to pre-call snapshot on retry so failed candidates never inflate goal_switches! */
        if (attempt > 0)
        {
            b->goal_switches = prev_switches;
            b->goal_type = prev_type;
            b->goal_item_idx = prev_item;
            b->goal_ent = prev_ent;
            VectorCopy(prev_pos, b->goal_pos);
            b->goal_start_time = prev_start;
        }

        jb_evaluate_goals(bot_ent, b);

        if (b->goal_type == JB_GOAL_EXPLORE || jb_nav.num_nodes < 25 || b->cur_node < 0)
            return;

        if (b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items &&
            jb_nav.items[b->goal_item_idx].nearest_node >= 0)
        {
            cand_node = jb_nav.items[b->goal_item_idx].nearest_node;
        }
        else
        {
            cand_node = JB_NavFindNearestNode(b->goal_pos, 320.0f, true, b->goal_ent);
        }

        if (cand_node < 0 || cand_node == b->cur_node)
            return;

        /* NEVER blacklist own team's deposit safe (keep carriers locked on their remote vault button via
         * JB_NavPickFrontierToward!), and on nav-less maps (!loaded_nod) or cold-start anchors never
         * blacklist mid-map cash drops or safe raids while disconnected components are still being bridged! */
        if (b->goal_type == JB_GOAL_BM_DEPOSIT || b->goal_type == JB_GOAL_BM_INTERCEPT)
            return;
        if ((b->goal_type == JB_GOAL_BM_CASH_DROP || b->goal_type == JB_GOAL_BM_RAID_SAFE) &&
            (!jb_nav.loaded_nod || jb_nav.num_nodes < 160 || jb_nav.nodes[cand_node].num_edges <= 1))
            return;

        tmp_len = JB_NavFindPath(b, b->cur_node, cand_node, tmp_path, JB_MAX_PATH);
        if (tmp_len > 0 || JB_NavCanWalkDirect(bot_ent, bot_ent->s.origin, b->goal_pos))
            return;

        /* Unreachable island -> blacklist & retry cleanly inside this single evaluation */
        JB_NavAddTaboo(b, cand_node, 16.0f);
        JB_NavBlacklistGoal(b, b->goal_item_idx, b->goal_ent, b->goal_pos, 20.0f);
    }
}

/* =========================================================================
 * Unified Human Gaze & Threat-Anticipation Controller
 *   - Completely decoupled from local wall feelers / corridor centering!
 *   - Priority: Visible Enemy -> Extrapolated Corner Re-Peek -> Kill Linger
 *               -> Unseen Attacker -> Ladder/AirJump -> Defender Hold
 *               -> Tactical Threat Anticipation (Safe Raid / Gunfire Lane)
 *               -> Stable Path Look-Ahead (180..360u) & Corner Pre-Aim!
 * ========================================================================= */
static void jb_update_gaze(edict_t *bot_ent, jb_bot_t *b, const vec3_t steer_target, qboolean has_steer_target, const vec3_t wish_move, qboolean defender_holding)
{
    vec3_t eye, look_pos, dir;
    float eye_h, desired_yaw, desired_pitch = 0.0f;
    qboolean corner_peek = false;
    qboolean have_look = false;
    int my_team = bot_ent->client->pers.team;

    eye_h = (bot_ent->viewheight > 4) ? (float)bot_ent->viewheight : 22.0f;
    VectorCopy(bot_ent->s.origin, eye);
    eye[2] += eye_h;

    /* Active ladder climb, water-jump bank vault, or opaque-water stealth dive: Kingpin
     * PM_CheckSpecialMovement traces along cmd->angles flatforward — NEVER overwrite yaw/pitch! */
    if (b->water_escape_active && b->water_escape_phase == JB_WESC_SUBMERGED)
    {
        return;
    }
    if (b->ladder_time > 0.0f && (level.time - b->ladder_time) <= 0.05f)
    {
        /* Keep fast JB_GAZE_COMBAT turn authority on ALL ladders (dry and water) so bots align
         * cmd->angles[YAW] squarely onto narrow freestanding rungs in ~0.15s instead of stalling! */
        b->gaze_mode = JB_GAZE_COMBAT;
        return;
    }
    if (b->waterjump_time > 0.0f && (level.time - b->waterjump_time) <= 0.05f)
    {
        b->gaze_mode = JB_GAZE_COMBAT;
        return;
    }

    /* 0. Defensive shoot-to-close crusher/door denial takes priority over regular enemy tracking!
     *    (Otherwise seeing the enemy launching into the bag room preempts aiming at the shootable button!) */
    if (b->denial_target && b->denial_target->inuse && level.time < b->denial_until)
    {
        vec3_t tang;
        VectorSubtract(b->denial_pos, eye, dir);
        if (VectorLength(dir) > 8.0f)
        {
            vectoangles(dir, tang);
            while (tang[PITCH] > 180.0f)  tang[PITCH] -= 360.0f;
            while (tang[PITCH] < -180.0f) tang[PITCH] += 360.0f;
            if (tang[PITCH] > 48.0f)  tang[PITCH] = 48.0f;
            if (tang[PITCH] < -48.0f) tang[PITCH] = -48.0f;
            b->ideal_angles[YAW] = JB_AngleMod(tang[YAW]);
            b->ideal_angles[PITCH] = tang[PITCH];
            b->gaze_mode = JB_GAZE_COMBAT;
            return;
        }
    }

    /* 0b. Breakable func_explosive blocking our path (aim & smash glass/vents/grates/barricades when no enemy!)
     *     Allow steep pitch up to +-86 deg so horizontal floor grates directly underfoot (e.g. vip_felicity *8)
     *     can be aimed straight down and shot open cleanly! */
    if (!b->enemy && b->breakable_target && b->breakable_target->inuse && level.time < b->breakable_until)
    {
        vec3_t tang;
        VectorSubtract(b->breakable_pos, eye, dir);
        if (VectorLength(dir) > 4.0f)
        {
            vectoangles(dir, tang);
            while (tang[PITCH] > 180.0f)  tang[PITCH] -= 360.0f;
            while (tang[PITCH] < -180.0f) tang[PITCH] += 360.0f;
            if (tang[PITCH] > 86.0f)  tang[PITCH] = 86.0f;
            if (tang[PITCH] < -86.0f) tang[PITCH] = -86.0f;
            b->ideal_angles[YAW] = JB_AngleMod(tang[YAW]);
            b->ideal_angles[PITCH] = tang[PITCH];
            b->gaze_mode = JB_GAZE_COMBAT;
            return;
        }
    }

    /* 1. Live visible enemy -> combat tracking ONLY when actually engaging (not staring through unbreakable glass!) */
    if (b->enemy && b->enemy_lost_time <= 0.0f && !JB_CombatShotBlockedByWorldGlass(bot_ent, b->enemy))
    {
        float edist = VectorDistance(bot_ent->s.origin, b->enemy->s.origin);
        qboolean rushing_weap = (!JB_BotHasRealWeapon(bot_ent) && JB_BotGoalIsRealWeapon(b) &&
                                 VectorDistance(bot_ent->s.origin, b->goal_pos) < 820.0f) ? true : false;
        qboolean unarmed_flee = ((rushing_weap && b->enemy->health >= 30 && edist > 175.0f) ||
                                 (!JB_BotHasRealWeapon(bot_ent) &&
                                  b->enemy->health >= 35 && edist > 420.0f &&
                                  (level.time - b->last_hurt_time) > 1.0f)) &&
                                !(b->goal_type == JB_GOAL_BM_INTERCEPT && b->enemy == b->goal_ent);
        if (!unarmed_flee)
        {
            qboolean reloading = (bot_ent->client->weaponstate == WEAPON_RELOADING ||
                                  bot_ent->client->weaponstate == WEAPON_RELOAD_CYCLE ||
                                  bot_ent->client->weaponstate == WEAPON_RELOADING_SPISTOL) ? true : false;
            float eff_sk = b->profile.skill * b->skill_mult * (jb_skill ? jb_skill->value : 1.0f);
            float react_d = (b->enemy_acq_delay > 0.12f)
                            ? b->enemy_acq_delay
                            : (0.36f / (0.50f + (eff_sk > 0.25f ? eff_sk : 0.25f) * 0.65f));
            if (react_d < 0.14f) react_d = 0.14f;

            if (reloading || ((level.time - b->enemy_first_seen) < react_d &&
                              bot_ent->client->weaponstate != WEAPON_FIRING))
            {
                if (reloading)
                {
                    if (b->ideal_angles[PITCH] > 15.0f)  b->ideal_angles[PITCH] = 15.0f;
                    if (b->ideal_angles[PITCH] < -15.0f) b->ideal_angles[PITCH] = -15.0f;
                }
                b->gaze_mode = JB_GAZE_ALERT;
            }
            else
            {
                b->gaze_mode = JB_GAZE_COMBAT;
            }
            return;
        }
    }

    /* 2. Recently lost enemy around corner -> alert re-peek hold (angles set by JB_CombatAimAndFire) */
    if (b->enemy && b->enemy_lost_time > 0.0f)
    {
        b->gaze_mode = JB_GAZE_ALERT;
        return;
    }

    /* 2c. Smoothly aim within 18 deg cone at closed door or remote func_button for real Cmd_Activate_f! */
    if (b->activate_target && b->activate_target->inuse && level.time < b->activate_until)
    {
        vec3_t tang;
        VectorSubtract(b->activate_pos, eye, dir);
        if (VectorLength(dir) > 4.0f)
        {
            vectoangles(dir, tang);
            while (tang[PITCH] > 180.0f)  tang[PITCH] -= 360.0f;
            while (tang[PITCH] < -180.0f) tang[PITCH] += 360.0f;
            /* Allow +-60 deg pitch so bots on a lower floor/roof can look up cleanly at elevated
             * helicopter/vehicle doors (e.g. +41u cabin doors requiring ~-48 deg pitch for Cmd_Activate_f)! */
            if (tang[PITCH] > 60.0f)  tang[PITCH] = 60.0f;
            if (tang[PITCH] < -60.0f) tang[PITCH] = -60.0f;
            b->ideal_angles[YAW] = JB_AngleMod(tang[YAW]);
            b->ideal_angles[PITCH] = tang[PITCH];
            b->gaze_mode = JB_GAZE_ALERT;
            return;
        }
    }

    /* 3. Brief post-kill verification linger (~0.24..0.52s) */
    if (level.time < b->kill_linger_until)
    {
        vec3_t tang;
        VectorSubtract(b->kill_linger_pos, eye, dir);
        if (VectorLength(dir) > 8.0f)
        {
            vectoangles(dir, tang);
            while (tang[PITCH] > 180.0f)  tang[PITCH] -= 360.0f;
            while (tang[PITCH] < -180.0f) tang[PITCH] += 360.0f;
            /* Allow looking up/down +-55 deg at an unseen attacker who just shot us from an overhead perch! */
            if (tang[PITCH] > 55.0f)  tang[PITCH] = 55.0f;
            if (tang[PITCH] < -55.0f) tang[PITCH] = -55.0f;
            b->ideal_angles[YAW] = JB_AngleMod(tang[YAW]);
            b->ideal_angles[PITCH] = tang[PITCH];
        }
        b->gaze_mode = JB_GAZE_ALERT;
        return;
    }

    /* 4. Unseen attacker who just shot us from outside FOV -> turn smoothly to engage! */
    if (b->last_attacker && b->last_attacker->inuse && !b->last_attacker->deadflag &&
        b->last_attacker->client && (level.time - b->last_hurt_time) < 1.5f)
    {
        vec3_t tang;
        VectorSubtract(b->last_attacker->s.origin, eye, dir);
        dir[2] += 18.0f;
        if (VectorLength(dir) > 8.0f)
        {
            vectoangles(dir, tang);
            while (tang[PITCH] > 180.0f)  tang[PITCH] -= 360.0f;
            while (tang[PITCH] < -180.0f) tang[PITCH] += 360.0f;
            /* Allow looking up/down +-55 deg at an unseen attacker who just shot us from an overhead perch! */
            if (tang[PITCH] > 55.0f)  tang[PITCH] = 55.0f;
            if (tang[PITCH] < -55.0f) tang[PITCH] = -55.0f;
            b->ideal_angles[YAW] = JB_AngleMod(tang[YAW]);
            b->ideal_angles[PITCH] = tang[PITCH];
            b->gaze_mode = JB_GAZE_ALERT;
            return;
        }
    }

    /* 5. Active ladder climbing, ladder latch approach, or mid-air jump arc -> preserve smooth JB_NavSteer look direction!
     *    CRITICAL for Quake 2/Kingpin Pmove: pml.ladder ONLY engages when view angles face the ladder brush within 1u,
     *    so never let Step 9 anti-wall-stare turn the bot's gaze away from a canal/pit ladder wall! */
    if (b->air_jumping || b->trick_phase != JB_TPHASE_NONE ||
        (b->ladder_time > 0.0f && (level.time - b->ladder_time) < 0.25f) ||
        (!bot_ent->groundentity && b->ladder_was_climbing && b->ladder_fwd_clear &&
         b->ladder_time > 0.0f && (level.time - b->ladder_time) < 0.70f) ||
        (b->waterjump_time > 0.0f && (level.time - b->waterjump_time) < 0.25f))
    {
        /* Use smooth JB_GAZE_ALERT (never CRUISE with its 10.5 deg deadzone!) during curved trick-jump
         * arcs and active ladder climbing/grace so rungs stay cleanly tracked! */
        b->gaze_mode = (b->trick_phase == JB_TPHASE_AIR || b->trick_phase == JB_TPHASE_DOUBLE_TAP ||
                        (b->ladder_time > 0.0f && (level.time - b->ladder_time) < 0.25f))
            ? JB_GAZE_ALERT : JB_GAZE_CRUISE;
        return;
    }
    if (has_steer_target && jb_nav.nodes && b->path_len > 0 && b->path_idx < b->path_len)
    {
        int wn = b->path[b->path_idx];
        byte et = JB_EDGE_WALK;
        qboolean is_lad = (wn >= 0 && wn < jb_nav.num_nodes &&
                           (jb_nav.nodes[wn].type == JB_NODE_LADDER ||
                            (b->prev_node >= 0 && JB_NavGetEdgeInfo(b->prev_node, wn, &et, NULL, NULL) && et == JB_EDGE_LADDER)));
        if (is_lad && jb_dist2d_brain(bot_ent->s.origin, steer_target) < 110.0f)
        {
            VectorSubtract(steer_target, bot_ent->s.origin, dir);
            dir[2] = 0.0f;
            if (VectorLength(dir) > 4.0f)
            {
                b->ideal_angles[YAW] = JB_AngleMod(vectoyaw(dir));
                b->ideal_angles[PITCH] = (steer_target[2] < bot_ent->s.origin[2] - 24.0f) ? 16.0f : -18.0f;
                b->gaze_mode = JB_GAZE_ALERT;
                return;
            }
        }
    }

    /* 6. Bounded overwatch / anchor lane scan (calm discrete choke checks every 2.0..3.6s!) */
    if (defender_holding)
    {
        if (level.time >= b->gaze_hold_until)
        {
            float base_y = b->cur_angles[YAW];
            float offset;
            if ((my_team == 1 || my_team == 2) && jb_nav.has_safe[my_team] &&
                b->goal_type == JB_GOAL_BM_DEFEND_SAFE)
            {
                VectorSubtract(jb_nav.safe_pos[my_team], bot_ent->s.origin, dir);
                base_y = vectoyaw(dir);
            }
            else if (b->threat_time > 0.0f && (level.time - b->threat_time) < 8.0f)
            {
                VectorSubtract(b->threat_pos, bot_ent->s.origin, dir);
                base_y = vectoyaw(dir);
            }
            else
            {
                /* Pick open sightline toward center / choke rather than staring at a wall */
                int ray;
                float best_f = -1.0f;
                for (ray = 0; ray < 8; ray++)
                {
                    float ry = (float)ray * 45.0f;
                    vec3_t rang, rfwd, rend;
                    trace_t rtr;
                    VectorSet(rang, 0.0f, ry, 0.0f);
                    AngleVectors(rang, rfwd, NULL, NULL);
                    VectorMA(eye, 520.0f, rfwd, rend);
                    rtr = gi.trace(eye, vec3_origin, vec3_origin, rend, bot_ent, MASK_OPAQUE);
                    if (rtr.fraction > best_f)
                    {
                        best_f = rtr.fraction;
                        base_y = ry;
                    }
                }
            }
            offset = (random() < 0.50f) ? 0.0f : ((random() < 0.5f) ? -34.0f : 34.0f);
            b->gaze_hold_yaw = JB_AngleMod(base_y + offset);
            b->gaze_hold_until = level.time + 2.2f + random() * 1.4f;
        }
        b->ideal_angles[YAW] = b->gaze_hold_yaw;
        b->ideal_angles[PITCH] = 0.0f;
        b->gaze_mode = JB_GAZE_ALERT;
        return;
    }

    /* 7. Cruising / Navigating: compute rock-steady PATH LOOK-AHEAD (180..360u) & upcoming corner pre-aim */
    b->gaze_mode = JB_GAZE_CRUISE;
    have_look = JB_NavComputeLookAhead(bot_ent, b, (vec_t *)steer_target, has_steer_target, look_pos, &corner_peek);
    if (have_look)
    {
        float d2d = jb_dist2d_brain(look_pos, bot_ent->s.origin);
        float dz_eye = look_pos[2] - eye[2];
        VectorSubtract(look_pos, eye, dir);
        desired_yaw = (d2d > 8.0f) ? JB_AngleMod(vectoyaw(dir)) : b->cur_angles[YAW];
        /* Keep cruising pitch naturally level at eye-height; tilt gently ONLY on true stairs/ramps/balconies! */
        if (d2d > 110.0f && fabsf(dz_eye) > 26.0f)
        {
            desired_pitch = -atan2f(dz_eye, d2d) * (180.0f / 3.14159265358979323846f);
            if (desired_pitch > 11.0f)  desired_pitch = 11.0f;
            if (desired_pitch < -11.0f) desired_pitch = -11.0f;
        }
        else
        {
            desired_pitch = 0.0f;
        }
    }
    else if (VectorLength((vec_t *)wish_move) > 0.1f)
    {
        desired_yaw = JB_AngleMod(vectoyaw((vec_t *)wish_move));
        desired_pitch = 0.0f;
    }
    else
    {
        return;
    }

    /* 8. Genuine Human Tactical Threat Anticipation (pre-aim safe raid lane or recent gunfire opening!)
     *    Strict spatial discipline: ONLY glance when sightline/corridor is open — NEVER stare into a solid wall! */
    {
        vec3_t cue_pos;
        float cue_age = 99.0f;
        qboolean has_cue = false;

        if (jb_is_bagman() && (my_team == 1 || my_team == 2) &&
            jb_nav.safe_raid_time[my_team] > 0.0f &&
            (level.time - jb_nav.safe_raid_time[my_team]) < 7.5f)
        {
            if (jb_nav.safe_raider[my_team] && jb_nav.safe_raider[my_team]->inuse && !jb_nav.safe_raider[my_team]->deadflag)
                VectorCopy(jb_nav.safe_raider[my_team]->s.origin, cue_pos);
            else
                VectorCopy(jb_nav.safe_raid_pos[my_team], cue_pos);
            cue_age = level.time - jb_nav.safe_raid_time[my_team];
            has_cue = true;
        }
        else if (b->threat_time > 0.0f && (level.time - b->threat_time) < 3.5f)
        {
            VectorCopy(b->threat_pos, cue_pos);
            cue_age = level.time - b->threat_time;
            has_cue = true;
        }

        if (has_cue)
        {
            float cue_d = VectorDistance(bot_ent->s.origin, cue_pos);
            if (cue_d > 140.0f && cue_d < 720.0f)
            {
                vec3_t cue_eye, cue_dir;
                float cue_yaw, ang_from_path;
                trace_t ctr;

                VectorCopy(cue_pos, cue_eye);
                cue_eye[2] += eye_h;
                VectorSubtract(cue_eye, eye, cue_dir);
                cue_yaw = JB_AngleMod(vectoyaw(cue_dir));
                ang_from_path = fabsf(JB_AngleDiff(cue_yaw, desired_yaw));

                if (ang_from_path <= 55.0f)
                {
                    /* Debounce gunfire/raid glances (2.4s) & stay in calm CRUISE mode so cross-map fights never ping-pong gaze! */
                    if (level.time < b->gaze_hold_until && fabsf(JB_AngleDiff(cue_yaw, b->gaze_hold_yaw)) > 30.0f)
                    {
                        desired_yaw = b->gaze_hold_yaw;
                    }
                    else
                    {
                        ctr = gi.trace(eye, vec3_origin, vec3_origin, cue_eye, bot_ent, MASK_OPAQUE);
                        if (ctr.fraction >= 0.92f && !JB_NavLineBlockedByOpaqueWater(eye, cue_eye, bot_ent))
                        {
                            /* Clear sightline to gunfire/raid origin -> pre-aim it smoothly! */
                            desired_yaw = cue_yaw;
                            b->gaze_hold_yaw = cue_yaw;
                            b->gaze_hold_until = level.time + 2.40f;
                        }
                        else if (ang_from_path <= 45.0f && (ctr.fraction * cue_d) >= 160.0f)
                        {
                            /* Open corridor/doorway leading toward the gunfire -> gently pre-aim that lane! */
                            float dy_c = JB_AngleDiff(cue_yaw, desired_yaw);
                            desired_yaw = JB_AngleMod(desired_yaw + dy_c * 0.35f);
                            b->gaze_hold_yaw = desired_yaw;
                            b->gaze_hold_until = level.time + 2.40f;
                        }
                    }
                }
                (void)cue_age;
            }
        }
    }

    /* 9. Anti-wall-stare safeguard using ONLY committed escape_dir/explore_dir (NEVER noisy per-tick feelers!) */
    {
        vec3_t g_ang, g_fwd, g_end;
        trace_t gtr;
        VectorSet(g_ang, 0.0f, desired_yaw, 0.0f);
        AngleVectors(g_ang, g_fwd, NULL, NULL);
        VectorMA(eye, 56.0f, g_fwd, g_end);
        gtr = gi.trace(eye, vec3_origin, vec3_origin, g_end, bot_ent, MASK_OPAQUE);
        if (gtr.fraction < 0.70f)
        {
            const float *alt_dir = NULL;
            if (b->escape_until > level.time && VectorLength(b->escape_dir) > 0.1f)
                alt_dir = b->escape_dir;
            else if (VectorLength(b->explore_dir) > 0.1f)
                alt_dir = b->explore_dir;
            if (alt_dir)
            {
                vec3_t w_end;
                trace_t wtr;
                VectorMA(eye, 120.0f, (vec_t *)alt_dir, w_end);
                wtr = gi.trace(eye, vec3_origin, vec3_origin, w_end, bot_ent, MASK_OPAQUE);
                if (wtr.fraction > gtr.fraction + 0.25f)
                    desired_yaw = JB_AngleMod(vectoyaw((vec_t *)alt_dir));
            }
        }
    }

    /* 10. Cruising target hysteresis deadband & micro-reversal damper:
     *     Hold steady gaze down corridors and suppress <32 deg opposite-sign wiggles within 0.65s
     *     (matches human calm-gaze segments & monotonic sweeps -> keeps EYECAM rev comfortably <= 0.65/s!) */
    if (b->gaze_mode == JB_GAZE_CRUISE)
    {
        float d_ideal = JB_AngleDiff(desired_yaw, b->ideal_angles[YAW]);
        float d_cur = JB_AngleDiff(desired_yaw, b->cur_angles[YAW]);
        if (fabsf(d_ideal) < 11.5f && fabsf(d_cur) < 15.5f)
        {
            desired_yaw = b->ideal_angles[YAW];
        }
        else if (b->cruise_last_yaw_sign != 0.0f &&
                 (level.time - b->cruise_last_yaw_time) < 0.65f &&
                 fabsf(d_cur) < 32.0f &&
                 (d_cur * b->cruise_last_yaw_sign) < 0.0f)
        {
            /* Brief opposite-sign micro-bend right after turning -> hold current angle cleanly! */
            desired_yaw = b->cur_angles[YAW];
        }
    }

    b->ideal_angles[YAW] = desired_yaw;
    b->ideal_angles[PITCH] = desired_pitch;
    (void)corner_peek;
    (void)wish_move;
}

/* =========================================================================
 * Phase 2: Defensive Shoot-to-Close Crusher / Safe-Door Denial (e.g. team_embm_b10)
 * ========================================================================= */
static float jb_safe_denial_cd[JB_MAX_SAFES];
static float jb_safe_denial_cd_last_time = -1.0f;

static void jb_try_plan_denial_shot(edict_t *bot_ent, jb_bot_t *b)
{
    int si, ci, my_team;
    vec3_t eye;
    const char *wn;

    if (!bot_ent || !b || !bot_ent->client || jb_nav.num_safes <= 0)
        return;
    if (jb_safe_denial_cd_last_time < 0.0f || level.time < jb_safe_denial_cd_last_time)
        memset(jb_safe_denial_cd, 0, sizeof(jb_safe_denial_cd));
    jb_safe_denial_cd_last_time = level.time;

    if (level.time < b->next_denial_time)
        return;
    if (b->denial_target && b->denial_target->inuse && level.time < b->denial_until)
        return;
    if (b->enemy && b->enemy_lost_time <= 0.0f &&
        VectorDistance(bot_ent->s.origin, b->enemy->s.origin) < 220.0f)
        return;
    if (!bot_ent->client->pers.weapon || !bot_ent->client->pers.weapon->pickup_name)
        return;
    wn = bot_ent->client->pers.weapon->pickup_name;
    if (!strcmp(wn, "Pipe") || !strcmp(wn, "Crowbar") || !strcmp(wn, "FlameThrower") || !strcmp(wn, "FreezeThrower"))
        return;

    my_team = bot_ent->client->pers.team;
    VectorCopy(bot_ent->s.origin, eye);
    eye[2] += (bot_ent->viewheight > 4) ? (float)bot_ent->viewheight : 22.0f;

    for (si = 0; si < jb_nav.num_safes; si++)
    {
        int oi, di;
        edict_t *btn;
        if (si < JB_MAX_SAFES && level.time < jb_safe_denial_cd[si])
            continue;
        qboolean open_crusher = false;
        qboolean enemy_approaching = false;
        qboolean friend_in_jaw = false;
        vec3_t door_c, aim_pt;
        trace_t tr;

        oi = JB_NavFindSafeOpener(bot_ent->s.origin, si, false, true);
        if (oi < 0)
            continue;
        btn = jb_nav.safes[si].openers[oi].ent;
        if (!btn || !btn->inuse || btn->takedamage != DAMAGE_YES)
            continue;

        VectorCopy(jb_nav.safes[si].origin, door_c);
        {
            vec3_t jaw_sum;
            int jaw_cnt = 0;
            VectorClear(jaw_sum);
            for (di = 0; di < jb_nav.safes[si].num_doors; di++)
            {
                edict_t *de = jb_nav.safes[si].doors[di].ent;
                if (!de || !de->inuse)
                    continue;
                /* ONLY deny an OPEN open-by-default door / crusher (STATE_BOTTOM) — never shoot a stock vault! */
                if (!jb_nav.safes[si].doors[di].blocks_in_bottom && de->moveinfo.state == STATE_BOTTOM)
                {
                    if (!open_crusher)
                        VectorCopy(jb_nav.safes[si].doors[di].center, door_c);
                    open_crusher = true;
                    /* Average true DOOR_CRUSHER jaw centers (e.g. z=317 & z=511 -> doorway z=414) instead of
                     * breaking on high indicator cover *31/*18 at z=579! */
                    if (jb_nav.safes[si].doors[di].is_crusher)
                    {
                        VectorAdd(jaw_sum, jb_nav.safes[si].doors[di].center, jaw_sum);
                        jaw_cnt++;
                    }
                }
            }
            if (jaw_cnt > 0)
                VectorScale(jaw_sum, 1.0f / (float)jaw_cnt, door_c);
        }
        if (!open_crusher)
            continue;

        /* Check if an enemy is raiding our safe or an enemy carrier is approaching/launching into their safe */
        for (ci = 0; ci < (int)maxclients->value; ci++)
        {
            edict_t *pl = g_edicts + 1 + ci;
            float d_safe, d_door;
            if (!pl->inuse || !pl->client || pl->deadflag || pl->health <= 0 ||
                pl->client->pers.spectator != PLAYING)
                continue;
            d_door = VectorDistance(pl->s.origin, door_c);
            if (pl->client->pers.team == my_team)
            {
                if (d_door < 165.0f)
                    friend_in_jaw = true;
                continue;
            }
            d_safe = VectorDistance(pl->s.origin, jb_nav.safes[si].origin);
            if (d_safe < 1500.0f && (d_door < 1100.0f || !pl->groundentity))
            {
                qboolean valid_target = (jb_nav.safes[si].team == my_team) ||
                                        (pl->client->pers.currentcash + pl->client->pers.bagcash > 0) ||
                                        !pl->groundentity;
                if (valid_target)
                {
                    vec3_t to_s;
                    VectorSubtract(jb_nav.safes[si].origin, pl->s.origin, to_s);
                    if (VectorLength(to_s) > 4.0f)
                        VectorNormalize(to_s);
                    if (d_door < 900.0f || !pl->groundentity || DotProduct(pl->velocity, to_s) > 10.0f)
                        enemy_approaching = true;
                }
            }
        }
        if (!enemy_approaching || friend_in_jaw)
            continue;

        /* Probe BOTH exposed visible faces relative to eye position (NOT size_x vs size_y — e.g.
         * team_embm_b10 func_button *32 extends 550u deep into the concrete wall, so size_x > size_y
         * even though its exposed 15u outer ring faces +-X outside visual cover door *31/*18!). */
        {
            vec3_t probes[11];
            int nprobes = 0;
            float mid_x = 0.5f * (btn->absmin[0] + btn->absmax[0]);
            float mid_y = 0.5f * (btn->absmin[1] + btn->absmax[1]);
            float mid_z = 0.5f * (btn->absmin[2] + btn->absmax[2]);
            float dx_in = (btn->absmax[0] - btn->absmin[0]) * 0.25f;
            float dy_in = (btn->absmax[1] - btn->absmin[1]) * 0.25f;
            float xf, yf;
            int pi;
            qboolean got_los = false;
            if (dx_in > 4.0f) dx_in = 4.0f;
            if (dy_in > 4.0f) dy_in = 4.0f;
            /* SV_LinkEdict pads absmin/absmax by +-1u, so step 2..4u past absmin/absmax squarely into the brush! */
            xf = (eye[0] < mid_x) ? (btn->absmin[0] + dx_in) : (btn->absmax[0] - dx_in);
            yf = (eye[1] < mid_y) ? (btn->absmin[1] + dy_in) : (btn->absmax[1] - dy_in);

            if (eye[0] < btn->absmin[0] || eye[0] > btn->absmax[0])
            {
                VectorSet(probes[nprobes], xf, mid_y, btn->absmax[2] - 6.0f); nprobes++; /* Top exposed X-face ring */
                VectorSet(probes[nprobes], xf, btn->absmin[1] + 6.0f, mid_z); nprobes++; /* Left exposed X-face ring */
                VectorSet(probes[nprobes], xf, btn->absmax[1] - 6.0f, mid_z); nprobes++; /* Right exposed X-face ring */
                VectorSet(probes[nprobes], xf, mid_y, btn->absmin[2] + 6.0f); nprobes++; /* Bottom exposed X-face ring */
                VectorSet(probes[nprobes], xf, mid_y, mid_z);                 nprobes++; /* Front X-face center */
            }
            if (eye[1] < btn->absmin[1] || eye[1] > btn->absmax[1])
            {
                VectorSet(probes[nprobes], mid_x, yf, btn->absmax[2] - 6.0f); nprobes++; /* Top exposed Y-face ring */
                VectorSet(probes[nprobes], btn->absmin[0] + 6.0f, yf, mid_z); nprobes++; /* Left exposed Y-face ring */
                VectorSet(probes[nprobes], btn->absmax[0] - 6.0f, yf, mid_z); nprobes++; /* Right exposed Y-face ring */
                VectorSet(probes[nprobes], mid_x, yf, btn->absmin[2] + 6.0f); nprobes++; /* Bottom exposed Y-face ring */
                VectorSet(probes[nprobes], mid_x, yf, mid_z);                 nprobes++; /* Front Y-face center */
            }
            VectorSet(probes[nprobes], mid_x, mid_y, mid_z); nprobes++;                  /* Fallback brush center */

            for (pi = 0; pi < nprobes; pi++)
            {
                if (VectorDistance(eye, probes[pi]) < 2100.0f && gi.inPVS(eye, probes[pi]))
                {
                    tr = gi.trace(eye, vec3_origin, vec3_origin, probes[pi], bot_ent, MASK_SHOT);
                    if (tr.ent == btn)
                    {
                        VectorCopy(probes[pi], aim_pt);
                        got_los = true;
                        break;
                    }
                }
            }
            if (got_los)
            {
                b->denial_target = btn;
                VectorCopy(aim_pt, b->denial_pos);
                b->denial_until = level.time + 1.85f;
                if (si < JB_MAX_SAFES)
                    jb_safe_denial_cd[si] = level.time + 2.5f;
                return;
            }
        }
    }
}

/* =========================================================================
 * Main Per-Frame Bot Brain Driver
 * ========================================================================= */
void JB_BrainThink(edict_t *bot_ent, jb_bot_t *b, float dt, usercmd_t *ucmd)
{
    vec3_t steer_target, nav_goal_pos;
    edict_t *nav_goal_ent = NULL;
    qboolean has_steer_target = false;
    qboolean defender_holding = false;
    qboolean holding_for_crusher = false;
    qboolean waiting_elevator = false;
    qboolean nav_overridden = false;
    vec3_t wish_move;
#ifdef JB_MOD_CRASH
    jb_crash_sitrep_t cr_sr;
#endif

    VectorClear(wish_move);
    b->active_time += dt;

    /* Detect trigger_push jump-pad entry & protect high-speed launches from respawn-jump reset! */
    if (jb_nav.num_push_pads > 0)
    {
        int pi;
        for (pi = 0; pi < jb_nav.num_push_pads; pi++)
        {
            if (jb_nav.push_pads[pi].is_hazard)
                continue;
            if (bot_ent->s.origin[0] >= jb_nav.push_pads[pi].mins[0] - 20.0f &&
                bot_ent->s.origin[0] <= jb_nav.push_pads[pi].maxs[0] + 20.0f &&
                bot_ent->s.origin[1] >= jb_nav.push_pads[pi].mins[1] - 20.0f &&
                bot_ent->s.origin[1] <= jb_nav.push_pads[pi].maxs[1] + 20.0f &&
                bot_ent->s.origin[2] >= jb_nav.push_pads[pi].mins[2] - 24.0f &&
                bot_ent->s.origin[2] <= jb_nav.push_pads[pi].maxs[2] + 32.0f)
            {
                if (!jb_nav.push_pads[pi].is_relay && (level.time - b->push_pad_time > 1.2f))
                    b->jump_pads_used++;
                b->push_pad_time = level.time;
                VectorCopy(bot_ent->velocity, b->push_pad_vel);
                break;
            }
        }
    }

    /* Protect vertical elevator rides (func_train / func_plat) from respawn-jump reset & stuck telemetry! */
    if (bot_ent->groundentity && bot_ent->groundentity->classname &&
        (strcmp(bot_ent->groundentity->classname, "func_train") == 0 ||
         strcmp(bot_ent->groundentity->classname, "func_plat") == 0))
    {
        b->box_hist_time = level.time;
        VectorCopy(bot_ent->s.origin, b->box_last_pos);
        b->stuck_ref_time = level.time;
        b->stuck_accum = 0.0f;
        b->path_progress_time = level.time;
    }

    /* Cleanly reset angular spring inertia, box-trap history & spawn goal state after ANY respawn/team-switch
     * (alive bots update box_hist_time every <=0.20s, so >0.45s gap or >180u jump catches even fast <1s respawns!) */
    if (b->air_jumping || b->water_escape_active || bot_ent->waterlevel >= 1 ||
        (b->ladder_time > 0.0f && (level.time - b->ladder_time) < 0.5f) ||
        (b->waterjump_time > 0.0f && (level.time - b->waterjump_time) < 0.5f))
    {
        b->box_hist_time = level.time;
        VectorCopy(bot_ent->s.origin, b->box_last_pos);
    }
    if (b->push_pad_time > 0.0f && (level.time - b->push_pad_time) < 2.40f)
    {
        b->box_hist_time = level.time;
        VectorCopy(bot_ent->s.origin, b->box_last_pos);
    }
    if ((b->box_hist_time > 0.0f && (level.time - b->box_hist_time) > 0.45f) ||
        (b->box_hist_count > 0 && VectorDistance(bot_ent->s.origin, b->box_last_pos) > 180.0f))
    {
        b->yaw_vel = 0.0f;
        b->pitch_vel = 0.0f;
        b->cruise_last_yaw_sign = 0.0f;
        b->gaze_hold_until = 0.0f;
        b->escape_until = 0.0f;
        b->activate_target = NULL;
        b->opening_door_target = NULL;
        b->opening_door_until = 0.0f;
        b->last_throw_time = 0.0f;
        b->denial_target = NULL;
        JB_ClearFlankState(b);
        b->switch_safe_idx = -1;
        b->switch_opener_idx = -1;
        b->push_pad_time = 0.0f;
        JB_NavResetWaterState(b);
        b->water_escape_cooldown = 0.0f;
        b->goal_start_time = 0.0f; /* Fresh life -> initial spawn goal is not a mid-life goal switch */
        b->goal_lock_until = 0.0f;
        b->next_goal_time = 0.0f;
        JB_NavResetBoxTrap(b, bot_ent->s.origin);
    }

    /* 1. ReaperBot trail learning, acoustic noise-floor update & honest item discovery */
    JB_NavRecordActor(bot_ent);

    /* Decay combat noise floor and sample continuous environmental ambient emitters (cached 2Hz) */
    b->local_noise_level -= dt * 0.42f;
    if (b->local_noise_level < 0.0f) b->local_noise_level = 0.0f;
    if (level.time >= b->last_ambient_sample_time + 0.50f)
    {
        b->cached_ambient_noise = JB_NavSampleAmbientNoise(bot_ent->s.origin);
        b->last_ambient_sample_time = level.time;
    }
    if (b->local_noise_level < b->cached_ambient_noise)
        b->local_noise_level = b->cached_ambient_noise;
    if (b->enemy && b->enemy_lost_time <= 0.0f && b->local_noise_level < 0.45f)
        b->local_noise_level = 0.45f; /* Active combat focus raises attentional noise threshold */

    if (level.time >= b->next_sight_time)
    {
        JB_NavScanSight(bot_ent, b);
        b->next_sight_time = level.time + 0.22f + random() * 0.06f;
    }

    /* 2. Combat enemy perception & target tracking */
    if (JB_IsExplorePacifist())
    {
        b->enemy = NULL;
        b->enemy_lost_time = 0.0f;
        b->denial_target = NULL;
        b->anchor_hold_until = 0.0f;
    }
    else
    {
        JB_CombatUpdateTarget(bot_ent, b, dt);
    }

#ifdef JB_MOD_CRASH
    /* 2b. Crash Squad live sitrep, radio callouts & active crouched plant/defuse control */
    JB_CrashBuildSitrep(bot_ent, b, &cr_sr);
    JB_CrashUpdateRadioEmit(bot_ent, b, &cr_sr);
    if (JB_CrashApplyObjectiveControls(bot_ent, b, &cr_sr, dt, ucmd))
    {
        JB_PumpChat(bot_ent, b);
        return;
    }
#endif

    /* 3. Hard-committed macro goal evaluation (<=12 switches/min, high path efficiency, clean ramp climbs!) */
    b->cur_node = JB_NavFindNearestNode(bot_ent->s.origin, 220.0f, true, bot_ent);
    if (b->cur_node < 0)
        b->cur_node = JB_NavFindNearestNode(bot_ent->s.origin, 140.0f, false, NULL);
    /* Avoid anchoring grounded dry-land A* on a 1-edge ladder island (e.g. green_river N381 <-> N384)! */
    if (b->cur_node >= 0 && jb_nav.nodes && jb_nav.nodes[b->cur_node].type == JB_NODE_LADDER &&
        jb_nav.nodes[b->cur_node].num_edges <= 1 && bot_ent->groundentity && bot_ent->waterlevel == 0)
    {
        int ni, alt = -1;
        float best_d = 180.0f;
        for (ni = 0; ni < jb_nav.num_nodes; ni++)
        {
            float dn;
            if (jb_nav.nodes[ni].type == JB_NODE_LADDER || jb_nav.nodes[ni].type == JB_NODE_AIR ||
                jb_nav.nodes[ni].type == JB_NODE_WATER || jb_nav.nodes[ni].num_edges <= 0)
                continue;
            if (fabsf(jb_nav.nodes[ni].origin[2] - bot_ent->s.origin[2]) > 48.0f)
                continue;
            dn = VectorDistance(bot_ent->s.origin, jb_nav.nodes[ni].origin);
            if (dn < best_d)
            {
                best_d = dn;
                alt = ni;
            }
        }
        if (alt >= 0)
            b->cur_node = alt;
    }

    /* Timeout guard for stuck/unreachable items (allow 14.5s for multi-floor power items like upper HMGs;
     * NEVER timeout-blacklist mid-map JB_GOAL_BM_CASH_DROP on huge 4000u nav-less maps!) */
    if ((b->goal_type == JB_GOAL_ITEM || (b->goal_type == JB_GOAL_BM_CASH_DROP && jb_nav.loaded_nod)) &&
        b->goal_start_time > 0.0f)
    {
        qboolean is_power = (b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items &&
                             (jb_nav.items[b->goal_item_idx].kind == JB_ITEM_HMG ||
                              jb_nav.items[b->goal_item_idx].kind == JB_ITEM_HMG_COOLING ||
                              jb_nav.items[b->goal_item_idx].kind == JB_ITEM_ARMOR_HEAVY));
        float max_dur = is_power ? 14.5f : 10.5f;
        qboolean waiting_respawn = (b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items &&
                                    !jb_nav.items[b->goal_item_idx].available);
        if (!waiting_respawn && (level.time - b->goal_start_time) > max_dur)
        {
            int bad_node = (b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items)
                           ? jb_nav.items[b->goal_item_idx].nearest_node
                           : JB_NavFindNearestNode(b->goal_pos, 220.0f, true, b->goal_ent);
            if (bad_node >= 0)
                JB_NavAddTaboo(b, bad_node, 22.0f);
            JB_NavBlacklistGoal(b, b->goal_item_idx, b->goal_ent, b->goal_pos, 24.0f);
            if (b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items &&
                jb_dist2d_brain(bot_ent->s.origin, b->goal_pos) < 180.0f &&
                !JB_NavCanWalkDirect(bot_ent, bot_ent->s.origin, b->goal_pos))
            {
                jb_nav.items[b->goal_item_idx].nearest_node = -1;
            }
            b->goal_lock_until = 0.0f;
            b->next_goal_time = 0.0f;
        }
    }

    /* Check goal completion / invalidation / genuine tactical interrupts */
    {
        qboolean need_eval = false;
        int my_team = bot_ent->client->pers.team;
        int enemy_team = (my_team == 1) ? 2 : 1;

        if (b->goal_start_time <= 0.0f ||
            (JB_IsExplorePacifist() && b->goal_type != JB_GOAL_EXPLORE))
        {
            need_eval = true;
            if (JB_IsExplorePacifist())
            {
                b->goal_lock_until = 0.0f;
                b->next_goal_time = 0.0f;
            }
        }
        else if (b->goal_type == JB_GOAL_ITEM)
        {
            qboolean item_done = false;
            qboolean weapons_stay = (dmflags && ((int)dmflags->value & DF_WEAPONS_STAY)) ? true : false;
            float d2g = jb_dist2d_brain(bot_ent->s.origin, b->goal_pos);
            float dzg = fabsf(bot_ent->s.origin[2] - b->goal_pos[2]);

            if (!b->goal_ent || !b->goal_ent->inuse ||
                b->goal_ent->solid == SOLID_NOT || (b->goal_ent->svflags & SVF_NOCLIENT))
            {
                /* Picked up or despawned — only hold goal if timing an imminent <=2.2s power respawn! */
                qboolean timing_pad = (b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items &&
                                       !jb_nav.items[b->goal_item_idx].available &&
                                       (jb_nav.items[b->goal_item_idx].kind == JB_ITEM_HMG ||
                                        jb_nav.items[b->goal_item_idx].kind == JB_ITEM_HMG_COOLING ||
                                        jb_nav.items[b->goal_item_idx].kind == JB_ITEM_ARMOR_HEAVY) &&
                                       jb_nav.items[b->goal_item_idx].next_expected_spawn > 0.0f &&
                                       (jb_nav.items[b->goal_item_idx].next_expected_spawn - level.time) <= 2.2f &&
                                       (jb_nav.items[b->goal_item_idx].next_expected_spawn - level.time) >= -0.5f);
                if (!timing_pad)
                    item_done = true;
            }
            else if (b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items)
            {
                jb_known_item_t *git = &jb_nav.items[b->goal_item_idx];
                /* DF_WEAPONS_STAY keeps ent->solid==SOLID_TRIGGER forever! Detect pickup/ownership IMMEDIATELY! */
                if ((git->kind == JB_ITEM_HMG || git->kind == JB_ITEM_WEAPON) &&
                    jb_owns_weapon_slot(bot_ent, git->weapon_slot) &&
                    (weapons_stay || (d2g < 48.0f && dzg < 48.0f)))
                {
                    item_done = true;
                }
                else if (git->kind == JB_ITEM_HMG_COOLING && JB_BotHasHMGCooling(bot_ent))
                {
                    item_done = true;
                }
                else if (git->kind == JB_ITEM_HEALTH && bot_ent->health >= bot_ent->max_health)
                {
                    item_done = true;
                }
                else if (git->kind == JB_ITEM_ARMOR_HEAVY &&
                         jb_has_heavy_armor_slot(bot_ent, git->armor_slot) &&
                         JB_BotArmorSlotValue(bot_ent, git->armor_slot) >= 195)
                {
                    item_done = true;
                }
                else if (git->kind == JB_ITEM_ARMOR_LIGHT &&
                         (jb_has_heavy_armor_slot(bot_ent, git->armor_slot) ||
                          JB_BotArmorSlotValue(bot_ent, git->armor_slot) >= 95))
                {
                    item_done = true;
                }
                else if (git->kind == JB_ITEM_AMMO && jb_weapon_ammo_ratio(bot_ent, git->weapon_slot) >= 0.95f)
                {
                    item_done = true;
                }
                else if (d2g < 36.0f && dzg < 44.0f && (level.time - b->goal_start_time) > 0.35f)
                {
                    /* Standing right on top of a live item pad that didn't pick up -> blacklist & move on! */
                    JB_NavBlacklistGoal(b, b->goal_item_idx, b->goal_ent, b->goal_pos, 14.0f);
                    item_done = true;
                }
            }
            else if (d2g < 36.0f && dzg < 44.0f && (level.time - b->goal_start_time) > 0.35f)
            {
                /* Loose dropped weapon/cash right at feet yet not picked up -> move on immediately! */
                JB_NavBlacklistGoal(b, -1, b->goal_ent, b->goal_pos, 12.0f);
                item_done = true;
            }

            if (item_done)
                need_eval = true;
        }
        else if ((b->goal_type == JB_GOAL_EXPLORE || b->goal_type == JB_GOAL_MAP_ZONE) &&
                 VectorDistance(bot_ent->s.origin, b->goal_pos) < (JB_IsExplorePacifist() ? 96.0f : 115.0f))
        {
            need_eval = true;
            if (JB_IsExplorePacifist())
                b->goal_lock_until = 0.0f;
        }
        else if (b->goal_type == JB_GOAL_FLANK)
        {
#ifdef JB_MOD_CRASH
            if (level.bomb_activated)
            {
                JB_ClearFlankState(b);
                need_eval = true;
                b->goal_lock_until = 0.0f;
            }
            else
#endif
            if (!JB_StepFlankGoal(bot_ent, b))
            {
                need_eval = true;
                b->goal_lock_until = 0.0f;
            }
        }
        else if (b->goal_type == JB_GOAL_BM_DEPOSIT && JB_BotTotalCash(bot_ent) <= 0)
        {
            need_eval = true;
        }
        else if (b->goal_type == JB_GOAL_BM_RAID_SAFE &&
                 (bot_ent->client->pers.bagcash >= MAX_BAGCASH_PLAYER - 10 ||
                  ((my_team == 1 || my_team == 2) && team_cash[enemy_team] < 20)))
        {
            need_eval = true;
        }
        else if (b->goal_type == JB_GOAL_BM_INTERCEPT)
        {
            qboolean valid_r = (b->goal_ent && b->goal_ent->inuse && !b->goal_ent->deadflag &&
                                b->goal_ent->client && b->goal_ent->client->pers.bagcash > 0) ? true : false;
            qboolean fresh_seen = (valid_r && b->seen_raider_ent == b->goal_ent &&
                                   b->seen_raider_time > 0.0f && (level.time - b->seen_raider_time) < 14.0f) ? true : false;
            qboolean fresh_alarm = (valid_r && (my_team == 1 || my_team == 2) &&
                                    jb_nav.safe_raider[my_team] == b->goal_ent &&
                                    jb_nav.safe_raid_time[my_team] > 0.0f &&
                                    (level.time - jb_nav.safe_raid_time[my_team]) < 16.0f) ? true : false;
            if (!valid_r || (!fresh_seen && !fresh_alarm))
            {
                b->goal_lock_until = 0.0f;
                need_eval = true;
            }
        }
        else if (b->goal_type == JB_GOAL_HUNT &&
                 (!b->goal_ent || !b->goal_ent->inuse || b->goal_ent->deadflag ||
                  (level.time - b->enemy_seen_time) > (jb_is_bagman() ? 2.6f : (1.8f + b->profile.chase_bias * 5.6f)) ||
                  (!b->enemy && jb_dist2d_brain(bot_ent->s.origin, b->goal_pos) < 116.0f)))
        {
            need_eval = true;
            b->goal_lock_until = 0.0f;
        }
        else if (b->goal_type == JB_GOAL_BM_ESCORT &&
                 (!b->goal_ent || !b->goal_ent->inuse || b->goal_ent->deadflag ||
                  !b->goal_ent->client || b->goal_ent->client->pers.bagcash < 40))
        {
            need_eval = true;
        }
        else if (b->goal_type == JB_GOAL_BM_ANCHOR)
        {
            /* Break anchor hold immediately on safe alarm, low HP, or timer expiry */
            if (bot_ent->health < 50 ||
                ((my_team == 1 || my_team == 2) && jb_nav.safe_raid_time[my_team] > 0.0f &&
                 (level.time - jb_nav.safe_raid_time[my_team]) < 3.0f) ||
                (b->anchor_hold_until > 0.0f && level.time >= b->anchor_hold_until))
            {
                b->anchor_hold_until = 0.0f;
                need_eval = true;
            }
        }
#ifdef JB_MOD_CRASH
        else if (b->goal_type == JB_GOAL_CR_PLANT)
        {
            if (level.bomb_activated || bot_ent->crashType != CRASH_BOMBHOLDER)
                need_eval = true;
        }
        else if (b->goal_type == JB_GOAL_CR_RETRIEVE_BOMB)
        {
            if (!cr_sr.dropped_bomb || level.bomb_activated || bot_ent->crashType == CRASH_BOMBHOLDER)
                need_eval = true;
        }
        else if (b->goal_type == JB_GOAL_CR_DEFUSE || b->goal_type == JB_GOAL_CR_COVER_DEFUSE ||
                 b->goal_type == JB_GOAL_CR_GUARD_BOMB)
        {
            if (!level.bomb_activated)
                need_eval = true;
        }
        else if (b->goal_type == JB_GOAL_CR_HOLD_SITE)
        {
            if (level.bomb_activated || (cr_sr.gametype == VIP_MAP && cr_sr.vip_ent &&
                VectorDistance(bot_ent->s.origin, cr_sr.vip_pos) < 520.0f))
                need_eval = true;
        }
        else if (b->goal_type == JB_GOAL_CR_ESCORT_BOMBER)
        {
            if (level.bomb_activated || cr_sr.dropped_bomb != NULL || bot_ent->crashType == CRASH_BOMBHOLDER)
                need_eval = true;
        }
        else if (b->goal_type == JB_GOAL_CR_VIP_ESCAPE || b->goal_type == JB_GOAL_CR_ESCORT_VIP ||
                 b->goal_type == JB_GOAL_CR_ASSASSINATE_VIP)
        {
            if (!cr_sr.vip_ent)
                need_eval = true;
        }
#endif

        /* Immediate Bagman bag-return interrupt (bypasses next_goal_time!):
         * The instant a bot grabs a dropped raided bag (or holds bagcash while not actively raiding),
         * rush straight back to base unless literally mid-sprint onto another adjacent dropped bag! */
        if (!need_eval && !JB_IsExplorePacifist() && jb_is_bagman() &&
            b->goal_type != JB_GOAL_BM_DEPOSIT && b->goal_type != JB_GOAL_BM_RAID_SAFE &&
            (my_team == 1 || my_team == 2) && jb_nav.has_safe[my_team] &&
            bot_ent->client->pers.bagcash > 0 &&
            !(b->goal_type == JB_GOAL_ITEM && jb_is_dropped_raided_bag(b->goal_ent) &&
              bot_ent->client->pers.bagcash < MAX_BAGCASH_PLAYER - 10 &&
              VectorDistance(bot_ent->s.origin, b->goal_ent->s.origin) < 420.0f) &&
            level.time >= b->bm_urgent_eval_cd)
        {
            b->goal_lock_until = 0.0f;
            b->bm_urgent_eval_cd = level.time + 2.0f;
            need_eval = true;
        }

        /* Immediate Bagman visible dropped-raided-bag recovery interrupt (bypasses goal_lock_until & next_goal_time!):
         * Any bot with bag room that spots a dropped raided bag on the ground immediately breaks off to grab it! */
        if (!need_eval && !JB_IsExplorePacifist() && jb_is_bagman() &&
            bot_ent->client->pers.bagcash < MAX_BAGCASH_PLAYER - 10 &&
            !(b->goal_type == JB_GOAL_BM_DEPOSIT && bot_ent->client->pers.bagcash >= 100) &&
            !(b->goal_type == JB_GOAL_BM_DEPOSIT && bot_ent->client->pers.bagcash > 0 &&
              (my_team == 1 || my_team == 2) && jb_nav.has_safe[my_team] &&
              VectorDistance(bot_ent->s.origin, jb_nav.safe_pos[my_team]) < 300.0f) &&
            !(b->goal_type == JB_GOAL_ITEM && jb_is_dropped_raided_bag(b->goal_ent)) &&
            level.time >= b->bm_urgent_eval_cd)
        {
            int ei;
            float max_bag_d = (bot_ent->client->pers.bagcash == 0) ? 1250.0f : 280.0f;
            int start_e = maxclients ? ((int)maxclients->value + 1) : 1;
            for (ei = start_e; ei < globals.num_edicts; ei++)
            {
                edict_t *be = &g_edicts[ei];
                float bd;
                vec3_t eye, dst;
                trace_t ltr;
                if (!be->inuse || be->currentcash >= 0 || be->solid == SOLID_NOT || (be->svflags & SVF_NOCLIENT))
                    continue;
                if (!jb_is_dropped_raided_bag(be))
                    continue;
                if (JB_NavIsGoalBlacklisted(b, -1, be, be->s.origin))
                    continue;
                bd = VectorDistance(bot_ent->s.origin, be->s.origin);
                if (bd > max_bag_d)
                    continue;
                if (!gi.inPVS(bot_ent->s.origin, be->s.origin))
                    continue;
                VectorCopy(bot_ent->s.origin, eye); eye[2] += bot_ent->viewheight;
                VectorCopy(be->s.origin, dst); dst[2] += 12.0f;
                ltr = gi.trace(eye, vec3_origin, vec3_origin, dst, bot_ent, MASK_SOLID);
                if ((ltr.fraction >= 0.94f || ltr.ent == be) &&
                    !JB_NavLineBlockedByOpaqueWater(eye, dst, bot_ent))
                {
                    if (fabsf(be->s.origin[2] - bot_ent->s.origin[2]) <= 72.0f &&
                        (JB_NavEntInDeepWater(bot_ent) || JB_NavCanWalkDirect(bot_ent, bot_ent->s.origin, be->s.origin)))
                    {
                        b->goal_lock_until = 0.0f;
                        b->bm_urgent_eval_cd = level.time + 2.0f;
                        need_eval = true;
                        break;
                    }
                    else
                    {
                        int bnn = JB_NavFindNearestNode(be->s.origin, 160.0f, true, be);
                        if (bnn >= 0 && !JB_NavIsTaboo(b, bnn) &&
                            (jb_nav.num_nodes < 25 || jb_nav.nodes[bnn].num_edges > 0))
                        {
                            b->goal_lock_until = 0.0f;
                            b->bm_urgent_eval_cd = level.time + 2.0f;
                            need_eval = true;
                            break;
                        }
                    }
                }
            }
        }

        /* Immediate Bagman bag-raider spotted / nearby safe-raid chase interrupt (bypasses goal_lock_until & next_goal_time!):
         * Bots that spot an enemy carrying a raided bag (or hear a nearby safe raid) immediately break off to hunt them! */
        if (!need_eval && !JB_IsExplorePacifist() && jb_is_bagman() &&
            (my_team == 1 || my_team == 2) && bot_ent->health >= 35 &&
            bot_ent->client->pers.bagcash == 0 &&
            !(b->goal_type == JB_GOAL_BM_DEPOSIT && JB_BotTotalCash(bot_ent) >= 60) &&
            !(b->goal_type == JB_GOAL_ITEM && jb_is_dropped_raided_bag(b->goal_ent)) &&
            level.time >= b->bm_urgent_eval_cd)
        {
            qboolean has_real_g = JB_BotHasRealWeapon(bot_ent);
            edict_t *sr = b->seen_raider_ent;
            edict_t *ar = jb_nav.safe_raider[my_team];
            if (sr && sr->inuse && !sr->deadflag && sr->client &&
                sr->client->pers.team == enemy_team && sr->client->pers.bagcash > 0 &&
                b->seen_raider_time > 0.0f && (level.time - b->seen_raider_time) < 1.5f &&
                !(b->goal_type == JB_GOAL_BM_INTERCEPT && b->goal_ent == sr))
            {
                float rd = VectorDistance(bot_ent->s.origin, sr->s.origin);
                if ((has_real_g && rd <= 1800.0f) || (!has_real_g && rd <= 520.0f))
                {
                    b->goal_lock_until = 0.0f;
                    b->bm_urgent_eval_cd = level.time + 2.0f;
                    need_eval = true;
                }
            }
            else if (has_real_g && ar && ar->inuse && !ar->deadflag && ar->client &&
                     ar->client->pers.team == enemy_team && ar->client->pers.bagcash > 0 &&
                     !(b->goal_type == JB_GOAL_BM_DEPOSIT && JB_BotTotalCash(bot_ent) >= 35) &&
                     jb_nav.safe_raid_time[my_team] > 0.0f &&
                     (level.time - jb_nav.safe_raid_time[my_team]) < 10.0f &&
                     !(b->goal_type == JB_GOAL_BM_INTERCEPT && b->goal_ent == ar) &&
                     VectorDistance(bot_ent->s.origin, ar->s.origin) <= 1100.0f)
            {
                b->goal_lock_until = 0.0f;
                b->bm_urgent_eval_cd = level.time + 2.0f;
                need_eval = true;
            }
        }

        /* Urgent Bagman cash-banking interrupt:
         * - Immediate on full cap (cur>=140 / bag>=190) or stolen bagcash when not topping off on enemy safe
         * - Mid-goal interrupt ONLY for high cash (>= greedy $50..$90) or wounded threshold carriers (<50 HP)
         *   after >=4.0s goal age; normal $25..$50 carriers finish their current nearby goal first so there
         *   are ZERO mid-corridor 180-deg U-turn snaps or goal-switch spikes on small maps (team_jf/team_stack)! */
        if (!need_eval && !JB_IsExplorePacifist() && jb_is_bagman() && b->goal_type != JB_GOAL_BM_DEPOSIT &&
            level.time >= b->next_goal_time && (my_team == 1 || my_team == 2) &&
            jb_nav.has_safe[my_team])
        {
            int c_cur = bot_ent->client->pers.currentcash;
            int c_bag = bot_ent->client->pers.bagcash;
            int c_tot = c_cur + c_bag;
            if (c_bag >= MAX_BAGCASH_PLAYER - 10 ||
                c_cur >= MAX_CASH_PLAYER - 10 ||
                (c_bag > 0 && b->goal_type != JB_GOAL_BM_RAID_SAFE))
            {
                need_eval = true;
            }
            else if (c_tot > 0 && (level.time - b->goal_start_time) >= (jb_map_has_special_safe() ? 3.5f : 4.5f) &&
                     !(b->goal_type == JB_GOAL_BM_RAID_SAFE &&
                       VectorDistance(bot_ent->s.origin, b->goal_pos) < 160.0f &&
                       team_cash[enemy_team] >= 20 && bot_ent->health >= 50))
            {
                qboolean sp_safe = jb_map_has_special_safe();
                qboolean sp_wake_ok = false;
                float thr = (b->profile.bm_deposit_threshold > 0.0f) ? b->profile.bm_deposit_threshold : 40.0f;
                float grd = (b->profile.bm_deposit_greedy > 0.0f) ? b->profile.bm_deposit_greedy : 65.0f;
                float eff = (float)c_cur + (float)c_bag * 1.45f;

                if (thr < 25.0f) thr = 25.0f;
                if (thr > 60.0f) thr = 60.0f;
                if (grd < thr + 20.0f) grd = thr + 20.0f;
                if (grd > 105.0f) grd = 105.0f;

                if (sp_safe && (c_tot >= 20 || (c_tot >= 10 && team_cash[my_team] == 0)))
                {
                    int dep_mates = 0, mi;
                    if (!jb_map_has_shootable_crusher() && c_bag == 0 && (float)c_cur < thr)
                    {
                        for (mi = 0; mi < (int)maxclients->value; mi++)
                        {
                            edict_t *tm = g_edicts + 1 + mi;
                            jb_bot_t *tb;
                            if (tm == bot_ent || !tm->inuse || !tm->client || tm->deadflag ||
                                tm->client->pers.team != my_team)
                                continue;
                            tb = JB_GetBot(tm);
                            if (tb && tb->goal_type == JB_GOAL_BM_DEPOSIT)
                                dep_mates++;
                        }
                    }
                    if (dep_mates < 2)
                        sp_wake_ok = true;
                }

                if (sp_wake_ok ||
                    (eff >= grd && VectorDistance(bot_ent->s.origin, b->goal_pos) > 280.0f) ||
                    (eff >= thr && bot_ent->health < 50))
                {
                    need_eval = true;
                }
            }
        }

        /* Urgent critical-HP survival interrupt (<32 HP -> ONLY interrupt when a live reachable health pack exists
         * and we've held our current objective >=4.5s so we never churn goals!) */
        if (!need_eval && !JB_IsExplorePacifist() && bot_ent->health < 32 && level.time >= b->next_goal_time &&
            (level.time - b->goal_start_time) >= 4.5f &&
            b->goal_type != JB_GOAL_BM_DEPOSIT &&
            !(b->goal_type == JB_GOAL_ITEM && b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items &&
              jb_nav.items[b->goal_item_idx].kind == JB_ITEM_HEALTH))
        {
            int hi;
            for (hi = 0; hi < jb_nav.num_items; hi++)
            {
                jb_known_item_t *hit = &jb_nav.items[hi];
                if (hit->kind == JB_ITEM_HEALTH && hit->discovered && hit->available &&
                    hit->ent && hit->ent->inuse && hit->ent->solid != SOLID_NOT &&
                    !(hit->ent->svflags & SVF_NOCLIENT) &&
                    !JB_NavIsGoalBlacklisted(b, hi, hit->ent, hit->origin) &&
                    VectorDistance(bot_ent->s.origin, hit->origin) < 900.0f &&
                    jb_goal_reachability_mult(bot_ent, b, hit->origin, hit->ent, hit->nearest_node) > 0.0f)
                {
                    need_eval = true;
                    break;
                }
            }
        }

        /* Immediate unarmed weapon-grab interrupt: NEVER wait 5s while holding only a Pistol/Pipe!
         * Scans BOTH map weapon spawns AND nearby dropped primary weapons so bots immediately
         * break off Pistol skirmishes to grab a real gun right next to them. */
        if (!need_eval && !JB_IsExplorePacifist() && !JB_MOD_IS_CRASH() && !JB_BotHasRealWeapon(bot_ent) &&
            (level.time - b->goal_start_time) >= 0.65f &&
            !(b->goal_type == JB_GOAL_BM_DEPOSIT && JB_BotTotalCash(bot_ent) >= 100 &&
              VectorDistance(bot_ent->s.origin, b->goal_pos) < 420.0f) &&
            !JB_BotGoalIsRealWeapon(b))
        {
            int wi;
            for (wi = 0; wi < jb_nav.num_items; wi++)
            {
                jb_known_item_t *it = &jb_nav.items[wi];
                float wd;
                if ((it->kind == JB_ITEM_HMG || (it->kind == JB_ITEM_WEAPON &&
                     it->weapon_slot != JB_W_PISTOL && it->weapon_slot != JB_W_PIPE)) &&
                    it->ent && it->ent->inuse && it->ent->solid != SOLID_NOT &&
                    !(it->ent->svflags & SVF_NOCLIENT) &&
                    !JB_NavIsGoalBlacklisted(b, wi, it->ent, it->origin) &&
                    (it->nearest_node < 0 || !JB_NavIsTaboo(b, it->nearest_node)) &&
                    fabsf(it->origin[2] - bot_ent->s.origin[2]) <= 96.0f &&
                    (wd = VectorDistance(bot_ent->s.origin, it->origin)) < 680.0f)
                {
                    if (it->discovered && wd < 460.0f &&
                        jb_goal_reachability_mult(bot_ent, b, it->origin, it->ent, it->nearest_node) > 0.0f)
                    {
                        need_eval = true;
                        break;
                    }
                    else if (gi.inPVS(bot_ent->s.origin, it->origin))
                    {
                        vec3_t eye, dst;
                        trace_t ltr;
                        VectorCopy(bot_ent->s.origin, eye); eye[2] += bot_ent->viewheight;
                        VectorCopy(it->origin, dst); dst[2] += 12.0f;
                        ltr = gi.trace(eye, vec3_origin, vec3_origin, dst, bot_ent, MASK_SOLID);
                        if ((ltr.fraction >= 0.94f || ltr.ent == it->ent) &&
                            !JB_NavLineBlockedByOpaqueWater(eye, dst, bot_ent))
                        {
                            it->discovered = 1;
                            it->available = 1;
                            need_eval = true;
                            break;
                        }
                    }
                }
            }
            /* Also check nearby dropped primary weapons on the floor! */
            if (!need_eval)
            {
                int ei;
                for (ei = (maxclients ? (int)maxclients->value + 1 : 1); ei < globals.num_edicts; ei++)
                {
                    edict_t *we = &g_edicts[ei];
                    if (!we->inuse || !we->classname || we->solid == SOLID_NOT || (we->svflags & SVF_NOCLIENT))
                        continue;
                    if (!(we->spawnflags & (DROPPED_ITEM | DROPPED_PLAYER_ITEM)))
                        continue;
                    if (strncmp(we->classname, "weapon_", 7) != 0 ||
                        !strcmp(we->classname, "weapon_pistol") || !strcmp(we->classname, "weapon_crowbar"))
                        continue;
                    if (JB_NavIsGoalBlacklisted(b, -1, we, we->s.origin))
                        continue;
                    if (fabsf(we->s.origin[2] - bot_ent->s.origin[2]) <= 80.0f &&
                        VectorDistance(bot_ent->s.origin, we->s.origin) < 620.0f &&
                        gi.inPVS(bot_ent->s.origin, we->s.origin))
                    {
                        vec3_t eye, dst;
                        trace_t ltr;
                        VectorCopy(bot_ent->s.origin, eye); eye[2] += bot_ent->viewheight;
                        VectorCopy(we->s.origin, dst); dst[2] += 12.0f;
                        ltr = gi.trace(eye, vec3_origin, vec3_origin, dst, bot_ent, MASK_SOLID);
                        if ((ltr.fraction >= 0.94f || ltr.ent == we) &&
                            !JB_NavLineBlockedByOpaqueWater(eye, dst, bot_ent))
                        {
                            need_eval = true;
                            break;
                        }
                    }
                }
            }
        }

        /* Normal commitment lock expiry: ONLY re-evaluate once lock expires (stops 30/min goal thrashing!) */
        if (!need_eval && level.time >= b->goal_lock_until && level.time >= b->next_goal_time)
            need_eval = true;

        if (need_eval)
        {
#ifdef JB_MOD_CRASH
            int prev_g = b->goal_type;
            if (!JB_IsExplorePacifist() && JB_CrashSelectGoal(bot_ent, b, &cr_sr))
            {
                if (b->goal_start_time > 0.0f && b->goal_type != prev_g)
                    b->goal_switches++;
                b->goal_start_time = level.time;
                b->next_path_time = 0.0f;
                b->next_goal_time = level.time + 1.40f + random() * 0.35f;
            }
            else
            {
                jb_pick_pathable_goal(bot_ent, b);
                b->next_goal_time = level.time + (JB_IsExplorePacifist() ? 0.85f : (2.50f + random() * 0.50f));
            }
#else
            jb_pick_pathable_goal(bot_ent, b);
            b->next_goal_time = level.time + (JB_IsExplorePacifist() ? 0.85f : (5.30f + random() * 0.60f));
#endif
        }
    }

    /* Keep live moving targets updated */
    if (b->goal_type == JB_GOAL_BM_INTERCEPT && b->goal_ent && b->goal_ent->inuse && !b->goal_ent->deadflag)
    {
        int mt = bot_ent->client ? bot_ent->client->pers.team : 0;
        int et = (mt == 1) ? 2 : ((mt == 2) ? 1 : 0);
        qboolean fresh_sight = (b->seen_raider_ent == b->goal_ent &&
                                b->seen_raider_time > 0.0f && (level.time - b->seen_raider_time) < 5.5f) ? true : false;
        qboolean fresh_alarm = ((mt == 1 || mt == 2) &&
                                jb_nav.safe_raider[mt] == b->goal_ent &&
                                jb_nav.safe_raid_time[mt] > 0.0f &&
                                (level.time - jb_nav.safe_raid_time[mt]) < 16.0f) ? true : false;
        if (fresh_sight || fresh_alarm)
        {
            VectorCopy(b->goal_ent->s.origin, b->goal_pos);
        }
        else if (b->seen_raider_ent == b->goal_ent)
        {
            if (VectorDistance(bot_ent->s.origin, b->seen_raider_pos) > 140.0f)
                VectorCopy(b->seen_raider_pos, b->goal_pos);
            else if ((et == 1 || et == 2) && jb_nav.has_safe[et])
                VectorCopy(jb_nav.safe_pos[et], b->goal_pos);
        }
    }
    else if (b->goal_type == JB_GOAL_HUNT && b->enemy && b->enemy->inuse && !b->enemy->deadflag)
        VectorCopy(b->enemy_last_pos, b->goal_pos);
    else if (b->goal_type == JB_GOAL_BM_ESCORT && b->goal_ent && b->goal_ent->inuse && !b->goal_ent->deadflag &&
             bot_ent->client && (bot_ent->client->pers.team == 1 || bot_ent->client->pers.team == 2) &&
             jb_nav.has_safe[bot_ent->client->pers.team])
    {
        vec3_t to_h, right_h, scr;
        VectorSubtract(jb_nav.safe_pos[bot_ent->client->pers.team], b->goal_ent->s.origin, to_h);
        to_h[2] = 0.0f;
        if (VectorLength(to_h) > 16.0f)
        {
            VectorNormalize(to_h);
            VectorSet(right_h, to_h[1], -to_h[0], 0.0f);
            VectorMA(b->goal_ent->s.origin, 230.0f, to_h, scr);
            VectorMA(scr, (b->strafe_dir >= 0.0f ? 105.0f : -105.0f), right_h, scr);
            scr[2] = b->goal_ent->s.origin[2];
            VectorCopy(scr, b->goal_pos);
        }
    }

    /* Generalized switch-gate override (e.g. dukeburger kitchen force-field button!) */
    if (JB_BehavEnabled(JB_BEHAV_DOORS) && b->gate_idx >= 0 && b->gate_idx < jb_nav.num_switch_gates)
    {
        jb_switch_gate_t *sg = &jb_nav.switch_gates[b->gate_idx];
        if (!sg->blocker || !sg->blocker->inuse || sg->blocker->solid == SOLID_NOT ||
            !sg->opener || !sg->opener->inuse || level.time >= b->gate_hold_until)
        {
            b->gate_idx = -1;
        }
        else
        {
            VectorCopy(sg->opener_center, nav_goal_pos);
            nav_goal_ent = sg->opener;
            nav_overridden = true;
            if (sg->is_button && VectorDistance(bot_ent->s.origin, sg->opener_center) < 168.0f &&
                level.time >= b->next_activate_time)
            {
                if (sg->shootable)
                {
                    b->breakable_target = sg->opener;
                    VectorCopy(sg->opener_center, b->breakable_pos);
                    b->breakable_until = level.time + 1.0f;
                }
                else
                {
                    b->activate_target = sg->opener;
                    VectorCopy(sg->opener_center, b->activate_pos);
                    b->activate_until = level.time + 1.1f;
                }
            }
        }
    }

    /* Phase 2: Resolve interactive nav destination (vault exit trigger/btn -> closed safe opener btn -> jump pad)
     * without changing b->goal_type (zero spurious goal_switches!) */
    VectorCopy(b->goal_pos, nav_goal_pos);
    nav_goal_ent = b->goal_ent;
#ifdef JB_MOD_CRASH
    /* Keep moving Crash targets (VIP / bomber / planted or dropped bomb) live, resolve enclosed
     * vehicle/helicopter/booth site entry portals live, and honor trigger_unlock overrides */
    if (b->goal_type == JB_GOAL_CR_RETRIEVE_BOMB && cr_sr.dropped_bomb)
        VectorCopy(cr_sr.dropped_bomb->s.origin, nav_goal_pos);
    else if (b->goal_type == JB_GOAL_CR_DEFUSE && cr_sr.planted_bomb)
        VectorCopy(cr_sr.bomb_pos, nav_goal_pos);
    else if (b->goal_type == JB_GOAL_CR_VIP_ESCAPE && b->goal_ent)
    {
        int vz;
        for (vz = 0; vz < jb_nav.num_cr_vip_zones; vz++)
        {
            if (jb_nav.cr_vip_zones[vz].ent == b->goal_ent)
            {
                int portal_node = -1;
                if (JB_CrashResolveSiteTarget(bot_ent, &jb_nav.cr_vip_zones[vz], nav_goal_pos, &portal_node, NULL) &&
                    portal_node < 0 && jb_nav.cr_vip_zones[vz].enclosed)
                {
                    /* Aligned right in front of open doorway/back -> step/jump straight in without A* detour! */
                    b->path_len = 0;
                    b->path_idx = 0;
                }
                break;
            }
        }
    }
    else if (b->goal_type == JB_GOAL_CR_PLANT &&
             b->cr_target_site >= 0 && b->cr_target_site < jb_nav.num_cr_bomb_sites)
    {
        int portal_node = -1;
        if (JB_CrashResolveSiteTarget(bot_ent, &jb_nav.cr_bomb_sites[b->cr_target_site], nav_goal_pos, &portal_node, NULL) &&
            portal_node < 0 && jb_nav.cr_bomb_sites[b->cr_target_site].enclosed)
        {
            b->path_len = 0;
            b->path_idx = 0;
        }
    }
    else if ((b->goal_type == JB_GOAL_CR_ESCORT_VIP || b->goal_type == JB_GOAL_CR_ASSASSINATE_VIP) &&
             cr_sr.vip_ent && JB_ModIsPlayerAlive(cr_sr.vip_ent))
    {
        if (b->goal_type == JB_GOAL_CR_ASSASSINATE_VIP)
            VectorCopy(cr_sr.vip_pos, nav_goal_pos);
    }
    if (level.time < b->cr_unlock_until)
    {
        if (VectorDistance(bot_ent->s.origin, b->cr_unlock_pos) < 42.0f)
        {
            b->cr_unlock_until = 0.0f;
            b->next_path_time = 0.0f;
        }
        else
        {
            VectorCopy(b->cr_unlock_pos, nav_goal_pos);
            nav_goal_ent = NULL;
            nav_overridden = true;
        }
    }
#endif
    {
        int si;
        /* A. Trapped inside a closed vault trying to leave (e.g. team_rival safe2 inside btn, team_towers exit trigger) */
        for (si = 0; si < jb_nav.num_safes; si++)
        {
            qboolean needs_sw = false;
            if (JB_NavIsInsideSafeVault(bot_ent->s.origin, si) &&
                JB_NavIsSafeBlocked(si, &needs_sw) && needs_sw &&
                VectorDistance(b->goal_pos, jb_nav.safes[si].origin) > 260.0f)
            {
                int oi = JB_NavFindSafeOpener(bot_ent->s.origin, si, true, false);
                if (oi >= 0)
                {
                    edict_t *oe = jb_nav.safes[si].openers[oi].ent;
                    VectorCopy(jb_nav.safes[si].openers[oi].center, nav_goal_pos);
                    nav_goal_ent = oe;
                    nav_overridden = true;
                    if (b->switch_safe_idx != si || b->switch_opener_idx != oi)
                    {
                        b->switch_safe_idx = si;
                        b->switch_opener_idx = oi;
                        b->next_path_time = 0.0f;
                    }
                    if (jb_nav.safes[si].openers[oi].is_button &&
                        VectorDistance(bot_ent->s.origin, nav_goal_pos) < 168.0f &&
                        level.time >= b->next_activate_time)
                    {
                        vec3_t eye;
                        trace_t tr;
                        VectorCopy(bot_ent->s.origin, eye);
                        eye[2] += (bot_ent->viewheight > 4) ? (float)bot_ent->viewheight : 22.0f;
                        tr = gi.trace(eye, vec3_origin, vec3_origin, nav_goal_pos, bot_ent, MASK_SOLID);
                        if (tr.ent == oe || tr.fraction >= 0.94f)
                        {
                            b->activate_target = oe;
                            VectorCopy(nav_goal_pos, b->activate_pos);
                            b->activate_until = level.time + 1.10f;
                        }
                    }
                    break;
                }
            }
        }

        /* B. Entering a safe whose door is currently blocking */
        if (!nav_overridden && (b->goal_type == JB_GOAL_BM_DEPOSIT || b->goal_type == JB_GOAL_BM_RAID_SAFE))
        {
            si = JB_NavFindSafeIndex(b->goal_ent, b->goal_pos, 0);
            if (si >= 0)
            {
                qboolean needs_sw = false;
                if (JB_NavIsSafeBlocked(si, &needs_sw))
                {
                    if (needs_sw && !JB_NavIsInsideSafeVault(bot_ent->s.origin, si) &&
                        level.time >= b->switch_hold_until)
                    {
                        /* Closed-by-default stock vault (team_rival/towers/sr/pv/rc) -> press outside opener button! */
                        int oi = JB_NavFindSafeOpener(bot_ent->s.origin, si, false, false);
                        if (oi >= 0)
                        {
                            edict_t *oe = jb_nav.safes[si].openers[oi].ent;
                            /* If a teammate already pressed this vault button (active/waiting cycle),
                             * wait calmly if already near the opening vault door instead of ramming it,
                             * or head straight toward the vault without crowding the button booth! */
                            if (jb_nav.safes[si].openers[oi].is_button && oe && oe->moveinfo.state != STATE_BOTTOM)
                            {
                                b->switch_safe_idx = -1;
                                b->switch_opener_idx = -1;
                                if (VectorDistance(bot_ent->s.origin, jb_nav.safes[si].origin) < 220.0f)
                                    holding_for_crusher = true;
                                else
                                    b->switch_hold_until = level.time + 5.0f;
                                b->next_path_time = 0.0f;
                            }
                            else
                            {
                            VectorCopy(jb_nav.safes[si].openers[oi].center, nav_goal_pos);
                            nav_goal_ent = oe;
                            nav_overridden = true;
                            if (b->switch_safe_idx != si || b->switch_opener_idx != oi)
                            {
                                b->switch_safe_idx = si;
                                b->switch_opener_idx = oi;
                                b->next_path_time = 0.0f;
                            }
                            if (jb_nav.safes[si].openers[oi].is_button &&
                                VectorDistance(bot_ent->s.origin, nav_goal_pos) < 168.0f &&
                                level.time >= b->next_activate_time)
                            {
                                vec3_t eye;
                                trace_t tr;
                                qboolean strict_los = (oe->target && Q_stricmp(oe->target, "safe2") == 0) ? true : false;
                                VectorCopy(bot_ent->s.origin, eye);
                                eye[2] += (bot_ent->viewheight > 4) ? (float)bot_ent->viewheight : 22.0f;
                                tr = gi.trace(eye, vec3_origin, vec3_origin, nav_goal_pos, bot_ent, MASK_SOLID);
                                /* Allow thin indicator covers (e.g. team_pv 4u func_door *64/*62 in front of *63/*61) */
                                if (tr.ent == oe || (!strict_los &&
                                    (tr.fraction >= 0.92f || VectorDistance(tr.endpos, nav_goal_pos) <= 18.0f)))
                                {
                                    b->activate_target = oe;
                                    VectorCopy(nav_goal_pos, b->activate_pos);
                                    b->activate_until = level.time + 1.10f;
                                }
                            }
                            }
                        }
                    }
                    else if (!needs_sw)
                    {
                        /* Open-by-default crusher (team_embm_b10) temporarily slammed shut -> wait safely outside! */
                        if (VectorDistance(bot_ent->s.origin, jb_nav.safes[si].origin) < 220.0f)
                            holding_for_crusher = true;
                    }
                }
                else if (b->switch_safe_idx == si)
                {
                    /* Door is now OPEN -> clear switch override and rush straight into the safe! */
                    b->switch_safe_idx = -1;
                    b->switch_opener_idx = -1;
                    b->next_path_time = 0.0f;
                }
            }
        }

        /* C. Upward trigger_push jump pads (team_embm_b10 bag pads, team_chillb3, team_deathpit_2024, terra_firma).
         *    If A* ALREADY has an active route using an elevator/teleporter/pad (JB_EDGE_TELEPORT),
         *    NEVER let a closer side pad hijack the bot off its elevator -> pad -> safe chain! */
        if (!nav_overridden && !holding_for_crusher && jb_nav.num_push_pads > 0 &&
            bot_ent->groundentity && nav_goal_pos[2] > bot_ent->s.origin[2] + 96.0f &&
            (level.time - b->push_pad_time) > 1.5f)
        {
            qboolean path_has_vertical_link = false;
            /* Protect elevator/pad A* chains ONLY on cash/safe goals (so team_embm_b10 Defenders & Slayers
             * chasing elevated weapons/overwatch balconies still freely take side jump pads!) */
            if ((b->goal_type == JB_GOAL_BM_CASH_DROP || b->goal_type == JB_GOAL_BM_DEPOSIT ||
                 b->goal_type == JB_GOAL_BM_RAID_SAFE) &&
                jb_nav.nodes && b->path_len > 0 && b->path_idx < b->path_len)
            {
                int pk;
                int prev_n = b->cur_node;
                for (pk = b->path_idx; pk < b->path_len; pk++)
                {
                    int cur_n = b->path[pk];
                    byte mt = JB_EDGE_WALK;
                    if (prev_n >= 0 && cur_n >= 0 && JB_NavGetEdgeInfo(prev_n, cur_n, &mt, NULL, NULL) &&
                        mt == JB_EDGE_TELEPORT)
                    {
                        path_has_vertical_link = true;
                        break;
                    }
                    prev_n = cur_n;
                }
            }
            if (!path_has_vertical_link)
            {
                qboolean want_pad = (b->path_len == 0 || b->path_idx >= b->path_len) ||
                                    (b->goal_type == JB_GOAL_BM_DEPOSIT || b->goal_type == JB_GOAL_BM_RAID_SAFE);
                if (want_pad)
                {
                    float pad_range = (b->goal_type == JB_GOAL_BM_DEPOSIT || b->goal_type == JB_GOAL_BM_RAID_SAFE ||
                                       b->path_len == 0 || b->path_idx >= b->path_len) ? 760.0f : 440.0f;
                    int pi = JB_NavFindJumpPadForGoal(bot_ent->s.origin, nav_goal_pos, pad_range);
                    if (pi >= 0)
                    {
                        VectorCopy(jb_nav.push_pads[pi].center, nav_goal_pos);
                        nav_goal_ent = jb_nav.push_pads[pi].ent;
                        nav_overridden = true;
                    }
                }
            }
        }
        /* D. Demo-verified Opaque-Water Sneaky Escape (team_combat: 100% of human water dips occurred under
         *    enemy threat/fire — wounded, taking burst dmg, or carrying stolen cash/bag — diving wl=3 below
         *    opaque water for 1.1..4.6s to break enemy LOS and exiting onto a dry bank toward safety!). */
        if (b->water_escape_active)
        {
            if (b->water_escape_phase == JB_WESC_ENTERING)
            {
                if (bot_ent->waterlevel >= 2)
                {
                    b->water_escape_phase = JB_WESC_SUBMERGED;
                    b->water_escape_until = level.time + 3.1f;
                }
                else if (level.time - b->water_escape_start > 1.8f)
                {
                    b->water_escape_active = false;
                    b->water_escape_phase = JB_WESC_NONE;
                    b->water_escape_cooldown = level.time + 8.0f;
                    b->water_exit_idx = -1;
                    b->next_path_time = 0.0f;
                }
            }
            else if (b->water_escape_phase == JB_WESC_SUBMERGED)
            {
                if (bot_ent->waterlevel == 0 && bot_ent->groundentity)
                {
                    b->water_escape_active = false;
                    b->water_escape_phase = JB_WESC_NONE;
                    b->water_escape_cooldown = level.time + 14.0f;
                    b->water_exit_idx = -1;
                    b->next_path_time = 0.0f;
                }
                else if (jb_dist2d_brain(bot_ent->s.origin, b->water_escape_exit) < 96.0f ||
                         level.time >= b->water_escape_until ||
                         (bot_ent->air_finished > 0.0f && bot_ent->air_finished < level.time + 4.5f))
                {
                    b->water_escape_phase = JB_WESC_EXITING;
                    b->water_exit_idx = b->water_escape_exit_idx;
                    b->water_exit_lock_until = level.time + 3.2f;
                    b->water_exit_start_time = level.time;
                    b->water_exit_start_z = bot_ent->s.origin[2];
                }
            }
            else if (b->water_escape_phase == JB_WESC_EXITING)
            {
                if ((bot_ent->waterlevel == 0 && bot_ent->groundentity) ||
                    level.time > b->water_escape_until + 3.0f)
                {
                    b->water_escape_active = false;
                    b->water_escape_phase = JB_WESC_NONE;
                    b->water_escape_cooldown = level.time + 14.0f;
                    b->water_exit_idx = -1;
                    b->next_path_time = 0.0f;
                }
                else if (b->water_exit_idx < 0 || b->water_exit_idx >= jb_nav.num_water_exits ||
                         level.time < b->water_exit_taboo_until[b->water_exit_idx])
                {
                    int nex = JB_NavPickBestWaterExit(bot_ent, b, b->goal_pos, false);
                    b->water_exit_idx = nex;
                    b->water_escape_exit_idx = nex;
                    if (nex >= 0)
                    {
                        VectorCopy(jb_nav.water_exits[nex].dry_pos, b->water_escape_exit);
                        b->water_exit_lock_until = level.time + 3.0f;
                        b->water_exit_start_time = level.time;
                        b->water_exit_start_z = bot_ent->s.origin[2];
                    }
                }
            }

            if (b->water_escape_active)
            {
                if (b->water_escape_phase == JB_WESC_ENTERING)
                    VectorCopy(b->water_escape_entry, nav_goal_pos);
                else if (b->water_escape_phase == JB_WESC_EXITING &&
                         b->water_exit_idx >= 0 && b->water_exit_idx < jb_nav.num_water_exits)
                    VectorCopy(jb_nav.water_exits[b->water_exit_idx].dry_pos, nav_goal_pos);
                else
                    VectorCopy(b->water_escape_exit, nav_goal_pos);
                nav_goal_ent = NULL;
                nav_overridden = true;
            }
        }
        else if (!nav_overridden && jb_nav.has_opaque_water && jb_nav.num_water_exits > 0 &&
                 level.time >= b->water_escape_cooldown && bot_ent->waterlevel <= 1)
        {
            qboolean recently_hurt = (b->last_hurt_time > 0.0f && (level.time - b->last_hurt_time) < 2.2f) ? true : false;
            float edist = (b->enemy && b->enemy->inuse && !b->enemy->deadflag)
                ? VectorDistance(bot_ent->s.origin, b->enemy->s.origin) : 9999.0f;
            qboolean active_threat = (recently_hurt || (b->enemy && b->enemy_lost_time <= 0.0f && edist < 900.0f)) ? true : false;

            if (active_threat)
            {
                qboolean carrying_loot = (bot_ent->client &&
                    (bot_ent->client->pers.bagcash > 0 || JB_BotTotalCash(bot_ent) >= 60)) ? true : false;
                qboolean wounded_or_burst = (bot_ent->health <= 58 ||
                    (b->burst_dmg_accum >= 30.0f && bot_ent->health <= 75)) ? true : false;
                qboolean underarmed_hit = (!JB_BotHasRealWeapon(bot_ent) && recently_hurt) ? true : false;
                qboolean carrier_evade = (carrying_loot &&
                    (recently_hurt || bot_ent->health <= 80 ||
                     (b->enemy && b->enemy_lost_time <= 0.0f && edist < 650.0f))) ? true : false;

                if (wounded_or_burst || carrier_evade || underarmed_hit)
                {
                    vec3_t threat_p, dest_h;
                    int my_tm = bot_ent->client ? bot_ent->client->pers.team : 0;
                    if (b->enemy && b->enemy->inuse && !b->enemy->deadflag)
                        VectorCopy(b->enemy->s.origin, threat_p);
                    else if (b->last_attacker && b->last_attacker->inuse && recently_hurt)
                        VectorCopy(b->last_attacker->s.origin, threat_p);
                    else
                        VectorCopy(b->threat_pos, threat_p);

                    if (carrying_loot && jb_is_bagman() && (my_tm == 1 || my_tm == 2) && jb_nav.has_safe[my_tm])
                        VectorCopy(jb_nav.safe_pos[my_tm], dest_h);
                    else
                        VectorCopy(b->goal_pos, dest_h);

                    if (JB_NavTryPlanOpaqueWaterEscape(bot_ent, b, threat_p, dest_h))
                    {
                        if (b->water_escape_phase == JB_WESC_ENTERING)
                            VectorCopy(b->water_escape_entry, nav_goal_pos);
                        else
                            VectorCopy(b->water_escape_exit, nav_goal_pos);
                        nav_goal_ent = NULL;
                        nav_overridden = true;
                        b->next_path_time = 0.0f;
                    }
                    else
                    {
                        b->water_escape_cooldown = level.time + 0.45f;
                    }
                }
            }
        }
    }

    /* 4. A* Path Planning, Multi-Hop String-Pulling & Waypoint Advancement (strict same-floor LOS!) */

    if (level.time >= b->next_path_time && !b->air_jumping && b->trick_phase == JB_TPHASE_NONE)
    {
        int goal_node = -1;
        if (nav_overridden && b->switch_safe_idx >= 0 && b->switch_safe_idx < jb_nav.num_safes &&
            b->switch_opener_idx >= 0 && b->switch_opener_idx < jb_nav.safes[b->switch_safe_idx].num_openers &&
            jb_nav.safes[b->switch_safe_idx].openers[b->switch_opener_idx].nearest_node >= 0)
        {
            goal_node = jb_nav.safes[b->switch_safe_idx].openers[b->switch_opener_idx].nearest_node;
        }
        else if (!nav_overridden && b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items &&
                 jb_nav.items[b->goal_item_idx].nearest_node >= 0)
        {
            goal_node = jb_nav.items[b->goal_item_idx].nearest_node;
        }
#ifdef JB_MOD_CRASH
        else if (!nav_overridden && b->goal_type == JB_GOAL_CR_VIP_ESCAPE && b->goal_ent)
        {
            int vz;
            qboolean direct_portal_entry = false;
            for (vz = 0; vz < jb_nav.num_cr_vip_zones; vz++)
            {
                if (jb_nav.cr_vip_zones[vz].ent == b->goal_ent)
                {
                    int pnode = -1;
                    if (jb_nav.cr_vip_zones[vz].enclosed)
                    {
                        JB_CrashResolveSiteTarget(bot_ent, &jb_nav.cr_vip_zones[vz], nav_goal_pos, &pnode, NULL);
                        if (pnode < 0)
                            direct_portal_entry = true;
                        else
                            goal_node = pnode;
                    }
                    else if (jb_nav.cr_vip_zones[vz].node >= 0)
                    {
                        goal_node = jb_nav.cr_vip_zones[vz].node;
                    }
                    break;
                }
            }
            if (!direct_portal_entry && goal_node < 0)
                goal_node = JB_NavFindNearestNode(nav_goal_pos, 320.0f, true, nav_goal_ent);
        }
        else if (!nav_overridden && b->goal_type == JB_GOAL_CR_PLANT &&
                 b->cr_target_site >= 0 && b->cr_target_site < jb_nav.num_cr_bomb_sites)
        {
            jb_cr_site_t *bs = &jb_nav.cr_bomb_sites[b->cr_target_site];
            if (bs->enclosed)
            {
                int pnode = -1;
                JB_CrashResolveSiteTarget(bot_ent, bs, nav_goal_pos, &pnode, NULL);
                if (pnode >= 0)
                    goal_node = pnode;
            }
            else if (bs->node >= 0)
            {
                goal_node = bs->node;
            }
        }
#endif
        else
        {
            goal_node = JB_NavFindNearestNode(nav_goal_pos, 320.0f, true, nav_goal_ent);
            if (goal_node < 0)
                goal_node = JB_NavFindNearestNode(nav_goal_pos, 160.0f, false, NULL);
        }

        /* Keep an already-committed static path while making clean forward progress toward the SAME goal_node!
         * Eliminates mid-stride A* lane-flipping / 180-deg backtracks on parallel lanes & stair landings
         * (fixes team_jf Loop A z=216 bounce & Loop B z=24 East/West lane zigzag)! */
        if (b->path_len > 0 && b->path_idx < b->path_len &&
            !JB_NavEntInDeepWater(bot_ent) &&
            b->goal_type != JB_GOAL_BM_INTERCEPT && b->goal_type != JB_GOAL_HUNT &&
            goal_node >= 0 && b->path[b->path_len - 1] == goal_node &&
            b->path[b->path_idx] >= 0 && b->path[b->path_idx] < jb_nav.num_nodes &&
            !JB_NavIsTaboo(b, b->path[b->path_idx]) &&
            b->escape_until <= level.time &&
            (level.time - b->path_progress_time) < 2.2f &&
            VectorDistance(bot_ent->s.origin, jb_nav.nodes[b->path[b->path_idx]].origin) < 520.0f)
        {
            /* Keep committed path intact until completed, invalidated, or stalled! */
        }
        else if (b->cur_node >= 0 && goal_node >= 0 && b->cur_node != goal_node)
        {
            int prev_target_wp = (b->path_len > 0 && b->path_idx < b->path_len) ? b->path[b->path_idx] : -1;
            int prev_end_wp = (b->path_len > 0) ? b->path[b->path_len - 1] : -1;
            b->path_len = JB_NavFindPath(b, b->cur_node, goal_node, b->path, JB_MAX_PATH);
            if (b->path_len > 1)
                b->path_len = JB_NavSmoothPath(bot_ent, b->path, b->path_len);
            b->path_idx = 0;
            b->last_path_idx = 0;
            if (b->goal_type != JB_GOAL_BM_INTERCEPT || b->path_progress_time <= 0.0f ||
                prev_end_wp != goal_node ||
                (b->path_len > 0 && b->path[0] != prev_target_wp))
                b->path_progress_time = level.time;
            /* Skip path[0] (cur_node) immediately if it sits behind us relative to path[1] (or we're stepping
             * off an elevated safe countertop straight toward path[1]) -> eliminates backtrack dips & lip hesitation! */
            if (b->path_len > 1 && b->path[0] == b->cur_node &&
                jb_nav.nodes[b->path[0]].type != JB_NODE_JUMP &&
                jb_nav.nodes[b->path[0]].type != JB_NODE_LADDER &&
                jb_nav.nodes[b->path[1]].type != JB_NODE_AIR)
            {
                byte et01 = JB_EDGE_WALK;
                if (!JB_NavGetEdgeInfo(b->path[0], b->path[1], &et01, NULL, NULL) ||
                    (et01 != JB_EDGE_JUMP && et01 != JB_EDGE_TRICK && et01 != JB_EDGE_LADDER && et01 != JB_EDGE_TELEPORT))
                {
                    vec3_t to0, to1, eye_s, p1_e;
                    trace_t str;
                    VectorSubtract(jb_nav.nodes[b->path[0]].origin, bot_ent->s.origin, to0);
                    VectorSubtract(jb_nav.nodes[b->path[1]].origin, bot_ent->s.origin, to1);
                    to0[2] = 0.0f;
                    to1[2] = 0.0f;
                    if (DotProduct(to0, to1) < 0.0f ||
                        jb_dist2d_brain(bot_ent->s.origin, jb_nav.nodes[b->path[0]].origin) < 76.0f)
                    {
                        VectorCopy(bot_ent->s.origin, eye_s); eye_s[2] += 18.0f;
                        VectorCopy(jb_nav.nodes[b->path[1]].origin, p1_e); p1_e[2] += 18.0f;
                        str = gi.trace(eye_s, vec3_origin, vec3_origin, p1_e, bot_ent, MASK_SOLID);
                        if (str.fraction >= 0.98f &&
                            (bot_ent->s.origin[2] >= jb_nav.nodes[b->path[1]].origin[2] - 24.0f ||
                             JB_NavCanWalkDirect(bot_ent, bot_ent->s.origin, jb_nav.nodes[b->path[1]].origin)))
                        {
                            b->path_idx = 1;
                            b->last_path_idx = 1;
                        }
                    }
                }
            }
            /* If no path exists in an already-explored graph, blacklist & taboo instead of wall-grinding!
             * NEVER blacklist own team's deposit safe, or mid cash / safe raids on nav-less (!loaded_nod) maps
             * so JB_NavPickFrontierToward keeps guiding carriers to mid cash & remote vault switches! */
            if (b->path_len == 0 && jb_nav.num_nodes >= 25 &&
                (level.time - b->goal_start_time) > 2.0f &&
                b->goal_type != JB_GOAL_BM_DEPOSIT &&
                b->goal_type != JB_GOAL_BM_INTERCEPT &&
                b->goal_type != JB_GOAL_CR_PLANT &&
                b->goal_type != JB_GOAL_CR_DEFUSE &&
                b->goal_type != JB_GOAL_CR_RETRIEVE_BOMB &&
                b->goal_type != JB_GOAL_CR_VIP_ESCAPE &&
                !((b->goal_type == JB_GOAL_BM_CASH_DROP || b->goal_type == JB_GOAL_BM_RAID_SAFE) &&
                  (!jb_nav.loaded_nod || jb_nav.num_nodes < 160 || jb_nav.nodes[goal_node].num_edges <= 1)) &&
                !JB_NavCanWalkDirect(bot_ent, bot_ent->s.origin, nav_goal_pos))
            {
                JB_NavAddTaboo(b, goal_node, 14.0f);
                JB_NavBlacklistGoal(b, b->goal_item_idx, b->goal_ent, b->goal_pos, 16.0f);
                b->goal_lock_until = 0.0f;
                b->next_goal_time = level.time + 0.15f;
            }
        }
        else if (b->cur_node < 0 && jb_nav.num_nodes > 0 && goal_node >= 0 &&
                 !JB_NavCanWalkDirect(bot_ent, bot_ent->s.origin, nav_goal_pos))
        {
            /* Off-graph courtyard/room recovery: bot wandered >220u from any nav node (so cur_node == -1).
             * Locate the best reachable graph re-entry node up to 1200u away and route back onto the graph! */
            int reentry = JB_NavFindGraphReentryNode(bot_ent, b, nav_goal_pos, goal_node);
            b->path_len = 0;
            b->path_idx = 0;
            b->last_path_idx = 0;
            b->path_progress_time = level.time;
            if (reentry >= 0)
            {
                if (reentry != goal_node)
                {
                    int sub_path[JB_MAX_PATH];
                    int sub_len = JB_NavFindPath(b, reentry, goal_node, sub_path, JB_MAX_PATH - 1);
                    if (sub_len > 0)
                    {
                        int pi;
                        b->path[0] = reentry;
                        b->path_len = 1;
                        for (pi = (sub_path[0] == reentry ? 1 : 0); pi < sub_len && b->path_len < JB_MAX_PATH; pi++)
                            b->path[b->path_len++] = sub_path[pi];
                    }
                    else
                    {
                        b->path[0] = reentry;
                        b->path_len = 1;
                    }
                }
                else
                {
                    b->path[0] = reentry;
                    b->path_len = 1;
                }
            }
        }
        else
        {
            b->path_len = 0;
            b->path_idx = 0;
            b->last_path_idx = 0;
            b->path_progress_time = level.time;
            /* Wrong-floor or wall-divided guard: at goal_node (or no node) yet cannot walk directly to goal! */
            if (b->goal_type != JB_GOAL_EXPLORE && jb_nav.num_nodes >= 25 &&
                (level.time - b->goal_start_time) > 2.0f)
            {
                qboolean is_safe = (b->goal_type == JB_GOAL_BM_DEPOSIT || b->goal_type == JB_GOAL_BM_RAID_SAFE ||
                                    (b->goal_type == JB_GOAL_BM_CASH_DROP && (jb_nav.num_push_pads > 0 || jb_nav.num_elevators > 0)));
                float d2 = jb_dist2d_brain(bot_ent->s.origin, b->goal_pos);
                float dz = fabsf(b->goal_pos[2] - bot_ent->s.origin[2]);
                if ((!is_safe && dz > 56.0f) ||
                    (!is_safe && d2 > 44.0f && d2 < 220.0f && !JB_NavCanWalkDirect(bot_ent, bot_ent->s.origin, b->goal_pos)))
                {
                    if (goal_node >= 0)
                        JB_NavAddTaboo(b, goal_node, 18.0f);
                    JB_NavBlacklistGoal(b, b->goal_item_idx, b->goal_ent, b->goal_pos, 22.0f);
                    if (b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items && d2 < 180.0f)
                        jb_nav.items[b->goal_item_idx].nearest_node = -1;
                    b->goal_lock_until = 0.0f;
                    b->next_goal_time = level.time + 0.10f;
                }
            }
        }
        /* Frontier guidance when A* has no path to nav_goal_pos yet; skip ONLY when a dry loaded-.nod bot
         * is already close underneath a high upper-floor balcony item (d2d < 340u, |dz| > 104u, e.g. team_jf)! */
        if (b->path_len == 0 && b->cur_node >= 0 &&
            (b->goal_type != JB_GOAL_EXPLORE || nav_overridden || JB_IsExplorePacifist()) &&
            !(jb_nav.loaded_nod && b->goal_type == JB_GOAL_ITEM && bot_ent->waterlevel == 0 &&
              jb_dist2d_brain(bot_ent->s.origin, nav_goal_pos) < 340.0f &&
              fabsf(nav_goal_pos[2] - bot_ent->s.origin[2]) > 104.0f))
        {
            int fnode = JB_NavPickFrontierToward(bot_ent, b, nav_goal_pos);
            if (fnode >= 0 && fnode != b->cur_node)
            {
                b->path_len = JB_NavFindPath(b, b->cur_node, fnode, b->path, JB_MAX_PATH);
                if (b->path_len > 1)
                    b->path_len = JB_NavSmoothPath(bot_ent, b->path, b->path_len);
                b->path_idx = 0;
                b->last_path_idx = 0;
                b->path_progress_time = level.time;
            }
        }

        /* Don't churn A* every 0.8s while cruising cleanly along a valid static path (keeps 3s path_eff high!) */
        if (b->path_len > 0 && b->path_idx < b->path_len &&
            b->goal_type != JB_GOAL_BM_INTERCEPT && b->goal_type != JB_GOAL_HUNT)
        {
            b->next_path_time = level.time + 2.50f + random() * 0.40f;
        }
        else if (b->goal_type == JB_GOAL_BM_INTERCEPT)
        {
            b->next_path_time = level.time + 0.45f + random() * 0.15f;
        }
        else
        {
            b->next_path_time = level.time + 0.85f + random() * 0.25f;
        }
    }

    /* Water-canal rescue (e.g. team_green_river recessed ladders, team_combat low banks, or underwater geysers):
     *   - Clear exit lock once firmly back on dry ground OR standing in shallow walkable water (<=22u ankle-deep).
     *   - Only trigger rescue in deep/swimming water (waterlevel >= 2, or waterlevel == 1 on a deep-canal ledge),
     *     NEVER in ankle-deep shootable water like flooded courtyards or shallow overhead aqueducts!
     *   - When already following a valid A* path that exits deep water within 6 hops (vertical water column,
     *     undercroft stairs, or geyser) with safe air, let A* finish its planned route cleanly! */
    {
        qboolean shallow_standing = (bot_ent->waterlevel == 1 && bot_ent->groundentity &&
                                     JB_NavPointWaterIsShallow(bot_ent->s.origin, NULL, NULL)) ? true : false;
        qboolean in_deep_water = (bot_ent->waterlevel >= 2 ||
                                  (bot_ent->waterlevel == 1 && !shallow_standing)) ? true : false;

        if ((bot_ent->waterlevel == 0 || shallow_standing) && bot_ent->groundentity && !b->water_escape_active)
        {
            b->water_exit_idx = -1;
            b->water_exit_lock_until = 0.0f;
            b->water_exit_start_time = 0.0f;
        }
        if (in_deep_water && !b->water_escape_active && jb_nav.nodes)
        {
            qboolean fetching_water_goal = false;
            qboolean path_already_exits = false;
            qboolean low_air = (bot_ent->air_finished > 0.0f && bot_ent->air_finished < level.time + 5.0f) ? true : false;

            if ((b->goal_type == JB_GOAL_ITEM || b->goal_type == JB_GOAL_BM_CASH_DROP) &&
                !low_air &&
                jb_dist2d_brain(bot_ent->s.origin, b->goal_pos) < 420.0f &&
                ((gi.pointcontents(b->goal_pos) & MASK_WATER) ||
                 (b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items &&
                  jb_nav.items[b->goal_item_idx].nearest_node >= 0 &&
                  JB_NavNodeIsWater(jb_nav.items[b->goal_item_idx].nearest_node))))
            {
                fetching_water_goal = true;
            }

            if (!fetching_water_goal && !low_air && b->path_len > 0 && b->path_idx < b->path_len)
            {
                int pk, max_pk = b->path_idx + 6;
                if (max_pk > b->path_len) max_pk = b->path_len;
                for (pk = b->path_idx; pk < max_pk; pk++)
                {
                    int pn = b->path[pk];
                    if (pn < 0 || pn >= jb_nav.num_nodes)
                        break;
                    if (!JB_NavNodeIsWater(pn) && jb_nav.nodes[pn].type != JB_NODE_AIR)
                    {
                        /* Ensure the step transitioning out of water is a legitimate verified edge */
                        if (pk == b->path_idx)
                        {
                            if (jb_nav.nodes[pn].type == JB_NODE_LADDER ||
                                JB_NavCanWaterJumpBetween(bot_ent->s.origin, jb_nav.nodes[pn].origin, 230.0f) ||
                                jb_nav.nodes[pn].origin[2] <= bot_ent->s.origin[2] + 24.0f)
                                path_already_exits = true;
                        }
                        else
                        {
                            byte et = JB_EDGE_WALK;
                            int prev_pn = b->path[pk - 1];
                            if (JB_NavGetEdgeInfo(prev_pn, pn, &et, NULL, NULL) &&
                                (et == JB_EDGE_TELEPORT || et == JB_EDGE_LADDER || et == JB_EDGE_JUMP ||
                                 jb_nav.nodes[pn].origin[2] <= jb_nav.nodes[prev_pn].origin[2] + 24.0f))
                                path_already_exits = true;
                        }
                        break;
                    }
                }
            }

            if (fetching_water_goal || path_already_exits)
            {
                b->water_exit_idx = -1;
                b->water_exit_lock_until = 0.0f;
                b->water_exit_start_time = 0.0f;
            }
            else if (jb_nav.num_water_exits > 0)
        {
            qboolean need_pick = (b->water_exit_idx < 0 || b->water_exit_idx >= jb_nav.num_water_exits ||
                                  level.time < b->water_exit_taboo_until[b->water_exit_idx] ||
                                  level.time >= b->water_exit_lock_until) ? true : false;
            if (need_pick)
            {
                int exi = JB_NavPickBestWaterExit(bot_ent, b, b->goal_pos, false);
                if (exi >= 0)
                {
                    if (exi != b->water_exit_idx)
                    {
                        b->water_exit_idx = exi;
                        b->water_exit_start_time = level.time;
                        b->water_exit_start_z = bot_ent->s.origin[2];
                    }
                    b->water_exit_lock_until = level.time + 4.0f;
                }
            }
            if (b->water_exit_idx >= 0 && b->water_exit_idx < jb_nav.num_water_exits)
            {
                const jb_water_exit_t *ex = &jb_nav.water_exits[b->water_exit_idx];
                qboolean path_targets_exit = false;
                if (b->path_len > 0 && b->path_idx < b->path_len)
                {
                    int pk;
                    for (pk = b->path_idx; pk < b->path_len; pk++)
                    {
                        if (b->path[pk] == ex->entry_node || b->path[pk] == ex->dry_node)
                        {
                            path_targets_exit = true;
                            break;
                        }
                    }
                }
                if (!path_targets_exit)
                {
                    int dst_n = (ex->entry_node >= 0) ? ex->entry_node : ex->dry_node;
                    int planned = 0;
                    qboolean direct_swim_blocked = false;
                    if (b->cur_node >= 0 && dst_n >= 0 && b->cur_node != dst_n)
                        planned = JB_NavFindPath(b, b->cur_node, dst_n, b->path, JB_MAX_PATH - 3);
                    if (planned == 0 && gi.trace)
                    {
                        vec3_t sa, sb;
                        trace_t btr;
                        VectorSet(sa, bot_ent->s.origin[0], bot_ent->s.origin[1], ex->water_z - 12.0f);
                        VectorSet(sb, ex->approach_pos[0], ex->approach_pos[1], ex->water_z - 12.0f);
                        btr = gi.trace(sa, tv(-10.0f, -10.0f, -8.0f), tv(10.0f, 10.0f, 8.0f), sb, bot_ent, MASK_SOLID);
                        if (btr.fraction < 0.85f)
                            direct_swim_blocked = true;
                    }
                    if (planned == 0 && direct_swim_blocked)
                    {
                        /* Never overwrite a valid path with a wall/glass-penetrating water_exit fallback! */
                        b->water_exit_taboo_until[b->water_exit_idx] = level.time + 8.0f;
                        b->water_exit_idx = -1;
                        b->water_exit_lock_until = 0.0f;
                        b->water_exit_start_time = 0.0f;
                    }
                    else
                    {
                        b->path_len = (planned > 0) ? planned : 0;
                        if (b->path_len == 0 && ex->entry_node >= 0)
                            b->path[b->path_len++] = ex->entry_node;
                        if (ex->dry_node >= 0 && b->path_len < JB_MAX_PATH &&
                            (b->path_len == 0 || b->path[b->path_len - 1] != ex->dry_node))
                            b->path[b->path_len++] = ex->dry_node;
                        b->path_idx = 0;
                        b->last_path_idx = 0;
                        b->path_progress_time = level.time;
                    }
                }
            }
        }
        else
        {
        qboolean need_canal_exit = (b->path_len == 0 || b->path_idx >= b->path_len) ? true : false;
        if (!need_canal_exit)
        {
            int cur_wp = b->path[b->path_idx];
            if (cur_wp < 0 || cur_wp >= jb_nav.num_nodes)
            {
                need_canal_exit = true;
            }
            else if (jb_nav.nodes[cur_wp].type != JB_NODE_LADDER)
            {
                int k, has_exit_soon = 0;
                int max_chk = b->path_idx + 4;
                if (max_chk > b->path_len) max_chk = b->path_len;
                if (jb_nav.nodes[cur_wp].type != JB_NODE_WATER &&
                    JB_NavCanWaterJumpBetween(bot_ent->s.origin, jb_nav.nodes[cur_wp].origin, 230.0f))
                {
                    has_exit_soon = 1;
                }
                for (k = b->path_idx; k < max_chk && !has_exit_soon; k++)
                {
                    int nk = b->path[k];
                    if (nk < 0 || nk >= jb_nav.num_nodes)
                        continue;
                    if (jb_nav.nodes[nk].type == JB_NODE_LADDER)
                    {
                        has_exit_soon = 1;
                        break;
                    }
                    if (k > b->path_idx)
                    {
                        int prev_k = b->path[k - 1];
                        if (prev_k >= 0 && prev_k < jb_nav.num_nodes &&
                            (jb_nav.nodes[prev_k].type == JB_NODE_WATER ||
                             (gi.pointcontents(jb_nav.nodes[prev_k].origin) & MASK_WATER)) &&
                            jb_nav.nodes[nk].type != JB_NODE_WATER &&
                            (JB_NavCanWaterJumpBetween(jb_nav.nodes[prev_k].origin, jb_nav.nodes[nk].origin, 240.0f) ||
                             jb_nav.nodes[nk].origin[2] < jb_nav.nodes[prev_k].origin[2] - 24.0f))
                        {
                            has_exit_soon = 1;
                            break;
                        }
                    }
                }
                if (!has_exit_soon &&
                    (jb_nav.nodes[cur_wp].type != JB_NODE_WATER ||
                     jb_nav.nodes[cur_wp].origin[2] > bot_ent->s.origin[2] + 24.0f))
                {
                    need_canal_exit = true;
                }
            }
        }
        if (need_canal_exit)
        {
            int li, best_lad = -1;
            float best_ld = 900.0f;
            for (li = 0; li < jb_nav.num_nodes; li++)
            {
                jb_node_t *ln = &jb_nav.nodes[li];
                float ld;
                int ei;
                qboolean climbs_up = false;

                if (ln->type != JB_NODE_LADDER)
                    continue;
                if (fabsf(ln->origin[2] - bot_ent->s.origin[2]) > 72.0f)
                    continue;
                for (ei = 0; ei < ln->num_edges; ei++)
                {
                    int to = ln->edges[ei].to;
                    if (to >= 0 && to < jb_nav.num_nodes && jb_nav.nodes[to].origin[2] > ln->origin[2] + 24.0f)
                    {
                        climbs_up = true;
                        break;
                    }
                }
                if (!climbs_up)
                    continue;
                ld = jb_dist2d_brain(bot_ent->s.origin, ln->origin);
                if (ld < best_ld)
                {
                    best_ld = ld;
                    best_lad = li;
                }
            }
            if (best_lad >= 0)
            {
                int planned = 0;
                int tail_node = best_lad;
                int climb_hop;
                if (b->cur_node >= 0 && b->cur_node != best_lad)
                    planned = JB_NavFindPath(b, b->cur_node, best_lad, b->path, JB_MAX_PATH - 3);
                if (planned > 0)
                {
                    b->path_len = planned;
                }
                else
                {
                    b->path[0] = best_lad;
                    b->path_len = 1;
                }
                /* Append upward ladder chain all the way onto the dry canal bank (e.g. N210 -> N211 -> N212)! */
                for (climb_hop = 0; climb_hop < 2 && b->path_len < JB_MAX_PATH; climb_hop++)
                {
                    int ei, exit_n = -1;
                    float best_z = jb_nav.nodes[tail_node].origin[2] + 12.0f;
                    for (ei = 0; ei < jb_nav.nodes[tail_node].num_edges; ei++)
                    {
                        int to = jb_nav.nodes[tail_node].edges[ei].to;
                        if (to >= 0 && to < jb_nav.num_nodes && jb_nav.nodes[to].origin[2] > best_z)
                        {
                            best_z = jb_nav.nodes[to].origin[2];
                            exit_n = to;
                        }
                    }
                    if (exit_n < 0)
                        break;
                    b->path[b->path_len++] = exit_n;
                    tail_node = exit_n;
                    if (jb_nav.nodes[tail_node].type != JB_NODE_LADDER)
                        break;
                }
                b->path_idx = 0;
                b->last_path_idx = 0;
                b->path_progress_time = level.time;
            }
            else
            {
                /* No ladder in this water basin (e.g. team_combat): route to nearest verified water-jump bank! */
                int best_direct = -1, best_wsrc = -1, best_wdst = -1;
                float best_direct_d = 260.0f, best_pair_d = 1200.0f;
                for (li = 0; li < jb_nav.num_nodes; li++)
                {
                    jb_node_t *ln = &jb_nav.nodes[li];
                    float ld;
                    if (ln->type == JB_NODE_AIR || ln->type == JB_NODE_LADDER)
                        continue;
                    ld = jb_dist2d_brain(bot_ent->s.origin, ln->origin);
                    if (ln->type != JB_NODE_WATER && ld < best_direct_d &&
                        !(gi.pointcontents(ln->origin) & MASK_WATER) &&
                        JB_NavCanWaterJumpBetween(bot_ent->s.origin, ln->origin, 260.0f))
                    {
                        best_direct_d = ld;
                        best_direct = li;
                    }
                    if ((ln->type == JB_NODE_WATER || (gi.pointcontents(ln->origin) & MASK_WATER)) &&
                        ld < best_pair_d)
                    {
                        int ei;
                        for (ei = 0; ei < ln->num_edges; ei++)
                        {
                            int to = ln->edges[ei].to;
                            if (to >= 0 && to < jb_nav.num_nodes &&
                                jb_nav.nodes[to].type != JB_NODE_WATER &&
                                jb_nav.nodes[to].type != JB_NODE_AIR &&
                                !(gi.pointcontents(jb_nav.nodes[to].origin) & MASK_WATER))
                            {
                                best_pair_d = ld;
                                best_wsrc = li;
                                best_wdst = to;
                                break;
                            }
                        }
                    }
                }
                if (best_direct >= 0)
                {
                    b->path[0] = best_direct;
                    b->path_len = 1;
                    b->path_idx = 0;
                    b->last_path_idx = 0;
                    b->path_progress_time = level.time;
                }
                else if (best_wsrc >= 0 && best_wdst >= 0)
                {
                    int planned = 0;
                    if (b->cur_node >= 0 && b->cur_node != best_wsrc)
                        planned = JB_NavFindPath(b, b->cur_node, best_wsrc, b->path, JB_MAX_PATH - 2);
                    if (planned > 0)
                    {
                        b->path_len = planned;
                    }
                    else
                    {
                        b->path[0] = best_wsrc;
                        b->path_len = 1;
                    }
                    if (b->path_len < JB_MAX_PATH)
                        b->path[b->path_len++] = best_wdst;
                    b->path_idx = 0;
                    b->last_path_idx = 0;
                    b->path_progress_time = level.time;
                }
            }
        }
        }
    }
    }

    /* Bagman crouch-to-scoop & cash-drop empty-floor exit (fixes mid cash-drop 433u/s sawtooth!) */
    if (jb_is_bagman() && bot_ent->client->pers.currentcash < MAX_CASH_PLAYER)
    {
        qboolean need_duck = false;
        edict_t *floor_cash = NULL;
        float best_cash_d = 150.0f;

        if (b->goal_ent && b->goal_ent->inuse && b->goal_ent->currentcash > 0 &&
            b->goal_ent->solid == SOLID_TRIGGER &&
            (b->goal_ent->s.origin[2] - bot_ent->s.origin[2]) < 14.0f &&
            VectorDistance(bot_ent->s.origin, b->goal_ent->s.origin) < 88.0f)
        {
            if (b->goal_ent->movetype == MOVETYPE_NONE)
                need_duck = true;
            floor_cash = b->goal_ent;
        }
        else if (b->goal_type == JB_GOAL_BM_CASH_DROP &&
                 jb_dist2d_brain(bot_ent->s.origin, b->goal_pos) < 120.0f &&
                 (fabsf(bot_ent->s.origin[2] - b->goal_pos[2]) < 56.0f ||
                  (b->goal_pos[2] > bot_ent->s.origin[2] &&
                   (b->goal_pos[2] - bot_ent->s.origin[2]) < 240.0f &&
                   gi.trace(tv(bot_ent->s.origin[0], bot_ent->s.origin[1], bot_ent->s.origin[2] + 18.0f),
                            vec3_origin, vec3_origin,
                            tv(b->goal_pos[0], b->goal_pos[1], bot_ent->s.origin[2] + 18.0f),
                            bot_ent, MASK_SOLID).fraction >= 0.90f)))
        {
            int ci;
            for (ci = 1; ci < globals.num_edicts; ci++)
            {
                edict_t *ce = &g_edicts[ci];
                float cd;
                if (!ce->inuse || ce->currentcash <= 0 || ce->solid != SOLID_TRIGGER)
                    continue;
                if (fabsf(ce->s.origin[2] - bot_ent->s.origin[2]) > 48.0f)
                    continue;
                cd = VectorDistance(bot_ent->s.origin, ce->s.origin);
                if (cd < best_cash_d)
                {
                    best_cash_d = cd;
                    floor_cash = ce;
                }
            }
            if (floor_cash)
            {
                /* Steer cleanly onto the exact loose floor bill and crouch to scoop! */
                VectorCopy(floor_cash->s.origin, b->goal_pos);
                b->goal_ent = floor_cash;
                if (floor_cash->movetype == MOVETYPE_NONE &&
                    (floor_cash->s.origin[2] - bot_ent->s.origin[2]) < 14.0f &&
                    best_cash_d < 84.0f)
                {
                    need_duck = true;
                }
            }
            else if (jb_dist2d_brain(bot_ent->s.origin, b->goal_pos) < 104.0f)
            {
                /* Arrived at dm_cashspawn and no bill is on the floor -> move on smoothly instead of pacing! */
                VectorCopy(b->goal_pos, b->cash_spot_cooldown_pos);
                b->cash_spot_cooldown_until = level.time + 15.0f;
                b->goal_lock_until = 0.0f;
                b->next_goal_time = 0.0f;
            }
        }
        if (need_duck && b->crouch_until < level.time + 0.15f)
            b->crouch_until = level.time + 0.35f;
    }

    /* Advance along A* path waypoints smoothly (plus runtime 1-hop shortcutting on same floor!) */
    while (jb_nav.nodes && b->path_len > 0 && b->path_idx < b->path_len)
    {
        int wn = b->path[b->path_idx];
        float dx, dy, dz, d2d, d3d;
        qboolean is_air_wp, is_takeoff_wp = false;
        qboolean reached = false;

        if (wn < 0 || wn >= jb_nav.num_nodes)
        {
            b->path_len = 0;
            break;
        }

        is_air_wp = (jb_nav.nodes[wn].type == JB_NODE_AIR);
        if (!is_air_wp && b->path_idx + 1 < b->path_len)
        {
            byte next_et = JB_EDGE_WALK;
            if (JB_NavGetEdgeInfo(wn, b->path[b->path_idx + 1], &next_et, NULL, NULL) &&
                (next_et == JB_EDGE_JUMP || next_et == JB_EDGE_TRICK))
            {
                is_takeoff_wp = true;
            }
        }

        dx = bot_ent->s.origin[0] - jb_nav.nodes[wn].origin[0];
        dy = bot_ent->s.origin[1] - jb_nav.nodes[wn].origin[1];
        dz = fabsf(bot_ent->s.origin[2] - jb_nav.nodes[wn].origin[2]);
        d2d = sqrtf(dx * dx + dy * dy);
        d3d = sqrtf(dx * dx + dy * dy + dz * dz);

        if (is_air_wp)
        {
            if (!bot_ent->groundentity)
            {
                if (d3d < 78.0f)
                {
                    reached = true;
                }
                else if (b->path_idx + 1 < b->path_len && d3d < 150.0f)
                {
                    int ln = b->path[b->path_idx + 1];
                    if (ln >= 0 && ln < jb_nav.num_nodes)
                    {
                        vec3_t to_bot, to_land;
                        VectorSubtract(bot_ent->s.origin, jb_nav.nodes[wn].origin, to_bot);
                        VectorSubtract(jb_nav.nodes[ln].origin, jb_nav.nodes[wn].origin, to_land);
                        if (DotProduct(to_bot, to_land) > 0.0f)
                            reached = true;
                    }
                }
            }
            else if (!b->air_jumping)
            {
                if (b->prev_node >= 0)
                    JB_NavRecordEdgeResult(b->prev_node, wn, false);
                b->path_len = 0;
                b->path_idx = 0;
                b->next_path_time = 0.0f;
                break;
            }
        }
        else if (is_takeoff_wp)
        {
            if (d2d < 26.0f && dz < 36.0f)
                reached = true;
        }
        else if (jb_nav.nodes[wn].type == JB_NODE_LADDER)
        {
            /* Never skip a canal/pit ladder base from mid-water — drive dead-center onto the rungs! */
            if (JB_NavEntInDeepWater(bot_ent))
            {
                if ((d2d < 16.0f && dz < 28.0f) ||
                    (bot_ent->s.origin[2] > jb_nav.nodes[wn].origin[2] + 12.0f && d2d < 44.0f))
                    reached = true;
            }
            else
            {
                qboolean on_dry_lad = (!bot_ent->groundentity ||
                                       (b->ladder_time > 0.0f && (level.time - b->ladder_time) < 0.35f)) ? true : false;
                if (d2d < (on_dry_lad ? 44.0f : 28.0f) && dz < 36.0f)
                {
                    reached = true;
                }
                else if (b->ladder_was_climbing && b->ladder_time > 0.0f &&
                         (level.time - b->ladder_time) < 0.85f &&
                         VectorLength(b->last_ladder_dir) > 0.1f &&
                         b->path_idx + 1 < b->path_len && d2d < 96.0f && dz < 56.0f)
                {
                    /* After climbing a ladder top, immediately skip any stale waypoint sitting BEHIND the ladder
                     * so the bot never turns backward off the ledge/parapet! */
                    vec3_t to_wp;
                    VectorSubtract(jb_nav.nodes[wn].origin, bot_ent->s.origin, to_wp);
                    to_wp[2] = 0.0f;
                    if (VectorNormalize(to_wp) > 4.0f && DotProduct(to_wp, b->last_ladder_dir) < -0.15f)
                        reached = true;
                }
                if (!reached && b->path_idx + 1 < b->path_len)
                {
                    /* While climbing up/down a dry ladder shaft, advance smoothly past off-center
                     * intermediate/top ladder nodes once we reach or pass their Z height so bots
                     * centered on the rungs never stall or climb back down to chase an edge node! */
                    int wn2 = b->path[b->path_idx + 1];
                    if (wn2 >= 0 && wn2 < jb_nav.num_nodes && d2d < 64.0f)
                    {
                        float next_z = jb_nav.nodes[wn2].origin[2];
                        float cur_z = jb_nav.nodes[wn].origin[2];
                        if (on_dry_lad && next_z > cur_z + 12.0f && bot_ent->s.origin[2] >= cur_z - 12.0f)
                            reached = true;
                        else if (on_dry_lad && next_z < cur_z - 12.0f && bot_ent->s.origin[2] <= cur_z + 12.0f)
                            reached = true;
                        else if (bot_ent->groundentity && dz < 28.0f &&
                                 fabsf(next_z - bot_ent->s.origin[2]) < 28.0f &&
                                 bot_ent->s.origin[2] >= cur_z - 8.0f)
                            reached = true;
                    }
                }
            }
        }
        else if (b->path_idx + 1 < b->path_len &&
                 b->path[b->path_idx + 1] >= 0 && b->path[b->path_idx + 1] < jb_nav.num_nodes &&
                 JB_NavFindElevatorForEdge(wn, b->path[b->path_idx + 1]) >= 0)
        {
            /* Elevator shaft entrance waypoint (handles any height, including 298u team_green_river func_plat!) */
            int ei = JB_NavFindElevatorForEdge(wn, b->path[b->path_idx + 1]);
            qboolean on_elev = (bot_ent->groundentity &&
                                (bot_ent->groundentity == jb_nav.elevators[ei].ent ||
                                 (bot_ent->groundentity->classname &&
                                  (!strcmp(bot_ent->groundentity->classname, "func_plat") ||
                                   !strcmp(bot_ent->groundentity->classname, "func_train") ||
                                   !strcmp(bot_ent->groundentity->classname, "func_button")) &&
                                  jb_dist2d_brain(bot_ent->s.origin, jb_nav.elevators[ei].bot_pos) < 56.0f)))
                               ? true : false;
            /* Step cleanly onto lift deck (<=20u; narrow wall lifts accept on_elev within 28u!) */
            if ((on_elev && (d2d < 28.0f || bot_ent->s.origin[2] > jb_nav.elevators[ei].bot_pos[2] + 32.0f)) ||
                (d2d < 16.0f && dz < 48.0f))
                reached = true;
        }
        else if (b->prev_node >= 0 && JB_NavFindElevatorForEdge(b->prev_node, wn) >= 0)
        {
            /* Wait until elevator actually reaches top floor (dz < 22u) before advancing off deck! */
            if (d2d < 54.0f && dz < 22.0f)
                reached = true;
        }
        else if (b->path_idx + 1 < b->path_len &&
                 b->path[b->path_idx + 1] >= 0 && b->path[b->path_idx + 1] < jb_nav.num_nodes &&
                 VectorDistance(jb_nav.nodes[wn].origin, jb_nav.nodes[b->path[b->path_idx + 1]].origin) > 360.0f)
        {
            /* Teleporter / jump-pad entrance waypoint */
            if (d2d < 24.0f && dz < 48.0f)
                reached = true;
        }
        else if (jb_nav.nodes[wn].type == JB_NODE_WATER && b->path_idx + 1 < b->path_len &&
                 b->path[b->path_idx + 1] >= 0 && b->path[b->path_idx + 1] < jb_nav.num_nodes &&
                 jb_nav.nodes[b->path[b->path_idx + 1]].type != JB_NODE_WATER)
        {
            /* Vertical water-shaft waypoint: wait until surfaced when climbing UP, advance smoothly when diving DOWN */
            int wn_next = b->path[b->path_idx + 1];
            if (jb_nav.nodes[wn_next].origin[2] >= jb_nav.nodes[wn].origin[2] - 8.0f)
            {
                if (d2d < 54.0f && dz < 28.0f)
                    reached = true;
            }
            else if (bot_ent->waterlevel >= 1 && d2d < 48.0f)
            {
                reached = true;
            }
        }
        else if (d2d < 54.0f && dz < 60.0f &&
                 !(JB_NavEntInDeepWater(bot_ent) && jb_nav.nodes[wn].type != JB_NODE_WATER &&
                   jb_nav.nodes[wn].origin[2] > bot_ent->s.origin[2] + 14.0f))
        {
            reached = true;
        }
        else if (bot_ent->groundentity && !b->air_jumping && b->path_idx + 1 < b->path_len &&
                 jb_nav.nodes[wn].type != JB_NODE_JUMP && jb_nav.nodes[wn].type != JB_NODE_LADDER &&
                 d2d < 110.0f && dz < 32.0f)
        {
            /* Runtime string-pull shortcut: skip nearby redundant corner node if next node is directly walkable */
            int wn2 = b->path[b->path_idx + 1];
            byte et12 = JB_EDGE_WALK;
            if (wn2 >= 0 && wn2 < jb_nav.num_nodes &&
                jb_nav.nodes[wn2].type != JB_NODE_AIR &&
                (!JB_NavGetEdgeInfo(wn, wn2, &et12, NULL, NULL) ||
                 (et12 != JB_EDGE_JUMP && et12 != JB_EDGE_TRICK && et12 != JB_EDGE_LADDER && et12 != JB_EDGE_DROP)) &&
                JB_NavCanWalkDirect(bot_ent, bot_ent->s.origin, jb_nav.nodes[wn2].origin))
            {
                reached = true;
            }
        }

        /* After climbing a ladder top, immediately skip any stale waypoint sitting BEHIND the ladder
         * (whether typed JB_NODE_LADDER or JB_NODE_WALK, e.g. a mid-air node behind a parapet top)
         * so the bot never turns backward and falls off the ledge! */
        if (!reached && b->ladder_was_climbing && b->ladder_time > 0.0f &&
            (level.time - b->ladder_time) < 0.85f &&
            VectorLength(b->last_ladder_dir) > 0.1f &&
            jb_nav.nodes[wn].type != JB_NODE_AIR &&
            b->path_idx + 1 < b->path_len && d2d < 96.0f && dz < 56.0f)
        {
            vec3_t to_wp;
            VectorSubtract(jb_nav.nodes[wn].origin, bot_ent->s.origin, to_wp);
            to_wp[2] = 0.0f;
            if (VectorNormalize(to_wp) > 4.0f && DotProduct(to_wp, b->last_ladder_dir) < -0.15f)
                reached = true;
        }

        if (reached)
        {
            if (b->prev_node >= 0 && b->prev_node != wn)
                JB_NavRecordEdgeResult(b->prev_node, wn, true);
            b->prev_node = wn;
            b->path_idx++;
            b->last_path_idx = b->path_idx;
            b->path_progress_time = level.time;
        }
        else
        {
            break;
        }
    }

    if (b->enemy && b->enemy_lost_time <= 0.0f && !JB_CombatShotBlockedByWorldGlass(bot_ent, b->enemy))
    {
        /* Active shootable combat dueling pauses path progress — never timeout/taboo waypoints mid-duel,
         * while enemies behind unbreakable glass NEVER freeze navigation progress! */
        b->path_progress_time = level.time;
    }
    else if (b->path_len > 0 && b->path_idx < b->path_len &&
        b->path_progress_time > 0.0f &&
        (level.time - b->path_progress_time) >
            ((JB_NavEntInDeepWater(bot_ent) || (b->ladder_time > 0.0f && (level.time - b->ladder_time) < 0.35f)) ? 5.5f : 3.5f))
    {
        int wn = b->path[b->path_idx];
        if (b->cur_node >= 0 && wn >= 0 && wn < jb_nav.num_nodes)
            JB_NavRecordEdgeResult(b->cur_node, wn, false);
        if (wn >= 0 && wn < jb_nav.num_nodes &&
            !(JB_NavEntInDeepWater(bot_ent) && jb_nav.nodes[wn].type == JB_NODE_LADDER))
            JB_NavAddTaboo(b, wn, 18.0f);
        b->path_len = 0;
        b->path_idx = 0;
        b->air_jumping = false;
        b->trick_phase = JB_TPHASE_NONE;
        b->trick_idx = -1;
        b->goal_lock_until = 0.0f;
        b->next_path_time = 0.0f;
        b->path_progress_time = level.time;
    }

    /* Pick immediate steering target:
     * Hull-verified direct walkability to goal (NEVER zero-width point ray across balconies/walls!);
     * Special allowance for elevated Bagman safe tables (e.g. team_jf 34u countertops) when right nearby! */
    {
        qboolean path_has_jump = (b->air_jumping || b->trick_phase != JB_TPHASE_NONE) ? true : false;
        if (!path_has_jump && jb_nav.nodes && b->path_len > 0 && b->path_idx < b->path_len)
        {
            int wn = b->path[b->path_idx];
            if (wn >= 0 && wn < jb_nav.num_nodes)
            {
                byte et = JB_EDGE_WALK;
                if (jb_nav.nodes[wn].type == JB_NODE_AIR || jb_nav.nodes[wn].type == JB_NODE_JUMP)
                    path_has_jump = true;
                else if (b->path_idx + 1 < b->path_len &&
                         JB_NavGetEdgeInfo(wn, b->path[b->path_idx + 1], &et, NULL, NULL) &&
                         (et == JB_EDGE_JUMP || et == JB_EDGE_TRICK))
                    path_has_jump = true;
            }
        }

        if ((b->goal_type != JB_GOAL_EXPLORE || nav_overridden) && !path_has_jump)
        {
            float dgoal = VectorDistance(bot_ent->s.origin, nav_goal_pos);
            qboolean is_safe_goal = (!nav_overridden && (b->goal_type == JB_GOAL_BM_DEPOSIT || b->goal_type == JB_GOAL_BM_RAID_SAFE));
            qboolean is_bag_pickup = (!nav_overridden && b->goal_type == JB_GOAL_ITEM && jb_is_dropped_raided_bag(b->goal_ent));
            float direct_range = (b->goal_type == JB_GOAL_BM_INTERCEPT && !nav_overridden) ? 420.0f :
                                 ((is_safe_goal || is_bag_pickup || nav_overridden) ? 340.0f : 260.0f);
            if (dgoal < direct_range)
            {
                if (JB_NavCanWalkDirect(bot_ent, bot_ent->s.origin, nav_goal_pos))
                {
                    VectorCopy(nav_goal_pos, steer_target);
                    has_steer_target = true;
                }
                else if ((is_safe_goal || nav_overridden) && dgoal < 175.0f &&
                         (nav_goal_pos[2] - bot_ent->s.origin[2]) > -24.0f &&
                         (nav_goal_pos[2] - bot_ent->s.origin[2]) < 72.0f)
                {
                    vec3_t a, c;
                    trace_t tr;
                    VectorCopy(bot_ent->s.origin, a); a[2] += 18.0f;
                    VectorCopy(nav_goal_pos, c); c[2] += 18.0f;
                    tr = gi.trace(a, vec3_origin, vec3_origin, c, bot_ent, MASK_SOLID);
                    if (tr.ent == nav_goal_ent || tr.fraction >= ((nav_overridden && !is_safe_goal) ? 0.85f : 0.55f))
                    {
                        VectorCopy(nav_goal_pos, steer_target);
                        has_steer_target = true;
                    }
                }
            }
        }
    }

    if (!has_steer_target && jb_nav.nodes && b->path_len > 0 && b->path_idx < b->path_len)
    {
        int wn = b->path[b->path_idx];
        if (wn >= 0 && wn < jb_nav.num_nodes)
        {
            /* Elevator boarding / riding check (e.g. team_embm_b10 elev_SE/NE/NW/SW z=-1184 -> -34!) */
            int ei = (b->path_idx + 1 < b->path_len) ? JB_NavFindElevatorForEdge(wn, b->path[b->path_idx + 1]) : -1;
            if (ei >= 0 && jb_nav.elevators[ei].ent && jb_nav.elevators[ei].ent->inuse &&
                wn == jb_nav.elevators[ei].bot_node)
            {
                float deck_z = jb_nav.elevators[ei].ent->absmax[2] + 24.0f;
                if (fabsf(deck_z - jb_nav.elevators[ei].bot_pos[2]) <= 104.0f ||
                    bot_ent->groundentity == jb_nav.elevators[ei].ent)
                {
                    /* Deck is at bottom -> step smoothly onto deck center! */
                    VectorCopy(jb_nav.elevators[ei].bot_pos, steer_target);
                    has_steer_target = true;
                    b->elev_wait_start = 0.0f;
                }
                else
                {
                    /* Deck is currently up -> wait calmly at shaft edge up to 5.5s until deck arrives! */
                    if (b->elev_wait_start <= 0.0f)
                        b->elev_wait_start = level.time;
                    if ((level.time - b->elev_wait_start) < 5.5f)
                    {
                        if (jb_dist2d_brain(bot_ent->s.origin, jb_nav.elevators[ei].wait_pos) < 72.0f)
                            waiting_elevator = true;
                        VectorCopy(jb_nav.elevators[ei].wait_pos, steer_target);
                        has_steer_target = true;
                        b->path_progress_time = level.time;
                    }
                    else
                    {
                        VectorCopy(jb_nav.nodes[wn].origin, steer_target);
                        has_steer_target = true;
                    }
                }
            }
            else if (b->prev_node >= 0 && JB_NavFindElevatorForEdge(b->prev_node, wn) >= 0)
            {
                /* Currently riding elevator up toward top_node -> center on deck (<12u) then hold calmly until top! */
                int rei = JB_NavFindElevatorForEdge(b->prev_node, wn);
                qboolean on_elev = (bot_ent->groundentity &&
                                    (bot_ent->groundentity == jb_nav.elevators[rei].ent ||
                                     (bot_ent->groundentity->classname &&
                                      (!strcmp(bot_ent->groundentity->classname, "func_plat") ||
                                       !strcmp(bot_ent->groundentity->classname, "func_train") ||
                                       !strcmp(bot_ent->groundentity->classname, "func_button")) &&
                                      jb_dist2d_brain(bot_ent->s.origin, jb_nav.elevators[rei].bot_pos) < 56.0f)))
                                   ? true : false;
                if (wn == jb_nav.elevators[rei].top_node &&
                    on_elev && bot_ent->s.origin[2] < jb_nav.elevators[rei].top_pos[2] - 26.0f)
                {
                    if (jb_dist2d_brain(bot_ent->s.origin, jb_nav.elevators[rei].top_pos) < 28.0f)
                        waiting_elevator = true;
                    VectorCopy(jb_nav.elevators[rei].top_pos, steer_target);
                    has_steer_target = true;
                    b->path_progress_time = level.time;
                }
                else
                {
                    VectorCopy(jb_nav.nodes[wn].origin, steer_target);
                    has_steer_target = true;
                }
            }
            else
            {
                b->elev_wait_start = 0.0f;
                VectorCopy(jb_nav.nodes[wn].origin, steer_target);
                has_steer_target = true;
            }
        }
    }
    else if (!has_steer_target && (b->goal_type != JB_GOAL_EXPLORE || nav_overridden) &&
             ((VectorDistance(bot_ent->s.origin, nav_goal_pos) > 48.0f &&
               (jb_nav.num_nodes < 12 || (nav_overridden && VectorDistance(bot_ent->s.origin, nav_goal_pos) < 260.0f))) ||
              ((b->goal_type == JB_GOAL_CR_PLANT || b->goal_type == JB_GOAL_CR_DEFUSE ||
                b->goal_type == JB_GOAL_CR_RETRIEVE_BOMB || b->goal_type == JB_GOAL_CR_VIP_ESCAPE) &&
               VectorDistance(bot_ent->s.origin, nav_goal_pos) > 12.0f &&
               VectorDistance(bot_ent->s.origin, nav_goal_pos) < 340.0f)) &&
             fabsf(nav_goal_pos[2] - bot_ent->s.origin[2]) <= 72.0f)
    {
        qboolean los_ok = true;
        /* Never raw-steer through a solid interior vault divider wall (e.g. team_pv L-shaped vault *55/*56)! */
        if (nav_overridden && jb_nav.num_nodes >= 12)
        {
            vec3_t a, c;
            trace_t tr;
            VectorCopy(bot_ent->s.origin, a); a[2] += 18.0f;
            VectorCopy(nav_goal_pos, c); c[2] += 18.0f;
            tr = gi.trace(a, vec3_origin, vec3_origin, c, bot_ent, MASK_SOLID);
            if (tr.fraction < 0.85f && tr.ent != nav_goal_ent)
                los_ok = false;
        }
        if (los_ok)
        {
            VectorCopy(nav_goal_pos, steer_target);
            has_steer_target = true;
        }
    }

    if (b->water_escape_active)
    {
        if (b->water_escape_phase == JB_WESC_ENTERING)
        {
            VectorCopy(b->water_escape_entry, steer_target);
            has_steer_target = true;
        }
        else if (b->water_escape_phase == JB_WESC_SUBMERGED)
        {
            VectorCopy(b->water_escape_exit, steer_target);
            has_steer_target = true;
        }
        else if (b->water_exit_idx >= 0 && b->water_exit_idx < jb_nav.num_water_exits)
        {
            VectorCopy(jb_nav.water_exits[b->water_exit_idx].dry_pos, steer_target);
            has_steer_target = true;
        }
    }
    else if (!has_steer_target && bot_ent->waterlevel >= 1 &&
             b->water_exit_idx >= 0 && b->water_exit_idx < jb_nav.num_water_exits)
    {
        const jb_water_exit_t *ex = &jb_nav.water_exits[b->water_exit_idx];
        if (ex->is_ladder)
            VectorCopy(ex->approach_pos, steer_target);
        else
            VectorCopy(ex->entry_pos, steer_target);
        has_steer_target = true;
    }

    /* Hold safely outside a closed crusher jaw (embm_b10 STATE_TOP) or while waiting/riding a vertical elevator! */
    if (holding_for_crusher || waiting_elevator)
    {
        ucmd->forwardmove = 0;
        ucmd->sidemove = 0;
        ucmd->upmove = 0;
        b->stuck_ref_time = level.time;
        b->stuck_accum = 0.0f;
        JB_NavResetBoxTrap(b, bot_ent->s.origin);
    }
    /* Bounded safe-camper-safe overwatch / active lane-patrol anchoring (JB_GOAL_BM_ANCHOR):
     *   - On shootable-crusher balconies (team_embm_b10), hold calmly for 8.5s to deny launches.
     *   - On normal maps, briefly check angle (~1.05s, never frozen like an AFK turret!) then
     *     actively patrol/shift to an adjacent lane vantage 220..420u away so movement stays
     *     fluid, hard to hit, and watchable! */
    else if (b->goal_type == JB_GOAL_BM_ANCHOR && !b->enemy && !nav_overridden)
    {
        int my_team = bot_ent->client->pers.team;
        float d_anch = VectorDistance(bot_ent->s.origin, b->goal_pos);
        if (d_anch < 520.0f)
            b->anchor_time_total += dt;

        if (d_anch < 92.0f)
        {
            qboolean too_close_safe = ((my_team == 1 || my_team == 2) && jb_nav.has_safe[my_team] &&
                                       VectorDistance(bot_ent->s.origin, jb_nav.safe_pos[my_team]) < 250.0f) ? true : false;
            if (too_close_safe)
            {
                JB_NavBlacklistGoal(b, -1, NULL, b->goal_pos, 30.0f);
                b->anchor_hold_until = 0.0f;
                b->goal_lock_until = 0.0f;
                b->next_goal_time = 0.0f;
                JB_NavSteer(bot_ent, b, dt, steer_target, has_steer_target, ucmd, wish_move);
            }
            else if (jb_map_has_shootable_crusher())
            {
                if (b->anchor_hold_until < b->goal_start_time)
                    b->anchor_hold_until = level.time + 8.5f;
                if (level.time < b->anchor_hold_until)
                {
                    defender_holding = true;
                    ucmd->forwardmove = 0;
                    ucmd->sidemove = 0;
                    ucmd->upmove = 0;
                    b->stuck_ref_time = level.time;
                    b->stuck_accum = 0.0f;
                    JB_NavResetBoxTrap(b, bot_ent->s.origin);
                }
                else
                {
                    b->anchor_hold_until = 0.0f;
                    JB_NavBlacklistGoal(b, -1, NULL, b->goal_pos, 18.0f);
                    b->goal_lock_until = 0.0f;
                    b->next_goal_time = 0.0f;
                    JB_NavSteer(bot_ent, b, dt, steer_target, has_steer_target, ucmd, wish_move);
                }
            }
            else
            {
                /* Normal map active lane-patrol: calm 0.78s choke check (zero jittery side shuffling!)
                 * then sweep cleanly FORWARD 380..760u to the next lane vantage so path flow stays smooth! */
                if (b->anchor_hold_until < b->goal_start_time)
                    b->anchor_hold_until = level.time + 0.78f;
                if (level.time < b->anchor_hold_until)
                {
                    defender_holding = true;
                    ucmd->forwardmove = 0;
                    ucmd->sidemove = 0;
                    ucmd->upmove = (b->profile.crouch_rate >= 0.45f) ? -200 : 0;
                    b->stuck_ref_time = level.time;
                    b->stuck_accum = 0.0f;
                    JB_NavResetBoxTrap(b, bot_ent->s.origin);
                }
                else
                {
                    /* Shift smoothly FORWARD along a sweeping lane loop (380..760u away, outside safe radius) */
                    int ni, best_pn = -1;
                    float best_psc = -1e9f;
                    vec3_t cur_ang, cur_fwd;
                    VectorSet(cur_ang, 0.0f, b->cur_angles[YAW], 0.0f);
                    AngleVectors(cur_ang, cur_fwd, NULL, NULL);
                    cur_fwd[2] = 0.0f;
                    VectorNormalize(cur_fwd);

                    JB_NavBlacklistGoal(b, -1, NULL, b->goal_pos, 18.0f);
                    if (jb_nav.nodes && jb_nav.num_nodes > 0 && (level.time - b->goal_start_time) < (7.5f + b->profile.bm_anchor_bias * 5.0f))
                    {
                        for (ni = 0; ni < jb_nav.num_nodes; ni++)
                        {
                            float dn, fwd_dot = 0.0f, psc;
                            vec3_t to_n;
                            if (jb_nav.nodes[ni].type == JB_NODE_AIR || jb_nav.nodes[ni].type == JB_NODE_WATER ||
                                jb_nav.nodes[ni].num_edges < 2)
                                continue;
                            if (JB_NavIsTaboo(b, ni) || JB_NavIsGoalBlacklisted(b, -1, NULL, jb_nav.nodes[ni].origin))
                                continue;
                            dn = VectorDistance(bot_ent->s.origin, jb_nav.nodes[ni].origin);
                            if (dn < 380.0f || dn > 780.0f)
                                continue;
                            if (fabsf(jb_nav.nodes[ni].origin[2] - bot_ent->s.origin[2]) > 96.0f)
                                continue;
                            if ((my_team == 1 || my_team == 2) && jb_nav.has_safe[my_team] &&
                                VectorDistance(jb_nav.nodes[ni].origin, jb_nav.safe_pos[my_team]) < 290.0f)
                                continue;
                            VectorSubtract(jb_nav.nodes[ni].origin, bot_ent->s.origin, to_n);
                            to_n[2] = 0.0f;
                            if (VectorLength(to_n) > 16.0f)
                            {
                                VectorNormalize(to_n);
                                fwd_dot = DotProduct(cur_fwd, to_n);
                            }
                            /* Strongly prefer forward-continuing sweeps (>=480u) over 180-deg ping-pong reversals */
                            psc = (float)jb_nav.nodes[ni].num_edges * 12.0f +
                                  fwd_dot * 240.0f +
                                  (dn >= 480.0f ? 90.0f : 0.0f) +
                                  jb_nav.nodes[ni].origin[2] * 0.12f * b->profile.high_ground_bias +
                                  random() * 20.0f;
                            if (psc > best_psc) { best_psc = psc; best_pn = ni; }
                        }
                    }
                    if (best_pn >= 0)
                    {
                        VectorCopy(jb_nav.nodes[best_pn].origin, b->goal_pos);
                        b->anchor_hold_until = 0.0f;
                        b->path_len = 0;
                        b->path_idx = 0;
                        b->next_path_time = 0.0f;
                    }
                    else
                    {
                        b->anchor_hold_until = 0.0f;
                        b->goal_lock_until = 0.0f;
                        b->next_goal_time = 0.0f;
                    }
                    JB_NavSteer(bot_ent, b, dt, steer_target, has_steer_target, ucmd, wish_move);
                }
            }
        }
        else
        {
            JB_NavSteer(bot_ent, b, dt, steer_target, has_steer_target, ucmd, wish_move);
        }
    }
    /* Safe-defender continuous sweeping perimeter patrol */
    else if (b->goal_type == JB_GOAL_BM_DEFEND_SAFE && !b->enemy && !nav_overridden &&
        VectorDistance(bot_ent->s.origin, b->goal_pos) < 88.0f)
    {
        /* On shootable-crusher overwatch maps (team_embm_b10 ONLY), hold watch calmly for a real 9s
         * post-arrival window ONLY when standing on a verified crusher-button LOS vantage! */
        if (jb_map_has_shootable_crusher())
        {
            qboolean sees_crusher = false;
            vec3_t eye;
            int si;
            VectorCopy(bot_ent->s.origin, eye);
            eye[2] += (bot_ent->viewheight > 4) ? (float)bot_ent->viewheight : 22.0f;
            for (si = 0; si < jb_nav.num_safes && !sees_crusher; si++)
            {
                int oi = JB_NavFindSafeOpener(bot_ent->s.origin, si, false, true);
                if (oi >= 0 && jb_point_sees_shootable_btn(eye, jb_nav.safes[si].openers[oi].ent, bot_ent))
                    sees_crusher = true;
            }
            if (sees_crusher)
            {
                if (b->explore_lock_until < b->goal_start_time)
                    b->explore_lock_until = level.time + 9.0f;
                if (level.time < b->explore_lock_until)
                {
                    defender_holding = true;
                    ucmd->forwardmove = 0;
                    ucmd->sidemove = 0;
                    ucmd->upmove = 0;
                    b->stuck_ref_time = level.time;
                    b->stuck_accum = 0.0f;
                    JB_NavResetBoxTrap(b, bot_ent->s.origin);
                }
            }
        }
        if (!defender_holding)
        {
        vec3_t next_guard;
        int my_team = bot_ent->client->pers.team;
        b->explore_lock_until = 0.0f;
        JB_NavBlacklistGoal(b, -1, NULL, b->goal_pos, 22.0f);
        if (jb_pick_safe_guard_pos(bot_ent, b, my_team, next_guard))
        {
            /* Continue same JB_GOAL_BM_DEFEND_SAFE macro objective at next perimeter post (no spurious switch!) */
            VectorCopy(next_guard, b->goal_pos);
            VectorCopy(next_guard, steer_target);
            has_steer_target = true;
            b->goal_start_time = level.time;
            b->next_path_time = 0.0f;
            b->path_len = 0;
            b->path_idx = 0;
        }
        else
        {
            b->goal_lock_until = 0.0f;
            b->next_goal_time = 0.0f;
        }
        JB_NavSteer(bot_ent, b, dt, steer_target, has_steer_target, ucmd, wish_move);
        }
    }
    /* Sustained Crash defensive hold ("Hold this ground" / bomb site anchor / defuse cover):
     * Actually hold ground at the defensive post while anchor_hold_until is active! */
    else if ((b->goal_type == JB_GOAL_CR_HOLD_SITE ||
              b->goal_type == JB_GOAL_CR_GUARD_BOMB ||
              b->goal_type == JB_GOAL_CR_COVER_DEFUSE) &&
             !b->enemy && !nav_overridden &&
             level.time < b->anchor_hold_until &&
             VectorDistance(bot_ent->s.origin, b->goal_pos) < 110.0f)
    {
        defender_holding = true;
        ucmd->forwardmove = 0;
        ucmd->sidemove = 0;
        ucmd->upmove = (b->profile.crouch_rate >= 0.48f) ? -400 : 0;
        b->stuck_ref_time = level.time;
        b->stuck_accum = 0.0f;
        JB_NavResetBoxTrap(b, bot_ent->s.origin);
        JB_NavResetMacroLoop(b, bot_ent->s.origin);
    }
    else
    {
        if (b->goal_type == JB_GOAL_BM_DEFEND_SAFE)
            b->explore_lock_until = 0.0f;
        if (b->goal_type != JB_GOAL_BM_ANCHOR &&
            b->goal_type != JB_GOAL_CR_HOLD_SITE &&
            b->goal_type != JB_GOAL_CR_GUARD_BOMB &&
            b->goal_type != JB_GOAL_CR_COVER_DEFUSE)
            b->anchor_hold_until = 0.0f;
        JB_NavSteer(bot_ent, b, dt, steer_target, has_steer_target, ucmd, wish_move);
    }

    /* Even while idling/holding/waiting on a lift, NEVER stand motionless underneath a descending crusher! */
    if ((holding_for_crusher || waiting_elevator || defender_holding) && JB_BehavEnabled(JB_BEHAV_MOVE))
    {
        vec3_t evade_dir;
        float evade_spd = 0.0f;
        VectorClear(evade_dir);
        if (JB_NavAvoidCrusher(bot_ent, b, evade_dir, &evade_spd) && evade_spd > 10.0f)
        {
            vec3_t vang, fwd_e, right_e;
            VectorSet(vang, 0.0f, b->cur_angles[YAW], 0.0f);
            AngleVectors(vang, fwd_e, right_e, NULL);
            fwd_e[2] = 0.0f; VectorNormalize(fwd_e);
            right_e[2] = 0.0f; VectorNormalize(right_e);
            ucmd->forwardmove = (short)(DotProduct(evade_dir, fwd_e) * evade_spd);
            ucmd->sidemove = (short)(DotProduct(evade_dir, right_e) * evade_spd);
            VectorCopy(evade_dir, wish_move);
            defender_holding = false;
        }
    }

    /* Anti-body-block yielding for human teammates carrying a bag (< 140u) + corridor anti-clumping (< 150u) */
    if (!holding_for_crusher && !waiting_elevator && !defender_holding &&
        teamplay && teamplay->value && bot_ent->groundentity && JB_BehavEnabled(JB_BEHAV_MOVE))
    {
        int ti, mc = maxclients ? (int)maxclients->value : 0;
        vec3_t fwd_b, right_b;
        AngleVectors(b->cur_angles, fwd_b, right_b, NULL);
        fwd_b[2] = 0.0f; VectorNormalize(fwd_b);
        right_b[2] = 0.0f; VectorNormalize(right_b);

        for (ti = 0; ti < mc && ti < MAX_CLIENTS; ti++)
        {
            edict_t *tm = g_edicts + 1 + ti;
            vec3_t to_tm;
            float d_tm;
            if (tm == bot_ent || !tm->inuse || !tm->client || tm->deadflag)
                continue;
            if (tm->client->pers.team != bot_ent->client->pers.team)
                continue;
            d_tm = VectorDistance(bot_ent->s.origin, tm->s.origin);
            if (d_tm > 155.0f || d_tm < 1.0f)
                continue;
            VectorSubtract(tm->s.origin, bot_ent->s.origin, to_tm);
            to_tm[2] = 0.0f;
            VectorNormalize(to_tm);

            /* Explicit doorway/stair yield for a human bag-carrier OR Crash VIP (< 140u) */
            if (((!JB_IsBot(tm) && (tm->client->pers.bagcash >= 40 || tm->client->pers.currentcash >= 60)) ||
                 JB_CrashIsVIP(tm)) &&
                d_tm < 140.0f)
            {
                float side_dot = DotProduct(to_tm, right_b);
                float away;
                if (level.time < b->yield_side_until && b->yield_side != 0.0f)
                {
                    away = b->yield_side;
                }
                else
                {
                    if (fabsf(side_dot) < 0.12f)
                        away = (b->yield_side != 0.0f) ? b->yield_side : -1.0f;
                    else
                        away = (side_dot > 0.0f) ? -1.0f : 1.0f;
                    b->yield_side = away;
                    b->yield_side_until = level.time + 0.65f;
                }
                ucmd->sidemove = (short)(away * 240.0f);
                if (DotProduct(to_tm, fwd_b) > 0.35f)
                    ucmd->forwardmove = (short)(-120.0f);
                break;
            }
            /* Mild anti-clumping lane spacing when stacked behind a teammate in the same corridor */
            if (d_tm < 130.0f && DotProduct(to_tm, fwd_b) > 0.55f)
            {
                float side_dot = DotProduct(to_tm, right_b);
                float away;
                int sm;
                if (level.time < b->yield_side_until && b->yield_side != 0.0f)
                {
                    away = b->yield_side;
                }
                else
                {
                    if (fabsf(side_dot) < 0.12f)
                        away = (b->yield_side != 0.0f) ? b->yield_side : -1.0f;
                    else
                        away = (side_dot > 0.0f) ? -1.0f : 1.0f;
                    b->yield_side = away;
                    b->yield_side_until = level.time + 0.65f;
                }
                sm = (int)ucmd->sidemove + (int)(away * 105.0f);
                if (sm > 400) sm = 400;
                if (sm < -400) sm = -400;
                ucmd->sidemove = (short)sm;
                break;
            }
        }
    }

    /* Detect general closed ACTIVATE_GENERAL doors, generalized switch-gates (e.g. dukeburger force-field!),
     * and low-HP func_explosive breakables ahead of PRE-FEELER steer_dir! */
    if (JB_BehavEnabled(JB_BEHAV_DOORS) && !holding_for_crusher && !b->activate_target && level.time >= b->next_activate_time)
    {
        edict_t *bdoor = NULL;
        edict_t *bbrk = NULL;
        vec3_t bcenter, steer_dir;
        int bsafe = -1, bgate = -1;
        VectorClear(steer_dir);
        if (has_steer_target)
        {
            VectorSubtract(steer_target, bot_ent->s.origin, steer_dir);
            steer_dir[2] = 0.0f;
            if (VectorLength(steer_dir) > 4.0f)
                VectorNormalize(steer_dir);
        }
        else if (VectorLength(b->explore_dir) > 0.1f)
        {
            VectorCopy(b->explore_dir, steer_dir);
        }
        if (JB_NavFindBlockingDoor(bot_ent, b, steer_dir, wish_move, &bdoor, bcenter, &bsafe) && bdoor)
        {
#ifdef JB_MOD_CRASH
            if (bdoor->key == -1 && JB_CrashCheckLockedDoor(bot_ent, b, bdoor))
            {
                /* Locked Crash door -> redirected to its trigger_unlock panel! */
            }
            else
#endif
            if (bsafe < 0)
            {
                b->activate_target = bdoor;
                VectorCopy(bcenter, b->activate_pos);
                b->activate_until = level.time + 0.90f;
            }
            else if (level.time < b->switch_hold_until)
            {
                b->switch_hold_until = 0.0f;
            }
        }
        else if (b->gate_idx < 0 && (bgate = JB_NavFindBlockingSwitchGate(bot_ent, steer_dir, wish_move)) >= 0)
        {
            b->gate_idx = bgate;
            b->gate_hold_until = level.time + 8.0f;
            b->next_path_time = 0.0f;
        }
        else if (!b->enemy && !b->breakable_target &&
                 JB_NavFindBlockingBreakableEx(bot_ent, b, steer_dir, wish_move, &bbrk, bcenter) && bbrk)
        {
            b->breakable_target = bbrk;
            VectorCopy(bcenter, b->breakable_pos);
            b->breakable_until = level.time + 3.6f;
        }
    }

    /* Detect a slow sliding/swinging func_door already opening right ahead (e.g. bom_ge_bunker_b3 jail cells)
     * so bots wait calmly aligned with the doorway gap instead of sliding into adjacent bars or re-toggling it! */
    if (JB_BehavEnabled(JB_BEHAV_DOORS) && !holding_for_crusher && !b->activate_target &&
        (!b->opening_door_target || !b->opening_door_target->inuse || level.time >= b->opening_door_until))
    {
        edict_t *odoor = NULL;
        vec3_t ocenter, steer_dir;
        VectorClear(steer_dir);
        if (has_steer_target)
        {
            VectorSubtract(steer_target, bot_ent->s.origin, steer_dir);
            steer_dir[2] = 0.0f;
            if (VectorLength(steer_dir) > 4.0f)
                VectorNormalize(steer_dir);
        }
        else if (VectorLength(b->explore_dir) > 0.1f)
        {
            VectorCopy(b->explore_dir, steer_dir);
        }
        if (JB_NavFindOpeningDoorAhead(bot_ent, b, steer_dir, wish_move, &odoor, ocenter) && odoor)
        {
            b->opening_door_target = odoor;
            VectorCopy(ocenter, b->opening_door_pos);
            b->opening_door_until = level.time + 2.6f;
        }
    }

    /* Even while next_activate_time is cooling down (or when stuck against a barricade/grate like vip_felicity!),
     * still detect blocking func_explosive entities immediately! */
    if (JB_BehavEnabled(JB_BEHAV_DOORS) && !holding_for_crusher && !b->enemy && !b->breakable_target &&
        (level.time < b->next_activate_time || b->stuck_accum > 0.20f))
    {
        edict_t *bbrk = NULL;
        vec3_t bcenter, steer_dir;
        VectorClear(steer_dir);
        if (has_steer_target)
        {
            VectorSubtract(steer_target, bot_ent->s.origin, steer_dir);
            steer_dir[2] = 0.0f;
            if (VectorLength(steer_dir) > 4.0f)
                VectorNormalize(steer_dir);
        }
        else if (VectorLength(b->explore_dir) > 0.1f)
        {
            VectorCopy(b->explore_dir, steer_dir);
        }
        if (JB_NavFindBlockingBreakableEx(bot_ent, b, steer_dir, wish_move, &bbrk, bcenter) && bbrk)
        {
            b->breakable_target = bbrk;
            VectorCopy(bcenter, b->breakable_pos);
            b->breakable_until = level.time + 3.6f;
        }
    }

    /* Waiting to line up, activate, shoot a blocking func_explosive, or step through a just-opened door is NOT wall-stuck!
     * Note: Crash 0.6d Round 2+ respawned func_explosive entities keep negative overkill health while SOLID_BSP + DAMAGE_YES. */
    if ((b->activate_target && b->activate_target->inuse && level.time < b->activate_until) ||
        (b->opening_door_target && b->opening_door_target->inuse && level.time < b->opening_door_until) ||
        (b->breakable_target && b->breakable_target->inuse &&
         b->breakable_target->solid != SOLID_NOT && !(b->breakable_target->svflags & SVF_NOCLIENT) &&
         b->breakable_target->takedamage != DAMAGE_NO &&
         ((b->breakable_target->classname && strcmp(b->breakable_target->classname, "func_explosive") == 0) ||
          b->breakable_target->health > 0) &&
         level.time < b->breakable_until) ||
        (b->next_activate_time > 0.0f && level.time < b->next_activate_time + 0.30f))
    {
        b->stuck_ref_time = level.time;
        b->stuck_accum = 0.0f;
        JB_NavResetBoxTrap(b, bot_ent->s.origin);
    }

    /* Slow smoothly while lining up the 18 deg cone on a wall func_button so we never sprint past it */
    if (b->activate_target && b->activate_target->inuse && b->activate_target->classname &&
        strcmp(b->activate_target->classname, "func_button") == 0 &&
        VectorDistance(bot_ent->s.origin, b->activate_pos) < 130.0f)
    {
        ucmd->forwardmove = (short)(ucmd->forwardmove * 0.35f);
        ucmd->sidemove = (short)(ucmd->sidemove * 0.35f);
    }
    else if (b->activate_target && b->activate_target->inuse && b->activate_target->classname &&
             (strcmp(b->activate_target->classname, "func_door") == 0 ||
              strcmp(b->activate_target->classname, "func_door_rotating") == 0) &&
             bot_ent->groundentity && !b->enemy && JB_BehavEnabled(JB_BEHAV_MOVE))
    {
        /* Center cleanly on closed func_door (e.g. jail cell door beside transparent b_bars) instead of sliding into bars */
        vec3_t to_d, vang, fwd_d, right_d;
        float dd2d;
        VectorSubtract(b->activate_pos, bot_ent->s.origin, to_d);
        to_d[2] = 0.0f;
        dd2d = VectorLength(to_d);
        if (dd2d > 4.0f && dd2d < 130.0f)
        {
            float spd = (dd2d > 68.0f) ? 200.0f : ((dd2d < 34.0f) ? -120.0f : 0.0f);
            VectorScale(to_d, 1.0f / dd2d, to_d);
            VectorSet(vang, 0.0f, b->cur_angles[YAW], 0.0f);
            AngleVectors(vang, fwd_d, right_d, NULL);
            fwd_d[2] = 0.0f; VectorNormalize(fwd_d);
            right_d[2] = 0.0f; VectorNormalize(right_d);
            ucmd->forwardmove = (short)(DotProduct(to_d, fwd_d) * spd);
            ucmd->sidemove = (short)(DotProduct(to_d, right_d) * spd);
            if (ucmd->upmove > 0) ucmd->upmove = 0;
        }
    }

    /* Calmly wait aligned with a slow opening func_door, then walk straight through the cleared doorway gap! */
    if (b->opening_door_target)
    {
        edict_t *od = b->opening_door_target;
        edict_t *dm = (od->inuse && od->teammaster && od->teammaster->inuse) ? od->teammaster : od;
        vec3_t to_gap;
        float d_gap;
        qboolean start_open, is_opening, is_open;
        int st;

        if (!od->inuse || level.time >= b->opening_door_until || b->activate_target)
        {
            b->opening_door_target = NULL;
        }
        else
        {
            start_open = (dm->spawnflags & DOOR_START_OPEN) ? true : false;
            st = dm->moveinfo.state;
            is_opening = ((!start_open && st == STATE_UP) || (start_open && st == STATE_DOWN)) ? true : false;
            is_open = ((!start_open && st == STATE_TOP) || (start_open && st == STATE_BOTTOM)) ? true : false;
            VectorSubtract(b->opening_door_pos, bot_ent->s.origin, to_gap);
            to_gap[2] = 0.0f;
            d_gap = VectorLength(to_gap);

            /* Release once closed, too far, or once our goal is behind the doorway (we crossed through or changed mind!) */
            if ((!is_opening && !is_open) || d_gap > 155.0f || fabsf(b->opening_door_pos[2] - (bot_ent->s.origin[2] + 18.0f)) > 96.0f)
            {
                b->opening_door_target = NULL;
            }
            else if (has_steer_target)
            {
                vec3_t to_st;
                VectorSubtract(steer_target, bot_ent->s.origin, to_st);
                to_st[2] = 0.0f;
                if (VectorLength(to_st) > 16.0f && d_gap > 16.0f &&
                    (to_st[0] * to_gap[0] + to_st[1] * to_gap[1]) < 0.0f)
                {
                    b->opening_door_target = NULL;
                }
            }

            if (b->opening_door_target && bot_ent->groundentity && !b->enemy && JB_BehavEnabled(JB_BEHAV_MOVE))
            {
                vec3_t dir_g, vang, fwd_g, right_g;
                VectorSet(vang, 0.0f, b->cur_angles[YAW], 0.0f);
                AngleVectors(vang, fwd_g, right_g, NULL);
                fwd_g[2] = 0.0f; VectorNormalize(fwd_g);
                right_g[2] = 0.0f; VectorNormalize(right_g);

                if (d_gap > 4.0f)
                {
                    VectorScale(to_gap, 1.0f / d_gap, dir_g);
                    if (is_opening)
                    {
                        /* Wait politely ~42..56u in front of the opening gap instead of wall-sliding into jail bars! */
                        float spd = (d_gap > 58.0f) ? 160.0f : ((d_gap < 30.0f) ? -140.0f : 0.0f);
                        ucmd->forwardmove = (short)(DotProduct(dir_g, fwd_g) * spd);
                        ucmd->sidemove = (short)(DotProduct(dir_g, right_g) * spd);
                        if (ucmd->upmove > 0) ucmd->upmove = 0;
                        VectorCopy(dir_g, wish_move);
                    }
                    else if (is_open)
                    {
                        /* Doorway is open -> walk decisively straight through the gap center! */
                        if (d_gap < 22.0f)
                        {
                            b->opening_door_target = NULL;
                        }
                        else
                        {
                            ucmd->forwardmove = (short)(DotProduct(dir_g, fwd_g) * 340.0f);
                            ucmd->sidemove = (short)(DotProduct(dir_g, right_g) * 340.0f);
                            if (ucmd->upmove > 0) ucmd->upmove = 0;
                            VectorCopy(dir_g, wish_move);
                        }
                    }
                }
                else if (is_open)
                {
                    b->opening_door_target = NULL;
                }
            }
        }
    }

    /* Opportunistic defensive shoot-to-close crusher/door denial (e.g. team_embm_b10) */
    if (!JB_IsExplorePacifist())
        jb_try_plan_denial_shot(bot_ent, b);

    /* 5. Combat weapon selection, smooth aim, firing & combat strafing */
    if (b->denial_target && b->denial_target->inuse && level.time < b->denial_until)
    {
        /* Brake cleanly while grounded during the brief (<1.25s) aim-and-shoot denial window so the bot
         * stays locked on its verified LOS sightline to the narrow 15u crusher button rim (*32/*19)! */
        if (bot_ent->groundentity)
        {
            ucmd->forwardmove = 0;
            ucmd->sidemove = 0;
            b->stuck_ref_time = level.time;
            b->stuck_accum = 0.0f;
            JB_NavResetBoxTrap(b, bot_ent->s.origin);
        }
        /* Keep currently-held ready ranged weapon steady (avoid 0.8s swap delay!) for instant crusher denial! */
        if (!bot_ent->client->pers.weapon || !bot_ent->client->pers.weapon->pickup_name ||
            !strcmp(bot_ent->client->pers.weapon->pickup_name, "Pipe") ||
            !strcmp(bot_ent->client->pers.weapon->pickup_name, "Crowbar") ||
            !strcmp(bot_ent->client->pers.weapon->pickup_name, "FlameThrower") ||
            !strcmp(bot_ent->client->pers.weapon->pickup_name, "FreezeThrower"))
        {
            JB_CombatSelectWeapon(bot_ent, b, VectorDistance(bot_ent->s.origin, b->denial_pos));
        }
    }
    else if (b->enemy)
    {
        float edist = VectorDistance(bot_ent->s.origin, b->enemy->s.origin);
        JB_CombatSelectWeapon(bot_ent, b, edist);
        /* While climbing a ladder, executing a water-jump bank vault, or diving/exiting an opaque-water escape,
         * keep cmd->angles facing rungs/lip/swim lane! */
        if (!((b->water_escape_active && b->water_escape_phase >= JB_WESC_SUBMERGED) ||
              (b->ladder_time > 0.0f && (level.time - b->ladder_time) <= 0.05f &&
               (JB_NavEntInDeepWater(bot_ent) || b->water_exit_idx >= 0 || b->enemy_lost_time > 0.0f)) ||
              (b->waterjump_time > 0.0f && (level.time - b->waterjump_time) <= 0.05f)))
        {
            JB_CombatAimAndFire(bot_ent, b, dt, ucmd);
            JB_CombatMoveModifier(bot_ent, b, dt, ucmd);
        }
    }
    else if (!JB_IsExplorePacifist())
    {
        /* Out of combat: hold best preferred weapon ready */
        JB_CombatSelectWeapon(bot_ent, b, b->profile.engage_dist);
    }

    /* Proactive out-of-combat reloading (<45% clip when safe) & emergency dry-clip quick-swap mid-duel! */
    if (bot_ent->client->pers.weapon && !b->cr_planting && !b->cr_defusing)
    {
        int ci = QweryClipIndex(bot_ent->client->pers.weapon);
        const char *wn = bot_ent->client->pers.weapon->pickup_name;
        int max_clip = 0;
        if (wn)
        {
            if (!Q_stricmp(wn, "Heavy machinegun")) max_clip = 30;
            else if (!Q_stricmp(wn, "Tommygun"))    max_clip = 50;
            else if (!Q_stricmp(wn, "Shotgun"))     max_clip = 8;
            else if (!Q_stricmp(wn, "Bazooka"))     max_clip = 5;
            else if (!Q_stricmp(wn, "Grenade Launcher")) max_clip = 3;
            else if (!Q_stricmp(wn, "Pistol") || !Q_stricmp(wn, "SPistol")) max_clip = 10;
            else if (!Q_stricmp(wn, "m4a1") || !Q_stricmp(wn, "dragunov")) max_clip = 24;
            else if (!Q_stricmp(wn, "mp5") || !Q_stricmp(wn, "uzi")) max_clip = 36;
            else if (!Q_stricmp(wn, "awsm") || !Q_stricmp(wn, "msg90")) max_clip = 5;
            else if (!Q_stricmp(wn, "desert"))      max_clip = 7;
        }

        if (ci != CLIP_NONE && max_clip > 0)
        {
            int cur_clip = bot_ent->client->pers.weapon_clip[ci];
            int ws = bot_ent->client->weaponstate;

            if (cur_clip == 0)
            {
                /* Mid-duel against close live threat (< 320u): skilled bots quick-swap to a loaded backup
                 * firearm when allowed by server rules, with a long enough cooldown so they NEVER
                 * cancel-swap-ping-pong back into an unfinished reload! */
                qboolean can_swap_now = (ws == WEAPON_READY ||
                                         ((ws == WEAPON_RELOADING || ws == WEAPON_RELOAD_CYCLE) &&
                                          sv_reload_cancel && sv_reload_cancel->value > 0)) ? true : false;
                qboolean did_quick_swap = false;
                if (can_swap_now && level.time >= b->next_weap_switch &&
                    b->enemy && b->enemy_lost_time <= 0.0f &&
                    JB_GetPersonaModeSkill(&b->profile, jb_is_bagman()) >= 0.90f &&
                    VectorDistance(bot_ent->s.origin, b->enemy->s.origin) < 320.0f)
                {
#ifdef JB_MOD_CRASH
                    static const char *backups[] = { "mp5", "uzi", "m4a1", "dragunov", "Shotgun", "Pistol" };
#else
                    static const char *backups[] = { "Shotgun", "Tommygun", "Heavy machinegun", "Bazooka", "FlameThrower", "Pistol" };
#endif
                    int bi;
                    for (bi = 0; bi < 6; bi++)
                    {
                        gitem_t *bit = FindItem((char *)backups[bi]);
                        int bci;
                        if (!bit || bit == bot_ent->client->pers.weapon)
                            continue;
                        if (bot_ent->client->pers.inventory[ITEM_INDEX(bit)] <= 0)
                            continue;
                        bci = QweryClipIndex(bit);
                        if (bci != CLIP_NONE)
                        {
                            if (bot_ent->client->pers.weapon_clip[bci] <= 0)
                                continue;
                        }
                        else if (JB_MOD_IS_CRASH())
                        {
                            continue;
                        }
                        else if (bit->ammo && bit->ammo[0])
                        {
                            gitem_t *bam = FindItem(bit->ammo);
                            if (!bam || bot_ent->client->pers.inventory[ITEM_INDEX(bam)] <= 0)
                                continue;
                        }
                        if (bit->use)
                        {
                            bit->use(bot_ent, bit);
                            b->next_weap_switch = level.time + 2.60f;
                            did_quick_swap = true;
                            break;
                        }
                    }
                }
                if (!did_quick_swap && JB_BotShouldRequestReload(bot_ent, true))
                {
                    bot_ent->client->reload_weapon = true;
                }
            }
            else if (!JB_IsExplorePacifist() && !b->enemy && !b->breakable_target &&
                     (level.time - b->enemy_seen_time) > 2.5f &&
                     JB_BotShouldRequestReload(bot_ent, false))
            {
                /* Safe out-of-combat top-off reload (< 45% clip) */
                bot_ent->client->reload_weapon = true;
            }
        }
    }

    /* 6. Unified Human Gaze & Threat-Anticipation Controller + Critically-Damped Angle Smoothing */
    jb_update_gaze(bot_ent, b, steer_target, has_steer_target, wish_move, defender_holding);
    {
        float eff_skill = JB_GetPersonaModeSkill(&b->profile, jb_is_bagman()) * b->skill_mult * (jb_skill ? jb_skill->value : 1.0f);
        float max_turn = b->profile.aim_turn_speed * (0.75f + 0.35f * eff_skill);
        if (max_turn < 220.0f) max_turn = 220.0f;
        if (max_turn > 520.0f) max_turn = 520.0f;
        if (JB_BehavEnabled(JB_BEHAV_AIM))
            JB_SmoothAnglesEx(b, dt, b->gaze_mode, max_turn);
    }

    /* Execute smashing blocking func_explosive / shootable switch-gate button once aligned! */
    {
        qboolean pacifist_break_ok = false;
        if (b->breakable_target)
        {
            qboolean is_fexp = (b->breakable_target->classname &&
                                strcmp(b->breakable_target->classname, "func_explosive") == 0) ? true : false;
            if (!b->breakable_target->inuse || b->breakable_target->solid == SOLID_NOT ||
                (b->breakable_target->svflags & SVF_NOCLIENT) ||
                b->breakable_target->takedamage == DAMAGE_NO ||
                (!is_fexp && b->breakable_target->health <= 0) ||
                level.time >= b->breakable_until || b->enemy)
            {
                b->breakable_target = NULL;
            }
            else if (JB_BehavEnabled(JB_BEHAV_DOORS))
            {
                vec3_t eye, dir_b, ang_b, fwd_aim, aim_end;
                float dist_b, dist2d_b, safe_blast_d, max_brk_d;
                qboolean floor_underfoot, hold_for_blast;
                trace_t tr_aim;
                VectorCopy(bot_ent->s.origin, eye);
                eye[2] += (bot_ent->viewheight > 4) ? (float)bot_ent->viewheight : 22.0f;
                VectorSubtract(b->breakable_pos, eye, dir_b);
                dist_b = VectorLength(dir_b);
                dist2d_b = sqrtf(dir_b[0] * dir_b[0] + dir_b[1] * dir_b[1]);
                floor_underfoot = (b->breakable_pos[2] < bot_ent->s.origin[2] - 8.0f && dist2d_b < 56.0f) ? true : false;
                safe_blast_d = (b->breakable_target->dmg > 0) ? ((float)b->breakable_target->dmg + 72.0f) : 0.0f;
                if (safe_blast_d > 0.0f && safe_blast_d < 135.0f) safe_blast_d = 135.0f;
                if (safe_blast_d > 340.0f) safe_blast_d = 340.0f;
                max_brk_d = (safe_blast_d > 200.0f) ? (safe_blast_d + 100.0f) : 280.0f;
                hold_for_blast = (b->breakable_target->dmg >= 60 && dist_b < safe_blast_d) ? true : false;

                if (dist_b > max_brk_d)
                {
                    b->breakable_target = NULL;
                }
                else
                {
                    /* Stand well back from explosive barricades/crates (dmg > 0) or hold steady over a floor grate! */
                    if (bot_ent->groundentity)
                    {
                        if (safe_blast_d > 0.0f && dist_b < safe_blast_d)
                        {
                            ucmd->forwardmove = -300;
                            ucmd->sidemove = 0;
                        }
                        else if (floor_underfoot)
                        {
                            ucmd->forwardmove = 0;
                            ucmd->sidemove = 0;
                        }
                        else if (dist_b < 96.0f)
                        {
                            ucmd->forwardmove = (short)(ucmd->forwardmove * 0.25f);
                            ucmd->sidemove = (short)(ucmd->sidemove * 0.25f);
                        }
                    }

                    /* Hold a safe bullet gun if available (never shoot a grate with bomb/defuse/throwable!) */
                    if (bot_ent->client->pers.weapon && bot_ent->client->pers.weapon->pickup_name)
                    {
                        const char *wn = bot_ent->client->pers.weapon->pickup_name;
                        if (!strcmp(wn, "bomb") || !strcmp(wn, "defuse") ||
                            !Q_stricmp(wn, "grenade") || !Q_stricmp(wn, "molotov") ||
                            ((!strcmp(wn, "Pipe") || !strcmp(wn, "Crowbar")) && JB_BotHasRealWeapon(bot_ent)))
                        {
                            b->next_weap_switch = 0.0f;
                            JB_CombatSelectWeapon(bot_ent, b, (dist_b > 180.0f) ? dist_b : 220.0f);
                        }
                    }

                    vectoangles(dir_b, ang_b);
                    while (ang_b[PITCH] > 180.0f)  ang_b[PITCH] -= 360.0f;
                    while (ang_b[PITCH] < -180.0f) ang_b[PITCH] += 360.0f;

                    /* Verify live crosshair hit OR angular alignment (relaxing yaw singularity when looking straight down!) */
                    AngleVectors(b->cur_angles, fwd_aim, NULL, NULL);
                    VectorMA(eye, 280.0f, fwd_aim, aim_end);
                    tr_aim = gi.trace(eye, vec3_origin, vec3_origin, aim_end, bot_ent, MASK_SHOT | MASK_ALPHA);

                    if (!hold_for_blast &&
                        (tr_aim.ent == b->breakable_target ||
                         (fabsf(ang_b[PITCH] - b->cur_angles[PITCH]) < 18.0f &&
                          (fabsf(ang_b[PITCH]) >= 68.0f ||
                           fabsf(JB_AngleDiff(ang_b[YAW], b->cur_angles[YAW])) < 16.0f))))
                    {
                        if (JB_IsExplorePacifist())
                        {
                            /* In pacifist mode ONLY break a passage-blocking func_explosive when ZERO players are in line of fire! */
                            if (is_fexp)
                            {
                                trace_t tr_pac = gi.trace(eye, vec3_origin, vec3_origin, b->breakable_pos, bot_ent, MASK_SHOT | MASK_ALPHA);
                                if (!tr_pac.ent || !tr_pac.ent->client)
                                {
                                    ucmd->buttons |= BUTTON_ATTACK;
                                    pacifist_break_ok = true;
                                }
                            }
                        }
                        else
                        {
                            ucmd->buttons |= BUTTON_ATTACK;
                        }
                    }
                }
            }
        }
        if (JB_IsExplorePacifist() && !pacifist_break_ok)
            ucmd->buttons &= ~BUTTON_ATTACK;
    }

    /* Admin/Debug Sandbox Puppet Overrides (jb_test do <target> pace/crouch/fire_burst) */
    if (b->test_pace_mode != JB_PACE_NORMAL && level.time < b->test_pace_until)
    {
        if (b->test_pace_mode == JB_PACE_RUN)
        {
            ucmd->forwardmove = 380;
            ucmd->sidemove = 0;
        }
        else if (b->test_pace_mode == JB_PACE_WALK)
        {
            ucmd->forwardmove = 180;
            ucmd->sidemove = 0;
        }
        else if (b->test_pace_mode == JB_PACE_STRAFE)
        {
            ucmd->forwardmove = 0;
            ucmd->sidemove = (short)(b->strafe_dir * 320.0f);
        }
        else if (b->test_pace_mode == JB_PACE_FOLLOW_ME && b->test_follow_ent && b->test_follow_ent->inuse)
        {
            vec3_t to_f;
            float df = VectorDistance(bot_ent->s.origin, b->test_follow_ent->s.origin);
            if (df > 120.0f)
            {
                VectorSubtract(b->test_follow_ent->s.origin, bot_ent->s.origin, to_f);
                to_f[2] = 0.0f;
                if (VectorLength(to_f) > 8.0f)
                {
                    VectorNormalize(to_f);
                    b->ideal_angles[YAW] = JB_AngleMod(vectoyaw(to_f));
                    ucmd->forwardmove = 320;
                    ucmd->sidemove = 0;
                }
            }
            else
            {
                ucmd->forwardmove = 0;
                ucmd->sidemove = 0;
            }
        }
    }
    else if (b->test_pace_mode != JB_PACE_NORMAL)
    {
        b->test_pace_mode = JB_PACE_NORMAL;
    }
    if (level.time < b->test_force_crouch_until)
        ucmd->upmove = -200;
    if (!JB_IsExplorePacifist() && level.time < b->test_force_fire_until)
        ucmd->buttons |= BUTTON_ATTACK;

    /* 6b. Execute real Cmd_Activate_f once smoothed gaze aligns within Cmd_Activate_f's 18.2 deg cone (dot > 0.95)! */
    if (b->activate_target)
    {
        if (!b->activate_target->inuse || level.time >= b->activate_until)
        {
            b->activate_target = NULL;
        }
        else if (level.time >= b->next_activate_time)
        {
            vec3_t eye, fwd, to_t, dest;
            float dist_a, dot_a;
            trace_t tr_dir, tr_los;
            edict_t *at = b->activate_target;
            qboolean is_btn = (at->classname && strcmp(at->classname, "func_button") == 0) ? true : false;
            qboolean is_door = (at->classname &&
                                (strcmp(at->classname, "func_door") == 0 ||
                                 strcmp(at->classname, "func_door_rotating") == 0)) ? true : false;
            qboolean strict_los = (is_btn && at->target && Q_stricmp(at->target, "safe2") == 0) ? true : false;

            /* Never re-activate a door that is already opening or open (prevents toggle-closing in Crash/KPX!) */
            if (is_door)
            {
                edict_t *dm = (at->teammaster && at->teammaster->inuse) ? at->teammaster : at;
                qboolean start_open = (dm->spawnflags & DOOR_START_OPEN) ? true : false;
                int dst = dm->moveinfo.state;
                qboolean already_opening_or_open = ((!start_open && (dst == STATE_UP || dst == STATE_TOP)) ||
                                                    (start_open && (dst == STATE_DOWN || dst == STATE_BOTTOM))) ? true : false;
                if (already_opening_or_open)
                {
                    b->opening_door_target = at;
                    VectorCopy(b->activate_pos, b->opening_door_pos);
                    b->opening_door_until = level.time + 2.6f;
                    b->activate_target = NULL;
                    goto skip_activate_exec;
                }
            }

            VectorCopy(bot_ent->s.origin, eye);
            eye[2] += (bot_ent->viewheight > 4) ? (float)bot_ent->viewheight : 22.0f;
            dist_a = VectorDistance(bot_ent->s.origin, b->activate_pos);
            AngleVectors(b->cur_angles, fwd, NULL, NULL);
            VectorSubtract(b->activate_pos, eye, to_t);
            if (VectorLength(to_t) > 1.0f)
                VectorNormalize(to_t);
            dot_a = DotProduct(fwd, to_t);

            VectorMA(eye, 192.0f, fwd, dest);
            tr_dir = gi.trace(eye, vec3_origin, vec3_origin, dest, bot_ent, MASK_SOLID);
            tr_los = gi.trace(eye, vec3_origin, vec3_origin, b->activate_pos, bot_ent, MASK_SOLID);

            if (dist_a < 186.0f &&
                (tr_dir.ent == at || (dot_a > 0.955f && (!strict_los || tr_los.ent == at))))
            {
                int old_st = at->moveinfo.state;
                float old_nt = at->nextthink;

                /* Sync smoothed cur_angles into v_angle & ps.viewangles so Cmd_Activate_f sees exact live aim! */
                VectorCopy(b->cur_angles, bot_ent->client->v_angle);
                VectorCopy(b->cur_angles, bot_ent->client->ps.viewangles);
                Cmd_Activate_f(bot_ent);

                if (at->moveinfo.state != old_st || at->nextthink > old_nt || (at->activate_flags & ACTIVATE_AND_OPEN) ||
                    (is_btn && at->moveinfo.state != STATE_BOTTOM))
                {
                    if (is_btn)
                    {
                        if (at->moveinfo.state != old_st || at->nextthink > old_nt)
                            b->switches_activated++;
                        b->switch_safe_idx = -1;
                        b->switch_opener_idx = -1;
                        b->switch_hold_until = level.time + 7.5f;
                        b->next_path_time = 0.0f;
                    }
                    else
                    {
                        b->doors_activated++;
                        if (is_door)
                        {
                            b->opening_door_target = at;
                            VectorCopy(b->activate_pos, b->opening_door_pos);
                            b->opening_door_until = level.time + 2.6f;
                        }
                    }
                    b->activate_target = NULL;
                }
                b->next_activate_time = level.time + 0.45f;
            }
            skip_activate_exec:;
        }
    }

    /* 6c. Execute defensive shoot-to-close crusher/door denial shot once aligned! */
    if (b->denial_target)
    {
        if (!b->denial_target->inuse || b->denial_target->takedamage != DAMAGE_YES || level.time >= b->denial_until)
        {
            b->denial_target = NULL;
        }
        else
        {
            vec3_t eye, dir_d, ang_d, fwd_d, dest_d;
            float dy_d, dp_d;
            trace_t tr_d, tr_aim;
            VectorCopy(bot_ent->s.origin, eye);
            eye[2] += (bot_ent->viewheight > 4) ? (float)bot_ent->viewheight : 22.0f;
            VectorSubtract(b->denial_pos, eye, dir_d);
            vectoangles(dir_d, ang_d);
            while (ang_d[PITCH] > 180.0f)  ang_d[PITCH] -= 360.0f;
            while (ang_d[PITCH] < -180.0f) ang_d[PITCH] += 360.0f;
            dy_d = fabsf(JB_AngleDiff(ang_d[YAW], b->cur_angles[YAW]));
            dp_d = fabsf(ang_d[PITCH] - b->cur_angles[PITCH]);
            AngleVectors(b->cur_angles, fwd_d, NULL, NULL);
            VectorMA(eye, 2150.0f, fwd_d, dest_d);
            tr_aim = gi.trace(eye, vec3_origin, vec3_origin, dest_d, bot_ent, MASK_SHOT);
            if (tr_aim.ent == b->denial_target || (dy_d < 5.0f && dp_d < 5.0f))
            {
                tr_d = gi.trace(eye, vec3_origin, vec3_origin, b->denial_pos, bot_ent, MASK_SHOT);
                if (tr_aim.ent == b->denial_target || tr_d.ent == b->denial_target)
                {
                    if (bot_ent->client->weaponstate == WEAPON_READY)
                    {
                        int dsi, doi;
                        ucmd->buttons |= BUTTON_ATTACK;
                        b->door_denials++;
                        for (dsi = 0; dsi < jb_nav.num_safes && dsi < JB_MAX_SAFES; dsi++)
                        {
                            for (doi = 0; doi < jb_nav.safes[dsi].num_openers; doi++)
                            {
                                if (jb_nav.safes[dsi].openers[doi].ent == b->denial_target)
                                    jb_safe_denial_cd[dsi] = level.time + 22.0f;
                            }
                        }
                        jb_safe_denial_cd_last_time = level.time;
                        b->denial_target = NULL;
                        b->next_denial_time = level.time + 14.0f;
                    }
                }
            }
        }
    }

    /* 7. Situational team-imbalance check (e.g. Louie saying "um, teams" ONLY when short-handed or blowout!) */
    if (teamplay && teamplay->value && level.time > 30.0f &&
        level.time >= b->next_teams_chat_time &&
        b->profile.taunt_counts[JB_T_TEAMS] > 0)
    {
        int my_team = bot_ent->client->pers.team;
        if (my_team == 1 || my_team == 2)
        {
            int enemy_team = (my_team == 1) ? 2 : 1;
            int my_cnt = JB_CountActiveHumans(my_team) + JB_CountBots(my_team);
            int en_cnt = JB_CountActiveHumans(enemy_team) + JB_CountBots(enemy_team);
            qboolean imbalanced = false;

            if (my_cnt < en_cnt)
                imbalanced = true;
            else if (jb_is_bagman() && (team_cash[enemy_team] - team_cash[my_team]) >= 600)
                imbalanced = true;
            else if (!jb_is_bagman() && !JB_MOD_IS_CRASH() && (team_cash[enemy_team] - team_cash[my_team]) >= 18)
                imbalanced = true;

            if (imbalanced)
            {
                JB_QueueTaunt(bot_ent, JB_T_TEAMS, 0.90f);
                b->next_teams_chat_time = level.time + 120.0f + random() * 60.0f;
            }
            else
            {
                b->next_teams_chat_time = level.time + 15.0f;
            }
        }
    }

    /* 8. Pump delayed authentic taunts/chat */
    JB_PumpChat(bot_ent, b);
}
