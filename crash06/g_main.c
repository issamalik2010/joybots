
#include "g_local.h"
#include "bot/jb_bot.h"
//#include "stdlog.h"	//	Standard Logging
//#include "gslog.h"	//	Standard Logging

#include "voice_bitch.h"
#include "voice_punk.h"

game_locals_t	game;
level_locals_t	level;
game_import_t	gi;
game_export_ex_t globals_ex;
spawn_temp_t	st;

qboolean		kpx_active = false;
kpx_game_limits_t kpx_limits;
void			(*kpx_PmoveEx) (pmove_t *pmove, int origin32[3], int velocity32[3]) = NULL;

int	sm_meat_index;
int	snd_fry;


int meansOfDeath;

edict_t		*g_edicts;

cast_memory_t	*g_cast_memory;
cast_group_t	*g_cast_groups;

int		num_object_bounds=0;
object_bounds_t	*g_objbnds[KPX_DEFAULT_MAX_OBJECT_BOUNDS];

cvar_t	*deathmatch;

// RAFAEL
// cvar_t	*marines;

cvar_t	*coop;
cvar_t	*dmflags;
cvar_t	*skill;
cvar_t	*fraglimit;
cvar_t	*timelimit;
cvar_t	*cashlimit;
cvar_t	*password;
cvar_t	*maxclients;
cvar_t	*maxentities;
cvar_t	*g_select_empty;
cvar_t	*dedicated;

cvar_t	*maxrate;

cvar_t	*filterban;

cvar_t	*sv_maxvelocity;
cvar_t	*sv_gravity;

cvar_t	*sv_rollspeed;
cvar_t	*sv_rollangle;
cvar_t	*gun_x;
cvar_t	*gun_y;
cvar_t	*gun_z;

cvar_t	*run_pitch;
cvar_t	*run_roll;
cvar_t	*bob_up;
cvar_t	*bob_pitch;
cvar_t	*bob_roll;

cvar_t	*sv_cheats;

cvar_t	*flood_msgs;
cvar_t	*flood_persecond;
cvar_t	*flood_waitdelay;

cvar_t  *idle_client; // MH: idle timeout

// Ridah, new cvar's
cvar_t	*developer;
cvar_t	*ai_debug_memory;

cvar_t	*g_vehicle_test;

cvar_t	*dm_locational_damage;

cvar_t	*showlights;

cvar_t	*r_directional_lighting;

cvar_t	*cl_captions;

cvar_t	*sv_runscale;	// 2.0 = double speed, 0.0 = zero movement

cvar_t	*burn_enabled;
cvar_t	*burn_size;
cvar_t	*burn_intensity;
cvar_t	*burn_r;
cvar_t	*burn_g;
cvar_t	*burn_b;

cvar_t	*timescale;

cvar_t	*teamplay;
cvar_t	*g_cashspawndelay;

cvar_t	*cl_parental_lock;
cvar_t	*cl_parental_override;

cvar_t	*dm_realmode;

cvar_t	*g_mapcycle_file;
// Ridah, done.

cvar_t	*antilag; // MH: antilag option

int		starttime; // MH: server start time

qboolean	kpded2; // MH: the server is kpded2

// snap
cvar_t	*map_timelimit;

// KPX Crash feature cvars
cvar_t	*crash_quick_nade;
cvar_t	*crash_fast_equip;
cvar_t	*crash_nade_sync;
cvar_t	*crash_sniper_hs;
cvar_t	*crash_extra_models;
cvar_t	*g_weapon_cancel;
cvar_t	*sv_reload_cancel;
cvar_t	*crash_fix_corpses;
cvar_t	*dm_ragdoll_corpses;
cvar_t	*crash_easy_bomb;
cvar_t	*crash_bomb_retract;
cvar_t	*crash_team_outline;
cvar_t	*crash_radar_teammates;
cvar_t	*sv_killer_health;
cvar_t	*sv_killer_armor;
cvar_t	*bm_team_softcoll;
cvar_t	*bm_team_grenades;
cvar_t	*sv_stealth_doors;
cvar_t	*sv_pull_doors;
cvar_t	*sv_auto_balance;
cvar_t	*crash_kick;
cvar_t	*crash_pointblank_2x;
cvar_t	*crash_melee_50;
cvar_t	*crash_backstab;
cvar_t	*jb_crash_bot_vip;
cvar_t	*jb_crash_bot_bomb;
cvar_t	*crash_weap_order;
cvar_t	*crash_round_hold;
cvar_t	*sv_no_weapon_rng;

