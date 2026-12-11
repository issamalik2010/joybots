/*
 * jb_combat.c -- Human-like target acquisition, persona-driven weapon
 *                switching, smooth angular tracking with predictive leading,
 *                burst/heat discipline, and decoupled combat strafing.
 */

#include "jb_bot.h"
#include <math.h>
#include <string.h>

#define JB_PI 3.14159265358979323846f

static qboolean jb_is_enemy(const edict_t *self, const edict_t *other)
{
    if (!self || !other || self == other)
        return false;
    if (!other->inuse || !other->client || other->deadflag || other->health <= 0)
        return false;
    if (other->solid == SOLID_NOT || (other->svflags & SVF_NOCLIENT))
        return false;
    if (other->client->pers.spectator != PLAYING)
        return false;
    if (teamplay && teamplay->value && self->client->pers.team == other->client->pers.team)
        return false;
    return true;
}

static qboolean jb_can_see(edict_t *self, edict_t *other)
{
    vec3_t start, end;
    trace_t tr;

    VectorCopy(self->s.origin, start);
    start[2] += self->viewheight;
    VectorCopy(other->s.origin, end);
    end[2] += 18.0f;

    if (!gi.inPVS(start, end))
        return false;

    tr = gi.trace(start, vec3_origin, vec3_origin, end, self, MASK_OPAQUE);
    return (tr.fraction == 1.0f || tr.ent == other) ? true : false;
}

static qboolean jb_in_fov(edict_t *self, jb_bot_t *b, vec3_t target_pos, float half_fov_deg)
{
    vec3_t dir;
    float target_yaw, dyaw;
    VectorSubtract(target_pos, self->s.origin, dir);
    target_yaw = vectoyaw(dir);
    dyaw = fabsf(JB_AngleDiff(target_yaw, b->cur_angles[YAW]));
    return (dyaw <= half_fov_deg) ? true : false;
}

/* =========================================================================
 * Target Acquisition & Prioritization
 * ========================================================================= */
void JB_CombatUpdateTarget(edict_t *bot_ent, jb_bot_t *b, float dt)
{
    edict_t *best = NULL;
    float best_score = -1e9f;
    int i;
    qboolean saw_current = false;
    (void)dt;

    /* Validate existing enemy */
    if (b->enemy && !jb_is_enemy(bot_ent, b->enemy))
    {
        b->enemy = NULL;
    }

    for (i = 0; i < (int)maxclients->value; i++)
    {
        edict_t *cand = g_edicts + 1 + i;
        float dist, sc;
        qboolean in_cone;

        if (!jb_is_enemy(bot_ent, cand))
            continue;

        dist = VectorDistance(bot_ent->s.origin, cand->s.origin);
        if (dist > 1750.0f)
            continue;

        /* Awareness check: within ~115 deg FOV, OR close (<260u), OR recently hurt us, OR current target */
        in_cone = jb_in_fov(bot_ent, b, cand->s.origin, 65.0f);
        if (!in_cone && dist > 260.0f && cand != b->enemy &&
            !(cand == b->last_attacker && (level.time - b->last_hurt_time) < 2.2f))
        {
            continue;
        }

        if (!jb_can_see(bot_ent, cand))
            continue;

        if (cand == b->enemy)
            saw_current = true;

        sc = 1200.0f - dist;
        if (cand == b->enemy)
            sc += 220.0f; /* Target stickiness prevents frantic target-flickering */
        if (cand == b->last_attacker && (level.time - b->last_hurt_time) < 2.0f)
            sc += 260.0f;
        /* Bagman priority: enemy carrying stolen safe cash or cash bag is target #1! */
        if (teamplay && teamplay->value && cand->client->pers.bagcash > 0)
            sc += 380.0f;
        else if (teamplay && teamplay->value && cand->client->pers.currentcash >= 60)
            sc += 160.0f;
        /* Low-HP enemies are easy finishes */
        if (cand->health < 45)
            sc += 140.0f;

        if (sc > best_score)
        {
            best_score = sc;
            best = cand;
        }
    }

    if (best)
    {
        if (best != b->enemy)
        {
            b->enemy = best;
            b->enemy_first_seen = level.time;
        }
        b->kill_linger_until = 0.0f; /* New live threat immediately breaks post-kill linger */
        VectorCopy(best->s.origin, b->enemy_last_pos);
        b->enemy_seen_time = level.time;
        b->enemy_lost_time = 0.0f;
    }
    else if (b->enemy)
    {
        if (!saw_current)
        {
            if (b->enemy_lost_time <= 0.0f)
                b->enemy_lost_time = level.time;
            /* Keep tracking briefly around corner (~1.4s) then release cleanly */
            if (level.time - b->enemy_lost_time > 1.4f)
            {
                b->enemy = NULL;
                b->enemy_lost_time = 0.0f;
            }
        }
    }
    else if (b->last_attacker && jb_is_enemy(bot_ent, b->last_attacker) &&
             (level.time - b->last_hurt_time) < 1.2f)
    {
        /* Turn smoothly toward unseen attacker when shot from behind! */
        vec3_t dir;
        VectorSubtract(b->last_attacker->s.origin, bot_ent->s.origin, dir);
        b->ideal_angles[YAW] = vectoyaw(dir);
    }
}

