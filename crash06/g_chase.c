#include "g_local.h"

extern void DeathmatchScoreboard (edict_t *ent);


// snap - new chasecam mode...
void UpdateChaseCam(edict_t *ent)
{
	static vec3_t	mins = {-10, -10, -10}, maxs = {10, 10, 10};
	vec3_t o, ownerv, goal;
	edict_t *targ;
	vec3_t forward, right, up;
	trace_t trace;
	int i;
	vec3_t angles;

	// is our chase target gone?
	if (!ent->client->chase_target->inuse || !ent->client->chase_target->playing_ingame) {
		ChaseNext(ent, 0); // MH: change target
		return;
	}

	if (!ent->client->prechase_ps.fov)
		ent->client->prechase_ps = ent->client->ps;

	targ = ent->client->chase_target;
	VectorCopy(targ->s.origin, ownerv);

	// normal locked chase mode...
	if(ent->client->chasemode == CHASE_LOCKED)
	{  
		ownerv[2] += targ->viewheight;

		VectorCopy(targ->client->v_angle, angles);
		if (angles[PITCH] > 56)
			angles[PITCH] = 56;
		AngleVectors (angles, forward, right, up);
		VectorNormalize(forward);
		VectorMA(ownerv, -150, forward, o);
		VectorMA(o, 24, up, o);

		if (o[2] < targ->s.origin[2] + 20)
			o[2] = targ->s.origin[2] + 20;

		// jump animation lifts
		if (!targ->groundentity)
			o[2] += 16;

		trace = gi.trace(ownerv, mins, maxs, o, targ, MASK_SOLID);

		VectorCopy(trace.endpos, goal);

		ent->client->ps.pmove.pm_type = PM_FREEZE;

		VectorCopy(goal, ent->s.origin);
		for (i=0 ; i<3 ; i++)
			ent->client->ps.pmove.delta_angles[i] = ANGLE2SHORT(targ->client->v_angle[i] - ent->client->resp.cmd_angles[i]);

		VectorCopy(targ->client->v_angle, ent->client->ps.viewangles);
		VectorCopy(targ->client->v_angle, ent->client->v_angle);
		// Ridah, angle down a bit since we moved it up
		ent->client->v_angle[2] += 35;
	}

	// free to spin around the target...
	else if(ent->client->chasemode == CHASE_FREE)
	{
		ownerv[2] += targ->viewheight;

		VectorCopy(ent->client->v_angle, angles);
		AngleVectors (angles, forward, right, NULL);
		VectorNormalize(forward);
		VectorMA(ownerv, -150, forward, o);

		// jump animation lifts
		if (!targ->groundentity)
			o[2] += 16;

		trace = gi.trace(ownerv, mins, maxs, o, targ, MASK_SOLID);        

		VectorCopy(trace.endpos, goal);
		VectorCopy(goal, ent->s.origin);

		ent->client->ps.pmove.pm_type = PM_FREEZE;              
 
		for (i=0 ; i<3 ; i++)
			ent->client->ps.pmove.delta_angles[i] = ANGLE2SHORT(ent->client->v_angle[i] - ent->client->resp.cmd_angles[i]);

	}
	else // CHASE_EYECAM
	{
		ent->client->ps = targ->client->ps;
		Crash_ApplyViewmodelArmsForTarget (ent, targ);
		if (kpded2)
		{
			// kpded2 can remove the target's body from view, so no need to move ahead of them
			VectorCopy(ownerv, ent->s.origin);
		}
		else
		{
			AngleVectors(targ->client->v_angle, forward, NULL, NULL);
			if (forward[2] < 0)
				forward[2] = 0;
			VectorNormalize(forward);
			VectorMA(ownerv, 45, forward, o);
			trace = gi.trace(ownerv, mins, maxs, o, targ, MASK_SOLID);
			VectorCopy(trace.endpos, ent->s.origin);
		}

		for (i=0 ; i<3 ; i++)
			ent->client->ps.pmove.delta_angles[i] = ANGLE2SHORT(targ->client->v_angle[i] - ent->client->resp.cmd_angles[i]);

		VectorCopy(targ->client->v_angle, ent->client->ps.viewangles);
		VectorCopy(targ->client->v_angle, ent->client->v_angle);
	}

	ent->viewheight = 0;
	ent->client->ps.pmove.pm_type = PM_FREEZE;
	ent->client->ps.pmove.pm_flags = PMF_NO_PREDICTION
		| (targ->client->ps.pmove.pm_flags & ~(PMF_TIME_WATERJUMP | PMF_TIME_LAND | PMF_TIME_TELEPORT));
	if (ent->client->chasemode != CHASE_EYECAM || !targ->deadflag)
		ent->client->ps.pmove.pm_flags &= ~PMF_CHASECAM;
	// store the chase target in pm_time (read by patch)
	ent->client->ps.pmove.pm_time = targ - g_edicts;
	gi.linkentity(ent);
}

