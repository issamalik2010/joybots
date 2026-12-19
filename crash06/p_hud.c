#include "g_local.h"
#include "bot/jb_bot.h"

extern void GangScoreboardMessage (edict_t *ent, edict_t *killer);
extern void CrashScoreboardMessage (edict_t *ent, edict_t *killer);
extern void RadioMessage (edict_t *ent);
extern void ScopeScore (edict_t *ent);

#define ENABLE_INDEX_NAMES		1

const char *KPX_GetServerVersion (void)
{
	cvar_t *kv = gi.cvar ("kpx_version", "", 0);
	if (kv && kv->string && kv->string[0])
		return kv->string;
	if (kpx_active)
		return KPX_FALLBACK_VERSION;
	return NULL;
}

static qboolean KPX_IsClientKPX (edict_t *ent)
{
	if (!ent || !ent->client)
		return false;
	if (ent->client->pers.kpx_client || ent->client->pers.version >= 122)
		return true;
	{
		const char *ver = Info_ValueForKey (ent->client->pers.userinfo, "ver");
		if (ver[0] && (strstr (ver, "kpx") || strstr (ver, "KPX")))
			return true;
	}
	return false;
}

static int KPX_MaxLayout (edict_t *ent, int vanilla_limit)
{
	if (KPX_IsClientKPX (ent))
	{
		if (kpx_active)
			return KPX_MAX_LAYOUT - 256;
		return (vanilla_limit < 1350) ? 1350 : vanilla_limit;
	}
	return vanilla_limit;
}

static void KPX_AppendMotdBrandHeader (edict_t *ent, char *string, int *stringlength, int *yofs)
{
	char		entry[512];
	const char	*kpx_ver = KPX_GetServerVersion ();
	qboolean	is_kpx_cl = KPX_IsClientKPX (ent);
	int			j;

	if (kpx_ver)
	{
		char kpx_line[96];
		const char *src_line = "Built on Community Source (Steve Carratt, SilentDuck),";
		const char *mm_line = "kpded2 (Monkey Harris) & Monkey Mod (MH, Tical, Snap)";
		if (*yofs < 58)
			*yofs = 58;
		if (is_kpx_cl)
			Com_sprintf (entry, sizeof(entry),
				"alpha 1.0 xm -48 yv %i picn /pics/mmod/kpx_logo.tga alpha 0.75 ",
				*yofs - 64 + -60-49);
		else
			Com_sprintf (entry, sizeof(entry),
				"xm -48 yv %i picn /pics/mmod/kpx_logo.tga ",
				*yofs - 64 + -60-49);
		j = (int)strlen (entry);
		strcpy (string + *stringlength, entry);
		*stringlength += j;

		Com_sprintf (kpx_line, sizeof(kpx_line), "KPX v%s by Joyeuse - theboilerroom.party/kpx", kpx_ver);
		Com_sprintf (entry, sizeof(entry),
			"xm %i yv %i dmstr 973 \"%s\" ",
			-5 * (int)strlen (kpx_line), *yofs + -60-49, kpx_line);
		j = (int)strlen (entry);
		strcpy (string + *stringlength, entry);
		*stringlength += j;
		*yofs += 20;

		Com_sprintf (entry, sizeof(entry),
			"xm %i yv %i dmstr 863 \"%s\" ",
			-5 * (int)strlen (src_line), *yofs + -60-49, src_line);
		j = (int)strlen (entry);
		strcpy (string + *stringlength, entry);
		*stringlength += j;
		*yofs += 20;

		Com_sprintf (entry, sizeof(entry),
			"xm %i yv %i dmstr 863 \"%s\" ",
			-5 * (int)strlen (mm_line), *yofs + -60-49, mm_line);
		j = (int)strlen (entry);
		strcpy (string + *stringlength, entry);
		*stringlength += j;
		*yofs += 20;
	}
	else
	{
		const char *hdr = "This server is running " GAMEVERSION " ";
		Com_sprintf (entry, sizeof(entry),
			"xm %i yv %i dmstr 863 \"%s\" ",
			-5 * (int)strlen (hdr), *yofs + -60-49, hdr);
		j = (int)strlen (entry);
		strcpy (string + *stringlength, entry);
		*stringlength += j;
		*yofs += 20;
	}
}

static void KPX_AppendMotdBody (char *string, int *stringlength, int max_layout,
	int *yofs, int footer_reserve, const char *seperator)
{
	char	full_buf[2048];
	int		full_len = 0;
	int		full_yofs = *yofs;
	char	entry[512];
	int		i, j;

	full_buf[0] = 0;
	full_yofs += 10;
	Com_sprintf (entry, sizeof(entry),
		"xm %i yv %i dmstr 772 \"%s\" ",
		-5 * (int)strlen (seperator), full_yofs + -60-49, seperator);
	j = (int)strlen (entry);
	if (full_len + j < (int)sizeof(full_buf))
	{
		strcpy (full_buf + full_len, entry);
		full_len += j;
	}
	full_yofs += 30;

	if (num_MOTD_lines)
	{
		int last_xm = -5 * (int)strlen (seperator);
		int line_step = (num_MOTD_lines >= 5) ? 17 : 20;
		for (i = 0; i < num_MOTD_lines; i++)
		{
			char trimmed[80];
			int orig_len, tlen, lead = 0, xm;
			const char *p;

			strncpy (trimmed, MOTD[i], sizeof(trimmed) - 1);
			trimmed[sizeof(trimmed) - 1] = 0;
			orig_len = (int)strlen (trimmed);
			while (orig_len > 0 && (trimmed[orig_len - 1] == '\r' || trimmed[orig_len - 1] == '\n'))
				trimmed[--orig_len] = 0;
			tlen = orig_len;
			while (tlen > 0 && (trimmed[tlen - 1] == ' ' || trimmed[tlen - 1] == '\t'))
				trimmed[--tlen] = 0;
			if (tlen == 0)
			{
				full_yofs += line_step;
				continue;
			}
			p = trimmed;
			while (*p == ' ')
			{
				lead++;
				p++;
			}
			xm = -5 * orig_len + lead * 10;
			if (xm != last_xm)
			{
				Com_sprintf (entry, sizeof(entry),
					"xm %i yv %i dmstr 953 \"%s\" ",
					xm, full_yofs + -60-49, p);
				last_xm = xm;
			}
			else
			{
				Com_sprintf (entry, sizeof(entry),
					"yv %i dmstr 953 \"%s\" ",
					full_yofs + -60-49, p);
			}
			j = (int)strlen (entry);
			if (full_len + j < (int)sizeof(full_buf))
			{
				strcpy (full_buf + full_len, entry);
				full_len += j;
			}
			full_yofs += line_step;
		}
		full_yofs += 10;
		Com_sprintf (entry, sizeof(entry),
			"xm %i yv %i dmstr 772 \"%s\" ",
			-5 * (int)strlen (seperator), full_yofs + -60-49, seperator);
		j = (int)strlen (entry);
		if (full_len + j < (int)sizeof(full_buf))
		{
			strcpy (full_buf + full_len, entry);
			full_len += j;
		}
		full_yofs += 30;
	}

	if (*stringlength + full_len + footer_reserve < max_layout)
	{
		strcpy (string + *stringlength, full_buf);
		*stringlength += full_len;
		*yofs = full_yofs;
		return;
	}

	/* Compact vanilla-safe mode (fits full ASCII art + footer inside 1024-byte vanilla cap):
	 * clean vertical spacing instead of ==== bars, tagline in dmstr 953, ASCII art paired
	 * 2-lines-per-token in vanilla cstring (<= 126 chars, exact center alignment). */
	*yofs += 16;
	if (num_MOTD_lines)
	{
		int start_art = 0;
		int emitted_xm = 0;

		if (num_MOTD_lines >= 4 && MOTD[0][0] != ' ' && MOTD[0][0] != '|' && MOTD[0][0] != '\\' && MOTD[0][0] != '_')
		{
			char tag[80];
			int tlen;
			strncpy (tag, MOTD[0], sizeof(tag) - 1);
			tag[sizeof(tag) - 1] = 0;
			tlen = (int)strlen (tag);
			while (tlen > 0 && (tag[tlen - 1] == '\r' || tag[tlen - 1] == '\n' || tag[tlen - 1] == ' ' || tag[tlen - 1] == '\t'))
				tag[--tlen] = 0;
			if (tlen > 0)
			{
				Com_sprintf (entry, sizeof(entry),
					"xm %i yv %i dmstr 953 \"%s\" ",
					-5 * tlen, *yofs + -60-49, tag);
				j = (int)strlen (entry);
				if (*stringlength + j < max_layout)
				{
					strcpy (string + *stringlength, entry);
					*stringlength += j;
				}
				*yofs += 22;
				start_art = 1;
			}
		}

		i = start_art;
		while (i < num_MOTD_lines)
		{
			char chunk[128];
			int clen = 0;
			int lines_in_chunk = 0;
			int chunk_y = *yofs;

			chunk[0] = 0;
			while (i < num_MOTD_lines)
			{
				char raw[80];
				int rlen, lead = 0, trail = 0, sym, slen, k;
				const char *src;

				strncpy (raw, MOTD[i], sizeof(raw) - 1);
				raw[sizeof(raw) - 1] = 0;
				rlen = (int)strlen (raw);
				while (rlen > 0 && (raw[rlen - 1] == '\r' || raw[rlen - 1] == '\n'))
					raw[--rlen] = 0;
				while (lead < rlen && raw[lead] == ' ')
					lead++;
				if (lead == rlen)
				{
					if (lines_in_chunk > 0)
						break;
					*yofs += 8;
					chunk_y = *yofs;
					i++;
					continue;
				}
				while (trail < rlen && raw[rlen - 1 - trail] == ' ')
					trail++;
				sym = (lead < trail) ? lead : trail;
				src = raw + sym;
				slen = rlen - 2 * sym;

				if (lines_in_chunk > 0 && clen + 1 + slen > 126)
					break;
				if (lines_in_chunk == 0 && slen > 126)
					slen = 126;

				if (lines_in_chunk > 0)
					chunk[clen++] = '\n';
				for (k = 0; k < slen; k++)
					chunk[clen++] = (src[k] == '"') ? '\'' : src[k];
				chunk[clen] = 0;
				lines_in_chunk++;
				i++;
			}

			if (lines_in_chunk > 0)
			{
				if (!emitted_xm)
				{
					Com_sprintf (entry, sizeof(entry),
						"xm -160 yv %i cstring \"%s\" ",
						chunk_y + -60-49, chunk);
					emitted_xm = 1;
				}
				else
				{
					Com_sprintf (entry, sizeof(entry),
						"yv %i cstring \"%s\" ",
						chunk_y + -60-49, chunk);
				}
				j = (int)strlen (entry);
				if (*stringlength + j < max_layout)
				{
					strcpy (string + *stringlength, entry);
					*stringlength += j;
				}
				*yofs = chunk_y + lines_in_chunk * 8;
			}
		}
		*yofs += 16;
	}
}


// MH: show chase message, pre-match notice, scoreboard key notice
void ScoreboardFooter(char *string, edict_t *ent)
{
	char	entry[1024];
	int		j;
	int		stringlength;

	entry[0] = 0;
	if (level.modeset == PRE_MATCH && !level.roundover)
	{
		strcpy(entry, "xm -145 yb -68 dmstr 993 \"The game will start when each\" xm -130 yb -50 dmstr 993 \"team has at least 1 player\"");
	}
	else if (level.modeset == MATCH && ent->client->pers.spectator == SPECTATING)
	{
		if (!ent->client->chase_target)
		{
			if (!ent->client->pers.team)
				strcpy(entry, "xm -105 yb -50 dmstr 773 \"hit ACTIVATE to chase\" ");
		}
		else if (ent->client->chase_target->client)
		{
			const char *mode_str = (ent->client->chasemode == CHASE_FREE) ? "freelook"
				: (ent->client->chasemode == CHASE_EYECAM ? "eyecam" : "locked");
			if (ent->client->pers.team)
			{
				sprintf(entry, "xm -160 yb -64 dmstr 773 \"chasing %s in %s mode\" xm -145 yb -40 dmstr 552 \"[ and ] cycles, JUMP changes mode\" ",
					ent->client->chase_target->client->pers.netname, mode_str);
			}
			else
			{
				sprintf(entry, "xm -160 yb -64 dmstr 773 \"chasing %s in %s mode\" xm -225 yb -40 dmstr 552 \"[ and ] cycles, JUMP changes mode, ACTIVATE quits\" ",
					ent->client->chase_target->client->pers.netname, mode_str);
			}
		}
	}
	else if (level.modeset == ENDGAMEVOTE)
	{
		if (ent->client->showscores == SCORE_MAP_VOTE)
			strcpy(entry, "xm -230 yb -40 dmstr 552 \"hit your scoreboard key (f1) for the scoreboard\" ");
		else
			strcpy(entry, "xm -230 yb -40 dmstr 552 \"hit your scoreboard key (f1) for the vote menu\" ");
	}
	if (entry[0])
	{
		j = strlen(entry);
		stringlength = strlen(string);
		if (stringlength + j < 1024)
			strcpy (string + stringlength, entry);
	}
}


/*
======================================================================

INTERMISSION

======================================================================
*/

void MoveClientToIntermission (edict_t *ent)
{
/*	if (deathmatch->value || coop->value)
		ent->client->showscores = SCOREBOARD;
snap, this is set right before intermission based on who wins
*/
	VectorCopy (level.intermission_origin, ent->s.origin);
	ent->client->ps.pmove.origin[0] = level.intermission_origin[0]*8;
	ent->client->ps.pmove.origin[1] = level.intermission_origin[1]*8;
	ent->client->ps.pmove.origin[2] = level.intermission_origin[2]*8;
	VectorCopy (level.intermission_angle, ent->client->ps.viewangles);
	ent->client->ps.pmove.pm_type = PM_FREEZE;
	ent->client->ps.gunindex = 0;
	ent->client->ps.blend[3] = 0;
	ent->client->ps.rdflags &= ~RDF_UNDERWATER;

	// clean up powerup info
	ent->client->quad_framenum = 0;
	ent->client->invincible_framenum = 0;
	ent->client->breather_framenum = 0;
	ent->client->enviro_framenum = 0;
	ent->client->grenade_blew_up = false;
	ent->client->grenade_time = 0;

	// RAFAEL
	ent->client->quadfire_framenum = 0;
	
	// RAFAEL
	ent->client->trap_blew_up = false;
	ent->client->trap_time = 0;
	
	ent->viewheight = 0;
	ent->s.modelindex = 0;
//	ent->s.modelindex2 = 0;
//	ent->s.modelindex3 = 0;
	ent->s.effects = 0;
	ent->s.sound = 0;
	ent->solid = SOLID_NOT;

	ent->playing_ingame = FALSE; // MH:
	killscope(ent); // MH: reset mouse sensitivity

	// add the layout

	if (deathmatch->value || coop->value)
	{
		ent->client->resp.scoreboard_frame = 0; // MH: trigger scoreboard update instead of calling DeathmatchScoreboard
//		gi.unicast (ent, true);
	}

}

void BeginIntermission (edict_t *targ)
{
	int		i, n;
	edict_t	*ent, *client;

	if (level.intermissiontime)
		return;		// already activated

	game.autosaved = false;

	// respawn any dead clients
	for (i=0 ; i<maxclients->value ; i++)
	{
		client = g_edicts + 1 + i;
		if (!client->inuse)
			continue;
		if (client->health <= 0)
			respawn(client);
	}

	level.intermissiontime = level.time;
	
	level.changemap = targ ? targ->map : ""; // MH:

	if (strstr(level.changemap, "*"))
	{
		//if (coop->value)
		{
			for (i=0 ; i<maxclients->value ; i++)
			{
				client = g_edicts + 1 + i;
				if (!client->inuse)
					continue;
				// strip players of all keys between units
				for (n = 0; n < MAX_ITEMS; n++)
				{
					if (itemlist[n].flags & IT_FLASHLIGHT)
						continue;

					if (itemlist[n].flags & IT_KEY)
						client->client->pers.inventory[n] = 0;
				}

				client->episode_flags = client->client->pers.episode_flags = 0;
				client->client->pers.friends = 0;
				level.helpchange = 0;
			}
		}

		// Dan: this should eliminate the need to press a key to exit the end of episode
		if (!deathmatch->value)
		{
			level.exitintermission = 1;		// go immediately to the next level
			return;
		}
	}
	else
	{
		if (!deathmatch->value)
		{
			level.exitintermission = 1;		// go immediately to the next level
			return;
		}
	}

	level.exitintermission = 0;


	// find an intermission spot
	ent = G_Find (NULL, FOFS(classname), "info_player_intermission");
	if (!ent)
	{	// the map creator forgot to put in an intermission point...
		ent = G_Find (NULL, FOFS(classname), "info_player_start");
		if (!ent)
			ent = G_Find (NULL, FOFS(classname), "info_player_deathmatch");
	}
	else
	{	// chose one of four spots
		i = rand() & 3;
		while (i--)
		{
			ent = G_Find (ent, FOFS(classname), "info_player_intermission");
			if (!ent)	// wrap around the list
				ent = G_Find (ent, FOFS(classname), "info_player_intermission");
		}
	}

	VectorCopy (ent->s.origin, level.intermission_origin);
	VectorCopy (ent->s.angles, level.intermission_angle);

	// move all clients to the intermission point
	for (i=0 ; i<maxclients->value ; i++)
	{
		client = g_edicts + 1 + i;
		if (!client->inuse)
			continue;
		MoveClientToIntermission (client);
	}
}
//===================================================================
//
// Papa - The following are the various scoreboards that I use 
//
//		phear id's confusing format - check qdevels on planetquake if
//		you don't understand this crap
//
//		one hint - dmstr xxx is the rgb color of the text :)
//
//===================================================================
//===================================================================

