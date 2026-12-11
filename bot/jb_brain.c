/*
 * jb_brain.c -- Utility AI with commitment hysteresis, HMG/cooling/armor/health
 *               prioritization, honest item discovery & respawn timing,
 *               ReaperBot exploration drive, and distinct DM vs. Bagman tactics.
 */

#include "jb_bot.h"
#include <math.h>
#include <string.h>

/* =========================================================================
 * Inventory & State Queries (exact MonkeyMod 2.0 semantics)
 * ========================================================================= */
static qboolean jb_is_bagman(void)
{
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

static float jb_weapon_ammo_ratio(const edict_t *ent, int wslot)
{
    int cur = 0, mx = 100;
    if (!ent || !ent->client)
        return 1.0f;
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

/* =========================================================================
 * Bagman Dynamic Team Role Assignment (Persona-Biased + Team Balanced)
 * ========================================================================= */
void JB_BrainUpdateBagmanRole(edict_t *bot_ent, jb_bot_t *b)
{
    int my_team = bot_ent->client->pers.team;
    int counts[4] = { 0, 0, 0, 0 };
    float scores[4];
    int i, best_role = JB_ROLE_SLAYER;
    float best_val = -999.0f;

    if (!jb_is_bagman() || (my_team != 1 && my_team != 2))
    {
        b->bm_role = JB_ROLE_SLAYER;
        return;
    }

    for (i = 0; i < (int)maxclients->value; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        jb_bot_t *ob;
        if (e == bot_ent || !e->inuse || !e->jb_is_bot || !e->client)
            continue;
        if (e->client->pers.team != my_team)
            continue;
        ob = JB_GetBot(e);
        if (ob && ob->active && ob->bm_role >= 0 && ob->bm_role < 4)
            counts[ob->bm_role]++;
    }

    scores[JB_ROLE_SLAYER]   = b->profile.bm_role_slayer   * 1.45f - counts[JB_ROLE_SLAYER]   * 0.14f;
    scores[JB_ROLE_RUNNER]   = b->profile.bm_role_runner   * 1.45f - counts[JB_ROLE_RUNNER]   * 0.15f;
    scores[JB_ROLE_RAIDER]   = b->profile.bm_role_raider   * 1.45f - counts[JB_ROLE_RAIDER]   * 0.15f;
    scores[JB_ROLE_DEFENDER] = b->profile.bm_role_defender * 1.45f - counts[JB_ROLE_DEFENDER] * 0.17f;

    /* Situational adjustments: if enemy has rich safe, value raiding more; if we have rich safe, defend more */
    {
        int enemy_team = (my_team == 1) ? 2 : 1;
        if (team_cash[enemy_team] >= 250)
            scores[JB_ROLE_RAIDER] += 0.15f;
        if (team_cash[my_team] >= 300)
            scores[JB_ROLE_DEFENDER] += 0.14f;
    }

    for (i = 0; i < 4; i++)
    {
        if (scores[i] > best_val)
        {
            best_val = scores[i];
            best_role = i;
        }
    }

    b->bm_role = best_role;
    b->role_eval_time = level.time + 12.0f + random() * 6.0f;
}

/* =========================================================================
 * Helper: Safe Defense Perimeter Point (avoids MOD_SAFECAMPER kill radius!)
 * ========================================================================= */
static qboolean jb_pick_safe_guard_pos(edict_t *bot_ent, jb_bot_t *b, int team, vec3_t out_pos)
{
    int i, best_node = -1;
    float best_sc = -1e9f;
    vec3_t safe_p;

    if (team != 1 && team != 2)
        return false;
    if (!jb_nav.has_safe[team])
        return false;
    VectorCopy(jb_nav.safe_pos[team], safe_p);

    for (i = 0; jb_nav.nodes && i < jb_nav.num_nodes; i++)
    {
        float d;
        float sc;
        if (jb_nav.nodes[i].type == JB_NODE_AIR)
            continue;
        d = VectorDistance(jb_nav.nodes[i].origin, safe_p);
        if (d < 200.0f || d > 520.0f) /* Stay cleanly outside 128u anti-safecamper zone! */
            continue;
        if (JB_NavIsTaboo(b, i))
            continue;
        sc = 500.0f - fabsf(d - 320.0f);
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
                sc += 120.0f;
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

    /* Fallback: point 260u offset from safe */
    VectorCopy(safe_p, out_pos);
    out_pos[0] += 220.0f;
    return true;
}

/* =========================================================================
 * Utility Goal Scoring (DM + Bagman + Honest Discovery + Hysteresis)
 * ========================================================================= */
static void jb_evaluate_goals(edict_t *bot_ent, jb_bot_t *b)
{
    qboolean bagman = jb_is_bagman();
    int my_team = bot_ent->client->pers.team;
    int enemy_team = (my_team == 1) ? 2 : 1;
    qboolean has_hmg = JB_BotHasHMG(bot_ent);
    qboolean has_cool = JB_BotHasHMGCooling(bot_ent);
    qboolean has_gun = JB_BotHasRealWeapon(bot_ent);
    int hp = bot_ent->health;
    int total_cash = JB_BotTotalCash(bot_ent);
    int bag_cash = bot_ent->client->pers.bagcash;
    int cur_cash = bot_ent->client->pers.currentcash;
    const float *w_prefs = bagman ? b->profile.w_bm : b->profile.w_dm;

    int best_type = JB_GOAL_EXPLORE;
    float best_score = 32.0f; /* Baseline ReaperBot curiosity exploration drive */
    int best_item_idx = -1;
    edict_t *best_ent = NULL;
    vec3_t best_pos;
    int discovered_power_items = 0;
    int i;

    VectorCopy(bot_ent->s.origin, best_pos);

    /* Boost exploration early when key map fixtures aren't discovered yet! */
    for (i = 0; i < jb_nav.num_items; i++)
    {
        if (jb_nav.items[i].discovered &&
            (jb_nav.items[i].kind == JB_ITEM_HMG ||
             jb_nav.items[i].kind == JB_ITEM_HMG_COOLING ||
             jb_nav.items[i].kind == JB_ITEM_ARMOR_HEAVY ||
             jb_nav.items[i].kind == JB_ITEM_CASH_SPAWN))
        {
            discovered_power_items++;
        }
    }
    if (discovered_power_items < 3)
        best_score = 78.0f; /* Strong initial map scouting! */
    else if (jb_nav.num_nodes < 35)
        best_score = 54.0f;

    /* ---------------------------------------------------------------------
     * 1. Score all HONESTLY DISCOVERED permanent fixtures (HMG, Cooling, Armor, Health, Weapons, Ammo, Cash Drops)
     * --------------------------------------------------------------------- */
    for (i = 0; i < jb_nav.num_items; i++)
    {
        jb_known_item_t *it = &jb_nav.items[i];
        float d, score = 0.0f, dist_factor;
        qboolean timing_respawn = false;

        /* Urgent opportunistic weapon sight check when only holding Pistol/Pipe:
         * if a real weapon (Shotgun/Tommy/HMG/Bazooka/GL/Flamer) is right nearby (<480u) and live
         * in line-of-sight, spot it immediately so bots grab a Shotgun 4 steps away instead of pistol-dueling! */
        if (!it->discovered)
        {
            if (!has_gun && (it->kind == JB_ITEM_HMG || (it->kind == JB_ITEM_WEAPON &&
                it->weapon_slot != JB_W_PISTOL && it->weapon_slot != JB_W_PIPE)) &&
                it->ent->solid != SOLID_NOT && !(it->ent->svflags & SVF_NOCLIENT) &&
                VectorDistance(bot_ent->s.origin, it->origin) < 480.0f &&
                gi.inPVS(bot_ent->s.origin, it->origin))
            {
                vec3_t eye, dst;
                trace_t ltr;
                VectorCopy(bot_ent->s.origin, eye); eye[2] += bot_ent->viewheight;
                VectorCopy(it->origin, dst); dst[2] += 12.0f;
                ltr = gi.trace(eye, vec3_origin, vec3_origin, dst, bot_ent, MASK_OPAQUE);
                if (ltr.fraction >= 0.95f || ltr.ent == it->ent)
                {
                    it->discovered = 1;
                    it->available = 1;
                }
            }
            if (!it->discovered)
                continue;
        }
        if (!it->ent || !it->ent->inuse)
            continue;
        if (it->nearest_node >= 0 && JB_NavIsTaboo(b, it->nearest_node))
            continue;

        /* Skip unavailable items unless it's a power item respawning within 6.5s */
        if (!it->available)
        {
            if ((it->kind == JB_ITEM_HMG || it->kind == JB_ITEM_HMG_COOLING || it->kind == JB_ITEM_ARMOR_HEAVY) &&
                it->next_expected_spawn > 0.0f &&
                (it->next_expected_spawn - level.time) <= 6.5f &&
                (it->next_expected_spawn - level.time) >= -3.0f)
            {
                timing_respawn = true;
            }
            else
            {
                continue;
            }
        }

        d = VectorDistance(bot_ent->s.origin, it->origin);
        dist_factor = 1.0f / (1.0f + d / 780.0f);

        switch (it->kind)
        {
        case JB_ITEM_HMG:
            if (!has_hmg)
            {
                score = (has_gun ? 148.0f : 275.0f) * b->profile.hmg_priority;
                if (!has_gun && d < 420.0f) score += 165.0f; /* Immediate nearby HMG grab beats pistol fight! */
                if (has_cool) score += 35.0f; /* Already have cooling mod -> HMG is #1! */
            }
            else if (jb_weapon_ammo_ratio(bot_ent, JB_W_HMG) < 0.45f)
            {
                score = 88.0f * b->profile.hmg_priority;
            }
            break;

        case JB_ITEM_HMG_COOLING:
            if (!has_cool)
            {
                score = 132.0f * b->profile.hmg_priority;
                if (has_hmg) score += 52.0f; /* Holding HMG without cooling -> massive priority! */
            }
            break;

        case JB_ITEM_ARMOR_HEAVY:
            {
                int cur_a = JB_BotArmorSlotValue(bot_ent, it->armor_slot);
                qboolean already_heavy = jb_has_heavy_armor_slot(bot_ent, it->armor_slot);
                if (!already_heavy || cur_a < 155)
                {
                    float deficit = (200.0f - (float)cur_a) / 200.0f;
                    score = 72.0f + deficit * 76.0f;
                    if (it->armor_slot == 1) score += 16.0f; /* Heavy Jacket is king! */
                    if (bagman && total_cash >= 60) score += 20.0f;
                }
            }
            break;

        case JB_ITEM_ARMOR_LIGHT:
            {
                int cur_a = JB_BotArmorSlotValue(bot_ent, it->armor_slot);
                if (!jb_has_heavy_armor_slot(bot_ent, it->armor_slot) && cur_a < 80)
                {
                    float deficit = (100.0f - (float)cur_a) / 100.0f;
                    score = 42.0f + deficit * 45.0f;
                }
            }
            break;

        case JB_ITEM_HEALTH:
            if (hp < bot_ent->max_health)
            {
                float missing = (float)(bot_ent->max_health - hp) / 100.0f;
                score = missing * 125.0f;
                if (hp < 50) score += 45.0f;
                if (hp < 30) score += 65.0f;
                if (hp < (int)b->profile.retreat_hp) score += 35.0f;
                if (bagman && total_cash >= 60) score += 25.0f;
            }
            break;

        case JB_ITEM_WEAPON:
            if (it->weapon_slot == JB_W_PISTOL || it->weapon_slot == JB_W_PIPE)
            {
                /* Never detour for weak Pistol/Pipe pickups */
                score = 0.0f;
            }
            else if (!jb_owns_weapon_slot(bot_ent, it->weapon_slot))
            {
                float wpref = (it->weapon_slot < JB_W_COUNT) ? w_prefs[it->weapon_slot] : 0.1f;
                /* Unarmed bots urgently sprint for ANY nearby real weapon (Shotgun, Tommy, Bazooka, GL, Flamer);
                 * if one is right next to us (<420u), grab it IMMEDIATELY instead of shooting with the Pistol! */
                float base_w = has_hmg ? (bagman ? 24.0f : 42.0f) : (has_gun ? (bagman ? 38.0f : 56.0f) : 235.0f);
                score = base_w * (0.55f + wpref * 2.4f);
                if (!has_gun && d < 420.0f)
                    score += 185.0f * (1.0f - d / 560.0f);
            }
            else if (jb_weapon_ammo_ratio(bot_ent, it->weapon_slot) < 0.30f)
            {
                score = bagman ? 42.0f : 58.0f;
            }
            break;

        case JB_ITEM_AMMO:
            if (jb_owns_weapon_slot(bot_ent, it->weapon_slot))
            {
                float ratio = jb_weapon_ammo_ratio(bot_ent, it->weapon_slot);
                if (ratio < (bagman ? 0.38f : 0.55f))
                {
                    score = (1.0f - ratio) * (bagman ? 64.0f : 85.0f);
                    if (it->weapon_slot == JB_W_HMG && has_hmg)
                        score *= 1.30f;
                }
            }
            break;

        case JB_ITEM_CASH_SPAWN:
            if (bagman && cur_cash < MAX_CASH_PLAYER)
            {
                float thr = b->profile.bm_deposit_threshold > 20.0f ? b->profile.bm_deposit_threshold : 40.0f;
                score = 165.0f + b->profile.bm_role_runner * 115.0f;
                if (b->bm_role == JB_ROLE_RUNNER) score += 55.0f;
                else if (b->bm_role == JB_ROLE_RAIDER && team_cash[enemy_team] < 40) score += 40.0f;
                if (!has_gun) score *= 0.48f; /* Grab a real weapon first before contesting cash */
                /* Once we've hit our persona's deposit threshold, banking takes priority! */
                if ((float)total_cash >= thr)
                    score *= 0.35f;
                /* Cash spawns are global Bagman objectives: reduce distance falloff! */
                dist_factor = 1.0f / (1.0f + d / 1600.0f);
            }
            break;

        default:
            break;
        }

        if (score <= 0.0f)
            continue;

        if (timing_respawn)
            score *= 0.85f;

        if (!bagman)
            score *= (0.75f + 0.45f * b->profile.dm_item_greed);

        score *= dist_factor;

        /* Hysteresis bonus if already pursuing this exact item */
        if (b->goal_type == JB_GOAL_ITEM && b->goal_item_idx == i && level.time < b->goal_lock_until)
            score *= 1.24f;

        if (score > best_score)
        {
            best_score = score;
            best_type = (it->kind == JB_ITEM_CASH_SPAWN) ? JB_GOAL_BM_CASH_DROP : JB_GOAL_ITEM;
            best_item_idx = i;
            best_ent = it->ent;
            VectorCopy(it->origin, best_pos);
        }
    }

    /* ---------------------------------------------------------------------
     * 2. Scan nearby VISIBLE loose cash rolls/bags (BOTH dropped & dm_cashspawn-spawned!) and dropped HMGs!
     * NOTE: cashspawn_think() leaves cash->classname == "noclass" and sets cash->item + cash->currentcash!
     * --------------------------------------------------------------------- */
    for (i = 1; i < globals.num_edicts; i++)
    {
        edict_t *e = &g_edicts[i];
        float d, sc = 0.0f;
        qboolean is_cash = false;
        if (!e->inuse || e->solid == SOLID_NOT || (e->svflags & SVF_NOCLIENT))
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
            /* Negative currentcash = stolen safe bag (goes into bagcash); positive = cashroll/drop bag (goes into currentcash) */
            qboolean goes_to_bag = (e->currentcash < 0);
            if (goes_to_bag && bag_cash >= MAX_BAGCASH_PLAYER) continue;
            if (!goes_to_bag && cur_cash >= MAX_CASH_PLAYER) continue;
            d = VectorDistance(bot_ent->s.origin, e->s.origin);
            if (d > 1050.0f) continue;
            if (!gi.inPVS(bot_ent->s.origin, e->s.origin)) continue;
            sc = (goes_to_bag ? 235.0f : 195.0f) / (1.0f + d / 560.0f);
        }
        else if (e->classname && (e->spawnflags & (DROPPED_ITEM | DROPPED_PLAYER_ITEM)) &&
                 strncmp(e->classname, "weapon_", 7) == 0 &&
                 strcmp(e->classname, "weapon_pistol") != 0 &&
                 strcmp(e->classname, "weapon_crowbar") != 0)
        {
            qboolean is_hmg_drop = (strcmp(e->classname, "weapon_heavymachinegun") == 0);
            if ((is_hmg_drop && !has_hmg) || !has_gun)
            {
                d = VectorDistance(bot_ent->s.origin, e->s.origin);
                if (d > 820.0f) continue;
                if (!gi.inPVS(bot_ent->s.origin, e->s.origin)) continue;
                sc = (is_hmg_drop ? (230.0f * b->profile.hmg_priority) : 225.0f) / (1.0f + d / 520.0f);
                if (!has_gun && d < 420.0f)
                    sc += 180.0f * (1.0f - d / 560.0f);
            }
        }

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
     * 3. Bagman Strategic Objectives (Deposit, Intercept Raider, Raid Safe, Defend Safe)
     * --------------------------------------------------------------------- */
    if (bagman && (my_team == 1 || my_team == 2))
    {
        /* 3a. BANK AT FRIENDLY SAFE — uses each persona's exact demo-mined deposit threshold! */
        if (total_cash > 0 && jb_nav.has_safe[my_team])
        {
            float thr = b->profile.bm_deposit_threshold;
            float cash_ratio = (float)total_cash / (thr > 20.0f ? thr : 40.0f);
            float dep_sc = 0.0f;

            if (bag_cash >= MAX_BAGCASH_PLAYER - 10 || cur_cash >= MAX_CASH_PLAYER - 10)
                dep_sc = 460.0f; /* Bag full -> bank immediately! */
            else if (bag_cash > 0)
                dep_sc = 340.0f + (float)bag_cash * 0.9f; /* Stolen enemy safe cash -> high priority extraction! */
            else if (cash_ratio >= 1.0f)
                dep_sc = 285.0f + (cash_ratio - 1.0f) * 95.0f;
            else if (total_cash >= 30 && hp < 55)
                dep_sc = 310.0f; /* Wounded with cash -> secure it! */
            else if (total_cash >= 30 && VectorDistance(bot_ent->s.origin, jb_nav.safe_pos[my_team]) < 440.0f)
                dep_sc = 295.0f; /* Already right next to friendly safe -> quick opportunistic bank! */

            if (dep_sc > 0.0f)
            {
                dep_sc *= (0.80f + 0.40f * b->profile.bm_carrier_caution);
                if (b->goal_type == JB_GOAL_BM_DEPOSIT && level.time < b->goal_lock_until)
                    dep_sc *= 1.25f;
                if (dep_sc > best_score)
                {
                    best_score = dep_sc;
                    best_type = JB_GOAL_BM_DEPOSIT;
                    best_item_idx = -1;
                    best_ent = jb_nav.safe_ent[my_team];
                    VectorCopy(jb_nav.safe_pos[my_team], best_pos);
                }
            }
        }

        /* 3b. INTERCEPT ENEMY RAIDER WHEN FRIENDLY SAFE ALARM FIRES! */
        if (jb_nav.safe_raid_time[my_team] > 0.0f &&
            (level.time - jb_nav.safe_raid_time[my_team]) < 10.0f &&
            jb_nav.safe_raider[my_team] &&
            jb_nav.safe_raider[my_team]->inuse &&
            !jb_nav.safe_raider[my_team]->deadflag &&
            jb_nav.safe_raider[my_team]->client &&
            jb_nav.safe_raider[my_team]->client->pers.bagcash > 0)
        {
            float d = VectorDistance(bot_ent->s.origin, jb_nav.safe_raider[my_team]->s.origin);
            float int_sc = (125.0f + b->profile.bm_safe_defense * 75.0f) / (1.0f + d / 900.0f);
            if (b->bm_role == JB_ROLE_DEFENDER) int_sc += 45.0f;
            if (total_cash >= 100) int_sc *= 0.55f; /* Don't throw away our own huge bag */
            if (int_sc > best_score)
            {
                best_score = int_sc;
                best_type = JB_GOAL_BM_INTERCEPT;
                best_item_idx = -1;
                best_ent = jb_nav.safe_raider[my_team];
                VectorCopy(jb_nav.safe_raider[my_team]->s.origin, best_pos);
            }
        }

        /* 3c. RAID ENEMY SAFE (when enemy has cash & bot is armed with a real weapon) */
        if (jb_nav.has_safe[enemy_team] &&
            team_cash[enemy_team] >= 40 &&
            bag_cash < MAX_BAGCASH_PLAYER - 20 &&
            hp >= 45 &&
            has_gun)
        {
            float d = VectorDistance(bot_ent->s.origin, jb_nav.safe_pos[enemy_team]);
            float raid_sc = (175.0f + b->profile.bm_role_raider * 145.0f) / (1.0f + d / 1600.0f);
            if (b->bm_role == JB_ROLE_RAIDER) raid_sc += 65.0f;
            if (team_cash[enemy_team] >= 200) raid_sc += 40.0f;
            if (has_hmg) raid_sc += 25.0f;
            if (b->goal_type == JB_GOAL_BM_RAID_SAFE && level.time < b->goal_lock_until)
                raid_sc *= 1.22f;
            if (raid_sc > best_score)
            {
                best_score = raid_sc;
                best_type = JB_GOAL_BM_RAID_SAFE;
                best_item_idx = -1;
                best_ent = jb_nav.safe_ent[enemy_team];
                VectorCopy(jb_nav.safe_pos[enemy_team], best_pos);
            }
        }

        /* 3d. DEFEND FRIENDLY SAFE PERIMETER (safe-camper compliant!) */
        if (b->bm_role == JB_ROLE_DEFENDER && jb_nav.has_safe[my_team] && has_gun && hp >= 50)
        {
            vec3_t guard_p;
            if (jb_pick_safe_guard_pos(bot_ent, b, my_team, guard_p))
            {
                float def_sc = 72.0f + b->profile.bm_safe_defense * 42.0f;
                if (team_cash[my_team] >= 200) def_sc += 25.0f;
                if (b->goal_type == JB_GOAL_BM_DEFEND_SAFE && level.time < b->goal_lock_until)
                    def_sc *= 1.2f;
                if (def_sc > best_score)
                {
                    best_score = def_sc;
                    best_type = JB_GOAL_BM_DEFEND_SAFE;
                    best_item_idx = -1;
                    best_ent = NULL;
                    VectorCopy(guard_p, best_pos);
                }
            }
        }
    }

    /* ---------------------------------------------------------------------
     * 4. Persona Per-Map Favorite Zone Affinity & Active Combat Hunting (DM + Slayer)
     * --------------------------------------------------------------------- */
    if (has_gun && hp >= (int)b->profile.retreat_hp)
    {
        /* 4a. Chase recently seen enemy if aggressive */
        if (b->enemy && b->enemy->inuse && !b->enemy->deadflag && (level.time - b->enemy_seen_time) < 4.5f)
        {
            float hunt_sc = 54.0f + (bagman ? b->profile.aggression : b->profile.dm_aggression) * 95.0f;
            if (bagman && total_cash >= 80)
                hunt_sc *= (1.0f - b->profile.bm_carrier_caution * 0.65f);
            if (hunt_sc > best_score)
            {
                best_score = hunt_sc;
                best_type = JB_GOAL_HUNT;
                best_item_idx = -1;
                best_ent = b->enemy;
                VectorCopy(b->enemy_last_pos, best_pos);
            }
        }

        /* 4b. Demo-mined per-map favorite zone bias (authentic per-player lane/area affinity!) */
        for (i = 0; i < b->profile.num_zones; i++)
        {
            if (Q_stricmp(b->profile.zones[i].mapname, jb_nav.mapname) == 0)
            {
                vec3_t zp;
                float d, zsc;
                VectorSet(zp, b->profile.zones[i].x, b->profile.zones[i].y, bot_ent->s.origin[2]);
                d = VectorDistance(bot_ent->s.origin, zp);
                if (d > 240.0f && d < 1800.0f)
                {
                    zsc = ((bagman ? 56.0f : 72.0f) + b->profile.zones[i].weight * 82.0f) / (1.0f + d / 950.0f);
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
     * 5. ReaperBot Frontier Exploration Fallback
     * --------------------------------------------------------------------- */
    if (best_type == JB_GOAL_EXPLORE)
    {
        int enode = JB_NavPickExplorationNode(bot_ent, b);
        if (jb_nav.nodes && enode >= 0 && enode < jb_nav.num_nodes)
            VectorCopy(jb_nav.nodes[enode].origin, best_pos);
    }

    /* Commit chosen goal */
    if (best_type != b->goal_type || best_item_idx != b->goal_item_idx ||
        VectorDistance(best_pos, b->goal_pos) > 96.0f)
    {
        b->goal_type = best_type;
        b->goal_score = best_score;
        b->goal_item_idx = best_item_idx;
        b->goal_ent = best_ent;
        VectorCopy(best_pos, b->goal_pos);
        b->goal_start_time = level.time;
        b->goal_lock_until = level.time + 2.4f;
        b->next_path_time = 0.0f; /* Trigger fresh A* plan immediately */
    }
}

/* =========================================================================
 * Main Per-Frame Bot Brain Driver
 * ========================================================================= */
void JB_BrainThink(edict_t *bot_ent, jb_bot_t *b, float dt, usercmd_t *ucmd)
{
    vec3_t steer_target;
    qboolean has_steer_target = false;
    vec3_t wish_move;

    /* 1. ReaperBot trail learning & honest item discovery */
    JB_NavRecordActor(bot_ent);

    if (level.time >= b->next_sight_time)
    {
        JB_NavScanSight(bot_ent, b);
        b->next_sight_time = level.time + 0.22f + random() * 0.06f;
    }

    if (level.time >= b->role_eval_time)
        JB_BrainUpdateBagmanRole(bot_ent, b);

    /* 2. Combat enemy perception & target tracking */
    JB_CombatUpdateTarget(bot_ent, b, dt);

    /* 3. Utility goal evaluation (plus unreachable-goal timeout guard) */
    if (b->goal_type == JB_GOAL_ITEM && b->goal_start_time > 0.0f &&
        (level.time - b->goal_start_time) > 10.0f &&
        VectorDistance(bot_ent->s.origin, b->goal_pos) > 96.0f)
    {
        /* Failed to reach this item in 10s -> taboo its node briefly so bot never obsesses over a tricky ledge */
        int bad_node = (b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items)
                       ? jb_nav.items[b->goal_item_idx].nearest_node
                       : JB_NavFindNearestNode(b->goal_pos, 220.0f, false, NULL);
        if (bad_node >= 0)
            JB_NavAddTaboo(b, bad_node, 18.0f);
        b->goal_lock_until = 0.0f;
        b->next_goal_time = 0.0f;
    }

    /* Immediate weapon-grab preemption: if only holding Pistol/Pipe and NOT currently heading to a real weapon,
     * re-evaluate immediately if an available real weapon is right next to us (<420u)! */
    if (!JB_BotHasRealWeapon(bot_ent) &&
        !(b->goal_type == JB_GOAL_ITEM && b->goal_ent && b->goal_ent->inuse && b->goal_ent->classname &&
          strncmp(b->goal_ent->classname, "weapon_", 7) == 0 &&
          strcmp(b->goal_ent->classname, "weapon_pistol") != 0 &&
          strcmp(b->goal_ent->classname, "weapon_crowbar") != 0))
    {
        int wi;
        for (wi = 0; wi < jb_nav.num_items; wi++)
        {
            jb_known_item_t *it = &jb_nav.items[wi];
            if ((it->kind == JB_ITEM_HMG || (it->kind == JB_ITEM_WEAPON &&
                 it->weapon_slot != JB_W_PISTOL && it->weapon_slot != JB_W_PIPE)) &&
                it->ent && it->ent->inuse && it->ent->solid != SOLID_NOT &&
                !(it->ent->svflags & SVF_NOCLIENT) &&
                VectorDistance(bot_ent->s.origin, it->origin) < 420.0f)
            {
                b->goal_lock_until = 0.0f;
                b->next_goal_time = 0.0f;
                break;
            }
        }
    }

    if (level.time >= b->next_goal_time ||
        (b->goal_type == JB_GOAL_ITEM && b->goal_ent &&
         (!b->goal_ent->inuse || b->goal_ent->solid == SOLID_NOT || (b->goal_ent->svflags & SVF_NOCLIENT))))
    {
        jb_evaluate_goals(bot_ent, b);
        b->next_goal_time = level.time + 0.45f + random() * 0.15f;
    }

    /* Keep live moving targets updated */
    if (b->goal_type == JB_GOAL_BM_INTERCEPT && b->goal_ent && b->goal_ent->inuse && !b->goal_ent->deadflag)
        VectorCopy(b->goal_ent->s.origin, b->goal_pos);
    else if (b->goal_type == JB_GOAL_HUNT && b->enemy && b->enemy->inuse && !b->enemy->deadflag)
        VectorCopy(b->enemy_last_pos, b->goal_pos);

    /* 4. A* Path Planning & Waypoint Advancement (prefer LOS node on same floor!) */
    b->cur_node = JB_NavFindNearestNode(bot_ent->s.origin, 220.0f, true, bot_ent);
    if (b->cur_node < 0)
        b->cur_node = JB_NavFindNearestNode(bot_ent->s.origin, 220.0f, false, NULL);

    if (level.time >= b->next_path_time && !b->air_jumping)
    {
        int goal_node = -1;
        if (b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items &&
            jb_nav.items[b->goal_item_idx].nearest_node >= 0)
        {
            goal_node = jb_nav.items[b->goal_item_idx].nearest_node;
        }
        else
        {
            goal_node = JB_NavFindNearestNode(b->goal_pos, 320.0f, true, b->goal_ent);
            if (goal_node < 0)
                goal_node = JB_NavFindNearestNode(b->goal_pos, 320.0f, false, NULL);
        }

        if (b->cur_node >= 0 && goal_node >= 0 && b->cur_node != goal_node)
        {
            b->path_len = JB_NavFindPath(b, b->cur_node, goal_node, b->path, JB_MAX_PATH);
            b->path_idx = 0;
            b->last_path_idx = 0;
            b->path_progress_time = level.time;
            /* If no path exists in an already-explored graph, taboo that node briefly & explore instead of spinning */
            if (b->path_len == 0 && jb_nav.num_nodes >= 25 &&
                VectorDistance(bot_ent->s.origin, b->goal_pos) > 260.0f)
            {
                JB_NavAddTaboo(b, goal_node, 6.0f);
                b->goal_lock_until = 0.0f;
                b->next_goal_time = level.time + 0.15f;
            }
        }
        else
        {
            b->path_len = 0;
            b->path_idx = 0;
            b->last_path_idx = 0;
            b->path_progress_time = level.time;
        }
        b->next_path_time = level.time + 0.65f + random() * 0.25f;
    }

    /* Bagman crouch-to-scoop: Kingpin cash_touch() requires PMF_DUCKED to pick up resting floor $10 cashrolls!
     * Strictly guard height (dz < 14u) so bots NEVER crouch beneath elevated bags/safes on crates or tables! */
    if (jb_is_bagman() && bot_ent->client->pers.currentcash < MAX_CASH_PLAYER)
    {
        qboolean need_duck = false;
        if (b->goal_ent && b->goal_ent->inuse && b->goal_ent->currentcash > 0 &&
            b->goal_ent->movetype == MOVETYPE_NONE &&
            (b->goal_ent->s.origin[2] - bot_ent->s.origin[2]) < 14.0f &&
            VectorDistance(bot_ent->s.origin, b->goal_ent->s.origin) < 88.0f)
        {
            need_duck = true;
        }
        else if (b->goal_type == JB_GOAL_BM_CASH_DROP &&
                 VectorDistance(bot_ent->s.origin, b->goal_pos) < 120.0f)
        {
            /* Scan immediate vicinity for resting floor bills (NOT elevated bags!) */
            int ci;
            for (ci = 1; ci < globals.num_edicts; ci++)
            {
                edict_t *ce = &g_edicts[ci];
                if (ce->inuse && ce->currentcash > 0 && ce->movetype == MOVETYPE_NONE &&
                    ce->solid == SOLID_TRIGGER &&
                    (ce->s.origin[2] - bot_ent->s.origin[2]) < 14.0f &&
                    VectorDistance(bot_ent->s.origin, ce->s.origin) < 88.0f)
                {
                    need_duck = true;
                    break;
                }
            }
        }
        if (need_duck && b->crouch_until < level.time + 0.15f)
            b->crouch_until = level.time + 0.35f;
    }

    /* Advance along A* path waypoints smoothly (handling JB_NODE_AIR mid-air bends & takeoff lips) */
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
                next_et == JB_EDGE_JUMP)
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
                /* Landed early before reaching mid-air bend node -> replan from ground cleanly */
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
            /* Wait until close to exact ledge lip so JB_NavSteer triggers the jump cleanly */
            if (d2d < 26.0f && dz < 36.0f)
                reached = true;
        }
        else if (d2d < 52.0f && dz < 60.0f)
        {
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

    if (b->path_len > 0 && b->path_idx < b->path_len &&
        b->path_progress_time > 0.0f && (level.time - b->path_progress_time) > 3.2f)
    {
        /* Failed to advance to next waypoint in 3.2s -> fail edge, taboo node, replan! */
        int wn = b->path[b->path_idx];
        if (b->cur_node >= 0 && wn >= 0 && wn < jb_nav.num_nodes)
            JB_NavRecordEdgeResult(b->cur_node, wn, false);
        if (wn >= 0 && wn < jb_nav.num_nodes)
            JB_NavAddTaboo(b, wn, 16.0f);
        b->path_len = 0;
        b->path_idx = 0;
        b->air_jumping = false;
        b->goal_lock_until = 0.0f;
        b->next_path_time = 0.0f;
        b->path_progress_time = level.time;
    }

    /* Pick immediate steering target:
     * Direct LOS to goal within 280u -> walk straight to goal (unless executing a jump/air-bend edge!);
     * Otherwise follow next A* waypoint;
     * Otherwise pure ReaperBot corridor exploration! */
    {
        qboolean path_has_jump = b->air_jumping;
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
                         et == JB_EDGE_JUMP)
                    path_has_jump = true;
            }
        }

        if (b->goal_type != JB_GOAL_EXPLORE && !path_has_jump)
        {
            float dgoal = VectorDistance(bot_ent->s.origin, b->goal_pos);
            qboolean is_safe_goal = (b->goal_type == JB_GOAL_BM_DEPOSIT || b->goal_type == JB_GOAL_BM_RAID_SAFE);
            float direct_range = is_safe_goal ? 340.0f : 260.0f;
            if (dgoal < direct_range)
            {
                vec3_t a, c;
                trace_t tr;
                VectorCopy(bot_ent->s.origin, a); a[2] += 18.0f;
                VectorCopy(b->goal_pos, c); c[2] += 18.0f;
                tr = gi.trace(a, vec3_origin, vec3_origin, c, bot_ent, MASK_SOLID);
                if (tr.fraction == 1.0f || tr.ent == b->goal_ent ||
                    (is_safe_goal && tr.fraction >= 0.60f && fabsf(b->goal_pos[2] - bot_ent->s.origin[2]) < 72.0f))
                {
                    VectorCopy(b->goal_pos, steer_target);
                    has_steer_target = true;
                }
            }
        }
    }

    if (!has_steer_target && jb_nav.nodes && b->path_len > 0 && b->path_idx < b->path_len)
    {
        int wn = b->path[b->path_idx];
        if (wn >= 0 && wn < jb_nav.num_nodes)
        {
            VectorCopy(jb_nav.nodes[wn].origin, steer_target);
            has_steer_target = true;
        }
    }
    else if (!has_steer_target && b->goal_type != JB_GOAL_EXPLORE &&
             VectorDistance(bot_ent->s.origin, b->goal_pos) > 48.0f &&
             jb_nav.num_nodes < 12)
    {
        /* Brand-new map with few nodes yet: steer toward discovered goal using feelers */
        VectorCopy(b->goal_pos, steer_target);
        has_steer_target = true;
    }

    /* Safe-defender arrival: slow patrol near guard spot instead of vibrating on point */
    if (b->goal_type == JB_GOAL_BM_DEFEND_SAFE &&
        VectorDistance(bot_ent->s.origin, b->goal_pos) < 88.0f && !b->enemy)
    {
        /* Scan gently toward safe approach rather than running in tiny circles */
        ucmd->forwardmove = 0;
        ucmd->sidemove = 0;
        ucmd->upmove = 0;
        if (jb_nav.has_safe[bot_ent->client->pers.team])
        {
            vec3_t dir;
            VectorSubtract(jb_nav.safe_pos[bot_ent->client->pers.team], bot_ent->s.origin, dir);
            b->ideal_angles[YAW] = JB_AngleMod(vectoyaw(dir) + sinf(level.time * 0.9f) * 45.0f);
            b->ideal_angles[PITCH] = 0.0f;
        }
    }
    else
    {
        JB_NavSteer(bot_ent, b, dt, steer_target, has_steer_target, ucmd, wish_move);
    }

    /* 5. Combat weapon selection, smooth aim, firing & combat strafing */
    if (b->enemy)
    {
        float edist = VectorDistance(bot_ent->s.origin, b->enemy->s.origin);
        JB_CombatSelectWeapon(bot_ent, b, edist);
        JB_CombatAimAndFire(bot_ent, b, dt, ucmd);
        JB_CombatMoveModifier(bot_ent, b, dt, ucmd);
    }
    else
    {
        /* Brief human post-kill confirmation linger: track fallen target ~0.28-0.52s before glancing away */
        if (level.time < b->kill_linger_until)
        {
            vec3_t eye, dir, tang;
            VectorCopy(bot_ent->s.origin, eye);
            eye[2] += bot_ent->viewheight;
            VectorSubtract(b->kill_linger_pos, eye, dir);
            if (VectorLength(dir) > 8.0f)
            {
                vectoangles(dir, tang);
                while (tang[PITCH] > 180.0f)  tang[PITCH] -= 360.0f;
                while (tang[PITCH] < -180.0f) tang[PITCH] += 360.0f;
                b->ideal_angles[YAW] = JB_AngleMod(tang[YAW]);
                b->ideal_angles[PITCH] = tang[PITCH];
            }
        }
        /* Out of combat: hold best preferred weapon ready */
        JB_CombatSelectWeapon(bot_ent, b, b->profile.engage_dist);
    }

    /* Always reload an empty clip if we have reserve ammo (in or out of combat) */
    if (bot_ent->client->pers.weapon)
    {
        int ci = QweryClipIndex(bot_ent->client->pers.weapon);
        if (ci != CLIP_NONE && bot_ent->client->pers.weapon_clip[ci] == 0 &&
            bot_ent->client->ammo_index > 0 &&
            bot_ent->client->pers.inventory[bot_ent->client->ammo_index] > 0)
        {
            bot_ent->client->reload_weapon = true;
        }
    }

    /* 6. Smooth dt-normalized view angle rotation (eliminates robotic snapping & spinning!) */
    {
        float eff_skill = b->profile.skill * b->skill_mult * (jb_skill ? jb_skill->value : 1.0f);
        float max_turn = b->profile.aim_turn_speed * (0.75f + 0.35f * eff_skill);
        if (max_turn < 180.0f) max_turn = 180.0f;
        if (max_turn > 720.0f) max_turn = 720.0f;
        JB_SmoothAngles(b, dt, max_turn);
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
            else if (!jb_is_bagman() && (team_cash[enemy_team] - team_cash[my_team]) >= 18)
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
