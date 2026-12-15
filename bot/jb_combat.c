/*
 * jb_combat.c -- Human-like target acquisition (honest rear stealth + volume-masked
 *                acoustic hearing), persona weapon mastery & switching, realistic
 *                mouse tracking (strafe-reversal lag, flick overshoot, target-switch
 *                settle), stealth-raid fire discipline, grenade banking & evasion,
 *                post-damage cover duck, and firefight crouch-tapping vs crouch-holding.
 */

#include "jb_bot.h"
#include <math.h>
#include <string.h>

#ifndef JB_PI
#define JB_PI 3.14159265358979323846f
#endif

static qboolean jb_combat_is_bagman(void)
{
    if (!teamplay || teamplay->value <= 0)
        return false;
    if ((int)teamplay->value == TM_GANGBANG)
        return false;
    return (jb_nav.has_safe[1] || jb_nav.has_safe[2]) ? true : false;
}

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
    if (!JB_IsBot(other) && !JB_BehavEnabled(JB_BEHAV_TARGET_HUMANS))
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

static int jb_count_alive_players(void)
{
    int i, cnt = 0;
    int mc = maxclients ? (int)maxclients->value : 0;
    if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (e->inuse && e->client && !e->deadflag && e->health > 0 && e->client->pers.spectator == PLAYING)
            cnt++;
    }
    return cnt;
}

/* =========================================================================
 * Stealth-Raid Fire Discipline (high bm_raid_stealth infiltrates quietly!)
 * ========================================================================= */
qboolean JB_BotShouldStealthHoldFire(const edict_t *bot_ent, const jb_bot_t *b,
                                     const edict_t *enemy, float enemy_dist)
{
    vec3_t efwd, to_me;
    float enemy_facing_dot = 0.0f;

    if (!bot_ent || !b || !enemy || !enemy->client)
        return false;
    if (b->goal_type != JB_GOAL_BM_RAID_SAFE)
        return false;
    if (b->profile.bm_raid_stealth < 0.45f)
        return false;
    /* Always return fire if damaged recently, confronted close, or already right at enemy safe */
    if ((level.time - b->last_hurt_time) <= 1.5f)
        return false;
    if (enemy_dist < 340.0f)
        return false;
    if (VectorDistance((vec_t *)bot_ent->s.origin, (vec_t *)b->goal_pos) < 260.0f)
        return false;

    /* Check if the enemy is actually looking at us */
    {
        vec3_t e_ang;
        VectorCopy(enemy->client->v_angle, e_ang);
        AngleVectors(e_ang, efwd, NULL, NULL);
    }
    VectorSubtract(bot_ent->s.origin, enemy->s.origin, to_me);
    if (VectorLength(to_me) > 4.0f)
    {
        VectorNormalize(to_me);
        enemy_facing_dot = DotProduct(efwd, to_me);
    }
    if (enemy_facing_dot > 0.78f && enemy_dist < 720.0f)
        return false; /* Enemy spotted us — fight back! */

    /* High-stealth raiders (e.g. SaintRat 0.83, MrDamage 0.92, Centurion112 0.61) stay quiet! */
    if (b->profile.bm_raid_stealth >= 0.70f)
        return true;
    return (enemy_dist > 500.0f) ? true : false;
}

/* =========================================================================
 * Target Acquisition: Honest Rear Stealth + Volume-Masked Acoustic Hearing
 *   (No magic 260u rear auto-spot; no artificial front-cone blindness!)
 * ========================================================================= */