//snap, the following functions are for my scoreboards

void NoScoreboardMessage (edict_t *ent)
{
	char	string[1400];
	int		stringlength;

	string[0] = 0;
	stringlength = 0;

	// MH: show message to bomber/VIP at start of round
	if (ent->crashType == CRASH_BOMBHOLDER && level.framenum < ent->client->resp.enterframe + 30)
	{
		strcpy(string, "xm -235 yv -9 dmstr 999 \"You have the bomb! Try to plant it at a target!\" " );
		stringlength = strlen(string);
	}
	else if (ent->crashType == CRASH_VIP && level.framenum < ent->client->resp.enterframe + 30)
	{
		strcpy(string, "xm -270 yv -9 dmstr 999 \"You are the VIP! Try to get to the escape point alive!\" " );
		stringlength = strlen(string);
	}

	ScoreboardFooter(string, ent); // MH: show chase message and pre-match notice

	gi.WriteByte (svc_layout);
	gi.WriteString (string);
}


/*
void RadarScoreboardMessage (edict_t *ent)
{
	edict_t		*e;
	int         k;
	char	entry[1024];
	char	string[1400];
	int		stringlength;
	int		j;
	vec3_t	v, v2 = { 9999 };
	float	len;


	string[0] = 0;
	stringlength = 0;

	Com_sprintf (entry, sizeof(entry),
		"xl %i yt %i picn %s ",
		5, 5, PIC_SCANNER_TAG );

	j = strlen(entry);
	strcpy (string + stringlength, entry);
	stringlength += j;

	// MH: show bomb targets or VIP escape point
	k = 0;
	e = NULL;
	while (e = G_Find(e, FOFS(classname), level.crash_gametype == BOMB_MAP ? "trigger_bomb" : "trigger_vip"))
	{
		VectorSet(v, (e->mins[0] + e->maxs[0]) / 2, (e->mins[1] + e->maxs[1]) / 2, 0);
		if (v2[0] != 9999 && VectorDistance(v, v2) < 500) // some maps have a cluster of trigger_bomb
			continue;
		VectorCopy(v, v2);
		VectorSubtract (ent->s.origin, v, v);
		v[2] = 0;
		len = VectorLength (v);
		if (len <= SCANNER_RANGE)
		{
			int		sx, sy;
			vec3_t	dp;
			vec3_t	normal = {0,0,-1};

			VectorNormalize(v);
			RotatePointAroundVector( dp, normal, v, ent->s.angles[1]);
			VectorScale(dp,len*60/SCANNER_RANGE,dp);

			sx = 68 + dp[1];
			sy = 68 + dp[0]; 

			Com_sprintf (entry, sizeof(entry),
				"xl %i yt %i picn %s ",
				sx, sy, PIC_DOT2_TAG );

			j = strlen(entry);
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
		if (++k == 2)
			break;
	}

	for_each_player (e,k)
	{
		if (e->client->pers.team != ent->client->pers.team || e == ent || e->playing_ingame == FALSE){
			continue;
		}

		VectorSubtract (ent->s.origin, e->s.origin, v);

		v[2] = 0;

		len = VectorLength (v);

		if (len <= SCANNER_RANGE)
		{
			int		sx,
					sy;

			vec3_t	dp;

			vec3_t	normal = {0,0,-1};

			VectorNormalize(v);

			RotatePointAroundVector( dp, normal, v, ent->s.angles[1]);

			VectorScale(dp,len*60/SCANNER_RANGE,dp);


			sx = 68 + dp[1];  
			sy = 68 + dp[0];   

			// MH: indicate vip or bomb holder
			if ((e->crashType == CRASH_VIP || e->crashType == CRASH_BOMBHOLDER) && (level.framenum % 10) < 5)
				Com_sprintf (entry, sizeof(entry),
					"xl %i yt %i picn %s ",
					sx, sy, PIC_DOT2_TAG );
			else
				Com_sprintf (entry, sizeof(entry),
					"xl %i yt %i picn %s ",
					sx, sy, PIC_DOT_TAG );

			j = strlen(entry);
			strcpy (string + stringlength, entry);
			stringlength += j;

		}
	}

	// MH: show dropped bomb
	if (ent->client->pers.team == 2 && level.crash_gametype == BOMB_MAP && (level.framenum % 10) < 5 && (e = G_Find(NULL, FOFS(classname), "weapon_bomb")))
	{
		VectorSubtract (ent->s.origin, e->s.origin, v);
		v[2] = 0;
		len = VectorLength (v);
		if (len <= SCANNER_RANGE)
		{
			int		sx, sy;
			vec3_t	dp;
			vec3_t	normal = {0,0,-1};

			VectorNormalize(v);
			RotatePointAroundVector( dp, normal, v, ent->s.angles[1]);
			VectorScale(dp,len*60/SCANNER_RANGE,dp);

			sx = 68 + dp[1];
			sy = 68 + dp[0]; 

			Com_sprintf (entry, sizeof(entry),
				"xl %i yt %i picn %s ",
				sx, sy, PIC_DOT2_TAG );

			j = strlen(entry);
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
	}

	// MH: show message to bomber/VIP at start of round
	if (ent->crashType == CRASH_BOMBHOLDER && level.framenum < ent->client->resp.enterframe + 30)
	{
		strcpy(entry, "xm -235 yv -9 dmstr 999 \"You have the bomb! Try to plant it at a target!\" " );

		j = strlen(entry);
		if (stringlength + j < 1024)
		{
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
	}
	else if (ent->crashType == CRASH_VIP && level.framenum < ent->client->resp.enterframe + 30)
	{
		strcpy(entry, "xm -270 yv -9 dmstr 999 \"You are the VIP! Try to get to the escape point alive!\" " );

		j = strlen(entry);
		if (stringlength + j < 1024)
		{
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
	}

	// MH: show radar key
	if (ent->client->resp.radarhint < 30)
	{
		ent->client->resp.radarhint++;
		if (level.crash_gametype == BOMB_MAP)
		{
			strcpy(entry, "xl 8 yt 140 string \"blue = teammate\" "
				"yt 150 string \"red = bomb target\" ");
			if (ent->client->pers.team == 2)
				strcat(entry, "yt 160 string \"flashing red = bomb\" ");
		}
		else
		{
			strcpy(entry, "xl 8 yt 140 string \"blue = teammate\" "
				"yt 150 string \"red = VIP escape point\" ");
			if (ent->client->pers.team == 1)
				strcat(entry, "yt 160 string \"flashing red = VIP\" ");
		}

		j = strlen(entry);
		if (stringlength + j < 1024)
		{
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
	}

	ScoreboardFooter(string, ent); // MH: show pre-match notice

	gi.WriteByte (svc_layout);
	gi.WriteString (string);
}
*/
/*
void RadarScoreboardMessage (edict_t *ent)
{
	edict_t		*player;
	int         k;
	char	entry[1024];
	char	string[1400];
	int		stringlength;
	int		j;
	vec3_t	v;
	float	len;
	int		hd;

	string[0] = 0;
	stringlength = 0;

	Com_sprintf (entry, sizeof(entry),
		"xl %i yt %i picn %s ",
		5, 5, PIC_SCANNER_TAG );

	j = strlen(entry);
	strcpy (string + stringlength, entry);
	stringlength += j;

	for_each_player (player,k)
	{
		if (!(player->client->pers.team == ent->client->pers.team) || player == ent || player->playing_ingame == FALSE)
			continue;

		VectorSubtract (ent->s.origin, player->s.origin, v);
		hd = v[2] / SCANNER_UNIT;

		v[2] = 0;

		len = VectorLength (v) / SCANNER_UNIT;

		if (len <= SCANNER_RANGE)
		{
			int		sx,
					sy;

			vec3_t	dp;

			vec3_t	normal = {0,0,-1};

			VectorNormalize(v);

			RotatePointAroundVector( dp, normal, v, ent->s.angles[1]);

			VectorScale(dp,len*60/SCANNER_RANGE,dp);


			sx = 68 + dp[1];  
			sy = 68 + dp[0];   

			Com_sprintf (entry, sizeof(entry),
				"xl %i yt %i picn %s ",
				sx, sy, PIC_DOT_TAG );

			j = strlen(entry);
			strcpy (string + stringlength, entry);
			stringlength += j;

			if (hd < 0){
				Com_sprintf (entry, sizeof(entry),
					"yt %i picn %s ",
					sy-5, PIC_UP_TAG );

				j = strlen(entry);
				strcpy (string + stringlength, entry);
				stringlength += j;
			}
			else if (hd > 0){
				Com_sprintf (entry, sizeof(entry),
					"yt %i picn %s ",
					sy+5, PIC_DOWN_TAG );

				j = strlen(entry);
				strcpy (string + stringlength, entry);
				stringlength += j;
			}
		}
	}

	
	gi.WriteByte (svc_layout);
	gi.WriteString (string);
}
*/

// snap, for misc. messages in game
void GameMSGScoreboardMessage  (edict_t *ent)
{
	char	entry[1024];
	char	string[1400];
	int		stringlength;
	int		i, j;
	int		yofs=100;
	const char *color;
	char	*selectheader[] =
		{
			"The " TEAM_NAME_1 " win this map!",
			"The " TEAM_NAME_2 " win this map!",
			"There is a TIE on this map!",
			"The Round Is Restarting!",
			NULL
		};

	string[0] = 0;
	stringlength = 0;

	switch(ent->client->showscores){
		case SCORE_TEAM1_WIN:
			i = 0;
			color = "579"; /* Crash Squad blue */
			break;
		case SCORE_TEAM2_WIN:
			i = 1;
			color = "944"; /* Crenshaw Mafia red */
			break;
		case SCORE_TIE_WIN:
			i = 2;
			color = "985"; /* Tie gold/white */
			break;
		case SCORE_R_RESTART:
			i = 3;
			color = "999";
			break;
		default:
			return;
	}

	Com_sprintf (entry, sizeof(entry),
		"xm %i yv %i dmstr %s \"%s\" ",
		-5*(int)strlen(selectheader[i]), yofs + (int)(-60.0+-3.5*14), color, selectheader[i] );

	j = strlen(entry);
	strcpy (string + stringlength, entry);
	stringlength += j;

	// MH: display scoreboard notice
	if (i < 3)
	{
		static const char *note = "xm -230 yb -40 dmstr 552 \"hit your scoreboard key (f1) for the scoreboard\" ";
		j = strlen(note);
		if (stringlength + j < 1024)
		{
			strcpy(string + stringlength, note);
			stringlength += j;
		}
	}

	gi.WriteByte (svc_layout);
	gi.WriteString (string);

}

void GameMSGScoreboardMessage2  (edict_t *ent)
{
	char	entry[1024];
	char	string[1400];
	int		stringlength;
	int		i, j;
	int		yofs = 100 + (int)(-60.0 + -3.5*14);
	const char *color;
	char	*selectheader[][2] =
		{
			{"Bomb Defused!",             TEAM_NAME_1 " win this round!"},
			{"VIP Escaped!",              TEAM_NAME_1 " win this round!"},
			{"VIP Left The Game!",        "This round is a tie!"},
			{"Target Bombed!",            TEAM_NAME_2 " win this round!"},
			{"VIP Was Killed!",           TEAM_NAME_2 " win this round!"},
			{"VIP Did Not Escape!",       TEAM_NAME_2 " win this round!"},
			{"Target Not Bombed!",        TEAM_NAME_1 " win this round!"},
			{TEAM_NAME_1 " Eliminated!",  TEAM_NAME_2 " win this round!"},
			{TEAM_NAME_2 " Eliminated!",  TEAM_NAME_1 " win this round!"},
			{"Both Teams Are Dead!",      "This round is a tie!"},
			{NULL, NULL}
		};

	string[0] = 0;
	stringlength = 0;

	i = level.roundover_type;
	if (i < 0 || i > BOTH_TEAMS_DEAD || !selectheader[i][0])
		return;

	switch (i)
	{
		case BOMB_DEFUSED:
		case VIP_ESCAPED:
		case TIMELIMIT_HIT_BOM:
		case TEAM_2_DEAD:
			color = "579"; /* Crash Squad blue */
			break;
		case TARGET_BOMBED:
		case VIP_KILLED:
		case TIMELIMIT_HIT_VIP:
		case TEAM_1_DEAD:
			color = "944"; /* Crenshaw Mafia red */
			break;
		default:
			color = "985"; /* Tie neutral gold/white */
			break;
	}

	Com_sprintf (entry, sizeof(entry),
		"xm %i yv %i dmstr %s \"%s\" xm %i yv %i dmstr %s \"%s\" ",
		-5*(int)strlen(selectheader[i][0]), yofs, color, selectheader[i][0],
		-5*(int)strlen(selectheader[i][1]), yofs + 22, color, selectheader[i][1]);

	j = strlen(entry);
	strcpy (string + stringlength, entry);

	gi.WriteByte (svc_layout);
	gi.WriteString (string);

}

//===================================================================
//===================================================================
//===================================================================
//snap, this is displayed to the bomber when they are activating bomb
//		lets them know how much longer until bomb is armed
void BomberScoreboardMessage (edict_t *ent)
{
	char	entry[1024];
	char	string[1400];
	int		stringlength;
	int		i, j;
	int		yofs=0;
	int		time_diff;
	char	*selectheader[] =
		{ // MH: modified for shorter planting/defusing duration
			"Bomb Activation Status",
			"========================",
			"[                     ]",
			"[***                  ]",
			"[******               ]",
			"[*********            ]",
			"[************         ]",
			"[***************      ]",
			"[******************   ]",
			"[*********************]",
			"Bomb Defusing Status",
			NULL
		};

	string[0] = 0;
	stringlength = 0;

	// MH: show planting/defusing progress of chase target
	if (!ent->playing_ingame)
	{
		if (!ent->client->chase_target || ent->client->chase_target->client->showscores != SCORE_BOMB)
		{
			ent->client->showscores = NO_SCOREBOARD;
			NoScoreboardMessage(ent);
			return;
		}
		ScoreboardFooter(string, ent);
		stringlength = strlen(string);
		ent = ent->client->chase_target;
	}

	time_diff = (level.framenum - ent->activate_bomb_frame);
	if (time_diff < 0)
		time_diff = 0;

	// print 'bomb defusing / activation' string
	if(ent->client->pers.team == 1)
		i = 10; // MH:
	else if(ent->client->pers.team == 2)
		i = 0;	

	Com_sprintf (entry, sizeof(entry),
		"xm %i yv %i dmstr 999 \"%s\" ",
		-5*strlen(selectheader[i]), yofs + (int)(-60.0+-3.5*14), selectheader[i] );

	j = strlen(entry);
	strcpy (string + stringlength, entry);
	stringlength += j;

	yofs += 20;

	// print separator
	i = 1;

	Com_sprintf (entry, sizeof(entry),
		"xm %i yv %i dmstr 999 \"%s\" ",
		-5*strlen(selectheader[i]), yofs + (int)(-60.0+-3.5*14), selectheader[i] );

	j = strlen(entry);
	strcpy (string + stringlength, entry);
	stringlength += j;

	yofs += 20;

	// MH: tweaked for 4s planting and 7s defusing
	if (ent->client->pers.team == 1)
		i = 2 + (time_diff + 5) / 10;
	else
		i = 2 + time_diff / 5;
	if (i < 2)
		i = 2;
	if (i > 9)
		i = 9;

	Com_sprintf (entry, sizeof(entry),
		"xm %i yv %i dmstr 944 \"%s\" ",
		-5*strlen(selectheader[i]), yofs + (int)(-60.0+-3.5*14), selectheader[i] );

	j = strlen(entry);
	strcpy (string + stringlength, entry);
	stringlength += j;

	gi.WriteByte (svc_layout);
	gi.WriteString (string);

}
//===================================================================
//===================================================================
//===================================================================