/* =========================================================================
 * Persona-Driven Distance-Conditioned Weapon Switching
 * ========================================================================= */
typedef struct {
    int         slot;
    const char  *pickup;
    float       base_dps;
} jb_weap_desc_t;

static const jb_weap_desc_t jb_weap_table[] = {
    { JB_W_HMG,     "Heavy machinegun", 130.0f },
    { JB_W_TOMMY,   "Tommygun",          92.0f },
    { JB_W_SHOTGUN, "Shotgun",           88.0f },
    { JB_W_BAZOOKA, "Bazooka",           96.0f },
    { JB_W_FLAME,   "FlameThrower",      84.0f },
    { JB_W_GRENADE, "Grenade Launcher",  66.0f },
    { JB_W_PISTOL,  "Pistol",            48.0f },
    { JB_W_PIPE,    "Pipe",              22.0f }
};

static qboolean jb_weapon_has_ammo(const edict_t *ent, gitem_t *item)
{
    int ci, ai;
    gitem_t *ammo;
    if (!item || !ent || !ent->client)
        return false;
    if (!item->ammo || !item->ammo[0])
        return true; /* Pipe / Crowbar */
    ci = QweryClipIndex(item);
    if (ci != CLIP_NONE && ent->client->pers.weapon_clip[ci] > 0)
        return true;
    ammo = FindItem(item->ammo);
    if (!ammo)
        return false;
    ai = ITEM_INDEX(ammo);
    return ent->client->pers.inventory[ai] > 0;
}

/* True iff bot owns at least one real primary weapon (non-pistol, non-melee) with usable ammo */
qboolean JB_BotHasRealWeapon(const edict_t *ent)
{
    static const char *real_weaps[] = {
        "Heavy machinegun", "Tommygun", "Shotgun", "Bazooka", "FlameThrower", "Grenade Launcher"
    };
    int i;
    if (!ent || !ent->client)
        return false;
    for (i = 0; i < 6; i++)
    {
        gitem_t *it = FindItem((char *)real_weaps[i]);
        if (it && ent->client->pers.inventory[ITEM_INDEX(it)] > 0 && jb_weapon_has_ammo(ent, it))
            return true;
    }
    return false;
}

static qboolean jb_holding_weak_weapon(const edict_t *ent)
{
    const char *wn;
    if (!ent || !ent->client || !ent->client->pers.weapon || !ent->client->pers.weapon->pickup_name)
        return true;
    wn = ent->client->pers.weapon->pickup_name;
    return (!strcmp(wn, "Pistol") || !strcmp(wn, "SPistol") ||
            !strcmp(wn, "Pipe") || !strcmp(wn, "Crowbar")) ? true : false;
}

