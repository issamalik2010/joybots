#include "g_local.h"
#include "bot/jb_bot.h"

static const char *gameheader[] =
{
	GAMEVERSION,
	"by Monkey Harris, Tical, Snap.",
	NULL
};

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
	if (ent->client->pers.version >= 122)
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
	int			i, j;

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
		Com_sprintf (entry, sizeof(entry), "xm 65 yv %i picn /pics/mmod/mascot.tga ", *yofs - 75 + -60-49);
		j = (int)strlen (entry);
		strcpy (string + *stringlength, entry);
		*stringlength += j;

		for (i = 0; gameheader[i]; i++)
		{
			Com_sprintf (entry, sizeof(entry),
				"xm %i yv %i dmstr 863 \"%s\" ",
				-5 * (int)strlen (gameheader[i]), *yofs + -60-49, gameheader[i]);
			j = (int)strlen (entry);
			strcpy (string + *stringlength, entry);
			*stringlength += j;
			*yofs += 20;
		}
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

			strncpy (trimmed, MOTD[i].textline, sizeof(trimmed) - 1);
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

	/* Compact vanilla-safe mode (fits full ASCII art + footer inside 1024-byte vanilla cap) */
	*yofs += 16;
	if (num_MOTD_lines)
	{
		int start_art = 0;
		int emitted_xm = 0;

		if (num_MOTD_lines >= 4 && MOTD[0].textline[0] != ' ' && MOTD[0].textline[0] != '|' && MOTD[0].textline[0] != '\\' && MOTD[0].textline[0] != '_')
		{
			char tag[80];
			int tlen;
			strncpy (tag, MOTD[0].textline, sizeof(tag) - 1);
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

				strncpy (raw, MOTD[i].textline, sizeof(raw) - 1);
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

static int GetGameModeMessageCompact (char *entry, int yofs)
{
	const char *p1, *p2;
	char chunk[128];
	edict_t *admin;

	if ((int)teamplay->value == 1)
	{
		if (dm_realmode->value == 2)
			p1 = "This server is running Rocket Bagman";
		else if (dm_realmode->value)
			p1 = "This server is running Realmode Bagman";
		else
			p1 = "This server is running Bagman";
	}
	else if ((int)teamplay->value == 4)
	{
		if (dm_realmode->value == 2)
			p1 = "This server is running Rocket Team Deathmatch";
		else if (dm_realmode->value)
			p1 = "This server is running Realmode Team Deathmatch";
		else
			p1 = "This server is running Team Deathmatch";
	}
	else
	{
		if (dm_realmode->value == 2)
			p1 = "This server is running Rocket Deathmatch";
		else if (dm_realmode->value)
			p1 = "This server is running Realmode Deathmatch";
		else
			p1 = "This server is running Standard Deathmatch";
	}

	if (level.modeset == MATCH)
		p2 = "in match mode. Please don't join in.";
	else if (level.modeset == MATCHSETUP)
		p2 = "in match setup mode.";
	else if (level.modeset == MATCHCOUNT)
		p2 = "and a match is about to start.";
	else
		p2 = "in public mode, so please join in.";

	Com_sprintf (chunk, sizeof(chunk), "%s\n%s", p1, p2);
	Com_sprintf (entry, 1024, "xm -160 yv %i cstring \"%s\" ", yofs + -60-49, chunk);
	yofs += 18;

	chunk[0] = 0;
	if (level.modeset == PREGAME)
		strcat (chunk, "The game will start shortly.");
	admin = GetAdmin ();
	if (admin || level.modeset == MATCHSETUP)
	{
		char temp[96];
		if (admin)
			Com_sprintf (temp, sizeof(temp), "Your admin is %s", admin->client->pers.netname);
		else
			strcpy (temp, "No one currently has admin");
		if (chunk[0])
			strcat (chunk, "\n");
		if (strlen (chunk) + strlen (temp) < 126)
			strcat (chunk, temp);
	}
	if (chunk[0])
	{
		char tail[192];
		Com_sprintf (tail, sizeof(tail), "yv %i cstring \"%s\" ", yofs + -60-49, chunk);
		strcat (entry, tail);
		yofs += (strchr (chunk, '\n') ? 18 : 10);
	}
	yofs += 10;
	return yofs;
}

int GetGameModeMessage(char *entry, int yofs)
{
	const char *p;

	if ((int)teamplay->value == 1)
	{
		if (dm_realmode->value == 2)
			p = "This server is running Rocket Bagman";
		else if (dm_realmode->value)
			p = "This server is running Realmode Bagman";
		else
			p = "This server is running Bagman";
	}
	else if ((int)teamplay->value == 4)
	{
		if (dm_realmode->value == 2)
			p = "This server is running Rocket Team Deathmatch";
		else if (dm_realmode->value)
			p = "This server is running Realmode Team Deathmatch";
		else
			p = "This server is running Team Deathmatch";
	}
	else
	{
		if (dm_realmode->value == 2)
			p = "This server is running Rocket Deathmatch";
		else if (dm_realmode->value)
			p = "This server is running Realmode Deathmatch";
		else
			p = "This server is running Standard Deathmatch";
	}
	sprintf (entry, "xm %i yv %i dmstr 874 \"%s\" ",
		-5*strlen(p), yofs + -60-49, p);
	yofs += 20;

	if (level.modeset == MATCH)
		p = "in match mode. Please don't join in.";
	else if (level.modeset == MATCHSETUP)
		p = "in match setup mode.";
	else if (level.modeset == MATCHCOUNT)
		p = "and a match is about to start.";
	else
		p = "in public mode, so please join in.";
	sprintf (entry+strlen(entry), "xm %i yv %i dmstr 874 \"%s\" ",
		-5*strlen(p), yofs + -60-49, p);
	yofs += 20;

	if (level.modeset == PREGAME)
	{
		sprintf (entry+strlen(entry), "xm %i yv %i dmstr 874 \"The game will start shortly.\" ",
			-5*28, yofs + -60-49);
		yofs += 20;
	}

	{
		edict_t	*admin = GetAdmin();
		if (admin || level.modeset == MATCHSETUP)
		{
			char temp[128];
			if (admin)
				sprintf (temp, "Your admin is %s", admin->client->pers.netname);
			else
				strcpy (temp, "No one currently has admin");
			sprintf (entry+strlen(entry), "xm %i yv %i dmstr 874 \"%s\" ",
				-5*strlen(temp), yofs + -60-49, temp );
			yofs += 20;
		}
	}

	yofs += 10;
	return yofs;
}

void GetChaseMessage(edict_t *ent, char *entry)
{
	entry[0]=0;
	if (level.modeset==MATCH && no_spec->value && !ent->client->pers.admin && !ent->client->pers.rconx[0])
	{
		sprintf (entry, 
			"xm %i yb -50 dmstr 773 \"Spectating is disabled\" ",
			-5*22);
	}
	else if (!ent->client->chase_target)
	{
		sprintf (entry, 
			"xm %i yb -50 dmstr 773 \"[hit ACTIVATE to chase]\" ",
			-5*23);
	}
	else if (ent->client->chase_target->client)
	{
		if(ent->client->chasemode == FREE_CHASE)
			sprintf(entry, "xm -180 yb -68 dmstr 773 \"Chasing %s in Freelook Mode\" xm -260 yb -40 dmstr 552 \".. [ and ] cycles, JUMP changes mode, ACTIVATE quits ..\" ",
				ent->client->chase_target->client->pers.netname);
		else if(ent->client->chasemode == EYECAM_CHASE)
			sprintf(entry, "xm -180 yb -68 dmstr 773 \"Chasing %s in Eyecam Mode\" xm -260 yb -40 dmstr 552 \".. [ and ] cycles, JUMP changes mode, ACTIVATE quits ..\" ",
				ent->client->chase_target->client->pers.netname);
		else //if(ent->client->chasemode == LOCKED_CHASE)
			sprintf(entry, "xm -170 yb -68 dmstr 773 \"Chasing %s in Locked Mode\" xm -260 yb -40 dmstr 552 \".. [ and ] cycles, JUMP changes mode, ACTIVATE quits ..\" ",
				ent->client->chase_target->client->pers.netname);
	}
}

static const char *weapnames[8] = { "Pipe", "Pist", "Shot", "Tomm", "HMG", "GL", "RL", "Flam" };


/*
======================================================================

INTERMISSION

======================================================================
*/

void MoveClientToIntermission (edict_t *ent)
{
	if (ent->client->showscores == SCORE_REJOIN)
		ClientRejoin(ent, true); // auto-rejoin
	if (level.modeset != ENDGAMEVOTE || ent->client->resp.enterframe != level.framenum || ent->client->resp.time)
		ent->client->showscores = SCOREBOARD;
	else
		ent->client->showscores = SCORE_MAP_VOTE;
	ent->client->resp.scoreboard_frame = 0;

	VectorCopy (level.intermission_origin, ent->s.origin);
	KPX_SetClientPmoveOrigin (ent->client, level.intermission_origin);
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
	
	ent->viewheight = 0;
	ent->s.modelindex = 0;
//	ent->s.modelindex2 = 0;
//	ent->s.modelindex3 = 0;
	ent->s.effects = 0;
	ent->s.sound = 0;
	ent->solid = SOLID_NOT;

	ent->client->chase_target = 0;
	VectorClear (ent->client->ps.viewoffset);
	ent->client->newweapon = ent->client->pers.weapon = NULL;
	ChangeWeapon (ent);
}

void BeginIntermission (edict_t *targ)
{
	int		i, n;
	edict_t	*ent, *client;

	if (level.intermissiontime)
		return;		// already activated

/*
	// respawn any dead clients
	for (i=0 ; i<maxclients->value ; i++)
	{
		client = g_edicts + 1 + i;
		if (!client->inuse)
			continue;
		if (client->health <= 0)
			respawn(client);
	}
*/
	level.intermissiontime = level.time;

	level.changemap = (targ ? targ->map : "");

	if (strstr(level.changemap, "*"))
	{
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
			}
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

	// stop any looping sounds
	for (i=0 ; i<globals.num_edicts ; i++)
	{
		ent = g_edicts + i;
		ent->s.sound = 0;
	}

	// play a music clip
	gi.WriteByte(svc_stufftext);
//	gi.WriteString(va("play world/cypress%i.wav\n", 2+(rand()%4)));
	gi.WriteString("play world/cypress2.wav\n");
	gi.multicast(vec3_origin, MULTICAST_ALL);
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

void SpectatorScoreboardMessage (edict_t *ent)
{
	char	entry[1024];
	char	string[KPX_MAX_LAYOUT];
	int		max_layout = kpx_active ? (KPX_MAX_LAYOUT - 256) : 1024;
	int		stringlength;
	int		i, j, k;
	edict_t	*player;
	char	*tag;

	string[0] = 0;
	stringlength = 0;

	Com_sprintf (entry, sizeof(entry),
		"xm %i yv %i dmstr 999 \"Spectators\" ",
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
		if (!player->inuse || player->client->pers.spectator != SPECTATING)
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
			-60+k*17, tag, player->client->pers.netname, player->client->ping);
		j = strlen(entry);
		if (stringlength + j < max_layout)
		{
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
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
			-60+k*17, tag, player->client->pers.netname);
		j = strlen(entry);
		if (stringlength + j < max_layout)
		{
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
		k++;
	}

	if (level.modeset == ENDGAMEVOTE)
	{
		static const char *votenote = "xm -230 yb -40 dmstr 552 \"[Hit your scoreboard key (f1) for the vote menu]\" ";
		j = strlen(votenote);
		if (stringlength + j < max_layout)
		{
			strcpy (string + stringlength, votenote);
			stringlength += j;
		}
	}

	if (ent->client->pers.spectator == SPECTATING && (level.modeset == PUBLIC || level.modeset == MATCH))
	{
		GetChaseMessage(ent,entry);
		j = strlen(entry);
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

void VoteMapScoreboardMessage (edict_t *ent)
{
	char	entry[1024];
	char	string[KPX_MAX_LAYOUT];
	int		max_layout = kpx_active ? (KPX_MAX_LAYOUT - 256) : 1024;
	int		stringlength;
	int		i, j;
	int		yofs;
	int		count[9];
	edict_t *player;
	static const char *weap_short[8] =
		{
			"Pipe ",
			"Pist ",
			"Shot ",
			"Tommy",
			"HMG  ",
			"GL   ",
			"Baz  ",
			"Flame"
		};

	string[0] = 0;
	stringlength = 0;
	yofs = 0;

	Com_sprintf (entry, sizeof(entry),
		"xm -195 yv %i dmstr 863 \"Vote for next map (keys 1-8 or [ and ])\" ",
		yofs + -60-49);
	j = (int)strlen(entry);
	strcpy (string + stringlength, entry);
	stringlength += j;
	yofs += 25;

	memset (&count, 0, sizeof(count));
	for_each_player(player,i)
	{
		if (JB_IsBot(player))
			continue;
		count[player->client->mapvote]++;
	}
	/* Wide left column (xm -260 -> 580px across 640px canvas) + compact prefix so long
	 * map names (e.g. team_terra_firma_b12, team_arabian_nights_b1) never clip or overflow 1024B. */
	if (ent->client->mapvote == 0)
		Com_sprintf (entry, sizeof(entry), "xm -260 yv %i dmstr 999 \"--> %d not voted\" ",
				yofs + -60-49, count[0]);
	else
		Com_sprintf (entry, sizeof(entry), "xm -260 yv %i dmstr 777 \"    %d not voted\" ",
				yofs + -60-49, count[0]);
	j = (int)strlen(entry);
	if (stringlength + j < max_layout)
	{
		strcpy (string + stringlength, entry);
		stringlength += j;
	}
	yofs += 24;

	for (i=1; i <= num_vote_set; i++)
	{
		if (ent->client->mapvote == i)
			Com_sprintf (entry, sizeof(entry), "yv %i dmstr 999 \"--> %d (%s) %2d - %s\" ",
					yofs + -60-49, i, weap_short[i-1], count[i], maplist[vote_set[i]]);
		else
			Com_sprintf (entry, sizeof(entry), "yv %i dmstr 777 \"    %d (%s) %2d - %s\" ",
					yofs + -60-49, i, weap_short[i-1], count[i], maplist[vote_set[i]]);
		j = (int)strlen(entry);
		if (stringlength + j < max_layout)
		{
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
		yofs += 19;
	}

	//if client has voted for a map, print this maps levelshot
	if (ent->client->mapvote > 0)
	{
		yofs += 10;
		Com_sprintf (entry, sizeof(entry),
			"xm %i yv %i picn %s ",
			-5*20, yofs + -60-49, maplist[vote_set[ent->client->mapvote]]);
		j = (int)strlen(entry);
		if (stringlength + j < max_layout)
		{
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
	}

	{
		static const char *votenote = "xm -215 yb -40 dmstr 552 \"[Hit F1 (score) for scoreboard]\" ";
		j = (int)strlen(votenote);
		if (stringlength + j < max_layout)
		{
			strcpy (string + stringlength, votenote);
			stringlength += j;
		}
	}

	gi.WriteByte (svc_layout);
	gi.WriteString (string);
}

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
		if (slot == 0 || !Q_stricmp(ent->client->pers.ip, "loopback"))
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
	case 0: /* Enable / Disable bots */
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
		break;

	case 1: /* Autofill ON / OFF */
		if (jb_autofill && jb_autofill->value > 0)
			gi.cvar_set("jb_autofill", "0");
		else
			gi.cvar_set("jb_autofill", "1");
		break;

	case 2: /* Cycle Skill */
		{
			float cur = jb_skill ? jb_skill->value : 1.0f;
			int n = (int)(sizeof(skill_steps) / sizeof(skill_steps[0]));
			int k, next_idx = 0;
			char buf[16];
			for (k = 0; k < n; k++)
			{
				if (skill_steps[k] > cur + 0.05f)
				{
					next_idx = k;
					break;
				}
			}
			Com_sprintf(buf, sizeof(buf), "%.2f", skill_steps[next_idx]);
			gi.cvar_set("jb_skill", buf);
		}
		break;

	case 3: /* Bot Chat ON / OFF */
		if (jb_chat && jb_chat->value > 0)
			gi.cvar_set("jb_chat", "0");
		else
			gi.cvar_set("jb_chat", "1");
		break;

	case 4: /* Target Players (Auto / explicit even targets) */
		{
			int cur = jb_min_players ? (int)jb_min_players->value : 0;
			int n = (int)(sizeof(target_steps) / sizeof(target_steps[0]));
			int k, next_val = 0;
			char buf[16];
			for (k = 0; k < n; k++)
			{
				if (target_steps[k] > cur && target_steps[k] <= mc)
				{
					next_val = target_steps[k];
					break;
				}
			}
			Com_sprintf(buf, sizeof(buf), "%d", next_val);
			gi.cvar_set("jb_min_players", buf);
			gi.cvar_set("jb_max_players", buf);
		}
		break;

	case 5: /* Add Bot */
		if (!jb_enable || jb_enable->value <= 0)
			gi.cvar_set("jb_enable", "1");
		JB_SpawnBot("random", 0, 1.0f, true);
		break;

	case 6: /* Remove Bot */
		JB_RemoveBalancedBot();
		break;

	case 7: /* Rebalance Teams */
		JB_RebalanceTeams();
		break;

	case 8: /* Close Menu */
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
	char	string[KPX_MAX_LAYOUT];
	char	rows[JB_MENU_ITEM_COUNT][64];
	char	target_str[32];
	int		max_layout = kpx_active ? (KPX_MAX_LAYOUT - 256) : 1024;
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
	{
		if (teamplay && teamplay->value)
			Com_sprintf(target_str, sizeof(target_str), "Auto (%dv%d)", t1, t2);
		else
			Com_sprintf(target_str, sizeof(target_str), "Auto (%d)", tdm);
	}
	else if (teamplay && teamplay->value)
	{
		Com_sprintf(target_str, sizeof(target_str), "%d (%dv%d)", tdm, t1, t2);
	}
	else
	{
		Com_sprintf(target_str, sizeof(target_str), "%d", tdm);
	}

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

	Com_sprintf(entry, sizeof(entry), "xm -190 yv -120 dmstr 863 \"Joybots Admin Menu\" ");
	j = (int)strlen(entry);
	strcpy(string + stringlength, entry);
	stringlength += j;

	if (teamplay && teamplay->value)
		Com_sprintf(entry, sizeof(entry), "xm -190 yv -100 dmstr 663 \"Bots:%d (D:%d N:%d) Cap:%d\" ",
			JB_CountBots(0), JB_CountBots(1), JB_CountBots(2), (int)(maxclients ? maxclients->value : 0));
	else
		Com_sprintf(entry, sizeof(entry), "xm -190 yv -100 dmstr 663 \"Bots:%d Humans:%d Cap:%d\" ",
			JB_CountBots(0), JB_CountActiveHumans(0), (int)(maxclients ? maxclients->value : 0));
	j = (int)strlen(entry);
	if (stringlength + j < max_layout)
	{
		strcpy(string + stringlength, entry);
		stringlength += j;
	}

	yofs = -76;
	for (i = 0; i < JB_MENU_ITEM_COUNT; i++)
	{
		if (i == cursor)
			Com_sprintf(entry, sizeof(entry), "yv %i dmstr 999 \"> %s\" ", yofs, rows[i]);
		else
			Com_sprintf(entry, sizeof(entry), "yv %i dmstr 777 \"  %s\" ", yofs, rows[i]);
		j = (int)strlen(entry);
		if (stringlength + j < max_layout)
		{
			strcpy(string + stringlength, entry);
			stringlength += j;
		}
		yofs += 19;
	}

	{
		static const char *hint = "xm -220 yb -40 dmstr 552 \"[1-8 or [ / ] + Enter | 'menu' to close]\" ";
		j = (int)strlen(hint);
		if (stringlength + j < max_layout)
		{
			strcpy(string + stringlength, hint);
			stringlength += j;
		}
	}

	gi.WriteByte (svc_layout);
	gi.WriteString (string);
}

//===================================================================
//===================================================================
//===================================================================

void MOTDScoreboardMessage (edict_t *ent)
{
	char	entry[1024];
	char	string[KPX_MAX_LAYOUT];
	int		max_layout = KPX_MaxLayout (ent, 1024);
	int		stringlength;
	int		i, j;
	int		yofs;
	const char	*seperator = "==================================";

	string[0] = 0;
	stringlength = 0;

	yofs = 110 - num_MOTD_lines * 10;
	if (yofs < 0 )
		yofs = 0;

	KPX_AppendMotdBrandHeader (ent, string, &stringlength, &yofs);

	GetGameModeMessage (entry, yofs + 200);
	KPX_AppendMotdBody (string, &stringlength, max_layout, &yofs, (int)strlen (entry) + 8, seperator);

	i = GetGameModeMessage(entry, yofs);
	j = strlen(entry);
	if (stringlength + j < max_layout)
	{
		strcpy (string + stringlength, entry);
		stringlength += j;
		yofs = i;
	}
	else
	{
		i = GetGameModeMessageCompact (entry, yofs);
		j = (int)strlen (entry);
		if (stringlength + j < max_layout)
		{
			strcpy (string + stringlength, entry);
			stringlength += j;
			yofs = i;
		}
	}

	if (ent->client->pers.version < 121)
	{
		yofs += 30;
		Com_sprintf (entry, sizeof(entry), "xm %i yv %i dmstr 990 \"Warning: You are using an old version of Kingpin.\" "
			"xm %i yv %i dmstr 990 \"You should download and install the v1.21 patch.\" ",
			-5*49, yofs + -60-49, -5*49, yofs + -60-49+20);
		j = strlen(entry);
		if (stringlength + j < max_layout)
		{
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
	}
	else
	{
		int rate = atoi(Info_ValueForKey(ent->client->pers.userinfo, "rate"));
		if (rate < 15000)
		{
			yofs += 30;
			Com_sprintf (entry, sizeof(entry), "xm %i yv %i dmstr 990 \"Warning: You currently have 'rate' set to only %d.\" "
				"xm %i yv %i dmstr 990 \"If you have broadband, at least 15000 is recommended.\" ",
				-5*52, yofs + -60-49, rate, -5*52, yofs + -60-49+20);
			j = strlen(entry);
			if (stringlength + j < max_layout)
			{
				strcpy (string + stringlength, entry);
				stringlength += j;
			}
		}
	}

	gi.WriteByte (svc_layout);
	gi.WriteString (string);
}

//===================================================================
//===================================================================
//===================================================================

void RejoinScoreboardMessage (edict_t *ent)
{
	char	entry[1024];
	char	string[KPX_MAX_LAYOUT];
	int		max_layout = KPX_MaxLayout (ent, 1024);
	int		stringlength;
	int		i, j;
	int		yofs;
	const char	*seperator = "==================================";
	const char	*rejoinheader[] =
		{
			"You were just playing on this server.",
			"Would you like to continue where you left off?",
			NULL
		};
	const char	*choices[] =
		{
			"1 - Yes",
			"2 - No",
			NULL
		};

	string[0] = 0;
	stringlength = 0;
	yofs = 100;

	KPX_AppendMotdBrandHeader (ent, string, &stringlength, &yofs);
	yofs += 10;

	Com_sprintf (entry, sizeof(entry),
		"xm %i yv %i dmstr 772 \"%s\" ",
		-5*strlen(seperator), yofs + -60-49, seperator );
	j = strlen(entry);
	strcpy (string + stringlength, entry);
	stringlength += j;
	yofs += 30;

	for (i=0; rejoinheader[i]; i++)
	{
		Com_sprintf (entry, sizeof(entry),
			"xm %i yv %i dmstr 999 \"%s\" ",
			-5*strlen(rejoinheader[i]), yofs + -60-49, rejoinheader[i] );
		j = strlen(entry);
		if (stringlength + j > max_layout)
			break;
		strcpy (string + stringlength, entry);
		stringlength += j;
		yofs += 20;
	}
	yofs += 30;

	for (i=0; choices[i]; i++)
	{
		Com_sprintf (entry, sizeof(entry), "xm %i yv %i dmstr 999 \"    %s\" ",
			-5*15, yofs + -60-49, choices[i]);
		j = strlen(entry);
		if (stringlength + j < max_layout)
		{
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
		yofs += 20;
	}

	gi.WriteByte (svc_layout);
	gi.WriteString (string);
}

/*
==================
GrabDaLootScoreboardMessage

==================
*/
void GrabDaLootScoreboardMessage (edict_t *ent)
{
	char	entry[1024];
	char	string[KPX_MAX_LAYOUT];
	int		max_layout = kpx_active ? (KPX_MAX_LAYOUT - 256) : 1024;
	int		stringlength;
	int		i, j, k;
	int		sorted[MAX_CLIENTS] = {0};
	int		sortedscores[MAX_CLIENTS];
	int		score, total, real_total;
	int		x;
	gclient_t	*cl;
	edict_t		*cl_ent;
	char	*tag;
	int		team;
	const char *header;
	const char	*headerb = "NAME         ping hits depst ";
	const char	*headerd = "NAME         ping hits deaths";
	const char	*headera = "NAME         ping  acc   fav ";
	const char	*headers = "NAME          acc  fav stole ";
	int		yofs=0, avping = 0, tp = 0, tc = 0;
	int		tmax;
	int setup = (level.modeset == PREGAME || (level.modeset == MATCHSETUP && (!level.intermissiontime || level.framenum >= level.startframe + 150)));

	if (ent->client->showscores == SCOREBOARD)
		header = teamplay->value == 4 ? headerd : headerb;
	else
		header = teamplay->value == 4 ? headera : headers;

	x = (-1*strlen(header) - 2) * 10;	// 10 pixels per char

	string[0] = 0;
	stringlength = 0;

	if (!ent->client->showscores)
		goto skipscores;

	Com_sprintf (entry, sizeof(entry), "xm %i yt 5 dmstr 752 \"%s\" ", -5*strlen(level.mapname), level.mapname);
	j = strlen(entry);
	strcpy (string + stringlength, entry);
	stringlength += j;

	if (ent->client->showscores == SCOREBOARD)
	{
		if (setup || level.modeset == MATCHCOUNT || (ent->client->pers.spectator == SPECTATING && level.modeset == MATCH))
		{
			yofs=GetGameModeMessage(entry, yofs);
			j = strlen(entry);
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
		
		if (setup || (ent->client->pers.spectator == SPECTATING && level.modeset != MATCHCOUNT && level.modeset != MATCH && !level.intermissiontime))
		{
			// print the team selection header
			Com_sprintf (entry, sizeof(entry),
				"xm %i yv %i dmstr 999 \"Press the corresponding number to join a team:\" ",
				-5*46, yofs + -60-49);
			j = strlen(entry);
			strcpy (string + stringlength, entry);
			stringlength += j;
			yofs += 30;

			for (team=1; team<=2; team++)
			{
				Com_sprintf (entry, sizeof(entry),
					"xm %i yv %i dmstr 999 \"%i - %s\" ",
					-9*10, yofs + -60-49, team, team_names[team]);
				j = strlen(entry);
				strcpy (string + stringlength, entry);
				stringlength += j;
				yofs += 20;
			}
			yofs += 10;
		}
		else if (level.modeset == MATCHSETUP && level.intermissiontime)
		{
			Com_sprintf (entry, sizeof(entry), "xm %i yv %i dmstr 999 \"Match Result\" ",
				-5*12, yofs + -60-49);
			j = strlen(entry);
			strcpy (string + stringlength, entry);
			stringlength += j;
			yofs += 30;
		}
	}

	tmax = (max_layout - 300 - stringlength) / (ent->client->showscores == SCOREBOARD ? 24 : 48) / 2;

	for (team=1; team<=2; team++)
	{
		// Team header
		Com_sprintf (entry, sizeof(entry),
			"xm %i yv %i tscore %i xm %i dmstr 677 \"%s\" teampic %i ",
			x+14*10, yofs + -60-49, team, x, team_names[team], team );
		j = strlen(entry);
		strcpy (string + stringlength, entry);
		stringlength += j;

		// sort the clients by score
		total = 0;
		for (i=0 ; i<game.maxclients ; i++)
		{
			cl_ent = g_edicts + 1 + i;
			if (!cl_ent->inuse || game.clients[i].pers.team != team)
				continue;

			if (teamplay->value==4) 
				score = (game.clients[i].resp.score<<8) - game.clients[i].resp.deposited;
			else
				score = (game.clients[i].resp.deposited<<4) + game.clients[i].resp.score;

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
		if (total>tmax) total=tmax;

		Com_sprintf (entry, sizeof(entry),
			"yv %i dmstr 663 \"%s\" ",
			yofs + -60-21, header );
		j = strlen(entry);
		strcpy (string + stringlength, entry);
		stringlength += j;

		for (i=0 ; i<total ; i++)
		{
			cl = &game.clients[sorted[i]];
			cl_ent = g_edicts + 1 + sorted[i];

			if (cl_ent == ent)
				tag = "990";
			else if (cl_ent->client->pers.rconx[0])
				tag = "096";
			else if (cl_ent->client->pers.admin > NOT_ADMIN)
				tag = "779";
			else
				tag = "999";	// fullbright

			if (ent->client->showscores == SCOREBOARD)
			{
				Com_sprintf (entry, sizeof(entry),
					"yv %i ds %s %i %i %i %i ",
					yofs + -60+i*17, tag, sorted[i], cl->ping, cl->resp.score, cl->resp.deposited);
			}
			else
			{
				int fc = 0;
				const char *fn = "-";
				for (j=0; j<8; j++)
				{
					if (cl->resp.fav[j] > fc)
					{
						fc = cl->resp.fav[j];
						fn = weapnames[j];
					}
				}
				if (teamplay->value == 4)
					Com_sprintf (entry, sizeof(entry),
						"yv %i dmstr %s \"%-13s%4i %4i  %4s\" ",
						yofs + -60+i*17, tag, cl->pers.netname, cl->ping,
						cl->resp.accshot ? cl->resp.acchit * 1000 / cl->resp.accshot : 0, fn);
				else
					Com_sprintf (entry, sizeof(entry),
						"yv %i dmstr %s \"%-13s%4i %4s %5i\" ",
						yofs + -60+i*17, tag, cl->pers.netname,
						cl->resp.accshot ? cl->resp.acchit * 1000 / cl->resp.accshot : 0, fn, cl->resp.stole);
			}
			tp += cl->ping;
			tc++;
			j = strlen(entry);
			if (stringlength + j > max_layout)
				break;
			strcpy (string + stringlength, entry);
			stringlength += j;
		}

		if (real_total > i || (ent->client->showscores == SCOREBOARD && real_total > 1))
		{	// show the nuber of undisplayed players
			avping = tp / tc;
			Com_sprintf (entry, sizeof(entry),
				ent->client->showscores == SCOREBOARD ? "yv %i dmstr 777 \"(%i players, %i avg)\" " : "yv %i dmstr 777 \"(%i players)\" ",
				yofs + -60+i*17 + 6, real_total, avping );
			j = strlen(entry);
			if (stringlength + j > max_layout)
				break;
			strcpy (string + stringlength, entry);
			stringlength += j;
		}

		x = -8;
		avping = tp = tc = 0;
	}

	if (level.modeset == ENDGAMEVOTE)
	{
		static const char *votenote = "xm -230 yb -40 dmstr 552 \"[Hit your scoreboard key (f1) for the vote menu]\" ";
		j = strlen(votenote);
		if (stringlength + j < max_layout)
		{
			strcpy (string + stringlength, votenote);
			stringlength += j;
		}
	}

skipscores:
	
	if (ent->client->pers.spectator == SPECTATING && (level.modeset == PUBLIC || level.modeset == MATCH))
	{
		GetChaseMessage(ent,entry);
		j = strlen(entry);
		if (stringlength + j < max_layout)
		{
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
	}

	gi.WriteByte (svc_layout);
	gi.WriteString (string);
}


/*
==================
DeathmatchScoreboardMessage

==================
*/
void DeathmatchScoreboardMessage (edict_t *ent)
{
	char	entry[1024];
	char	string[KPX_MAX_LAYOUT];
	int		max_layout = kpx_active ? (KPX_MAX_LAYOUT - 256) : 1024;
	int		stringlength;
	int		i, j, k;
	int		sorted[MAX_CLIENTS] = {0};
	int		sortedscores[MAX_CLIENTS];
	int		score, total, realtotal;
	gclient_t	*cl;
	edict_t		*cl_ent;
	char	*tag;
	int		tmax;

	string[0] = 0;
	stringlength = 0;

	if (!ent->client->showscores)
		goto skipscores;
		
	// sort the clients by score
	total = 0;
	for (i=0 ; i<game.maxclients ; i++)
	{
		cl_ent = g_edicts + 1 + i;
		if (!cl_ent->inuse || (cl_ent->client->pers.spectator == SPECTATING && !level.intermissiontime))
			continue;

		if (fph_scoreboard)
			score = game.clients[i].resp.time ? game.clients[i].resp.score * 36000 / game.clients[i].resp.time : 0;
		else
			score = (game.clients[i].resp.score<<8) - game.clients[i].resp.deposited;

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

	realtotal = total;

	Com_sprintf (entry, sizeof(entry), "xm %i yt 5 dmstr 752 \"%s\" ", -5*strlen(level.mapname), level.mapname);
	j = strlen(entry);
	strcpy (string + stringlength, entry);
	stringlength += j;

	// Send the current leader
	if (total && game.clients[sorted[0]].resp.time)
	{
		Com_sprintf (entry, sizeof(entry),
			"leader %i ",
			sorted[0] );
		j = strlen(entry);
		strcpy (string + stringlength, entry);
		stringlength += j;
	}

	// header
	if (ent->client->showscores == SCOREBOARD)
	{
		if (fph_scoreboard)
			Com_sprintf (entry, sizeof(entry),
				"xr %i yv %i dmstr 663 \"NAME         ping hits   fph\" ",
				-36*10 - 10, -60+-21 );
		else
			Com_sprintf (entry, sizeof(entry),
				"xr %i yv %i dmstr 663 \"NAME         ping time  hits\" ",
				-36*10 - 10, -60+-21 );
	}
	else
		Com_sprintf (entry, sizeof(entry),
			"xr %i yv %i dmstr 663 \"NAME        deaths  acc  fav\" ",
			-36*10 - 10, -60+-21 );
	j = strlen(entry);
	strcpy (string + stringlength, entry);
	stringlength += j;

	tmax = (max_layout - stringlength) / 48;
	if (total > tmax) total = tmax - 1;

	for (i=0 ; i<total ; i++)
	{
		cl = &game.clients[sorted[i]];
		cl_ent = g_edicts + 1 + sorted[i];

		if (cl_ent == ent)
			tag = "990";
		else if (cl_ent->client->pers.rconx[0])
			tag = "096";
		else if (cl_ent->client->pers.admin > NOT_ADMIN)
			tag = "779";
		else
			tag = "999";	// fullbright

		if (ent->client->showscores == SCOREBOARD)
		{
			if (fph_scoreboard)
				Com_sprintf (entry, sizeof(entry),
					"yv %i ds %s %i %i %i %i ",
					-60+i*17, tag, sorted[i], cl->ping, cl->resp.score, cl->resp.time ? cl->resp.score * 36000 / cl->resp.time : 0);
			else
				Com_sprintf (entry, sizeof(entry),
					"yv %i ds %s %i %i %i %i ",
					-60+i*17, tag, sorted[i], cl->ping, cl->resp.time/600, cl->resp.score );
		}
		else
		{
			int fc = 0;
			const char *fn = "-";
			for (j=0; j<8; j++)
			{
				if (cl->resp.fav[j] > fc)
				{
					fc = cl->resp.fav[j];
					fn = weapnames[j];
				}
			}
			Com_sprintf (entry, sizeof(entry),
				"yv %i dmstr %s \"%-13s %4i %4i %4s\" ",
				-60+i*17, tag, cl->pers.netname, cl->resp.deposited, cl->resp.accshot?cl->resp.acchit*1000/cl->resp.accshot:0, fn);
		}
		j = strlen(entry);
		strcpy (string + stringlength, entry);
		stringlength += j;
	}

	if (realtotal > i)
	{
		Com_sprintf (entry, sizeof(entry),
			"yv %i dmstr 777 \"(%i players)\" ",
			-60+i*17+6, realtotal );
		j = strlen(entry);
		strcpy (string + stringlength, entry);
		stringlength += j;
	}

	if (level.modeset == ENDGAMEVOTE)
	{
		static const char *votenote = "xm -230 yb -40 dmstr 552 \"[Hit your scoreboard key (f1) for the vote menu]\" ";
		j = strlen(votenote);
		if (stringlength + j < max_layout)
		{
			strcpy (string + stringlength, votenote);
			stringlength += j;
		}
	}

skipscores:
	
	if (ent->client->pers.spectator == SPECTATING && (level.modeset == PUBLIC || level.modeset == MATCH))
	{
		GetChaseMessage(ent,entry);
		j = strlen(entry);
		if (stringlength + j < max_layout)
		{
			strcpy (string + stringlength, entry);
			stringlength += j;
		}
	}

	gi.WriteByte (svc_layout);
	gi.WriteString (string);
}

/*
==================
DeathmatchScoreboard

Draw instead of help message.
Note that it isn't that hard to overflow the 1400 byte message limit!
==================
*/

// Papa - Here is where i determine what scoreboard to display

void DeathmatchScoreboard (edict_t *ent)
{
	if (JB_IsBot (ent))
		return;

	if (ent->client->showscores == SCORE_MAP_VOTE && level.modeset != ENDGAMEVOTE)
		ent->client->showscores = NO_SCOREBOARD;

	if (ent->client->showscores == SCORE_MOTD)
		MOTDScoreboardMessage (ent);
	else if (ent->client->showscores == SCORE_REJOIN)
		RejoinScoreboardMessage (ent);
	else if (ent->client->showscores == SPECTATORS)
		SpectatorScoreboardMessage (ent);
	else if (ent->client->showscores == SCORE_MAP_VOTE)
		VoteMapScoreboardMessage(ent);
	else if (ent->client->showscores == SCORE_JB_MENU)
		JB_MenuScoreboardMessage(ent);
	else if (teamplay->value)
		GrabDaLootScoreboardMessage (ent);
	else
		DeathmatchScoreboardMessage (ent);	

	gi.unicast (ent, !ent->client->resp.scoreboard_frame);

	ent->client->resp.scoreboard_frame = level.framenum;
	if (ent->client->showscores == SCORE_REJOIN)
		ent->client->resp.scoreboard_frame += 10000; // no need to refresh rejoin message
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
	int		i;
	edict_t	*dood;

	ent->client->showinventory = false;

	if (ent->client->showscores == SCORE_REJOIN)
	{
		ClientRejoin(ent, false);
		return;
	}

	if (ent->client->showscores == SCORE_JB_MENU)
	{
		JB_MenuClose(ent);
		return;
	}

	if (ent->client->showscores == SCOREBOARD)
	{
		for_each_player(dood, i)
		{
			if (dood->client->pers.spectator != SPECTATING && dood->client->resp.time)
			{
				ent->client->showscores = SCOREBOARD2;
				break;
			}
		}
		if (ent->client->showscores != SCOREBOARD2) goto skipscoreboard2;
	}
	else if (ent->client->showscores == SCOREBOARD2)
	{
skipscoreboard2:
		ent->client->showscores = NO_SCOREBOARD;
		if (teamplay->value || !level.intermissiontime)
		{
			for (i=0 ; i<maxclients->value ; i++)
			{
				dood = g_edicts + 1 + i;
				if (dood->client && ((dood->inuse && dood->client->pers.spectator == SPECTATING) || (!dood->inuse && dood->client->pers.connected && (kpded2 || curtime - dood->client->pers.lastpacket < 120000))))
				{
					ent->client->showscores = SPECTATORS;
					break;
				}
			}
		}
	}
	else if (ent->client->showscores == SPECTATORS)
		ent->client->showscores = NO_SCOREBOARD;
	else
		ent->client->showscores = SCOREBOARD;

	if (ent->client->showscores == NO_SCOREBOARD && (level.intermissiontime
			|| (level.modeset == MATCH && no_spec->value && !ent->client->pers.admin && !ent->client->pers.rconx[0])))
	{
		if (level.modeset == ENDGAMEVOTE)
			ent->client->showscores = SCORE_MAP_VOTE;
		else
			ent->client->showscores = SCOREBOARD;
	}

	ent->client->resp.scoreboard_frame = 0;
}



/*
==================
Cmd_Help_f

Display the current help message
==================
*/
void Cmd_Help_f (edict_t *ent, int page)
{
	// this is for backwards compatability
	Cmd_Score_f (ent);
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

	// if chasecam, show stats of player we are following
	if (ent->client->chase_target && ent->client->chase_target->client)
	{
		memcpy( ent->client->ps.stats, ent->client->chase_target->client->ps.stats, sizeof( ent->client->ps.stats ) );
		ent->client->ps.stats[STAT_LAYOUTS] = true;

		// keep own score
		ent->client->ps.stats[STAT_FRAGS] = ent->client->resp.score;
		ent->client->ps.stats[STAT_DEPOSITED] = ent->client->resp.deposited;

		return;
	}

	//
	// health
	//
	// JOSEPH 23-MAR-99
	{	
		int     index1, index2, index3;
		
		item = FindItem ("Cash");
		index1 = ITEM_INDEX (item);
		item = FindItem ("Large Cash Bag");
		index2 = ITEM_INDEX (item);
		item = FindItem ("Small Cash Bag");
		index3 = ITEM_INDEX (item);
		
		if (!((ent->client->ps.stats[STAT_PICKUP_STRING] == KPX_CS_ITEMS()+index1) ||
			  (ent->client->ps.stats[STAT_PICKUP_STRING] == KPX_CS_ITEMS()+index2) ||
			  (ent->client->ps.stats[STAT_PICKUP_STRING] == KPX_CS_ITEMS()+index3)))
			ent->client->ps.stats[STAT_CASH_PICKUP] = 0;

		if (ent->client->invincible_framenum > level.framenum &&
			((ent->client->invincible_framenum - level.framenum) & 4) &&
			ent->client->pers.spectator != SPECTATING)
		{
			item = FindItem ("Helmet Armor Heavy");
			ent->client->ps.stats[STAT_ARMOR1] = 2023;
			item = FindItem ("Jacket Armor heavy");
			ent->client->ps.stats[STAT_ARMOR2] = 2023;
			item = FindItem ("Legs Armor Heavy");
			ent->client->ps.stats[STAT_ARMOR3] = 2023;
		}
		else
		{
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
	}
	// END JOSEPH

	ent->client->ps.stats[STAT_HEALTH] = ent->health;

	//
	// ammo
	//
	
	// JOSEPH 28-APR-99
	if (!ent->client->ammo_index)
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

	if ((item) && (item->pickup_name) && (((!strcmp(item->pickup_name, "Gas")))))
	{
		ent->client->ps.stats[STAT_CLIP] = -1;
	}
	else
	{
		ent->client->ps.stats[STAT_CLIP] = ent->client->pers.weapon_clip[ent->client->clip_index];
	}
	// END JOSEPH
	
	//
	// money
	//

	// Ridah, 26-may-99, show frag count
	if (teamplay->value != 1)
		ent->client->ps.stats[STAT_CASH] = ent->client->resp.score;
	else	// show cash
		ent->client->ps.stats[STAT_CASH] = ent->client->pers.currentcash;

	ent->client->ps.stats[STAT_FORCE_HUD] = 0;
	// END JOSEPH

	// JOSEPH 4-MAR-99
	ent->client->ps.stats[STAT_HIDE_HUD] = 0;
	// END JOSEPH    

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


// Papa - Here is the Timer for the hud
	{
		int framenum = level.framenum - level.startframe;
		if (level.modeset == PREGAME)
			ent->client->ps.stats[STAT_TIMER] = ((359 - framenum) / 10);

		else if (level.modeset == MATCHCOUNT)
			ent->client->ps.stats[STAT_TIMER] =	((159 - framenum) / 10);

		else if (level.modeset == ENDGAME)
			ent->client->ps.stats[STAT_TIMER] =	((209 - framenum) / 10);

		else if (level.modeset == ENDGAMEVOTE)
			ent->client->ps.stats[STAT_TIMER] =	((309 - framenum) / 10);

		else if ((level.modeset == MATCH) || (level.modeset == PUBLIC) && (int)timelimit->value)
			if (framenum > (((int)timelimit->value  * 600) - 600))  
				ent->client->ps.stats[STAT_TIMER] = ((((int)timelimit->value * 600) + 9 - framenum) / 10);
			else
				ent->client->ps.stats[STAT_TIMER] = ((((int)timelimit->value * 600) - framenum) / 600);
		else 
			ent->client->ps.stats[STAT_TIMER] = 0;

		if (ent->client->ps.stats[STAT_TIMER] < 0 )
			ent->client->ps.stats[STAT_TIMER] = 0;
	}
	
	// END JOSEPH

	//
	// selected item
	//
	ent->client->ps.stats[STAT_SELECTED_ITEM] = ent->client->pers.selected_item;

	//
	// layouts
	//
	ent->client->ps.stats[STAT_LAYOUTS] = (ent->client->pers.spectator == SPECTATING);

	{
		if (ent->client->pers.health <= 0 || level.intermissiontime
			|| ent->client->showscores || JB_IsDebugHudEnabled(ent))
			ent->client->ps.stats[STAT_LAYOUTS] |= 1;
		if (ent->client->showinventory && ent->client->pers.health > 0)
			ent->client->ps.stats[STAT_LAYOUTS] |= 2;
	}

	//
	// frags
	//
	ent->client->ps.stats[STAT_FRAGS] = ent->client->resp.score;
	ent->client->ps.stats[STAT_DEPOSITED] = ent->client->resp.deposited;

	// Teamplay
	if (teamplay->value)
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

		if (teamplay->value == 1)
		{
			// show bagged cash
			ent->client->ps.stats[STAT_BAGCASH] = ent->client->pers.bagcash;
			ent->client->ps.stats[23] = 0;
			if (ent->client->pers.team)
			{
				vec3_t dir, start, end;
				trace_t tr;
				AngleVectors( ent->client->ps.viewangles, dir, NULL, NULL );
				VectorCopy( ent->s.origin, start );
				start[2] += ent->viewheight;
				VectorMA( start, 4000, dir, end );
				tr = gi.trace( start, NULL, NULL, end, ent, MASK_SHOT );
				if (tr.fraction < 1 && tr.ent->client && ent->client->pers.team == tr.ent->client->pers.team)
					ent->client->ps.stats[23] = tr.ent->client->pers.bagcash + tr.ent->client->pers.currentcash;
			}
		}

		// team indicators (ifeq/bit statusbar options aren't supported by Kingpin so need to use 2 stat slots)
		ent->client->ps.stats[24] = (ent->client->pers.team==1);
		ent->client->ps.stats[25] = (ent->client->pers.team==2);
	}
}

// JOSEPH 16-DEC-98