//===================================================================
//===================================================================
//===================================================================
//snap, here is the start of papa's scoreboards

// MH: copied from MM2 and modified for Crsah
void SpectatorScoreboardMessage (edict_t *ent)
{
	char	entry[1024];
	char	string[1400];
	int		stringlength;
	int		i, j, k;
	edict_t	*player;
	char	*tag;

	string[0] = 0;
	stringlength = 0;

	Com_sprintf (entry, sizeof(entry),
		"xm %i yv %i dmstr 888 \"Spectators\" ",
		-5*10, -60-49);
	j = strlen(entry);
	strcpy (string + stringlength, entry);
	stringlength += j;

	Com_sprintf (entry, sizeof(entry),
		"xm %i yv %i dmstr 663 \"NAME          ping\" ",
		-5*18, -60-21);
	j = strlen(entry);
	strcpy (string + stringlength, entry);
	stringlength += j;

	for (k=i=0 ; i<maxclients->value ; i++)
	{
		player = g_edicts + 1 + i;
		if (!player->inuse || player->client->pers.team)
			continue;

		if (curtime - player->client->pers.lastpacket >= 5000)
			tag = "666";
		else if (player->client->pers.rconx[0])
			tag = "096";
		else if (player->client->pers.admin > NOT_ADMIN)
			tag = "779";
		else if (player == ent)
			tag = "990";
		else
			tag = "999";	// fullbright

		Com_sprintf (entry, sizeof(entry), "yv %i dmstr %s \"%-13s %4i\" ",
			-60+k*20, tag, player->client->pers.netname, player->client->ping);
		j = strlen(entry);
		if (stringlength + j >= 1024)
			break;
		strcpy (string + stringlength, entry);
		stringlength += j;
		k++;
	}

	if (k)
		k++;

	for (i=0 ; i<maxclients->value ; i++)
	{
		player = g_edicts + 1 + i;
		if (player->inuse || !player->client || !player->client->pers.connected || !(kpded2 || curtime - player->client->pers.lastpacket < 120000))
			continue;

		tag = "666";

		Com_sprintf (entry, sizeof(entry), "yv %i dmstr %s \"%-13s CNCT\" ",
			-60+k*20, tag, player->client->pers.netname);
		j = strlen(entry);
		if (stringlength + j >= 1024)
			break;
		strcpy (string + stringlength, entry);
		stringlength += j;
		k++;
	}

	ScoreboardFooter(string, ent);

	gi.WriteByte (svc_layout);
	gi.WriteString (string);
}


//===================================================================
//===================================================================
//===================================================================

// snap, here is the old scoreboard
/*
void GrabDaLootScoreboardMessage (edict_t *ent, edict_t *killer)
{
	char	entry[1024];
	char	string[1400];
	int		stringlength;
	int		i, j, k;
	int		sorted[MAX_CLIENTS];
	int		sortedscores[MAX_CLIENTS];
	int		score, total, real_total;
//	int		picnum;
	int		x, y;
	gclient_t	*cl;
	edict_t		*cl_ent;
	char	*tag;
	int		team;
	char *header;
	char	*headerb = "Thug         ping hits depst";// score";
	char	*headerd = "NAME         ping hits deaths";// score";
	char	nfill[64];
	int		yofs=0;
	int		teamcount[3];

	char	*selectheader[] =
		{
			"You are watching CRASH",
			"Press 1 or 2 to join a team!",
			"The teams are:",
			NULL
		};

	header=teamplay->value==4?headerd:headerb;

//			"%12s - 1 (%i players)"\n%12s - 2\n\n--------------------------------------------------------\n", team_names[1], team_names[2]


	x = (-1*strlen(header) - 2) * 10;	// 10 pixels per char

	string[0] = 0;
	stringlength = 0;

	


	SHOWCHASENAME

	if (!ent->client->showscores)
		goto skipscores;
		
	if (!ent->client->pers.team)
	{
		// count players per team
		memset( teamcount, 0, sizeof(int) * 3 );

		for (team=1; team<=2; team++)
		{
			for (i=0 ; i<game.maxclients ; i++)
			{
				cl_ent = g_edicts + 1 + i;
				if (!cl_ent->inuse)
					continue;

				if (game.clients[i].pers.team != team)
					continue;

				teamcount[team]++;
			}
		}

		// print the team selection header
		for (i=0; selectheader[i]; i++)
		{
			Com_sprintf (entry, sizeof(entry),
				"xm %i yv %i dmstr 677 \"%s\" ",
				-5*strlen(selectheader[i]), yofs + (int)(-60.0+-3.5*14), selectheader[i] );

			j = strlen(entry);
			strcpy (string + stringlength, entry);
			stringlength += j;

			yofs += 30;
		}

		// show team counts
		for (team=1; team<=2; team++)
		{
			strcpy( nfill, team_names[team] );
			if (strlen(nfill) > 14)
				nfill[14] = '\0';

			if (strlen(team_names[team]) < 14)
			{
				for (k=0; k<14-strlen(team_names[team]); k++)
					strcat( nfill, " " );
			}

			Com_sprintf (entry, sizeof(entry),
				"xm %i yv %i dmstr 677 \"%i - %s (%i plyrs)\" ",
				-15*10, yofs + (int)(-60.0+-3.5*14), team, nfill, teamcount[team] );

			j = strlen(entry);
			strcpy (string + stringlength, entry);
			stringlength += j;

			yofs += 20;
		}

		yofs += 15;

		CHASEMESSAGE

	}

	for (team=1; team<=2; team++)
	{

		// Team header, snap changed colors
		if(team == 1)
		{
			Com_sprintf (entry, sizeof(entry),
				"xm %i yv %i tscore %i xm %i dmstr 888 \"%s\" teampic %i ",
				x+14*10, yofs + (int)(-60.0+-3.5*14), team, x, team_names[team], team );
		}
		else
		{
			Com_sprintf (entry, sizeof(entry),
				"xm %i yv %i tscore %i xm %i dmstr 558 \"%s\" teampic %i ",
				x+14*10, yofs + (int)(-60.0+-3.5*14), team, x, team_names[team], team );
		}
		j = strlen(entry);
		strcpy (string + stringlength, entry);
		stringlength += j;

		// sort the clients by score
		total = 0;
		for (i=0 ; i<game.maxclients ; i++)
		{
			cl_ent = g_edicts + 1 + i;
			if (!cl_ent->inuse)
				continue;

			if (game.clients[i].pers.team != team)
				continue;

//			score = (int)(1.0*game.clients[i].resp.score + (0.3*game.clients[i].resp.deposited));
//			score = game.clients[i].resp.deposited + game.clients[i].resp.score;	// so it works in games without cash
			if (teamplay->value==4) 
				score = (game.clients[i].resp.score<<8)-game.clients[i].resp.deposited;
			else
				score = (game.clients[i].resp.deposited<<4)+game.clients[i].resp.score;

			for (j=0 ; j<total ; j++)
			{
				if (score > sortedscores[j])
					break;
			}
			for (k=total ; k>j ; k--)
			{
				sorted[k] = sorted[k-1];
				sortedscores[k] = sortedscores[k-1];
			}
			sorted[j] = i;
			sortedscores[j] = score;
			total++;
		}

		real_total = total;

		// header
//#if ENABLE_INDEX_NAMES
		if (ent->client->pers.version >= 114)
		{

			// add the clients in sorted order
			if (ent->client->pers.team)
			{
				if (total > 10)
					total = 10;
			}
			else	// don't show as much, less space remaining
			{
				if (total > 7)
					total = 7;
			}

		}
//#else
		else
		{

			if (ent->client->pers.team)
			{
				if (total > 5)
					total = 5;
			}
			else	// don't show as much, less space remaining
			{
				if (total > 3)
					total = 3;
			}

		}
//#endif

		Com_sprintf (entry, sizeof(entry),
			"yv %i dmstr 888 \"%s\" ",
			yofs + (int)(-60.0+-1.5*14), header );

		j = strlen(entry);
		strcpy (string + stringlength, entry);
		stringlength += j;

		for (i=0 ; i<total ; i++)
		{
			cl = &game.clients[sorted[i]];
			cl_ent = g_edicts + 1 + sorted[i];

	//		picnum = gi.imageindex ("i_fixme");
			y = 32 + 32 * i;

			if (i < 2)
				y -= 16;

			if (cl_ent == ent)
				tag = "990";
			else if (cl_ent->client->pers.playing_ingame == FALSE)
				tag = "955";
			else if (cl_ent->crashType == CRASH_VIP)
				tag = "559";
			else
				tag = "999";
//#if ENABLE_INDEX_NAMES
			if (ent->client->pers.version >= 114)
			{
				Com_sprintf (entry, sizeof(entry),
					"yv %i ds %s %i %i %i %i ",// %5i\" ",					// ~28 chars
					yofs + -60+i*16, tag, sorted[i], cl->ping, cl->resp.score, cl->resp.deposited );

			}
//#else
			else
			{

				strcpy( nfill, cl->pers.netname );
				if (strlen(nfill) > 12)
					nfill[12] = '\0';

				if (strlen(cl->pers.netname) < 12)
				{
					for (k=0; k<12-strlen(cl->pers.netname); k++)
						strcat( nfill, " " );
				}

				Com_sprintf (entry, sizeof(entry),
					"yv %i dmstr %s \"%s %4i %4i %5i \" ",// %5i\" ",		// 48 chars
					yofs + -60+i*16, tag, nfill, cl->ping, cl->resp.score, cl->resp.deposited);

			}

//#endif

			j = strlen(entry);
			if (stringlength + j > 1024)
				break;
			strcpy (string + stringlength, entry);
			stringlength += j;
		}

		if (real_total > total)
		{	// show the nuber of undisplayed players

			Com_sprintf (entry, sizeof(entry),
				"yv %i dmstr 777 \"(%i players)\" ",
				yofs + -60+i*16 + 6, real_total );

			j = strlen(entry);
			if (stringlength + j > 1024)
				break;
			strcpy (string + stringlength, entry);
			stringlength += j;
		}

		x = -8;
	}

skipscores:
	
	// TODO: add the spectators at the bottom

	gi.WriteByte (svc_layout);
	gi.WriteString (string);
}
*/

// MH: map voting screen (KPX: MonkeyMod 2.0 4x2 map thumbnail grid on screens >= 1152px wide)
void VoteMapScoreboardMessage(edict_t *ent)
{
	char	entry[1024];
	char	string[1400];
	int		max_layout = 1020;
	int		stringlength;
	int		i, j, w;
	int		yofs;
	int		count[9];
	int		screenw;
	edict_t *player;

	string[0] = 0;
	stringlength = 0;
	screenw = ent->client->pers.screenwidth ? ent->client->pers.screenwidth : 1280;
	yofs = -60 - 49;
	if (screenw >= 1152)
		yofs -= 40;

	Com_sprintf(entry, sizeof(entry),
		"xm -195 yv %i dmstr 863 \"Vote for next map (keys 1-8 or [ and ])\" ",
		yofs);
	j = (int)strlen(entry);
	strcpy(string + stringlength, entry);
	stringlength += j;

	memset(&count, 0, sizeof(count));
	for_each_player(player, i)
	{
		if (JB_IsBot(player))
			continue;
		count[player->client->mapvote]++;
	}

	// MonkeyMod 2.0 4x2 map thumbnail grid on screens >= 1152px wide
	if (screenw >= 1152)
	{
		yofs += 35;

		w = (screenw - 200) / 4;
		if (w > 270)
			w = 270;

		for (i = 0; i < 8; i++)
		{
			int n = (i & 1 ? 5 : 1) + i / 2;
			int rowy = yofs + (i & 1 ? 185 : 0);
			const char *picname;

			if (n > num_vote_set)
				continue;
			if (!(i & 1))
			{
				Com_sprintf(entry, sizeof(entry), "xm %i ", ((i / 2) - 2) * w + (w - 192) / 2);
				j = (int)strlen(entry);
				if (stringlength + j < max_layout)
				{
					strcpy(string + stringlength, entry);
					stringlength += j;
				}
			}

			picname = vote_nopic[n] ? vote_nopic_name : maplist[vote_set[n]];
			if (vote_winner && n != vote_winner)
			{
				const char *col = (ent->client->mapvote == n ? "770" : "777");
				if (count[n])
					Com_sprintf(entry, sizeof(entry), "yv %i dmstr %s \"%d. %s\" yv %i dmstr %s \"%d %s\" ",
						rowy, col, n, maplist[vote_set[n]],
						rowy + 19, col, count[n], count[n] == 1 ? "vote" : "votes");
				else
					Com_sprintf(entry, sizeof(entry), "yv %i dmstr %s \"%d. %s\" ",
						rowy, col, n, maplist[vote_set[n]]);
			}
			else
			{
				const char *col = (ent->client->mapvote == n ? "990" : "999");
				if (count[n] && picname[0])
					Com_sprintf(entry, sizeof(entry), "yv %i dmstr %s \"%d. %s\" yv %i dmstr %s \"%d %s\" yv %i picn %s ",
						rowy, col, n, maplist[vote_set[n]],
						rowy + 19, col, count[n], count[n] == 1 ? "vote" : "votes",
						rowy + 39, picname);
				else if (count[n])
					Com_sprintf(entry, sizeof(entry), "yv %i dmstr %s \"%d. %s\" yv %i dmstr %s \"%d %s\" ",
						rowy, col, n, maplist[vote_set[n]],
						rowy + 19, col, count[n], count[n] == 1 ? "vote" : "votes");
				else if (picname[0])
					Com_sprintf(entry, sizeof(entry), "yv %i dmstr %s \"%d. %s\" yv %i picn %s ",
						rowy, col, n, maplist[vote_set[n]],
						rowy + 39, picname);
				else
					Com_sprintf(entry, sizeof(entry), "yv %i dmstr %s \"%d. %s\" ",
						rowy, col, n, maplist[vote_set[n]]);
			}
			j = (int)strlen(entry);
			if (stringlength + j < max_layout)
			{
				strcpy(string + stringlength, entry);
				stringlength += j;
			}
		}

		if (count[0])
		{
			if (ent->client->mapvote)
				Com_sprintf(entry, sizeof(entry), "xm %i yv %i dmstr 777 \"%d players have not voted\" ",
					-5 * 24, yofs + 370, count[0]);
			else
				Com_sprintf(entry, sizeof(entry), "xm %i yv %i dmstr 990 \"You have not voted\" ",
					-5 * 18, yofs + 370);
			j = (int)strlen(entry);
			if (stringlength + j < max_layout)
			{
				strcpy(string + stringlength, entry);
				stringlength += j;
			}
		}
	}
	else
	{
		yofs += 25;
		// Compact list + selected thumbnail for narrow (<1152px) displays
		if (ent->client->mapvote == 0)
			Com_sprintf(entry, sizeof(entry), "xm -260 yv %i dmstr %s \"--> %d not voted\" ",
				yofs, vote_winner ? "770" : "990", count[0]);
		else
			Com_sprintf(entry, sizeof(entry), "xm -260 yv %i dmstr 777 \"    %d not voted\" ",
				yofs, count[0]);
		j = (int)strlen(entry);
		if (stringlength + j < max_layout)
		{
			strcpy(string + stringlength, entry);
			stringlength += j;
		}
		yofs += 24;

		for (i = 1; i <= num_vote_set; i++)
		{
			if (ent->client->mapvote == i)
				Com_sprintf(entry, sizeof(entry), "yv %i dmstr %s \"--> %d: %2d %s - %s\" ",
					yofs, vote_winner && i != vote_winner ? "770" : "990", i, count[i], count[i] == 1 ? "vote " : "votes", maplist[vote_set[i]]);
			else
				Com_sprintf(entry, sizeof(entry), "yv %i dmstr %s \"    %d: %2d %s - %s\" ",
					yofs, vote_winner && i != vote_winner ? "777" : "999", i, count[i], count[i] == 1 ? "vote " : "votes", maplist[vote_set[i]]);
			j = (int)strlen(entry);
			if (stringlength + j < max_layout)
			{
				strcpy(string + stringlength, entry);
				stringlength += j;
			}
			yofs += 19;
		}

		// if client has voted for a map, print this map's levelshot
		if (ent->client->mapvote > 0 && !vote_nopic[ent->client->mapvote])
		{
			yofs += 10;
			Com_sprintf(entry, sizeof(entry),
				"xm %i yv %i picn %s ",
				-5 * 20, yofs, maplist[vote_set[ent->client->mapvote]]);
			j = (int)strlen(entry);
			if (stringlength + j < max_layout)
			{
				strcpy(string + stringlength, entry);
				stringlength += j;
			}
		}
	}

	ScoreboardFooter(string, ent);

	gi.WriteByte(svc_layout);
	gi.WriteString(string);
}