void JB_CombatUpdateTarget(edict_t *bot_ent, jb_bot_t *b, float dt)
{
    edict_t *best = NULL;
    float best_score = -1e9f;
    int i, alive_cnt;
    qboolean saw_current = false;
    qboolean allow_hearing = JB_BehavEnabled(JB_BEHAV_HEARING);
    float listen_sens = 1.0f;
    (void)dt;

    /* Validate existing enemy */
    if (b->enemy && !jb_is_enemy(bot_ent, b->enemy))
    {
        b->enemy = NULL;
        b->enemy_lost_time = 0.0f;
    }

    /* Quiet lobbies / 1v1 scenarios naturally heighten listening attentiveness (~1.5x) */
    alive_cnt = jb_count_alive_players();
    if (alive_cnt <= 3)
        listen_sens = 1.50f;
    else if (alive_cnt <= 5)
        listen_sens = 1.25f;

    for (i = 0; i < (int)maxclients->value; i++)
    {
        edict_t *cand = g_edicts + 1 + i;
        float dist, sc;
        qboolean in_cone, heard_now = false;
        float cand_spd2d;
        qboolean cand_ducked;

        if (!jb_is_enemy(bot_ent, cand))
            continue;

        dist = VectorDistance(bot_ent->s.origin, cand->s.origin);
        if (dist > 1750.0f)
            continue;

        cand_spd2d = sqrtf(cand->velocity[0] * cand->velocity[0] + cand->velocity[1] * cand->velocity[1]);
        cand_ducked = (cand->client->ps.pmove.pm_flags & PMF_DUCKED) ? true : false;

        /* Volume-masked acoustic awareness (gunfire & running footsteps vs live noise floor!) */
        if (allow_hearing)
        {
            float src_loud = 0.0f;
            float max_hear_d = 0.0f;
            if (cand->client->weaponstate == WEAPON_FIRING)
            {
                src_loud = 0.90f;
                max_hear_d = 950.0f;
            }
            else if (!cand_ducked && cand_spd2d > 165.0f && cand->groundentity)
            {
                /* Running footsteps: audible in quiet corridors / 1v1, masked by gunfire & loud engine rooms! */
                src_loud = 0.35f;
                max_hear_d = 460.0f * listen_sens;
            }
            else if (!cand_ducked && !cand->groundentity && cand->velocity[2] < -160.0f)
            {
                /* Heavy jump landing */
                src_loud = 0.40f;
                max_hear_d = 500.0f * listen_sens;
            }
            /* Crouched / slow-walking players have loudness ~0.05 -> silent behind FOV! */

            if (src_loud > 0.0f && dist < max_hear_d)
            {
                qboolean same_band = (src_loud >= 0.75f ||
                                      (fabsf(cand->s.origin[2] - bot_ent->s.origin[2]) < 140.0f &&
                                       gi.inPVS(bot_ent->s.origin, cand->s.origin))) ? true : false;
                if (same_band)
                {
                    float att = 1.0f - (dist / max_hear_d);
                    float eff_loud = src_loud * att * listen_sens;
                    float mask_thr = b->local_noise_level * 0.85f + 0.16f;
                    if (eff_loud > mask_thr && (dist < 480.0f || gi.inPVS(bot_ent->s.origin, cand->s.origin)))
                    {
                        heard_now = true;
                        if ((src_loud >= 0.75f || dist < 300.0f) && (level.time - b->threat_time) >= 1.1f)
                        {
                            VectorCopy(cand->s.origin, b->threat_pos);
                            b->threat_time = level.time;
                        }
                    }
                }
            }
        }

        /* Honest perception cone: front ~130 deg FOV, OR heard above noise floor, OR recently hurt us, OR current target */
        in_cone = jb_in_fov(bot_ent, b, cand->s.origin, 65.0f);
        if (!in_cone && !heard_now && cand != b->enemy &&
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
            sc += 210.0f; /* Target stickiness prevents frantic flickering */
        if (cand == b->last_attacker && (level.time - b->last_hurt_time) < 2.0f)
            sc += 260.0f;

        /* Demo-mined Bagman bag-carrier focus (bm_carrier_focus scales priority on bag holders!) */
        if (teamplay && teamplay->value)
        {
            float cf = 0.45f + 1.05f * b->profile.bm_carrier_focus;
            if (cand->client->pers.bagcash > 0)
                sc += 340.0f * cf;
            else if (cand->client->pers.currentcash >= 60)
                sc += 140.0f * cf;
        }

        /* Demo-mined personal rivalry target tie-break (non-suicidal +25..+145) */
        {
            float rlift = JB_GetPersonaRivalLift(&b->profile, cand);
            if (rlift > 1.02f)
            {
                float rbonus = (rlift - 1.0f) * 480.0f;
                if (rbonus > 145.0f) rbonus = 145.0f;
                sc += rbonus;
            }
        }

        /* Demo-mined post-respawn revenge focus on last killer */
        if (cand == b->last_killer_ent && level.time < b->revenge_until)
            sc += 125.0f * b->profile.revenge_drive;

        /* Wounded / reloading finish bonus */
        if (cand->health < 45)
            sc += 145.0f;
        if (cand->client->weaponstate == WEAPON_RELOADING || cand->client->weaponstate == WEAPON_RELOAD_CYCLE)
            sc += 85.0f * b->profile.aggression;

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
            qboolean was_in_fight = (b->enemy != NULL || (level.time - b->last_kill_time) < 0.85f) ? true : false;
            float eff_sk = JB_GetPersonaModeSkill(&b->profile, jb_combat_is_bagman()) * b->skill_mult * (jb_skill ? jb_skill->value : 1.0f);
            vec3_t to_e;
            float snap_dyaw;

            b->enemy = best;
            b->enemy_first_seen = level.time;
            VectorCopy(best->velocity, b->enemy_prev_strafe_vel);

            /* Brief natural target-switch pause (0.18..0.32s) when acquiring a 2nd enemy right after a kill/switch */
            if (was_in_fight)
            {
                float sw = 0.30f - (eff_sk - 0.65f) * 0.14f;
                if (sw < 0.14f) sw = 0.14f;
                if (sw > 0.32f) sw = 0.32f;
                b->target_switch_until = level.time + sw;
            }
            /* Subtle flick overshoot on wide snaps (> 42 deg) */
            VectorSubtract(best->s.origin, bot_ent->s.origin, to_e);
            snap_dyaw = JB_AngleDiff(vectoyaw(to_e), b->cur_angles[YAW]);
            if (fabsf(snap_dyaw) > 42.0f)
            {
                float ov = (2.0f + b->profile.flick_bias * 3.5f) / (0.6f + eff_sk * 0.5f);
                if (ov > 5.5f) ov = 5.5f;
                b->flick_overshoot_yaw = (snap_dyaw > 0.0f) ? ov : -ov;
            }
            else
            {
                b->flick_overshoot_yaw = 0.0f;
            }
        }
        else
        {
            /* Detect enemy strafe-direction reversal -> realistic 0.14..0.24s mouse tracking lag! */
            vec3_t to_e, right_e;
            VectorSubtract(best->s.origin, bot_ent->s.origin, to_e);
            to_e[2] = 0.0f;
            if (VectorLength(to_e) > 32.0f)
            {
                float prev_lat, cur_lat;
                VectorNormalize(to_e);
                VectorSet(right_e, to_e[1], -to_e[0], 0.0f);
                prev_lat = DotProduct(b->enemy_prev_strafe_vel, right_e);
                cur_lat = DotProduct(best->velocity, right_e);
                if ((prev_lat > 85.0f && cur_lat < -85.0f) || (prev_lat < -85.0f && cur_lat > 85.0f))
                {
                    float eff_sk = JB_GetPersonaModeSkill(&b->profile, jb_combat_is_bagman()) * b->skill_mult * (jb_skill ? jb_skill->value : 1.0f);
                    float lag = 0.24f - (eff_sk - 0.65f) * 0.10f;
                    if (lag < 0.12f) lag = 0.12f;
                    if (lag > 0.25f) lag = 0.25f;
                    b->strafe_lag_until = level.time + lag;
                }
                else if (level.time >= b->strafe_lag_until)
                {
                    VectorCopy(best->velocity, b->enemy_prev_strafe_vel);
                }
            }
        }

        b->kill_linger_until = 0.0f;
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
            if (level.time - b->enemy_lost_time > 1.15f)
            {
                b->enemy = NULL;
                b->enemy_lost_time = 0.0f;
            }
        }
    }
    else if (b->enemy_seen_time > 0.0f && (level.time - b->enemy_seen_time) < 4.5f)
    {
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
        return true;
    ci = QweryClipIndex(item);
    if (ci != CLIP_NONE && ent->client->pers.weapon_clip[ci] > 0)
        return true;
    ammo = FindItem(item->ammo);
    if (!ammo)
        return false;
    ai = ITEM_INDEX(ammo);
    return ent->client->pers.inventory[ai] > 0;
}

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

        sc = jb_weap_table[i].base_dps * (0.38f + prefs[ws] * 3.2f);

        switch (ws)
        {
        case JB_W_HMG:
            if (JB_BotHasHMGCooling(bot_ent))
                sc *= 1.35f;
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
            if (enemy_dist < 195.0f) dist_mult = 0.12f;
            else if (enemy_dist < b->profile.dist_bazooka + 260.0f) dist_mult = 1.24f;
            else dist_mult = 0.72f;
            break;
        case JB_W_FLAME:
            if (enemy_dist < 260.0f) dist_mult = 1.50f;
            else dist_mult = 0.10f;
            break;
        case JB_W_GRENADE:
            if (enemy_dist < 185.0f || enemy_dist > 660.0f) dist_mult = 0.25f;
            else dist_mult = 1.25f;
            break;
        case JB_W_PISTOL:
            dist_mult = 0.60f;
            break;
        case JB_W_PIPE:
            dist_mult = (enemy_dist < 85.0f) ? 0.85f : 0.04f;
            break;
        default:
            break;
        }

        sc *= dist_mult;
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
 * Aiming, Per-Weapon Mastery, Strafe-Lag Physics, Corner Banking & Firing
 * ========================================================================= */
