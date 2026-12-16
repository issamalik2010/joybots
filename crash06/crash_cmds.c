/************************************************
=================================================

          CRASH COMMANDS crash_cmds.c

=================================================
************************************************/

#include "g_local.h"
#include "bot/jb_bot.h"

void check_version(edict_t *ent)
{
	char buf[32];
	if (!ent || JB_IsBot(ent))
		return;
	sprintf(buf,"%s $cv\n",ver_check);
	gi.WriteByte(13);
	gi.WriteString(buf);
	gi.unicast(ent, true);
}

void Cmd_fov_f(edict_t *ent)
{
	char buf[32];

	if (ent->scope != OFF) {
		gi.cprintf(ent,PRINT_HIGH,"You cannot change FOV while using scope.\n");
		return;
	}
	if (gi.argc()!=2) {
		gi.cprintf(ent,PRINT_HIGH,"Usage: changefov 90\n");
		return;
	}
		
	ent->client->ps.fov = ent->oldfov = atoi(gi.argv(1));
	if (ent->client->ps.fov < 90){
		ent->client->ps.fov = ent->oldfov = 90;
		gi.cprintf(ent,PRINT_HIGH,"FOV below 90 not allowed. Setting FOV to 90.\n");
	}
	else if (ent->client->ps.fov > 160)
		ent->client->ps.fov = ent->oldfov = 160;

	// so their client-side variable is correct
	sprintf(buf,"fov %i\n",ent->oldfov);
	gi.WriteByte(13);
	gi.WriteString(buf);
	gi.unicast(ent, true);
}

void Cmd_usescope_f (edict_t *ent)
{
	
	if ( ent->client->pers.weapon != FindItem ("awsm") && ent->client->pers.weapon != FindItem ("msg90") )
		return;

	if (ent->client->weaponstate == WEAPON_RELOADING || ent->client->weaponstate == WEAPON_ACTIVATING || ent->client->weaponstate == WEAPON_DROPPING)
		return;

	ent->client->pers.usedscope = 1; // MH: scope has been used

	if(ent->scope == FULL){
		char buffer[32];
		char buff[32];

		ent->scope = OFF;
//		ent->client->showscores = NO_SCOREBOARD; // MH: not needed with disabled scope
		
		// set client's original fov
		ent->client->ps.fov = ent->oldfov;

/*		// set client's original crosshair (MH: disabled)
		sprintf(buffer,"crosshair %i\n",ent->crosshair);
		gi.WriteByte(13);
		gi.WriteString(buffer);
		gi.unicast(ent, true);*/

		// set client's original mouse sens. (skip for KPX native FOV zoom sens clients)
		if (!JB_IsBot(ent) && !ent->client->pers.kpx_clzs)
		{
			sprintf(buff,"sensitivity %f\n",ent->sens);
			gi.WriteByte(13);
			gi.WriteString(buff);
			gi.unicast(ent, true);
		}
	}
	else if(ent->scope == HALF){
		char buf[32];

		ent->scope = FULL;
//		ent->client->showscores = SCORE_SCOPE;  //just incase something happened: FIXME (MH: disabled)
		ent->client->ps.fov = 15;

		// adjust mouse sensitivity (MH: changed to use ratio; skip for KPX native FOV zoom sens)
		if (!JB_IsBot(ent) && !ent->client->pers.kpx_clzs)
		{
			sprintf(buf,"sensitivity %f\n",ent->sens * 15 / 90);
			gi.WriteByte(13);
			gi.WriteString(buf);
			gi.unicast(ent, true);
		}
	}
	else if(ent->scope == OFF){
		char buf[32];
		char buf2[32];
		char buf3[32];
		
		ent->scope = HALF;

/*		// get current crosshair, stored to ent->crosshair (MH: disabled)
		sprintf(buf,"%s $crosshair\n",crosshair_check);
		gi.WriteByte(13);
		gi.WriteString(buf);
		gi.unicast(ent, true);*/

/*		// get current mouse sensitivity, stored to ent->sens (MH: moved to ClientBegin)
		sprintf(buf2,"%s $sensitivity\n",sens_check);
		gi.WriteByte(13);
		gi.WriteString(buf2);
		gi.unicast(ent, true);*/

		// show the scope blackout on screen (MH: disabled because it doesn't work with custom resolutions)
//		ent->client->showscores = SCORE_SCOPE;

		ent->client->ps.fov = 40;

/*		// turn off their crosshair (MH: disabled)
		gi.WriteByte(13);
		gi.WriteString("crosshair 0\n");
		gi.unicast(ent, true);*/

		// adjust mouse sensitivity (MH: changed to use ratio; skip for KPX native FOV zoom sens)
		if (!JB_IsBot(ent) && !ent->client->pers.kpx_clzs)
		{
			sprintf(buf3,"sensitivity %f\n",ent->sens * 40 / 90);
			gi.WriteByte(13);
			gi.WriteString(buf3);
			gi.unicast(ent, true);
		}
	}

//	DeathmatchScoreboard (ent); // MH: not needed with disabled scope


}