qboolean isValidChaseTarget(edict_t *self, edict_t *other)
{
	if (!other->inuse)
		return false;
	if (!other->playing_ingame)
		return false;
	// MH: don't allow chasing players from other team
	if (self->client->pers.team && other->client->pers.team != self->client->pers.team)
		return false;
	if (other->solid != SOLID_NOT)
		return true;
	
	return false;
}

void ChaseNext(edict_t *ent, qboolean backward)
{
	int i;
	edict_t *e;

	if (!ent->client->chase_target)
	{
		float bestDist = 99999, dist;
		edict_t *bestPlayer = NULL;
		for_each_player(e, i)
		{
			if (isValidChaseTarget(ent, e))
			{
				dist = VectorDistance(ent->s.origin, e->s.origin);
				if (dist < bestDist)
				{
					bestDist = dist;
					bestPlayer = e;
				}
			}
		}

		if (bestPlayer)
			e = bestPlayer;
		else
			e = ent;
	}
	else
	{
		i = ent->client->chase_target - g_edicts;
		do {
			if (backward)
			{
				i--;
				if (i < 1)
					i = maxclients->value;
			}
			else
			{
				i++;
				if (i > maxclients->value)
					i = 1;
			}
			e = g_edicts + i;
			if (isValidChaseTarget(ent, e))
				break;

		} while (e != ent->client->chase_target);
	}

	if (e == ent || !e->inuse || e->solid==SOLID_NOT || !e->playing_ingame)
	{
		ent->client->chase_target = NULL;
		ent->client->ps.pmove.pm_flags &= ~PMF_NO_PREDICTION;

		// MH: go to bomb if nobody to chase
		if (level.crash_gametype == BOMB_MAP)
		{
			edict_t *bomb = G_Find(NULL, FOFS(classname), "weapon_bomb");
			if (bomb)
			{
				vec3_t	mins = { -15, -15, 0 };
				vec3_t	maxs = { 15, 15, ent->viewheight + 8 };
				trace_t tr;
				vec3_t angles, forward, end;
				float best;
				angles[PITCH] = 20;
				angles[ROLL] = 0;
				for (i = 0; i < 4; i++)
				{
					angles[YAW] = i * 90;
					AngleVectors(angles, forward, NULL, NULL);
					VectorMA(bomb->s.origin, -200, forward, end);
					tr = gi.trace(bomb->s.origin, mins, maxs, end, NULL, MASK_SOLID);
					if (!i || tr.fraction > best)
					{
						VectorCopy(tr.endpos, ent->s.origin);
						VectorCopy(angles, ent->s.angles);
						if (tr.fraction == 1)
							break;
						best = tr.fraction;
					}
				}
				for (i = 0; i < 3; i++)
					ent->client->ps.pmove.delta_angles[i] = ANGLE2SHORT(ent->s.angles[i] - ent->client->resp.cmd_angles[i]);
			}
		}
		// MH: or the VIP if they need to escape
		else if (level.vip_must_escape)
		{
			for_each_player(e, i)
			{
				if (e->crashType == CRASH_VIP && e->playing_ingame)
					goto got_target;
			}
		}
		ChaseStop(ent);
		return;
	}

got_target:
	ent->client->chase_target = e;
	ent->client->update_chase = true;
	
	// MH: remove scoreboard if starting chase (keep round-end win message visible to spectators)
	if (ent->client->chase_check == level.framenum && ent->client->showscores != SCORE_ROUNDEND)
		ent->client->showscores = NO_SCOREBOARD;

	ent->client->resp.scoreboard_frame = 0; // MH: trigger scoreboard update instead of calling DeathmatchScoreboard
}

void ChasePrev(edict_t *ent)
{
	ChaseNext(ent, true);
}

void ChaseStop(edict_t *ent)
{
	if (ent->client->prechase_ps.fov)
	{
		int i;
		for (i=0 ; i<3 ; i++)
			ent->client->prechase_ps.pmove.delta_angles[i] = ent->client->ps.pmove.delta_angles[i];
		VectorCopy(ent->client->ps.viewangles, ent->client->prechase_ps.viewangles);
		ent->client->ps = ent->client->prechase_ps;
		ent->client->prechase_ps.fov = 0;
	}

	ent->client->ps.pmove.pm_flags &= ~PMF_NO_PREDICTION;

	ent->client->chase_target = NULL;
	ent->client->resp.scoreboard_frame = 0;
}
