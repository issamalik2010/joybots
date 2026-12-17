#include "g_local.h"
#include "g_func.h"
#include "m_player.h"
#include "bot/jb_bot.h"

#include "voice_punk.h"
#include "voice_bitch.h"

extern void ClientUserinfoChanged (edict_t *ent, char *userinfo);


#define CHECKFIXED(a)\
if (fixed_gametype) gi.cprintf(ent,PRINT_HIGH,"This server's game type may not be changed\n");\
else {gi.cvar_set(a,value);gi.cprintf(ent,PRINT_HIGH,"This setting will take effect with a map change\n");}

char votemap[32]; // MH: map vote


//------------------------------------------------------------------------------------
// snap - not used
/*
// BEGIN:	Xatrix/Ridah/Navigator/23-mar-1998
int		showpath_on=false;
edict_t	*showpath_ent;

void Cmd_NavDebugDest_f (edict_t *ent)
{
	if (deathmatch->value)
	{
		gi.cprintf(ent, PRINT_HIGH, "This command only available when deathmatch = 0\n");
		return;
	}

	if (!showpath_ent)
	{	// spawn it
		showpath_ent = G_Spawn();
		showpath_ent->s.modelindex = 255;
	}

	VectorCopy( ent->s.origin, showpath_ent->s.origin );
	gi.linkentity(showpath_ent);
}

void Cmd_NavDebugShowPath_f (edict_t *ent)
{
	if (deathmatch->value)
	{
		gi.cprintf(ent, PRINT_HIGH, "This command only available when deathmatch = 0\n");
		return;
	}

	if (!(showpath_on))
	{		// enable path

//		if (!ent->nav_build_data->debug_dest)
		{	// create it
			Cmd_NavDebugDest_f (ent);
		}

		showpath_on = true;
//		ent->nav_build_data->flags |= NBD_SHOWPATH;
	}
	else	// disable path
	{
		showpath_on = false;
//		ent->nav_build_data->flags &= ~NBD_SHOWPATH;

		// kill the destination entity
		G_FreeEdict(showpath_ent);
		showpath_ent = NULL;
	}
}

// Clears the nav_data for the current level
void Cmd_NavClear_f ( edict_t *self )
{
	if (deathmatch->value)
	{
		gi.cprintf(self, PRINT_HIGH, "This command only available when deathmatch = 0\n");
		return;
	}

	// clear the current nodes
	level.node_data->modified = false;
	NAV_PurgeActiveNodes ( level.node_data );

	// create the node data structure
	level.node_data = gi.TagMalloc (sizeof (active_node_data_t), TAG_GAME);
	NAV_InitActiveNodes	( level.node_data );
	NAV_WriteActiveNodes ( level.node_data, level.mapname );

	gi.AddCommandString( "echo \necho Cleared Navigational Data, closing down server.\necho \ndisconnect\n" );
}

// END:		Xatrix/Ridah/Navigator/23-mar-1998
*/
// end snap

//--------------------------------------------------------
// teamplay commands
extern void ClientBeginDeathmatch (edict_t *ent);

// Papa - add player to specator
void Cmd_Spec_f (edict_t *self)
{
	if (self->client->pers.spectator == SPECTATING && self->client->pers.team == 0)
		return;

	// snap - server overflow protection (MH: removed - handled in Cmd_Join_f)
/*	if (level.framenum < (self->switch_teams_frame + 20))
	{
		gi.cprintf(self,PRINT_HIGH,"Overflow protection: Unable to change team yet\n");
		return;
	}*/
	self->switch_teams_frame = level.framenum;


	if (teamplay->value && self->client->pers.team) 
		gi.bprintf (PRINT_MEDIUM, "%s left %s\n", self->client->pers.netname, team_names[self->client->pers.team]);


	// snap, VIP left the game, team2 wins
	if (!level.roundover && self->crashType == CRASH_VIP)
	{
		self->crashType = CRASH_NORMAL;
		level.round_end_frame = level.framenum;
		level.roundover = TRUE;
		level.roundover_type = VIP_LEFT;
	}

	// snap, bombholder drops bomb now if they spectate
	if(self->crashType == CRASH_BOMBHOLDER){ 

		gitem_t		*item;
		edict_t		*drop;

		item = FindItem("bomb"); 
		drop = Drop_Item (self, item);
		drop->spawnflags = DROPPED_PLAYER_ITEM;
		self->crashType = CRASH_NORMAL;

		gi.bprintf (PRINT_HIGH, "%s Dropped The Bomb!\n", self->client->pers.netname);
	}

	self->client->pers.team = 0;
	self->skins[0] = 0;
	self->move_frame = 0;

	if(self->playing_ingame == TRUE){
		self->playing_ingame = FALSE;
		ClientBeginDeathmatch( self );
	}
	else
	{
		char userinfo[MAX_INFO_STRING];
		memcpy (userinfo, self->client->pers.userinfo, sizeof(userinfo));
		ClientUserinfoChanged (self, userinfo);
	}

}


// Papa - add plater to a team
void Cmd_Join_f (edict_t *self, char *teamcmd)
{
	int	i;
	char str1[MAX_QPATH], varteam[MAX_QPATH];

	self->client->pers.idle = 0; // MH: reset idle timer

	// snap - server overflow protection
	if (self->switch_teams_frame && level.framenum < (self->switch_teams_frame + 20))
	{
		gi.cprintf(self,PRINT_HIGH,"Overflow protection: Unable to change team yet\n");
		return;
	}
	self->switch_teams_frame = level.framenum;


	strcpy( varteam, teamcmd );

	// search for the team-name

	if (varteam[0])
	{
		for (i=1; team_names[i]; i++)
		{
			strcpy(str1, team_names[i]);
			kp_strlwr(str1);
			kp_strlwr(varteam);

			if (strstr( str1, varteam ) == str1)
			{	// found a match

				if (self->client->pers.team == i)
					gi.cprintf( self, PRINT_HIGH, "Already a member of %s\n", team_names[i] );

				//snap, put a player on the team but not in game
				else if (i == 1 || i == 2)
				{

					edict_t		*doot;
					int			w;
					int			num_players_onteam=0;

					// snap- spawn point number checking
					for_each_player(doot,w){
						if(doot->client->pers.team == i)
							num_players_onteam++;
					}
					// MH: spawnpoints can now be shared by multiple players (in PutClientInServer)
/*					if( (i == 1 && num_players_onteam >= level.num_info_crash_start)
						|| (i == 2 && num_players_onteam >= level.num_info_gang_start) ){
						gi.centerprintf(self,"There are too many players\non the %s team.", team_names[i]); // MH: removed newline
						return;
					}*/
					// end spawn point number checking

					// snap, VIP left the game, team2 wins
					if (!level.roundover && self->crashType == CRASH_VIP)
					{
						self->crashType = CRASH_NORMAL;
						level.round_end_frame = level.framenum;
						level.roundover = TRUE;
						level.roundover_type = VIP_LEFT;
					}

					// snap, bombholder drops bomb now if they join another team
					if(self->crashType == CRASH_BOMBHOLDER){ 

						gitem_t		*item;
						edict_t		*drop;
						edict_t		*person;
						int			number;

						item = FindItem("bomb"); 
						drop = Drop_Item (self, item);
						drop->spawnflags = DROPPED_PLAYER_ITEM;
						self->crashType = CRASH_NORMAL;

						for_each_player(person, number)
							gi.cprintf(person, PRINT_CHAT, "\n> %s Dropped The Bomb!\n", self->client->pers.netname);

					}

					if(self->playing_ingame == TRUE){
						self->playing_ingame = FALSE;
						ClientBeginDeathmatch( self );
					}

					{
						char userinfo[MAX_INFO_STRING];
						self->client->pers.team = i;
						self->skins[0] = 0;
						self->move_frame = 0;
						memcpy (userinfo, self->client->pers.userinfo, sizeof(userinfo));
						ClientUserinfoChanged (self, userinfo);
					}

					gi.bprintf( PRINT_HIGH, "%s joined %s\n", self->client->pers.netname, team_names[i] );

					if(level.modeset == PRE_MATCH || (level.modeset == MATCH && level.startframe + 100 > level.framenum) ){ // MH: reduced late join window to 10s

						self->playing_ingame = TRUE;
						ClientBeginDeathmatch( self );
						
						self->client->resp.is_spawn = true;
					}
					else if (level.modeset == MATCH)
					{
						gi.centerprintf(self,
							"10 Seconds Have Passed Since\n"
							"Round Start. You Are Set To\n"
							"Play On %s Next Round!",
							team_names[i]);
						ChaseNext(self, 0); // MH: chase a teammate in the meantime
					}

				}
				return;
			}
		}

		gi.cprintf( self, PRINT_HIGH, "Un-matched team: %s\n", varteam );
	}
}

//--------------------------------------------------------
/*
void Cmd_GetTexture_f (edict_t *self)
{
	vec3_t	start, end;
	vec3_t	fwd;
	trace_t	tr;

	if (deathmatch->value)
	{
		gi.cprintf(self, PRINT_HIGH, "This command only available when deathmatch = 0\n");
		return;
	}

	// trace a line and print the texture we hit
	AngleVectors( self->client->v_angle, fwd, NULL, NULL );
	VectorCopy( self->s.origin, start );
	start[2] += self->viewheight;

	VectorMA( start, 2048, fwd, end );

	tr = gi.trace( start, NULL, NULL, end, self, MASK_SOLID - CONTENTS_MONSTER );

	if (tr.fraction < 1 && tr.surface && tr.surface->name)
	{
		if (tr.surface->value > ((int)(level.time*10) - 3))
		{
			gi.cprintf( self, PRINT_HIGH, "Saving texture: %s\n", tr.surface->name );

			{
				cvar_t	*game_dir, *base_dir;
				char	filename[MAX_QPATH], dir[MAX_QPATH];
				FILE	*f;

				game_dir = gi.cvar("game", "", 0);
				base_dir = gi.cvar("basedir", "", 0);

				// dir, eg: .\main\maps
				strcpy( dir, base_dir->string);
				strcat( dir, DIR_SLASH);

				strcat( dir, "source");
				strcat( dir, DIR_SLASH);
				strcat( dir, "ref_gl");

				// filename, eg: .\main\maps\skidrow.pnt
				strcpy( filename, dir);
				strcat( filename, DIR_SLASH);
				strcat( filename, "specular_textures.h");

				// try and open the file for writing
				f = fopen ( filename, "a+b");
				if (!f)
				{
					gi.cprintf( self, PRINT_HIGH, "Couldn't open %s for writing.\n", filename);
					return;
				}

				fprintf( f, "\"%s\",\n", tr.surface->name );

				fclose( f );

				gi.cprintf( self, PRINT_HIGH, "Saved.\n" );
			}
		}
		else
		{
			gi.cprintf( self, PRINT_HIGH, "Hit texture: %s\n", tr.surface->name );
		}

		tr.surface->value = (int)(level.time*10);
	}
}

void Cmd_GearUp_f (edict_t *self)
{
	vehicle_t *vehicle;

	if (!self->vehicle_index)
	{
		gi.cprintf( self, PRINT_HIGH, "You aren't in a vehicle, can't change gears.\n");
		return;
	}

	vehicle = &global_vehicles[self->vehicle_index - 1];

	vehicle->gear++;
	if (vehicle->gear == vehicle->def->gearbox->num_gears)
		vehicle->gear--;

}

void Cmd_GearDown_f (edict_t *self)
{
	vehicle_t *vehicle;

	if (!self->vehicle_index)
	{
		gi.cprintf( self, PRINT_HIGH, "You aren't in a vehicle, can't change gears.\n");
		return;
	}

	vehicle = &global_vehicles[self->vehicle_index - 1];

	vehicle->gear--;
	if (vehicle->gear < 0)
		vehicle->gear = vehicle->def->gearbox->num_gears - 1;
}

// Saves the current LightPaint data
void Cmd_BurnSave_f (edict_t *self)
{
	cvar_t	*game_dir, *base_dir;
	char	filename[MAX_QPATH], dir[MAX_QPATH];
	int		i;
	FILE	*f;

	if (deathmatch->value)
	{
		gi.cprintf(self, PRINT_HIGH, "This command only available when deathmatch = 0\n");
		return;
	}

	game_dir = gi.cvar("game", "", 0);
	base_dir = gi.cvar("basedir", "", 0);

	// dir, eg: .\main\maps
	strcpy( dir, base_dir->string);
	strcat( dir, DIR_SLASH);

	if (strlen(game_dir->string) == 0)
		strcat( dir, "main");
	else
		strcat( dir, game_dir->string);

	strcat( dir, DIR_SLASH);
	strcat( dir, "maps");

	// filename, eg: .\main\maps\skidrow.pnt
	strcpy( filename, dir);
	strcat( filename, DIR_SLASH);
	strcat( filename, level.mapname);
	strcat( filename, ".pnt");

	// try and open the file for writing
	f = fopen ( filename, "a+b");
	if (!f)
	{
		gi.cprintf( self, PRINT_HIGH, "Couldn't open %s for writing.\n", filename);
		return;
	}

	for (i=0; i<num_lpbuf; i++)
	{
		fwrite( lpbuf[i], LP_SIZE, 1, f );

		free( lpbuf[i] );
	}

	num_lpbuf = 0;

	fclose( f );

	gi.cprintf( self, PRINT_HIGH, "Saved LightPaint to %s.\n", filename);
}

#if 0	// turn this off once we have the tables (not used by actual game code)

//-------------------------------------------------------------
// Ridah, only used to calculate the new x_anorms.h
void Cmd_Anorms_f (void)
{
	#define	NUM_PITCH_STEPS	8

	vec3_t	angles;
	int		step, yawstep;
	int		step_sections[9] = {32,28,24,20,16,12,8,4};

	vec3_t	out_normals[256];
	int		count=0;

	if (maxclients->value > 1)
		return;

	VectorClear( angles );

	// do the positive pitch step
	for (step=0; step < NUM_PITCH_STEPS; step++)
	{

		angles[PITCH] = ((90.0 / NUM_PITCH_STEPS) * (float)step);

		// go around the Z axis

		for (yawstep=0; yawstep < step_sections[step]; yawstep++)
		{

			angles[YAW] = ((360.0 / step_sections[step]) * (float)yawstep);

			AngleVectors( angles, out_normals[count++], NULL, NULL );

		}

	}

	// do the negative pitch step
	for (step=1; step < NUM_PITCH_STEPS; step++)
	{

		angles[PITCH] = ((90.0 / NUM_PITCH_STEPS) * (float)(-step));

		// go around the Z axis

		for (yawstep=0; yawstep < step_sections[step]; yawstep++)
		{

			angles[YAW] = ((360.0 / step_sections[step]) * (float)yawstep);

			AngleVectors( angles, out_normals[count++], NULL, NULL );

		}

	}

	gi.dprintf( "Anorm calculation completed, %i normals produced\n", count );

	{
		char	filename[MAX_QPATH];
		int		i;
		char	str[256];
		FILE	*f;

		// filename, eg: .\gamedir\routes\map01.nav
		strcpy( filename, "\\kingpin\\source\\ref_gl\\x_anorms.h");

		// try and open the file for writing
		f = fopen ( filename, "wb");
		if (!f) gi.error ("Couldn't open %s for writing.", filename);

		for (i=0; i<count; i++)
		{
			sprintf( str, "{%f, %f, %f},\n", out_normals[i][0], out_normals[i][1], out_normals[i][2] );

			fwrite( str, strlen(str), 1, f );
		}

		fclose(f);

		gi.dprintf( "%s saved\n", filename );

	}

}

#define	NUM_ANORMS	162		// old table only has 162

vec3_t	anorms[NUM_ANORMS] = {
#include "../client/anorms.h"
};

void Cmd_Adots_f (void)
{
	int	i, j;
	float	adots[NUM_ANORMS][NUM_ANORMS];

	for (i=0; i<NUM_ANORMS; i++)
	{
		for (j=0; j<NUM_ANORMS; j++)
		{
			adots[i][j] = DotProduct( anorms[i], anorms[j] );
		}
	}

	gi.dprintf( "Adot calculation completed.\n" );

	{
		char	filename[MAX_QPATH];
		int		i;
		char	str[256];
		FILE	*f;

		// filename, eg: .\gamedir\routes\map01.nav
		strcpy( filename, "\\kingpin\\source\\ref_gl\\x_adots.h");

		// try and open the file for writing
		f = fopen ( filename, "wb");
		if (!f) gi.error ("Couldn't open %s for writing.", filename);

		sprintf( str, "{\n" );
		fwrite( str, strlen(str), 1, f );

		for (i=0; i<NUM_ANORMS; i++)
		{

			sprintf( str, "{" );
			fwrite( str, strlen(str), 1, f );

			for (j=0; j<NUM_ANORMS; j++)
			{
				if (j > 0)
				{
					sprintf( str, ", " );
					fwrite( str, strlen(str), 1, f );
				}

				sprintf( str, "%f", adots[i][j] );
				fwrite( str, strlen(str), 1, f );
			}

			sprintf( str, "},\n" );
			fwrite( str, strlen(str), 1, f );

		}

		sprintf( str, "}\n" );
		fwrite( str, strlen(str), 1, f );

		fclose(f);

		gi.dprintf( "%s saved\n", filename );

	}

}

//-------------------------------------------------------------
#endif


// Ridah
extern void ED_CallSpawn (edict_t *ent);

// Caution: if using this to spawn an entity that hasn't been precached, this will cause problems
void Cmd_Spawn_f (edict_t *ent)
{
	edict_t *spawn;
	char *name;
	vec3_t	forward;

	spawn = G_Spawn();

	name = gi.args ();
	spawn->classname = gi.TagMalloc(sizeof(name)+1, TAG_LEVEL);
	strcpy( spawn->classname, name );

	AngleVectors( ent->s.angles, forward, NULL, NULL);
	VectorScale( forward, 64, forward );
	forward[2] += 16;

	VectorAdd( ent->s.origin, forward, spawn->s.origin );
	VectorCopy( ent->s.angles, spawn->s.angles );

	ED_CallSpawn (spawn);
}
*/
//-------------------------------------------------------------

void P_ClearProfanity ( edict_t *ent )
{
	ent->owner->profanity_level = 0;

	G_FreeEdict( ent );
}