void SpawnEntities (char *mapname, char *entities, char *spawnpoint);
void ClientThink (edict_t *ent, usercmd_t *cmd);
qboolean ClientConnect (edict_t *ent, char *userinfo);
void ClientUserinfoChanged (edict_t *ent, char *userinfo);
void ClientDisconnect (edict_t *ent);
void ClientBegin (edict_t *ent);
void ClientCommand (edict_t *ent);
void RunEntity (edict_t *ent);
void WriteGame (char *filename, qboolean autosave);
void ReadGame (char *filename);
void WriteLevel (char *filename);
void ReadLevel (char *filename);
void InitGame (void);
void G_RunFrame (void);

// JOSEPH 23-OCT-98
void Killed (edict_t *targ, edict_t *inflictor, edict_t *attacker, int damage, vec3_t point, int mdx_part, int mdx_subobject);

//===================================================================

int gameinc=0;

void ShutdownGame (void)
{
	int			i;
	edict_t		*ent;
	char buf[1024];

	buf[0]=0;
	for (i=0 ; i<maxclients->value ; i++) {
		ent = g_edicts + 1 + i;
		if (!ent->inuse) continue;
		if (ent->client->pers.rconx[0])
			Info_SetValueForKey(buf,ent->client->pers.ip,ent->client->pers.rconx);
	}
	gi.cvar_set("rconx",buf);

	JB_ShutdownGame ();

	if (keep_admin_status) {
		for (i=0 ; i<maxclients->value ; i++) {
			ent = g_edicts + 1 + i;
			if (!ent->inuse) continue;
			if (ent->client->pers.admin>NOT_ADMIN) {
				gi.cvar_set("modadmin",va("%d %s", ent->client->pers.admin, ent->client->pers.ip)); // MH: retain admin type
				break;
			}
		}
		if (i==maxclients->value)
			gi.cvar_set("modadmin","");
	}

	gi.dprintf ("==== ShutdownGame ====\n");

//	sl_GameEnd( &gi, level );	// Standard Logging

// BEGIN:	Xatrix/Ridah/Navigator/21-mar-1998
	NAV_PurgeActiveNodes (level.node_data);	
// END:		Xatrix/Ridah/Navigator/21-mar-1998

	gi.FreeTags (TAG_LEVEL);
	gi.FreeTags (TAG_GAME);

	gi.ClearObjectBoundsCached();	// make sure we wipe the cached list
}

int *GetNumObjectBounds (void)
{
	return &num_object_bounds;
}

void *GetObjectBoundsPointer (void)
{
	return (void *)(&g_objbnds);
}

int GetNumJuniors (void)
{
	return level.num_light_sources;
}

static void KPX_InitStockLimits (void)
{
	kpx_limits.max_edicts = MAX_EDICTS;
	kpx_limits.max_models = MAX_MODELS;
	kpx_limits.max_sounds = MAX_SOUNDS;
	kpx_limits.max_images = MAX_IMAGES;
	kpx_limits.max_lightflares = MAX_LIGHTFLARES;
	kpx_limits.max_juniors = MAX_JUNIOR_STRINGS;
	kpx_limits.max_clients = MAX_CLIENTS;
	kpx_limits.max_object_bounds = MAX_OBJECT_BOUNDS;
	kpx_limits.coord_bits = 16;
	kpx_limits.cs_models = CS_MODELS;
	kpx_limits.cs_sounds = CS_SOUNDS;
	kpx_limits.cs_images = CS_IMAGES;
	kpx_limits.cs_modelskins = CS_MODELSKINS;
	kpx_limits.cs_lights = CS_LIGHTS;
	kpx_limits.cs_items = CS_ITEMS;
	kpx_limits.cs_playerskins = CS_PLAYERSKINS;
	kpx_limits.cs_lightflares = CS_LIGHTFLARES;
	kpx_limits.cs_juniors = CS_JUNIORS;
	kpx_limits.cs_general = CS_GENERAL;
	kpx_limits.max_configstrings = MAX_CONFIGSTRINGS;
}

/* Safe wrappers around client-targeted engine prints/unicasts so fake-client bots
 * never trigger kpded2 GAME ERROR logs or crash stock/KPX kingpin.exe. */
static void (*jb_orig_cprintf) (edict_t *ent, int printlevel, char *fmt, ...);
static void (*jb_orig_centerprintf) (edict_t *ent, char *fmt, ...);
static void (*jb_orig_unicast) (edict_t *ent, qboolean reliable);