void killscope (edict_t *ent)
{
	char buffer[32];
	char buff[32];

	if(ent->scope == OFF)
		return;

	ent->scope = OFF;
	
	// set client's original fov
	ent->client->ps.fov = ent->oldfov;

/*	// set client's original crosshair (MH: disabled)
	sprintf(buffer,"crosshair %i\n",ent->crosshair);
	gi.WriteByte(13);
	gi.WriteString(buffer);
	gi.unicast(ent, true);*/

	// set client's original mouse sens. (skip for KPX native FOV zoom sens)
	if (!JB_IsBot(ent) && !ent->client->pers.kpx_clzs)
	{
		sprintf(buff,"sensitivity %f\n",ent->sens);
		gi.WriteByte(13);
		gi.WriteString(buff);
		gi.unicast(ent, true);
	}

}

void killscope2 (edict_t *ent)
{
	char buffer[32];
	char buff[32];

	if(ent->scope == OFF)
		return;

	ent->scope = OFF;
	
//	ent->client->showscores = NO_SCOREBOARD; // MH: not needed with disabled scope

	// set client's original fov
	ent->client->ps.fov = ent->oldfov;

/*	// set client's original crosshair (MH: disabled)
	sprintf(buffer,"crosshair %i\n",ent->crosshair);
	gi.WriteByte(13);
	gi.WriteString(buffer);
	gi.unicast(ent, true);*/

	// set client's original mouse sens. (skip for KPX native FOV zoom sens)
	if (!JB_IsBot(ent) && !ent->client->pers.kpx_clzs)
	{
		sprintf(buff,"sensitivity %f\n",ent->sens);
		gi.WriteByte(13);
		gi.WriteString(buff);
		gi.unicast(ent, true);
	}

}

extern char *MapCycleNext( char *map );
void Cmd_mapinfo_f(edict_t *ent)
{
	gi.cprintf(ent, PRINT_HIGH,"current map is: %s (played for %i minutes)\nnext map will be: %s\n", level.mapname, (int)level.time/60, MapCycleNext( level.mapname ));
}

void Cmd_radiomenu_f(edict_t *ent)
{
	// MH: can only use radio if it's on and in game
	if (!ent->radio_power || !ent->playing_ingame)
		return;

	if(ent->client->showscores == SCORE_RADIO)
		ent->client->showscores = NO_SCOREBOARD;
	else
		ent->client->showscores = SCORE_RADIO;

	ent->client->resp.scoreboard_frame = 0; // MH: trigger scoreboard update instead of calling DeathmatchScoreboard

}

void Cmd_timeleft_f(edict_t *ent)
{
	gi.cprintf(ent, PRINT_HIGH,"timeleft until next map: %i minutes\n", (int)map_timelimit->value - (int)level.time/60);
}