void Cmd_Speech_f (edict_t *ent, edict_t *other, char *cmd)
{
	static		float speechtime=0;
	edict_t		*best=NULL;
	cast_memory_t	*mem;

	if (deathmatch->value)
	{
		gi.cprintf(ent, PRINT_HIGH, "No speech in deathmatch\n");
		return;
	}

	if (speechtime > (level.time - TALK_OTHER_DELAY) && speechtime < level.time)
		return;

	if (Q_stricmp (cmd, "key1") == 0)		// NEUTRAL
	{
		// JOSEPH 4-FEB-99 
		ent->client->ps.stats[STAT_HUD_SELF_TALK] = TT_POSITIVE;
		ent->client->hud_self_talk_time = level.time + 2.0;
		// END JOSEPH	
		
		if ((other->svflags & SVF_MONSTER) && (other->cast_info.talk))
			best = other;

		if (best)
		{
			mem = level.global_cast_memory[best->character_index][ent->character_index];

			if (!mem)
			{
				AI_RecordSighting( best, ent, VectorDistance( best->s.origin, ent->s.origin ) );
			}

//			if (strcmp (best->classname, "cast_bitch") == 0)
//				Voice_Random( ent, best, f_neutral_talk_player, F_NUM_NEUTRAL_TALK_PLAYER );
//			else
				// Voice_Random( ent, best, neutral_talk_player, NUM_NEUTRAL_TALK_PLAYER );
			Voice_Random( ent, best, neutral_talk_player, 5 );


			// character should turn to us
			best->cast_info.last_talk_turn = level.time;
			best->cast_info.talk_ent = ent;

			AI_CheckTalk( best );
		}
		else
		{
			gi.cprintf(ent, PRINT_HIGH, "No-one to talk to.\n");
		}
	}
	else if (Q_stricmp (cmd, "key3") == 0)		// AGGRESSIVE
	{
		// JOSEPH 4-FEB-99 
		ent->client->ps.stats[STAT_HUD_SELF_TALK] = TT_NEGATIVE;
		ent->client->hud_self_talk_time = level.time + 2.0;
		// END JOSEPH
		
		if (	(other->svflags & SVF_MONSTER) 
			&&	(other->cast_info.talk)
			&&	(other->cast_group != ent->cast_group))
		{
			best = other;
		}

		if (best)
		{

			mem = level.global_cast_memory[best->character_index][ent->character_index];

			if (!mem)
			{
				AI_RecordSighting( best, ent, VectorDistance( best->s.origin, ent->s.origin ) );
			}

			mem->flags |= MEMORY_ASSHOLE;

			// Ridah, hack so Momo knows if we swear at him twice
			if (best->name_index == NAME_MOMO)
			{
				if (mem->inc < 3)
				{
					mem->flags &= ~MEMORY_UPSET;	// clear it so we charge them 30 bucks
				}

				// if (ent->episode_flags & EP_SKIDROW_MOMO_ASKED_MONEY)
				// 	mem->inc++;
				EP_CheckMomo (ent, mem);

			}

			if (best->cast_group)
			{
				if (ent->profanity_level == 0)
					Voice_Random( ent, best, player_profanity_level1, NUM_PLAYER_PROFANITY_LEVEL1 );
				else if (ent->profanity_level == 1)
					Voice_Random( ent, best, player_profanity_level2, NUM_PLAYER_PROFANITY_LEVEL2 );
				else
					Voice_Random( ent, best, player_profanity_level3, NUM_PLAYER_PROFANITY_LEVEL3 );

				if (ent->profanity_level < 3)
					ent->profanity_level++;

				if (ent->profanity_level == 3)
				{	// spawn an entity, that will return us to normal profanity in a second
					edict_t *thinkent;

					thinkent = G_Spawn();
					thinkent->think = P_ClearProfanity;
					thinkent->nextthink = level.time + 4.0;
					thinkent->owner = ent;
				}
			}
			else
			{
				Voice_Random( ent, best, player_profanity_level1, NUM_PLAYER_PROFANITY_LEVEL1 );
			}

			// character should turn to us
			best->cast_info.last_talk_turn = level.time;	// so they don't look for AI characters
			best->cast_info.talk_ent = ent;

			AI_CheckTalk( best );
		}
		else
		{
			gi.cprintf(ent, PRINT_HIGH, "No-one to abuse.\n");
		}
	}
	else
	{
//		gi.cprintf( ent, PRINT_HIGH, "Unknown Speech command\n" );
		return;
	}

	speechtime = level.time;

}

/*
==================
Cmd_Order_f

1. hold = Hold Position
2. move = Move Out
3. converge = Converge on my position
===================
*/
edict_t *Order_MoveOut (edict_t *ent);

qboolean FullGang (edict_t *player)
{
	edict_t	*ent;
	cast_memory_t *mem;
	int		i;
	int		cnt = 0;
	
	for (i=1, ent=g_edicts+i ; i < globals.num_edicts ; i++,ent++)
	{
		if (ent->client)
			continue;
		if (!(ent->inuse))
			continue;
		if (ent->deadflag == DEAD_DEAD)
			continue;
		if (ent->cast_group != 1)
			continue;
		
		mem = level.global_cast_memory [ent->character_index][player->character_index];
		
		if (mem && mem->flags & MEMORY_HIRED)
			cnt++;

		if (cnt == 2)
			return true;

	}

	return false;
}


void Cmd_Order_f (edict_t *ent, edict_t *other, char *cmd)
{
	int			flags = 0;
	static		float ordertime=0;
	static		int last_voice;
	qboolean	firstime = false;
	
	if (deathmatch->value)
	{
		gi.cprintf(ent, PRINT_HIGH, "No orders in deathmatch\n");
		return;
	}

	if (Q_stricmp (cmd, "key1") == 0)		// Stay Here
		flags = ORDER_FOLLOWME;
	else if (Q_stricmp (cmd, "key2") == 0)	// Attack
		flags = ORDER_MOVE;
	else if (Q_stricmp (cmd, "key3") == 0)	// Follow
		flags = ORDER_HOLD;

	ent->order = flags;
	ent->order_timestamp = level.time;

//	if (other->cast_info.aiflags & AI_TAKE_COVER)
//		return;	// can't order a hiding dude

	if (ent->client)
	{
		cast_memory_t *cast_memory;

		cast_memory = level.global_cast_memory[other->character_index][ent->character_index];

		if (!EP_HiredGuys (ent, other))
		{
			// Ridah, 21-may-99, so they make a talking jesture if they just said something
			if (other->last_talk_time == level.time)
				other->cast_info.talk( other );

			return;
		}

		if (other->gender == GENDER_MALE)
		{

		// RAFAEL 02-18-99	
		if (!(cast_memory->flags & MEMORY_HIRED)) // if the dude is not hired
		{
			if (flags == ORDER_MOVE)	// not a valid command
				return;

			// if (FullGang (ent)) // if the gang is full
			if (ent->client->pers.friends >= 2)
			{
				if (other->last_talk_time < (level.time - 2) || last_voice != 6)
					Voice_Random (other, ent, &hiredguy_specific[6], 2);

				other->cast_info.talk( other );
				last_voice = 6;
				return;
			}
		}


		if (!(cast_memory->flags & MEMORY_HIRE_FIRST_TIME))
		{
			cast_memory->flags |= MEMORY_HIRE_FIRST_TIME;
			{
				int rval;
				rval = abs (other->currentcash);

				// JOSEPH 19-FEB-99
				if (flags == ORDER_FOLLOWME)
				{
					ent->client->ps.stats[STAT_HUD_SELF_TALK] = TT_YES;
					ent->client->hud_self_talk_time = level.time + 2.0;
				}
				else if (flags == ORDER_HOLD)
				{
					ent->client->ps.stats[STAT_HUD_SELF_TALK] = TT_NO;
					ent->client->hud_self_talk_time = level.time + 2.0;
				}
				// END JOSEPH
				
				// gi.dprintf ("yo man I'll follow ya fer %d bucks\n", rval);

				if (other->last_talk_time < (level.time - 2) || last_voice != 1)
					// this line chooses the correct sound to play.. (even switches between the first and second for consecutive calls)
					Voice_Specific( other, ent, hiredguy_ask, ((rval / 25) * 2) + (hiredguy_ask[((rval / 25) * 2)].last_played > hiredguy_ask[((rval / 25) * 2) + 1].last_played) );


				other->cast_info.talk( other );

				last_voice = 1;

				return;
			}
		}
		
		else if (!(cast_memory->flags & MEMORY_HIRE_ASK))
		{
			// JOSEPH 19-FEB-99
			if (flags == ORDER_FOLLOWME)
			{
				ent->client->ps.stats[STAT_HUD_SELF_TALK] = TT_YES;
				ent->client->hud_self_talk_time = level.time + 2.0;
			}
			else if (flags == ORDER_HOLD)
			{
				ent->client->ps.stats[STAT_HUD_SELF_TALK] = TT_NO;
				ent->client->hud_self_talk_time = level.time + 2.0;
			}
			// END JOSEPH
			
			if (ent->client->pers.currentcash >= abs (other->currentcash))
			{
				if (flags == ORDER_FOLLOWME)
				{
					cast_memory->flags |= MEMORY_HIRE_ASK;

	//					gi.dprintf ("so ya got the money?\n", abs (other->currentcash));

					if (other->last_talk_time < (level.time - 2) || last_voice != 2)
						// Voice_Specific( other, ent, hiredguy_specific, 0 + (hiredguy_specific[0].last_played > hiredguy_specific[1].last_played) );
						Voice_Random (other, ent, hiredguy_specific, 2);


					other->cast_info.talk( other );
					last_voice = 2;

					return;
				}
				else if (flags == ORDER_HOLD)
				{
	//					gi.dprintf ("yo man I'll be waiting for ya\n");
					if (other->last_talk_time < (level.time - 2) || last_voice != 3)
						// Voice_Specific( other, ent, hiredguy_specific, 4 + (hiredguy_specific[4].last_played > hiredguy_specific[5].last_played) );
						Voice_Random (other, ent, &hiredguy_specific[4], 2);

					other->cast_info.talk( other );
					last_voice = 3;
					return;
				}
				else	// invalid response
				{
					gi.dprintf( "\nInvalid response.\nkey1 = YES\nkey3 = NO\n" );
					return;
				}
			}
			else
			{
	//				gi.dprintf ("yo man come to me when you got %d bucks\n", abs (other->currentcash));
				if (other->last_talk_time < (level.time - 2) || last_voice != 4)
					Voice_Random( other, ent, &hiredguy_specific[11], 3 );

				other->cast_info.talk( other );
				last_voice = 4;
				return;
			}
		}
		
		else if (!(cast_memory->flags & MEMORY_HIRED))
		{
			// JOSEPH 19-FEB-99
			if (flags == ORDER_HOLD)
			{
				ent->client->ps.stats[STAT_HUD_SELF_TALK] = TT_NO;
				ent->client->hud_self_talk_time = level.time + 2.0;
			}
			else if (flags == ORDER_FOLLOWME)
			{
				ent->client->ps.stats[STAT_HUD_SELF_TALK] = TT_YES;
				ent->client->hud_self_talk_time = level.time + 2.0;
			}
			// END JOSEPH
			
			// JOSEPH 3-FEB-99 
			if (ent->client->pers.currentcash >= abs (other->currentcash))
			{
				if (flags == ORDER_FOLLOWME)
				{	// give them the money
					extern mmove_t	thug_move_crch_grab;

					cast_memory->flags |= MEMORY_HIRED;
					ent->client->pers.currentcash -= abs (other->currentcash);
					
					// other->currentcash = abs(other->currentcash);
					other->currentcash = 0;

					ent->client->pers.friends++;

					if (!strcmp(other->classname, "cast_thug"))
					{
						other->cast_info.currentmove = &thug_move_crch_grab;
					}

					other->cast_info.aiflags |= AI_NOWALK_FACE;

					// we just hired them, by default they should follow us
					flags = ORDER_FOLLOWME;
					firstime = true;

					EP_HiredGuysRegisterFlags (ent, other);
				}
				else if (flags == ORDER_HOLD)
				{
	//					gi.dprintf ("yo man I'll be here if you change your mind\n");
					
					cast_memory->flags &= ~MEMORY_HIRE_ASK;

					if (other->last_talk_time < (level.time - 2) || last_voice != 5)
						Voice_Specific( other, ent, hiredguy_specific, 2 );
					other->cast_info.talk( other );
					last_voice = 5;
					return;
				}
			}
			// END JOSEPH
			else
			{
	//				gi.dprintf ("yo man come to me when you got %d bucks\n", abs (other->currentcash));
				if (other->last_talk_time < (level.time - 2) || last_voice != 6)
					Voice_Specific( other, ent, hiredguy_specific, 3 );
				other->cast_info.talk( other );
				last_voice = 6;
				return;
			}
		}
	}
		else // GENDER_FEMALE
		{
					// RAFAEL 02-18-99	
			if (!(cast_memory->flags & MEMORY_HIRED)) // if the dude is not hired
			{
				if (flags == ORDER_MOVE)	// not a valid command
					return;

				// if (FullGang (ent)) // if the gang is full
				if (ent->client->pers.friends >= 2)
				{
					if (other->last_talk_time < (level.time - 2) || last_voice != 6)
						Voice_Random (other, ent, &hiredgal_specific[6], 2);

					other->cast_info.talk( other );
					last_voice = 6;
					return;
				}
			}


			if (!(cast_memory->flags & MEMORY_HIRE_FIRST_TIME))
			{
				cast_memory->flags |= MEMORY_HIRE_FIRST_TIME;
				{
					int rval;
					rval = abs (other->currentcash);

					// JOSEPH 19-FEB-99
					if (flags == ORDER_FOLLOWME)
					{
						ent->client->ps.stats[STAT_HUD_SELF_TALK] = TT_YES;
						ent->client->hud_self_talk_time = level.time + 2.0;
					}
					else if (flags == ORDER_HOLD)
					{
						ent->client->ps.stats[STAT_HUD_SELF_TALK] = TT_NO;
						ent->client->hud_self_talk_time = level.time + 2.0;
					}
					// END JOSEPH
					
					// gi.dprintf ("yo man I'll follow ya fer %d bucks\n", rval);

					if (other->last_talk_time < (level.time - 2) || last_voice != 1)
						// this line chooses the correct sound to play.. (even switches between the first and second for consecutive calls)
						Voice_Specific( other, ent, hiredgal_ask, ((rval / 25) * 2) + (hiredgal_ask[((rval / 25) * 2)].last_played > hiredgal_ask[((rval / 25) * 2) + 1].last_played) );


					other->cast_info.talk( other );

					last_voice = 1;

					return;
				}
			}
			
			else if (!(cast_memory->flags & MEMORY_HIRE_ASK))
			{
				// JOSEPH 19-FEB-99
				if (flags == ORDER_FOLLOWME)
				{
					ent->client->ps.stats[STAT_HUD_SELF_TALK] = TT_YES;
					ent->client->hud_self_talk_time = level.time + 2.0;
				}
				else if (flags == ORDER_HOLD)
				{
					ent->client->ps.stats[STAT_HUD_SELF_TALK] = TT_NO;
					ent->client->hud_self_talk_time = level.time + 2.0;
				}
				// END JOSEPH
				
				if (ent->client->pers.currentcash >= abs (other->currentcash))
				{
					if (flags == ORDER_FOLLOWME)
					{
						cast_memory->flags |= MEMORY_HIRE_ASK;

	//					gi.dprintf ("so ya got the money?\n", abs (other->currentcash));

						if (other->last_talk_time < (level.time - 2) || last_voice != 2)
							// Voice_Specific( other, ent, hiredguy_specific, 0 + (hiredguy_specific[0].last_played > hiredguy_specific[1].last_played) );
							Voice_Random (other, ent, hiredgal_specific, 2);


						other->cast_info.talk( other );
						last_voice = 2;

						return;
					}
					else if (flags == ORDER_HOLD)
					{
	//					gi.dprintf ("yo man I'll be waiting for ya\n");
						if (other->last_talk_time < (level.time - 2) || last_voice != 3)
							// Voice_Specific( other, ent, hiredguy_specific, 4 + (hiredguy_specific[4].last_played > hiredguy_specific[5].last_played) );
							Voice_Random (other, ent, &hiredgal_specific[4], 2);

						other->cast_info.talk( other );
						last_voice = 3;
						return;
					}
					else	// invalid response
					{
						gi.dprintf( "\nInvalid response.\nkey1 = YES\nkey3 = NO\n" );
						return;
					}
				}
				else
				{
	//				gi.dprintf ("yo man come to me when you got %d bucks\n", abs (other->currentcash));
					if (other->last_talk_time < (level.time - 2) || last_voice != 4)
						Voice_Specific( other, ent, hiredgal_specific, 3 );

					other->cast_info.talk( other );
					last_voice = 4;
					return;
				}
			}
			
			else if (!(cast_memory->flags & MEMORY_HIRED))
			{
				// JOSEPH 19-FEB-99
				if (flags == ORDER_HOLD)
				{
					ent->client->ps.stats[STAT_HUD_SELF_TALK] = TT_NO;
					ent->client->hud_self_talk_time = level.time + 2.0;
				}
				else if (flags == ORDER_FOLLOWME)
				{
					ent->client->ps.stats[STAT_HUD_SELF_TALK] = TT_YES;
					ent->client->hud_self_talk_time = level.time + 2.0;
				}
				// END JOSEPH
				
				// JOSEPH 3-FEB-99 
				if (ent->client->pers.currentcash >= abs (other->currentcash))
				{
					if (flags == ORDER_FOLLOWME)
					{	// give them the money
						extern mmove_t	thug_move_crch_grab;

						cast_memory->flags |= MEMORY_HIRED;
						ent->client->pers.currentcash -= abs (other->currentcash);
						
						// other->currentcash = abs(other->currentcash);
						other->currentcash = 0;

						ent->client->pers.friends++;

						/*
						if (!strcmp(other->classname, "cast_thug"))
						{
							other->cast_info.currentmove = &thug_move_crch_grab;
						}
						*/

						other->cast_info.aiflags |= AI_NOWALK_FACE;

						// we just hired them, by default they should follow us
						flags = ORDER_FOLLOWME;
						firstime = true;


						EP_HiredGuysRegisterFlags (ent, other);
					}
					else if (flags == ORDER_HOLD)
					{
	//					gi.dprintf ("yo man I'll be here if you change your mind\n");
						
						cast_memory->flags &= ~MEMORY_HIRE_ASK;

						if (other->last_talk_time < (level.time - 2) || last_voice != 5)
							Voice_Specific( other, ent, hiredgal_specific, 2 );
						other->cast_info.talk( other );
						last_voice = 5;
						return;
					}
				}
				// END JOSEPH
				else
				{
	//				gi.dprintf ("yo man come to me when you got %d bucks\n", abs (other->currentcash));
					if (other->last_talk_time < (level.time - 2) || last_voice != 6)
						Voice_Specific( other, ent, hiredgal_specific, 3 );
					other->cast_info.talk( other );
					last_voice = 6;
					return;
				}
			}
		}
	}

	// if in bar, don't allow killing
	if (flags == ORDER_MOVE && level.bar_lvl)
	{
		// gi.dprintf("SOUND TODO: No killing in the bar\n");
		return;
	}

	// this should help with the friendly guys not showing up when you change level
	other->spawnflags &= ~2; 
	other->currentcash = 0;
	other->leader = ent;

	other->cast_info.aiflags &= ~(AI_MOVEOUT | AI_HOLD_POSITION);
	other->cast_info.aiflags &= ~AI_NOWALK_FACE;

	if (other->holdpos_ent)
	{
		G_FreeEdict( other->holdpos_ent );
		other->holdpos_ent = NULL;
	}

	if (flags == ORDER_MOVE)
	{
		if (EP_DoKey (ent, other))
		{
			ent->cast_info.aiflags |= AI_DOKEY;
			other->cast_info.aiflags |= AI_DOKEY;
		}
		else
		{
		ent->cast_info.aiflags |= AI_MOVEOUT;
		other->cast_info.aiflags |= AI_MOVEOUT;

		if (ent->moveout_ent)
		{	// in case it was set before, kill it
			ent->moveout_ent = NULL;
		}
	}
	}

	if (ordertime > level.time)		// changed levels
		ordertime = 0;

	switch (flags)
	{
	case ORDER_MOVE :
		{
			if (ordertime < (level.time - 0.5))
			{
				Voice_Random( ent, other, m_response, NUM_MOVEOUT );
			}
			break;
		}
	case ORDER_HOLD :
		{
			if (ordertime < (level.time - 0.5))
				Voice_Random( ent, other, holdposition, NUM_HOLDPOSITION );
			other->cast_info.aiflags |= AI_HOLD_POSITION;
			other->cast_info.aiflags |= AI_NOWALK_FACE;

			// remember this position
			if (!other->holdpos_ent)
				other->holdpos_ent = G_Spawn();

			VectorCopy( other->s.origin, other->holdpos_ent->s.origin );

			break;
		}
	case ORDER_FOLLOWME :
		{
			if (firstime)
			{
				if (other->gender == GENDER_FEMALE)
					Voice_Random( other, ent, &hiredgal_specific[8], 3);
				else
					Voice_Specific( other, ent, hiredguy_specific, (rand()%3) + 8 );
//				gi.dprintf ("ok I'll go with ya\n");
			}
			else if (ordertime < (level.time - 0.5))
				Voice_Random( ent, other, followme, NUM_FOLLOWME );

			if (other->cast_info.aiflags & AI_TAKE_COVER)
			{
				other->cast_info.aiflags &= ~(AI_TAKE_COVER|AI_TAKECOVER_IGNOREHEALTH);
			}

			break;
		}
		
		// JOSEPH 19-FEB-99 
		if ((flags) && (!ent->client->hud_self_talk_time == (level.time + 2.0)) &&
			(!((ent->client->ps.stats[STAT_HUD_SELF_TALK] == TT_YES) || 
			(ent->client->ps.stats[STAT_HUD_SELF_TALK] == TT_NO))))
		{
		ent->client->ps.stats[STAT_HUD_SELF_TALK] = TT_COMMAND;
		ent->client->hud_self_talk_time = level.time + 2.0;
		}
		// END JOSEPH	
	}

	if (ordertime < (level.time - 0.5))
		ordertime = level.time;
}