static void jb_safe_cprintf (edict_t *ent, int printlevel, char *fmt, ...)
{
	va_list argptr;
	char text[2048];

	if (ent && JB_IsBot(ent))
		return;
	if (!jb_orig_cprintf)
		return;

	va_start (argptr, fmt);
#ifdef _WIN32
	_vsnprintf (text, sizeof(text) - 1, fmt, argptr);
#else
	vsnprintf (text, sizeof(text) - 1, fmt, argptr);
#endif
	va_end (argptr);
	text[sizeof(text) - 1] = '\0';
	jb_orig_cprintf (ent, printlevel, "%s", text);
}

static void jb_safe_centerprintf (edict_t *ent, char *fmt, ...)
{
	va_list argptr;
	char text[2048];

	if (!ent || JB_IsBot(ent))
		return;
	if (!jb_orig_centerprintf)
		return;

	va_start (argptr, fmt);
#ifdef _WIN32
	_vsnprintf (text, sizeof(text) - 1, fmt, argptr);
#else
	vsnprintf (text, sizeof(text) - 1, fmt, argptr);
#endif
	va_end (argptr);
	text[sizeof(text) - 1] = '\0';
	jb_orig_centerprintf (ent, "%s", text);
}

static void jb_safe_unicast (edict_t *ent, qboolean reliable)
{
	if (ent && JB_IsBot(ent))
		return;
	if (jb_orig_unicast)
		jb_orig_unicast (ent, reliable);
}

/*
=================
GetGameAPI

Returns a pointer to the structure with all entry points
and global variables
=================
*/
game_export_t *GetGameAPI (game_import_t *import)
{
	gi = *import;

	jb_orig_cprintf = gi.cprintf;
	jb_orig_centerprintf = gi.centerprintf;
	jb_orig_unicast = gi.unicast;
	gi.cprintf = jb_safe_cprintf;
	gi.centerprintf = jb_safe_centerprintf;
	gi.unicast = jb_safe_unicast;

	KPX_InitStockLimits ();
	kpx_active = false;
	kpx_PmoveEx = NULL;

	globals.apiversion = GAME_API_VERSION;
	globals.Init = InitGame;
	globals.Shutdown = ShutdownGame;
	globals.SpawnEntities = SpawnEntities;

	globals.WriteGame = WriteGame;
	globals.ReadGame = ReadGame;
	globals.WriteLevel = WriteLevel;
	globals.ReadLevel = ReadLevel;

	globals.ClientThink = ClientThink;
	globals.ClientConnect = ClientConnect;
	globals.ClientUserinfoChanged = ClientUserinfoChanged;
	globals.ClientDisconnect = ClientDisconnect;
	globals.ClientBegin = ClientBegin;
	globals.ClientCommand = ClientCommand;

	globals.RunFrame = G_RunFrame;

	globals.ServerCommand = ServerCommand;

	globals.edict_size = sizeof(edict_t);

	globals.GetNumObjectBounds = GetNumObjectBounds;
	globals.GetObjectBoundsPointer = GetObjectBoundsPointer;

	globals.GetNumJuniors = GetNumJuniors;

	// MH: check if the server is kpded2
	kpded2 = !strncmp(gi.cvar("version", "", 0)->string, "kpded", 5);

	return &globals;
}

#if __linux__
__attribute__((visibility("default")))
#endif
game_export_ex_t *GetGameAPIEx (game_import_ex_t *import_ex)
{
	if (!import_ex || import_ex->apiversion != GAME_API_VERSION_KPX ||
		import_ex->struct_size < (int)sizeof(game_import_ex_t))
		return NULL;

	GetGameAPI (&import_ex->base);

	kpx_limits = import_ex->limits;
	kpx_active = true;
	kpx_PmoveEx = import_ex->PmoveEx;

	globals_ex.apiversion = GAME_API_VERSION_KPX;
	globals_ex.struct_size = (int)sizeof(game_export_ex_t);
	globals_ex.kpx_flags = GMF_KPX_LIMITS | GMF_KPX_COORD32;
	globals_ex.client_pmove_ex_offset = (int)offsetof(gclient_t, kpx_pmove);

	return &globals_ex;
}

#ifndef GAME_HARD_LINKED
// this is only here so the functions in q_shared.c and q_shwin.c can link
void Sys_Error (char *error, ...)
{
	va_list		argptr;
	char		text[1024];

	va_start (argptr, error);
	vsprintf (text, error, argptr);
	va_end (argptr);

	gi.error (ERR_FATAL, "%s", text);
}