void JB_CombatAimAndFire(edict_t *bot_ent, jb_bot_t *b, float dt, usercmd_t *ucmd)
{
    vec3_t eye, aim_pos, dir, target_ang, track_vel;
    float dist, eff_skill, weap_mastery = 1.0f, react_delay, err_scale;
    float dyaw, dpitch;
    qboolean is_bazooka = false, is_grenade = false, is_hmg = false, is_pipe = false;
    qboolean is_shotgun = false, is_tommy = false;
    qboolean visible_now;
    qboolean corner_bank_shot = false;
    qboolean bagman = jb_combat_is_bagman();

    if (!b->enemy || !jb_is_enemy(bot_ent, b->enemy))
        return;

    /* Decay subtle flick overshoot smoothly back to zero */
    if (fabsf(b->flick_overshoot_yaw) > 0.05f)
        b->flick_overshoot_yaw *= expf(-11.0f * dt);
    else
        b->flick_overshoot_yaw = 0.0f;

    if (bot_ent->client->pers.weapon && bot_ent->client->pers.weapon->pickup_name)
    {
        const char *wn = bot_ent->client->pers.weapon->pickup_name;
        if (!strcmp(wn, "Bazooka"))               { is_bazooka = true; weap_mastery = b->profile.m_rocket; }
        else if (!strcmp(wn, "Grenade Launcher")) { is_grenade = true; weap_mastery = b->profile.m_grenade; }
        else if (!strcmp(wn, "Heavy machinegun")) { is_hmg = true;     weap_mastery = b->profile.m_hmg; }
        else if (!strcmp(wn, "Shotgun"))          { is_shotgun = true; weap_mastery = b->profile.m_shotgun; }
        else if (!strcmp(wn, "Tommygun"))         { is_tommy = true;   weap_mastery = b->profile.m_tommy; }
        else if (!strcmp(wn, "Pipe") || !strcmp(wn, "Crowbar")) is_pipe = true;
    }
    if (weap_mastery < 0.85f || weap_mastery > 1.15f)
        weap_mastery = 1.0f;

    eff_skill = JB_GetPersonaModeSkill(&b->profile, bagman) * weap_mastery *
                b->skill_mult * (jb_skill ? jb_skill->value : 1.0f);
    if (eff_skill < 0.25f) eff_skill = 0.25f;
    if (eff_skill > 4.0f)  eff_skill = 4.0f;

    VectorCopy(bot_ent->s.origin, eye);
    eye[2] += bot_ent->viewheight;

    visible_now = (b->enemy_lost_time <= 0.0f) && jb_can_see(bot_ent, b->enemy);
    if (visible_now)
    {
        VectorCopy(b->enemy->s.origin, aim_pos);
        /* During strafe-reversal tracking lag, blend toward previous velocity so aim trails realistically! */
        if (level.time < b->strafe_lag_until)
        {
            VectorCopy(b->enemy_prev_strafe_vel, track_vel);
            VectorMA(aim_pos, 0.09f, b->enemy_prev_strafe_vel, aim_pos);
            VectorMA(aim_pos, -0.09f, b->enemy->velocity, aim_pos);
        }
        else
        {
            VectorCopy(b->enemy->velocity, track_vel);
        }
    }
    else
    {
        float lost_dt = (b->enemy_lost_time > 0.0f) ? (level.time - b->enemy_lost_time) : 0.0f;
        float ext_t = (lost_dt < 0.42f) ? lost_dt : 0.42f;
        vec3_t ext_pos, ext_vel;
        trace_t tr_ext, tr_eye;

        VectorSet(ext_vel, b->enemy_last_vel[0], b->enemy_last_vel[1], 0.0f);
        VectorMA(b->enemy_last_pos, ext_t, ext_vel, ext_pos);
        tr_ext = gi.trace(b->enemy_last_pos, tv(-12.0f, -12.0f, -8.0f), tv(12.0f, 12.0f, 24.0f), ext_pos, bot_ent, MASK_SOLID);
        VectorCopy(tr_ext.endpos, aim_pos);
        VectorCopy(ext_vel, track_vel);

        tr_eye = gi.trace(eye, vec3_origin, vec3_origin, aim_pos, bot_ent, MASK_OPAQUE);
        if (tr_eye.fraction < 0.90f)
            VectorCopy(b->enemy_last_pos, aim_pos);

        /* Corner-banking grenades & splash rockets around doorframes when enemy just ducked behind cover! */
        if ((is_grenade || is_bazooka) && lost_dt > 0.05f && lost_dt < 1.15f)
        {
            const float *wp = bagman ? b->profile.w_bm : b->profile.w_dm;
            float exp_pref = wp[JB_W_BAZOOKA] + wp[JB_W_GRENADE];
            if (exp_pref >= 0.06f && VectorDistance(eye, aim_pos) > 200.0f && VectorDistance(eye, aim_pos) < 780.0f)
                corner_bank_shot = true;
        }
    }

    dist = VectorDistance(eye, aim_pos);

    /* Stealth-raid fire hold (SaintRat/MrDamage/Centurion112 quiet infiltration!) */
    if (JB_BotShouldStealthHoldFire(bot_ent, b, b->enemy, dist))
        return;

    /* Flee-to-weapon discipline when underarmed */
    if (jb_holding_weak_weapon(bot_ent) && !JB_BotHasRealWeapon(bot_ent) &&
        b->enemy->health >= 35 && dist > 460.0f &&
        (level.time - b->last_hurt_time) > 1.0f)
    {
        return;
    }

    /* High-cash carrier extraction disengage */
    if (JB_BotShouldCarrierDisengage(bot_ent, b, dist, true))
        return;

    /* Predictive leading scaled subtly by per-weapon mastery */
    if (is_bazooka)
    {
        float lead_t = (dist / 900.0f) * (0.85f + 0.15f * b->profile.m_rocket);
        if (lead_t > 0.75f) lead_t = 0.75f;
        VectorMA(aim_pos, lead_t, track_vel, aim_pos);
        aim_pos[2] -= 14.0f;
    }
    else if (is_grenade)
    {
        float lead_t = (dist / 650.0f) * (0.85f + 0.15f * b->profile.m_grenade);
        if (lead_t > 0.70f) lead_t = 0.70f;
        VectorMA(aim_pos, lead_t, track_vel, aim_pos);
        aim_pos[2] += dist * 0.14f;
    }
    else
    {
        aim_pos[2] += (eff_skill > 1.25f) ? 16.0f : 8.0f;
        VectorMA(aim_pos, 0.04f, track_vel, aim_pos);
    }

    /* Smoothly drifting continuous aim error (reduced jitter jumps, smooth exponential blend) */
    if (level.time >= b->next_aim_err_time)
    {
        float ny, np;
        err_scale = 7.2f / (0.48f + eff_skill * 1.18f);
        if (err_scale < 0.65f) err_scale = 0.65f;
        if (err_scale > 11.5f) err_scale = 11.5f;
        ny = crandom() * err_scale;
        np = crandom() * (err_scale * 0.62f);
        b->aim_err_yaw = b->aim_err_yaw * 0.55f + ny * 0.45f;
        b->aim_err_pitch = b->aim_err_pitch * 0.55f + np * 0.45f;
        b->next_aim_err_time = level.time + 0.18f + random() * 0.14f;
    }

    VectorSubtract(aim_pos, eye, dir);
    vectoangles(dir, target_ang);
    while (target_ang[PITCH] > 180.0f)  target_ang[PITCH] -= 360.0f;
    while (target_ang[PITCH] < -180.0f) target_ang[PITCH] += 360.0f;

    if (!visible_now && !corner_bank_shot)
    {
        float cl_p = target_ang[PITCH];
        if (cl_p > 15.0f)  cl_p = 15.0f;
        if (cl_p < -15.0f) cl_p = -15.0f;
        b->ideal_angles[YAW] = JB_AngleMod(target_ang[YAW]);
        b->ideal_angles[PITCH] = cl_p;
        return;
    }

    b->ideal_angles[YAW] = JB_AngleMod(target_ang[YAW] + b->aim_err_yaw + b->flick_overshoot_yaw);
    b->ideal_angles[PITCH] = target_ang[PITCH] + b->aim_err_pitch;

    if (!JB_BehavEnabled(JB_BEHAV_FIRE))
        return;

    react_delay = 0.32f / (0.55f + eff_skill * 0.78f);
    if (react_delay < 0.06f) react_delay = 0.06f;
    if ((level.time - b->enemy_first_seen < react_delay) ||
        level.time < b->target_switch_until ||
        bot_ent->client->weaponstate == WEAPON_RELOADING ||
        bot_ent->client->weaponstate == WEAPON_RELOAD_CYCLE ||
        bot_ent->client->weaponstate == WEAPON_RELOADING_SPISTOL)
    {
        if (b->ideal_angles[PITCH] > 15.0f)  b->ideal_angles[PITCH] = 15.0f;
        if (b->ideal_angles[PITCH] < -15.0f) b->ideal_angles[PITCH] = -15.0f;
        return;
    }

    dyaw = fabsf(JB_AngleDiff(b->ideal_angles[YAW], b->cur_angles[YAW]));
    dpitch = fabsf(b->ideal_angles[PITCH] - b->cur_angles[PITCH]);

    if (is_pipe && dist > 82.0f)
        return;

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
    (void)is_shotgun;
    (void)is_tommy;
}

