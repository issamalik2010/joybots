
#include "g_local.h"
#include "bot/jb_bot.h"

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
int				kpx_num_flares = 0;

int	sm_meat_index;
int	snd_fry;


int meansOfDeath;

edict_t		*g_edicts;

int		num_object_bounds=0;
object_bounds_t	*g_objbnds[KPX_DEFAULT_MAX_OBJECT_BOUNDS];

//cvar_t	*deathmatch;

//cvar_t	*coop;
cvar_t	*dmflags;
//cvar_t	*skill;
cvar_t	*fraglimit;
cvar_t	*timelimit;
cvar_t	*cashlimit;
cvar_t	*password;
cvar_t	*maxclients;
cvar_t	*maxentities;
cvar_t	*g_select_empty;
cvar_t	*dedicated;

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
cvar_t	*no_spec;
cvar_t	*no_shadows;
cvar_t	*no_zoom;

cvar_t	*flood_msgs;
cvar_t	*flood_persecond;
cvar_t	*flood_waitdelay;

cvar_t  *kick_flamehack;
cvar_t  *anti_spawncamp;
cvar_t  *idle_client;

// Ridah, new cvar's
cvar_t	*developer;

cvar_t	*g_vehicle_test;

cvar_t	*dm_locational_damage;
cvar_t	*dm_ragdoll_corpses;
cvar_t	*dm_gore;
cvar_t	*dm_lightramp;
cvar_t	*dm_cast_bum;
cvar_t	*dm_jumppad_lock;
cvar_t	*dm_modern_entities;

// KPX General & Bagman gameplay/mapper cvars
cvar_t	*sv_no_weapon_rng;
cvar_t	*sv_melee_balance;
#ifdef KPX_ENABLE_VISUAL_ARMOR
cvar_t	*sv_visual_armor;
#endif
cvar_t	*sv_killer_armor;
cvar_t	*sv_killer_health;
cvar_t	*sv_respawn_time;
cvar_t	*sv_item_timers;
cvar_t	*sv_respawn_armor;
cvar_t	*sv_respawn_health;
cvar_t	*sv_respawn_mods;
cvar_t	*sv_respawn_weapons;
cvar_t	*sv_respawn_ammo;
cvar_t	*sv_respawn_powerups;
cvar_t	*sv_activate_range;
cvar_t	*sv_stealth_doors;
cvar_t	*sv_pull_doors;
cvar_t	*sv_auto_balance;
cvar_t	*g_weapon_cancel;
cvar_t	*sv_reload_cancel;
cvar_t	*sv_melee_cone;
cvar_t	*sv_flame_hit;
cvar_t	*sv_magmod_drop_invuln;
cvar_t	*sv_persist_pistol_mods;
cvar_t	*g_props_model;
cvar_t	*g_entity_scale;
cvar_t	*sv_allow_dm_entities;
cvar_t	*g_unrestricted_keys;
cvar_t	*sv_dm_cutscenes;
cvar_t	*sv_dm_spawn_fix;
cvar_t	*cl_taunt_anim_fix;
cvar_t	*sv_fall_impact;
cvar_t	*bm_cash_transfer;
cvar_t	*bm_cash_models;
cvar_t	*bm_team_grenades;
cvar_t	*bm_cash_particles;
cvar_t	*bm_bag_return_near;
cvar_t	*bm_bag_return_auto;
cvar_t	*cl_bm_winner;
cvar_t	*bm_team_softcoll;
cvar_t	*sv_team_outline;
cvar_t	*sv_xmas;
cvar_t	*fairytime;

cvar_t	*showlights;

cvar_t	*teamplay;
cvar_t	*g_cashspawndelay;

cvar_t	*dm_realmode;

cvar_t	*g_mapcycle_file;
// Ridah, done.

cvar_t	*props;
cvar_t	*shadows;
cvar_t	*bonus;
cvar_t	*instajump;

cvar_t	*sv_antilag;

qboolean kpded2;
int patched;

int framerate;
float frametime;

char cmd_check[8];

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

//===================================================================

int gameinc=0;

void ShutdownGame (void)
{
	int			i;
	edict_t		*ent;
	char buf[MAX_INFO_STRING];

	buf[0] = 0;
	for (i=0 ; i<maxclients->value ; i++)
	{
		ent = g_edicts + 1 + i;
		if (ent->inuse && ent->client->pers.rconx[0])
			Info_SetValueForKey(buf, ent->client->pers.ip, ent->client->pers.rconx);
	}
	gi.cvar_set("rconx", buf);

	JB_ShutdownGame ();

	if (keep_admin_status)
	{
		buf[0] = 0;
		ent = GetAdmin();
		if (ent)
		{
			Info_SetValueForKey(buf, "ip", ent->client->pers.ip);
			Info_SetValueForKey(buf, "type", ent->client->pers.admin == ADMIN ? "2" : "1");
		}
		gi.cvar_set("modadmin", buf);
	}
	
	gi.dprintf ("==== ShutdownGame ====\n");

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

/*
=================
GetGameAPI

Returns a pointer to the structure with all entry points
and global variables
=================
*/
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

#if __linux__
__attribute__((visibility("default")))
#endif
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

	// check if the host is kpded2
	kpded2 = !strncmp(gi.cvar("version", "", 0)->string, "kpded", 5);

	{
		// check if the host is a patched client
		cvar_t *ver = gi.cvar("ver", NULL, 0);
		if (ver && !memcmp(ver->string, "121p", 4))
			patched = atoi(ver->string + 4);
	}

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

	gi.error ("%s", text);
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
		if (!ent->inuse || ent->client->chase_target)
			continue;
		ClientEndServerFrame (ent);
	}
	for (i=0 ; i<maxclients->value ; i++)
	{
		ent = g_edicts + 1 + i;
		if (!ent->inuse || !ent->client->chase_target)
			continue;
		ClientEndServerFrame (ent);
	}
}