void Com_Printf (char *msg, ...)
{
	va_list		argptr;
	char		text[1024];

	va_start (argptr, msg);
	vsprintf (text, msg, argptr);
	va_end (argptr);

	gi.dprintf ("%s", text);
}

#endif

//======================================================================


/*
=================
ClientEndServerFrames
=================
*/
void ClientEndServerFrames (void)
{
	int		i;
	edict_t	*ent;

	// calc the player views now that all pushing
	// and damage has been added
	for (i=0 ; i<maxclients->value ; i++)
	{
		ent = g_edicts + 1 + i;
		if (!ent->inuse || !ent->client)
			continue;
		ClientEndServerFrame (ent);
	}

}

/*
=================
MapCycleNext

  Uses maps.lst and teammaps.lst to cycle the maps during deathmatch
=================
*/
char *MapCycleNext( char *map )
{
	// MH: using already loaded map list here
	static char	nextmap[MAX_QPATH];
	int		i;

	if (!num_maps)
		return NULL;

	for (i=0; i<num_maps; i++)
	{
		if (!Q_stricmp(maplist[i], level.mapname))
		{
			if (++i == num_maps)
				i = 0;
			strcpy(nextmap, maplist[i]);
			return nextmap;
		}
	}
	// MH: no match, return first map
	strcpy(nextmap, maplist[0]);
	return nextmap;
}

/*
=================
EndDMLevel

The timelimit or fraglimit has been exceeded
=================
*/
void EndDMLevel (void)
{
	edict_t		*ent;
	char		*nextmap;

	level.modeset = ENDGAME; //hypov8 add: prevent state errors



	// stay on same level flag
	if ((int)dmflags->value & DF_SAME_LEVEL)
	{
		ent = G_Spawn ();
		ent->classname = "target_changelevel";
		ent->map = level.mapname;

		goto done;
	}

	// MH: map voting
	if (num_vote_set)
	{
		level.modeset = ENDGAMEVOTE;
		level.startframe = level.framenum;
		ent = NULL;
		goto done;
	}

	if (nextmap = MapCycleNext( level.mapname ))
	{
		ent = G_Spawn ();
		ent->classname = "target_changelevel";
		ent->map = nextmap;

		goto done;
	}

	if (level.nextmap[0])
	{	// go to a specific map
		ent = G_Spawn ();
		ent->classname = "target_changelevel";
		ent->map = level.nextmap;
	}
	else
	{	// search for a changeleve
		ent = G_Find (NULL, FOFS(classname), "target_changelevel");
		if (!ent)
		{	// the map designer didn't include a changelevel,
			// so create a fake ent that goes back to the same level
			ent = G_Spawn ();
			ent->classname = "target_changelevel";
			ent->map = level.mapname;
		}
	}

done:

	if (ent && ent->map)
		gi.dprintf("DM changelevel: %s (time: %i secs)\n", ent->map, (int)level.time );

	// Ridah, play a random music clip
	gi.WriteByte( svc_stufftext );
	gi.WriteString( va("play world/cypress%i.wav", 2+(rand()%4)) );
	gi.multicast (vec3_origin, MULTICAST_ALL);

	BeginIntermission (ent);
}



/*
=============
ExitLevel
=============
*/
static int	s_level_change_frame = 0;
static int	s_level_change_attempts = 0;
static char	s_level_change_last[MAX_QPATH];

static qboolean KPX_MapExistsOnServer (const char *mapname)
{
	char buf[MAX_QPATH];

	if (!mapname || !mapname[0])
		return false;
	Com_sprintf (buf, sizeof(buf), "maps/%s.bsp", mapname);
	if (CheckFileExists (buf))
		return true;
	if (kpded2)
	{
		Com_sprintf (buf, sizeof(buf), "maps/%s.bsp.override", mapname);
		if (CheckFileExists (buf))
			return true;
	}
	return false;
}

static const char *KPX_PickValidFallbackMap (const char *avoid_map, int attempt)
{
	int cur_idx = -1;
	int i;

	if (num_maps > 0 && attempt < num_maps)
	{
		for (i = 0; i < num_maps; i++)
		{
			if (!Q_stricmp (maplist[i], level.mapname))
			{
				cur_idx = i;
				break;
			}
		}
		for (i = 0; i < num_maps; i++)
		{
			int idx = (cur_idx + 1 + attempt + i) % num_maps;
			if (avoid_map && avoid_map[0] && !Q_stricmp (maplist[idx], avoid_map))
				continue;
			if (KPX_MapExistsOnServer (maplist[idx]))
				return maplist[idx];
		}
	}

	if (default_map[0]
		&& (!avoid_map || !avoid_map[0] || Q_stricmp (default_map, avoid_map) != 0)
		&& KPX_MapExistsOnServer (default_map))
	{
		return default_map;
	}

	return level.mapname;
}