//-------------------------------------------------------------------------
// Generic "3-key" system

edict_t *key_ent;

// JOSEPH 8-FEB-99
edict_t	*GetKeyEnt( edict_t *ent )
{
	vec3_t	dir;
	vec3_t	start, end;
	trace_t	tr;

	AngleVectors( ent->client->ps.viewangles, dir, NULL, NULL );

	VectorCopy( ent->s.origin, start );
	start[2] += ent->viewheight;

	if (deathmatch->value)
		VectorMA( start, 4000, dir, end );
	else
		VectorMA( start, 384, dir, end );

	tr = gi.trace( start, NULL, NULL, end, ent, CONTENTS_MONSTER );

	if ((tr.fraction < 1) && ((deathmatch->value && tr.ent->client) || (tr.ent->svflags & SVF_MONSTER)) && (tr.ent->name_index == NAME_MOMO))
	{
		return tr.ent;
	}

	tr = gi.trace( start, NULL, NULL, end, ent, MASK_SHOT );

	if ((tr.fraction < 1) && ((deathmatch->value && tr.ent->client) || (tr.ent->svflags & SVF_MONSTER)))
	{
		return tr.ent;
	}

	return NULL;
}
// END JOSEPH

void Cmd_Key_f (edict_t *ent)
{
	return;
	// snap, taunting not used
	/*
	char		*cmd;

	
	if (level.speaktime > level.time)
		return;
	
	cmd = gi.argv (0);

	if (key_ent = GetKeyEnt( ent ))
	{
		void Cmd_Wave_f (edict_t *ent, edict_t *other);
		cast_memory_t *mem;

		if (deathmatch->value)
		{
			Cmd_Wave_f( ent, key_ent );
			return;
		}

		// JOSEPH 18-FEB-99 
		ent->client->ps.stats[STAT_HUD_SELF_TALK] = TT_COMMAND;
		ent->client->hud_self_talk_time = level.time + 2.0;
		// END JOSEPH	

		mem = level.global_cast_memory[key_ent->character_index][ent->character_index];

		if (!mem)
			return;

		if (mem->memory_type == MEMORY_TYPE_FRIEND)
		{	// issuing an order

			Cmd_Order_f( ent, key_ent, cmd );

			if (key_ent->targetname)
				key_ent->targetname = 0;
			if (key_ent->spawnflags & 2)
				key_ent->spawnflags &=~ 2;
			
		}
		else if (mem->response)		// we're responding to a question
		{
			response_t resp;

			if (Q_stricmp (cmd, "key1") == 0)
				resp = resp_yes;
			else if (Q_stricmp (cmd, "key3") == 0)
				resp = resp_no;

			mem->response( ent, key_ent, resp );

		}
		else	// normal discussion
		{
	
			Cmd_Speech_f ( ent, key_ent, cmd );

		}

	}
	else	// noone to talk to, so make it an order in case anyone's listening
	{
		int flags;

		if (Q_stricmp (cmd, "key1") == 0)		// Stay Here
			flags = ORDER_FOLLOWME;
		else if (Q_stricmp (cmd, "key2") == 0)	// Attack
			flags = ORDER_MOVE;
		else if (Q_stricmp (cmd, "key3") == 0)	// Follow
			flags = ORDER_HOLD;
			

		ent->order = flags;
		ent->order_timestamp = level.time;
	}


	level.speaktime = level.time + 1.0;
*/
}

//-------------------------------------------------------------------------

// Ridah, Chasecam
void Cmd_ToggleCam_f ( edict_t *ent )
{
	if (ent->flags & FL_CHASECAM)
	{
		ent->flags -= FL_CHASECAM;
	}
	else
	{
		ent->flags += FL_CHASECAM;

//		gi.centerprintf( ent, "Chasecam is incomplete, and therefore\nunsupported at this stage\n" );
	}
}
// done.

// JOSEPH 13-APR-99
// snap - not used
/*
void Cmd_SetProps_f (int status)
{
	edict_t	*e;
	int		i;
					
	for (i=1, e=g_edicts+i ; i < globals.num_edicts ; i++,e++)
	{
		if ((e->svflags & SVF_PROP) && (e->option))
		{
			if (status)
			{
				e->svflags |= SVF_NOCLIENT;
				e->solid = SOLID_NOT;
			}
			else
			{
				e->svflags &= ~SVF_NOCLIENT;	
				e->solid = e->savesolid;
			}
		}
	}
}
// END JOSEPH

// JOSEPH 23-MAR-99
void Cmd_FryAll_f (edict_t *ent)
{
	edict_t	*e = NULL;

	if (deathmatch->value)
		return;

	while (e = findradius(e, ent->s.origin, 512))
	{
		if (e->svflags & SVF_MONSTER)
		{
			e->onfiretime = 100;
			e->onfireent = e;

			if (e->gender == GENDER_FEMALE)
			{
				Voice_Random (e, e, &female_specific[6], 2); 
			}
			else if (e->gender == GENDER_MALE)
			{
				Voice_Random (e, e, &male_specific[10], 2); 
			}

			e->pain_debounce_time = level.time + 5;

			if (e->cast_info.catch_fire)
			{
				e->cast_info.catch_fire(e, e);
			}

			e->s.renderfx2 &= ~RF2_DIR_LIGHTS;		
		}
	}
}
// END JOSEPH
*/

// ==============================================================================
// Quake2 code follows:

char *ClientTeam (edict_t *ent)
{
	char		*p;
	static char	value[512];
	
	value[0] = 0;

	if (!ent->client)
		return value;

	strcpy(value, Info_ValueForKey (ent->client->pers.userinfo, "skin"));
	p = strchr(value, '/');
	if (!p)
		return value;

	if ((int)(dmflags->value) & DF_MODELTEAMS)
	{
// Ridah, disabled this, teams are determined by model and skin (since that's the only way to make sure they appear the same
//		*p = 0;
		return value;
	}

	// if ((int)(dmflags->value) & DF_SKINTEAMS)
	return ++p;
}

qboolean OnSameTeam (edict_t *ent1, edict_t *ent2)
{
	char	ent1Team [512];
	char	ent2Team [512];

	if (teamplay->value)
	{
		if (ent1 && ent2 && ent1->client && ent2->client && ent1->client->pers.team && (ent1->client->pers.team == ent2->client->pers.team))
			return true;
		else
			return false;
	}

	if (!((int)(dmflags->value) & (DF_MODELTEAMS /*| DF_SKINTEAMS*/)))
		return false;

	strcpy (ent1Team, ClientTeam (ent1));
	strcpy (ent2Team, ClientTeam (ent2));

	if (strcmp(ent1Team, ent2Team) == 0)
		return true;
	return false;

}


void SelectNextItem (edict_t *ent, int itflags)
{
	gclient_t	*cl;
//	int			i, index;
//	gitem_t		*it;

	cl = ent->client;

	// MH: map voting
	if (ent->client->showscores == SCORE_MAP_VOTE)
	{
		if (vote_winner)
			return;
		ent->client->mapvote++;
		if (ent->client->mapvote == num_vote_set + 1)
			ent->client->mapvote = 1;
		ent->client->resp.scoreboard_frame = 0;
		return;
	}

	if (cl->chase_target)
	{
		ChaseNext(ent, 0);
		return;
	} else
		Cmd_Help_f (ent, 1);
/*
	// scan  for the next valid one
	for (i=1 ; i<=MAX_ITEMS ; i++)
	{
		index = (cl->pers.selected_item + i)%MAX_ITEMS;
		if (!cl->pers.inventory[index])
			continue;
		it = &itemlist[index];
		if (!it->use)
			continue;
		if (!(it->flags & itflags))
			continue;

		cl->pers.selected_item = index;
		return;
	}

	cl->pers.selected_item = -1;
*/
}

void SelectPrevItem (edict_t *ent, int itflags)
{
	gclient_t	*cl;
//	int			i, index;
//	gitem_t		*it;

	cl = ent->client;

	// MH: map voting
	if (ent->client->showscores == SCORE_MAP_VOTE)
	{
		if (vote_winner)
			return;
		ent->client->mapvote--;
		if (ent->client->mapvote < 1)
			ent->client->mapvote = num_vote_set;
		ent->client->resp.scoreboard_frame = 0;
		return;
	}

	if (cl->chase_target)
	{
		ChasePrev(ent);
		return;
	} else
		Cmd_Help_f (ent, 1);
/*
	// scan  for the next valid one
	for (i=1 ; i<=MAX_ITEMS ; i++)
	{
		index = (cl->pers.selected_item + MAX_ITEMS - i)%MAX_ITEMS;
		if (!cl->pers.inventory[index])
			continue;
		it = &itemlist[index];
		if (!it->use)
			continue;
		if (!(it->flags & itflags))
			continue;

		cl->pers.selected_item = index;
		return;
	}

	cl->pers.selected_item = -1;
*/
}

void ValidateSelectedItem (edict_t *ent)
{
	gclient_t	*cl;

	cl = ent->client;

	if (cl->pers.inventory[cl->pers.selected_item])
		return;		// valid

	SelectNextItem (ent, -1);
}

/*
==================
Cmd_Give_f

Give items to a client
==================
*/
// snap - not needed
/*
void Cmd_Give_f (edict_t *ent)
{
	char		*name;
	gitem_t		*it;
	int			index;
	int			i;
	qboolean	give_all;
	edict_t		*it_ent;

	if (!developer->value)
		return;

	if (deathmatch->value && !sv_cheats->value)
	{
		gi.cprintf(ent, PRINT_HIGH, "You must run the server with '+set cheats 1' to enable this command.\n");
		return;
	}

	name = gi.args();

	if (Q_stricmp(name, "all") == 0)
		give_all = true;
	else
		give_all = false;

	// JOSEPH 15-FEB-99
	if (Q_stricmp(gi.argv(1), "cash") == 0)
	{
		if (gi.argc() == 3)
			ent->client->pers.currentcash += atoi(gi.argv(2));
		else
			ent->client->pers.currentcash += 100;

		gi.sound (ent, CHAN_AUTO, gi.soundindex("world/pickups/cash.wav"), 1, ATTN_NORM, 0);
		
		if (!give_all)
			return;
	}
	// END JOSEPH
	
	if (give_all || Q_stricmp(gi.argv(1), "health") == 0)
	{
		if (gi.argc() == 3)
			ent->health = atoi(gi.argv(2));
		else
			ent->health = ent->max_health;
		if (!give_all)
			return;
	}

	if (give_all || Q_stricmp (gi.argv(1), "mods") == 0)
	{
		ent->client->pers.pistol_mods |= WEAPON_MOD_ROF;
		
		ent->client->pers.pistol_mods |= WEAPON_MOD_RELOAD;
		
		ent->client->pers.pistol_mods |= WEAPON_MOD_DAMAGE;
		
		ent->client->pers.pistol_mods |= WEAPON_MOD_COOLING_JACKET;

		ent->client->pers.hmg_shots = 30;

		if (!give_all)
			return;
	}

	if (give_all || Q_stricmp(name, "weapons") == 0)
	{
		for (i=0 ; i<game.num_items ; i++)
		{
			it = itemlist + i;
			if (!it->pickup)
				continue;
			if (!(it->flags & IT_WEAPON))
				continue;
			
			// ent->client->pers.inventory[i] += 1;
			ent->client->pers.inventory[i] = 1;
			if (it->flags & IT_SILENCER)
			{
				ent->client->pers.silencer_shots = 20;
			}
		}
		if (!give_all)
			return;
	}

	if (give_all || Q_stricmp(name, "ammo") == 0)
	{
		for (i=0 ; i<game.num_items ; i++)
		{
			it = itemlist + i;
			if (!it->pickup)
				continue;
			if (!(it->flags & IT_AMMO))
				continue;
			if (it->flags & IT_NOCHEATS)
				continue;
			Add_Ammo (ent, it, 1000);
		}
		if (!give_all)
			return;
	}

	// JOSEPH 30-APR-99
	if (Q_stricmp(name, "armor") == 0)
	{
		gitem_t	*it;

		it = FindItem("Jacket Armor Heavy");
		ent->client->pers.inventory[ITEM_INDEX(it)] = 100;

		it = FindItem("Legs Armor Heavy");
		ent->client->pers.inventory[ITEM_INDEX(it)] = 100;

		it = FindItem("Helmet Armor Heavy");
		ent->client->pers.inventory[ITEM_INDEX(it)] = 100;

			return;
	}


	// END JOSEPH

	if (give_all)
	{
		for (i=0 ; i<game.num_items ; i++)
		{
			it = itemlist + i;
			if (!it->pickup)
				continue;
			if (it->flags & (IT_ARMOR|IT_WEAPON|IT_AMMO))
				continue;
			if (it->flags & IT_NOCHEATS)
				continue;
			ent->client->pers.inventory[i] = 1;
		}
		return;
	}

	it = FindItem (name);
	if (!it)
	{
		name = gi.argv(1);
		it = FindItem (name);
		if (!it)
		{
			gi.cprintf(ent, PRINT_HIGH, "not a valid item\n");
			return;
		}
	}

	if (!it->pickup)
	{
		gi.cprintf(ent, PRINT_HIGH, "non-pickup item\n");
		return;
	}

	index = ITEM_INDEX(it);

	if (it->flags & IT_AMMO)
	{
		if (gi.argc() == 3)
			ent->client->pers.inventory[index] = atoi(gi.argv(2));
		else
			ent->client->pers.inventory[index] += it->quantity;
	}
	else
	{
		it_ent = G_Spawn();
		it_ent->classname = it->classname;
		SpawnItem (it_ent, it);
		Touch_Item (it_ent, ent, NULL, NULL);
		if (it->flags & IT_SILENCER)
			ent->client->pers.silencer_shots = 20;
		if (it_ent->inuse)
			G_FreeEdict(it_ent);
		
	}
}



//==================
//Cmd_God_f

//Sets client to godmode

//argv(0) god
//==================

void Cmd_God_f (edict_t *ent)
{
	char	*msg;

	if (!developer->value)
		return;

	if (deathmatch->value && !sv_cheats->value)
	{
		gi.cprintf(ent, PRINT_HIGH, "You must run the server with '+set cheats 1' to enable this command.\n");
		return;
	}

	ent->flags ^= FL_GODMODE;
	if (!(ent->flags & FL_GODMODE) )
		msg = "Immortal OFF\n";
	else
		msg = "Immortal ON\n";

	gi.cprintf(ent, PRINT_HIGH, msg);
}



//==================
//Cmd_Notarget_f

//Sets client to notarget

//argv(0) notarget
//==================

void Cmd_Notarget_f (edict_t *ent)
{
	char	*msg;

	if (!developer->value)
		return;

	if (deathmatch->value && !sv_cheats->value)
	{
		gi.cprintf(ent, PRINT_HIGH, "You must run the server with '+set cheats 1' to enable this command.\n");
		return;
	}

	ent->flags ^= FL_NOTARGET;
	if (!(ent->flags & FL_NOTARGET) )
		msg = "notarget OFF\n";
	else
		msg = "notarget ON\n";

	gi.cprintf(ent, PRINT_HIGH, msg);
}



//==================
//Cmd_Noclip_f

//argv(0) noclip
//==================

void Cmd_Noclip_f (edict_t *ent)
{
	char	*msg;

	if (!developer->value)
		return;

	if (deathmatch->value && !sv_cheats->value)
	{
		gi.cprintf(ent, PRINT_HIGH, "You must run the server with '+set cheats 1' to enable this command.\n");
		return;
	}

	if (ent->movetype == MOVETYPE_NOCLIP)
	{
		ent->movetype = MOVETYPE_WALK;
		msg = "noclip OFF\n";
	}
	else
	{
		ent->movetype = MOVETYPE_NOCLIP;
		msg = "noclip ON\n";
	}

	gi.cprintf(ent, PRINT_HIGH, msg);
}
*/