// KPX: throw equipped grenade or molotov without manually switching weapons, then auto-return
void Cmd_QuickNade_f(edict_t *ent)
{
	gitem_t *proj = NULL;
	gitem_t *item;

	if (crash_quick_nade && !crash_quick_nade->value)
		return;

	if (!ent->client || !ent->playing_ingame || ent->deadflag || ent->health <= 0 || ent->waterlevel >= 2)
		return;

	item = FindItem("grenade");
	if (item && ent->client->pers.inventory[ITEM_INDEX(item)] > 0)
		proj = item;
	else
	{
		item = FindItem("molotov");
		if (item && ent->client->pers.inventory[ITEM_INDEX(item)] > 0)
			proj = item;
	}

	if (!proj)
	{
		gi.cprintf(ent, PRINT_HIGH, "Out of grenades/molotovs.\n");
		return;
	}

	if (ent->client->pers.weapon == proj)
	{
		if (ent->client->weaponstate == WEAPON_FIRING)
			return;
		if (!ent->client->kpx_quick_nade_active)
		{
			ent->client->kpx_quick_nade_return = ent->client->pers.lastweapon;
			ent->client->kpx_quick_nade_active = true;
		}
		ent->client->weaponstate = WEAPON_FIRING;
		ent->client->ps.gunframe = 7;
		ent->client->grenade_time = 0;
		return;
	}

	if (ent->client->kpx_quick_nade_active)
		return;

	// Abort easy-bomb progress if any and exit sniper scope cleanly
	if (ent->client->showscores == SCORE_BOMB)
	{
		ent->client->showscores = NO_SCOREBOARD;
		ent->client->resp.scoreboard_frame = 0;
	}
	ent->client->kpx_easy_bomb_active = false;
	ent->client->kpx_easy_bomb_return = NULL;
	ent->client->kpx_bomb_prog = 0;
	ent->client->kpx_bomb_last_bar = -1;
	ent->client->reload_weapon = false;
	killscope2(ent);

	ent->client->kpx_quick_nade_return = ent->client->pers.weapon;
	ent->client->kpx_quick_nade_active = true;
	ent->client->newweapon = proj;
	ChangeWeapon(ent);

	// Skip the draw delay and immediately begin pin-pull / lighter throw windup
	ent->client->weaponstate = WEAPON_FIRING;
	ent->client->ps.gunframe = 7;
	ent->client->grenade_time = 0;
}

// KPX: Crash melee kick (crash_kick) — jolts players/teammates with zero damage,
// kicks open movable rotating doors away from kicker at 2x..3x speed with loud bash audio,
// and plays material-appropriate impact noises against surfaces.
static const char *KPX_KickSurfaceImpactSound (int surf_flags, const edict_t *hit_ent)
{
	if (surf_flags & SURF_WOOD)
		return "weapons/melee/pipehitwood.wav";
	if (surf_flags & (SURF_METAL | SURF_METAL_L))
		return "weapons/melee/pipehittin.wav";
	if (surf_flags & SURF_TILE)
		return "weapons/melee/pipehittile.wav";
	if (surf_flags & (SURF_GRAVEL | SURF_SNOW))
		return "weapons/melee/pipehitgravel.wav";
	if (surf_flags & SURF_FABRIC)
		return "weapons/melee/pipehitcboard.wav";
	if (surf_flags & SURF_WATER)
		return "misc/h2ohit1.wav";
	if (hit_ent && hit_ent->classname && !Q_stricmp (hit_ent->classname, "func_door_rotating"))
		return "weapons/melee/pipehitwood.wav";
	if (hit_ent && hit_ent->classname && !Q_stricmp (hit_ent->classname, "func_explosive"))
	{
		if (hit_ent->type && !Q_stricmp (hit_ent->type, "wood"))
			return "weapons/melee/pipehitwood.wav";
		if (hit_ent->type && !Q_stricmp (hit_ent->type, "metal"))
			return "weapons/melee/pipehittin.wav";
	}
	return "weapons/melee/pipehitcement.wav";
}

