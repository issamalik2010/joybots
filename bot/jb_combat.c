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
    if (JB_MOD_IS_CRASH())
        return false;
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
    if (!JB_ModIsPlayerAlive(other))
        return false;
    if (other->svflags & SVF_NOCLIENT)
        return false;
    if (!JB_IsBot(other) && !JB_BehavEnabled(JB_BEHAV_TARGET_HUMANS))
        return false;
    if (teamplay && teamplay->value && self->client->pers.team == other->client->pers.team)
        return false;
    return true;
}

static qboolean jb_find_visible_target_z(edict_t *self, edict_t *other, float *out_z_off)
{
    vec3_t start, end;
    float probes[3];
    int i, num_probes = 0;
    qboolean ducked = (other->client && (other->client->ps.pmove.pm_flags & PMF_DUCKED)) ? true : false;

    VectorCopy(self->s.origin, start);
    start[2] += (self->viewheight > 4) ? (float)self->viewheight : 18.0f;

    if (other->waterlevel >= 3)
    {
        probes[num_probes++] = (other->viewheight > 4) ? (float)other->viewheight : 18.0f;
        probes[num_probes++] = 8.0f;
    }
    else if (ducked)
    {
        /* Crouched target (e.g. Crash bomb defuser/planter: maxs[2]=24, viewheight<=16):
         * probe crouched chest (+8), crouched crown (+15), and crouched torso (0) so low crates/props
         * blocking standing chest height (+18) never blind bots to a crouched defuser! */
        probes[num_probes++] = 8.0f;
        probes[num_probes++] = 15.0f;
        probes[num_probes++] = 0.0f;
    }
    else
    {
        float head_z = (other->viewheight > 4) ? (float)other->viewheight : 22.0f;
        probes[num_probes++] = 18.0f;
        if (head_z > 19.0f)
            probes[num_probes++] = head_z;
        probes[num_probes++] = 6.0f;
    }

    VectorCopy(other->s.origin, end);
    end[2] += probes[0];
    if (!gi.inPVS(start, end))
        return false;

    for (i = 0; i < num_probes; i++)
    {
        VectorCopy(other->s.origin, end);
        end[2] += probes[i];
        if (JB_NavHasVisionLOS(start, end, self, other))
        {
            if (out_z_off)
                *out_z_off = probes[i];
            return true;
        }
    }
    return false;
}

static qboolean jb_can_see(edict_t *self, edict_t *other)
{
    return jb_find_visible_target_z(self, other, NULL);
}

/* Return true iff EVERY MASK_SHOT sightline from self eye to enemy is blocked by unbreakable
 * worldspawn/static CONTENTS_WINDOW glass (takedamage == DAMAGE_NO), while breakable func_explosive
 * windows (takedamage != DAMAGE_NO) and peeking body parts still return false! */
qboolean JB_CombatShotBlockedByWorldGlass(const edict_t *self, const edict_t *enemy)
{
    vec3_t start, end;
    float probes[3];
    int i, num_probes = 0;
    qboolean ducked, hit_unbreakable_glass = false;

    if (!self || !enemy || !gi.trace)
        return false;

    VectorCopy(self->s.origin, start);
    start[2] += (self->viewheight > 4) ? (float)self->viewheight : 18.0f;

    ducked = (enemy->client && (enemy->client->ps.pmove.pm_flags & PMF_DUCKED)) ? true : false;
    if (enemy->waterlevel >= 3)
    {
        probes[num_probes++] = (enemy->viewheight > 4) ? (float)enemy->viewheight : 18.0f;
        probes[num_probes++] = 8.0f;
    }
    else if (ducked)
    {
        probes[num_probes++] = 8.0f;
        probes[num_probes++] = 15.0f;
        probes[num_probes++] = 0.0f;
    }
    else
    {
        float head_z = (enemy->viewheight > 4) ? (float)enemy->viewheight : 22.0f;
        probes[num_probes++] = 18.0f;
        if (head_z > 19.0f)
            probes[num_probes++] = head_z;
        probes[num_probes++] = 6.0f;
    }

    for (i = 0; i < num_probes; i++)
    {
        trace_t tr;
        VectorCopy(enemy->s.origin, end);
        end[2] += probes[i];
        tr = gi.trace(start, vec3_origin, vec3_origin, end, (edict_t *)self, MASK_SHOT);
        if (tr.ent == enemy || tr.fraction >= 0.98f)
            return false;
        if (tr.fraction < 0.98f && (tr.contents & CONTENTS_WINDOW) &&
            (!tr.ent || tr.ent->takedamage == DAMAGE_NO))
            hit_unbreakable_glass = true;
    }

    return hit_unbreakable_glass;
}

static qboolean jb_in_fov(edict_t *self, jb_bot_t *b, vec3_t target_pos, float half_hfov_deg, float half_vfov_deg)
{
    vec3_t eye, targ, dir;
    float target_yaw, dyaw, horiz, target_pitch, cur_pitch, dpitch;
    float eff_vfov = half_vfov_deg;

    VectorCopy(self->s.origin, eye);
    eye[2] += (self->viewheight > 4) ? (float)self->viewheight : 22.0f;
    VectorCopy(target_pos, targ);
    targ[2] += 12.0f;
    VectorSubtract(targ, eye, dir);

    target_yaw = vectoyaw(dir);
    dyaw = fabsf(JB_AngleDiff(target_yaw, b->cur_angles[YAW]));
    if (dyaw > half_hfov_deg)
        return false;

    /* Enforce realistic vertical FOV relative to the bot's CURRENT actual view pitch!
     * Walking into a room looking horizontally (pitch ~0) MUST NOT auto-spot silent enemies
     * perched steeply overhead on streetlamps/rafters unless the bot looks up, hears them,
     * takes damage, or has recent combat memory! */
    horiz = sqrtf(dir[0] * dir[0] + dir[1] * dir[1]);
    target_pitch = (horiz > 1.0f || fabsf(dir[2]) > 1.0f) ? (-atan2f(dir[2], horiz) * (180.0f / JB_PI)) : 0.0f;
    cur_pitch = JB_AngleDiff(b->cur_angles[PITCH], 0.0f);
    if (dir[2] > 96.0f && cur_pitch > -14.0f && eff_vfov > 26.0f)
        eff_vfov = 26.0f;
    dpitch = fabsf(target_pitch - cur_pitch);
    return (dpitch <= eff_vfov) ? true : false;
}