/*
==================
Cmd_Use_f

Use an inventory item
==================
*/
extern qboolean hasWeapAndAmmo ( gclient_t *client, gitem_t *weapon, gitem_t *ammo );
void Cmd_Use_f (edict_t *ent)
{
	gitem_t		*it;
	char		*s;	
	int			index;
//	int			i;

	s = gi.args();
	// Teamplay			

	if (ent->client->showscores == SCORE_JB_MENU)
	{
		int choice = 0;
		if (!Q_stricmp(s, "pipe") || !Q_stricmp(s, "crowbar")) choice = 1;
		else if (!Q_stricmp(s, "pistol")) choice = 2;
		else if (!Q_stricmp(s, "shotgun")) choice = 3;
		else if (!Q_stricmp(s, "automatic") || !Q_stricmp(s, "tommygun")) choice = 4;
		else if (!Q_stricmp(s, "rifle") || !Q_stricmp(s, "heavy machinegun")) choice = 5;
		else if (!Q_stricmp(s, "projectile") || !Q_stricmp(s, "grenade launcher")) choice = 6;
		else if (!Q_stricmp(s, "sniper") || !Q_stricmp(s, "bazooka")) choice = 7;
		else if (!Q_stricmp(s, "flamethrower")) choice = 8;
		else if (!Q_stricmp(s, "bomb") || !Q_stricmp(s, "defuse")) choice = 9;
		if (choice > 0)
			JB_MenuUseNumber(ent, choice);
		return;
	}

	// MH: map voting
	if (ent->client->showscores == SCORE_MAP_VOTE)
	{
		int vote;
		if (vote_winner)
			return;
		if (!strcmp(s, "pipe"))
			vote = 1;
		else if (!strcmp(s, "pistol"))
			vote = 2;
		else if (!strcmp(s, "shotgun"))
			vote = 3;
		else if (!strcmp(s, "automatic"))
			vote = 4;
		else if (!strcmp(s, "rifle"))
			vote = 5;
		else if (!strcmp(s, "projectile"))
			vote = 6;
		else if (!strcmp(s, "sniper"))
			vote = 7;
		else if (!strcmp(s, "flamethrower"))
			vote = 8;
		else
			return;
		if (vote <= num_vote_set && ent->client->mapvote != vote)
		{
			ent->client->mapvote = vote;
			ent->client->resp.scoreboard_frame = 0;
		}
		return;
	}

	//snap, 'use' command to join a team
	if ((teamplay->value) && ((!ent->client->pers.team) || (level.modeset == PUBLICROUNDSETUP) || (level.modeset == FINALCOUNT))) //SNAP
	{
		if (s)
		{
			if (!strcmp(s, "pipe"))
			{	// drags
				Cmd_Join_f( ent, team_names[1] );
			}
			else if (!strcmp(s, "pistol"))
			{	// nikki
				Cmd_Join_f( ent, team_names[2] );
			}
			return;
		}

	}

	if (ent->client->pers.spectator == SPECTATING) {
		if (!teamplay->value) Cmd_Join_f( ent, "" );
		return;
	}

	// snap, alternate radio HUD display will enable these binds
	if (ent->client->showscores == SCORE_RADIO)
	{
		if (s)
		{
			if ((!strcmp(s, "pipe")) || (!strcmp(s, "crowbar")))
				Radio_f(ent, "clear");

			else if (!strcmp(s, "pistol"))
			    Radio_f(ent, "cover");

            else if (!strcmp(s, "shotgun"))
			    Radio_f(ent, "follow");

            else if (!strcmp(s, "automatic"))
			    Radio_f(ent, "hold");

            else if (!strcmp(s, "rifle"))
				Radio_f(ent, "icenemy");

			else if (!strcmp(s, "projectile"))
				Radio_f(ent, "kill");

            else if (!strcmp(s, "sniper"))
			    Radio_f(ent, "letsgo");

			else if (!strcmp(s, "flamethrower"))
			    Radio_f(ent, "no");

			else if (!strcmp(s, "bomb"))
			    Radio_f(ent, "stay");

			else if (!strcmp(s, "defuse"))
			    Radio_f(ent, "yes");

		}

		return;
	}

	// MH: make bomb and defuse kit binds interchangeable
	if (level.crash_gametype == BOMB_MAP)
	{
		if (ent->client->pers.team == 1 && !strcmp(s, "bomb"))
			s = "defuse";
		else if (ent->client->pers.team == 2 && !strcmp(s, "defuse"))
			s = "bomb";
	}

	// snap, auto switch between mp5 and uzi, if they have it
	if (!strcmp(s, "automatic")){
		if(ent->client->pers.weapon == FindItem("uzi") && hasWeapAndAmmo(ent->client, FindItem("mp5"), FindItem("mp5Ammo")))
			it = FindItem("mp5");
		else if(ent->client->pers.weapon == FindItem("mp5") && hasWeapAndAmmo(ent->client, FindItem("uzi"), FindItem("uziAmmo")))
			it = FindItem("uzi");
		else if(hasWeapAndAmmo(ent->client, FindItem("mp5"), FindItem("mp5Ammo")))
			it = FindItem("mp5");
		else if(hasWeapAndAmmo(ent->client, FindItem("uzi"), FindItem("uziAmmo")))
			it = FindItem("uzi");
		else{
			gi.cprintf(ent, PRINT_HIGH, "no ammo / weapon\n", s);
			return;
		}
	}
	// snap - same with awsm/msg90
	else if (!strcmp(s, "sniper")){
		if(ent->client->pers.weapon == FindItem("awsm") && hasWeapAndAmmo(ent->client, FindItem("msg90"), FindItem("msg90Ammo")))
			it = FindItem("msg90");
		else if(ent->client->pers.weapon == FindItem("msg90") && hasWeapAndAmmo(ent->client, FindItem("awsm"), FindItem("awsmAmmo")))
			it = FindItem("awsm");
		else if(hasWeapAndAmmo(ent->client, FindItem("msg90"), FindItem("msg90Ammo")))
			it = FindItem("msg90");
		else if(hasWeapAndAmmo(ent->client, FindItem("awsm"), FindItem("awsmAmmo")))
			it = FindItem("awsm");
		else{
			gi.cprintf(ent, PRINT_HIGH, "no ammo / weapon\n", s);
			return;
		}
	}
	// rifles...
	else if (!strcmp(s, "rifle")){
		if(ent->client->pers.weapon == FindItem("dragunov") && hasWeapAndAmmo(ent->client, FindItem("m4a1"), FindItem("m4a1Ammo")))
			it = FindItem("m4a1");
		else if(ent->client->pers.weapon == FindItem("m4a1") && hasWeapAndAmmo(ent->client, FindItem("dragunov"), FindItem("dragAmmo")))
			it = FindItem("dragunov");
		else if(hasWeapAndAmmo(ent->client, FindItem("m4a1"), FindItem("m4a1Ammo")))
			it = FindItem("m4a1");
		else if(hasWeapAndAmmo(ent->client, FindItem("dragunov"), FindItem("dragAmmo")))
			it = FindItem("dragunov");
		else{
			gi.cprintf(ent, PRINT_HIGH, "no ammo / weapon\n", s);
			return;
		}
	}
	// molotov/hand grenade
	else if (!strcmp(s, "projectile")){
		if(ent->client->pers.weapon == FindItem("molotov") && ent->client->pers.inventory[ITEM_INDEX(FindItem("grenade"))])
			it = FindItem("grenade");
		else if(ent->client->pers.weapon == FindItem("grenade") && ent->client->pers.inventory[ITEM_INDEX(FindItem("molotov"))])
			it = FindItem("molotov");
		else if(ent->client->pers.inventory[ITEM_INDEX(FindItem("grenade"))])
			it = FindItem("grenade");
		else if(ent->client->pers.inventory[ITEM_INDEX(FindItem("molotov"))])
			it = FindItem("molotov");
		else{
			gi.cprintf(ent, PRINT_HIGH, "no ammo / weapon\n", s);
			return;
		}
	}
	// snap - vip crowbar hack
	else if (!strcmp(s, "pipe")){
		if(ent->crashType == CRASH_VIP)
			it = FindItem("crowbar");
		else
			it = FindItem("pipe");
	}
	else if(!strcmp(s, "pistol")){
		if(ent->crashType == CRASH_VIP)
			it = FindItem("desert");
		else
			it = FindItem("pistol");
	}
	else
		it = FindItem (s);

	if (!it)
	{
		gi.cprintf(ent, PRINT_HIGH, "not a valid item: %s\n", s);
		return;
	}
	if (!it->use)
	{
		gi.cprintf(ent, PRINT_HIGH, "Item is not usable.\n");
		return;
	}

	index = ITEM_INDEX(it);
	if (!ent->client->pers.inventory[index])
	{
		
		if (strcmp (it->pickup_name, "Pistol") == 0)
		{
			gi.dprintf ("silencer_shots: %d\n", ent->client->pers.silencer_shots);
			if (!ent->client->pers.silencer_shots)
			{
				gi.cprintf(ent, PRINT_HIGH, "Out of item: %s\n", s);
				return;
			}
			it = FindItem ("SPistol");
			index = ITEM_INDEX (it);
			if (!ent->client->pers.inventory[index])
			{
				gi.cprintf(ent, PRINT_HIGH, "Out of item: %s\n", s);
				return;
			}
		}
		else 
		{
			gi.cprintf(ent, PRINT_HIGH, "Out of item: %s\n", s);
			return;
		}
	}

	if (ent->client->pers.holsteredweapon)
	{
		if (level.bar_lvl)
			return;
		
		if (ent->client->pers.holsteredweapon == it)
		{
			ent->client->newweapon = ent->client->pers.holsteredweapon;
			ChangeWeapon (ent);
			ent->client->pers.holsteredweapon = 0;
			return;	
		}
		else
		{
			ent->client->pers.weapon = ent->client->pers.holsteredweapon; 
			ent->client->pers.holsteredweapon = NULL;
		}
	}

	it->use (ent, it);

	if (!ent->client->pers.holsteredweapon && !ent->client->pers.weapon && ent->client->newweapon)
	{
		ChangeWeapon (ent);
	}
}


/*
==================
Cmd_Drop_f

Drop an inventory item
==================
*/
void Cmd_Drop_f (edict_t *ent)
{
	int			index;
	gitem_t		*it;
	char		*s;

	s = gi.args();
	it = FindItem (s);
	if (!it)
	{
		gi.cprintf(ent, PRINT_HIGH, "not a valid item: %s\n", s);
		return;
	}
	if (!it->drop)
	{
		gi.cprintf(ent, PRINT_HIGH, "Item is not dropable.\n");
		return;
	}

	index = ITEM_INDEX(it);
	if (!ent->client->pers.inventory[index])
	{
		if (strcmp (it->pickup_name, "Pistol") == 0)
		{
			//gi.dprintf ("silencer_shots: %d\n", ent->client->pers.silencer_shots);

			if (!ent->client->pers.silencer_shots)
			{
				gi.cprintf(ent, PRINT_HIGH, "Out of item: %s\n", s);
				return;
			}
			
			it = FindItem ("SPistol");
			index = ITEM_INDEX (it);
			if (!ent->client->pers.inventory[index])
			{
				gi.cprintf(ent, PRINT_HIGH, "Out of item: %s\n", s);
				return;
			}
		}
		else 
		{
			gi.cprintf(ent, PRINT_HIGH, "Out of item: %s\n", s);
			return;
		}
	}

	it->drop (ent, it);


}


/*
=================
Cmd_Inven_f
=================
*/
void Cmd_Inven_f (edict_t *ent)
{
	int			i;
	gclient_t	*cl;

	cl = ent->client;

	cl->showscores = NO_SCOREBOARD;
	cl->showhelp = false;

	if (cl->showinventory)
	{
		cl->showinventory = false;
		return;
	}

	cl->showinventory = true;

	gi.WriteByte (svc_inventory);
	for (i=0 ; i<MAX_ITEMS ; i++)
	{
		gi.WriteShort (cl->pers.inventory[i]);
	}
	gi.unicast (ent, true);
}

/*
=================
Cmd_InvUse_f
=================
*/
void Cmd_InvUse_f (edict_t *ent)
{
	gitem_t		*it;


	ValidateSelectedItem (ent);

	if (ent->client->pers.selected_item == -1)
	{
		gi.cprintf(ent, PRINT_HIGH, "No item to use.\n");
		return;
	}

	it = &itemlist[ent->client->pers.selected_item];
	if (!it->use)
	{
		gi.cprintf(ent, PRINT_HIGH, "Item is not usable.\n");
		return;
	}
	it->use (ent, it);
}

// KPX crash_weap_order: key-number weapon cycle order (1..8) without reordering itemlist[]
static const char *const kpx_crash_weap_order[] = {
	"Pipe",
	"Crowbar",
	"Pistol",
	"SPistol",
	"desert",
	"Shotgun",
	"mp5",
	"uzi",
	"m4a1",
	"dragunov",
	"grenade",
	"molotov",
	"awsm",
	"msg90",
	"bomb",
	"defuse"
};

static void Crash_CycleWeapon (edict_t *ent, int dir)
{
	gclient_t	*cl;
	int			i, index;
	gitem_t		*it, *newweapon, *cur_weapon;
	int			selected_weapon;

	cl = ent->client;

	if (cl->pers.spectator == SPECTATING)
		return;

	if (ent->movetype == MOVETYPE_NOCLIP)
		return;

	if (!cl->pers.weapon)
		return;

	// Ridah, if already changing weapons, start from the queued weapon, for faster cycling
	if (cl->newweapon)
		cur_weapon = cl->newweapon;
	else
		cur_weapon = cl->pers.weapon;

	selected_weapon = ITEM_INDEX(cur_weapon);
	newweapon = cl->newweapon;

	if (crash_weap_order && crash_weap_order->value != 0)
	{
		int count = (int)(sizeof(kpx_crash_weap_order) / sizeof(kpx_crash_weap_order[0]));
		int start_pos = -1;

		if (cur_weapon && cur_weapon->pickup_name)
		{
			for (i = 0; i < count; i++)
			{
				if (!Q_stricmp (cur_weapon->pickup_name, kpx_crash_weap_order[i]))
				{
					start_pos = i;
					break;
				}
			}
		}

		if (start_pos >= 0)
		{
			for (i = 1; i < count; i++)
			{
				int pos = (start_pos + (dir > 0 ? i : (count - i))) % count;
				it = FindItem ((char *)kpx_crash_weap_order[pos]);
				if (!it)
					continue;
				index = ITEM_INDEX(it);
				if (!cl->pers.inventory[index])
					continue;
				if (!it->use)
					continue;
				if (!(it->flags & IT_WEAPON))
					continue;

				it->use (ent, it);
				if (cl->newweapon != newweapon)
				{
					it = cl->newweapon;
					// Ridah, show the current weapon on the hud, for easy scrolling
					if (it && it->icon && !strstr(it->icon, "pipe"))
					{
						cl->ps.stats[STAT_PICKUP_ICON] = gi.imageindex(it->icon);
						cl->ps.stats[STAT_PICKUP_STRING] = CS_ITEMS + ITEM_INDEX(it);
						cl->pickup_msg_time = level.time + 5.5;
					}
					else
						cl->pickup_msg_time = 0;

					return;	// successful
				}
			}
			return;
		}
	}

	// Stock Crash itemlist[] cycle order
	for (i = 1; i < MAX_ITEMS; i++)
	{
		index = (selected_weapon + (dir > 0 ? i : (MAX_ITEMS - i))) % MAX_ITEMS;
		if (!cl->pers.inventory[index])
			continue;
		it = &itemlist[index];
		if (!it->use)
			continue;
		if (! (it->flags & IT_WEAPON) )
			continue;

		it->use (ent, it);
		if (cl->newweapon != newweapon)
		{
			it = cl->newweapon;
			// Ridah, show the current weapon on the hud, for easy scrolling
			if (it && it->icon && !strstr(it->icon, "pipe"))
			{
				cl->ps.stats[STAT_PICKUP_ICON] = gi.imageindex(it->icon);
				cl->ps.stats[STAT_PICKUP_STRING] = CS_ITEMS + ITEM_INDEX(it);
				cl->pickup_msg_time = level.time + 5.5;
			}
			else
				cl->pickup_msg_time = 0;

			return;	// successful
		}
	}
}

/*
=================
Cmd_WeapPrev_f
=================
*/
// MH: updated from MM2
void Cmd_WeapPrev_f (edict_t *ent)
{
	if (ent->client->showscores == SCORE_JB_MENU)
	{
		JB_MenuSelectDelta(ent, -1);
		return;
	}

	Crash_CycleWeapon (ent, -1);
}

#define DREWACTIVATEDISTANCE	96

// JOSEPH 11-MAY-99
qboolean infront_angle_activate (vec3_t selfang, vec3_t selforg, vec3_t otherorg)
{
	vec3_t	vec;
	float	dot;
	vec3_t	forward;

	AngleVectors (selfang, forward, NULL, NULL);
	VectorSubtract (otherorg, selforg, vec);
	VectorNormalize (vec);
	dot = DotProduct (vec, forward);
	
	if (dot > 0.95)
		return true;
	return false;
}
// END JOSEPH

static qboolean KPX_IsDoorEntity (edict_t *target)
{
	if (!target || !target->inuse || !target->classname)
		return false;
	return (strcmp (target->classname, "func_door") == 0
		|| strcmp (target->classname, "func_door_rotating") == 0);
}