void ExitLevel (void)
{
	int		i;
	edict_t	*ent;
	char	command [256];
	char buf[1024]="";
	const char *target_map;

	JB_LevelExit ();

//	level.player_num=0;

	target_map = (level.changemap && level.changemap[0]) ? level.changemap : NULL;
	if (!target_map || !KPX_MapExistsOnServer (target_map))
	{
		const char *fallback = KPX_PickValidFallbackMap (target_map, 0);
		gi.dprintf ("WARNING: ExitLevel target map '%s' not found on server; falling back to '%s'\n",
			target_map ? target_map : "(null)", fallback);
		target_map = fallback;
	}

	s_level_change_frame = level.framenum;
	s_level_change_attempts = 0;
	strncpy (s_level_change_last, target_map ? target_map : "", sizeof(s_level_change_last) - 1);
	s_level_change_last[sizeof(s_level_change_last) - 1] = 0;

	Com_sprintf (command, sizeof(command), "gamemap \"%s\"\n", target_map);
	gi.AddCommandString (command);
	KPX_CrashBal_OnLevelExit ();
	level.changemap = NULL;
	level.exitintermission = 0;
	level.intermissiontime = 0;
	level.modeset = LEVEL_CHANGEING; //hypov8 add
	ClientEndServerFrames ();

// RAFAEL
	level.cut_scene_time = 0;
	level.speaktime = 0;
	// JOSEPH 25-FEB-99
	level.cut_scene_end_count = 0;
    level.fadeendtime = 0;
	level.totalfade = 0;
	// END JOSEPH

	// JOSEPH 13-JUN-99
    level.helpchange = 0;
	// END JOSEPH

	if (level.bar_lvl)
	{
		extern void Cmd_HolsterBar_f (edict_t *ent);
		edict_t *player;
		
		player = &g_edicts[1];
		level.bar_lvl = false;
		
		Cmd_HolsterBar_f (player);
	}
		
	// level.pawn_time = 0;
	// level.pawn_exit = false;

	// clear some things before going to next level
	for (i=0 ; i<maxclients->value ; i++)
	{
		ent = g_edicts + 1 + i;
		if (!ent->inuse)
			continue;
		if (ent->health > ent->client->pers.max_health)
			ent->health = ent->client->pers.max_health;

	}

// BEGIN:	Xatrix/Ridah/19-apr-1998
	// make sure Nav data isn't carried over to next level
	NAV_PurgeActiveNodes(level.node_data);
	level.node_data = NULL;
// BEGIN:	Xatrix/Ridah/19-apr-1998

}

/*
================
G_RunFrame

Advances the world by 0.1 seconds
================
*/
extern int bbox_cnt;
extern edict_t	*mdx_bbox[];

void AI_ProcessCombat (void);