void Cmd_CrashKick_f (edict_t *ent)
{
	vec3_t		aim_fwd, yaw_angles, kick_dir;
	vec3_t		start, end;
	vec3_t		box_mins = { -10.0f, -10.0f, -10.0f };
	vec3_t		box_maxs = {  10.0f,  10.0f,  10.0f };
	trace_t		tr;
	float		fwd_spd, sprint_frac;
	int			hit_kind = 0; /* 0=whiff, 1=player, 2=door_open, 3=surface/blocked_door */
	int			i;
	char		pkt[64];

	if (crash_kick && !crash_kick->value)
		return;

	if (!ent || !ent->client || !ent->playing_ingame || ent->deadflag || ent->health <= 0)
		return;

	if (level.intermissiontime || ent->client->ps.pmove.pm_type != PM_NORMAL)
		return;

	if (level.time < ent->client->kpx_kick_next_time)
		return;

	ent->client->kpx_kick_next_time = level.time + 0.65f;
	killscope2 (ent);

	/* Compute aim ray and horizontal kick direction */
	AngleVectors (ent->client->v_angle, aim_fwd, NULL, NULL);
	VectorSet (yaw_angles, 0.0f, ent->client->v_angle[YAW], 0.0f);
	AngleVectors (yaw_angles, kick_dir, NULL, NULL);
	kick_dir[2] = 0.0f;
	if (VectorNormalize (kick_dir) < 0.001f)
		VectorSet (kick_dir, 1.0f, 0.0f, 0.0f);

	/* Sprint scaling: Crash max ground sprint speed is 300 u/s */
	fwd_spd = DotProduct (ent->velocity, kick_dir);
	if (fwd_spd < 0.0f)
		fwd_spd = 0.0f;
	sprint_frac = fwd_spd / 300.0f;
	if (sprint_frac > 1.0f)
		sprint_frac = 1.0f;

	/* Audible leg whoosh */
	gi.sound (ent, CHAN_AUTO, gi.soundindex ("weapons/melee/swing.wav"), 0.78f, ATTN_NORM, 0);

	/* Subtle kicker body recoil */
	ent->client->kick_angles[0] -= 2.2f;

	/* Trace from slightly below eye level so straight-ahead kicks connect cleanly with players & doors */
	VectorCopy (ent->s.origin, start);
	start[2] += ent->viewheight - 6.0f;
	VectorMA (start, 72.0f, aim_fwd, end);

	tr = gi.trace (start, NULL, NULL, end, ent, MASK_SHOT);
	if (tr.fraction >= 1.0f)
	{
		VectorMA (start, 64.0f, aim_fwd, end);
		tr = gi.trace (start, box_mins, box_maxs, end, ent, MASK_SHOT);
	}

	if (tr.fraction < 1.0f && tr.ent)
	{
		edict_t *targ = tr.ent;

		if (targ->client && targ->playing_ingame && !targ->deadflag && targ->health > 0)
		{
			/* Player or teammate hit: zero damage, crisp velocity jolt scaled by sprint */
			float	push_horiz = 340.0f + 320.0f * sprint_frac;
			float	push_up = 160.0f + 90.0f * sprint_frac;
			float	cur_along = DotProduct (targ->velocity, kick_dir);
			float	new_along, max_along = 760.0f;

			if (cur_along < 0.0f)
			{
				/* Cancel opposing velocity smoothly before applying kick impulse */
				VectorMA (targ->velocity, -cur_along * 0.75f, kick_dir, targ->velocity);
				cur_along *= 0.25f;
			}
			new_along = cur_along + push_horiz;
			if (new_along > max_along)
				push_horiz = max_along - cur_along;
			if (push_horiz > 0.0f)
				VectorMA (targ->velocity, push_horiz, kick_dir, targ->velocity);

			if (targ->velocity[2] < push_up)
				targ->velocity[2] = push_up;
			targ->groundentity = NULL;

			targ->client->kick_angles[0] -= (4.5f + 3.5f * sprint_frac);
			targ->client->kick_angles[2] += ((rand () & 1) ? 1.0f : -1.0f) * (2.5f + 2.0f * sprint_frac);

			gi.positioned_sound (tr.endpos, targ, CHAN_BODY,
				gi.soundindex ("weapons/melee/pipehitbody.wav"), 1.0f, ATTN_NORM, 0);
			hit_kind = 1;
		}
		else if (targ->classname
			&& (!Q_stricmp (targ->classname, "func_door_rotating")
				|| (!Q_stricmp (targ->classname, "func_door") && KPX_DoorHasRotTarget (targ))))
		{
			float speed_mult = 2.0f + sprint_frac * 1.0f; /* 2.0x standing -> 3.0x full sprint */
			if (KPX_DoorKickOpen (targ, ent, tr.endpos, kick_dir, speed_mult))
			{
				hit_kind = 2;
			}
			else
			{
				int sflags = tr.surface ? tr.surface->flags : 0;
				const char *snd = KPX_KickSurfaceImpactSound (sflags, targ);
				gi.positioned_sound (tr.endpos, targ, CHAN_AUTO, gi.soundindex ((char *)snd), 0.92f, ATTN_NORM, 0);
				hit_kind = 3;
			}
		}
		else if (targ->classname && !Q_stricmp (targ->classname, "func_explosive") && targ->takedamage && !targ->client)
		{
			/* Simulated kick impact for func_explosive breakables only (10 standing -> 30 at max velocity; never real player dmg) */
			int sflags = tr.surface ? tr.surface->flags : 0;
			const char *snd = KPX_KickSurfaceImpactSound (sflags, targ);
			int kick_dmg = 10 + (int)(20.0f * sprint_frac + 0.5f);

			gi.positioned_sound (tr.endpos, targ, CHAN_AUTO, gi.soundindex ((char *)snd), 0.92f, ATTN_NORM, 0);
			T_Damage (targ, ent, ent, aim_fwd, tr.endpos, tr.plane.normal, kick_dmg, 0, 0, MOD_CROWBAR);
			hit_kind = 3;
		}
		else if (!(tr.surface && (tr.surface->flags & SURF_SKY)))
		{
			int sflags = tr.surface ? tr.surface->flags : 0;
			const char *snd = KPX_KickSurfaceImpactSound (sflags, targ);
			gi.positioned_sound (tr.endpos, targ, CHAN_AUTO, gi.soundindex ((char *)snd), 0.90f, ATTN_NORM, 0);
			hit_kind = 3;
		}
	}

	/* Notify KPX clients (kicker + observers in PVS) to play 1st-person leg and 3rd-person kick anim */
	if (developer && developer->value)
		gi.dprintf ("KPX crash_kick: kicker=%s(%d) hit=%d sprint=%.2f\n",
			ent->client->pers.netname, (int)(ent - g_edicts), hit_kind, sprint_frac);
	Com_sprintf (pkt, sizeof(pkt), "\x7fp ckick %d 420 %d\n", (int)(ent - g_edicts), hit_kind);
	for (i = 1; i <= (int)maxclients->value; i++)
	{
		edict_t *cl = &g_edicts[i];
		if (!cl->inuse || !cl->client || JB_IsBot(cl) || !cl->client->pers.kpx_client)
			continue;
		if (cl != ent && !gi.inPVS (ent->s.origin, cl->s.origin))
			continue;
		gi.WriteByte (svc_stufftext);
		gi.WriteString (pkt);
		gi.unicast (cl, (cl == ent) ? true : false);
	}
}

/************************************************
=================================================

             END CRASH COMMANDS

=================================================
************************************************/