void JB_CombatSelectWeapon(edict_t *bot_ent, jb_bot_t *b, float enemy_dist)
{
    const float *prefs;
    gitem_t *best_item = NULL;
    float best_sc = -1.0f;
    int i, n;

    if (level.time < b->next_weap_switch)
        return;

    prefs = (teamplay && teamplay->value) ? b->profile.w_bm : b->profile.w_dm;
    n = (int)(sizeof(jb_weap_table) / sizeof(jb_weap_table[0]));

    for (i = 0; i < n; i++)
    {
        gitem_t *it = FindItem((char *)jb_weap_table[i].pickup);
        float sc, dist_mult = 1.0f;
        int ws = jb_weap_table[i].slot;

        if (!it || bot_ent->client->pers.inventory[ITEM_INDEX(it)] <= 0)
            continue;
        if (!jb_weapon_has_ammo(bot_ent, it))
            continue;

        /* Strong persona weapon-preference weighting so HMG/Shotgun/Tommy/Bazooka/GL mains feel distinct! */
        sc = jb_weap_table[i].base_dps * (0.38f + prefs[ws] * 3.2f);

        /* Distance-conditioned curves tuned to Kingpin weapons & persona ranges */
        switch (ws)
        {
        case JB_W_HMG:
            /* NOTE: client->pers.hmg_shots is ONLY remaining cooled shots (0 on uncooled HMG);
             * uncooled HMG fires 3-round bursts normally via BUTTON_ATTACK! */
            if (JB_BotHasHMGCooling(bot_ent))
                sc *= 1.35f; /* Cooled HMG dominates all ranges! */
            dist_mult = (enemy_dist < 140.0f) ? 0.96f : 1.18f;
            break;
        case JB_W_SHOTGUN:
            if (enemy_dist < b->profile.dist_shotgun + 100.0f) dist_mult = 1.48f;
            else if (enemy_dist > 560.0f) dist_mult = 0.50f;
            break;
        case JB_W_TOMMY:
            dist_mult = (enemy_dist < b->profile.dist_tommy + 180.0f) ? 1.18f : 0.84f;
            break;
        case JB_W_BAZOOKA:
            if (enemy_dist < 195.0f) dist_mult = 0.12f; /* Don't blow yourself up! */
            else if (enemy_dist < b->profile.dist_bazooka + 260.0f) dist_mult = 1.24f;
            else dist_mult = 0.72f;
            break;
        case JB_W_FLAME:
            if (enemy_dist < 260.0f) dist_mult = 1.50f;
            else dist_mult = 0.10f; /* Flamethrower out of range */
            break;
        case JB_W_GRENADE:
            if (enemy_dist < 185.0f || enemy_dist > 660.0f) dist_mult = 0.25f;
            else dist_mult = 1.25f;
            break;
        case JB_W_PISTOL:
            dist_mult = 0.60f; /* Always prefer real weapons over pistol when available */
            break;
        case JB_W_PIPE:
            dist_mult = (enemy_dist < 85.0f) ? 0.85f : 0.04f;
            break;
        default:
            break;
        }

        sc *= dist_mult;
        /* Mild hysteresis for currently held weapon */
        if (it == bot_ent->client->pers.weapon)
            sc *= 1.14f;

        if (sc > best_sc)
        {
            best_sc = sc;
            best_item = it;
        }
    }

    if (best_item && best_item != bot_ent->client->pers.weapon && best_item->use)
    {
        best_item->use(bot_ent, best_item);
        b->next_weap_switch = level.time + 0.85f;
    }
}

/* =========================================================================
 * Smooth View-Angle Tracking (Zero Instant Snaps, Zero Spinning!)
 * ========================================================================= */
void JB_SmoothAngles(jb_bot_t *b, float dt, float max_turn_deg_per_sec)
{
    float max_step = max_turn_deg_per_sec * dt;
    float dy, dp;

    if (max_step < 1.0f) max_step = 1.0f;
    if (max_step > 90.0f) max_step = 90.0f;

    dy = JB_AngleDiff(b->ideal_angles[YAW], b->cur_angles[YAW]);
    if (dy > max_step) dy = max_step;
    if (dy < -max_step) dy = -max_step;
    b->cur_angles[YAW] = JB_AngleMod(b->cur_angles[YAW] + dy);

    dp = b->ideal_angles[PITCH] - b->cur_angles[PITCH];
    if (dp > max_step * 0.85f) dp = max_step * 0.85f;
    if (dp < -max_step * 0.85f) dp = -max_step * 0.85f;
    b->cur_angles[PITCH] += dp;
    if (b->cur_angles[PITCH] > 78.0f) b->cur_angles[PITCH] = 78.0f;
    if (b->cur_angles[PITCH] < -78.0f) b->cur_angles[PITCH] = -78.0f;
    b->cur_angles[ROLL] = 0.0f;
}