void G_RunFrame (void)
{
	int		k;
	edict_t	*doot;

	int		i;
	edict_t	*ent;

	level.framenum++;
	level.time = level.framenum*FRAMETIME;

	level.frameStartTime = Sys_Milliseconds(); // MH: get frame's start time

	// exit intermissions

	// snap, this is new
	if(level.intermissiontime){
		// MH: map voting
		if (level.modeset == ENDGAMEVOTE)
			CheckEndVoteTime();
		else if (level.time > level.intermissiontime + LEVELEND_TIMEOUT) // MH: raised to 20s (from 11s)
			level.exitintermission = 1;
	}

	if (level.exitintermission)
	{
		ExitLevel ();
		return;
	}


	// do character sighting/memory stuff
	// snap, enabled this for AI in multiplayer
	if ((maxclients->value > 1) /*&& !(deathmatch->value)*/)
	{	// coop server, do more checking here

		// snap-commented this too
		//if (dedicated->value)
			AI_UpdateCharacterMemories( 256 );

	}


	// Process Generic Combat AI layer

	AI_ProcessCombat ();


	//
	// treat each object in turn
	// even the world gets a chance to think
	//
	ent = &g_edicts[0];
	for (i=0 ; i<globals.num_edicts ; i++, ent++)
	{
		if (!ent->inuse)
			continue;

		level.current_entity = ent;

		VectorCopy (ent->s.origin, ent->s.old_origin);


		if (ent->svflags & SVF_MONSTER || ent->client)
		{
			if (ent->waterlevel > 1)
			{
				ent->onfiretime = 0;
			}

			// On fire
			if (ent->onfiretime < 0)
			{
				ent->onfiretime++;
			}
			else if (ent->onfiretime > 0)
			{
				vec3_t	point, org, dir;
				int		i,j;
				float	dist;

				// Deathmatch flames done on client-side
				if ((!deathmatch->value /*|| ent->onfiretime == 1*/) && (deathmatch->value || !ent->client))
				{
					VectorSubtract( g_edicts[1].s.origin, ent->s.origin, dir );
					dist = VectorNormalize( dir );

					// Ridah, spawn flames at each body part
					MDX_HitCheck( ent, world, world, vec3_origin, vec3_origin, vec3_origin, 0, 0, 0, 0, vec3_origin );

					for (i = 0; i < bbox_cnt; i++)
					{

						// don't draw so many if the client is up close
						if (dist < 256)
						{
							if (random() > dist/256)
								continue;
						}

						VectorAdd( mdx_bbox[i]->s.origin, dir, org );

						if (!deathmatch->value)
						{
							for (j=0; j<2; j++)
							{
								point[2] = (org[2] + ((rand()%18) - 6) + 6);
								point[1] = (org[1] + ((rand()%10) - 5));
								point[0] = (org[0] + ((rand()%10) - 5));

								gi.WriteByte (svc_temp_entity);
								gi.WriteByte (TE_SFXFIREGO);
								gi.WritePosition (point);

								if (ent->onfiretime == 1)
									gi.WriteByte (1.2 * 10.0);
								else
									gi.WriteByte (0.6 * 10.0);

								gi.multicast (point, MULTICAST_PVS);		
							}
						}

						// just do one smoke cloud
						if ((ent->onfiretime == 1) && (rand()%2))
						{
							point[2] = (org[2] + 20);// + ((rand()&31) - 16) + 20);
							point[1] = (org[1]);// + ((rand()%14) - 7));
							point[0] = (org[0]);// + ((rand()%14) - 7));

							gi.WriteByte (svc_temp_entity);
							gi.WriteByte (TE_SFXSMOKE);
							gi.WritePosition (point);
							// gi.WriteDir (ent->s.angles);
							gi.WriteByte (16 + (rand()%24));
							gi.WriteByte (0);
							gi.multicast (point, MULTICAST_PVS);
						}
					}
				}

			    if (!ent->deadflag)
				{
					edict_t *trav=NULL;
					float	damage=1;

				/*	if (!deathmatch->value)
						damage;// *= 3;
					else
						damage;// *= 2;
						*/

					T_Damage( ent, ent->onfireent, ent->onfireent, vec3_origin, ent->s.origin, vec3_origin, damage, 0, DAMAGE_NO_KNOCKBACK, MOD_FLAMETHROWER );

					// make sure they are in the "catch_fire" motion
					if (!deathmatch->value && (ent->health > 0) && ent->cast_info.catch_fire)
					{
						ent->cast_info.catch_fire( ent, ent->onfireent );
					}

				}

				ent->onfiretime--;	

				if (ent->onfiretime <= 0)
				{
					ent->onfireent = NULL;
					ent->onfiretime = 0;
				}

				// JOSEPH 3-JUN-99
				if (ent->health > 0 && ent->onfiretime == 0)
				{
					ent->s.model_parts[PART_GUN].invisible_objects = 0;
					ent->s.model_parts[PART_GUN2].invisible_objects = 0;
				}
				else
				{
					ent->s.model_parts[PART_GUN].invisible_objects = (1<<0 | 1<<1);
					ent->s.model_parts[PART_GUN2].invisible_objects = (1<<0 | 1<<1);
				}
				// END JOSEPH

				if (ent->health > 0)
				{
					// use voice tables for this?

					// gi.dprintf( "SOUND TODO: ARRRGGGHH!!! (on fire)\n" );
				}
				else	// dead
				{
					if (ent->onfiretime > 20)
						ent->onfiretime = 20;

					if (ent->onfiretime == 1)
					{
						gi.WriteByte (svc_temp_entity);
						gi.WriteByte (TE_BURN_TO_A_CRISP);
						gi.WritePosition (ent->s.origin);
						gi.multicast (ent->s.origin, MULTICAST_PVS);
					}

				}
			}
		}

		if (ent->svflags & SVF_MONSTER)
		{
//			float	alpha;

			
			// Blood trail
			// JOSEPH 24-JAN-99
			if ((!ent->deadflag) && (ent->health < ent->max_health) && (!(ent->svflags & SVF_PROP))/*&& ((ent->healtimer&3) == 2)*/)
			// END JOSEPH
			{
				vec3_t	stop;
				vec3_t	start;
				trace_t	trace;
					
				VectorCopy(ent->s.origin, start);
				start[0] += ((rand()&15)-8); 
				start[1] += ((rand()&15)-8);	
				VectorCopy(start, stop);
				stop[2] -= 16*16;

				trace = gi.trace (start, NULL, NULL, stop, ent, MASK_DEADSOLID);
				if (trace.fraction < 1)
				{
					float	rnd;

					rnd = (0.2 + 1.5*random());
					SurfaceSpriteEffect(SFX_SPRITE_SURF_BLOOD1, (byte)(rnd * SFX_BLOOD_WIDTH), (byte)(rnd * SFX_BLOOD_HEIGHT),
										trace.ent, trace.endpos, trace.plane.normal);
				}
			}
			
			// Heal thy self (healspeed -1 = no heal, healspeed 0 = 1, healspeed >1 = value)
			if ((!ent->deadflag) && (ent->health < ent->max_health) && (ent->healspeed >= 0)
					&&	(!ent->leader || ent->cast_group != 1 || (((int)timescale->value) == 1))	// Ridah, added this or they can set timescale = 100 and followers will restore full health in second
					&&	(ent->healtimer++ > 30))
			// END JOSEPH
			{
				int i, i2, baseskin;
				
				ent->healtimer = 0;
				
				if (!ent->healspeed)
				  	ent->health += 1;
				else
					ent->health += ent->healspeed;
				
				if (ent->health > ent->max_health)
					ent->health = ent->max_health;
				
				for (i = 0; i < MAX_MODEL_PARTS; i++)
				{
					for (i2 = 0; i2 < MAX_MODELPART_OBJECTS; i2++)
					{
						baseskin = ent->s.model_parts[i].baseskin;
													
						if (ent->s.model_parts[i].skinnum[i2] > baseskin)
						{	
							if (ent->health > (ent->max_health * 0.75))
							{
								ent->s.model_parts[i].skinnum[i2] = baseskin;
							}
							else if (ent->health > (ent->max_health * 0.5))
							{
								if (cl_parental_lock->value && !cl_parental_override->value)
									ent->s.model_parts[i].skinnum[i2] = baseskin;
								else
									ent->s.model_parts[i].skinnum[i2] = baseskin + 1;
							}
						}
					}
				}
			}
		}
		// END JOSEPH

		// if the ground entity moved, make sure we are still on it
		if ((ent->groundentity) && (ent->groundentity->linkcount != ent->groundentity_linkcount))
		{
			ent->groundentity = NULL;
			if ( !(ent->flags & (FL_SWIM|FL_FLY)) && (ent->svflags & SVF_MONSTER) )
			{
				M_CheckGround (ent);
			}
		}

		if (i > 0 && i <= maxclients->value)
		{
			ClientBeginServerFrame (ent);
		}
		else
		{
			G_RunEntity (ent);

			// Ridah, fast walking speed
			if (	(ent->cast_info.aiflags & AI_FASTWALK)
				&&	(ent->svflags & SVF_MONSTER)
				&&	(ent->cast_info.currentmove)
//				&&	(ent->cast_info.currentmove->frame->aifunc == ai_run)
				&&	(ent->cast_info.currentmove->frame->dist < 20)
				&&	(!ent->enemy))
			{
				G_RunEntity (ent);
				// JOSEPH 12-MAR-99
				if (ent->think) ent->think(ent);
				// END JOSEPH
			}
		}

		// Ridah, update lights if using directional lighting
		if (!(r_directional_lighting->value) && !deathmatch->value)
		{
			if (ent->s.renderfx2 & RF2_DIR_LIGHTS)
			{
				VectorSet( ent->s.last_lighting_update_pos, -9999, -9999, -9999 );
			}
		}
		else if (((ent->s.renderfx2 & RF2_DIR_LIGHTS) || (ent->client) || deathmatch->value))
		{
			if (!level.num_light_sources)	// no lights to source from, so default back to no dir lighting
			{
				ent->s.renderfx2 &= ~RF2_DIR_LIGHTS;
			}
			else
			{

				if (ent->client)
					ent->s.renderfx2 |= RF2_DIR_LIGHTS;

				// if single player, only calculate if it's visible to our player
				if (	(!VectorCompare(ent->s.last_lighting_update_pos, ent->s.origin))
					 &&	(	(ent->client && !deathmatch->value)
						||	(	(VectorDistance( ent->s.origin, ent->s.last_lighting_update_pos ) > (deathmatch->value ? 128 : 64))
							 &&	(	(deathmatch->value)
								 ||	(level.cut_scene_time)
								 ||	(	(gi.inPVS( g_edicts[1].s.origin, ent->s.origin))
									 &&	(infront( &g_edicts[1], ent ) ))))))
				{
					UpdateDirLights( ent );

					VectorCopy( ent->s.origin, ent->s.last_lighting_update_pos );
				}
				else if (showlights->value && gi.inPVS( g_edicts[1].s.origin, ent->s.origin))
				{
					UpdateDirLights( ent );
				}

			}
		}

	}

// Papa 10.6.99
// these is where the server checks the state of the current mode
// all the called functions are found in tourney.c

	// KPX: failsafe against LEVEL_CHANGEING limbo stall (e.g. corrupt/missing map failed gamemap in kpded2)
	if (level.modeset == LEVEL_CHANGEING)
	{
		if (s_level_change_frame <= 0 || level.framenum < s_level_change_frame)
			s_level_change_frame = level.framenum;
		else if (level.framenum >= s_level_change_frame + 30)
		{
			const char *fallback = KPX_PickValidFallbackMap (s_level_change_last, s_level_change_attempts);
			char command[256];

			gi.dprintf ("WARNING: LEVEL_CHANGEING stalled for 3.0s (failed map '%s'), falling back to '%s'\n",
				s_level_change_last[0] ? s_level_change_last : "(null)", fallback);
			Com_sprintf (command, sizeof(command), "gamemap \"%s\"\n", fallback);
			gi.AddCommandString (command);
			s_level_change_frame = level.framenum;
			s_level_change_attempts++;
			strncpy (s_level_change_last, fallback ? fallback : "", sizeof(s_level_change_last) - 1);
			s_level_change_last[sizeof(s_level_change_last) - 1] = 0;
		}
	}
	else if (s_level_change_frame)
	{
		s_level_change_frame = 0;
		s_level_change_attempts = 0;
		s_level_change_last[0] = 0;
	}

	// snap had to add this because the server can end map midgame!
	if(!level.intermissiontime){

	switch(level.modeset)
	{
		case PUBLICROUNDSETUP:
			CheckIdlePublicSetup ();
			break;
		case FINALCOUNT:
			CheckStartMatch ();
			break;
		case STARTINGMATCH:
			CheckAllPlayersSpawned ();
			break;
		case MATCH:
			CheckEndMatch ();
			break;
		case PRE_MATCH:
			CheckRestartRound ();
			break;
		default:
			break;
	}

	}

	//the map's timelimit has been hit
	// MH: check map timer has started (map_startframe) and don't end mid-round
	if (level.modeset != MATCH && level.modeset < ENDGAME && level.map_startframe && !level.intermissiontime
		&& level.framenum - level.map_startframe >= (int)map_timelimit->value * 600)
	{
		gi.bprintf (PRINT_HIGH, "Map Timelimit hit!\n");

		for_each_player(doot,k)
		{
			if(team_cash[1] > team_cash[2])
				doot->client->showscores = SCORE_TEAM1_WIN;
			else if(team_cash[1] < team_cash[2])
				doot->client->showscores = SCORE_TEAM2_WIN;
			else if(team_cash[1] == team_cash[2])
				doot->client->showscores = SCORE_TIE_WIN;
			doot->client->resp.scoreboard_frame = 0; // MH: trigger scoreboard update instead of calling DeathmatchScoreboard
		}
		EndDMLevel ();
	}

	if (level.voteset != NO_VOTES)
		CheckVote();

	JB_RunFrame ();

	// build the playerstate_t structures for all players
	ClientEndServerFrames ();

	// MH: make sure idle timeout isn't too low
	if (idle_client->value < 60)
		gi.cvar_set("idle_client", "60");

	// MH: new uptime using clock instead of framenum
	if (!(level.framenum % 10))
	{
		char buf[32];
		int secs = (int)time(NULL) - starttime;
		int mins = secs / 60;
		int hours = mins / 60;
		int days = hours / 24;
		if (days)
			sprintf(buf, "%dd %dh %dm", days, hours % 24, mins % 60);
		else if (hours)
			sprintf(buf, "%dh %dm", hours, mins % 60);
		else if (mins)
			sprintf(buf, "%dm", mins);
		else
			sprintf(buf, "%ds", secs);
		gi.cvar_set("uptime", buf);
	}
}