/* =========================================================================
 * Persona Combat Movement: Active Grenade Evasion, Post-Damage Cover Duck,
 * Wounded/Reloading Push, Firefight Crouch-Taps vs. Sustained Crouch-Hold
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

static qboolean jb_evade_enemy_grenade(edict_t *bot_ent, jb_bot_t *b, usercmd_t *ucmd)
{
    int i;
    edict_t *threat = NULL;
    float best_d = 265.0f;

    if (!bot_ent || !b)
        return false;

    for (i = (maxclients ? (int)maxclients->value + 1 : 1); i < globals.num_edicts; i++)
    {
        edict_t *e = &g_edicts[i];
        float d;
        if (!e->inuse || !e->classname)
            continue;
        if (strcmp(e->classname, "grenade") != 0 &&
            strcmp(e->classname, "hgrenade") != 0 &&
            strcmp(e->classname, "molotov") != 0 &&
            strcmp(e->classname, "concussion") != 0)
            continue;
        if (e->owner == bot_ent)
            continue;
        if (teamplay && teamplay->value && e->owner && e->owner->client &&
            e->owner->client->pers.team == bot_ent->client->pers.team)
            continue;
        d = VectorDistance(bot_ent->s.origin, e->s.origin);
        if (d < best_d && gi.inPVS(bot_ent->s.origin, e->s.origin))
        {
            best_d = d;
            threat = e;
        }
    }

    if (threat)
    {
        vec3_t away, fwd, right;
        VectorSubtract(bot_ent->s.origin, threat->s.origin, away);
        away[2] = 0.0f;
        if (VectorLength(away) < 4.0f)
            VectorSet(away, 1.0f, 0.0f, 0.0f);
        else
            VectorNormalize(away);
        AngleVectors(b->cur_angles, fwd, right, NULL);
        fwd[2] = 0.0f; VectorNormalize(fwd);
        right[2] = 0.0f; VectorNormalize(right);
        ucmd->forwardmove = (short)(DotProduct(away, fwd) * 380.0f);
        ucmd->sidemove = (short)(DotProduct(away, right) * 380.0f);
        return true;
    }
    return false;
}

void JB_CombatMoveModifier(edict_t *bot_ent, jb_bot_t *b, float dt, usercmd_t *ucmd)
{
    float dist, pref_dist, agg;
    qboolean evasive_flee = false;
    qboolean underarmed = false;
    qboolean grabbing_weapon = false;
    (void)dt;

    if (!JB_BehavEnabled(JB_BEHAV_MOVE))
        return;

    /* Active enemy grenade / molotov evasion overrides normal strafe (<= 260u)! */
    if (JB_BehavEnabled(JB_BEHAV_DODGE) && jb_evade_enemy_grenade(bot_ent, b, ucmd))
        return;

    if (!b->enemy || b->enemy_lost_time > 0.0f)
        return;

    if (!JB_BehavEnabled(JB_BEHAV_DODGE))
        return;

    if (b->escape_until > level.time || b->stuck_accum > 0.30f || b->air_jumping ||
        b->trick_phase != JB_TPHASE_NONE ||
        (b->ladder_time > 0.0f && (level.time - b->ladder_time) <= 0.15f))
        return;

    /* Post-damage cover duck-and-repeek (after >= 45 burst dmg in < 0.5s -> briefly slip behind <= 96u cover!) */
    if (level.time < b->cover_duck_until)
    {
        vec3_t to_cov, fwd, right;
        VectorSubtract(b->cover_duck_pos, bot_ent->s.origin, to_cov);
        to_cov[2] = 0.0f;
        if (VectorLength(to_cov) > 20.0f)
        {
            VectorNormalize(to_cov);
            AngleVectors(b->cur_angles, fwd, right, NULL);
            fwd[2] = 0.0f; VectorNormalize(fwd);
            right[2] = 0.0f; VectorNormalize(right);
            ucmd->forwardmove = (short)(DotProduct(to_cov, fwd) * 340.0f);
            ucmd->sidemove = (short)(DotProduct(to_cov, right) * 340.0f);
            return;
        }
    }

    dist = VectorDistance(bot_ent->s.origin, b->enemy->s.origin);
    underarmed = !JB_BotHasRealWeapon(bot_ent);
    grabbing_weapon = (underarmed && jb_goal_is_real_weapon(b) &&
                       VectorDistance(bot_ent->s.origin, b->goal_pos) < 520.0f) ? true : false;

    if (grabbing_weapon)
        evasive_flee = true;
    else if (underarmed && b->enemy->health >= 35 && dist > 150.0f)
        evasive_flee = true;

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

        VectorMA(bot_ent->s.origin, b->strafe_dir * 52.0f, right, check_end);
        str = gi.trace(bot_ent->s.origin, bot_ent->mins, bot_ent->maxs, check_end, bot_ent, MASK_PLAYERSOLID);

        if (grabbing_weapon)
        {
            if (str.fraction > 0.72f)
                ucmd->sidemove = (short)(ucmd->sidemove * 0.85f + b->strafe_dir * 60.0f);
            return;
        }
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
    pref_dist *= (1.20f - agg * 0.42f);

    /* Wounded / reloading enemy push instinct for aggressive personas */
    if (agg >= 0.52f && (b->enemy->health < 40 || b->enemy->client->weaponstate == WEAPON_RELOADING))
        pref_dist *= 0.72f;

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
                b->strafe_dir = -b->strafe_dir;
                b->next_strafe_flip = level.time + 0.55f;
                ucmd->sidemove = (short)(b->strafe_dir * strafe_amp * b->profile.move_pace);
            }
            else
            {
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

    /* 1. Firefight crouch-tapping (crouch_tap_rate: quick 0.18..0.34s mid-duel taps, e.g. Joyeuse/willy/ItzSlayR/Rossi!) */
    if (b->profile.crouch_tap_rate >= 0.18f && dist > 140.0f && dist < 800.0f &&
        bot_ent->groundentity && level.time >= b->next_crouch_tap_time && b->crouch_until < level.time)
    {
        float tap_p = b->profile.crouch_tap_rate * 0.13f;
        if (random() < tap_p)
        {
            float dur = 0.18f + random() * 0.16f;
            b->crouch_tap_until = level.time + dur;
            b->next_crouch_tap_time = level.time + dur + 0.85f + random() * 0.75f;
        }
    }
    /* 2. Sustained crouch-holding (crouch_rate: longer 0.55..1.10s holds, e.g. SaintRat 0.62!) */
    else if (b->profile.crouch_rate >= 0.22f && dist > 190.0f && dist < 850.0f &&
             bot_ent->groundentity && b->crouch_until < level.time && b->crouch_tap_until < level.time)
    {
        float crouch_p = (b->profile.crouch_rate - 0.12f) * 0.12f;
        if (random() < crouch_p)
            b->crouch_until = level.time + 0.55f + random() * 0.55f;
    }

    if (b->crouch_tap_until > level.time || b->crouch_until > level.time)
        ucmd->upmove = -200;

    /* Persona combat jump signature */
    if (JB_BehavEnabled(JB_BEHAV_JUMPPADS) && b->profile.jump_rate >= 0.18f && dist > 150.0f && dist < 540.0f &&
        bot_ent->groundentity && b->stuck_accum < 0.15f &&
        b->jump_cooldown < level.time && b->crouch_until < level.time && b->crouch_tap_until < level.time)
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

    eff_cash = (float)cur_cash + (float)bag_cash * 1.45f;
    ratio = eff_cash / thr;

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

    if (bag_cash > 0)
        base += 55.0f + (float)bag_cash * 0.45f;

    if (bag_cash >= MAX_BAGCASH_PLAYER - 10 || cur_cash >= MAX_CASH_PLAYER - 10)
    {
        if (base < 580.0f) base = 580.0f;
        else               base += 50.0f;
    }

    cash_factor = eff_cash / 30.0f;
    if (cash_factor > 1.0f) cash_factor = 1.0f;

    if (dist_home < 0.0f) dist_home = 0.0f;
    if (dist_home < 600.0f)
        prox = (95.0f + 35.0f * (1.0f - dist_home / 600.0f)) * cash_factor;
    else if (dist_home < 1200.0f)
        prox = (35.0f + 60.0f * (1.0f - (dist_home - 600.0f) / 600.0f)) * cash_factor;
    else
        prox = (35.0f / (1.0f + (dist_home - 1200.0f) / 1000.0f)) * cash_factor;

    hp_bonus = 0.0f;
    if (hp < 75)
    {
        float hp_t = (75.0f - (float)hp) / 35.0f;
        if (hp_t > 1.2f) hp_t = 1.2f;
        hp_bonus = hp_t * 78.0f * cash_factor;
    }

    if (special_safe && (team_cash_zero || cash_spot_empty))
        base += 145.0f;
    else if (special_safe && total_cash >= 20)
        base += 95.0f;
    else if (!special_safe && (team_cash_zero || cash_spot_empty) && total_cash >= 20)
        base += (total_cash >= 30) ? 70.0f : 55.0f;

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
        if (b->goal_type != JB_GOAL_BM_DEPOSIT)
            return false;
        if (enemy_dist <= 540.0f || (level.time - b->last_hurt_time) <= 1.2f)
            return false;
        if (bag_cash > 0 || (float)cur_cash >= greedy || (total_cash >= (int)thr && bot_ent->health < 55))
            return true;
        return false;
    }

    if (b->goal_type == JB_GOAL_BM_DEPOSIT &&
        (bag_cash > 0 || (float)total_cash >= thr || (total_cash >= 30 && bot_ent->health < 65)))
    {
        return true;
    }
    if (bag_cash >= 60 || (float)cur_cash >= greedy)
        return true;

    return false;
}