/*
=================
MapCycleNext
=================
*/
char *MapCycleNext( char *map )
{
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
	strcpy(nextmap, maplist[default_random_map ? rand() % num_maps : 0]);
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

	KPX_MMBal_OnMatchEnd ();

	level.modeframe = 0;
	level.modeset = ENDGAME;

	// stay on same level flag
	if ((int)dmflags->value & DF_SAME_LEVEL)
	{
		ent = G_Spawn ();
		ent->classname = "target_changelevel";
		ent->map = level.mapname;
		goto done;
	}

	if (num_vote_set)
	{
		level.modeset = ENDGAMEVOTE;
		ent = NULL;
		goto done;
	}

	if (nextmap = MapCycleNext( level.mapname ))
	{
		ent = G_Spawn ();
		ent->classname = "target_changelevel";
		ent->map = nextmap;
//		gi.bprintf (PRINT_HIGH, "Next map will be: %s\n", ent->map);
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
	BeginIntermission (ent);
	if (sv_xmas && sv_xmas->value)
	{
		gi.WriteByte (svc_stufftext);
		gi.WriteString (va ("play xmas/endmusic%d.wav\n", 1 + (rand () % 8)));
		gi.multicast (vec3_origin, MULTICAST_ALL);
	}
}

/*
=================
CheckDMRules
=================
*/
void CheckDMRules (void)
{
	int			i;
	gclient_t	*cl;

	if (level.intermissiontime)
		return;

	if (level.time - level.lastactive >= 60)
	{
		// the server has been idle for a minute, reset to default settings if needed
		if (ResetServer(true))
			return;

		if (wait_for_players && !(int)timelimit->value)
		{
			level.lastactive = -1;
			gi.dprintf("Waiting for players\n");
			UpdateTime();
			if (kpded2) // enable kpded2's idle mode for reduced CPU usage while waiting for players (automatically disabled when players join)
				gi.cvar_forceset("g_idle", "1");
		}
	}

	if ((int)teamplay->value == 1)
	{
		if ((int)cashlimit->value)
		{
			if ((team_cash[1] >= (int)cashlimit->value) || (team_cash[2] >= (int)cashlimit->value))
			{
				gi.bprintf (PRINT_HIGH, "Cashlimit hit.\n");
				EndDMLevel ();
				return;
			}
		}
	}
	else if ((int)fraglimit->value)
	{
		if (teamplay->value)
		{
			if (team_cash[1] >= (int)fraglimit->value || team_cash[2] >= (int)fraglimit->value)
			{
				gi.bprintf (PRINT_HIGH, "Fraglimit hit.\n");
				EndDMLevel ();
				return;
			}
		}
		else
		{
			for (i=0 ; i<maxclients->value ; i++)
			{
				cl = game.clients + i;
				if (!g_edicts[i+1].inuse)
					continue;

				if (cl->resp.score >= (int)fraglimit->value)
				{
					gi.bprintf (PRINT_HIGH, "Fraglimit hit.\n");
					EndDMLevel ();
					return;
				}
			}
		}
	}

	if ((int)timelimit->value && level.modeframe >= (int)timelimit->value * 60 * framerate)
	{
		gi.bprintf (PRINT_HIGH, "Timelimit hit.\n");
		EndDMLevel ();
	}
}

/*
=============
ExitLevel
=============
*/

void ExitLevel (void)
{
	int		i;
	edict_t	*ent;
	char	command [256];
	int		count = 0;

	JB_LevelExit ();

	for_each_player (ent,i)
		count++;
	if (!count && ResetServer(true))
		return; // server reset instead

	level.bm_winner_valid = false;
	if (level.cut_scene_time)
		EndCutScene (NULL);
	KPX_CutsceneLevelReset ();

	if (!level.changemap)
	{
		gi.bprintf(PRINT_HIGH, "Map change failed, restarting current map\n");
		level.changemap = level.mapname;
	}

	if (!kpded2 && (teamplay->latched_string || dm_realmode->latched_string))
		Com_sprintf(command, sizeof(command), "map \"%s\"\n", level.changemap);
	else
		Com_sprintf(command, sizeof(command), "gamemap \"%s\"\n", level.changemap);
	gi.AddCommandString (command);
	level.changemap = NULL;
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
	int		i;
	edict_t	*ent;

	level.framenum++;
	level.time = level.framenum*FRAMETIME;
	level.framestarttime = Sys_Milliseconds();

	// if the map started a long time ago, restart before counters overflow
	if (level.framenum > 0x100000)
	{
		int		i, count = 0;
		edict_t *player;

		for_each_player(player, i)
			count++;
		if (!count)
		{
			char	command[64];
			Com_sprintf(command, sizeof(command), "gamemap \"%s\"\n", level.mapname);
			gi.AddCommandString(command);
			return;
		}
	}

	if (!level.lastactive && wait_for_players && !num_vote_set && level.time >= 5 &&
		!(jb_enable && jb_enable->value > 0 && jb_autofill && jb_autofill->value > 0 && JB_PopGetBotMode() == JB_MODE_AUTOFILL))
	{
		level.lastactive = -1;
		gi.dprintf("Waiting for players\n");
		UpdateTime();
		if (kpded2) // enable kpded2's idle mode for reduced CPU usage while waiting for players (automatically disabled when players join)
			gi.cvar_forceset("g_idle", "1");
	}

	// skip frame processing if the server is waiting for players
	if (level.lastactive < 0)
		return;

	level.modeframe++;

	// exit intermissions
	if ((level.modeset == ENDGAME || level.modeset == ENDGAMEVOTE) && CheckExitLevel())
	{
		ExitLevel ();
		return;
	}

	if (level.modeset == PREGAME)
		CheckStartPub();
	if (level.modeset == MATCHSETUP)
		CheckIdleMatchSetup();
	if (level.modeset == MATCHCOUNT)
		CheckStartMatch();
	if (level.modeset == MATCHSPAWN || level.modeset == PUBLICSPAWN)
		CheckAllPlayersSpawned();
	if (level.voteset != NO_VOTES)
		CheckVote();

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

		if (!(ent->s.renderfx & RF_BEAM))
			VectorCopy (ent->s.origin, ent->s.old_origin);

		if ((ent->svflags & SVF_MONSTER) || ent->client)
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
				if ((!deathmatch_value /*|| ent->onfiretime == 1*/) && (deathmatch_value || !ent->client))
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

						if (!deathmatch_value)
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

					T_Damage( ent, ent->onfireent, ent->onfireent, vec3_origin, ent->s.origin, vec3_origin, damage, 0, DAMAGE_NO_KNOCKBACK, MOD_FLAMETHROWER );

					// make sure they are in the "catch_fire" motion
					if (!deathmatch_value && (ent->health > 0) && ent->cast_info.catch_fire)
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

		// if the ground entity moved, make sure we are still on it
		if ((ent->groundentity) && (ent->groundentity->linkcount != ent->groundentity_linkcount))
		{
			vec3_t	point;
			trace_t	trace;

			point[0] = ent->s.origin[0];
			point[1] = ent->s.origin[1];
			point[2] = ent->s.origin[2] - 0.25;
			trace = gi.trace(ent->s.origin, ent->mins, ent->maxs, point, ent, MASK_PLAYERSOLID | MASK_MONSTERSOLID);
			if (trace.ent == ent->groundentity) // still on it
			{
				ent->groundentity_linkcount = ent->groundentity->linkcount;
			}
			else
			{
				ent->groundentity = NULL;
				if (!(ent->flags & (FL_SWIM | FL_FLY)) && (ent->svflags & SVF_MONSTER))
				{
					M_CheckGround(ent);
				}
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

		if (((ent->s.renderfx2 & RF2_DIR_LIGHTS) || (ent->client) || deathmatch_value))
		{
			if (!level.num_light_sources)	// no lights to source from, so default back to no dir lighting
			{
				ent->s.renderfx2 &= ~RF2_DIR_LIGHTS;
			}
			else
			{
				if (ent->client)
					ent->s.renderfx2 |= RF2_DIR_LIGHTS;

				if (!(ent->svflags & SVF_NOCLIENT) && !VectorCompare(ent->s.last_lighting_update_pos, ent->s.origin)
					&& VectorDistance( ent->s.origin, ent->s.last_lighting_update_pos ) > 64)
				{
					UpdateDirLights( ent );
					VectorCopy( ent->s.origin, ent->s.last_lighting_update_pos );
				}
				else if (showlights->value && ent->client)
				{
					UpdateDirLights( ent );
				}

				if (!ent->s.model_lighting.num_dir_lights)
					ent->s.renderfx2 &= ~RF2_DIR_LIGHTS;
			}
		}

	}

	// see if it is time to end a deathmatch
	if (level.modeset == PUBLIC)
		CheckDMRules();
	if (level.modeset == MATCH)
		CheckEndMatch();

	// Step Joybots AI, population backfill, and trail recording
	JB_RunFrame ();

	// build the playerstate_t structures for all players
	ClientEndServerFrames ();

	if (!(level.framenum % framerate))
		UpdateTime();
}