/* =========================================================================
 * Aiming, Predictive Leading, Reaction Delay & Burst/Heat Control
 * ========================================================================= */
void JB_CombatAimAndFire(edict_t *bot_ent, jb_bot_t *b, float dt, usercmd_t *ucmd)
{
    vec3_t eye, aim_pos, dir, target_ang;
    float dist, eff_skill, react_delay, err_scale;
    float dyaw, dpitch;
    qboolean is_bazooka = false, is_grenade = false, is_hmg = false, is_pipe = false;
    qboolean visible_now;
    (void)dt;

    if (!b->enemy || !jb_is_enemy(bot_ent, b->enemy))
        return;

    eff_skill = b->profile.skill * b->skill_mult * (jb_skill ? jb_skill->value : 1.0f);
    if (eff_skill < 0.25f) eff_skill = 0.25f;
    if (eff_skill > 4.0f)  eff_skill = 4.0f;

    VectorCopy(bot_ent->s.origin, eye);
    eye[2] += bot_ent->viewheight;

    visible_now = (b->enemy_lost_time <= 0.0f) && jb_can_see(bot_ent, b->enemy);
    if (visible_now)
        VectorCopy(b->enemy->s.origin, aim_pos);
    else
        VectorCopy(b->enemy_last_pos, aim_pos);

    if (bot_ent->client->pers.weapon && bot_ent->client->pers.weapon->pickup_name)
    {
        const char *wn = bot_ent->client->pers.weapon->pickup_name;
        if (!strcmp(wn, "Bazooka")) is_bazooka = true;
        else if (!strcmp(wn, "Grenade Launcher")) is_grenade = true;
        else if (!strcmp(wn, "Heavy machinegun")) is_hmg = true;
        else if (!strcmp(wn, "Pipe") || !strcmp(wn, "Crowbar")) is_pipe = true;
    }

    dist = VectorDistance(eye, aim_pos);

    /* Demo-verified behavior: when only holding Pistol/Pipe, flee to a real weapon rather than
     * stopping to take long-range pistol potshots! Only shoot defensively when threatened close (<460u)
     * or finishing a nearly-dead enemy (<35 HP). */
    if (jb_holding_weak_weapon(bot_ent) && !JB_BotHasRealWeapon(bot_ent) &&
        b->enemy->health >= 35 && dist > 460.0f &&
        (level.time - b->last_hurt_time) > 1.0f)
    {
        return;
    }

    /* Projectile prediction for Bazooka & Grenades, chest/head targeting for hitscan */
    if (is_bazooka)
    {
        float lead_t = dist / 900.0f;
        if (lead_t > 0.75f) lead_t = 0.75f;
        VectorMA(aim_pos, lead_t, b->enemy->velocity, aim_pos);
        aim_pos[2] -= 14.0f; /* Aim for feet/splash! */
    }
    else if (is_grenade)
    {
        float lead_t = dist / 650.0f;
        if (lead_t > 0.7f) lead_t = 0.7f;
        VectorMA(aim_pos, lead_t, b->enemy->velocity, aim_pos);
        aim_pos[2] += dist * 0.14f; /* Slight arc */
    }
    else
    {
        /* Kingpin locational damage: high-skill players aim upper chest/head */
        aim_pos[2] += (eff_skill > 1.25f) ? 16.0f : 8.0f;
        /* Mild smooth velocity tracking */
        VectorMA(aim_pos, 0.04f, b->enemy->velocity, aim_pos);
    }

    /* Update smoothly drifting human aim error every ~0.32s */
    if (level.time >= b->next_aim_err_time)
    {
        err_scale = 7.5f / (0.45f + eff_skill * 1.15f);
        if (err_scale < 0.7f) err_scale = 0.7f;
        if (err_scale > 12.0f) err_scale = 12.0f;
        b->aim_err_yaw = crandom() * err_scale;
        b->aim_err_pitch = crandom() * (err_scale * 0.65f);
        b->next_aim_err_time = level.time + 0.25f + random() * 0.22f;
    }

    VectorSubtract(aim_pos, eye, dir);
    vectoangles(dir, target_ang);
    while (target_ang[PITCH] > 180.0f)  target_ang[PITCH] -= 360.0f;
    while (target_ang[PITCH] < -180.0f) target_ang[PITCH] += 360.0f;

    b->ideal_angles[YAW] = JB_AngleMod(target_ang[YAW] + b->aim_err_yaw);
    b->ideal_angles[PITCH] = target_ang[PITCH] + b->aim_err_pitch;

    if (!visible_now)
        return;

    /* Human reaction delay on freshly spotted target */
    react_delay = 0.34f / (0.55f + eff_skill * 0.75f);
    if (react_delay < 0.06f) react_delay = 0.06f;
    if (level.time - b->enemy_first_seen < react_delay)
        return;

    /* Check crosshair alignment before pulling trigger */
    dyaw = fabsf(JB_AngleDiff(b->ideal_angles[YAW], b->cur_angles[YAW]));
    dpitch = fabsf(b->ideal_angles[PITCH] - b->cur_angles[PITCH]);

    if (is_pipe && dist > 82.0f)
        return;

    /* Don't fire Bazooka or Grenade Launcher at point-blank range or into a wall right in our face! */
    if (is_bazooka || is_grenade)
    {
        vec3_t fwd, check;
        trace_t tr;
        if (dist < 165.0f)
            return;
        AngleVectors(b->cur_angles, fwd, NULL, NULL);
        VectorMA(eye, 144.0f, fwd, check);
        tr = gi.trace(eye, vec3_origin, vec3_origin, check, bot_ent, MASK_SOLID);
        if (tr.fraction < 1.0f)
            return;
    }

    /* Friendly-fire safety check in teamplay */
    if (teamplay && teamplay->value && !((int)dmflags->value & DF_NO_FRIENDLY_FIRE))
    {
        vec3_t fwd, check;
        trace_t tr;
        AngleVectors(b->cur_angles, fwd, NULL, NULL);
        VectorMA(eye, dist, fwd, check);
        tr = gi.trace(eye, vec3_origin, vec3_origin, check, bot_ent, MASK_SHOT);
        if (tr.ent && tr.ent->client && tr.ent->client->pers.team == bot_ent->client->pers.team)
            return;
    }

    {
        float yaw_tol = (dist < 220.0f) ? 22.0f : 14.0f;
        float pitch_tol = (dist < 220.0f) ? 24.0f : 16.0f;
        if (dyaw < yaw_tol && dpitch < pitch_tol)
        {
            /* Persona burst discipline at long range.
             * NOTE: Never gate uncooled HMG on client->pers.hmg_shots — in Kingpin MonkeyMod
             * hmg_shots is strictly the remaining cooled-shot counter (0 whenever uncooled);
             * Weapon_Barmachinegun handles uncooled 3-round heat pauses natively! */
            qboolean burst_pause = false;
            if (!is_hmg && b->profile.burst_discipline > 0.50f && dist > 420.0f)
            {
                if (level.time > b->burst_on_until)
                {
                    if (level.time < b->burst_off_until)
                        burst_pause = true;
                    else
                    {
                        b->burst_on_until = level.time + 0.35f + (1.0f - b->profile.burst_discipline) * 0.55f;
                        b->burst_off_until = b->burst_on_until + 0.14f + b->profile.burst_discipline * 0.16f;
                    }
                }
            }

            if (!burst_pause)
                ucmd->buttons |= BUTTON_ATTACK;
        }
    }
}