static int jb_count_alive_players(void)
{
    int i, cnt = 0;
    int mc = maxclients ? (int)maxclients->value : 0;
    if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (JB_ModIsPlayerAlive(e))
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
    edict_t *seen_raider_best = NULL;
    float seen_raider_best_sc = -1e9f;
    int i, alive_cnt;
    qboolean saw_current = false;
    qboolean allow_hearing = JB_BehavEnabled(JB_BEHAV_HEARING);
    float listen_sens = 1.0f;
    (void)dt;

    if (JB_IsExplorePacifist())
    {
        b->enemy = NULL;
        b->enemy_lost_time = 0.0f;
        return;
    }

    /* Validate existing enemy & spotted bag-raider memory */
    if (b->enemy && !jb_is_enemy(bot_ent, b->enemy))
    {
        b->enemy = NULL;
        b->enemy_lost_time = 0.0f;
    }
    if (b->seen_raider_ent &&
        (!jb_is_enemy(bot_ent, b->seen_raider_ent) || b->seen_raider_ent->client->pers.bagcash <= 0))
    {
        b->seen_raider_ent = NULL;
        b->seen_raider_time = 0.0f;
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

        /* Honest 3D perception cone (horizontal + vertical FOV relative to actual current gaze pitch!):
         * bypasses FOV ONLY when heard above noise floor, recently hurt us, current target, or recent combat memory (<4s)! */
        {
            float half_hfov = (dist < 90.0f) ? 95.0f : ((dist < 220.0f) ? 75.0f : 62.0f);
            float half_vfov = (dist < 130.0f && fabsf(cand->s.origin[2] - bot_ent->s.origin[2]) < 72.0f) ? 38.0f : 30.0f;
            in_cone = jb_in_fov(bot_ent, b, cand->s.origin, half_hfov, half_vfov);
        }
        if (!in_cone && !heard_now && cand != b->enemy &&
            !(cand == b->last_seen_enemy && (level.time - b->last_seen_enemy_time) < 4.0f) &&
            !(cand == b->last_attacker && (level.time - b->last_hurt_time) < 2.2f))
        {
            continue;
        }

        if (!jb_can_see(bot_ent, cand))
            continue;

        if (JB_MOD_IS_CRASH())
            JB_CrashNoteVipSeen(bot_ent, cand);

        if (cand == b->enemy)
            saw_current = true;

        {
            qboolean glass_blocked = JB_CombatShotBlockedByWorldGlass(bot_ent, cand);
            sc = 1200.0f - dist;
            if (glass_blocked)
            {
                /* Enemy seen only through unbreakable glass: keep awareness, but ALWAYS prefer any shootable enemy! */
                sc -= 750.0f;
            }
            else if (cand == b->enemy && b->enemy_lost_time <= 0.0f)
            {
                sc += 275.0f; /* Strong target stickiness prevents 2v2 defuser/attacker oscillation! */
            }
        }
        if (cand == b->last_attacker && (level.time - b->last_hurt_time) < 2.0f)
            sc += 260.0f;

        /* Demo-mined Bagman bag-carrier focus (heavily prioritize visible bag-raiders & remember them for pursuit!) */
        if (jb_combat_is_bagman())
        {
            float cf = 0.55f + 1.05f * b->profile.bm_carrier_focus;
            if (cand->client->pers.bagcash > 0)
            {
                float rsc = (float)cand->client->pers.bagcash * 2.5f - dist;
                sc += 520.0f * cf;
                if (cand->client->pers.bagcash >= 100)
                    sc += 160.0f;
                if (rsc > seen_raider_best_sc)
                {
                    seen_raider_best_sc = rsc;
                    seen_raider_best = cand;
                }
            }
            else if (cand->client->pers.currentcash >= 60)
            {
                sc += 140.0f * cf;
            }
        }
        /* Phase 2 Crash Squad priority targets (VIP, Bomb Carrier, active defuser, VIP attacker) */
        if (JB_MOD_IS_CRASH())
            sc += JB_CrashGetTargetBonus(bot_ent, b, cand);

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

    if (seen_raider_best)
    {
        b->seen_raider_ent = seen_raider_best;
        b->seen_raider_time = level.time;
        VectorCopy(seen_raider_best->s.origin, b->seen_raider_pos);
    }

    if (best)
    {
        if (best != b->enemy)
        {
            qboolean was_in_fight = (b->enemy != NULL || (level.time - b->last_kill_time) < 0.85f) ? true : false;
            qboolean recent_mem = (best == b->last_seen_enemy && (level.time - b->last_seen_enemy_time) < 2.0f) ? true : false;
            float eff_sk = JB_GetPersonaModeSkill(&b->profile, jb_combat_is_bagman()) * b->skill_mult * (jb_skill ? jb_skill->value : 1.0f);
            vec3_t to_e, eye_p, targ_p;
            float snap_dyaw, horiz_e, targ_pitch, cur_pitch, snap_dpitch, acq_d;

            if (eff_sk < 0.25f) eff_sk = 0.25f;

            VectorCopy(bot_ent->s.origin, eye_p);
            eye_p[2] += (bot_ent->viewheight > 4) ? (float)bot_ent->viewheight : 22.0f;
            VectorCopy(best->s.origin, targ_p);
            targ_p[2] += 12.0f;
            VectorSubtract(targ_p, eye_p, to_e);
            snap_dyaw = JB_AngleDiff(vectoyaw(to_e), b->cur_angles[YAW]);
            horiz_e = sqrtf(to_e[0] * to_e[0] + to_e[1] * to_e[1]);
            targ_pitch = (horiz_e > 1.0f || fabsf(to_e[2]) > 1.0f) ? (-atan2f(to_e[2], horiz_e) * (180.0f / JB_PI)) : 0.0f;
            cur_pitch = JB_AngleDiff(b->cur_angles[PITCH], 0.0f);
            snap_dpitch = fabsf(targ_pitch - cur_pitch);

            /* Realistic human visual perception + off-axis/elevated aim-acquisition delay
             * (prevents bots from entering a room pre-firing on frame 0!) */
            acq_d = 0.36f / (0.50f + eff_sk * 0.65f);
            if (acq_d < 0.18f) acq_d = 0.18f;
            if (acq_d > 0.50f) acq_d = 0.50f;
            if (fabsf(snap_dyaw) > 25.0f)
            {
                float yaw_pen = (fabsf(snap_dyaw) - 25.0f) * 0.0022f;
                if (yaw_pen > 0.16f) yaw_pen = 0.16f;
                acq_d += yaw_pen;
            }
            if (snap_dpitch > 15.0f)
            {
                float pitch_pen = (snap_dpitch - 15.0f) * 0.0040f;
                if (pitch_pen > 0.18f) pitch_pen = 0.18f;
                acq_d += pitch_pen;
            }
            if (was_in_fight && fabsf(snap_dyaw) < 28.0f && snap_dpitch < 18.0f)
                acq_d *= 0.72f;
            else if (recent_mem && fabsf(snap_dyaw) < 35.0f && snap_dpitch < 20.0f)
                acq_d *= 0.65f;
            if (acq_d < 0.14f) acq_d = 0.14f;
            if (acq_d > 0.68f) acq_d = 0.68f;

            b->enemy = best;
            b->enemy_first_seen = level.time;
            b->enemy_acq_delay = acq_d;
            VectorCopy(best->velocity, b->enemy_prev_strafe_vel);

            /* Subtle flick overshoot & brief target-switch settle ONLY on wide snaps (> 22 deg) */
            if (was_in_fight && fabsf(snap_dyaw) > 22.0f)
            {
                float sw = 0.20f - (eff_sk - 0.65f) * 0.08f;
                if (sw < 0.08f) sw = 0.08f;
                if (sw > 0.18f) sw = 0.18f;
                b->target_switch_until = level.time + sw;
            }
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
        b->last_seen_enemy = best;
        b->last_seen_enemy_time = level.time;
    }
    else if (b->enemy)
    {
        if (!saw_current)
        {
            float lost_grace = (jb_combat_is_bagman() && b->enemy->client && b->enemy->client->pers.bagcash > 0)
                ? 2.00f : 1.15f;
            if (b->enemy_lost_time <= 0.0f)
                b->enemy_lost_time = level.time;
            if (level.time - b->enemy_lost_time > lost_grace)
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

static int jb_weapon_max_clip(const char *wn)
{
    if (!wn || !wn[0])
        return 0;
    if (!Q_stricmp(wn, "Heavy machinegun")) return 30;
    if (!Q_stricmp(wn, "Tommygun"))         return 50;
    if (!Q_stricmp(wn, "Shotgun"))          return 8;
    if (!Q_stricmp(wn, "Bazooka"))          return 5;
    if (!Q_stricmp(wn, "Grenade Launcher")) return 3;
    if (!Q_stricmp(wn, "Pistol") || !Q_stricmp(wn, "SPistol")) return 10;
    if (!Q_stricmp(wn, "m4a1") || !Q_stricmp(wn, "dragunov"))  return 24;
    if (!Q_stricmp(wn, "mp5") || !Q_stricmp(wn, "uzi"))        return 36;
    if (!Q_stricmp(wn, "awsm") || !Q_stricmp(wn, "msg90"))     return 5;
    if (!Q_stricmp(wn, "desert"))           return 7;
    return 0;
}

/* Safe reload-request guard: prevents infinite reload animation loops by ONLY requesting
 * reload_weapon when WEAPON_READY, not switching weapons, holding a reloadable firearm
 * below clip capacity, and holding real reserve ammo for that exact weapon! */
qboolean JB_BotShouldRequestReload(const edict_t *bot_ent, qboolean in_combat)
{
    gitem_t *cur_w, *ammo_it;
    const char *wn;
    int ci, ai, cur_clip, max_clip;

    if (!bot_ent || !bot_ent->client)
        return false;
    cur_w = bot_ent->client->pers.weapon;
    if (!cur_w || !cur_w->pickup_name || !cur_w->ammo || !cur_w->ammo[0])
        return false;
    if (bot_ent->client->newweapon)
        return false;
    if (bot_ent->client->weaponstate != WEAPON_READY)
        return false;

    wn = cur_w->pickup_name;
    max_clip = jb_weapon_max_clip(wn);
    if (max_clip <= 0)
        return false;

    ci = QweryClipIndex(cur_w);
    if (ci == CLIP_NONE || ci < 0 || ci >= MAX_WEAPONS)
        return false;

    cur_clip = bot_ent->client->pers.weapon_clip[ci];
    if (cur_clip >= max_clip)
        return false;

    ammo_it = FindItem(cur_w->ammo);
    ai = ammo_it ? ITEM_INDEX(ammo_it) : bot_ent->client->ammo_index;
    if (ai <= 0 || bot_ent->client->pers.inventory[ai] <= 0)
        return false;

    if (in_combat)
        return (cur_clip <= 0) ? true : false;

    return (cur_clip <= 0 || (max_clip >= 4 && cur_clip * 100 < max_clip * 45)) ? true : false;
}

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
#ifdef JB_MOD_CRASH
    static const char *cr_weaps[] = {
        "m4a1", "dragunov", "mp5", "uzi", "awsm", "msg90", "Shotgun", "desert", "pistol"
    };
    int i;
    if (!ent || !ent->client)
        return false;
    for (i = 0; i < 9; i++)
    {
        gitem_t *it = FindItem((char *)cr_weaps[i]);
        if (it && ent->client->pers.inventory[ITEM_INDEX(it)] > 0 && jb_weapon_has_ammo(ent, it))
            return true;
    }
    return false;
#else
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
#endif
}

static qboolean jb_holding_weak_weapon(const edict_t *ent)
{
    const char *wn;
    if (!ent || !ent->client || !ent->client->pers.weapon || !ent->client->pers.weapon->pickup_name)
        return true;
    wn = ent->client->pers.weapon->pickup_name;
#ifdef JB_MOD_CRASH
    return (!strcmp(wn, "Pipe") || !strcmp(wn, "Crowbar") ||
            !strcmp(wn, "bomb") || !strcmp(wn, "defuse")) ? true : false;
#else
    return (!strcmp(wn, "Pistol") || !strcmp(wn, "SPistol") ||
            !strcmp(wn, "Pipe") || !strcmp(wn, "Crowbar")) ? true : false;
#endif
}

void JB_CombatSelectWeapon(edict_t *bot_ent, jb_bot_t *b, float enemy_dist)
{
    const float *prefs;
    gitem_t *best_item = NULL;
    float best_sc = -1.0f;
    int i, n;

    if (JB_MOD_IS_CRASH())
    {
        JB_CrashSelectWeapon(bot_ent, b, enemy_dist);
        return;
    }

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
        if (max_y > 520.0f) max_y = 520.0f;
        max_p = max_y * 0.45f;
        if (max_p > 130.0f) max_p = 130.0f;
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
    if (b->cur_angles[PITCH] > 86.0f)  b->cur_angles[PITCH] = 86.0f;
    if (b->cur_angles[PITCH] < -86.0f) b->cur_angles[PITCH] = -86.0f;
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
qboolean JB_ThrowArcClear(edict_t *bot_ent, const vec3_t aim_angles, float target_dist)
{
    vec3_t eye, fwd, right, up, start, mid, end;
    vec3_t hand_mins = { -6.0f, -6.0f, -6.0f };
    vec3_t hand_maxs = {  6.0f,  6.0f,  6.0f };
    vec3_t arc_mins  = { -10.0f, -10.0f, -10.0f };
    vec3_t arc_maxs  = {  10.0f,  10.0f,  10.0f };
    trace_t tr;
    float check_d;

    if (!bot_ent || !aim_angles)
        return false;

    VectorCopy(bot_ent->s.origin, eye);
    eye[2] += (bot_ent->viewheight > 4) ? (float)bot_ent->viewheight : 22.0f;

    AngleVectors((vec_t *)aim_angles, fwd, right, up);

    /* Match Weapon_molotov_Fire / Weapon_grenade_Fire right-hand throw origin (+24 fwd, +8 right) */
    VectorMA(eye, 24.0f, fwd, start);
    VectorMA(start, 8.0f, right, start);

    tr = gi.trace(eye, hand_mins, hand_maxs, start, bot_ent, MASK_SOLID);
    if (tr.startsolid || tr.fraction < 1.0f)
        return false;

    /* 2-segment forward + slightly-upward ±10u hull arc check (115u clearance against walls, crates, doorframes & low ceilings) */
    check_d = (target_dist > 48.0f && target_dist - 24.0f < 115.0f) ? (target_dist - 24.0f) : 115.0f;
    if (check_d < 56.0f)
        check_d = 56.0f;

    VectorMA(start, check_d * 0.52f, fwd, mid);
    mid[2] += 8.0f;
    tr = gi.trace(start, arc_mins, arc_maxs, mid, bot_ent, MASK_SOLID);
    if (tr.startsolid || tr.fraction < 1.0f)
        return false;

    VectorMA(start, check_d, fwd, end);
    end[2] += 14.0f;
    tr = gi.trace(mid, arc_mins, arc_maxs, end, bot_ent, MASK_SOLID);
    if (tr.startsolid || tr.fraction < 1.0f)
        return false;

    /* Reject throwing directly into a close teammate standing in front of us */
    tr = gi.trace(start, hand_mins, hand_maxs, end, bot_ent, MASK_SHOT);
    if (tr.fraction < 1.0f && tr.ent && tr.ent->client && tr.ent != bot_ent &&
        teamplay && teamplay->value && bot_ent->client &&
        tr.ent->client->pers.team == bot_ent->client->pers.team)
        return false;

    return true;
}

void JB_CombatAimAndFire(edict_t *bot_ent, jb_bot_t *b, float dt, usercmd_t *ucmd)
{
    vec3_t eye, aim_pos, dir, target_ang, track_vel;
    float dist, eff_skill, weap_mastery = 1.0f, react_delay, err_scale;
    float dyaw, dpitch;
    qboolean is_bazooka = false, is_grenade = false, is_hmg = false, is_pipe = false;
    qboolean is_shotgun = false, is_tommy = false;
    qboolean is_cr_sniper = false, is_cr_deagle = false, is_cr_auto = false, is_cr_throw = false;
    qboolean visible_now;
    float vis_z_off = 12.0f;
    qboolean enemy_ducked = false;
    qboolean corner_bank_shot = false;
    qboolean bagman = jb_combat_is_bagman();

    if (JB_IsExplorePacifist())
    {
        ucmd->buttons &= ~BUTTON_ATTACK;
        return;
    }

    if (b->cr_planting || b->cr_defusing)
        return;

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
        if (!strcmp(wn, "bomb") || !strcmp(wn, "defuse"))
            return;
        if (!strcmp(wn, "Bazooka"))               { is_bazooka = true; weap_mastery = b->profile.m_rocket; }
        else if (!strcmp(wn, "Grenade Launcher")) { is_grenade = true; weap_mastery = b->profile.m_grenade; }
        else if (!strcmp(wn, "Heavy machinegun")) { is_hmg = true;     weap_mastery = b->profile.m_hmg; }
        else if (!strcmp(wn, "Shotgun"))          { is_shotgun = true; weap_mastery = b->profile.m_shotgun; }
        else if (!strcmp(wn, "Tommygun"))         { is_tommy = true;   weap_mastery = b->profile.m_tommy; }
        else if (!strcmp(wn, "Pipe") || !strcmp(wn, "Crowbar")) is_pipe = true;
        else if (!strcmp(wn, "awsm") || !strcmp(wn, "msg90"))   is_cr_sniper = true;
        else if (!strcmp(wn, "desert"))                         is_cr_deagle = true;
        else if (!strcmp(wn, "m4a1") || !strcmp(wn, "dragunov") ||
                 !strcmp(wn, "mp5") || !strcmp(wn, "uzi"))      is_cr_auto = true;
        else if (!strcmp(wn, "grenade") || !strcmp(wn, "molotov")) { is_cr_throw = true; is_grenade = true; }
    }
    if (weap_mastery < 0.85f || weap_mastery > 1.15f)
        weap_mastery = 1.0f;

    eff_skill = JB_GetPersonaModeSkill(&b->profile, bagman) * weap_mastery *
                b->skill_mult * (jb_skill ? jb_skill->value : 1.0f);
    if (eff_skill < 0.25f) eff_skill = 0.25f;
    if (eff_skill > 4.0f)  eff_skill = 4.0f;

    if (b->water_escape_active && b->water_escape_phase >= JB_WESC_SUBMERGED)
        return;

    VectorCopy(bot_ent->s.origin, eye);
    eye[2] += (bot_ent->viewheight > 4) ? (float)bot_ent->viewheight : 18.0f;

    enemy_ducked = (b->enemy->client && (b->enemy->client->ps.pmove.pm_flags & PMF_DUCKED)) ? true : false;
    visible_now = (b->enemy_lost_time <= 0.0f) && jb_find_visible_target_z(bot_ent, b->enemy, &vis_z_off);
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
        trace_t tr_ext;

        VectorSet(ext_vel, b->enemy_last_vel[0], b->enemy_last_vel[1], 0.0f);
        VectorMA(b->enemy_last_pos, ext_t, ext_vel, ext_pos);
        tr_ext = gi.trace(b->enemy_last_pos, tv(-12.0f, -12.0f, -8.0f), tv(12.0f, 12.0f, 24.0f), ext_pos, bot_ent, MASK_SOLID);
        VectorCopy(tr_ext.endpos, aim_pos);
        VectorCopy(ext_vel, track_vel);

        if (!JB_NavHasVisionLOS(eye, aim_pos, bot_ent, b->enemy))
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

    /* Never waste ammo shooting at or staring into unbreakable worldspawn glass! */
    if (visible_now && JB_CombatShotBlockedByWorldGlass(bot_ent, b->enemy))
        return;

    /* Stealth-raid fire hold (SaintRat/MrDamage/Centurion112 quiet infiltration!) */
    if (JB_BotShouldStealthHoldFire(bot_ent, b, b->enemy, dist))
        return;

    /* Flee-to-weapon discipline when underarmed:
     * If a nearby primary weapon is our active goal, sprint straight to it instead of
     * stopping/slowing down to plink with a Pistol (only fire defensively point-blank or vs <30 HP). */
    if (jb_holding_weak_weapon(bot_ent) && !JB_BotHasRealWeapon(bot_ent))
    {
        qboolean rushing_weap = (JB_BotGoalIsRealWeapon(b) &&
                                 VectorDistance(bot_ent->s.origin, b->goal_pos) < 820.0f) ? true : false;
        if (rushing_weap && b->enemy->health >= 30 && dist > 175.0f)
            return;
        if (b->enemy->health >= 35 && dist > 420.0f &&
            (level.time - b->last_hurt_time) > 1.0f)
            return;
    }

    /* High-cash carrier extraction disengage */
    if (JB_BotShouldCarrierDisengage(bot_ent, b, dist, true))
        return;

#ifdef JB_MOD_CRASH
    /* Cautious VIP skips duels when alive teammates can shield him (only fires close/cornered or when hurt/alone!) */
    if (bot_ent->crashType == CRASH_VIP && (level.time - b->last_hurt_time) > 1.8f)
    {
        int allies_near = JB_CrashCountCoveringTeammates(bot_ent, bot_ent->s.origin, 1400.0f);
        if (allies_near > 0 && dist > 280.0f)
            return;
        if (dist > 420.0f && b->profile.cr_vip_caution > 0.50f && b->profile.cr_vip_aggression < 0.55f)
            return;
    }
#endif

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
        /* Respect crouched defusers/players & low-cover head-peeks instead of firing over crouched heads! */
        if (enemy_ducked)
        {
            float z_aim = visible_now ? vis_z_off : 8.0f;
            if (z_aim < -2.0f) z_aim = -2.0f;
            if (z_aim > 13.0f) z_aim = 13.0f;
            aim_pos[2] += z_aim;
        }
        else if (visible_now && vis_z_off != 18.0f)
        {
            aim_pos[2] += vis_z_off;
        }
        else
        {
            aim_pos[2] += (eff_skill > 1.25f) ? 16.0f : 8.0f;
        }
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

    react_delay = (b->enemy_acq_delay > 0.12f) ? b->enemy_acq_delay : (0.36f / (0.50f + eff_skill * 0.65f));
    if (react_delay < 0.14f) react_delay = 0.14f;

    /* Initial human visual-recognition beat (~first 42% of reaction delay): don't even snap crosshair
     * onto a freshly spotted enemy on frame 0 unless they just shot us! */
    if ((level.time - b->enemy_first_seen) < react_delay * 0.42f &&
        !(b->enemy == b->last_attacker && (level.time - b->last_hurt_time) < 1.0f))
    {
        return;
    }

    b->ideal_angles[YAW] = JB_AngleMod(target_ang[YAW] + b->aim_err_yaw + b->flick_overshoot_yaw);
    b->ideal_angles[PITCH] = target_ang[PITCH] + b->aim_err_pitch;

    if (!JB_BehavEnabled(JB_BEHAV_FIRE))
        return;

    if ((level.time - b->enemy_first_seen < react_delay) ||
        level.time < b->target_switch_until ||
        bot_ent->client->weaponstate == WEAPON_RELOADING ||
        bot_ent->client->weaponstate == WEAPON_RELOAD_CYCLE ||
        bot_ent->client->weaponstate == WEAPON_RELOADING_SPISTOL)
    {
        return;
    }

    dyaw = fabsf(JB_AngleDiff(b->ideal_angles[YAW], b->cur_angles[YAW]));
    dpitch = fabsf(b->ideal_angles[PITCH] - b->cur_angles[PITCH]);

    if (is_pipe && dist > 82.0f)
        return;

    if (is_bazooka || is_grenade)
    {
        float min_safe_d = is_cr_throw ? 235.0f : 165.0f;
        qboolean blocked = false;
        if (dist < min_safe_d)
        {
            blocked = true;
        }
        else if (is_cr_throw)
        {
            if (!JB_ThrowArcClear(bot_ent, b->cur_angles, dist))
                blocked = true;
        }
        else
        {
            vec3_t fwd, check;
            trace_t tr;
            AngleVectors(b->cur_angles, fwd, NULL, NULL);
            VectorMA(eye, 144.0f, fwd, check);
            tr = gi.trace(eye, vec3_origin, vec3_origin, check, bot_ent, MASK_SOLID);
            if (tr.fraction < 1.0f)
                blocked = true;
        }

        if (blocked)
        {
            if (is_cr_throw && bot_ent->client->weaponstate == WEAPON_READY)
            {
                /* Abort throw cleanly & immediately return to primary gun instead of eating a wall bounce! */
                b->next_weap_switch = 0.0f;
                b->cr_grenade_cooldown = level.time + 5.0f;
                JB_CombatSelectWeapon(bot_ent, b, dist);
            }
            return;
        }
    }

    if (teamplay && teamplay->value && !((int)dmflags->value & DF_NO_FRIENDLY_FIRE))
    {
        vec3_t fwd, check;
        trace_t tr;
        AngleVectors(b->cur_angles, fwd, NULL, NULL);
        VectorMA(eye, dist, fwd, check);
        tr = gi.trace(eye, vec3_origin, vec3_origin, check, bot_ent, MASK_SHOT);
        if (tr.fraction < 0.98f && tr.ent && tr.ent->client && tr.ent != b->enemy &&
            JB_ModIsPlayerAlive(tr.ent) && tr.ent->client->pers.team == bot_ent->client->pers.team)
        {
            b->ff_blocked_time = level.time;
            return;
        }
    }

    /* Release BUTTON_ATTACK cleanly when clip is dry with reserve ammo so Shotgun/Desert/Pistol auto-reload,
     * while NEVER spamming reload_weapon during active reload/drop/activate states! */
    if (bot_ent->client->pers.weapon && !is_pipe && !is_cr_throw)
    {
        int ci = QweryClipIndex(bot_ent->client->pers.weapon);
        if (ci != CLIP_NONE && bot_ent->client->pers.weapon_clip[ci] <= 0)
        {
            if (JB_BotShouldRequestReload(bot_ent, true))
                bot_ent->client->reload_weapon = true;
            else if (bot_ent->client->weaponstate == WEAPON_READY &&
                     !jb_weapon_has_ammo(bot_ent, bot_ent->client->pers.weapon))
                b->next_weap_switch = 0.0f; /* Completely out of ammo -> swap immediately! */
            return;
        }
    }

    {
        float yaw_tol = (dist < 260.0f) ? 24.0f : (is_cr_sniper ? 9.5f : 15.0f);
        float pitch_tol = (dist < 260.0f) ? 26.0f : (is_cr_sniper ? 10.5f : 18.0f);
        qboolean ducking_behind_cover = false;

        /* Crash Squad exact accuracy & low-obstacle cover discipline (never crouch when throwing molotov/grenade!) */
#ifdef JB_MOD_CRASH
        if (!is_cr_throw && bot_ent->groundentity && visible_now)
        {
            b->cr_low_cover_state = JB_CrashClassifyLowCover(bot_ent, b->enemy);
            if (b->cr_low_cover_state == 1)
            {
                /* Low obstacle immediately in front clears crouched eye -> crouch-fire! */
                ucmd->upmove = -400;
            }
            else if (b->cr_low_cover_state == 2)
            {
                /* Waist-high cover blocks crouch, clears standing -> peek-shoot briefly, duck to recover/pause! */
                qboolean hurt_or_low = (bot_ent->health < 55 || (level.time - b->last_hurt_time) < 0.7f);
                if (level.time < b->cr_cover_duck_hold_until)
                {
                    ucmd->upmove = -400;
                    ducking_behind_cover = true;
                }
                else if (hurt_or_low && level.time >= b->cr_cover_peek_until)
                {
                    b->cr_cover_duck_hold_until = level.time + 0.75f + random() * 0.45f;
                    ucmd->upmove = -400;
                    ducking_behind_cover = true;
                }
                else if (level.time >= b->cr_cover_peek_until)
                {
                    b->cr_cover_peek_until = level.time + 0.65f + random() * 0.35f;
                }
            }
        }
        else
        {
            b->cr_low_cover_state = 0;
        }
#endif

        if ((is_cr_sniper || (is_cr_deagle && dist >= 240.0f)) && bot_ent->groundentity && dyaw < 16.0f)
        {
            ucmd->upmove = -400;
            ucmd->forwardmove = 0;
            ucmd->sidemove = 0;
        }

        if (!ducking_behind_cover && dyaw < yaw_tol && dpitch < pitch_tol)
        {
            qboolean burst_pause = false;
            if ((is_cr_auto && dist > 340.0f) || (!is_hmg && !is_cr_sniper && !is_cr_throw &&
                b->profile.burst_discipline > 0.50f && dist > 420.0f))
            {
                if (level.time > b->burst_on_until)
                {
                    if (level.time < b->burst_off_until)
                        burst_pause = true;
                    else
                    {
                        float bd = is_cr_auto ? (0.45f + 0.35f * b->profile.cr_patience) : b->profile.burst_discipline;
                        b->burst_on_until = level.time + 0.35f + (1.0f - bd) * 0.45f;
                        b->burst_off_until = b->burst_on_until + 0.14f + bd * 0.16f;
                    }
                }
            }

            if (burst_pause && b->cr_low_cover_state == 2 && bot_ent->groundentity)
                ucmd->upmove = -400; /* Duck behind waist-high cover during burst pause! */

            if (!burst_pause)
            {
                ucmd->buttons |= BUTTON_ATTACK;
                if (is_cr_throw)
                    b->last_throw_time = level.time;
            }
        }
    }
    (void)is_shotgun;
    (void)is_tommy;
    (void)is_cr_throw;
}

/* =========================================================================
 * Persona Combat Movement: Active Grenade Evasion, Post-Damage Cover Duck,
 * Wounded/Reloading Push, Firefight Crouch-Taps vs. Sustained Crouch-Hold
 * ========================================================================= */
qboolean JB_BotGoalIsRealWeapon(const jb_bot_t *b)
{
    if (!b || b->goal_type != JB_GOAL_ITEM)
        return false;
    if (b->goal_item_idx >= 0 && b->goal_item_idx < jb_nav.num_items)
    {
        const jb_known_item_t *it = &jb_nav.items[b->goal_item_idx];
        if (it->kind == JB_ITEM_HMG)
            return true;
        if (it->kind == JB_ITEM_WEAPON &&
            it->weapon_slot != JB_W_PISTOL && it->weapon_slot != JB_W_PIPE)
            return true;
    }
    if (!b->goal_ent || !b->goal_ent->inuse || !b->goal_ent->classname)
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
        qboolean is_own = false;
        if (!e->inuse || !e->classname)
            continue;
        if (strcmp(e->classname, "grenade") != 0 &&
            strcmp(e->classname, "hgrenade") != 0 &&
            strcmp(e->classname, "molotov") != 0 &&
            strcmp(e->classname, "concussion") != 0)
            continue;
        if (e->owner == bot_ent)
        {
            is_own = true;
            /* Evade our own freshly thrown / short-bounced grenade or molotov! */
            if ((level.time - b->last_throw_time) > 2.2f && VectorLength(e->velocity) > 380.0f)
                continue;
        }
        else if (teamplay && teamplay->value && e->owner && e->owner->client &&
                 e->owner->client->pers.team == bot_ent->client->pers.team)
        {
            continue;
        }
        d = VectorDistance(bot_ent->s.origin, e->s.origin);
        if (is_own && d > 220.0f)
            continue;
        if (d < best_d && gi.inPVS(bot_ent->s.origin, e->s.origin))
        {
            best_d = d;
            threat = e;
        }
    }

    if (threat)
    {
        vec3_t away, fwd, right, test_end;
        VectorSubtract(bot_ent->s.origin, threat->s.origin, away);
        away[2] = 0.0f;
        if (VectorLength(away) < 4.0f)
            VectorSet(away, 1.0f, 0.0f, 0.0f);
        else
            VectorNormalize(away);
        /* Don't evade straight off a lethal drop or into a trigger_hurt pit! */
        VectorMA(bot_ent->s.origin, 52.0f, away, test_end);
        if (JB_NavPointDropHazardous(bot_ent, test_end))
        {
            vec3_t lat;
            VectorSet(lat, -away[1], away[0], 0.0f);
            VectorMA(bot_ent->s.origin, 52.0f, lat, test_end);
            if (!JB_NavPointDropHazardous(bot_ent, test_end))
            {
                VectorCopy(lat, away);
            }
            else
            {
                VectorNegate(lat, lat);
                VectorMA(bot_ent->s.origin, 52.0f, lat, test_end);
                if (!JB_NavPointDropHazardous(bot_ent, test_end))
                    VectorCopy(lat, away);
                else
                    return false;
            }
        }
        AngleVectors(b->cur_angles, fwd, right, NULL);
        fwd[2] = 0.0f; VectorNormalize(fwd);
        right[2] = 0.0f; VectorNormalize(right);
        ucmd->forwardmove = (short)(DotProduct(away, fwd) * 380.0f);
        ucmd->sidemove = (short)(DotProduct(away, right) * 380.0f);
        return true;
    }
    return false;
}

static qboolean jb_combat_pos_unsafe(edict_t *bot_ent, jb_bot_t *b, const vec3_t end_pos)
{
    vec3_t down;
    trace_t dtr;
    if (!bot_ent)
        return false;
    if (JB_NavPointDropHazardous(bot_ent, end_pos))
        return true;
    if (!JB_ShouldBraveFire(bot_ent, b) && JB_NavPointNearFire(end_pos, 72.0f, NULL, NULL))
        return true;
    if (bot_ent->waterlevel >= 2 ||
        (bot_ent->waterlevel == 1 && !JB_NavPointWaterIsShallow(bot_ent->s.origin, NULL, NULL)))
        return false;
    if (gi.pointcontents((vec_t *)end_pos) & MASK_WATER)
    {
        if (!JB_NavPointWaterIsShallow(end_pos, NULL, NULL))
            return true;
        return false;
    }
    VectorSet(down, end_pos[0], end_pos[1], end_pos[2] - 140.0f);
    dtr = gi.trace((vec_t *)end_pos, tv(-10.0f, -10.0f, -2.0f), tv(10.0f, 10.0f, 2.0f),
                   down, bot_ent, MASK_SOLID | MASK_WATER);
    if ((dtr.contents & MASK_WATER) || (gi.pointcontents(dtr.endpos) & MASK_WATER))
    {
        if (!JB_NavPointWaterIsShallow(dtr.endpos, NULL, NULL))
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
    qboolean grabbing_dropped_bag = false;
    qboolean chasing_raider = false;
    qboolean is_cr_throw = false;
    (void)dt;

    if (JB_IsExplorePacifist() || !JB_BehavEnabled(JB_BEHAV_MOVE) || !JB_BehavEnabled(JB_BEHAV_FIRE) || b->cr_planting || b->cr_defusing)
        return;

    if (bot_ent->client && bot_ent->client->pers.weapon && bot_ent->client->pers.weapon->pickup_name)
    {
        const char *wn = bot_ent->client->pers.weapon->pickup_name;
        if (!Q_stricmp(wn, "grenade") || !Q_stricmp(wn, "molotov"))
            is_cr_throw = true;
    }

    /* Active enemy grenade / molotov evasion overrides normal strafe (<= 260u)! */
    if (JB_BehavEnabled(JB_BEHAV_DODGE) && jb_evade_enemy_grenade(bot_ent, b, ucmd))
    {
        b->human_urgent_evade = true;
        return;
    }

    if (!b->enemy || b->enemy_lost_time > 0.0f)
        return;

    /* Enemy only visible through unbreakable worldspawn glass -> keep full A* nav movement around glass! */
    if (JB_CombatShotBlockedByWorldGlass(bot_ent, b->enemy))
        return;

#ifdef JB_MOD_CRASH
    /* Keep sniper settled & crouched while lining up a mid/long shot */
    if (bot_ent->client->pers.weapon && bot_ent->client->pers.weapon->pickup_name &&
        (!strcmp(bot_ent->client->pers.weapon->pickup_name, "awsm") ||
         !strcmp(bot_ent->client->pers.weapon->pickup_name, "msg90")) &&
        VectorDistance(bot_ent->s.origin, b->enemy->s.origin) >= 280.0f && bot_ent->groundentity)
    {
        return;
    }
#endif

    if (!JB_BehavEnabled(JB_BEHAV_DODGE))
        return;

    if (b->escape_until > level.time || b->stuck_accum > 0.30f || b->air_jumping ||
        b->trick_phase != JB_TPHASE_NONE ||
        b->water_escape_active ||
        bot_ent->waterlevel >= 2 ||
        (bot_ent->waterlevel == 1 && !JB_NavPointWaterIsShallow(bot_ent->s.origin, NULL, NULL)) ||
        (b->ladder_time > 0.0f && (level.time - b->ladder_time) <= 0.15f) ||
        (b->waterjump_time > 0.0f && (level.time - b->waterjump_time) <= 0.15f))
        return;

    /* Post-damage / Crash reload / hurt cover retreat (duck behind cover when reloading or hurt,
     * but NEVER crouch just because a molotov/grenade is selected!) */
#ifdef JB_MOD_CRASH
    if (!is_cr_throw)
    {
        qboolean reloading_now = (bot_ent->client->weaponstate == WEAPON_RELOADING ||
                                  bot_ent->client->weaponstate == WEAPON_RELOAD_CYCLE ||
                                  bot_ent->client->weaponstate == WEAPON_RELOADING_SPISTOL) ? true : false;
        qboolean armor_stripped = (JB_BotArmorTotal(bot_ent) < 35 && bot_ent->health < 80) ? true : false;
        qboolean hurt_caution = (bot_ent->health < 55 || armor_stripped) ? true : false;

        if ((reloading_now || hurt_caution) && bot_ent->groundentity)
        {
            /* Behind waist-high cover already -> duck cleanly behind it while reloading/recovering! */
            if (b->cr_low_cover_state == 2)
            {
                ucmd->forwardmove = 0;
                ucmd->sidemove = 0;
                ucmd->upmove = -400;
                return;
            }
            if (level.time >= b->cover_duck_until)
            {
                vec3_t cov;
                if (JB_CrashFindNearbyCover(bot_ent, b->enemy, cov))
                {
                    VectorCopy(cov, b->cover_duck_pos);
                    b->cover_duck_until = level.time + (reloading_now ? 1.25f : 1.00f);
                    b->cr_cautious_until = level.time + 1.8f;
                }
            }
        }
    }
#endif

    if (!is_cr_throw && level.time < b->cover_duck_until)
    {
        vec3_t to_cov, fwd, right;
        float cov_d;
        VectorSubtract(b->cover_duck_pos, bot_ent->s.origin, to_cov);
        to_cov[2] = 0.0f;
        cov_d = VectorLength(to_cov);
        if (cov_d > 20.0f)
        {
            VectorNormalize(to_cov);
            AngleVectors(b->cur_angles, fwd, right, NULL);
            fwd[2] = 0.0f; VectorNormalize(fwd);
            right[2] = 0.0f; VectorNormalize(right);
            ucmd->forwardmove = (short)(DotProduct(to_cov, fwd) * 340.0f);
            ucmd->sidemove = (short)(DotProduct(to_cov, right) * 340.0f);
#ifdef JB_MOD_CRASH
            if (cov_d < 52.0f && bot_ent->groundentity)
                ucmd->upmove = -400;
#endif
            return;
        }
#ifdef JB_MOD_CRASH
        else if (bot_ent->groundentity)
        {
            /* Reached cover corner -> stay crouched behind it while reloading / hurt! */
            ucmd->forwardmove = 0;
            ucmd->sidemove = 0;
            ucmd->upmove = -400;
            return;
        }
#endif
    }

#ifdef JB_MOD_CRASH
    /* Behind low cover where crouched eye clears obstacle -> hold position crouched & fire! */
    if (!is_cr_throw && b->cr_low_cover_state == 1 && bot_ent->groundentity && (level.time - b->ff_blocked_time) > 0.45f)
    {
        ucmd->forwardmove = 0;
        ucmd->sidemove = (short)(ucmd->sidemove * 0.25f);
        ucmd->upmove = -400;
        return;
    }

    /* Friendly-fire lane blocked by a teammate -> brisk lateral sidestep to open clear shot! */
    if ((level.time - b->ff_blocked_time) <= 0.45f && bot_ent->groundentity)
    {
        ucmd->sidemove = (short)(b->strafe_dir * 270.0f);
        return;
    }
#endif

    dist = VectorDistance(bot_ent->s.origin, b->enemy->s.origin);
    underarmed = !JB_BotHasRealWeapon(bot_ent);
    grabbing_weapon = (underarmed && JB_BotGoalIsRealWeapon(b) &&
                       VectorDistance(bot_ent->s.origin, b->goal_pos) < 900.0f) ? true : false;
    grabbing_dropped_bag = (jb_combat_is_bagman() && b->goal_type == JB_GOAL_ITEM &&
                            b->goal_ent && b->goal_ent->inuse && b->goal_ent->currentcash < 0 &&
                            bot_ent->client->pers.bagcash < MAX_BAGCASH_PLAYER &&
                            VectorDistance(bot_ent->s.origin, b->goal_pos) < 720.0f) ? true : false;
    chasing_raider = (jb_combat_is_bagman() && b->enemy->client && b->enemy->client->pers.bagcash > 0 &&
                      !grabbing_weapon && !grabbing_dropped_bag &&
                      (b->goal_type == JB_GOAL_BM_INTERCEPT ||
                       (bot_ent->client->pers.bagcash == 0 && b->goal_type != JB_GOAL_BM_DEPOSIT))) ? true : false;

    if (grabbing_weapon)
    {
        /* Keep 100% of JB_NavSteer's full-speed velocity straight onto the nearby weapon —
         * never stall, backpedal, or strafe-duel with a Pistol while a real gun is right there! */
        return;
    }
    if (grabbing_dropped_bag && dist > 130.0f)
        evasive_flee = true;
    if (underarmed && !chasing_raider && b->enemy->health >= 35 && dist > 150.0f)
        evasive_flee = true;

    if (JB_BotShouldCarrierDisengage(bot_ent, b, dist, false))
        evasive_flee = true;
#ifdef JB_MOD_CRASH
    /* VIP moves evasively behind cover/allies rather than strafe-dueling riflemen in the open */
    if (bot_ent->crashType == CRASH_VIP && dist > 160.0f)
        evasive_flee = true;
    else if (b->goal_type == JB_GOAL_CR_DEFUSE && VectorDistance(bot_ent->s.origin, b->goal_pos) < 480.0f && dist > 200.0f)
        evasive_flee = true;
    else if (b->goal_type == JB_GOAL_CR_PLANT && VectorDistance(bot_ent->s.origin, b->goal_pos) < 420.0f && dist > 220.0f)
        evasive_flee = true;
#endif
    if (bot_ent->health < (int)b->profile.retreat_hp && b->goal_type == JB_GOAL_ITEM)
        evasive_flee = true;
    if (evasive_flee && b->goal_type == JB_GOAL_BM_INTERCEPT && bot_ent->client->pers.bagcash == 0 && bot_ent->health >= 25)
        evasive_flee = false;

    /* Flip strafe direction with persona's demo-mined strafe frequency (capped to realistic human ADAD cadence!) */
    if (b->strafe_dir == 0.0f)
        b->strafe_dir = (random() < 0.5f) ? -1.0f : 1.0f;
    if (level.time >= b->next_strafe_flip)
    {
        float freq = b->profile.strafe_freq > 0.30f ? b->profile.strafe_freq : 0.50f;
        float period, hold;
        if (freq > 1.35f) freq = 1.35f;
        period = 1.05f / freq;
        hold = period * (0.68f + random() * 0.64f);
        if (hold < 0.44f) hold = 0.44f;
        if (hold > 1.45f) hold = 1.45f;
        if (b->last_strafe_flip_time <= 0.0f || (level.time - b->last_strafe_flip_time) >= 0.42f)
        {
            b->strafe_dir = (b->strafe_dir >= 0.0f) ? -1.0f : 1.0f;
            b->last_strafe_flip_time = level.time;
        }
        b->next_strafe_flip = level.time + hold;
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
        if (jb_combat_pos_unsafe(bot_ent, b, str.endpos))
            str.fraction = 0.0f;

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
                if (jb_combat_pos_unsafe(bot_ent, b, btr.endpos))
                    btr.fraction = 0.0f;
                ucmd->forwardmove = (btr.fraction > 0.65f) ? (short)(-240.0f * b->profile.move_pace) : 0;
                if (str.fraction > 0.65f)
                    ucmd->sidemove = (short)(b->strafe_dir * 250.0f * b->profile.move_pace);
                return;
            }
        }
        if (str.fraction > 0.72f && ((float)ucmd->sidemove * b->strafe_dir) >= -60.0f)
            ucmd->sidemove = (short)(ucmd->sidemove * 0.75f + b->strafe_dir * 110.0f);
        return;
    }

#ifdef JB_MOD_CRASH
    agg = (bot_ent->crashType == CRASH_VIP) ? b->profile.cr_vip_aggression : b->profile.cr_aggression;
#else
    agg = (teamplay && teamplay->value) ? b->profile.aggression : b->profile.dm_aggression;
#endif
    pref_dist = b->profile.engage_dist;
    if (bot_ent->client->pers.weapon && bot_ent->client->pers.weapon->pickup_name)
    {
        const char *wn = bot_ent->client->pers.weapon->pickup_name;
        if (!strcmp(wn, "Shotgun")) pref_dist = b->profile.dist_shotgun;
        else if (!strcmp(wn, "FlameThrower") || !strcmp(wn, "FreezeThrower")) pref_dist = 180.0f;
        else if (!strcmp(wn, "Pipe") || !strcmp(wn, "Crowbar")) pref_dist = 48.0f;
        else if (!strcmp(wn, "Bazooka")) pref_dist = b->profile.dist_bazooka;
        else if (!strcmp(wn, "Heavy machinegun")) pref_dist = b->profile.dist_hmg;
        else if (!strcmp(wn, "Tommygun")) pref_dist = b->profile.dist_tommy;
        else if (!strcmp(wn, "awsm") || !strcmp(wn, "msg90")) pref_dist = 760.0f;
        else if (!strcmp(wn, "m4a1") || !strcmp(wn, "dragunov")) pref_dist = 520.0f;
        else if (!strcmp(wn, "mp5") || !strcmp(wn, "uzi")) pref_dist = 340.0f;
        else if (!strcmp(wn, "desert")) pref_dist = 360.0f;
    }
    pref_dist *= (1.20f - agg * 0.42f);

    /* Wounded / reloading enemy push instinct for aggressive personas */
    if (agg >= 0.52f && (b->enemy->health < 40 || b->enemy->client->weaponstate == WEAPON_RELOADING))
        pref_dist *= 0.72f;

    {
        vec3_t fwd, right, check_end, opp_end, to_enemy_v;
        trace_t tr, tr_opp;
        float strafe_amp, cur_f, opp_f;
        qboolean raider_fleeing = false;
        qboolean splash_weap = false;
        AngleVectors(b->cur_angles, fwd, right, NULL);
        fwd[2] = 0.0f; VectorNormalize(fwd);
        right[2] = 0.0f; VectorNormalize(right);

        if (chasing_raider)
        {
            VectorSubtract(b->enemy->s.origin, bot_ent->s.origin, to_enemy_v);
            to_enemy_v[2] = 0.0f;
            if (VectorLength(to_enemy_v) > 8.0f)
            {
                VectorNormalize(to_enemy_v);
                if (DotProduct(b->enemy->velocity, to_enemy_v) > 45.0f)
                    raider_fleeing = true;
            }
            if (bot_ent->client->pers.weapon && bot_ent->client->pers.weapon->pickup_name &&
                (!strcmp(bot_ent->client->pers.weapon->pickup_name, "Bazooka") ||
                 !strcmp(bot_ent->client->pers.weapon->pickup_name, "Grenade Launcher")))
                splash_weap = true;
        }

        /* Active bag-raider pursuit: keep JB_NavSteer's full-speed chase sprint through doorways
         * instead of slowing down or strafe-dueling while the thief escapes! */
        if (chasing_raider && (raider_fleeing || (b->goal_type == JB_GOAL_BM_INTERCEPT && dist > 150.0f)))
        {
            if (b->goal_type == JB_GOAL_BM_INTERCEPT)
            {
                if (ucmd->forwardmove > 140 && ucmd->forwardmove < 380)
                    ucmd->forwardmove = 380;
            }
            else
            {
                VectorMA(bot_ent->s.origin, 56.0f, fwd, check_end);
                tr = gi.trace(bot_ent->s.origin, bot_ent->mins, bot_ent->maxs, check_end, bot_ent, MASK_PLAYERSOLID);
                if (tr.fraction > 0.65f && !jb_combat_pos_unsafe(bot_ent, b, tr.endpos))
                    ucmd->forwardmove = 380;
            }
            /* Light dodge weave ONLY when it doesn't fight path steering around corners */
            VectorMA(bot_ent->s.origin, b->strafe_dir * 52.0f, right, check_end);
            tr = gi.trace(bot_ent->s.origin, bot_ent->mins, bot_ent->maxs, check_end, bot_ent, MASK_PLAYERSOLID);
            if (tr.fraction > 0.75f && !jb_combat_pos_unsafe(bot_ent, b, tr.endpos) &&
                ((float)ucmd->sidemove * b->strafe_dir) >= -40.0f && abs((int)ucmd->sidemove) < 120)
            {
                ucmd->sidemove = (short)(ucmd->sidemove * 0.70f + b->strafe_dir * 95.0f);
            }
        }
        else
        {
            VectorMA(bot_ent->s.origin, b->strafe_dir * 64.0f, right, check_end);
            tr = gi.trace(bot_ent->s.origin, bot_ent->mins, bot_ent->maxs, check_end, bot_ent, MASK_PLAYERSOLID);
            cur_f = jb_combat_pos_unsafe(bot_ent, b, tr.endpos) ? 0.0f : tr.fraction;

            VectorMA(bot_ent->s.origin, -b->strafe_dir * 64.0f, right, opp_end);
            tr_opp = gi.trace(bot_ent->s.origin, bot_ent->mins, bot_ent->maxs, opp_end, bot_ent, MASK_PLAYERSOLID);
            opp_f = jb_combat_pos_unsafe(bot_ent, b, tr_opp.endpos) ? 0.0f : tr_opp.fraction;

            strafe_amp = 185.0f + b->profile.strafe_freq * 80.0f;
            if (strafe_amp > 320.0f) strafe_amp = 320.0f;

            if (cur_f < 0.65f)
            {
                if (opp_f >= 0.65f &&
                    (b->last_strafe_flip_time <= 0.0f || (level.time - b->last_strafe_flip_time) >= 0.42f))
                {
                    b->strafe_dir = -b->strafe_dir;
                    b->last_strafe_flip_time = level.time;
                    b->next_strafe_flip = level.time + 0.65f + random() * 0.35f;
                    ucmd->sidemove = (short)(b->strafe_dir * strafe_amp * b->profile.move_pace);
                }
                else
                {
                    /* Pinched between tight walls/ledges or just reversed -> hold steady instead of vibrating! */
                    ucmd->sidemove = 0;
                }
            }
            else
            {
                ucmd->sidemove = (short)(b->strafe_dir * strafe_amp * b->profile.move_pace);
            }

            if (((!chasing_raider && dist < pref_dist * 0.62f && pref_dist > 140.0f) ||
                 (chasing_raider && splash_weap && dist < 120.0f)) ||
                (b->last_throw_time > 0.0f && (level.time - b->last_throw_time) < 1.5f && dist < 440.0f))
            {
                VectorMA(bot_ent->s.origin, -56.0f, fwd, check_end);
                tr = gi.trace(bot_ent->s.origin, bot_ent->mins, bot_ent->maxs, check_end, bot_ent, MASK_PLAYERSOLID);
                ucmd->forwardmove = (tr.fraction > 0.65f && !jb_combat_pos_unsafe(bot_ent, b, tr.endpos))
                    ? (short)(-220.0f * b->profile.move_pace) : 0;
            }
            else if (chasing_raider || dist > pref_dist * 1.22f)
            {
                qboolean hold_cash = false;
                if (!chasing_raider && teamplay && teamplay->value && bot_ent->client)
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
                    ucmd->forwardmove = (tr.fraction > 0.65f && !jb_combat_pos_unsafe(bot_ent, b, tr.endpos))
                        ? (short)(chasing_raider ? 360 : (int)((230.0f + agg * 90.0f) * b->profile.move_pace)) : 0;
                }
            }
        }
    }

    /* Never crouch just because a grenade/molotov is selected in Crash! */
    if (is_cr_throw)
    {
        b->crouch_tap_until = 0.0f;
        if (ucmd->upmove < 0)
            ucmd->upmove = 0;
    }
    /* 1. Firefight crouch-tapping (crouch_tap_rate: quick 0.18..0.34s mid-duel taps, e.g. Joyeuse/willy/ItzSlayR/Rossi!) */
    else if (b->profile.crouch_tap_rate >= 0.18f && dist > 140.0f && dist < 800.0f &&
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
    /* 2. Sustained crouch-holding (crouch_rate; demo-tuned higher in single-life Crash: 21.9% crouch-fire, 19.4% low-HP!) */
    else if (dist > 190.0f && dist < 900.0f &&
             bot_ent->groundentity && b->crouch_until < level.time && b->crouch_tap_until < level.time)
    {
        float eff_cr = b->profile.crouch_rate;
#ifdef JB_MOD_CRASH
        if (eff_cr < 0.28f) eff_cr = 0.28f;
        if (bot_ent->health < 60) eff_cr += 0.16f;
        if (dist > 340.0f) eff_cr += 0.08f;
#endif
        if (eff_cr >= 0.22f)
        {
            float crouch_p = (eff_cr - 0.12f) * 0.13f;
            if (random() < crouch_p)
                b->crouch_until = level.time + 0.70f + random() * 0.75f;
        }
    }

    if (!is_cr_throw && (b->crouch_tap_until > level.time || b->crouch_until > level.time))
        ucmd->upmove = JB_MOD_IS_CRASH() ? -400 : -200;

    /* Persona combat jump signature (heavily restrained in single-life tactical Crash!) */
    if (JB_BehavEnabled(JB_BEHAV_JUMPPADS) && !JB_MOD_IS_CRASH() && b->profile.jump_rate >= 0.18f && dist > 150.0f && dist < 540.0f &&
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
    {
        /* Extra urgent priority for returning raided / recovered bags to friendly safe! */
        base += 165.0f + (float)bag_cash * 0.70f;
        if (base < 540.0f)
            base = 540.0f;
        if (bag_cash >= 100 && base < 640.0f)
            base = 640.0f;
    }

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
    if (bag_cash > 0 || (float)cur_cash >= greedy)
        return true;

    return false;
}