// JOSEPH 21-SEP-98
void Cmd_Activate_f (edict_t *ent)
{
	edict_t		*trav, *best;
	float		best_dist=9999, this_dist;

	if (ent->client && ent->client->showscores == SCORE_JB_MENU)
	{
		JB_MenuActivate(ent);
		return;
	}

	if (ent->movetype == MOVETYPE_NOCLIP) {
		if (ent->client->pers.spectator == SPECTATING)
		{
			if (maxclients->value > 1)
			{
				if (!ent->client->chase_target){
					ent->client->chasemode = CHASE_INIT;  // snap
					ent->client->chase_check = level.framenum;
					ChaseNext(ent, 0);
				}
				else if (!ent->client->pers.team) // MH: only disable it if not on a team, so they can't spec other team
				{
					ChaseStop(ent);
				}
			}
		}
		return;
	}

	// if we are ducking
	if (ent->client->ps.pmove.pm_flags & PMF_DUCKED)
	{
		// find the near enemy 
		trav = best = NULL;
		// JOSEPH 13-MAY-99
		while (trav = findradius( trav, ent->s.origin, 80 ))
		// END JOSEPH
		{
			// JOSEPH 14-MAY-99
			if (!(trav->svflags & SVF_MONSTER))
				continue;
			// END JOSEPH
			// JOSEPH 6-JAN-99
			if (trav == ent)
				continue;
			// END JOSEPH
			//if (!infront(ent, trav))
			//	continue;
			//if (!visible(ent, trav))
			//	continue;
			if (((this_dist = VectorDistance(ent->s.origin, trav->s.origin)) > best_dist) && (this_dist > 32))
				continue;
			
			best = trav;
			best_dist = this_dist;
		}

		// if the enemy has cash - then take it
		// Joseph 14-MAY-99
		if ((best) && (best->currentcash > 0) && best->health <= 0)
		// END JOSEPH
		{
			int     index;
			gitem_t *item;
			
			ent->client->pers.currentcash += best->currentcash;
			//gi.cprintf(ent, PRINT_HIGH, "%i dollars found\n", best->currentcash);
			ent->client->ps.stats[STAT_CASH_PICKUP] = best->currentcash;
			best->currentcash = 0;
			// flash the screen green
			ent->client->bonus_alpha = 0.25;	
			ent->client->bonus_alpha_color = 2;	
			gi.sound (ent, CHAN_AUTO, gi.soundindex("world/pickups/cash.wav"), 1, ATTN_NORM, 0);		

			item = FindItem ("Cash");
			index = ITEM_INDEX (item);
			// show icon and name on status bar
			ent->client->ps.stats[STAT_PICKUP_ICON] = gi.imageindex(item->icon);
			ent->client->ps.stats[STAT_PICKUP_STRING] = CS_ITEMS+index;
			ent->client->pickup_msg_time = level.time + 5.5;		
		}
	}

	// JOSEPH 1-OCT-98
	// Work in progress
	/*{
	edict_t		*trav, *best;
	float		best_dist=9999, this_dist;
	
		// find the nearest pull-enabled object 
		trav = best = NULL;
		while (trav = findradius( trav, ent->s.origin, 128 ))
		{
			if (!trav->pullable)
				continue;
			//if (!infront(ent, trav))
			//	continue;
			//if (!visible(ent, trav))
			//	continue;
			if (((this_dist = VectorDistance(ent->s.origin, trav->s.origin)) > best_dist) && (this_dist > 64))
				continue;
			
			best = trav;
			best_dist = this_dist;
		}

		// If we find something to drag
		if (best)
		{
			vec3_t	up, forward;
						
			AngleVectors(ent->s.angles, forward, NULL, up);
			//VectorScale (forward, 50, best->velocity);
			VectorMA (best->velocity, 400, up, best->velocity);
			best->movetype = MOVETYPE_TOSS;
			best->groundentity = NULL;
		}
	}*/
	// END JOSEPH

	// JOSEPH 11-MAY-99
	// find a usable brush entity and tag it as such
	{
		edict_t		*target, *toptarget;
		vec3_t		dest;
		trace_t		trace, tr;
		vec3_t		dir, neworigin, endorg;	
		float       topdistance;
		int			directtarget;

		target = NULL;
		toptarget = NULL;
		topdistance = 10000;
		directtarget = 0;

		/* KPX: direct aim ray check first so looking directly at any reachable door leaf
		   (including open doors, rollup doors, or proxy-linked rotating doors like rdoor5)
		   always selects it reliably even if its bbox midpoint is beyond findradius. */
		VectorCopy (ent->s.origin, neworigin);
		neworigin[2] += ent->viewheight;
		AngleVectors (ent->client->ps.viewangles, dir, NULL, NULL);
		VectorMA (neworigin, DREWACTIVATEDISTANCE * (1 + (deathmatch->value != 0)), dir, dest);
		trace = gi.trace (neworigin, vec3_origin, vec3_origin, dest, ent, MASK_SOLID);
		if (trace.fraction < 1.0f && trace.ent && KPX_DoorCanPlayerActivate (trace.ent))
		{
			directtarget = 1;
			if (trace.ent->team && trace.ent->teammaster)
				toptarget = trace.ent->teammaster;
			else
				toptarget = trace.ent;
			goto startyourtriggers;
		}

		while (((target = findradius(target, ent->s.origin, DREWACTIVATEDISTANCE * (1 + (deathmatch->value != 0)))) || toptarget) && !directtarget)
		{
			qboolean is_door_target = false;
			if (!target)
				goto startyourtriggers;
			if (!(target->activate_flags & ACTIVATE_GENERAL))
				continue;
			is_door_target = KPX_IsDoorEntity (target);
			if (target->targetname && target->key != -1)
			{
				if (!is_door_target || !KPX_DoorCanPlayerActivate (target))
					continue;
			}
			
			VectorCopy(ent->s.origin, neworigin);
			neworigin[2] += ent->viewheight;
			
			AngleVectors( ent->client->ps.viewangles, dir, NULL, NULL );
			VectorMA (neworigin, DREWACTIVATEDISTANCE * (1 + (deathmatch->value != 0)), dir, dest);

			trace = gi.trace (neworigin, vec3_origin, vec3_origin, dest, ent, MASK_SOLID);
			
			// JOSEPH 19-MAY-99
			if (trace.ent && trace.ent->classname && (!strcmp(trace.ent->classname, "func_lift")))
			{
				edict_t		*targetL;

				targetL = NULL;

				while (((targetL = findradius(targetL, trace.endpos, 16))))
				{
					if (!(targetL->activate_flags & ACTIVATE_GENERAL))
						continue;			
					if (targetL->targetname && targetL->key != -1)
						continue;
					if (targetL->classname && (!strcmp(targetL->classname, "func_button")))
					{
						toptarget = targetL;
						goto startyourtriggers;
					}
				}
			}
			// END JOSEPH
			
			// JOSEPH 14-MAY-99
			if (trace.ent == target)
			{
				directtarget = 1;	
				
				if ((strcmp (target->classname, "func_door") == 0) ||
					(strcmp (target->classname, "func_door_rotating") == 0))
				{
					if ((target->team) && (target->teammaster))
					{
						toptarget = target->teammaster;
						goto startyourtriggers;
					}
				}

				toptarget = target;
				goto startyourtriggers;
			}
			// END JOSEPH

			VectorAdd (target->absmin, target->absmax, endorg);				
			VectorScale (endorg, 0.5, endorg);

			if (!(infront_angle_activate(ent->client->v_angle, neworigin, endorg)))
				continue;

			if (VectorDistance(trace.endpos, dest ) > topdistance)
				continue;
			
			tr = gi.trace(neworigin, NULL, NULL, endorg, ent, MASK_SOLID);

			// Ridah, added this since it's frustrating hitting the switches in deathmatch
			if (!deathmatch->value || (is_door_target && target->targetname) || (!Q_stricmp(target->classname, "func_button") && target->target && !Q_stricmp(target->target, "safe2"))) // MH: fix for button without target
			if (tr.ent != target)
				continue;

			topdistance = VectorDistance(trace.endpos, dest);
			toptarget = target;
			continue;

startyourtriggers:			

			target = toptarget;	
			toptarget = NULL;
	
	// END JOSEPH

	/*{
		edict_t		*target;
		vec3_t		dest, src;
		trace_t		trace;
		vec3_t		dir;	


		target = NULL;
		
		while (target = findradius ( target, ent->s.origin, DREWACTIVATEDISTANCE))
		{
			if (!(target->activate_flags & ACTIVATE_GENERAL))
				continue;
			if (target->targetname && target->key != -1)
				continue;

			if (strcmp (target->classname, "func_door") == 0)
			{
				AngleVectors( ent->client->ps.viewangles, dir, NULL, NULL );
				VectorMA (ent->s.origin, DREWACTIVATEDISTANCE, dir, dest);
			}
			else if (strcmp (target->classname, "misc_cut_scene") == 0)
			{
				AngleVectors( ent->client->ps.viewangles, dir, NULL, NULL );
				VectorMA (ent->s.origin, DREWACTIVATEDISTANCE, dir, dest);
			}
			else
			{
				VectorAdd (target->absmin, target->absmax, dest);
				VectorScale (dest, 0.5, dest);
			}


			// Ridah, fix close to buttons not working
			VectorCopy( ent->s.origin, src );
			if (	(dest[2] > (ent->s.origin[2] + ent->mins[2]))
				&&	(dest[2] < (ent->s.origin[2] + ent->maxs[2])))
			{
				src[2] = dest[2];
			}

			trace = gi.trace (ent->s.origin, vec3_origin, vec3_origin, dest, ent, MASK_SOLID);

			// Rafael
			if (trace.ent != target)
			{
				// Ridah, fix close to buttons not working
				if (VectorDistance( trace.endpos, dest ) > 32)
					continue;
			}*/
	
			// JOSEPH 12-MAR-99-B
			// If it must be trigger unlocked
			if (target->key < 0)
			{
				gi.sound (ent, CHAN_AUTO, gi.soundindex("world/doors/dr_locked.wav"), 1, ATTN_NORM, 0);
				continue;
			}
			// END JOSEPH

			// JOSEPH 19-MAR-99-B
			// Kingpin keys must be placed here to open doors
			if (target->key > 0)
			{
				switch(target->key)
				{
					case 1:
					{
						if (!ent->client->pers.inventory[ITEM_INDEX(FindItem("StoreRoomKey"))])
						{
							gi.sound (ent, CHAN_AUTO, gi.soundindex("world/doors/dr_locked.wav"), 1, ATTN_NORM, 0);
							continue;
						}
					}
					break;			

					case 2:
					{
						if (!ent->client->pers.inventory[ITEM_INDEX(FindItem("Electrical_Room"))])
						{
							gi.sound (ent, CHAN_AUTO, gi.soundindex("world/doors/dr_locked.wav"), 1, ATTN_NORM, 0);
							continue;
						}
					}
					break;	
					
					case 3:
					{
						if (!ent->client->pers.inventory[ITEM_INDEX(FindItem("Chem_Plant_Key"))])
						{
							gi.sound (ent, CHAN_AUTO, gi.soundindex("world/doors/dr_locked.wav"), 1, ATTN_NORM, 0);			
							continue;
						}
					}
					break;	

					case 4:
					{
						if (!ent->client->pers.inventory[ITEM_INDEX(FindItem("Bridge_Key"))])
						{
							gi.sound (ent, CHAN_AUTO, gi.soundindex("world/doors/dr_locked.wav"), 1, ATTN_NORM, 0);					
							continue;
						}
					}
					break;	

					case 5:
					{
						if (!ent->client->pers.inventory[ITEM_INDEX(FindItem("Shipyard_Key"))])
						{
							gi.sound (ent, CHAN_AUTO, gi.soundindex("world/doors/dr_locked.wav"), 1, ATTN_NORM, 0);					
							continue;
						}
					}
					break;	

					case 6:
					{
						if (!ent->client->pers.inventory[ITEM_INDEX(FindItem("Warehouse_Key"))])
						{
							gi.sound (ent, CHAN_AUTO, gi.soundindex("world/doors/dr_locked.wav"), 1, ATTN_NORM, 0);					
							continue;
						}
					}
					break;	

					case 7:
					{
						if (!ent->client->pers.inventory[ITEM_INDEX(FindItem("Shop_Key"))])
						{
							gi.sound (ent, CHAN_AUTO, gi.soundindex("world/doors/dr_locked.wav"), 1, ATTN_NORM, 0);					
							continue;
						}
					}
					break;
					
					case 8:
					{
						if (!ent->client->pers.inventory[ITEM_INDEX(FindItem("Ticket"))])
						{
							gi.sound (ent, CHAN_AUTO, gi.soundindex("world/doors/dr_locked.wav"), 1, ATTN_NORM, 0);					
							continue;
						}
						else
							ent->client->pers.inventory[ITEM_INDEX(FindItem("Ticket"))] = 0;
					}
					break;	

					case 9:
					{
						if (!ent->client->pers.inventory[ITEM_INDEX(FindItem("Office_Key"))])
						{
							gi.sound (ent, CHAN_AUTO, gi.soundindex("world/doors/dr_locked.wav"), 1, ATTN_NORM, 0);					
							continue;
						}
					}
					break;	

					case 10:
					{
						if (!ent->client->pers.inventory[ITEM_INDEX(FindItem("key10"))])
						{
							gi.sound (ent, CHAN_AUTO, gi.soundindex("world/doors/dr_locked.wav"), 1, ATTN_NORM, 0);					
							continue;
						}
					}
					break;					

					case 11:
					{
						if (!(EP_UnlockDoorFlag (ent)))
						{
							gi.sound (ent, CHAN_AUTO, gi.soundindex("world/doors/dr_locked.wav"), 1, ATTN_NORM, 0);					
							continue;
						}
					}
				}

				// Ridah, once unlocked, stay unlocked
				target->key = 0;
			}
			// END JOSEPH			

			// we have a valid one so lets flag it
			if (KPX_IsDoorEntity (target))
			{
				edict_t *master = ((target->flags & FL_TEAMSLAVE) && target->teammaster) ? target->teammaster : target;
				master->activate_flags &= ~(ACTIVATE_PULL_OPEN | ACTIVATE_STEALTH_OPEN | ACTIVATE_PLAYER_TOGGLE);
				if (sv_pull_doors && sv_pull_doors->value
					&& KPX_DoorIsOrProxiesClosedBidirRot (master)
					&& ent->client->kpx_last_forwardmove < 0)
				{
					master->activate_flags |= ACTIVATE_PULL_OPEN;
				}
				if (sv_stealth_doors && sv_stealth_doors->value)
					master->activate_flags |= ACTIVATE_STEALTH_OPEN;
				master->activate_flags |= (ACTIVATE_AND_OPEN | ACTIVATE_PLAYER_TOGGLE);
				target = master;
				break;
			}
			if (target->classname && strcmp (target->classname, "func_button") == 0)
			{
				target->activate_flags &= ~(ACTIVATE_PULL_OPEN | ACTIVATE_STEALTH_OPEN);
				if (sv_stealth_doors && sv_stealth_doors->value)
					target->activate_flags |= ACTIVATE_STEALTH_OPEN;
				if (sv_pull_doors && sv_pull_doors->value
					&& ent->client->kpx_last_forwardmove < 0)
					target->activate_flags |= ACTIVATE_PULL_OPEN;
			}
			target->activate_flags |= ACTIVATE_AND_OPEN;
			break;
		}
		
		if (target)
			if (target->activate_flags & ACTIVATE_AND_OPEN)
				if (target->use)
				{
//					gi.dprintf( "%s, %s\n", target->classname, target->target );
					target->use (target, ent, ent);
				}
	}

	// Ridah, moveout command
 	if ((ent->cast_info.aiflags & AI_DOKEY || ent->cast_info.aiflags & AI_MOVEOUT) && ent->client->pers.friends > 0)
	{
		vec3_t	start, end, dir;
		trace_t tr;

		AngleVectors( ent->client->ps.viewangles, dir, NULL, NULL );

		VectorCopy( ent->s.origin, start );
		start[2] += ent->viewheight;

		VectorMA( start, 2048, dir, end );

		tr = gi.trace( start, NULL, NULL, end, ent, MASK_SHOT );

		if (	(tr.fraction < 1)
			&&	(tr.ent->svflags & SVF_MONSTER)
			&&	(tr.ent->health > 0)
			&&	(tr.ent->cast_group != ent->cast_group))
		{
			int i;

			ent->moveout_ent = tr.ent;

			// look for a friend to say this to
			for (i=0; i<level.num_characters; i++)
			{
				if (!level.characters[i])
					continue;
				if (level.characters[i]->health <= 0)
					continue;
				if (level.characters[i]->leader != ent)
					continue;

				if (!(level.characters[i]->cast_info.aiflags & AI_MOVEOUT))
					continue;
				
				Voice_Random( ent, level.characters[i], hiredguy_combat_moveout, NUM_HIREDGUY_COMBAT_MOVEOUT );
				break;
			}
		}

		else if (ent->cast_info.aiflags & AI_DOKEY)
		{
			EP_Check_DoKey (ent, tr.ent);
			// gi.dprintf ("gave a go do key order\n");
		}
	}

}
// END JOSEPH

// RAFAEL 01-11-99

void Cmd_Reload_f (edict_t *ent)
{
	gclient_t	*cl;

	cl = ent->client;
	
	if (!cl->pers.weapon)
		return;

	// Ridah, fixes Tommygun reloading twice, if hit "reload" as it starts to auto-reload when out of ammo
	if (ent->client->weaponstate == WEAPON_RELOADING)
		return;

	if (ent->client->weaponstate != WEAPON_READY && ent->client->weaponstate != WEAPON_FIRING)
		return;

	// MH: don't reload if there is no more ammo
	if (!ent->client->pers.inventory[ent->client->ammo_index])
		return;

	ent->client->reload_weapon = true;
}
// END 01-11-99


// JOSEPH 6-FEB-99
void Cmd_Holster_f (edict_t *ent)
{
	gclient_t *cl;

	if (deathmatch->value)
		return;

	if (level.bar_lvl)
	{
		gi.dprintf ("no weapons on this level\n");
		return;
	}

	cl = ent->client;

	if (!cl->pers.holsteredweapon)
	{
		if (!cl->pers.weapon)
			return;

		cl->pers.holsteredweapon = cl->pers.weapon;
		cl->newweapon = NULL;
		cl->weaponstate = WEAPON_DROPPING;

		if (ent->s.renderfx2 & RF2_FLAMETHROWER)
			ent->s.renderfx2 &= ~RF2_FLAMETHROWER;
	}
	else
	{
		if (cl->ps.gunindex != 0)
			return;
  
		cl->newweapon = cl->pers.holsteredweapon;
		ChangeWeapon (ent);
		cl->pers.holsteredweapon = 0;  
	}
}

void Cmd_HolsterBar_f (edict_t *ent)
{
	gclient_t *cl;

	cl = ent->client;

	if (deathmatch->value)
		return;

	if (level.bar_lvl)
	{
		if (!cl->pers.holsteredweapon)
		{
			if (!cl->pers.weapon)
				return;

			cl->pers.holsteredweapon = cl->pers.weapon;
			//cl->newweapon = NULL;
			//cl->weaponstate = WEAPON_DROPPING;
			cl->ps.gunindex = 0;
		}
	}
	
	else
	{
		if (cl->ps.gunindex != 0)
			return;
  
		cl->newweapon = cl->pers.holsteredweapon;
		ChangeWeapon (ent);
		cl->pers.holsteredweapon = 0;  
	}
	
	
}
// END JOSEPH

// JOSEPH 29-DEC-98
void Cmd_Hud_f (edict_t *ent)
{
	gi.WriteByte (svc_hud);
	gi.unicast (ent, true);
}
// END JOSEPH

void Cmd_Flashlight_f (edict_t *ent)
{
	if (!ent->client->flashlight && ent->client->pers.inventory[ITEM_INDEX(FindItem("Flashlight"))])
		ent->client->flashlight = true;
	else
		ent->client->flashlight = false;
}


/*
=================
Cmd_WeapNext_f
=================
*/
// MH: updated from MM2
void Cmd_WeapNext_f (edict_t *ent)
{
	if (ent->client->showscores == SCORE_JB_MENU)
	{
		JB_MenuSelectDelta(ent, 1);
		return;
	}

	Crash_CycleWeapon (ent, 1);
}

/*
=================
Cmd_WeapLast_f
=================
*/
// MH: updated from MM2
void Cmd_WeapLast_f (edict_t *ent)
{
	gclient_t	*cl;
	int			index;
	gitem_t		*it, *newweapon;

	cl = ent->client;

	if (cl->pers.spectator == SPECTATING)
		return;

	if (ent->movetype == MOVETYPE_NOCLIP)
		return;

	if (!cl->pers.weapon || !cl->pers.lastweapon)
		return;

	newweapon = cl->newweapon;

	index = ITEM_INDEX(cl->pers.lastweapon);
	if (!cl->pers.inventory[index])
		return;
	it = &itemlist[index];
	if (!it->use)
		return;
	if (! (it->flags & IT_WEAPON) )
		return;

	it->use (ent, it);
	if (cl->newweapon == newweapon)
	{
		it = cl->newweapon;
		// Ridah, show the current weapon on the hud, for easy scrolling
		if (!strstr(it->icon, "pipe"))
		{
			cl->ps.stats[STAT_PICKUP_ICON] = gi.imageindex(it->icon);
			cl->ps.stats[STAT_PICKUP_STRING] = CS_ITEMS + ITEM_INDEX(it);
			cl->pickup_msg_time = level.time + 5.5;
		}
		else
			cl->pickup_msg_time = 0;
	}
}

/*
=================
Cmd_InvDrop_f
=================
*/
void Cmd_InvDrop_f (edict_t *ent)
{
	gitem_t		*it;
	int		index;
	char		*s;

	s = gi.args();

	ValidateSelectedItem (ent);

	if (ent->client->pers.selected_item == -1)
	{
		gi.cprintf(ent, PRINT_HIGH, "No item to drop.\n");
		return;
	}

	it = &itemlist[ent->client->pers.selected_item];
	if (!it->drop)
	{
		gi.cprintf(ent, PRINT_HIGH, "Item is not dropable.\n");
		return;
	}

	index = ITEM_INDEX(it);
	if (!ent->client->pers.inventory[index])
	{
		gi.cprintf(ent, PRINT_HIGH, "Out of item: %s\n", s);
		return;
	}

	it->drop (ent, it);
}

/*
=================
Cmd_Kill_f
=================
*/
// snap - not needed
/*
void Cmd_Kill_f (edict_t *ent)
{
gi.cprintf(ent, PRINT_HIGH, "no suiciding!\n");
return;

	// don't let spectators kill themselves
	if (ent->solid == SOLID_NOT)
		return;

	if((level.time - ent->client->respawn_time) < 5)
		return;
	ent->flags &= ~FL_GODMODE;
	ent->health = 0;
	meansOfDeath = MOD_SUICIDE;
	player_die (ent, ent, ent, 1, vec3_origin, 0, 0);
}
*/
/*
=================
Cmd_PutAway_f
=================
*/
void Cmd_PutAway_f (edict_t *ent)
{
	ent->client->showscores = NO_SCOREBOARD;
	ent->client->showhelp = false;
	ent->client->showinventory = false;
}

int PlayerSort (void const *a, void const *b)
{
	int		anum, bnum;

	anum = *(int *)a;
	bnum = *(int *)b;

	anum = game.clients[anum].ps.stats[STAT_FRAGS];
	bnum = game.clients[bnum].ps.stats[STAT_FRAGS];

	if (anum < bnum)
		return -1;
	if (anum > bnum)
		return 1;
	return 0;
}