// MH: MOTD/intro screen
void MOTDScoreboardMessage (edict_t *ent)
{
	char	entry[1024];
	char	string[KPX_MAX_LAYOUT];
	int		max_layout = KPX_MaxLayout (ent, 1024);
	int		stringlength;
	int		j;
	int		yofs;
	const char	*seperator = "==================================";
	const char	*mtype = (level.crash_gametype == BOMB_MAP) ? "Bomb"
		: ((level.crash_gametype == VIP_MAP) ? "VIP" : "DM");
	char	mode_line[96], lim_line[96];
	int		mt = map_timelimit ? (int)map_timelimit->value : 0;
	int		rt = timelimit ? (int)timelimit->value : 0;
	int		footer_reserve;

	string[0] = 0;
	stringlength = 0;

	Com_sprintf (mode_line, sizeof(mode_line), "%s (%s) by TRAM Design, Monkey Harris, hypov8.", GAMEVERSION, mtype);
	if (mt > 0 && rt > 0)
		Com_sprintf (lim_line, sizeof(lim_line), "Map limit: %dm  |  Round limit: %dm", mt, rt);
	else if (mt > 0)
		Com_sprintf (lim_line, sizeof(lim_line), "Map limit: %dm  |  Round limit: None", mt);
	else if (rt > 0)
		Com_sprintf (lim_line, sizeof(lim_line), "Map limit: None  |  Round limit: %dm", rt);
	else
		Com_sprintf (lim_line, sizeof(lim_line), "Public mode - please join in.");
	footer_reserve = 68 + (int)strlen (mode_line) + (int)strlen (lim_line);

	yofs = 110 - num_MOTD_lines * 10;
	if (yofs < 0)
		yofs = 0;

	KPX_AppendMotdBrandHeader (ent, string, &stringlength, &yofs);
	KPX_AppendMotdBody (string, &stringlength, max_layout, &yofs, footer_reserve, seperator);

	Com_sprintf (entry, sizeof(entry),
		"xm %i yv %i dmstr 874 \"%s\" xm %i yv %i dmstr 874 \"%s\" ",
		-5 * (int)strlen (mode_line), yofs + -60-49, mode_line,
		-5 * (int)strlen (lim_line), yofs + 20 + -60-49, lim_line);
	j = (int)strlen (entry);
	if (stringlength + j < max_layout)
	{
		strcpy (string + stringlength, entry);
		stringlength += j;
	}
	else
	{
		Com_sprintf (entry, sizeof(entry),
			"xm -160 yv %i cstring \"%s\n%s\" ",
			yofs + -60-49, mode_line, lim_line);
		j = (int)strlen (entry);
		if (stringlength + j < max_layout)
		{
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
	}

	gi.WriteByte (svc_layout);
	gi.WriteString (string);
}

//===================================================================
//===================================================================
//===================================================================

/*
==================
DeathmatchScoreboard

Draw instead of help message.
Note that it isn't that hard to overflow the 1400 byte message limit!
==================
*/

/* =========================================================================
 * Joybots Interactive Admin Menu GUI (SCORE_JB_MENU, static sidecar state)
 * ========================================================================= */
#define JB_MENU_ITEM_COUNT 9
static int jb_menu_cursor[MAX_CLIENTS];

qboolean JB_CanUseAdminMenu (edict_t *ent)
{
	int slot;
	if (!ent || !ent->inuse || !ent->client || JB_IsBot(ent))
		return false;
	if (ent->client->pers.admin > NOT_ADMIN || ent->client->pers.rconx[0])
		return true;
	if (!dedicated || !dedicated->value)
	{
		slot = (int)(ent - g_edicts - 1);
		if (slot == 0)
			return true;
	}
	return false;
}

void JB_MenuOpen (edict_t *ent)
{
	int slot;
	if (!JB_CanUseAdminMenu(ent))
	{
		cprintf(ent, PRINT_HIGH, "You do not have admin permission to open the Joybots menu\n");
		return;
	}
	slot = (int)(ent - g_edicts - 1);
	if (slot >= 0 && slot < MAX_CLIENTS)
		jb_menu_cursor[slot] = 0;
	ent->client->showinventory = false;
	ent->client->showscores = SCORE_JB_MENU;
	ent->client->resp.scoreboard_frame = 0;
}

void JB_MenuClose (edict_t *ent)
{
	if (!ent || !ent->client)
		return;
	if (ent->client->showscores == SCORE_JB_MENU)
	{
		ent->client->showscores = NO_SCOREBOARD;
		ent->client->resp.scoreboard_frame = 0;
	}
}

void JB_MenuSelectDelta (edict_t *ent, int delta)
{
	int slot, cur;
	if (!ent || !ent->client || ent->client->showscores != SCORE_JB_MENU)
		return;
	slot = (int)(ent - g_edicts - 1);
	if (slot < 0 || slot >= MAX_CLIENTS)
		return;
	cur = jb_menu_cursor[slot] + delta;
	while (cur < 0) cur += JB_MENU_ITEM_COUNT;
	cur %= JB_MENU_ITEM_COUNT;
	jb_menu_cursor[slot] = cur;
	ent->client->resp.scoreboard_frame = 0;
}

static void jb_menu_exec_item (edict_t *ent, int idx)
{
	static const float skill_steps[] = { 0.50f, 0.75f, 1.00f, 1.25f, 1.50f, 2.00f };
	static const int target_steps[] = { 0, 4, 6, 8, 10, 12, 14, 16, 20, 24 };
	int mc = maxclients ? (int)maxclients->value : 16;

	if (!JB_CanUseAdminMenu(ent))
	{
		JB_MenuClose(ent);
		return;
	}

	switch (idx)
	{
	case 0:
		if (jb_enable && jb_enable->value > 0)
		{
			gi.cvar_set("jb_enable", "0");
			JB_RemoveAllBots();
			cprintf(ent, PRINT_HIGH, "Joybots: disabled\n");
		}
		else
		{
			gi.cvar_set("jb_enable", "1");
			cprintf(ent, PRINT_HIGH, "Joybots: enabled\n");
		}
		JB_PopSyncBotStateAll();
		break;
	case 1:
		gi.cvar_set("jb_autofill", (jb_autofill && jb_autofill->value > 0) ? "0" : "1");
		JB_PopSyncBotStateAll();
		break;
	case 2:
		{
			float cur = jb_skill ? jb_skill->value : 1.0f;
			int n = (int)(sizeof(skill_steps) / sizeof(skill_steps[0]));
			int k, next_idx = 0;
			char buf[16];
			for (k = 0; k < n; k++)
			{
				if (skill_steps[k] > cur + 0.05f) { next_idx = k; break; }
			}
			Com_sprintf(buf, sizeof(buf), "%.2f", skill_steps[next_idx]);
			gi.cvar_set("jb_skill", buf);
			JB_PopSyncBotStateAll();
		}
		break;
	case 3:
		gi.cvar_set("jb_chat", (jb_chat && jb_chat->value > 0) ? "0" : "1");
		JB_PopSyncBotStateAll();
		break;
	case 4:
		{
			int cur = jb_min_players ? (int)jb_min_players->value : 0;
			int n = (int)(sizeof(target_steps) / sizeof(target_steps[0]));
			int k, next_val = 0;
			char buf[16];
			for (k = 0; k < n; k++)
			{
				if (target_steps[k] > cur && target_steps[k] <= mc) { next_val = target_steps[k]; break; }
			}
			Com_sprintf(buf, sizeof(buf), "%d", next_val);
			gi.cvar_set("jb_min_players", buf);
			gi.cvar_set("jb_max_players", buf);
		}
		break;
	case 5:
		if (!jb_enable || jb_enable->value <= 0)
			gi.cvar_set("jb_enable", "1");
		JB_SpawnBot("random", 0, 1.0f, true);
		break;
	case 6:
		JB_RemoveBalancedBot();
		break;
	case 7:
		JB_RebalanceTeams();
		break;
	case 8:
		JB_MenuClose(ent);
		return;
	}
	ent->client->resp.scoreboard_frame = 0;
}

void JB_MenuActivate (edict_t *ent)
{
	int slot;
	if (!ent || !ent->client || ent->client->showscores != SCORE_JB_MENU)
		return;
	slot = (int)(ent - g_edicts - 1);
	if (slot < 0 || slot >= MAX_CLIENTS)
		return;
	jb_menu_exec_item(ent, jb_menu_cursor[slot]);
}

void JB_MenuUseNumber (edict_t *ent, int num)
{
	int slot;
	if (!ent || !ent->client || ent->client->showscores != SCORE_JB_MENU)
		return;
	if (num < 1 || num > JB_MENU_ITEM_COUNT)
		return;
	slot = (int)(ent - g_edicts - 1);
	if (slot >= 0 && slot < MAX_CLIENTS)
		jb_menu_cursor[slot] = num - 1;
	jb_menu_exec_item(ent, num - 1);
}

void JB_MenuScoreboardMessage (edict_t *ent)
{
	char	entry[256];
	char	string[1400];
	char	rows[JB_MENU_ITEM_COUNT][64];
	char	target_str[32];
	int		max_layout = 1024;
	int		stringlength = 0;
	int		slot, cursor = 0, i, j, yofs;
	int		tdm = 0, t1 = 0, t2 = 0;
	int		min_p = jb_min_players ? (int)jb_min_players->value : 0;
	int		max_p = jb_max_players ? (int)jb_max_players->value : 0;

	if (!JB_CanUseAdminMenu(ent))
	{
		ent->client->showscores = NO_SCOREBOARD;
		gi.WriteByte (svc_layout);
		gi.WriteString ("");
		return;
	}

	slot = (int)(ent - g_edicts - 1);
	if (slot >= 0 && slot < MAX_CLIENTS)
		cursor = jb_menu_cursor[slot];
	if (cursor < 0 || cursor >= JB_MENU_ITEM_COUNT)
		cursor = 0;

	JB_GetEffectiveTargets(&tdm, &t1, &t2);
	if (min_p <= 0 && max_p <= 0)
		Com_sprintf(target_str, sizeof(target_str), "Auto (%dv%d)", t1, t2);
	else
		Com_sprintf(target_str, sizeof(target_str), "%d (%dv%d)", tdm, t1, t2);

	Com_sprintf(rows[0], sizeof(rows[0]), "1. Bots: %s", (jb_enable && jb_enable->value > 0) ? "ON" : "OFF");
	Com_sprintf(rows[1], sizeof(rows[1]), "2. Autofill: %s", (jb_autofill && jb_autofill->value > 0) ? "ON" : "OFF");
	Com_sprintf(rows[2], sizeof(rows[2]), "3. Skill: %.2f", jb_skill ? jb_skill->value : 1.0f);
	Com_sprintf(rows[3], sizeof(rows[3]), "4. Bot Chat: %s", (jb_chat && jb_chat->value > 0) ? "ON" : "OFF");
	Com_sprintf(rows[4], sizeof(rows[4]), "5. Target: %s", target_str);
	Com_sprintf(rows[5], sizeof(rows[5]), "6. Add Bot");
	Com_sprintf(rows[6], sizeof(rows[6]), "7. Remove Bot");
	Com_sprintf(rows[7], sizeof(rows[7]), "8. Rebalance Teams");
	Com_sprintf(rows[8], sizeof(rows[8]), "9. Close Menu");

	string[0] = 0;
	Com_sprintf(entry, sizeof(entry), "xm -190 yv -120 dmstr 863 \"Joybots Crash Menu\" ");
	j = (int)strlen(entry);
	strcpy(string + stringlength, entry);
	stringlength += j;

	Com_sprintf(entry, sizeof(entry), "xm -190 yv -100 dmstr 663 \"Bots:%d (CS:%d CM:%d) Cap:%d\" ",
		JB_CountBots(0), JB_CountBots(1), JB_CountBots(2), (int)(maxclients ? maxclients->value : 0));
	j = (int)strlen(entry);
	if (stringlength + j < max_layout) { strcpy(string + stringlength, entry); stringlength += j; }

	yofs = -76;
	for (i = 0; i < JB_MENU_ITEM_COUNT; i++)
	{
		if (i == cursor)
			Com_sprintf(entry, sizeof(entry), "yv %i dmstr 999 \"> %s\" ", yofs, rows[i]);
		else
			Com_sprintf(entry, sizeof(entry), "yv %i dmstr 777 \"  %s\" ", yofs, rows[i]);
		j = (int)strlen(entry);
		if (stringlength + j < max_layout) { strcpy(string + stringlength, entry); stringlength += j; }
		yofs += 19;
	}

	{
		static const char *hint = "xm -220 yb -40 dmstr 552 \"[1-9 or [ / ] + Enter | 'menu' to close]\" ";
		j = (int)strlen(hint);
		if (stringlength + j < max_layout) { strcpy(string + stringlength, hint); stringlength += j; }
	}

	gi.WriteByte (svc_layout);
	gi.WriteString (string);
}

// Papa - Here is where i determine what scoreboard to display
// snap - changed/added to this
void DeathmatchScoreboard (edict_t *ent)
{
	if (!ent || JB_IsBot(ent))
		return;
	if(ent->client->showscores == SCORE_SCOPE)
		ScopeScore(ent);
	else{
//		killscope(ent); // MH: not needed with disabled scope

		switch(ent->client->showscores){
			// MH: new MOTD/intro screen
			case SCORE_MOTD:
				MOTDScoreboardMessage (ent);
				break;
			// MH: map voting
			case SCORE_MAP_VOTE:
				VoteMapScoreboardMessage(ent);
				break;
			case SPECTATORS:
				SpectatorScoreboardMessage (ent);
				break;
			case SCORE_TEAM1_WIN:
			case SCORE_TEAM2_WIN:
			case SCORE_TIE_WIN:
			case SCORE_R_RESTART:
				GameMSGScoreboardMessage(ent);
				break;
			case SCORE_ROUNDEND:
				GameMSGScoreboardMessage2(ent);
				break;
			case SCORE_RADIO:
				RadioMessage(ent);
				break;
			case SCORE_BOMB:
				BomberScoreboardMessage(ent);
				break;
			case SCORE_JB_MENU:
				JB_MenuScoreboardMessage(ent);
				break;
			// MH: radar is in HUD now (see UpdateRadarHUD)
/*			case SCORE_RADAR:
				RadarScoreboardMessage(ent);
				break;*/
			case SCOREBOARD_1:
				CrashScoreboardMessage (ent, ent->enemy);
				break;
			case SCOREBOARD_2:
				GangScoreboardMessage (ent, ent->enemy);
				break;
			case NO_SCOREBOARD:
/*				if(ent->playing_ingame == TRUE){
					ent->client->showscores = SCORE_RADAR;
					RadarScoreboardMessage(ent);
				}
				else*/
					NoScoreboardMessage(ent);
				break;
			default:
				break;
		}
	}

	gi.unicast (ent, !ent->client->resp.scoreboard_frame); // MH: make reliable if it's a requested (not periodic) update

	// MH: set next refresh
	if (ent->client->showscores == NO_SCOREBOARD && ent->crashType && level.framenum < ent->client->resp.enterframe + 30)
		ent->client->resp.scoreboard_frame = ent->client->resp.enterframe + 30; // remove bomb/vip message after 3s
	else if (ent->client->showscores == NO_SCOREBOARD || ent->client->showscores == SCORE_MOTD)
		ent->client->resp.scoreboard_frame = 0x7fffffff; // don't refresh MOTD
/*	else if (ent->client->showscores == SCORE_RADAR)
		ent->client->resp.scoreboard_frame = level.framenum + 5; // 0.5s for radar*/
	else if (ent->client->showscores == SCORE_BOMB)
		ent->client->resp.scoreboard_frame = level.framenum + 5; // 0.5s for bomb planting/defusing
	else if (ent->client->showscores == SCORE_MAP_VOTE && level.framenum < level.startframe + 300)
		ent->client->resp.scoreboard_frame = (level.framenum + 10 < level.startframe + 300 ? level.framenum + 10 : level.startframe + 300);
	else
		ent->client->resp.scoreboard_frame = level.framenum + 30; // 3s default
}


/*
==================
Cmd_Score_f

Display the scoreboard
==================
*/

// Papa - This is the start of the scoreboard command, this sets the showscores value
  
void Cmd_Score_f (edict_t *ent)
{
	int		i,found;
	edict_t	*dood;

	ent->client->showinventory = false;
	ent->client->showhelp = false;

	if (!deathmatch->value && !coop->value)
		return;

	// dont fook the scope up
	if(ent->client->showscores == SCORE_SCOPE)
		return;

	// snap, for radio hud
	else if (ent->client->showscores == SCORE_RADIO)
		ent->client->showscores = NO_SCOREBOARD;
	else if (ent->client->showscores == SCORE_JB_MENU)
		JB_MenuClose(ent);

	else if (ent->client->showscores == SCOREBOARD_1)
		ent->client->showscores = SCOREBOARD_2;

	else if (ent->client->showscores == SCOREBOARD_2)
	{
		found = false;
		// MH: also check for connecting players, which are included in spectators list
		for (i=0 ; i<maxclients->value ; i++)
		{
			dood = g_edicts + 1 + i;
			if (dood->client && ((dood->inuse && dood->client->pers.team == 0) || (!dood->inuse && dood->client->pers.connected && (kpded2 || curtime - dood->client->pers.lastpacket < 120000))))
				found = true;
		}
		if (found)
			ent->client->showscores = SPECTATORS;
		else
		{
			// MH: always show a scoreboard during intermission
			if (level.intermissiontime)
			{
				if (level.modeset == ENDGAMEVOTE)
					ent->client->showscores = SCORE_MAP_VOTE;
				else
					ent->client->showscores = SCOREBOARD_1;
			}
			else
				ent->client->showscores = NO_SCOREBOARD;
		}
	}		
	else if (ent->client->showscores == SPECTATORS)
	{
		// MH: always show a scoreboard during intermission
		if (level.intermissiontime)
		{
			if (level.modeset == ENDGAMEVOTE)
				ent->client->showscores = SCORE_MAP_VOTE;
			else
				ent->client->showscores = SCOREBOARD_1;
		}
		else
			ent->client->showscores = NO_SCOREBOARD;
	}
	else
		ent->client->showscores = SCOREBOARD_1;

	// MH: skip 2nd scoreboard if it isn't needed (no more than 10 players)
	if (ent->client->showscores == SCOREBOARD_2)
	{
		int count = 0;
		for_each_player(dood,i)
		{
			if (dood->client->pers.team)
				count++;
		}
		if (count <= (ent->client->pers.patched >= 3 ? 14 : 10))
		{
			Cmd_Score_f(ent);
			return;
		}
	}
		
	ent->client->resp.scoreboard_frame = 0; // MH: trigger scoreboard update instead of calling DeathmatchScoreboard
}


/*
==================
HelpComputer

Draw help computer.
==================
*/
void HelpComputer (edict_t *ent, int page)
{
	char	string[1024];
/*	char	*sk;

	if (skill->value == 0)
		sk = "easy";
	else if (skill->value == 1)
		sk = "medium";
	else if (skill->value == 2)
		sk = "hard";
	else
		sk = "hard+";

	// send the layout
	Com_sprintf (string, sizeof(string),
		"xv 33 yv 7 picnote " // background		
		"xv 202 yv 12 string2 \"%s\" "		// skill
		"xv 0 yv 24 cstring2 \"%s\" "		// level name
		"xv 0 yv 54 cstring2 \"%s\" "		// help 1
		"xv 0 yv 110 cstring2 \"%s\" "		// help 2
		"xv 50 yv 164 string2 \" kills     goals    secrets\" "
		"xv 50 yv 172 string2 \"%3i/%3i     %i/%i       %i/%i\" ", 
		sk,
		level.level_name,
		game.helpmessage1,
		game.helpmessage2,
		level.killed_monsters, level.total_monsters, 
		level.found_goals, level.total_goals,
		level.found_secrets, level.total_secrets);*/

	EP_PlayerLog (ent, page);

	level.helpchange = 0;
	
	Com_sprintf (string, sizeof(string),
		"picnote \"%s\" "
		" \"%s\" ",		
		game.helpmessage1,
		game.helpmessage2);

//	Com_sprintf (string, sizeof(string),
//		"xv 32 yv 8 string2 \"Help screen not yet implemented\" "	);

	gi.WriteByte (svc_layout);
	gi.WriteString (string);
	gi.unicast (ent, true);
}

#if 0
/*
==================
HelpComputer

Draw help computer.
==================
*/
void HelpComputer (edict_t *ent)
{
	char	string[1024];
	char	*sk;

	if (skill->value == 0)
		sk = "easy";
	else if (skill->value == 1)
		sk = "medium";
	else if (skill->value == 2)
		sk = "hard";
	else
		sk = "hard+";
/*
	// send the layout
	Com_sprintf (string, sizeof(string),
		"xv 32 yv 8 picn help "			// background
		"xv 202 yv 12 string2 \"%s\" "		// skill
		"xv 0 yv 24 cstring2 \"%s\" "		// level name
		"xv 0 yv 54 cstring2 \"%s\" "		// help 1
		"xv 0 yv 110 cstring2 \"%s\" "		// help 2
		"xv 50 yv 164 string2 \" kills     goals    secrets\" "
		"xv 50 yv 172 string2 \"%3i/%3i     %i/%i       %i/%i\" ", 
		sk,
		level.level_name,
		game.helpmessage1,
		game.helpmessage2,
		level.killed_monsters, level.total_monsters, 
		level.found_goals, level.total_goals,
		level.found_secrets, level.total_secrets);
*/
	Com_sprintf (string, sizeof(string),
		"xv 32 yv 8 string2 \"Help screen not yet implemented\" "	);

	gi.WriteByte (svc_layout);
	gi.WriteString (string);
	gi.unicast (ent, true);
}
#endif

/*
==================
Cmd_Help_f

Display the current help message
==================
*/
void Cmd_Help_f (edict_t *ent, int page)
{
	// this is for backwards compatability
	if (deathmatch->value)
	{
		Cmd_Score_f (ent);
		return;
	}

	ent->client->showinventory = false;
	ent->client->showscores = NO_SCOREBOARD;

	if (ent->client->showhelp && (ent->client->pers.game_helpchanged == game.helpchanged) && !(page))
	{
		ent->client->showhelp = false;
		return;
	}

	ent->client->showhelp = true;
	ent->client->pers.helpchanged = 0;

	HelpComputer (ent, page);
}


//=======================================================================

/*
===============
G_SetStats
===============
*/
void G_SetStats (edict_t *ent)
{
	gitem_t		*item;
	int			index, cells;
	int			power_armor_type;


	// if chasecam, show stats of player we are following
	if (ent->client->chase_target && ent->client->chase_target->client)
	{
		memcpy( ent->client->ps.stats, ent->client->chase_target->client->ps.stats, sizeof( ent->client->ps.stats ) );
		ent->client->ps.stats[STAT_LAYOUTS] = 1; // MH: always showing a scoreboard (should already be set)
		
		// MH: keep own score
		ent->client->ps.stats[STAT_FRAGS] = ent->client->resp.score;
		ent->client->ps.stats[STAT_DEPOSITED] = ent->client->resp.deposited;

		// MH: if the target is planting/defusing, see their progress bar
		if (ent->client->showscores == NO_SCOREBOARD && ent->client->chase_target->client->showscores == SCORE_BOMB)
		{
			ent->client->showscores = SCORE_BOMB;
			ent->client->resp.scoreboard_frame = 0;
		}
		else if (ent->client->showscores == SCORE_BOMB && ent->client->chase_target->client->showscores != SCORE_BOMB)
		{
			ent->client->showscores = NO_SCOREBOARD;
			ent->client->resp.scoreboard_frame = 0;
		}

		return;
	}


	//
	// health
	//
	// JOSEPH 23-MAR-99
	//ent->client->ps.stats[STAT_HEALTH_ICON] = level.pic_health;
	{	
		int     index1, index2, index3;
		
		item = FindItem ("Cash");
		index1 = ITEM_INDEX (item);
		item = FindItem ("Large Cash Bag");
		index2 = ITEM_INDEX (item);
		item = FindItem ("Small Cash Bag");
		index3 = ITEM_INDEX (item);
		
		if (!((ent->client->ps.stats[STAT_PICKUP_STRING] == CS_ITEMS+index1) ||
			  (ent->client->ps.stats[STAT_PICKUP_STRING] == CS_ITEMS+index2) ||
			  (ent->client->ps.stats[STAT_PICKUP_STRING] == CS_ITEMS+index3)))
			ent->client->ps.stats[STAT_CASH_PICKUP] = 0;

		// JOSEPH 1-APR-99-B
		item = FindItem ("Helmet Armor");
		ent->client->ps.stats[STAT_ARMOR1] = ent->client->pers.inventory[ITEM_INDEX(item)];
		item = FindItem ("Jacket Armor");
		ent->client->ps.stats[STAT_ARMOR2] = ent->client->pers.inventory[ITEM_INDEX(item)];
		item = FindItem ("Legs Armor");
		ent->client->ps.stats[STAT_ARMOR3] = ent->client->pers.inventory[ITEM_INDEX(item)];
		item = FindItem ("Helmet Armor Heavy");
		if (ent->client->pers.inventory[ITEM_INDEX(item)])
			ent->client->ps.stats[STAT_ARMOR1] = ent->client->pers.inventory[ITEM_INDEX(item)] + 1024;
		item = FindItem ("Jacket Armor heavy");
		if (ent->client->pers.inventory[ITEM_INDEX(item)])
			ent->client->ps.stats[STAT_ARMOR2] = ent->client->pers.inventory[ITEM_INDEX(item)] + 1024;
		item = FindItem ("Legs Armor Heavy");
		if (ent->client->pers.inventory[ITEM_INDEX(item)])
			ent->client->ps.stats[STAT_ARMOR3] = ent->client->pers.inventory[ITEM_INDEX(item)] + 1024;
		// END JOSEPH		
	}
	// END JOSEPH

	ent->client->ps.stats[STAT_HEALTH] = ent->health;

	//
	// ammo
	//
	
	// JOSEPH 28-APR-99
	if (!level.bar_lvl)
	{
	if (!ent->client->ammo_index /* || !ent->client->pers.inventory[ent->client->ammo_index] */)
	{
		ent->client->ps.stats[STAT_AMMO_ICON] = 0;
		ent->client->ps.stats[STAT_AMMO] = 0;
	}
	else
	{
		item = &itemlist[ent->client->ammo_index];
		ent->client->ps.stats[STAT_AMMO_ICON] = gi.imageindex (item->icon);
		ent->client->ps.stats[STAT_AMMO] = ent->client->pers.inventory[ent->client->ammo_index];
	}

	// RAFAEL 01-11-99
	// JOSEPH 9-MAR-99
	if (ent->client->ammo_index)
	{
		item = &itemlist[ent->client->ammo_index];
	}
	else
	{
		item = NULL;
	}

	if ((item) && (item->pickup_name) && (/*(!strcmp(item->pickup_name, "Rockets")) ||*/ ((!strcmp(item->pickup_name, "Gas")))))
	{
		ent->client->ps.stats[STAT_CLIP] = -1;
	}
	else
	{
		// ent->client->ps.stats[STAT_CLIP_ICON] = gi.imageindex (clipname);
		ent->client->ps.stats[STAT_CLIP] = ent->client->pers.weapon_clip[ent->client->clip_index];
	}
	}
	else
	{
		ent->client->ps.stats[STAT_AMMO_ICON] = 0;
		ent->client->ps.stats[STAT_AMMO] = 0;
		ent->client->ps.stats[STAT_CLIP] = -1;
	}
	// END JOSEPH
	
	//
	// money
	//

	// Ridah, 26-may-99, show frag count
	if (deathmatch->value && teamplay->value!=1)
		ent->client->ps.stats[STAT_CASH] = ent->client->resp.score;
	else	// show cash
		ent->client->ps.stats[STAT_CASH] = ent->client->pers.currentcash;

	if (level.pawn_time)
		ent->client->ps.stats[STAT_FORCE_HUD] = 1;
	else
		ent->client->ps.stats[STAT_FORCE_HUD] = 0;
	// END JOSEPH

	// JOSEPH 4-MAR-99
	if ((level.cut_scene_time) || (level.fadeendtime > level.time))
		ent->client->ps.stats[STAT_HIDE_HUD] = 1;
	else
		ent->client->ps.stats[STAT_HIDE_HUD] = 0;
	// END JOSEPH    

	if ((level.cut_scene_time || level.cut_scene_end_count) && level.cut_scene_camera_switch)
		ent->client->ps.stats[STAT_SWITCH_CAMERA] = 1;
	else
		ent->client->ps.stats[STAT_SWITCH_CAMERA] = 0;
	// END JOSEPH    
	
	// JOSEPH 2-FEB-99
	if (level.time > ent->client->hud_enemy_talk_time)
	{
		ent->client->ps.stats[STAT_HUD_ENEMY_TALK] = 0;
	}
	else if ((ent->client->hud_enemy_talk_time - level.time) > 1.0)
	{
		ent->client->ps.stats[STAT_HUD_ENEMY_TALK_TIME] = 255;		
	}
	else
	{
		ent->client->ps.stats[STAT_HUD_ENEMY_TALK_TIME] =
			(short)((255.0/1.0)*(ent->client->hud_enemy_talk_time - level.time));
		if (ent->client->ps.stats[STAT_HUD_ENEMY_TALK_TIME] < 0)
			ent->client->ps.stats[STAT_HUD_ENEMY_TALK_TIME] = 0;
	}
	
	if (level.time > ent->client->hud_self_talk_time)
	{
		ent->client->ps.stats[STAT_HUD_SELF_TALK] = 0;
	}
	else if ((ent->client->hud_self_talk_time - level.time) > 1.0)
	{
		ent->client->ps.stats[STAT_HUD_SELF_TALK_TIME] = 255;		
	}
	else
	{
		ent->client->ps.stats[STAT_HUD_SELF_TALK_TIME] =
			(short)((255.0/1.0)*(ent->client->hud_self_talk_time - level.time));
		if (ent->client->ps.stats[STAT_HUD_SELF_TALK_TIME] < 0)
			ent->client->ps.stats[STAT_HUD_SELF_TALK_TIME] = 0;
	}
	// END JOSEPH	

	// JOSEPH 16-FEB-99
	{
		cast_memory_t *mem;
		int firsthire = 0;
		int i;
		edict_t *theent;

		ent->client->ps.stats[STAT_HUD_HIRE1] = 0;
		ent->client->ps.stats[STAT_HUD_HIRE2] = 0;

		theent = &g_edicts[0];
		for (i=0 ; i<globals.num_edicts ; i++, theent++)
		{
			if (!theent->inuse)
				continue;

			if ((theent->leader) && (theent->leader == ent))
			{
				mem = level.global_cast_memory[theent->character_index][ent->character_index];

				if (!mem)
					continue;

				if (mem->flags & MEMORY_HIRED)
				{   
					if (!firsthire)
					{
						if (theent->health > 0)
						{
							// JOSEPH 28-APR-99
							ent->client->ps.stats[STAT_HUD_HIRE1] = (int)((100.0/(float)theent->max_health)*((float)theent->health));
							// END JOSEPH
							
							if ((theent->enemy) && (theent->enemy->health > 0))
							{
								ent->client->ps.stats[STAT_HUD_HIRE1_CMD] = 3;
							}
							else if (theent->cast_info.aiflags & AI_MOVEOUT || theent->cast_info.aiflags & AI_DOKEY)
							{
								ent->client->ps.stats[STAT_HUD_HIRE1_CMD] = 1;
							}
							else if (theent->cast_info.aiflags & AI_HOLD_POSITION)
							{
								ent->client->ps.stats[STAT_HUD_HIRE1_CMD] = 2;
							}
							else
							{
								ent->client->ps.stats[STAT_HUD_HIRE1_CMD] = 0;
							}
								
							firsthire = 1;
						}
					}
					else
					{
						if (theent->health > 0)
						{
							// JOSEPH 28-APR-99
							ent->client->ps.stats[STAT_HUD_HIRE2] = (int)((100.0/(float)theent->max_health)*((float)theent->health));
							// END JOSEPH
						
							if ((theent->enemy) && (theent->enemy->health > 0))
							{
								ent->client->ps.stats[STAT_HUD_HIRE1_CMD] = 3;
							}
							else if (theent->cast_info.aiflags & AI_MOVEOUT || theent->cast_info.aiflags & AI_DOKEY)
							{
								ent->client->ps.stats[STAT_HUD_HIRE2_CMD] = 1;
							}
							else if (theent->cast_info.aiflags & AI_HOLD_POSITION)
							{
								ent->client->ps.stats[STAT_HUD_HIRE2_CMD] = 2;
							}
							else
							{
								ent->client->ps.stats[STAT_HUD_HIRE2_CMD] = 0;
							}						
						}
						break;
					}
				}
			}
		}
	}
	// END JOSEPH

	// JOSEPH 4-FEB-99-C
	ent->client->ps.stats[STAT_HUD_INV] = 0;

	if (ent->client->pers.inventory[ITEM_INDEX(FindItem ("Battery"))])
		ent->client->ps.stats[STAT_HUD_INV] |= 1;

	if (ent->client->pers.inventory[ITEM_INDEX(FindItem ("Coil"))])
		ent->client->ps.stats[STAT_HUD_INV] |= 2;

	// JOSEPH 17-MAR-99
	if (ent->client->pers.inventory[ITEM_INDEX(FindItem ("Watch"))])
		ent->client->ps.stats[STAT_HUD_INV] |= 4;
	// END JOSEPH

	if (ent->client->pers.inventory[ITEM_INDEX(FindItem ("Safe docs"))])
		ent->client->ps.stats[STAT_HUD_INV] |= 8;

	if (ent->client->pers.inventory[ITEM_INDEX(FindItem ("Fuse"))])
		ent->client->ps.stats[STAT_HUD_INV] |= 16;
	
	if (ent->client->pers.inventory[ITEM_INDEX(FindItem ("Valve"))])
		ent->client->ps.stats[STAT_HUD_INV] |= 32;
	// END JOSEPH

	// JOSEPH 10-JUN-99
	if (ent->client->pers.inventory[ITEM_INDEX(FindItem ("Lizzy Head"))])
		ent->client->ps.stats[STAT_HUD_INV] |= 64;
	
	if (ent->client->pers.inventory[ITEM_INDEX(FindItem ("Whiskey"))])
		ent->client->ps.stats[STAT_HUD_INV] |= 128;

	if (ent->client->pers.inventory[ITEM_INDEX(FindItem ("Oil Can"))])
		ent->client->ps.stats[STAT_HUD_INV] |= 256;	

	if (ent->client->pers.inventory[ITEM_INDEX(FindItem ("Ticket"))])
		ent->client->ps.stats[STAT_HUD_INV] |= 512;		
	// END JOSEPH

	//
	// armor
	//
	power_armor_type = PowerArmorType (ent);
	if (power_armor_type)
	{
		cells = ent->client->pers.inventory[ITEM_INDEX(FindItem ("Gas"))];
		if (cells == 0)
		{	// ran out of cells for power armor
			ent->flags &= ~FL_POWER_ARMOR;
			gi.sound(ent, CHAN_ITEM, gi.soundindex("misc/power2.wav"), 1, ATTN_NORM, 0);
			power_armor_type = 0;;
		}
	}

	index = ArmorIndex (ent);
	
	// JOSEPH 1-APR-99
	/*if (power_armor_type && (!index || (level.framenum & 8) ) )
	{	// flash between power armor and other armor icon
		ent->client->ps.stats[STAT_ARMOR_ICON] = gi.imageindex ("i_powershield");
		ent->client->ps.stats[STAT_ARMOR] = cells;
	}
	else if (index)
	{
		item = GetItemByIndex (index);
		ent->client->ps.stats[STAT_ARMOR_ICON] = gi.imageindex (item->icon);
		ent->client->ps.stats[STAT_ARMOR] = ent->client->pers.inventory[index];
	}
	else
	{
		// ent->client->ps.stats[STAT_ARMOR_ICON] = 0;
		ent->client->ps.stats[STAT_ARMOR] = 0;
	}*/
	// END JOSEPH

	//
	// pickup message
	//
	// JOSEPH 25-JAN-99
	if (level.time > ent->client->pickup_msg_time)
	{
		ent->client->ps.stats[STAT_PICKUP_ICON] = 0;
		ent->client->ps.stats[STAT_PICKUP_STRING] = 0;
		ent->client->ps.stats[STAT_PICKUP_COUNT] = 0;	
	}
	else if ((ent->client->pickup_msg_time - level.time) > 1.5)
	{
		ent->client->ps.stats[STAT_PICKUP_COUNT] = 255;		
	}
	else
	{
		ent->client->ps.stats[STAT_PICKUP_COUNT] =
			(short)((255.0/1.5)*(ent->client->pickup_msg_time - level.time));
		if (ent->client->ps.stats[STAT_PICKUP_COUNT] < 0)
			ent->client->ps.stats[STAT_PICKUP_COUNT] = 0;
	}
	// END JOSEPH

	//
	// timers
	//
	// JOSEPH 12-MAY-99-B
	/*
	if (ent->client->quad_framenum > level.framenum)
	{
		ent->client->ps.stats[STAT_TIMER_ICON] = gi.imageindex ("p_quad");
		ent->client->ps.stats[STAT_TIMER] = (ent->client->quad_framenum - level.framenum)/10;
	}
	// RAFAEL
	else if (ent->client->quadfire_framenum > level.framenum)
	{
		// note to self
		// need to change imageindex
		ent->client->ps.stats[STAT_TIMER_ICON] = gi.imageindex ("p_quadfire");
		ent->client->ps.stats[STAT_TIMER] = (ent->client->quadfire_framenum - level.framenum)/10;
	}
	else if (ent->client->invincible_framenum > level.framenum)
	{
		ent->client->ps.stats[STAT_TIMER_ICON] = gi.imageindex ("p_invulnerability");
		ent->client->ps.stats[STAT_TIMER] = (ent->client->invincible_framenum - level.framenum)/10;
	}
	else if (ent->client->enviro_framenum > level.framenum)
	{
		ent->client->ps.stats[STAT_TIMER_ICON] = gi.imageindex ("p_envirosuit");
		ent->client->ps.stats[STAT_TIMER] = (ent->client->enviro_framenum - level.framenum)/10;
	}
	else if (ent->client->breather_framenum > level.framenum)
	{
		ent->client->ps.stats[STAT_TIMER_ICON] = gi.imageindex ("p_rebreather");
		ent->client->ps.stats[STAT_TIMER] = (ent->client->breather_framenum - level.framenum)/10;
	}
	else
	{
		ent->client->ps.stats[STAT_TIMER_ICON] = 0;
		ent->client->ps.stats[STAT_TIMER] = 0;
	}	
	*/

// Papa - Here is the Timer for the hud
// snap, changed this alot
// using stat_bagcash for time display now.

/*	if (level.modeset == PUBLICROUNDSETUP && level.roundnum == 1)
		ent->client->ps.stats[STAT_BAGCASH] =	((300 - (level.framenum - level.startframe)) / 10);
*/
	if ((int)timelimit->value)
	{
/*		if (level.modeset == FREEFORALL)
			ent->client->ps.stats[STAT_TIMER] = ((350 -  level.framenum ) / 10);

		else if (level.modeset == FINALCOUNT)
			ent->client->ps.stats[STAT_TIMER] =	((200 - (level.framenum - level.startframe)) / 10);

*/
		if (/*(level.modeset == PRE_MATCH) ||*/ (level.modeset == MATCH)) // MH: removed from pre-match mode
			if (level.framenum > (level.startframe + (((int)timelimit->value  * 600) - 605)))  
				ent->client->ps.stats[STAT_BAGCASH] = ((((int)timelimit->value * 600) + level.startframe - level.framenum ) / 10);
			else
				ent->client->ps.stats[STAT_BAGCASH] = ((((int)timelimit->value * 600) + level.startframe - level.framenum ) / 600);
		else 
			ent->client->ps.stats[STAT_BAGCASH] = 0;

	}
	else
		ent->client->ps.stats[STAT_BAGCASH] = 0; // MH: corrected STAT_TIMER to STAT_BAGCASH

	if (ent->client->ps.stats[STAT_BAGCASH] < 0 )
		ent->client->ps.stats[STAT_BAGCASH] = 0;

	// SnaP, here is the HUD display for the round info
/*	if(roundlimit)
	{
	   ent->client->ps.stats[STAT_ROUNDLIM] = roundlimit;
	   ent->client->ps.stats[STAT_ROUND] = level.roundnum;

	   if(ent->client->ps.stats[STAT_ROUND] > roundlimit)
		   ent->client->ps.stats[STAT_ROUND] = roundlimit;
	}
	else
	{*/
/*	   ent->client->ps.stats[STAT_ROUNDLIM] = 0;
	   ent->client->ps.stats[STAT_ROUND] = 0;*/
//	}

	// MH: show map timer in HUD (0.6d: countdown during ENDGAME/vote)
	if (level.modeset >= ENDGAME)
	{
		int diff = (int)(LEVELEND_TIMEOUT - (level.time - level.intermissiontime));
		ent->client->ps.stats[STAT_TIMER] = diff;
	}
	else if (level.map_startframe)
	{
		if (level.framenum > (level.map_startframe + (((int)map_timelimit->value  * 600) - 605)))  
			ent->client->ps.stats[STAT_TIMER] = ((((int)map_timelimit->value * 600) + level.map_startframe - level.framenum ) / 10);
		else
			ent->client->ps.stats[STAT_TIMER] = ((((int)map_timelimit->value * 600) + level.map_startframe - level.framenum ) / 600);
	}
	else 
		ent->client->ps.stats[STAT_TIMER] = (int)map_timelimit->value;

	if (ent->client->ps.stats[STAT_TIMER] < 0)
		ent->client->ps.stats[STAT_TIMER] = 0;

	// END JOSEPH

	//
	// selected item
	//
	// JOSEPH 1-APR-99
	/*if (ent->client->pers.selected_item == -1)
		ent->client->ps.stats[STAT_SELECTED_ICON] = 0;
	else
		ent->client->ps.stats[STAT_SELECTED_ICON] = gi.imageindex (itemlist[ent->client->pers.selected_item].icon);
	*/
	// END JOSEPH
	ent->client->ps.stats[STAT_SELECTED_ITEM] = ent->client->pers.selected_item;

	//
	// layouts
	//
	ent->client->ps.stats[STAT_LAYOUTS] = 0;

	// changed this for radar, snap
	if (deathmatch->value)
	{
		ent->client->ps.stats[STAT_LAYOUTS] = 1; // MH: always showing a scoreboard
		if (ent->client->showinventory && ent->client->pers.health > 0)
			ent->client->ps.stats[STAT_LAYOUTS] |= 2;
	}
	else
	{
		if (ent->client->showscores || ent->client->showhelp)
			ent->client->ps.stats[STAT_LAYOUTS] |= 1;
		if (ent->client->showinventory && ent->client->pers.health > 0)
			ent->client->ps.stats[STAT_LAYOUTS] |= 2;
	}

	//
	// frags
	//
	ent->client->ps.stats[STAT_FRAGS] = ent->client->resp.score;
	ent->client->ps.stats[STAT_DEPOSITED] = ent->client->resp.deposited;

	//
	// help icon / current weapon if not shown
	//
	if (ent->client->resp.helpchanged && (level.framenum&8) )
		ent->client->ps.stats[STAT_HELPICON] = gi.imageindex ("i_help");
	else if ( (ent->client->pers.hand == CENTER_HANDED || ent->client->ps.fov > 91)
		&& ent->client->pers.weapon)
		ent->client->ps.stats[STAT_HELPICON] = gi.imageindex (ent->client->pers.weapon->icon);
	else
		ent->client->ps.stats[STAT_HELPICON] = 0;

	// JOSEPH 14-JUN-99
	ent->client->ps.stats[STAT_HELPICON] = level.helpchange;
	// END JOSEPH

	// Teamplay
	if (deathmatch->value && teamplay->value)
	{
		int i;

		// show team scores
		for (i=0; i<2; i++)
		{
			ent->client->ps.stats[STAT_TEAM1_SCORE + i] = team_cash[1+i];	// set score

			ent->client->ps.stats[STAT_TEAM1_FLASH + i] = 0;	// set normal

			if (last_safe_withdrawal[i+1] > last_safe_deposit[i+1])
			{
				if (last_safe_withdrawal[i+1] > (level.time - 3.0))
					ent->client->ps.stats[STAT_TEAM1_FLASH + i] = 2;	// flash red
			}
			else
			{
				if (last_safe_deposit[i+1] > (level.time - 3.0))
					ent->client->ps.stats[STAT_TEAM1_FLASH + i] = 1;	// flash green
			}
		}

		// show bagged cash
		// snap, show round time left instead of the bagcash
//		ent->client->ps.stats[STAT_BAGCASH] = ent->client->pers.bagcash;


	}

	/* KPX: authoritative pre-round movement-lock countdown ("\x7Fp chold <rem_ms> <total_ms>") */
	if (!JB_IsBot (ent) && ent->client->pers.kpx_client && ent->playing_ingame && !ent->deadflag
		&& ent->health > 0 && Crash_IsRoundHoldActive ())
	{
		int total_f = Crash_RoundHoldFrames ();
		int rem_f = (level.modeset == MATCH && level.is_spawn)
			? (level.startframe + total_f - level.framenum) : total_f;
		if (rem_f < 1) rem_f = 1;
		if (rem_f > total_f) rem_f = total_f;
		gi.WriteByte (svc_stufftext);
		gi.WriteString (va ("\x7fp chold %d %d\n", rem_f * 100, total_f * 100));
		gi.unicast (ent, false);
		ent->client->resp.kpx_hold_sent = true;
	}
	else if (ent->client->resp.kpx_hold_sent)
	{
		if (!JB_IsBot (ent))
		{
			gi.WriteByte (svc_stufftext);
			gi.WriteString ("\x7fp chold 0 0\n");
			gi.unicast (ent, false);
		}
		ent->client->resp.kpx_hold_sent = false;
	}
}

// JOSEPH 16-DEC-98

// RAFAEL
/*void BeginCutScene (edict_t *ent)
{
	edict_t *player;

	player = g_edicts + 1;

	level.cut_scene_time = level.time + 0.1;
	
	VectorCopy (ent->s.angles, level.cut_scene_angle);
	VectorCopy (ent->s.origin, level.cut_scene_origin);
	
	VectorCopy (player->s.origin, level.player_oldpos);
	VectorCopy (player->s.angles, level.player_oldang);

	MoveClientToCutScene (player);

}*/

void FollowEnt (edict_t *ent)
{
    /*if (ent->target2_ent)
	{
    	vec3_t	forward, right, up, forward2, right2, up2, avect, avect2;

		AngleVectors (ent->s.origin, forward, right, up);
	    AngleVectors (ent->target2_ent->s.origin, forward2, right2, up2);
		avect[0] = ((forward[0] + right[0] + up[0]))/3;
		avect[1] = ((forward[1] + right[1] + up[1]))/3;
		avect[2] = ((forward[2] + right[2] + up[2]))/3;
		avect2[0] = ((forward2[0] + right2[0] + up2[0]))/3;
		avect2[1] = ((forward2[1] + right2[1] + up2[1]))/3;
		avect2[2] = ((forward2[2] + right2[2] + up2[2]))/3;
		VectorSubtract(avect, avect2, avect);
		VectorNormalize(avect);
		vectoangles(avect, ent->s.angles);	
	}*/

    if (ent->target2_ent)
	{
//    	vec3_t	forward, forward2;
		vec3_t	avect;

// Ridah, not sure how this is supposed to work, doesn't make sense to do an AngleVectors() call on an origin
//		AngleVectors (ent->s.origin, forward, NULL, NULL);
//	    AngleVectors (ent->target2_ent->s.origin, forward2, NULL, NULL);
//		VectorSubtract(forward, forward2, avect);

		VectorSubtract(ent->target2_ent->s.origin, ent->s.origin, avect);

		VectorNormalize(avect);
		vectoangles(avect, ent->s.angles);	
	}
}

// JOSEPH 23-FEB-99
void BeginCutScene (edict_t *ent)
{
	edict_t *player;

	player = g_edicts + 1;

    level.cut_scene_camera_switch = 1;

	level.cut_scene_time = level.time + 0.1;
	
	VectorCopy(ent->s.angles, ent->save_avel);
	VectorCopy(ent->s.origin, ent->savecameraorigin);
	
	if (ent->cameraangle[0])
	{
		ent->s.angles[0] += ent->cameraangle[0];
	}

	if (ent->cameraangle[1])
	{
		ent->s.angles[1] += ent->cameraangle[1];
	}

	if (ent->cameraangle[2])
	{
		ent->s.angles[2] += ent->cameraangle[2];
	}

    FollowEnt (ent);

	VectorCopy (ent->s.angles, level.cut_scene_angle);
	VectorCopy (ent->s.origin, level.cut_scene_origin);
	
	VectorCopy (player->s.origin, level.player_oldpos);
	VectorCopy (player->s.angles, level.player_oldang);
	
	MoveClientToCutSceneCamera (player, ent->deadticks);
}

void NewCutSceneCamera (edict_t *ent)
{
	edict_t *player;

	player = g_edicts + 1;

	level.cut_scene_camera_switch = 1;

	VectorCopy(ent->s.angles, ent->save_avel);
	VectorCopy(ent->s.origin, ent->savecameraorigin);
	
	level.cut_scene_time = level.time + 0.1;

	// JOSEPH 19-MAR-99-B
	ent->alphalevel = level.time + ent->reactdelay;	
	// END JOSEPH

	if (ent->cameraangle[0])
	{
		ent->s.angles[0] += ent->cameraangle[0];
	}

	if (ent->cameraangle[1])
	{
		ent->s.angles[1] += ent->cameraangle[1];
	}

	if (ent->cameraangle[2])
	{
		ent->s.angles[2] += ent->cameraangle[2];
	}

    FollowEnt (ent);
	
	VectorCopy (ent->s.angles, level.cut_scene_angle);
	VectorCopy (ent->s.origin, level.cut_scene_origin);
	
	MoveClientToCutSceneCamera (player, ent->deadticks);
}

void AdjustCutSceneCamera(edict_t *ent)
{
	edict_t *player;

	player = g_edicts + 1;

	if (ent->accel)
	{
		if (ent->delay < (level.time - ent->timestamp))
		{
			if ((ent->delay + ent->reactdelay) < (level.time - ent->timestamp))
			{
				if (ent->speed > 0)
				{
					ent->speed -= ent->decel * FRAMETIME;

					if (ent->speed < 0)
						ent->speed = 0;
				}
			}
			else if (ent->speed < 1)
			{
				ent->speed += ent->accel * FRAMETIME;
				if (ent->speed > 1)
					ent->speed = 1;
			}
		}
	}

    level.cut_scene_camera_switch = 0;	

	level.cut_scene_time = level.time + 0.1;

	if (ent->rotate[0])
	{
		ent->s.angles[0] += ent->rotate[0]*FRAMETIME*ent->speed;
	}

	if (ent->rotate[1])
	{
		ent->s.angles[1] += ent->rotate[1]*FRAMETIME*ent->speed;
	}

	if (ent->rotate[2])
	{
		ent->s.angles[2] += ent->rotate[2]*FRAMETIME*ent->speed;
	}

	// Ridah, not sure what ->save_avel is, but we need a way of setting an absolute velocity
	VectorMA(ent->s.origin, FRAMETIME*ent->speed, ent->cameravel, ent->s.origin);
/*
	if (ent->cameravel[0])
	{
    	vec3_t	forward;

	    AngleVectors (ent->save_avel, forward, NULL, NULL);
		VectorMA(ent->s.origin, ent->cameravel[0]*FRAMETIME, forward, ent->s.origin);
	}
	
	if (ent->cameravel[1])
	{
    	vec3_t	right;

	    AngleVectors (ent->save_avel, NULL, right, NULL);
		VectorMA(ent->s.origin, ent->cameravel[1]*FRAMETIME, right, ent->s.origin);
	}
	
	if (ent->cameravel[2])
	{
    	vec3_t	up;

	    AngleVectors (ent->save_avel, NULL, NULL, up);
		VectorMA(ent->s.origin, ent->cameravel[2]*FRAMETIME, up, ent->s.origin);
	}	
*/
	if (ent->cameravelrel[0])
	{
    	vec3_t	forward;

	    AngleVectors (ent->s.angles, forward, NULL, NULL);
		VectorMA(ent->s.origin, ent->cameravelrel[0]*FRAMETIME*ent->speed, forward, ent->s.origin);
	}
	
	if (ent->cameravelrel[1])
	{
    	vec3_t	right;

	    AngleVectors (ent->s.angles, NULL, right, NULL);
		VectorMA(ent->s.origin, ent->cameravelrel[1]*FRAMETIME*ent->speed, right, ent->s.origin);
	}
	
	if (ent->cameravelrel[2])
	{
    	vec3_t	up;

	    AngleVectors (ent->s.angles, NULL, NULL, up);
		VectorMA(ent->s.origin, ent->cameravelrel[2]*FRAMETIME*ent->speed, up, ent->s.origin);
	}	

    FollowEnt (ent);
 	
	VectorCopy (ent->s.angles, level.cut_scene_angle);
	VectorCopy (ent->s.origin, level.cut_scene_origin);

    //VectorCopy (ent->s.origin, ent->origin);	
    //VectorCopy (ent->s.origin, ent->oldorigin);	
	//VectorCopy (player->s.origin, level.player_oldpos);
	//VectorCopy (player->s.angles, level.player_oldang);

	// JOSEPH 19-MAR-99-B
	// Fade out
	if (ent->duration)
	{
		if ((level.time + ent->duration) > ent->alphalevel) 	
		{
			level.totalfade = ent->duration;
			level.fadeendtime = level.time + level.totalfade;		
			level.inversefade = 1;
			ent->duration = 0;
		}
	}
    // END JOSEPH

    MoveClientToCutSceneCamera (player, ent->deadticks);
}

void EndCutScene (edict_t *ent)
{
	edict_t *player;

	player = g_edicts + 1;

    level.cut_scene_camera_switch = 0;

    player->client->ps.fov = 90;
	
	VectorCopy (level.player_oldpos, player->s.origin);
	VectorCopy (level.player_oldang, player->s.angles);
	
	// JOSEPH 24-FEB-99
    level.cut_scene_camera_switch = 1;
	level.cut_scene_end_count = 5;
	// END JOSEPH	

	level.cut_scene_time = 0;
	
	player->client->ps.pmove.origin[0] = player->s.origin[0]*8;
	player->client->ps.pmove.origin[1] = player->s.origin[1]*8;
	player->client->ps.pmove.origin[2] = player->s.origin[2]*8;
	
	VectorCopy (level.player_oldang, player->client->ps.viewangles);


	if (!player->client->pers.weapon)
		return;
	
	{
		int i;
	
		
		if (!strcmp (player->client->pers.weapon->pickup_name , "SPistol"))
		{
			if ((player->client->pers.pistol_mods) && (player->client->pers.pistol_mods & WEAPON_MOD_DAMAGE))
				player->client->ps.gunindex = gi.modelindex("models/weapons/silencer_mdx/magnum.mdx");
			else
				player->client->ps.gunindex = gi.modelindex(player->client->pers.weapon->view_model);
		}
		else if (!strcmp (player->client->pers.weapon->pickup_name , "Pistol"))
		{
//			if ((player->client->pers.pistol_mods) && (player->client->pers.pistol_mods & WEAPON_MOD_DAMAGE))
//				player->client->ps.gunindex = gi.modelindex("models/weapons/v_colt/magnum.mdx");
//			else
				player->client->ps.gunindex = gi.modelindex(player->client->pers.weapon->view_model);
		}
		else if (!strcmp (player->client->pers.weapon->pickup_name, "Heavy machinegun"))
		{
//			if (player->client->pers.pistol_mods & WEAPON_MOD_COOLING_JACKET)
				player->client->ps.gunindex = gi.modelindex("models/weapons/v_hmgcool/hmgcool.mdx");
//			else
//				player->client->ps.gunindex = gi.modelindex(player->client->pers.weapon->view_model);
		}
		else
			player->client->ps.gunindex = gi.modelindex(player->client->pers.weapon->view_model);


		memset(&(player->client->ps.model_parts[0]), 0, sizeof(model_part_t) * MAX_MODEL_PARTS);

		player->client->ps.num_parts++;
		// player->client->ps.model_parts[PART_HEAD].modelindex = gi.modelindex(player->client->pers.weapon->view_model);
		player->client->ps.model_parts[PART_HEAD].modelindex = player->client->ps.gunindex;
		for (i=0; i<MAX_MODELPART_OBJECTS; i++)
			player->client->ps.model_parts[PART_HEAD].skinnum[i] = 0; // will we have more than one skin???
	
		// HACK, set arm model
		if (!strcmp(player->client->pers.weapon->pickup_name, "Shotgun"))
		{
			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_BODY].modelindex = gi.modelindex("models/weapons/shotgun/hand.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_BODY].skinnum[i] = 0; // will we have more than one skin???
			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_LEGS].modelindex = gi.modelindex("models/weapons/shotgun/shell.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_LEGS].skinnum[i] = 0; // will we have more than one skin???
		}
		else if (!strcmp(player->client->pers.weapon->pickup_name, "Pipe"))
		{
			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_BODY].modelindex = gi.modelindex("models/weapons/blakjak/hand.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_BODY].skinnum[i] = 0; // will we have more than one skin???
		}
		else if (!strcmp(player->client->pers.weapon->pickup_name, "Crowbar"))
		{
			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_BODY].modelindex = gi.modelindex("models/weapons/crowbar/hand.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_BODY].skinnum[i] = 0; // will we have more than one skin???
		}
		else if (!strcmp(player->client->pers.weapon->pickup_name, "FlameThrower"))
		{
			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_BODY].modelindex = gi.modelindex("models/weapons/v_flamegun/hand.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_BODY].skinnum[i] = 0; // will we have more than one skin???
		}
		// JOSEPH 4-MAR-99
		else if (!strcmp(player->client->pers.weapon->pickup_name, "Bazooka"))
		{
			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_BODY].modelindex = gi.modelindex("models/weapons/v_rocket_launcher/hand.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_BODY].skinnum[i] = 0; // will we have more than one skin???
		
			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_LEGS].modelindex = gi.modelindex("models/weapons/v_rocket_launcher/shell_a.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_LEGS].skinnum[i] = 0; // will we have more than one skin???		

			
			/*
			// note to self: not using this anymore
			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_GUN].modelindex = gi.modelindex("models/weapons/v_rocket_launcher/shell_b.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_GUN].skinnum[i] = 0; // will we have more than one skin???		
			*/

			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_GUN2].modelindex = gi.modelindex("models/weapons/v_rocket_launcher/clip.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_GUN2].skinnum[i] = 0; // will we have more than one skin???		

			
		}
		// END JOSEPH
		else if (!strcmp (player->client->pers.weapon->pickup_name , "SPistol"))
		{
			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_BODY].modelindex = gi.modelindex("models/weapons/silencer_mdx/handl.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_BODY].skinnum[i] = 0; // will we have more than one skin???
			
			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_LEGS].modelindex = gi.modelindex("models/weapons/silencer_mdx/handr.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_LEGS].skinnum[i] = 0; // will we have more than one skin???

			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_GUN].modelindex = gi.modelindex("models/weapons/silencer_mdx/clip.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_GUN].skinnum[i] = 0;

		}
		else if (!strcmp (player->client->pers.weapon->pickup_name , "Pistol"))
		{
			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_BODY].modelindex = gi.modelindex("models/weapons/v_colt/handl.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_BODY].skinnum[i] = 0; // will we have more than one skin???
			
			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_LEGS].modelindex = gi.modelindex("models/weapons/v_colt/handr.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_LEGS].skinnum[i] = 0; // will we have more than one skin???

			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_GUN].modelindex = gi.modelindex("models/weapons/v_colt/clip.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_GUN].skinnum[i] = 0;
		}
		// JOSEPH 16-APR-99
		else if (!strcmp (player->client->pers.weapon->pickup_name , "Heavy machinegun"))
		{
			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_LEGS].modelindex = gi.modelindex("models/weapons/v_hmg/lhand.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_LEGS].skinnum[i] = 0; // will we have more than one skin???

			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_BODY].modelindex = gi.modelindex("models/weapons/v_hmg/clip.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_BODY].skinnum[i] = 0; // will we have more than one skin???
			
	}
		// END JOSEPH
		else if (!strcmp (player->client->pers.weapon->pickup_name , "Grenade Launcher"))
		{
			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_LEGS].modelindex = gi.modelindex("models/weapons/v_grenade_launcher/lhand.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_LEGS].skinnum[i] = 0; // will we have more than one skin???

			player->client->ps.num_parts++;
			player->client->ps.model_parts[PART_BODY].modelindex = gi.modelindex("models/weapons/v_grenade_launcher/clip.mdx");
			for (i=0; i<MAX_MODELPART_OBJECTS; i++)
				player->client->ps.model_parts[PART_BODY].skinnum[i] = 0; // will we have more than one skin???

		}

	}

// 	player->client->ps.gunindex = gi.modelindex(player->client->pers.weapon->view_model);
}
// END JOSEPH

void MoveClientToCutScene (edict_t *ent)
{
	VectorCopy (level.cut_scene_origin, ent->s.origin);
	ent->client->ps.pmove.origin[0] = level.cut_scene_origin[0]*8;
	ent->client->ps.pmove.origin[1] = level.cut_scene_origin[1]*8;
	ent->client->ps.pmove.origin[2] = level.cut_scene_origin[2]*8;
	VectorCopy (level.cut_scene_angle, ent->client->ps.viewangles);
	ent->client->ps.pmove.pm_type = PM_FREEZE;
		
	// note to self
	// this may cause a problem
	ent->client->ps.gunindex = 0;
	ent->client->ps.blend[3] = 0;
	ent->client->ps.rdflags &= ~RDF_UNDERWATER;
			
	// clean up powerup info
	ent->client->quad_framenum = 0;
	ent->client->invincible_framenum = 0;
	ent->client->breather_framenum = 0;
	ent->client->enviro_framenum = 0;
	ent->client->grenade_blew_up = false;
	ent->client->grenade_time = 0;

	// RAFAEL
	ent->client->quadfire_framenum = 0;

	// RAFAEL
	ent->client->trap_blew_up = false;
	ent->client->trap_time = 0;
	
	/*
	ent->viewheight = 0;
	ent->s.modelindex = 0;
	ent->s.modelindex2 = 0;
	ent->s.modelindex3 = 0;
	ent->s.modelindex = 0;
	ent->s.effects = 0;
	ent->s.sound = 0;
	ent->solid = SOLID_NOT;
	*/

}

void MoveClientToCutSceneCamera (edict_t *ent, int fov)
{
	ent->client->ps.fov = fov;
	
	VectorCopy (level.cut_scene_origin, ent->s.origin);
	ent->client->ps.pmove.origin[0] = level.cut_scene_origin[0]*8;
	ent->client->ps.pmove.origin[1] = level.cut_scene_origin[1]*8;
	ent->client->ps.pmove.origin[2] = level.cut_scene_origin[2]*8;
	VectorCopy (level.cut_scene_angle, ent->client->ps.viewangles);
	ent->client->ps.pmove.pm_type = PM_FREEZE;
	
	// note to self
	// this may cause a problem
	ent->client->ps.gunindex = 0;
	ent->client->ps.blend[3] = 0;
	ent->client->ps.rdflags &= ~RDF_UNDERWATER;

	// clean up powerup info
	ent->client->quad_framenum = 0;
	ent->client->invincible_framenum = 0;
	ent->client->breather_framenum = 0;
	ent->client->enviro_framenum = 0;
	ent->client->grenade_blew_up = false;
	ent->client->grenade_time = 0;

	// RAFAEL
	ent->client->quadfire_framenum = 0;
	
	// RAFAEL
	ent->client->trap_blew_up = false;
	ent->client->trap_time = 0;
	
	/*
	ent->viewheight = 0;
	ent->s.modelindex = 0;
	ent->s.modelindex2 = 0;
	ent->s.modelindex3 = 0;
	ent->s.modelindex = 0;
	ent->s.effects = 0;
	ent->s.sound = 0;
	ent->solid = SOLID_NOT;
	*/

}
// END JOSEPH

void MoveClientToPawnoMatic (edict_t *ent)
{
// RAFAEL 03-14-99
// Drew will compensate by moveing the start pos	
//	ent->client->ps.fov = 96;
	
// 	ent->s.origin[2] = level.pawn_origin[2];
	ent->client->ps.pmove.origin[0] = level.cut_scene_origin[0]*8;
	ent->client->ps.pmove.origin[1] = level.cut_scene_origin[1]*8;
	ent->client->ps.pmove.origin[2] = level.cut_scene_origin[2]*8;
	
	ent->client->ps.pmove.pm_type = PM_FREEZE;
	
	ent->client->ps.gunindex = 0;
	ent->client->ps.blend[3] = 0;
	ent->client->ps.rdflags &= ~RDF_UNDERWATER;

	// clean up powerup info
	ent->client->quad_framenum = 0;
	ent->client->invincible_framenum = 0;
	ent->client->breather_framenum = 0;
	ent->client->enviro_framenum = 0;
	ent->client->grenade_blew_up = false;
	ent->client->grenade_time = 0;

	// RAFAEL
	ent->client->quadfire_framenum = 0;
	
	// RAFAEL
	ent->client->trap_blew_up = false;
	ent->client->trap_time = 0;
	

}

// KPX: return true when a player or spectator is eligible to see the Crash radar
qboolean Crash_ShouldShowRadar (edict_t *ent)
{
	if (!ent || !ent->client)
		return false;
	if (level.intermissiontime)
		return false;
	if (level.modeset == ENDGAME || level.modeset == ENDGAMEVOTE
		|| level.modeset == LEVEL_CHANGEING)
		return false;
	if (ent->client->showscores == SCORE_MOTD
		|| ent->client->showscores == SCORE_MAP_VOTE
		|| ent->client->showscores == SCORE_TEAM1_WIN
		|| ent->client->showscores == SCORE_TEAM2_WIN
		|| ent->client->showscores == SCORE_TIE_WIN)
		return false;
#ifdef SCORE_JB_MENU
	if (ent->client->showscores == SCORE_JB_MENU)
		return false;
#endif
	if (level.modeset == MATCH || level.modeset == PRE_MATCH
		|| level.modeset == STARTINGMATCH || level.modeset == FINALCOUNT)
		return true;
	if (level.modeset == PUBLICROUNDSETUP && level.roundnum > 0)
		return true;
	return false;
}

// MH/KPX:
void UpdateRadarHUD (edict_t *ent)
{
	edict_t		*e;
	edict_t		*chase = NULL;
	edict_t		*ref;
	int         k;
	char	entry[1024];
	char	string[1400];
	int		stringlength;
	int		j;
	vec3_t	v, v2 = { 9999 };
	float	len;
	float	ref_yaw;
	int		maxlen = (CS_SERVER_VERSION - level.cs_statusbarex) * MAX_QPATH;
	int		players[2] = { 0 }; // MH: count players on each team
	qboolean use_kpx_radar = ent->client->pers.kpx_crdr;
	qboolean is_spec = (!ent->playing_ingame || ent->client->pers.spectator == SPECTATING) ? true : false;
	qboolean is_team0_spec = (is_spec && ent->client->pers.team == 0) ? true : false;
	qboolean neutral_spec;
	int		view_team;

	if (is_spec && ent->client->chase_target
		&& ent->client->chase_target->inuse
		&& ent->client->chase_target->client
		&& ent->client->chase_target->playing_ingame)
	{
		if (is_team0_spec || ent->client->chase_target->client->pers.team == ent->client->pers.team)
			chase = ent->client->chase_target;
	}

	ref = chase ? chase : ent;
	neutral_spec = (is_team0_spec && !chase) ? true : false;
	if (neutral_spec)
		view_team = 0;
	else if (chase)
		view_team = chase->client->pers.team;
	else
		view_team = ent->client->pers.team;

	if (chase && ent->client->chasemode != CHASE_FREE)
		ref_yaw = chase->client->v_angle[YAW];
	else if (ent->client)
		ref_yaw = ent->client->v_angle[YAW];
	else
		ref_yaw = ref->s.angles[YAW];

	string[0] = 0;
	stringlength = 0;

	if (use_kpx_radar)
	{
		/* Emit 10Hz smooth vector radar payload via \x7Fp cradar (engine-filtered for legacy clients) */
		char blips_buf[768];
		char pkt[960];
		int blips_len = 0;
		int blip_count = 0;
		int rflags = 0;
		int yaw_deg = (int)ref_yaw;
		int range_u = 2400;

		blips_buf[0] = 0;
		if (view_team == 1) rflags |= 1;
		else if (view_team == 2) rflags |= 2;
		if (level.bomb_activated) rflags |= 4;
		if (!neutral_spec && ref->crashType == CRASH_BOMBHOLDER) rflags |= 8;
		if (level.crash_gametype == VIP_MAP) rflags |= 16;
		if (is_spec) rflags |= 0x20;
		if (chase) rflags |= 0x40;

		/* Bomb targets (type 6) or VIP escape (type 4) */
		if (level.crash_gametype == BOMB_MAP || level.crash_gametype == VIP_MAP)
		{
			k = 0;
			e = NULL;
			while (e = G_Find(e, FOFS(classname), level.crash_gametype == BOMB_MAP ? "trigger_bomb" : "trigger_vip"))
			{
				int btype = (level.crash_gametype == BOMB_MAP) ? 6 : 4;
				vec3_t org;
				VectorSet(org, (e->mins[0] + e->maxs[0]) * 0.5f, (e->mins[1] + e->maxs[1]) * 0.5f, (e->mins[2] + e->maxs[2]) * 0.5f);
				if (v2[0] != 9999 && VectorDistance(org, v2) < 500)
					continue;
				VectorCopy(org, v2);
				if (blip_count < 48 && blips_len < (int)sizeof(blips_buf) - 40)
				{
					Com_sprintf(blips_buf + blips_len, sizeof(blips_buf) - blips_len,
						" %d,%d,%d,%d", btype,
						(int)(org[0] - ref->s.origin[0]),
						(int)(org[1] - ref->s.origin[1]),
						(int)(org[2] - ref->s.origin[2]));
					blips_len += (int)strlen(blips_buf + blips_len);
					blip_count++;
				}
				if (++k == 2)
					break;
			}
		}

		/* Alive player counts & blips (fairplay team-scoped for alive/dead teammates; full overview for team-0 spectators) */
		for_each_player (e, k)
		{
			if (e->playing_ingame && !e->deadflag && e->health > 0
				&& (e->client->pers.team == 1 || e->client->pers.team == 2))
			{
				if (neutral_spec)
					players[e->client->pers.team == 2 ? 1 : 0]++;
				else
					players[e->client->pers.team != view_team]++;
			}
			if (e == ref || e->playing_ingame == FALSE || e->deadflag || e->health <= 0)
				continue;
			if (e->client->pers.team != 1 && e->client->pers.team != 2)
				continue;

			if (is_team0_spec)
			{
				if (blip_count < 48 && blips_len < (int)sizeof(blips_buf) - 40)
				{
					int btype = (e->client->pers.team == 1) ? 7 : 8;
					if (e->crashType == CRASH_VIP) btype = 3;
					else if (e->crashType == CRASH_BOMBHOLDER) btype = 1;
					Com_sprintf(blips_buf + blips_len, sizeof(blips_buf) - blips_len,
						" %d,%d,%d,%d", btype,
						(int)(e->s.origin[0] - ref->s.origin[0]),
						(int)(e->s.origin[1] - ref->s.origin[1]),
						(int)(e->s.origin[2] - ref->s.origin[2]));
					blips_len += (int)strlen(blips_buf + blips_len);
					blip_count++;
				}
			}
			else
			{
				if (e->client->pers.team != view_team)
					continue;
				if (blip_count < 48 && blips_len < (int)sizeof(blips_buf) - 40)
				{
					int btype = 0;
					if (e->crashType == CRASH_VIP) btype = 3;
					else if (e->crashType == CRASH_BOMBHOLDER) btype = 1;
					if (btype == 0 && crash_radar_teammates && !crash_radar_teammates->value)
						continue;
					Com_sprintf(blips_buf + blips_len, sizeof(blips_buf) - blips_len,
						" %d,%d,%d,%d", btype,
						(int)(e->s.origin[0] - ref->s.origin[0]),
						(int)(e->s.origin[1] - ref->s.origin[1]),
						(int)(e->s.origin[2] - ref->s.origin[2]));
					blips_len += (int)strlen(blips_buf + blips_len);
					blip_count++;
				}
			}
		}

		/* Dropped or planted bomb for Team 2 or Team-0 spectators (type 2) */
		if ((is_team0_spec || view_team == 2) && level.crash_gametype == BOMB_MAP
			&& (e = G_Find(NULL, FOFS(classname), "weapon_bomb")))
		{
			if (blip_count < 48 && blips_len < (int)sizeof(blips_buf) - 40)
			{
				Com_sprintf(blips_buf + blips_len, sizeof(blips_buf) - blips_len,
					" 2,%d,%d,%d",
					(int)(e->s.origin[0] - ref->s.origin[0]),
					(int)(e->s.origin[1] - ref->s.origin[1]),
					(int)(e->s.origin[2] - ref->s.origin[2]));
				blips_len += (int)strlen(blips_buf + blips_len);
				blip_count++;
			}
		}

		/* Pack alive player counts (friendly vs enemy, or Team 1 vs Team 2 in neutral spec) into upper rflags bits so KPX
		 * draws them centered directly beneath the vector radar at any resolution/HUD scale. */
		{
			int p0 = players[0] < 0 ? 0 : (players[0] > 99 ? 99 : players[0]);
			int p1 = players[1] < 0 ? 0 : (players[1] > 99 ? 99 : players[1]);
			rflags |= 0x80 | ((p0 & 0xFF) << 8) | ((p1 & 0xFF) << 16);
		}

		Com_sprintf(pkt, sizeof(pkt), "\x7fp cradar %d %d %d %d%s\n",
			yaw_deg, range_u, rflags, blip_count, blips_buf);
		gi.WriteByte(svc_stufftext);
		gi.WriteString(pkt);
		gi.unicast(ent, false);
		ent->client->resp.kpx_cradar_sent = true;
	}
	else
	{
	Com_sprintf (entry, sizeof(entry),
		"xl %i yt %i picn %s ",
		5, 50 + 5, PIC_SCANNER_TAG ); // MH: lower the radar for console overlay

	j = strlen(entry);
	strcpy (string + stringlength, entry);
	stringlength += j;

	// MH: show bomb targets or VIP escape point (KPX: clamp far targets to rim)
	if (level.crash_gametype == BOMB_MAP || level.crash_gametype == VIP_MAP)
	{
	k = 0;
	e = NULL;
	while (e = G_Find(e, FOFS(classname), level.crash_gametype == BOMB_MAP ? "trigger_bomb" : "trigger_vip"))
	{
		VectorSet(v, (e->mins[0] + e->maxs[0]) / 2, (e->mins[1] + e->maxs[1]) / 2, 0);
		if (v2[0] != 9999 && VectorDistance(v, v2) < 500) // some maps have a cluster of trigger_bomb
			continue;
		VectorCopy(v, v2);
		VectorSubtract (ref->s.origin, v, v);
		v[2] = 0;
		len = VectorLength (v);
		if (len > SCANNER_RANGE)
			VectorScale(v, SCANNER_RANGE * 1.1 / len, v); // 0.6d: show direction off radar if out of range
		{
			int		sx, sy;
			vec3_t	dp;
			float sn = sin(-ref_yaw / 180 * M_PI);
			float cs = cos(-ref_yaw / 180 * M_PI);
			VectorScale(v, 60.0 / SCANNER_RANGE, v);
			dp[0] = v[0] * cs - v[1] * sn;
			dp[1] = v[0] * sn + v[1] * cs;

			sx = 68 + dp[1] + 0.5;
			sy = 50 + 68 + dp[0] + 0.5;

			Com_sprintf (entry, sizeof(entry),
				"xl %i yt %i picn %s ",
				sx, sy, PIC_DOT2_TAG );

			j = strlen(entry);
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
		if (++k == 2)
			break;
	}
	}

	for_each_player (e,k)
	{
		if (e->playing_ingame && !e->deadflag && e->health > 0
			&& (e->client->pers.team == 1 || e->client->pers.team == 2))
		{
			if (neutral_spec)
				players[e->client->pers.team == 2 ? 1 : 0]++;
			else
				players[e->client->pers.team != view_team]++; // MH: count players
		}

		if (e->client->pers.team != view_team || e == ref || e->playing_ingame == FALSE || e->deadflag || e->health <= 0)
			continue;

		if (e->crashType != CRASH_VIP && e->crashType != CRASH_BOMBHOLDER
			&& crash_radar_teammates && !crash_radar_teammates->value)
			continue;

		VectorSubtract (ref->s.origin, e->s.origin, v);

		v[2] = 0;

		len = VectorLength (v);

		if (len <= SCANNER_RANGE)
		{
			int		sx, sy;
			vec3_t	dp;
			float sn = sin(-ref_yaw / 180 * M_PI);
			float cs = cos(-ref_yaw / 180 * M_PI);
			VectorScale(v, 60.0 / SCANNER_RANGE, v);
			dp[0] = v[0] * cs - v[1] * sn;
			dp[1] = v[0] * sn + v[1] * cs;

			sx = 68 + dp[1] + 0.5;
			sy = 50 + 68 + dp[0] + 0.5; // MH: lower the radar for console overlay

			// MH: indicate vip or bomb holder
			if ((e->crashType == CRASH_VIP || e->crashType == CRASH_BOMBHOLDER) && (level.framenum % 10) < 5)
				Com_sprintf (entry, sizeof(entry),
					"xl %i yt %i picn %s ",
					sx, sy, PIC_DOT2_TAG );
			else
				Com_sprintf (entry, sizeof(entry),
					"xl %i yt %i picn %s ",
					sx, sy, PIC_DOT_TAG );

			j = strlen(entry);
			strcpy (string + stringlength, entry);
			stringlength += j;

		}
	}

	// MH: show dropped bomb
	if (view_team == 2 && level.crash_gametype == BOMB_MAP && (level.framenum % 10) < 5 && (e = G_Find(NULL, FOFS(classname), "weapon_bomb")))
	{
		VectorSubtract (ref->s.origin, e->s.origin, v);
		v[2] = 0;
		len = VectorLength (v);
		if (len > SCANNER_RANGE)
			VectorScale(v, SCANNER_RANGE * 1.1 / len, v); // 0.6d: show direction off radar if out of range
		{
			int		sx, sy;
			vec3_t	dp;
			float sn = sin(-ref_yaw / 180 * M_PI);
			float cs = cos(-ref_yaw / 180 * M_PI);
			VectorScale(v, 60.0 / SCANNER_RANGE, v);
			dp[0] = v[0] * cs - v[1] * sn;
			dp[1] = v[0] * sn + v[1] * cs;

			sx = 68 + dp[1] + 0.5;
			sy = 50 + 68 + dp[0] + 0.5; 

			Com_sprintf (entry, sizeof(entry),
				"xl %i yt %i picn %s ",
				sx, sy, PIC_DOT2_TAG );

			j = strlen(entry);
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
	}
	} /* end legacy CS_STATUSBAR radar */

	// MH: show radar key (omitted for KPX vector radar; 150 ticks @ 10Hz = 15s for legacy)
	if (!use_kpx_radar && level.crash_gametype != DM_MAP && (level.modeset == PRE_MATCH || (!is_spec && ++ent->client->resp.radarhint < 150)))
	{
		if (level.crash_gametype == VIP_MAP)
		{
			strcpy(entry, "xl 8 yt 190 string \"blue = teammate\" "
				"yt 200 string \"red = VIP escape point\" ");
			if (view_team == 1)
				strcat(entry, "yt 210 string \"flashing red = VIP\" ");
		}
		else if (level.crash_gametype == BOMB_MAP)
		{
			strcpy(entry, "xl 8 yt 190 string \"blue = teammate\" "
				"yt 200 string \"red = bomb target\" ");
			if (view_team == 2)
				strcat(entry, "yt 210 string \"flashing red = bomb\" ");
		}

		j = strlen(entry);
		if (stringlength + j < maxlen)
		{
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
	}
	else if (!use_kpx_radar)
	{
		// MH: show number of players (KPX vector radar draws this centered beneath its own bezel)
		Com_sprintf(entry, sizeof(entry), "xl 41 yt 190 dmstr 787 \"%i v %i\" ", players[0], players[1]);
		j = strlen(entry);
		if (stringlength + j < maxlen)
		{
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
	}

	// MH: show sniper scope hint (alive players only)
	if (!is_spec && !ent->client->pers.usedscope && ent->client->pers.weapon && (!strcmp(ent->client->pers.weapon->classname, "weapon_awp") || !strcmp(ent->client->pers.weapon->classname, "weapon_msg90")))
	{
		strcpy(entry, "xm -120 yb -68 dmstr 999 \"Press Z to use the scope\"");
		j = strlen(entry);
		if (stringlength + j < maxlen)
		{
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
	}

	if (string[0] || ent->client->resp.exhud[0])
		SetExtendedHUD(ent, string, !ent->client->resp.exhud[0]);
}

// MH: set extended HUD content
void SetExtendedHUD(edict_t *ent, char *string, qboolean reliable)
{
	int maxlen;

	if (!ent || JB_IsBot(ent))
		return;

	if (!reliable && !strcmp(string, ent->client->resp.exhud))
		return;

	// check it doesn't exceed the HUD size limit
	maxlen = (CS_SERVER_VERSION - level.cs_statusbarex) * MAX_QPATH - 1;
	if (strlen(string) > maxlen)
	{
		gi.dprintf("HUD size limit exceeded\n");
		string[maxlen] = 0;
	}

#define svc_configstring 15
	gi.WriteByte(svc_configstring);
	gi.WriteShort(level.cs_statusbarex);
	gi.WriteString(string);
	gi.unicast(ent, reliable);

	strcpy(ent->client->resp.exhud, string);
}

