/*
 * jb_combat.c -- Human-like target acquisition, persona-driven weapon
 *                switching, smooth angular tracking with predictive leading,
 *                burst/heat discipline, and decoupled combat strafing.
 */

#include "jb_bot.h"
#include <math.h>
#include <string.h>

#ifndef JB_PI
#define JB_PI 3.14159265358979323846f
#endif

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

        /* Honest audio awareness: detect nearby enemy gunfire even outside FOV or around corners! */
        if (dist < 900.0f && cand->client->weaponstate == WEAPON_FIRING &&
            (dist < 620.0f || gi.inPVS(bot_ent->s.origin, cand->s.origin)))
        {
            VectorCopy(cand->s.origin, b->threat_pos);
            b->threat_time = level.time;
        }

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
        VectorCopy(best->velocity, b->enemy_last_vel);
        VectorCopy(best->s.origin, b->threat_pos);
        b->threat_time = level.time;
        b->enemy_seen_time = level.time;
        b->enemy_lost_time = 0.0f;
    }
    else if (b->enemy)
    {
        if (!saw_current)
        {
            if (b->enemy_lost_time <= 0.0f)
                b->enemy_lost_time = level.time;
            /* Keep tracking briefly around corner (~0.85s) then return smoothly to cruising gaze */
            if (level.time - b->enemy_lost_time > 0.85f)
            {
                b->enemy = NULL;
                b->enemy_lost_time = 0.0f;
            }
        }
    }
    else if (b->enemy_seen_time > 0.0f && (level.time - b->enemy_seen_time) < 4.5f)
    {
        /* Pick up gunfire cues written by JB_OnGunSound (sets enemy_seen_time = level.time - 2.0f) */
        float cue_time = b->enemy_seen_time + 2.0f;
        if (cue_time > level.time) cue_time = level.time;
        if (cue_time > b->threat_time)
        {
            VectorCopy(b->enemy_last_pos, b->threat_pos);
            b->threat_time = cue_time;
        }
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
 * Critically-Damped Human Gaze & View-Angle Controller
 *   - Analytical 2nd-order critically-damped spring (zero overshoot, smooth accel/decel!)
 *   - Distinct calm CRUISE envelope vs ALERT peek vs COMBAT flick/tracking
 *   - Records exact Gate 3 cruising yaw-rate, reversal & pitch telemetry
 * ========================================================================= */
static float jb_spring_step(float diff_to_target, float *vel_io, float omega, float max_rate, float deadzone, float dt)
{
    float e0, c2, exp_f, e1, v1, step, max_step;

    if (fabsf(diff_to_target) < deadzone && fabsf(*vel_io) < 10.0f)
    {
        *vel_io *= expf(-omega * 2.5f * dt);
        return 0.0f;
    }

    e0 = -diff_to_target;
    c2 = (*vel_io) + omega * e0;
    exp_f = expf(-omega * dt);
    e1 = (e0 + c2 * dt) * exp_f;
    v1 = ((*vel_io) - omega * c2 * dt) * exp_f;
    step = e1 - e0;

    max_step = max_rate * dt;
    if (step > max_step)
    {
        step = max_step;
        v1 = max_rate;
    }
    else if (step < -max_step)
    {
        step = -max_step;
        v1 = -max_rate;
    }

    if (v1 > max_rate)  v1 = max_rate;
    if (v1 < -max_rate) v1 = -max_rate;
    *vel_io = v1;
    return step;
}

void JB_SmoothAnglesEx(jb_bot_t *b, float dt, int gaze_mode, float max_turn_deg_per_sec)
{
    float omega_y, omega_p, max_y, max_p, dz_y, dz_p;
    float old_yaw, dy, dp, step_y, step_p;

    if (!b)
        return;
    if (dt < 0.005f) dt = 0.005f;
    if (dt > 0.15f)  dt = 0.15f;

    b->gaze_mode = gaze_mode;
    old_yaw = b->cur_angles[YAW];

    if (gaze_mode == JB_GAZE_COMBAT)
    {
        float flick = b->profile.flick_bias;
        if (flick < 0.0f) flick = 0.0f;
        if (flick > 1.0f) flick = 1.0f;
        omega_y = 14.0f + flick * 9.0f;
        omega_p = 12.0f + flick * 6.0f;
        max_y = max_turn_deg_per_sec;
        if (max_y < 220.0f) max_y = 220.0f;
        if (max_y > 640.0f) max_y = 640.0f;
        /* Cap combat pitch rate <=145 deg/s (>2.2x human combat p95 64.8 deg/s; prevents >20 deg/tick snaps!) */
        max_p = max_y * 0.45f;
        if (max_p > 145.0f) max_p = 145.0f;
        dz_y = 0.0f;
        dz_p = 0.0f;
    }
    else if (gaze_mode == JB_GAZE_ALERT)
    {
        omega_y = 5.6f;
        omega_p = 5.0f;
        max_y = 170.0f;
        max_p = 54.0f;
        dz_y = 2.2f;
        dz_p = 1.2f;
    }
    else
    {
        /* Calm, watchable human cruising camera (crisp omega_y=3.0/max_y=145 turn speed + calm 10.5-deg steady deadzone!) */
        omega_y = 3.0f;
        omega_p = 3.8f;
        max_y = 145.0f;
        max_p = 42.0f;
        dz_y = 10.5f;
        dz_p = 1.4f;
    }

    dy = JB_AngleDiff(b->ideal_angles[YAW], b->cur_angles[YAW]);
    step_y = jb_spring_step(dy, &b->yaw_vel, omega_y, max_y, dz_y, dt);
    b->cur_angles[YAW] = JB_AngleMod(b->cur_angles[YAW] + step_y);

    dp = b->ideal_angles[PITCH] - b->cur_angles[PITCH];
    step_p = jb_spring_step(dp, &b->pitch_vel, omega_p, max_p, dz_p, dt);
    b->cur_angles[PITCH] += step_p;
    if (b->cur_angles[PITCH] > 78.0f)  b->cur_angles[PITCH] = 78.0f;
    if (b->cur_angles[PITCH] < -78.0f) b->cur_angles[PITCH] = -78.0f;
    b->cur_angles[ROLL] = 0.0f;

    /* Gate 3 telemetry: measure actual cruising yaw-rate, peak rate, reversals (>15 deg/s) & |pitch| */
    if (gaze_mode == JB_GAZE_CRUISE)
    {
        float actual_dy = JB_AngleDiff(b->cur_angles[YAW], old_yaw);
        float yaw_rate = actual_dy / dt;
        float abs_rate = fabsf(yaw_rate);

        b->cruise_time += dt;
        b->cruise_yaw_deg_total += fabsf(actual_dy);
        b->cruise_yaw_samples++;
        b->cruise_pitch_abs_total += fabsf(b->cur_angles[PITCH]);
        if (abs_rate > b->cruise_yaw_rate_max)
            b->cruise_yaw_rate_max = abs_rate;

        if (abs_rate > 15.0f)
        {
            float sgn = (yaw_rate > 0.0f) ? 1.0f : -1.0f;
            if (b->cruise_last_yaw_sign != 0.0f && sgn != b->cruise_last_yaw_sign)
                b->cruise_yaw_reversals++;
            b->cruise_last_yaw_sign = sgn;
            b->cruise_last_yaw_time = level.time;
        }
    }
    else if (gaze_mode == JB_GAZE_COMBAT)
    {
        b->cruise_last_yaw_sign = 0.0f;
    }
}

void JB_SmoothAngles(jb_bot_t *b, float dt, float max_turn_deg_per_sec)
{
    JB_SmoothAnglesEx(b, dt, (b && b->enemy) ? JB_GAZE_COMBAT : JB_GAZE_CRUISE, max_turn_deg_per_sec);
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
    {
        VectorCopy(b->enemy->s.origin, aim_pos);
    }
    else
    {
        /* Extrapolate last-seen enemy velocity along cover edge so bot pre-aims the re-peek lane! */
        float lost_dt = (b->enemy_lost_time > 0.0f) ? (level.time - b->enemy_lost_time) : 0.0f;
        float ext_t = (lost_dt < 0.42f) ? lost_dt : 0.42f;
        vec3_t ext_pos, ext_vel;
        trace_t tr_ext, tr_eye;

        VectorSet(ext_vel, b->enemy_last_vel[0], b->enemy_last_vel[1], 0.0f);
        VectorMA(b->enemy_last_pos, ext_t, ext_vel, ext_pos);
        tr_ext = gi.trace(b->enemy_last_pos, tv(-12.0f, -12.0f, -8.0f), tv(12.0f, 12.0f, 24.0f), ext_pos, bot_ent, MASK_SOLID);
        VectorCopy(tr_ext.endpos, aim_pos);

        /* If extrapolated point disappeared behind wall, hold aim right at the visible corner edge! */
        tr_eye = gi.trace(eye, vec3_origin, vec3_origin, aim_pos, bot_ent, MASK_OPAQUE);
        if (tr_eye.fraction < 0.90f)
            VectorCopy(b->enemy_last_pos, aim_pos);
    }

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

    /* Empirical 2025-2026 Bagman carrier disengage: high-cash / stolen-bag carriers cut long-range
     * firing in half (22.1% -> 11.3%; 8.0% near safe) and sprint straight home instead of trading
     * potshots! Still return fire defensively at close threats (<=540u) or if hit recently (<1.2s). */
    if (JB_BotShouldCarrierDisengage(bot_ent, b, dist, true))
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
        float ny, np;
        err_scale = 7.5f / (0.45f + eff_skill * 1.15f);
        if (err_scale < 0.7f) err_scale = 0.7f;
        if (err_scale > 12.0f) err_scale = 12.0f;
        ny = crandom() * err_scale;
        np = crandom() * (err_scale * 0.65f);
        b->aim_err_yaw = b->aim_err_yaw * 0.35f + ny * 0.65f;
        b->aim_err_pitch = b->aim_err_pitch * 0.35f + np * 0.65f;
        b->next_aim_err_time = level.time + 0.28f + random() * 0.22f;
    }

    VectorSubtract(aim_pos, eye, dir);
    vectoangles(dir, target_ang);
    while (target_ang[PITCH] > 180.0f)  target_ang[PITCH] -= 360.0f;
    while (target_ang[PITCH] < -180.0f) target_ang[PITCH] += 360.0f;

    if (!visible_now)
    {
        /* Occluded enemy re-peek: keep gaze calmly level ([-15, +15] deg pitch) instead of staring
         * straight up/down +-45 deg through floors/bridges (e.g. team_green_river canal vs upper deck)! */
        float cl_p = target_ang[PITCH];
        if (cl_p > 15.0f)  cl_p = 15.0f;
        if (cl_p < -15.0f) cl_p = -15.0f;
        b->ideal_angles[YAW] = JB_AngleMod(target_ang[YAW]);
        b->ideal_angles[PITCH] = cl_p;
        return;
    }

    b->ideal_angles[YAW] = JB_AngleMod(target_ang[YAW] + b->aim_err_yaw);
    b->ideal_angles[PITCH] = target_ang[PITCH] + b->aim_err_pitch;

    /* Human reaction delay on freshly spotted target or while reloading: keep non-firing pitch calm [-15,+15]! */
    react_delay = 0.34f / (0.55f + eff_skill * 0.75f);
    if (react_delay < 0.06f) react_delay = 0.06f;
    if ((level.time - b->enemy_first_seen < react_delay) ||
        bot_ent->client->weaponstate == WEAPON_RELOADING ||
        bot_ent->client->weaponstate == WEAPON_RELOAD_CYCLE ||
        bot_ent->client->weaponstate == WEAPON_RELOADING_SPISTOL)
    {
        if (b->ideal_angles[PITCH] > 15.0f)  b->ideal_angles[PITCH] = 15.0f;
        if (b->ideal_angles[PITCH] < -15.0f) b->ideal_angles[PITCH] = -15.0f;
        return;
    }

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

    /* Never disrupt active stuck-escape maneuvers, mid-air jump arcs, or active ladder climbs */
    if (b->escape_until > level.time || b->stuck_accum > 0.30f || b->air_jumping ||
        (b->ladder_time > 0.0f && (level.time - b->ladder_time) <= 0.15f))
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

    /* 2. Bagman carrier extraction & low-HP disengage: keep running our nav route with light juking
     *    instead of stopping to duel/chase when carrying meaningful cash or stolen bagcash! */
    if (JB_BotShouldCarrierDisengage(bot_ent, b, dist, false))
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
        vec3_t fwd, right, check_end;
        trace_t str;
        AngleVectors(b->cur_angles, fwd, right, NULL);
        fwd[2] = 0.0f; VectorNormalize(fwd);
        right[2] = 0.0f; VectorNormalize(right);

        /* Verify lateral clearance before adding juke sidemove so fleeing never clips doorframes! */
        VectorMA(bot_ent->s.origin, b->strafe_dir * 52.0f, right, check_end);
        str = gi.trace(bot_ent->s.origin, bot_ent->mins, bot_ent->maxs, check_end, bot_ent, MASK_PLAYERSOLID);

        /* If sprinting to grab a nearby Shotgun/Tommy/HMG, NEVER backpedal away from it — commit cleanly! */
        if (grabbing_weapon)
        {
            if (str.fraction > 0.72f)
                ucmd->sidemove = (short)(ucmd->sidemove * 0.85f + b->strafe_dir * 60.0f);
            return;
        }
        /* Keep running full speed along our weapon/retreat/banking nav path while juking laterally.
         * If our nav forward happens to charge straight toward a close enemy while underarmed, peel away! */
        if (underarmed && dist < 380.0f && ucmd->forwardmove > 120)
        {
            vec3_t to_e;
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
                if (str.fraction > 0.65f)
                    ucmd->sidemove = (short)(b->strafe_dir * 250.0f * b->profile.move_pace);
                return;
            }
        }
        if (str.fraction > 0.72f)
            ucmd->sidemove = (short)(ucmd->sidemove * 0.75f + b->strafe_dir * 110.0f);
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

    /* Check BOTH left & right wall clearance + floor continuity so combat strafing NEVER grinds walls or falls! */
    {
        vec3_t fwd, right, check_end, opp_end;
        trace_t tr, tr_opp;
        float strafe_amp, cur_f, opp_f;
        AngleVectors(b->cur_angles, fwd, right, NULL);
        fwd[2] = 0.0f; VectorNormalize(fwd);
        right[2] = 0.0f; VectorNormalize(right);

        VectorMA(bot_ent->s.origin, b->strafe_dir * 64.0f, right, check_end);
        tr = gi.trace(bot_ent->s.origin, bot_ent->mins, bot_ent->maxs, check_end, bot_ent, MASK_PLAYERSOLID);
        cur_f = tr.fraction;

        VectorMA(bot_ent->s.origin, -b->strafe_dir * 64.0f, right, opp_end);
        tr_opp = gi.trace(bot_ent->s.origin, bot_ent->mins, bot_ent->maxs, opp_end, bot_ent, MASK_PLAYERSOLID);
        opp_f = tr_opp.fraction;

        strafe_amp = 185.0f + b->profile.strafe_freq * 80.0f;
        if (strafe_amp > 320.0f) strafe_amp = 320.0f;

        if (cur_f < 0.65f)
        {
            if (opp_f >= 0.65f)
            {
                /* Current strafe side blocked, opposite side open -> flip cleanly! */
                b->strafe_dir = -b->strafe_dir;
                b->next_strafe_flip = level.time + 0.55f;
                ucmd->sidemove = (short)(b->strafe_dir * strafe_amp * b->profile.move_pace);
            }
            else
            {
                /* Tight narrow corridor on BOTH sides -> center gently without wall-grinding! */
                float bias = opp_f - cur_f;
                if (fabsf(bias) > 0.12f)
                    ucmd->sidemove = (short)(-b->strafe_dir * (bias > 0.0f ? 1.0f : -1.0f) * 110.0f);
                else
                    ucmd->sidemove = 0;
            }
        }
        else
        {
            ucmd->sidemove = (short)(b->strafe_dir * strafe_amp * b->profile.move_pace);
        }

        if (dist < pref_dist * 0.62f && pref_dist > 140.0f)
        {
            VectorMA(bot_ent->s.origin, -56.0f, fwd, check_end);
            tr = gi.trace(bot_ent->s.origin, bot_ent->mins, bot_ent->maxs, check_end, bot_ent, MASK_PLAYERSOLID);
            ucmd->forwardmove = (tr.fraction > 0.65f) ? (short)(-220.0f * b->profile.move_pace) : 0;
        }
        else if (dist > pref_dist * 1.22f)
        {
            /* Bagman carriers holding cash >= threshold (or stolen bagcash) never aggressively
             * W-key chase distant opponents away from their safe! */
            qboolean hold_cash = false;
            if (teamplay && teamplay->value && bot_ent->client)
            {
                float thr = b->profile.bm_deposit_threshold;
                if (thr < 30.0f) thr = 30.0f;
                if (thr > 60.0f) thr = 60.0f;
                if (bot_ent->client->pers.bagcash > 0 ||
                    (float)JB_BotTotalCash(bot_ent) >= thr)
                {
                    hold_cash = true;
                }
            }
            if (!hold_cash)
            {
                VectorMA(bot_ent->s.origin, 56.0f, fwd, check_end);
                tr = gi.trace(bot_ent->s.origin, bot_ent->mins, bot_ent->maxs, check_end, bot_ent, MASK_PLAYERSOLID);
                ucmd->forwardmove = (tr.fraction > 0.65f) ? (short)((230.0f + agg * 90.0f) * b->profile.move_pace) : 0;
            }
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

/* =========================================================================
 * Empirical 2025-2026 Bagman Cash-Return Priority & Carrier Disengage
 * Calibrated from 1,191 Bagman matches (106,090 deposits) & 305,089 POV frames:
 * - Pure currentcash deposits: p25=$25, p50=$40, p75=$70, p90=$105 (53.5% <=$40)
 * - Stolen bagcash adds +7..+15pp return urgency across every sub-cap bracket
 * - Low HP (<=75/<=45) adds +7..+8pp return urgency; proximity (<600u) is strongest
 * - High-cash carriers cut firing ~50% (22.1% -> 11.3%; 8.0% near safe)
 * ========================================================================= */
float JB_BotComputeDepositScore(const jb_persona_t *prof, int cur_cash, int bag_cash, int hp,
                                float dist_home, qboolean special_safe, qboolean team_cash_zero,
                                qboolean cash_spot_empty)
{
    int total_cash = cur_cash + bag_cash;
    float thr_min, thr, greedy, eff_cash, ratio, base, cash_factor, prox, hp_bonus, caution;

    if (total_cash <= 0)
        return 0.0f;

    thr_min = special_safe ? 25.0f : 30.0f;
    thr = (prof && prof->bm_deposit_threshold > 0.0f) ? prof->bm_deposit_threshold : 40.0f;
    if (thr < thr_min) thr = thr_min;
    if (thr > 60.0f)   thr = 60.0f;

    greedy = (prof && prof->bm_deposit_greedy > 0.0f) ? prof->bm_deposit_greedy : (thr + 25.0f);
    if (greedy < thr + 20.0f) greedy = thr + 20.0f;
    if (greedy > 105.0f)      greedy = 105.0f;

    /* Stolen bagcash carries 1.45x effective urgency (empirical +7..+15pp across all brackets) */
    eff_cash = (float)cur_cash + (float)bag_cash * 1.45f;
    ratio = eff_cash / thr;

    /* Smooth strictly-monotonic escalation from $10 upward (zero dead-zone cliff below thr!) */
    if (ratio < 1.0f)
    {
        base = 70.0f + 240.0f * ratio;
    }
    else if (eff_cash <= greedy)
    {
        float t_greed = (eff_cash - thr) / (greedy - thr);
        base = 310.0f + 130.0f * t_greed;
    }
    else
    {
        base = 440.0f + (eff_cash - greedy) * 1.35f;
    }

    /* Additional stolen-bag extraction urgency (p50=$200 immediate sprint home once off enemy safe) */
    if (bag_cash > 0)
        base += 55.0f + (float)bag_cash * 0.45f;

    /* Near-cap / full-bag absolute priority */
    if (bag_cash >= MAX_BAGCASH_PLAYER - 10 || cur_cash >= MAX_CASH_PLAYER - 10)
    {
        if (base < 580.0f) base = 580.0f;
        else               base += 50.0f;
    }

    /* Scale situational modifiers smoothly from $10..$30 so $10 bills don't cause excessive detours */
    cash_factor = eff_cash / 30.0f;
    if (cash_factor > 1.0f) cash_factor = 1.0f;

    /* Distance-to-home proximity bonus (strongest empirical situational driver!) */
    if (dist_home < 0.0f) dist_home = 0.0f;
    if (dist_home < 600.0f)
        prox = (95.0f + 35.0f * (1.0f - dist_home / 600.0f)) * cash_factor;
    else if (dist_home < 1200.0f)
        prox = (35.0f + 60.0f * (1.0f - (dist_home - 600.0f) / 600.0f)) * cash_factor;
    else
        prox = (35.0f / (1.0f + (dist_home - 1200.0f) / 1000.0f)) * cash_factor;

    /* Low-HP vulnerability ramp (hp < 75 ramps smoothly up to +93 at <=33 HP) */
    hp_bonus = 0.0f;
    if (hp < 75)
    {
        float hp_t = (75.0f - (float)hp) / 35.0f;
        if (hp_t > 1.2f) hp_t = 1.2f;
        hp_bonus = hp_t * 78.0f * cash_factor;
    }

    /* First-bank / special-safe vault & crusher responsiveness bonus (critical on 12..16-bot maps
     * like team_rival, team_sr, team_embm_b10 where carriers split cash drops into $10..$30!) */
    if (special_safe && (team_cash_zero || cash_spot_empty))
        base += 145.0f;
    else if (special_safe && total_cash >= 20)
        base += 95.0f;
    else if (!special_safe && team_cash_zero && total_cash >= 30)
        base += 45.0f;

    caution = (prof && prof->bm_carrier_caution > 0.0f) ? prof->bm_carrier_caution : 0.68f;
    if (caution < 0.2f) caution = 0.2f;
    if (caution > 1.0f) caution = 1.0f;

    return (base + prox + hp_bonus) * (0.86f + 0.28f * caution);
}

qboolean JB_BotShouldCarrierDisengage(const edict_t *bot_ent, const jb_bot_t *b,
                                      float enemy_dist, qboolean for_firing)
{
    int cur_cash, bag_cash, total_cash;
    float thr, greedy;

    if (!teamplay || !teamplay->value || !bot_ent || !bot_ent->client || !b)
        return false;

    cur_cash = bot_ent->client->pers.currentcash;
    bag_cash = bot_ent->client->pers.bagcash;
    total_cash = cur_cash + bag_cash;
    if (total_cash <= 0)
        return false;

    thr = (b->profile.bm_deposit_threshold > 0.0f) ? b->profile.bm_deposit_threshold : 40.0f;
    if (thr < 30.0f) thr = 30.0f;
    if (thr > 60.0f) thr = 60.0f;

    greedy = (b->profile.bm_deposit_greedy > 0.0f) ? b->profile.bm_deposit_greedy : (thr + 25.0f);
    if (greedy < thr + 20.0f) greedy = thr + 20.0f;
    if (greedy > 105.0f)      greedy = 105.0f;

    if (for_firing)
    {
        /* Only suppress long-range potshots while actively heading home with high cash/bag
         * and NOT recently shot — always defend close threats (<=540u) or active gunfire! */
        if (b->goal_type != JB_GOAL_BM_DEPOSIT)
            return false;
        if (enemy_dist <= 540.0f || (level.time - b->last_hurt_time) <= 1.2f)
            return false;
        if (bag_cash > 0 || (float)cur_cash >= greedy || (total_cash >= (int)thr && bot_ent->health < 55))
            return true;
        return false;
    }

    /* Movement disengage: keep running nav path home with lateral jukes instead of stopping to duel! */
    if (b->goal_type == JB_GOAL_BM_DEPOSIT &&
        (bag_cash > 0 || (float)total_cash >= thr || (total_cash >= 30 && bot_ent->health < 65)))
    {
        return true;
    }
    if (bag_cash >= 60 || (float)cur_cash >= greedy)
        return true;

    return false;
}