static void FormatPlayerVersion (const edict_t *player_ent, char *out, size_t out_sz)
{
	const gclient_t *c;
	const char *ver_s, *kpx_pos = NULL;

	if (!out || !out_sz)
		return;
	out[0] = 0;
	if (!player_ent || !player_ent->client)
		return;
	c = player_ent->client;

	if (JB_IsBot (player_ent)
		|| (c->pers.netname[0] && (((unsigned char)c->pers.netname[0] & 0x7f) == '+')
			&& !strcmp (c->pers.ip, "127.0.0.1:0")))
	{
		Com_sprintf (out, (int)out_sz, "JB 1.0");
		return;
	}

	ver_s = Info_ValueForKey ((char *)c->pers.userinfo, "ver");
	if (ver_s && ver_s[0])
	{
		const char *p;
		for (p = ver_s; p[0] && p[1] && p[2]; p++)
		{
			if ((p[0] == 'k' || p[0] == 'K')
				&& (p[1] == 'p' || p[1] == 'P')
				&& (p[2] == 'x' || p[2] == 'X'))
			{
				kpx_pos = p + 3;
				break;
			}
		}
	}

	if (kpx_pos != NULL || c->pers.kpx_client || c->pers.version >= 122)
	{
		if (kpx_pos && kpx_pos[0])
		{
			char clean[20];
			size_t n = 0;
			const char *p = kpx_pos;
			if (*p == 'v' || *p == 'V' || *p == ' ' || *p == '-' || *p == '_')
				p++;
			while (*p && n + 1 < sizeof(clean))
			{
				if (p[0] == '-' && (p[1] == 'b' || p[1] == 'B') && (p[2] == 'e' || p[2] == 'E')
					&& (p[3] == 't' || p[3] == 'T') && (p[4] == 'a' || p[4] == 'A') && p[5] == '.')
				{
					clean[n++] = 'b';
					p += 6;
					continue;
				}
				if ((unsigned char)*p > ' ' && (unsigned char)*p < 127)
					clean[n++] = *p;
				p++;
			}
			clean[n] = 0;
			if (clean[0])
			{
				Com_sprintf (out, (int)out_sz, "KPX %s", clean);
				return;
			}
		}
		Com_sprintf (out, (int)out_sz, "KPX");
		return;
	}

	if (c->pers.patched > 0)
		Com_sprintf (out, (int)out_sz, "%.2fp%d", c->pers.version / 100.0, c->pers.patched);
	else
		Com_sprintf (out, (int)out_sz, "%.2f", c->pers.version / 100.0);
}

/*
=================
Cmd_Players_f
=================
*/
// MH: updated/replaced
void Cmd_Players_f (edict_t *ent)
{
	int		a;
	int		count;

	count = 0;

	gi.cprintf(ent, PRINT_HIGH, "num score ping name            version     country\n"
		"--- ----- ---- --------------- ----------- ---------------------\n");
	for (a=1; a<=maxclients->value; a++)
	{
		gclient_t *c = g_edicts[a].client;
		if (c && (g_edicts[a].inuse || (c->pers.connected && (kpded2 || curtime-c->pers.lastpacket < 120000))))
		{
			char ping[16], ver[24];
			sprintf(ping, g_edicts[a].inuse ? "%d" : "CNCT", c->ping);
			FormatPlayerVersion(&g_edicts[a], ver, sizeof(ver));
			gi.cprintf(ent, PRINT_HIGH, "%3d %5d %4s %-15s %-11s %s\n",
				a-1, c->resp.score, ping, c->pers.netname, ver, c->pers.country);
			count++;
		}
	}

	gi.cprintf (ent, PRINT_HIGH, "\n%i players\n", count);
}

/*
=================
Cmd_Wave_f
=================
*/
// snap - not used
/*
void Cmd_Wave_f (edict_t *ent, edict_t *other)
{
	char *cmd;
	int	rnd;

	cmd = gi.argv(0);

	if (!other->client)
		return;

	if (!ent->solid)
		return;

	// can't wave when ducked
	if (ent->client->ps.pmove.pm_flags & PMF_DUCKED)
		return;

	if (ent->client->last_wave > (level.time - 2) && (ent->client->last_wave <= level.time))
		return;

	ent->client->last_wave = level.time;

	// say something
	{

		if (!teamplay->value || (ent->client->pers.team != other->client->pers.team))
		{
			if (strstr(cmd, "key1"))
			{
				if (ent->gender == GENDER_MALE)
					Voice_Random(ent, other, player_profanity_level2, NUM_PLAYER_PROFANITY_LEVEL2);
				else if (ent->gender == GENDER_FEMALE)
					Voice_Random(ent, other, f_profanity_level2, F_NUM_PROFANITY_LEVEL2);
			}
			else	// profanity 3
			{
				if (ent->gender == GENDER_MALE)
					Voice_Random(ent, other, player_profanity_level3, NUM_PLAYER_PROFANITY_LEVEL3);
				else if (ent->gender == GENDER_FEMALE)
					Voice_Random(ent, other, f_profanity_level3, F_NUM_PROFANITY_LEVEL3);
			}
		}
		else	// stay here/moving out
		{
			if (strstr(cmd, "key3"))
			{		// hold
				if (ent->gender == GENDER_MALE)
					Voice_Random(ent, other, holdposition, NUM_HOLDPOSITION);
				else if (ent->gender == GENDER_FEMALE)
//					Voice_Random(ent, other, f_holdposition, F_NUM_HOLDPOSITION);
					Voice_Random(ent, other, rc_f_profanity_level1, 5);
			}
			else if (strstr(cmd, "key2"))	// lets go
			{
				if (ent->gender == GENDER_MALE)
					Voice_Random(ent, other, followme, NUM_FOLLOWME);
				else if (ent->gender == GENDER_FEMALE)
//					Voice_Random(ent, other, f_followme, F_NUM_FOLLOWME);
					Voice_Random(ent, other, rc_lola, 7);
			}
			else // converse
			{
				if (ent->gender == GENDER_MALE)
				{
					if (other->gender == GENDER_FEMALE)
						Voice_Random(ent, other, f_neutral_talk_player, F_NUM_NEUTRAL_TALK_PLAYER);
					else
						Voice_Random(ent, other, neutral_talk_player, NUM_NEUTRAL_TALK_PLAYER);
				}
				else if (ent->gender == GENDER_FEMALE)
				{
					Voice_Random(ent, other, f_neutral_talk, F_NUM_NEUTRAL_TALK);
				}
			}
		}
	}

	if (ent->client->anim_priority > ANIM_WAVE)
		return;

	ent->client->anim_priority = ANIM_WAVE;

	rnd = rand() % 3;

	switch (rnd)
	{
	case 0:
//		gi.cprintf(ent, PRINT_HIGH, "flipoff\n");
		ent->s.frame = FRAME_tg_bird_01-1;
		ent->client->anim_end = FRAME_tg_bird_10;
		break;
	case 1:
//		gi.cprintf(ent, PRINT_HIGH, "salute\n");
		ent->s.frame = FRAME_tg_crch_grab_01-1;
		ent->client->anim_end = FRAME_tg_crch_grab_16;
		break;
	case 2:
//		gi.cprintf(ent, PRINT_HIGH, "taunt\n");
		ent->s.frame = FRAME_tg_chin_flip_01-1;
		ent->client->anim_end = FRAME_tg_chin_flip_15;
		break;
	}

}
*/

/*
==================
Cmd_Say_f
==================
*/
void Cmd_Say_f (edict_t *ent, qboolean team, qboolean arg0)
{
	int		i, j;
	edict_t	*other;
	char	*p;
	char	text[2048];
	gclient_t *cl;
//	char	*ip;

	ent->client->pers.idle = 0; // MH: reset idle timer

	if (gi.argc () < 2 && !arg0)
		return;
	if (!arg0 && !*gi.argv(1)) // MH: dont print empty chat
		return;

#if 0
	// don't let us talk if we were just kicked
	ip = Info_ValueForKey( ent->client->pers.userinfo, "ip" );
	if (ip && ip[0])
	{
//		if (!strcmp(ip, last_kick_ip))
//		{
//			gi.cprintf( ent, PRINT_HIGH, "You cannot talk.\n" );
//			return;
//		}
	}
#endif
	if (!teamplay->value && !((int)(dmflags->value) & (DF_MODELTEAMS /*| DF_SKINTEAMS*/)))
		team = false;

	//snap, (dead) added to chat
	if (team)
	{
		if (ent->playing_ingame || !ent->client->pers.team) // MH: don't display "dead" for spectators
			Com_sprintf (text, sizeof(text), ":(%s): ", ent->client->pers.netname);
		else
		{
			// MH: no team-talk when dead
			gi.cprintf(ent, PRINT_CHAT, "You can't use team-talk when dead.\n");
			return;
		}
	}
	else
	{
		if (ent->playing_ingame || !ent->client->pers.team) // MH: don't display "dead" for spectators
			Com_sprintf (text, sizeof(text), ":%s: ", ent->client->pers.netname);
		else
			Com_sprintf (text, sizeof(text), ":(dead)%s: ", ent->client->pers.netname);
	}

	if (arg0)
	{
		strcat (text, gi.argv(0));
		strcat (text, " ");
		strcat (text, gi.args());
	}
	else
	{
		p = gi.args();

		if (*p == '"')
		{
			p++;
			p[strlen(p)-1] = 0;
		}
		strcat(text, p);
	}

	if (strchr(text,13)) {
		if (!ent->anonwarn) {
			gi.cprintf(ent, PRINT_CHAT, "anonymous text is not allowed on this server!\n");
			ent->anonwarn++;
		}
		return;
	}


	// don't let text be too long for malicious reasons
	if (strlen(text) > 150)
		text[150] = 0;

	strcat(text, "\n");

	if (flood_msgs->value) {
		cl = ent->client;

      if (level.time < cl->flood_locktill) {
			gi.cprintf(ent, PRINT_HIGH, "You can't talk for %d more seconds\n",
				(int)(cl->flood_locktill - level.time));
            return;
      }
      i = cl->flood_whenhead - flood_msgs->value + 1;
      if (i < 0)
          i = (sizeof(cl->flood_when)/sizeof(cl->flood_when[0])) + i;
		if (cl->flood_when[i] && 
			level.time - cl->flood_when[i] < flood_persecond->value) {
			cl->flood_locktill = level.time + flood_waitdelay->value;
			gi.cprintf(ent, PRINT_CHAT, "Flood protection:  You can't talk for %d seconds.\n",
				(int)flood_waitdelay->value);
         return;
      }

      // if they repeat themselves really quickly, bitch-slap time
		if (cl->flood_when[cl->flood_whenhead] && (cl->flood_when[cl->flood_whenhead] > level.time - 1) &&
			!strcmp( ent->client->flood_lastmsg, text ))
		{
			cl->flood_locktill = level.time + flood_waitdelay->value;
			gi.cprintf(ent, PRINT_CHAT, "Flood protection:  You can't talk for %d seconds.\n",
				(int)flood_waitdelay->value);
         return;
		}

		cl->flood_whenhead = (cl->flood_whenhead + 1) %
			(sizeof(cl->flood_when)/sizeof(cl->flood_when[0]));
		cl->flood_when[cl->flood_whenhead] = level.time;
	}

	strcpy( ent->client->flood_lastmsg, text );
	
	if (dedicated->value)
		gi.cprintf(NULL, PRINT_CHAT, "%s", text);

	for (j = 1; j <= game.maxclients; j++) {
		other = &g_edicts[j];
		if (!(other->inuse))
			continue;
		if (!(other->client))
			continue;
		//snap
/*		if(ent->playing_ingame != other->playing_ingame) // MH: removed to allow chat between players and spectators
			continue;*/

		if (team) {
			if (!teamplay->value || ent->client->pers.team!=other->client->pers.team)
				if (!OnSameTeam(ent, other))
					continue;
//			if ((ent->client->pers.team == 0) != (other->client->pers.team == 0))
//				continue;
		}
		gi.cprintf(other, PRINT_CHAT, "%s", text);
	}

	if (!JB_IsBot(ent) && !team)
	{
		char *colon = strstr(text, ": ");
		if (colon)
			JB_OnHumanChat(ent, colon + 2);
	}
}

//===========
// snap- drop bomb command
//==========
extern void NoAmmoWeaponChange (edict_t *ent);
void Cmd_DropBomb_f (edict_t *ent)
{
	gitem_t		*item;
	edict_t		*drop;

	if (ent->crashType != CRASH_BOMBHOLDER){
		gi.cprintf(ent, PRINT_HIGH, "You do not have a bomb!\n");
		return;
	}

	if (!strcmp(ent->client->pers.weapon->pickup_name, "bomb"))
		NoAmmoWeaponChange (ent);

	item = FindItem("bomb"); 
	drop = Drop_Item (ent, item);
	drop->spawnflags = DROPPED_PLAYER_ITEM;

    ent->client->pers.inventory[ITEM_INDEX(item)] = 0;

	gi.bprintf (PRINT_HIGH, "%s Dropped The Bomb!\n", ent->client->pers.netname);

	ent->crashType = CRASH_NORMAL;


}


//===================================================================================
// Papa 10.6.99 - added the ability to drop your current cash - still buggy
//===================================================================================


void Cmd_DropCash_f (edict_t *self)
{
	edict_t		*cash;

	if ((int)(dmflags->value) & DF_DROP_CASH)
	{
		if (self->client->pers.currentcash)
		{
			cash = SpawnTheWeapon( self, "item_cashroll" );
			cash->currentcash = self->client->pers.currentcash;
			self->client->pers.currentcash = 0;

/*			cash->velocity[0] = crandom() * 100;
			cash->velocity[1] = crandom() * 100;
			cash->velocity[2] = 0;

			VectorNormalize( cash->velocity );
			VectorScale( cash->velocity, 100, cash->velocity );
			cash->velocity[2] = 300;*/
		}
#if 0
		if (self->client->pers.bagcash)
		{
			if (self->client->pers.bagcash > 100)
				cash = SpawnTheWeapon( self, "item_cashbaglarge" );
			else
				cash = SpawnTheWeapon( self, "item_cashbagsmall" );

//			cash->nextthink = level.time + 120;

			cash->currentcash = -self->client->pers.bagcash;
			self->client->pers.bagcash = 0;

/*			cash->velocity[0] = crandom() * 100;
			cash->velocity[1] = crandom() * 100;
			cash->velocity[2] = 0;

			VectorNormalize( cash->velocity );
			VectorScale( cash->velocity, 100, cash->velocity );
			cash->velocity[2] = 300;*/
		}
#endif
	}
}

//===================================================================================
// Papa 10.6.99
//===================================================================================

//===================================================================================
// This is the start for all the commands that players can enter to run the mod.

//===================================================================================

void Cmd_PrintSettings_f (edict_t *ent)
{
	gi.cprintf(ent, PRINT_HIGH,"\nCurrent Game Settings.\n");
	gi.cprintf(ent, PRINT_HIGH,"======================\n\n");
	gi.cprintf(ent, PRINT_HIGH,"Map Timelimit   : %d\n", (int)map_timelimit->value); // MH: aligned
	gi.cprintf(ent, PRINT_HIGH,"Round Timelimit : %d\n", (int)timelimit->value); // MH: aligned
	gi.cprintf(ent, PRINT_HIGH,"Server password : %s\n", password->string);
	if (admincode[0] || !disable_admin_voting) {
		int			i,found;
		edict_t		*player;

		i=0;
		found = false;
		while ((!found) && (i<maxclients->value)) {
			player = g_edicts + 1 + i;
			i++;
			if (!player->inuse)
				continue;
			if (player->client->pers.admin > NOT_ADMIN)
				found = true;
		}

		if (found )
			gi.cprintf(ent, PRINT_HIGH,"Current admin   : %s\n\n",player->client->pers.netname);
		else 
			gi.cprintf(ent, PRINT_HIGH,"Current admin   : none\n\n");
	}
}

// MH: updated/replaced
void Cmd_CommandList_f (edict_t *ent)
{
	char buf[1000];

	gi.cprintf(ent, PRINT_HIGH, "\nCurrent Console Commands\n"
		"========================\n");
	strcpy(buf, "commands, motd, settings, players, maplist, changemap, votemap"); // MH: added votemap
	if (antilag->value)
		strcat(buf, ", antilag");
	if (admincode[0] || ent->client->pers.rconx[0])
		strcat(buf, ", admin");
	if (ent->client->pers.admin > NOT_ADMIN)
		strcat(buf, ", resign");
	else if (!disable_admin_voting)
		strcat(buf, ", elect");
	if (ent->client->pers.admin > NOT_ADMIN)
	{
		strcat(buf, ", setroundtime, setmaptime, restartgame, resetserver");
		if (enable_password)
			strcat(buf, ", setpassword");
	}
	gi.cprintf(ent, PRINT_HIGH, "%s\n", buf);
}

//===================================================================================
//===================================================================================


static qboolean Crash_IsVoteSpectator (const edict_t *ent)
{
	if (!ent || !ent->client)
		return true;
	if (teamplay && teamplay->value)
	{
		// In Crash (round-based teamplay), dead teammates waiting for the next round
		// are in SPECTATING / MOVETYPE_NOCLIP while still assigned to team 1 or 2.
		// True spectators always have pers.team == 0 (connect, Cmd_Spec_f, idle timeout).
		return (ent->client->pers.team != 1 && ent->client->pers.team != 2) ? true : false;
	}
	if (ent->client->pers.spectator == SPECTATING || ent->movetype == MOVETYPE_NOCLIP)
		return true;
	return false;
}

static int Crash_CountVoteEligible (qboolean *out_active_only)
{
	edict_t	*dude;
	int		i, active = 0, total = 0;

	for_each_player(dude, i)
	{
		if (JB_IsBot(dude))
			continue;
		total++;
		if (!Crash_IsVoteSpectator(dude))
			active++;
	}
	if (out_active_only)
		*out_active_only = (active > 0) ? true : false;
	return (active > 0) ? active : total;
}

// MH: updated/replaced
void Cmd_Yes_f (edict_t *ent)
{
	edict_t		*dude;
	int			i, nop, novy;
	qboolean	active_only = false;
	char		command [256];

	if (!ent || !ent->client || JB_IsBot(ent))
		return;

	if (level.voteset == NO_VOTES)
		gi.cprintf(ent, PRINT_HIGH, "There is nothing to vote on at this time\n");
	else if (ent->client->resp.vote != HASNT_VOTED)
		gi.cprintf(ent, PRINT_HIGH, "You have already voted\n");
	else
	{
		nop = Crash_CountVoteEligible(&active_only);
		if (active_only && Crash_IsVoteSpectator(ent))
		{
			gi.cprintf(ent, PRINT_HIGH, "Spectators are excluded from active-game votes\n");
			return;
		}
		ent->client->resp.vote = YES;
		novy = 0;
		for_each_player(dude,i)
		{
			if (JB_IsBot(dude))
				continue;
			if (active_only && Crash_IsVoteSpectator(dude))
				continue;
			if ((dude->client->resp.vote == YES) || (dude->client->resp.vote == CALLED_VOTE))
				novy++;
		}
		if (nop < 1)
			nop = 1;
		gi.bprintf (PRINT_HIGH, "%d out of %d have voted YES\n", novy, nop);
		if ((novy *2) > nop)
		{
			switch (level.voteset) // Papa - if you wanted to add different types of votes, you could do it here
			{
				case VOTE_ON_ADMIN:
					for_each_player (dude,i)
					{
						if (dude->client->resp.vote == CALLED_VOTE)
						{
							dude->client->pers.admin = ELECTED;
							gi.bprintf (PRINT_HIGH, "%s has been elected admin\n", dude->client->pers.netname);
							Cmd_CommandList_f(dude);
							break;
						}
					}
					break;
				case VOTE_ON_MAP:
					gi.bprintf (PRINT_HIGH, "The map change vote has passed\n");
					Com_sprintf (command, sizeof(command), "gamemap \"%s\"\n", votemap);
					gi.AddCommandString (command);
					break;
				case VOTE_ON_BOTS:
					JB_VoteApplyPassed ();
					break;
			}
			for_each_player (dude,i)
			{
				if (dude->client->resp.vote == CALLED_VOTE)
					dude->client->resp.vote = HASNT_VOTED;
				// MH: reset mouse sensitivity
				if (level.voteset == VOTE_ON_MAP)
					killscope(dude); 
			}
			level.voteset = NO_VOTES;
		}
	}
}