/* =========================================================================
 * Persona Combat Movement (Strafe Rhythm, Range-Keeping, Jump & Crouch)
 * ========================================================================= */
static qboolean jb_goal_is_real_weapon(const jb_bot_t *b)
{
    if (!b || b->goal_type != JB_GOAL_ITEM || !b->goal_ent || !b->goal_ent->inuse || !b->goal_ent->classname)
        return false;
    if (strncmp(b->goal_ent->classname, "weapon_", 7) != 0)
        return false;
    if (!strcmp(b->goal_ent->classname, "weapon_pistol") || !strcmp(b->goal_ent->classname, "weapon_crowbar"))
        return false;
    return true;
}

void JB_CombatMoveModifier(edict_t *bot_ent, jb_bot_t *b, float dt, usercmd_t *ucmd)
{
    float dist, pref_dist, agg;
    qboolean evasive_flee = false;
    qboolean underarmed = false;
    qboolean grabbing_weapon = false;
    (void)dt;

    if (!b->enemy || b->enemy_lost_time > 0.0f)
        return;

    /* Never disrupt active stuck-escape maneuvers or mid-air jump arcs */
    if (b->escape_until > level.time || b->stuck_accum > 0.30f || b->air_jumping)
        return;

    dist = VectorDistance(bot_ent->s.origin, b->enemy->s.origin);
    underarmed = !JB_BotHasRealWeapon(bot_ent);
    grabbing_weapon = (underarmed && jb_goal_is_real_weapon(b) &&
                       VectorDistance(bot_ent->s.origin, b->goal_pos) < 520.0f) ? true : false;

    /* 1. Flee-to-weapon discipline: real Kingpin players (3.2% pistol shots in demos) sprint straight
     * for a nearby Shotgun/Tommy/HMG rather than dueling armed opponents with the Pistol! */
    if (grabbing_weapon)
        evasive_flee = true;
    else if (underarmed && b->enemy->health >= 35 && dist > 150.0f)
        evasive_flee = true;

    /* 2. Bagman carrier extraction & low-HP disengage: keep running our nav route with light juking! */
    if (b->goal_type == JB_GOAL_BM_DEPOSIT && JB_BotTotalCash(bot_ent) >= 60)
        evasive_flee = true;
    if (bot_ent->health < (int)b->profile.retreat_hp && b->goal_type == JB_GOAL_ITEM)
        evasive_flee = true;

    /* Flip strafe direction with persona's demo-mined strafe frequency */
    if (level.time >= b->next_strafe_flip)
    {
        float freq = b->profile.strafe_freq > 0.30f ? b->profile.strafe_freq : 0.50f;
        float period = 0.85f / freq;
        b->strafe_dir = (b->strafe_dir >= 0.0f) ? -1.0f : 1.0f;
        b->next_strafe_flip = level.time + period * (0.65f + random() * 0.7f);
    }

    if (evasive_flee)
    {
        /* If sprinting to grab a nearby Shotgun/Tommy/HMG, NEVER backpedal away from it — commit cleanly! */
        if (grabbing_weapon)
        {
            ucmd->sidemove = (short)(ucmd->sidemove * 0.85f + b->strafe_dir * 65.0f);
            return;
        }
        /* Keep running full speed along our weapon/retreat/banking nav path while juking laterally.
         * If our nav forward happens to charge straight toward a close enemy while underarmed, peel away! */
        if (underarmed && dist < 380.0f && ucmd->forwardmove > 120)
        {
            vec3_t fwd, to_e;
            AngleVectors(b->cur_angles, fwd, NULL, NULL);
            fwd[2] = 0.0f; VectorNormalize(fwd);
            VectorSubtract(b->enemy->s.origin, bot_ent->s.origin, to_e);
            to_e[2] = 0.0f; VectorNormalize(to_e);
            if (DotProduct(fwd, to_e) > 0.55f &&
                (b->goal_type != JB_GOAL_ITEM || VectorDistance(bot_ent->s.origin, b->goal_pos) > 280.0f))
            {
                vec3_t back_end;
                trace_t btr;
                VectorMA(bot_ent->s.origin, -56.0f, fwd, back_end);
                btr = gi.trace(bot_ent->s.origin, bot_ent->mins, bot_ent->maxs, back_end, bot_ent, MASK_PLAYERSOLID);
                ucmd->forwardmove = (btr.fraction > 0.65f) ? (short)(-240.0f * b->profile.move_pace) : 0;
                ucmd->sidemove = (short)(b->strafe_dir * 260.0f * b->profile.move_pace);
                return;
            }
        }
        ucmd->sidemove = (short)(ucmd->sidemove * 0.70f + b->strafe_dir * 125.0f);
        return;
    }

    agg = (teamplay && teamplay->value) ? b->profile.aggression : b->profile.dm_aggression;
    pref_dist = b->profile.engage_dist;
    if (bot_ent->client->pers.weapon && bot_ent->client->pers.weapon->pickup_name)
    {
        const char *wn = bot_ent->client->pers.weapon->pickup_name;
        if (!strcmp(wn, "Shotgun")) pref_dist = b->profile.dist_shotgun;
        else if (!strcmp(wn, "FlameThrower")) pref_dist = 180.0f;
        else if (!strcmp(wn, "Pipe") || !strcmp(wn, "Crowbar")) pref_dist = 48.0f;
        else if (!strcmp(wn, "Bazooka")) pref_dist = b->profile.dist_bazooka;
        else if (!strcmp(wn, "Heavy machinegun")) pref_dist = b->profile.dist_hmg;
        else if (!strcmp(wn, "Tommygun")) pref_dist = b->profile.dist_tommy;
    }
    /* High-aggression players push tighter; cautious players hold slightly further range */
    pref_dist *= (1.20f - agg * 0.42f);

    /* Check side, forward, and backward wall clearance so combat movement NEVER pins bots into walls! */
    {
        vec3_t fwd, right, check_end;
        trace_t tr;
        float strafe_amp;
        AngleVectors(b->cur_angles, fwd, right, NULL);
        fwd[2] = 0.0f; VectorNormalize(fwd);
        right[2] = 0.0f; VectorNormalize(right);

        VectorMA(bot_ent->s.origin, b->strafe_dir * 68.0f, right, check_end);
        tr = gi.trace(bot_ent->s.origin, bot_ent->mins, bot_ent->maxs, check_end, bot_ent, MASK_PLAYERSOLID);
        if (tr.fraction < 0.70f)
            b->strafe_dir = -b->strafe_dir;

        /* Persona-distinct strafe speed & range-keeping */
        strafe_amp = 185.0f + b->profile.strafe_freq * 80.0f;
        if (strafe_amp > 320.0f) strafe_amp = 320.0f;
        ucmd->sidemove = (short)(b->strafe_dir * strafe_amp * b->profile.move_pace);

        if (dist < pref_dist * 0.62f && pref_dist > 140.0f)
        {
            VectorMA(bot_ent->s.origin, -56.0f, fwd, check_end);
            tr = gi.trace(bot_ent->s.origin, bot_ent->mins, bot_ent->maxs, check_end, bot_ent, MASK_PLAYERSOLID);
            ucmd->forwardmove = (tr.fraction > 0.65f) ? (short)(-220.0f * b->profile.move_pace) : 0;
        }
        else if (dist > pref_dist * 1.22f)
        {
            VectorMA(bot_ent->s.origin, 56.0f, fwd, check_end);
            tr = gi.trace(bot_ent->s.origin, bot_ent->mins, bot_ent->maxs, check_end, bot_ent, MASK_PLAYERSOLID);
            ucmd->forwardmove = (tr.fraction > 0.65f) ? (short)((230.0f + agg * 90.0f) * b->profile.move_pace) : 0;
        }
    }

    /* Persona crouch-shooting signature (e.g. Rossi/TainT crouch-peek visibly; low-crouch personas stay upright) */
    if (b->profile.crouch_rate >= 0.22f && dist > 190.0f && dist < 850.0f &&
        bot_ent->groundentity && b->crouch_until < level.time)
    {
        float crouch_p = (b->profile.crouch_rate - 0.12f) * 0.11f;
        if (random() < crouch_p)
            b->crouch_until = level.time + 0.55f + random() * 0.60f;
    }

    /* Persona combat jump signature — ONLY in open space & on long cooldown so bots NEVER hop in place! */
    if (b->profile.jump_rate >= 0.18f && dist > 150.0f && dist < 540.0f &&
        bot_ent->groundentity && b->stuck_accum < 0.15f &&
        b->jump_cooldown < level.time && b->crouch_until < level.time)
    {
        float speed2d = sqrtf(bot_ent->velocity[0] * bot_ent->velocity[0] +
                              bot_ent->velocity[1] * bot_ent->velocity[1]);
        if (speed2d > 150.0f && random() < (b->profile.jump_rate - 0.10f) * 0.032f)
        {
            ucmd->upmove = 260;
            b->jump_cooldown = level.time + 1.8f + random() * 1.4f;
        }
    }
}