// MH: updated/replaced
void Cmd_No_f (edict_t *ent)
{
	edict_t		*dude;
	int			i, nop, novn;
	qboolean	active_only = false;

	if (!ent || !ent->client || JB_IsBot(ent))
		return;

	if (level.voteset == NO_VOTES)
		gi.cprintf(ent, PRINT_HIGH, "There is nothing to vote on at this time\n");
	else if (ent->client->resp.vote != HASNT_VOTED)
		gi.cprintf(ent, PRINT_HIGH, "You have already voted\n");
	else
	{
		nop = Crash_CountVoteEligible(&active_only);
		if (active_only && Crash_IsVoteSpectator(ent))
		{
			gi.cprintf(ent, PRINT_HIGH, "Spectators are excluded from active-game votes\n");
			return;
		}
		ent->client->resp.vote = NO;
		novn = 0;
		for_each_player(dude,i)
		{
			if (JB_IsBot(dude))
				continue;
			if (active_only && Crash_IsVoteSpectator(dude))
				continue;
			if (dude->client->resp.vote == NO)
				novn++;
		}
		if (nop < 1)
			nop = 1;
		if ((novn *2) >= nop)
		{
			switch (level.voteset) // Papa - if you wanted to add different types of votes, you could do it here
			{
				case VOTE_ON_ADMIN:
					gi.bprintf(PRINT_HIGH, "The request for admin has been voted down\n");
					break;
				case VOTE_ON_MAP:
					gi.bprintf(PRINT_HIGH, "The map change request has been voted down\n");
					break;
				case VOTE_ON_BOTS:
					JB_VoteAnnounceFailed (false);
					break;
			}
			for_each_player (dude,i)
			{
				if (dude->client->resp.vote == CALLED_VOTE)
					dude->client->resp.vote = HASNT_VOTED;
			}

			level.voteset = NO_VOTES;
		}
	}
}

void Cmd_Vote_f (edict_t *ent, char *vote)
{
	if (Q_stricmp (vote, "yes") == 0)
		Cmd_Yes_f (ent);
	else if (Q_stricmp (vote, "no") == 0)
		Cmd_No_f (ent);
	else if (!JB_VoteStart (ent, vote, gi.argv(2)))
		gi.cprintf(ent,PRINT_HIGH,"Vote YES, NO, BOTS, NOBOTS, LEVELBOTS, BOTSKILL, BOTCHAT, MOREBOTS, LESSBOTS, BOTCOUNT, or ADDBOT\n");
}

// MH: updated/replaced
void Cmd_Elect_f (edict_t *ent)
{
	edict_t		*dude;
	int			count=0;
	int			i;

	if (disable_admin_voting)
	{
		gi.cprintf(ent, PRINT_HIGH, "Electable admins has been disabled on this server\n");
		return;
	}

	for_each_player(dude, i)
	{
		if (dude->client->pers.admin > NOT_ADMIN)
		{
			if (dude == ent)
				gi.cprintf(ent, PRINT_HIGH, "You already have admin\n");
			else
				gi.cprintf(ent, PRINT_HIGH, "%s already has admin\n", dude->client->pers.netname);
			return;
		}
	}

	if (level.voteset == NO_VOTES)
	{
		qboolean active_only = false;
		for_each_player(dude,i)
		{
			dude->client->resp.vote = 0;
		}
		count = Crash_CountVoteEligible(&active_only);
		if (count <= 1 && (!active_only || !Crash_IsVoteSpectator(ent)))
		{
			ent->client->pers.admin = ELECTED;
			gi.bprintf (PRINT_HIGH, "%s has been elected admin\n", ent->client->pers.netname);
			Cmd_CommandList_f(ent);
			return;
		}
		gi.bprintf(PRINT_CHAT, "%s has requested admin privilages. Please vote YES or NO\n", ent->client->pers.netname);
		ent->client->resp.vote = CALLED_VOTE;
		level.voteframe = level.framenum;
		level.voteset= VOTE_ON_ADMIN;
	}
	else
		gi.cprintf(ent, PRINT_HIGH, "A vote is already in progress\n");
}


//===================================================================================
//===================================================================================



void Cmd_MapList_f (edict_t *ent)
{
	int		i;
	char	chunk[512];
	char	line[96];
	int		clen = 0;

	if (!num_maps)
	{
		gi.cprintf(ent, PRINT_HIGH, "No map list is configured on this server.\n");
		return;
	}

	// MH: display the map rotation, which is now in custom_list
	gi.cprintf(ent, PRINT_HIGH, "The map rotation on this server:\n");
	chunk[0] = 0;
	i = 0;
	if (num_maps > 20)
	{
		for (; i < num_maps - 1; i += 2)
		{
			int llen;
			Com_sprintf(line, sizeof(line), "   %-24s   %s\n", maplist[i], maplist[i + 1]);
			llen = (int)strlen(line);
			if (clen + llen >= (int)sizeof(chunk) - 1)
			{
				gi.cprintf(ent, PRINT_HIGH, "%s", chunk);
				clen = 0;
				chunk[0] = 0;
			}
			memcpy(chunk + clen, line, (size_t)llen + 1);
			clen += llen;
		}
	}
	for (; i < num_maps; i++)
	{
		int llen;
		Com_sprintf(line, sizeof(line), "   %s\n", maplist[i]);
		llen = (int)strlen(line);
		if (clen + llen >= (int)sizeof(chunk) - 1)
		{
			gi.cprintf(ent, PRINT_HIGH, "%s", chunk);
			clen = 0;
			chunk[0] = 0;
		}
		memcpy(chunk + clen, line, (size_t)llen + 1);
		clen += llen;
	}
	if (clen > 0)
		gi.cprintf(ent, PRINT_HIGH, "%s", chunk);
}


static qboolean Crash_IsKpq2MapName (const char *name)
{
	const char *p;
	if (!name || !name[0])
		return false;
	for (p = name; p[0] && p[1] && p[2] && p[3]; p++)
	{
		if ((p[0] == 'k' || p[0] == 'K')
			&& (p[1] == 'p' || p[1] == 'P')
			&& (p[2] == 'q' || p[2] == 'Q')
			&& p[3] == '2')
			return true;
	}
	return false;
}

qboolean ValidMap (char *mapname)
{
	if (Crash_IsKpq2MapName (mapname))
		return false;
	// MH: check that the map exists
	if (CheckFileExists(va("maps/%s.bsp", mapname)))
		return true;
	if (kpded2)
	{
		// check for an "override" file
		if (CheckFileExists(va("maps/%s.bsp.override", mapname)))
			return true;
	}

	return false;
}

// MH: updated/replaced
void Cmd_ChangeMap_f (edict_t *ent)
{
	char		*s;
	char		command [256];
	edict_t		*dude;
	int			i;
	qboolean	is_vote;

	if (gi.argc() < 2)
	{
		gi.cprintf(ent, PRINT_HIGH, "Usage: %s <mapname>\n", gi.argv(0));
		return;
	}

	s = gi.args();
	kp_strlwr(s);
	if (!ValidMap (s)) // Always make sure the map is on the server before switching
	{
		gi.cprintf(ent, PRINT_HIGH, "%s is not a valid map\n", s);
		return;
	}

	is_vote = !Q_stricmp(gi.argv(0), "votemap");

	if (is_vote || !ent->client->pers.admin)
	{
		if (level.voteset == NO_VOTES)
		{
			int			count=0;
			qboolean	active_only = false;

			for_each_player(dude,i)
			{
				dude->client->resp.vote = 0;
			}
			count = Crash_CountVoteEligible(&active_only);
			if (count > 1 || (active_only && Crash_IsVoteSpectator(ent)))
			{
				strncpy(votemap, s, sizeof(votemap)-1);
				votemap[sizeof(votemap)-1] = 0;
				gi.bprintf(PRINT_CHAT, "%s has requested a map change to %s. Please vote YES or NO\n", ent->client->pers.netname, votemap);
				ent->client->resp.vote = CALLED_VOTE;
				level.voteframe = level.framenum;
				level.voteset= VOTE_ON_MAP;
				return;
			}
		}
		else
		{
			gi.cprintf(ent, PRINT_HIGH, is_vote ? "A vote is already in progress\n" : "You do not have admin and a vote is already in progress\n");
			return;
		}
	}

	Com_sprintf (command, sizeof(command), "gamemap \"%s\"\n", s);
	gi.AddCommandString (command);

	// MH: reset mouse sensitivity
	for_each_player(dude,i)
	{
		killscope(dude);
	}
}

//===================================================================================
//===================================================================================

void Cmd_SetTimeLimit_f (edict_t *ent, char *value)
{
	int		i = atoi (value);

	if (ent->client->pers.admin > NOT_ADMIN )
		if ((i < 1 ) || (i > 60 )) {
			gi.cprintf(ent,PRINT_HIGH,"Please choose a timelimit between 1 and 60\n");
			return;
		} else {
			gi.cvar_set("timelimit",value);
			gi.bprintf(PRINT_HIGH,"The Round Timelimit has been changed to %d.\n",i);
		}

	else
		gi.cprintf(ent,PRINT_HIGH,"You do not have admin\n");
}


void Cmd_SetMapTimeLimit_f (edict_t *ent, char *value)
{
	int		i = atoi (value);

	if (ent->client->pers.admin > NOT_ADMIN )
		if ((i < 1 ) || (i > 60 )) {
			gi.cprintf(ent,PRINT_HIGH,"Please choose a timelimit between 1 and 60\n");
			return;
		} else {
			gi.cvar_set("map_timelimit",value);
			gi.bprintf(PRINT_HIGH,"The Map Timelimit has been changed to %d.\n",i);
		}

	else
		gi.cprintf(ent,PRINT_HIGH,"You do not have admin\n");
}

void Cmd_RestartGame_f (edict_t *ent)
{

	if (ent->client->pers.admin > NOT_ADMIN )
		RestartGame();
	else
		gi.cprintf(ent,PRINT_HIGH,"You do not have admin\n");
}

void Cmd_ResetServer_f (edict_t *ent)
{

	if (ent->client->pers.admin > NOT_ADMIN )
		ResetServer();
	else
		gi.cprintf(ent,PRINT_HIGH,"You do not have admin\n");
}

void Cmd_SetPassword_f (edict_t *ent, char *value)
{
	if (ent->client->pers.admin > NOT_ADMIN ) {
		if (enable_password)
			gi.cvar_set("password",value);
		else
			gi.cprintf(ent,PRINT_HIGH,"The password option is disabled\n");
	} else
		gi.cprintf(ent,PRINT_HIGH,"You do not have admin\n");
}


// MH: command for enabling/disabling antilag
void Cmd_AntiLag_f(edict_t *ent, char *value)
{
	if (!value[0])
	{
		gi.cprintf(ent, PRINT_HIGH, "Usage: antilag <0/1>\n0 = off, 1 = on (if enabled by server)\n");
		return;
	}
	ent->client->pers.noantilag = !atoi(value);
	// put it in a client variable (survives server resets)
	gi.WriteByte(svc_stufftext);
	gi.WriteString(va("set antilag \"%s\"\n", value));
	gi.unicast(ent, true);
}

//===================================================================================
//===================================================================================

void Cmd_Admin_f (edict_t *ent, char *value)
{
	int			i,found;
	edict_t		*player;

	if (!admincode[0] && !ent->client->pers.rconx[0]) { // MH: rconx users can become admin without a code
		gi.cprintf(ent,PRINT_HIGH,"The admin option is disabled\n");
		return;
	}

	if (!Q_stricmp(admincode, value) || ent->client->pers.rconx[0]) // MH: rconx users can become admin without a code
	{
		found = FALSE;

		for (i=0 ; i<maxclients->value ; i++)
		{
			player = g_edicts + 1 + i;
			if (!player->inuse)
				continue;
			if (player->client->pers.admin == ADMIN)
				found = ADMIN;
			else if (player->client->pers.admin == ELECTED)
			{	
				player->client->pers.admin = NOT_ADMIN;
				gi.bprintf(PRINT_HIGH,"%s has been removed from admin\n", player->client->pers.netname);
				found = ELECTED;
			}
		}

		if (found == ADMIN)
		{
			gi.cprintf(ent,PRINT_HIGH,"Someone already has admin\n");
			return;
		}

		ent->client->pers.admin = ADMIN;
		gi.bprintf(PRINT_HIGH,"%s is now admin.\n",ent->client->pers.netname);
		Cmd_CommandList_f(ent);
		// MH: cancel admin vote
		if (level.voteset == VOTE_ON_ADMIN)
			level.voteset = NO_VOTES;
	}
	else
		gi.cprintf(ent,PRINT_HIGH,"** COMMAND FAILED ** Wrong admin code\n");
}

void Cmd_Resign_f (edict_t *ent)
{
	if (ent->client->pers.admin > NOT_ADMIN ) 
	{
		ent->client->pers.admin = NOT_ADMIN;
//		admin_name[0] = 0;
		gi.cprintf(ent,PRINT_HIGH,"You are no longer admin.\n");

	}
}

//===================================================================================
//===================================================================================

void checkkick(edict_t *ent,char *cmd, char *action)
{
	int a;
	char *name;
	if (gi.argc()!=3) {
		gi.cprintf(ent,PRINT_HIGH,"Usage: %s <userid>\n",cmd);
		return;
	}
	name=gi.argv(2);
	a=atoi(name);
	if (!strcmp(name,"0") || (a>0 && a<maxclients->value)) {
		a++;
		if (g_edicts[a].inuse && g_edicts[a].client)
			gi.bprintf(PRINT_HIGH,"%s is being %s by %s\n",g_edicts[a].client->pers.netname,action,ent->client->pers.netname);
		else
			gi.cprintf(ent,PRINT_HIGH,"Client %s is not active\n",name);
	} else {
		for (a=1;a<=maxclients->value;a++)
			if (g_edicts[a].inuse && g_edicts[a].client
				&& !Q_strcasecmp(g_edicts[a].client->pers.netname,name)) break;
		if (a>maxclients->value)
			gi.cprintf(ent,PRINT_HIGH,"Userid %s is not on the server\n",name);
		else
			gi.bprintf(PRINT_HIGH,"%s is being %s by %s\n",g_edicts[a].client->pers.netname,action,ent->client->pers.netname);
	}
}

void dumpuser(edict_t *ent, edict_t *target)
{
	char *info=target->client->pers.userinfo,*s,buf[64];

	gi.cprintf(ent,PRINT_HIGH,"userinfo\n--------\n");
	while (*info) {
		if (*info=='\\') info++;
		s=info;
		while (*s && *s!='\\') s++;
		if (!*s) return;
		memcpy(buf,info,(int)s-(int)info);
		buf[(int)s-(int)info]=0;
		info=++s;
		gi.cprintf(ent,PRINT_HIGH,"%-20s",buf);
		while (*s && *s!='\\') s++;
		memcpy(buf,info,(int)s-(int)info);
		buf[(int)s-(int)info]=0;
		info=++s;
		gi.cprintf(ent,PRINT_HIGH,"%s\n",buf);
	}

	gi.cprintf(ent,PRINT_HIGH,"%s\n",s);

}

void Cmd_Rcon_f (edict_t *ent)
{
	char *cmd,cmdline[256];
	int a;

	if (!num_rconx_pass) {
		gi.cprintf(ent,PRINT_HIGH,"The rconx options are disabled\n");
		return;
	}

	if (!ent->client->pers.rconx[0]) {
		gi.cprintf(ent,PRINT_HIGH,"You must login with \"rconx_login\" before using \"rconx\"\n");
		return;
	}

	if (gi.argc()<2) return;
	cmd=gi.argv(1);
	if (!Q_strncasecmp(cmd,"rcon",4)) return;

	strcpy(cmdline,cmd);
	for (a=2;a<gi.argc();a++) {
		strcat(cmdline," \"");
		strcat(cmdline,gi.argv(a));
		strcat(cmdline,"\"");
	}
	gi.dprintf("rconx (%s:%s) %s\n",ent->client->pers.netname,ent->client->pers.rconx,cmdline);

	if (!Q_stricmp(cmd,"status")) {
		gi.cprintf(ent,PRINT_HIGH,"map              : %s\n",level.mapname);
		// MH: added "lastmsg" field and "CNCT" for connecting players
		gi.cprintf(ent, PRINT_HIGH, "num score ping name            lastmsg address               version\n"
			"--- ----- ---- --------------- ------- --------------------- -----------\n");
		for (a=1; a<=maxclients->value; a++)
		{
			gclient_t *c = g_edicts[a].client;
			if (c && (g_edicts[a].inuse || (c->pers.connected && (kpded2 || curtime-c->pers.lastpacket < 120000))))
			{
				char buf[16], ver[24];
				sprintf(buf, g_edicts[a].inuse ? "%d" : "CNCT", c->ping);
				FormatPlayerVersion(&g_edicts[a], ver, sizeof(ver));
				gi.cprintf(ent, PRINT_HIGH, "%3d %5d %4s %-15s %7d %-21s %s\n",
					a-1, c->resp.score, buf, c->pers.netname, curtime-c->pers.lastpacket, c->pers.ip, ver);
			}
		}
		return;
	} else if (!Q_stricmp(cmd,"serverinfo")) {
		cvar_t *v=dm_realmode;
		gi.cprintf(ent,PRINT_HIGH,"Server info settings:\n");
		gi.cprintf(ent,PRINT_HIGH,"mapname              %s\n",level.mapname);
		while (v) {
			if (v->flags&CVAR_SERVERINFO)
				gi.cprintf(ent,PRINT_HIGH,"%-21s%s\n",v->name,v->string);
			v=v->next;
		}
		return;
	} else if (!Q_stricmp(cmd,"dumpuser")) {
		char *name;
		if (gi.argc()!=3) {
			gi.cprintf(ent,PRINT_HIGH,"Usage: %s <userid>\n",cmd);
			return;
		}
		name=gi.argv(2);
		a=atoi(name);
		if (!strcmp(name,"0") || (a>0 && a<maxclients->value)) {
			a++;
			if (g_edicts[a].inuse && g_edicts[a].client)
				dumpuser(ent,g_edicts+a);
			else
				gi.cprintf(ent,PRINT_HIGH,"Client %s is not active\n",name);
		} else {
			for (a=1;a<=maxclients->value;a++)
				if (g_edicts[a].inuse && g_edicts[a].client
					&& !Q_strcasecmp(g_edicts[a].client->pers.netname,name)) break;
			if (a>maxclients->value)
				gi.cprintf(ent,PRINT_HIGH,"Userid %s is not on the server\n",name);
			else
				dumpuser(ent,g_edicts+a);
		}
		return;
	}
	else if (!Q_stricmp(cmd,"kick")) checkkick(ent,cmd,"kicked");
	else if (!Q_stricmp(cmd,"kickban")) checkkick(ent,cmd,"kicked & banned");
	else if (gi.argc()==2) {
		char *val=gi.cvar(cmd,"",0)->string;
		if (val[0]) {
			gi.cprintf(ent,PRINT_HIGH,"\"%s\" is \"%s\"\n",cmd,val);
			return;
		}
	}

	gi.AddCommandString(cmdline);
}

void Cmd_Rcon_login_f (edict_t *ent, char *pass)
{
	int a;
	time_t t;

	if (!num_rconx_pass) {
		gi.cprintf(ent,PRINT_HIGH,"The rconx options are disabled\n");
		return;
	}

	pass[31]=0;
	for (a=0;a<num_rconx_pass;a++)
		if (!Q_stricmp(pass,rconx_pass[a].value)) break;
	if (a==num_rconx_pass) {
		ent->client->pers.rconx[0]=0;
		gi.cprintf(ent,PRINT_HIGH,"Invalid rconx login\n");
		return;
	}
	strcpy(ent->client->pers.rconx,pass);
	time(&t);
	gi.dprintf("rconx_login (%s:%s) ip: %s time: %s",ent->client->pers.netname,ent->client->pers.rconx,ent->client->pers.ip,ctime(&t));
	gi.cprintf(ent,PRINT_HIGH,"Successfully logged in\n");
}

// MH: new MOTD command
void Cmd_MOTD_f (edict_t *ent)
{
	if (ent->client->showscores == SCORE_MOTD)
		return;

	ent->client->showscores = SCORE_MOTD;
	ent->client->resp.scoreboard_frame = 0; // MH: trigger scoreboard update instead of calling DeathmatchScoreboard
}

/*
=================
ClientCommand
=================
*/

void ClientCommand (edict_t *ent)
{
	char	*cmd;
	client_persistant_t *pers;
	int		ver_ok;

	if (!ent->client)
		return;		// not fully in game yet

	if (!ent->inuse)
		return;

	pers=&(ent->client->pers);
	cmd = gi.argv(0);

	// MH: cvar checks (0.6d), args = $m_pitch $gl_clear $gl_polyblend
	if (!strcmp(cmd, cmd_check)) {
		if (gi.argc() != 4)
		{
			KICKENT(ent, "%s is being kicked for invalid info.\n");
			return;
		}
		if (0.022f - fabs(atof(gi.argv(1))) > 0.0001f)
		{
			KICKENT(ent, "%s is being kicked for using a mouse cheat!\n");
			return;
		}
		if (atof(gi.argv(2)) != 0)
		{
			KICKENT(ent, "%s is being kicked for using a see-thru cheat!\n");
			return;
		}
		if (atof(gi.argv(3)) == 0)
		{
			KICKENT(ent, "%s is being kicked for using a flame hack!\n");
			return;
		}
		return;
	}

// snap - get crosshair info
	if (!strcmp(cmd,crosshair_check)) {
		cmd=gi.argv(1);
		if (cmd){   // got client info
			ent->crosshair = atoi(cmd);
//			gi.dprintf ("DEBUG: crosshair info from client: %s is: %i\n", ent->client->pers.netname, ent->crosshair);
		}
//		else
//			gi.dprintf ("DEBUG: error: cannot get crosshair info from client: %s\n", ent->client->pers.netname);
		
		return;
	}
// snap - get mouse sens. from client
	if (!strcmp(cmd,sens_check)) {
		cmd=gi.argv(1);
		if (cmd){   // got client info
			ent->sens = atof(cmd);
//			gi.dprintf ("DEBUG: sens info from client: %s is: %f\n", ent->client->pers.netname, ent->sens);
		}
//		else
//			gi.dprintf ("DEBUG: error: cannot get sens info from client: %s\n", ent->client->pers.netname);
		
		return;
	}
// snap - get version info from client
	if (!strcmp(cmd,ver_check)) {

		ver_ok = FALSE;

		cmd=gi.argv(1);
		// MH: exec pak.cfg if autoexec.cfg isn't being used
		if (!cmd[0] && !ent->client->pers.pakversion)
		{
			gi.WriteByte(13);
			gi.WriteString("exec pak.cfg\n");
			gi.unicast(ent, true);
			check_version(ent);
			ent->client->pers.pakversion = -1;
			gi.WriteByte(13);
			gi.WriteString("set cv \"\""); // unset "cv" to exec pak.cfg again upon reconnect
			gi.unicast(ent, true);
			return;
		}
		ent->client->pers.pakversion = atoi(cmd);
		// Accept Crash 0.6 (cv=6) and newer clients
		if (ent->client->pers.pakversion >= CRASH_CLIENT_VERSION)
			ver_ok = TRUE;
//		gi.dprintf ("DEBUG: version info from client: %s is: %i\n", ent->client->pers.netname, ent->version);

		if(ver_ok == FALSE){
			char buf[128];
		
			// MH: separate message for missing client files
			if (!ent->client->pers.pakversion)
			{
				sprintf(buf,"error \"You must have the CRASH client files to play. Download at www.kingpin.info\"\n");
				gi.WriteByte(13);
				gi.WriteString(buf);
				gi.unicast(ent, true);

				KICKENT(ent,"%s is being kicked for not having client-side files.\n");
			}
			else
			{
				sprintf(buf,"error \"CRASH has been updated! You must have the current client files to play. Download at www.kingpin.info\"\n"); // MH: updated URL
				gi.WriteByte(13);
				gi.WriteString(buf);
				gi.unicast(ent, true);

				KICKENT(ent,"%s is being kicked for having old client-side files.\n");
			}
		}	
		
		return;
	}
// end snap


	if (Q_stricmp (cmd, "rconx_login") == 0) {
		Cmd_Rcon_login_f (ent,gi.argv(1));
		return;
	}
	if (Q_stricmp (cmd, "rconx") == 0) {
		Cmd_Rcon_f (ent);
		return;
	}

	if (Q_stricmp (cmd, "players") == 0)
	{
		Cmd_Players_f (ent);
		return;
	}
	if (Q_stricmp (cmd, "say") == 0)
	{
		Cmd_Say_f (ent, false, false);
		return;
	}

	if (Q_stricmp (cmd, "say_team") == 0)
	{
		Cmd_Say_f (ent, true, false);
		return;
	}

	if (Q_stricmp (cmd, "score") == 0)
	{
		Cmd_Score_f (ent);
		return;
	}

	if (Q_stricmp (cmd, "help") == 0)
	{
		Cmd_Help_f (ent, 0);
		return;
	}
	else if (Q_stricmp (cmd, "invnext") == 0)
	{
		SelectNextItem (ent, -1);
		return;
	}
	else if (Q_stricmp (cmd, "invprev") == 0)
	{
		SelectPrevItem (ent, -1);
		return;
	}


	// MH: allow commands during intermission
/*	if (level.intermissiontime)
		return;*/

	// RAFAEL
	if (level.cut_scene_time)
		return;

	// snap- pawn stuff not used
/*	else if (level.pawn_time)
	{
	
		if (Q_stricmp (cmd, "invuse") == 0)
			PawnBuy (ent);

		else if (Q_stricmp (cmd, "leftarrow") == 0)
			PawnLeft (ent);
		else if (Q_stricmp (cmd, "rightarrow") == 0)
			PawnRight (ent);
		// JOSEPH 6-FEB-99
		else if (Q_stricmp (cmd, "uparrow") == 0)
			PawnPrev (ent);
		else if (Q_stricmp (cmd, "downarrow") == 0)
			PawnNext (ent);		
		// END JOSEPH
		else if (Q_stricmp (cmd, "key1") == 0)
			PawnAgree (ent);
		else if (Q_stricmp (cmd, "key3") == 0)
			PawnDisagree (ent);
		else if (Q_stricmp (cmd, "inven") == 0)
			Cmd_Inven_f (ent);
		// not sure if we are going to have a sell key
		// else if (Q_stricmp (cmd, "invnextw") == 0)
		//	PawnSell (ent);
		return;
	}
*/
	// JOSEPH 6-FEB-99
	if (Q_stricmp (cmd, "leftarrow") == 0)
		;
	else if (Q_stricmp (cmd, "rightarrow") == 0)
		;
	else if (Q_stricmp (cmd, "uparrow") == 0)
		;
	else if (Q_stricmp (cmd, "downarrow") == 0)
		;		
	else if (Q_stricmp (cmd, "use") == 0)
		Cmd_Use_f (ent);
	// END JOSEPH
	else if ((Q_stricmp (cmd, "drop") == 0) && (Q_stricmp (gi.argv (1), "cash") == 0))
		Cmd_DropCash_f (ent);

	// snap, added dropbomb command
	else if ((Q_stricmp (cmd, "drop") == 0) && (Q_stricmp (gi.argv (1), "bomb") == 0))
		Cmd_DropBomb_f (ent);

	// leave this the last 'drop' as we have done argv checking above!
	else if (Q_stricmp (cmd, "drop") == 0)
		Cmd_Drop_f (ent);



	// snap, disabled these commands, not needed. just possible cheat exploits
/*	else if (Q_stricmp (cmd, "give") == 0)
		Cmd_Give_f (ent);
	else if (Q_stricmp (cmd, "immortal") == 0)
		Cmd_God_f (ent);
	else if (Q_stricmp (cmd, "notarget") == 0)
		Cmd_Notarget_f (ent);
	else if (Q_stricmp (cmd, "noclip") == 0)
		Cmd_Noclip_f (ent);*/

	else if (Q_stricmp (cmd, "inven") == 0)
		Cmd_Inven_f (ent);
	
	else if (Q_stricmp (cmd, "invnextw") == 0)
		SelectNextItem (ent, IT_WEAPON);
	else if (Q_stricmp (cmd, "invprevw") == 0)
		SelectPrevItem (ent, IT_WEAPON);
	else if (Q_stricmp (cmd, "invnextp") == 0)
		SelectNextItem (ent, IT_POWERUP);
	else if (Q_stricmp (cmd, "invprevp") == 0)
		SelectPrevItem (ent, IT_POWERUP);
	else if (Q_stricmp (cmd, "invuse") == 0)
		Cmd_InvUse_f (ent);
	else if (Q_stricmp (cmd, "invdrop") == 0)
		Cmd_InvDrop_f (ent);
	else if (Q_stricmp (cmd, "weapprev") == 0)
		Cmd_WeapPrev_f (ent);
	else if (Q_stricmp (cmd, "weapnext") == 0)
		Cmd_WeapNext_f (ent);
	// JOSEPH 29-DEC-98
	else if (Q_stricmp (cmd, "+activate") == 0)
	{
		if (ent->playing_ingame && !ent->deadflag && ent->health > 0 && !ent->client->kpx_seen_btn_activate)
			ent->client->kpx_activate_held = true;
		Cmd_Activate_f (ent);
	}
	else if (Q_stricmp (cmd, "-activate") == 0)
	{
		ent->client->kpx_activate_held = false;
		return;
	}
	else if (Q_stricmp (cmd, "holster") == 0)
		Cmd_Holster_f (ent);
	else if (Q_stricmp (cmd, "hud") == 0)
		Cmd_Hud_f (ent);
	// END JOSEPH
	
	// RAFAEL
	else if (Q_stricmp (cmd, "flashlight") == 0)
		Cmd_Flashlight_f (ent);
	// RAFAEL 01-11-99
	else if (Q_stricmp (cmd, "reload") == 0)
		Cmd_Reload_f (ent);
	// END 01-11-99	
	else if (Q_stricmp (cmd, "weaplast") == 0)
		Cmd_WeapLast_f (ent);

// snap, kill is disabled. no suiciding
/*
	else if (Q_stricmp (cmd, "kill") == 0)
		Cmd_Kill_f (ent);*/

	else if (Q_stricmp (cmd, "putaway") == 0)
		Cmd_PutAway_f (ent);
//	else if (Q_stricmp (cmd, "wave") == 0)
//		Cmd_Wave_f (ent);
// BEGIN:	Xatrix/Ridah/Navigator/23-mar-1998
// snap - disabled these cmds
/*
	else if (Q_stricmp (cmd, "nav_debug_dest") == 0)
		Cmd_NavDebugDest_f (ent);
	else if (Q_stricmp (cmd, "nav_debug_showpath") == 0)
		Cmd_NavDebugShowPath_f (ent);
	else if (Q_stricmp (cmd, "nav_showpath") == 0)
		Cmd_NavDebugShowPath_f (ent);
	else if (Q_stricmp (cmd, "nav_save") == 0)
		NAV_WriteActiveNodes ( ent->active_node_data, level.mapname );
	else if (Q_stricmp (cmd, "nav_clear") == 0)
		Cmd_NavClear_f ( ent );
	else if (Q_stricmp (cmd, "nav_rebuild") == 0)
		NAV_RebuildRoutes( level.node_data );
*/
// END:		Xatrix/Ridah/Navigator/23-mar-1998

// snap, spawn is disabled, possible exploit
/*	else if (Q_stricmp (cmd, "spawn") == 0)
		Cmd_Spawn_f (ent);*/

	// Ridah, new 3 key command system
	else if (strstr (cmd, "key") == cmd || Q_stricmp (cmd, "curse") == 0)
		Cmd_Key_f (ent);

	// Ridah, Chasecam
	else if (Q_stricmp (cmd, "togglecam") == 0)
		Cmd_ToggleCam_f (ent);
// snap - disabled these cmds
/*
	// Ridah, Lightpaint
	else if (Q_stricmp (cmd, "burn_save") == 0)
		Cmd_BurnSave_f (ent);
*/
	// Ridah, Vehicles
/*	else if (Q_stricmp (cmd, "gear_up") == 0)
		Cmd_GearUp_f (ent);
	else if (Q_stricmp (cmd, "gear_down") == 0)
		Cmd_GearDown_f (ent);
*/
//	else if (Q_stricmp (cmd, "gettexture") == 0)
//		Cmd_GetTexture_f (ent);

	// JOSEPH 23-MAR-99

// snap, disabled these commands
/*
	else if (Q_stricmp (cmd, "hideprops") == 0)
		Cmd_SetProps_f (0);
	else if (Q_stricmp (cmd, "showprops") == 0)
		Cmd_SetProps_f (1);
	else if (Q_stricmp (cmd, "extracrispy") == 0)
		Cmd_FryAll_f (ent);*/

	// END JOSEPH

//	else if (Q_stricmp (cmd, "gibtest") == 0)
//		Cmd_GibTest_f (ent);

	// Teamplay commands
	else if ((Q_stricmp (cmd, "join") == 0) || (Q_stricmp (cmd, "team") == 0))
		Cmd_Join_f (ent, gi.argv (1));
	else if ((Q_stricmp (cmd, "spec") == 0) || (Q_stricmp (cmd, "spectator") == 0))
		Cmd_Spec_f (ent);

	// voting system
/*	else if (Q_stricmp (cmd, "vote") == 0)
		Cmd_Vote_f (ent);
	else if ((Q_stricmp (cmd, "yes") == 0) || (Q_stricmp (cmd, "no") == 0))
		Cmd_Response_f (ent);*/
		
// snap - not used
/*
#if 0	// turn this off once we have the tables (not used by actual game code)
	// Ridah, new anorm calculations
	else if (Q_stricmp (cmd, "calc_anorms") == 0)
		Cmd_Anorms_f ();
	else if (Q_stricmp (cmd, "calc_adots") == 0)
		Cmd_Adots_f ();
	// done.
#endif
*/
// Papa 10.6.99 Tourney Commands
// snap - changed this

	// admin commands...
	else if (Q_stricmp (cmd, "resetserver") == 0)
		Cmd_ResetServer_f (ent);
	else if (Q_stricmp (cmd, "setroundtime") == 0)
		Cmd_SetTimeLimit_f (ent, gi.argv (1));
	else if (Q_stricmp (cmd, "setmaptime") == 0)
		Cmd_SetMapTimeLimit_f (ent, gi.argv (1));
	else if (Q_stricmp (cmd, "restartgame") == 0)
		Cmd_RestartGame_f (ent);
	else if (Q_stricmp (cmd, "changemap") == 0 || Q_stricmp (cmd, "votemap") == 0) // MH: added votemap
		Cmd_ChangeMap_f (ent);
	else if (Q_stricmp (cmd, "maplist") == 0)
		Cmd_MapList_f (ent);
	else if (Q_stricmp (cmd, "commands") == 0)
		Cmd_CommandList_f (ent);
	else if (Q_stricmp (cmd, "settings") == 0)
		Cmd_PrintSettings_f (ent);
	else if (Q_stricmp (cmd, "setpassword") == 0) 
		Cmd_SetPassword_f (ent, gi.argv (1));
	else if (Q_stricmp (cmd, "removepassword") == 0) 
		Cmd_SetPassword_f (ent, "");

	// admin stuff
	else if (Q_stricmp (cmd, "admin") == 0)
		Cmd_Admin_f (ent, gi.argv(1));
	else if (Q_stricmp (cmd, "resign") == 0)
		Cmd_Resign_f (ent);
	else if (Q_stricmp (cmd, "yes") == 0)
		Cmd_Yes_f (ent);
	else if (Q_stricmp (cmd, "no") == 0)
		Cmd_No_f (ent);
	else if (Q_stricmp (cmd, "vote") == 0)
		Cmd_Vote_f (ent, gi.argv(1));
	else if (Q_stricmp (cmd, "elect") == 0)
		Cmd_Elect_f (ent);
	// misc
/*	else if (Q_stricmp (cmd, "changefov") == 0) // MH: removed (using normal "fov" setting instead)
		Cmd_fov_f (ent);*/
/*	else if (Q_stricmp (cmd, "timeleft") == 0) // MH: shown in HUD now
		Cmd_timeleft_f(ent);*/
	else if (Q_stricmp (cmd, "mapinfo") == 0)
		Cmd_mapinfo_f(ent);
	// snap, radio commands
    else if (Q_stricmp (cmd, "radiomenu") == 0)
	    Cmd_radiomenu_f (ent);
	// scope
	else if (Q_stricmp (cmd, "scope") == 0)
		Cmd_usescope_f (ent);
	// KPX quick grenade/molotov throw
	else if (Q_stricmp (cmd, "quicknade") == 0 || Q_stricmp (cmd, "+quicknade") == 0 || Q_stricmp (cmd, "throwgrenade") == 0)
		Cmd_QuickNade_f (ent);
	else if (Q_stricmp (cmd, "-quicknade") == 0)
		return;
	// KPX Crash kick button (+kick / legkick / doorkick / meleekick)
	else if (Q_stricmp (cmd, "+kick") == 0 || Q_stricmp (cmd, "legkick") == 0
		|| Q_stricmp (cmd, "doorkick") == 0 || Q_stricmp (cmd, "meleekick") == 0)
		Cmd_CrashKick_f (ent);
	else if (Q_stricmp (cmd, "-kick") == 0)
		return;
	// Radio
	else if (Q_stricmp (cmd, "radio") == 0)
			RadioToggle_f(ent);
	else if (Q_stricmp (cmd, "radio_clear") == 0)  
			Radio_f(ent, "clear");
	else if (Q_stricmp (cmd, "radio_cover") == 0) 
			Radio_f(ent, "cover");
	else if (Q_stricmp (cmd, "radio_follow") == 0)  
			Radio_f(ent, "follow");
	else if (Q_stricmp (cmd, "radio_hold") == 0)  
			Radio_f(ent, "hold");
	else if (Q_stricmp (cmd, "radio_icenemy") == 0)  
			Radio_f(ent, "icenemy");
	else if (Q_stricmp (cmd, "radio_letsgo") == 0)  
			Radio_f(ent, "letsgo");
	else if (Q_stricmp (cmd, "radio_no") == 0)  
			Radio_f(ent, "no");
	else if (Q_stricmp (cmd, "radio_stay") == 0)  
			Radio_f(ent, "stay");
	else if (Q_stricmp (cmd, "radio_kill") == 0) 
			Radio_f(ent, "kill");
	else if (Q_stricmp (cmd, "radio_yes") == 0)  
			Radio_f(ent, "yes");

	else if (Q_stricmp (cmd, "motd") == 0) // MH: new MOTD command
		Cmd_MOTD_f(ent);
	else if (Q_stricmp (cmd, "antilag") == 0) // MH: command for enabling/disabling antilag
		Cmd_AntiLag_f(ent, gi.argv(1));
	else if (Q_stricmp (cmd, "menu") == 0 || Q_stricmp (cmd, "botmenu") == 0 || Q_stricmp (cmd, "jb_menu") == 0)
	{
		if (gi.argc() >= 2)
		{
			char *arg = gi.argv(1);
			if (!Q_stricmp(arg, "close") || !Q_stricmp(arg, "off"))
				JB_MenuClose(ent);
			else
			{
				if (ent->client->showscores != SCORE_JB_MENU)
				{
					JB_MenuOpen(ent);
					if (ent->client->showscores != SCORE_JB_MENU)
						return;
				}
				JB_MenuUseNumber(ent, atoi(arg));
			}
		}
		else if (ent->client->showscores == SCORE_JB_MENU)
			JB_MenuClose(ent);
		else
			JB_MenuOpen(ent);
	}
	else if (JB_ClientCommand(ent, cmd))
		return;

	else	// anything that doesn't match a command will be a chat
	    Cmd_Say_f (ent, false, true);

}
