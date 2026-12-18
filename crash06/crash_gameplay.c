#include <ctype.h>
#include "g_local.h"
#include "bot/jb_bot.h"
#include "kpx_balance.h"

// MH: added for resetting
#include "g_func.h"
void door_go_down (edict_t *self);
void SP_func_lift(edict_t *self);
void SP_func_train(edict_t *ent);
void SP_func_train_rotating(edict_t *self);
void SP_trigger_multiple(edict_t *ent);

int	 vote_set[9];        // stores votes for next map
char admincode[16];		 // the admincode
char default_map[32];    // default settings
char default_password[16];
char default_timelimit[16];
char default_map_timelimit[16];
char custom_map_filename[32];  // stores where various files can be found
char ban_name_filename[32];
char ban_ip_filename[32];
int disable_admin_voting;
//int total_rank;          // used in calculating maps picks based on weight
int num_netnames;
int num_ips;
int enable_password;
char rconx_file[32];
int num_rconx_pass;
int keep_admin_status;

// MH: map list
char maplist[1024][32];
int num_maps;

// MH: Message of the Day
char	MOTD[20][80];
int		num_MOTD_lines;

ban_t	netname[100];
ban_t	ip[100];
ban_t	rconx_pass[100];

// MH: map voting
int allow_map_voting;
int vote_set[9];
int num_vote_set;
qboolean vote_nopic[9];
int vote_winner;
char vote_nopic_name[32];

//****************************************************
// Snap - this file contains changes to the code
//        teamplay is the only mode supported in this code. no FFA mode.
//****************************************************
//==============================================================
//
// Papa - This file contains all the functions that control the 
//        modes a server may be in.
//
//===============================================================

void RestartGame (){
	edict_t	*doot;
	int i;

	gi.bprintf (PRINT_HIGH, "Restarting Game.\n");
	for_each_player (doot,i){
		doot->client->pers.bagcash = 0;
		doot->client->pers.currentcash = 0;
		doot->client->resp.score = 0;
		doot->client->resp.deposited = 0;
	}
	level.roundnum = 1;
	team_cash[1] = 0;
	team_cash[2] = 0;
	UPDATESCORE
	KPX_CrashBal_OnMapStart ();
	CrashRoundRestart();
}


void ResetServer () // completely resets the server including map
{
	char command[64];

	gi.bprintf (PRINT_HIGH, "Resetting server.\n\n");

	gi.cvar_set("password",default_password);
	gi.cvar_set("timelimit",default_timelimit);
	gi.cvar_set("map_timelimit",default_map_timelimit);
	gi.cvar_set("teamplay","4");
	gi.cvar_set("cheats","0");

	Com_sprintf (command, sizeof(command), "map \"%s\"\n", default_map);

	gi.AddCommandString (command);
}



// KPX: Historical + last-round skill auto-balancer (sv_auto_balance: 0=Off, 1=Per Map [default], 2=Per Round)
extern void ClientUserinfoChanged (edict_t *ent, char *userinfo);
extern char *team_names[];
static kpx_bal_store_t	s_crash_bal;
static qboolean			s_crash_round_active = false;
static qboolean			s_crash_map_balanced = false;

void KPX_CrashBal_OnMapStart (void)
{
	s_crash_round_active = false;
	s_crash_map_balanced = false;
}

void KPX_CrashBal_Init (void)
{
	cvar_t	*game_dir, *write_dir, *base_dir;
	const char *dir, *root;
	char	path[260];

	game_dir = gi.cvar ("game", "", 0);
	write_dir = gi.cvar ("kp_writedir", "", 0);
	base_dir = gi.cvar ("basedir", "", 0);
	dir = (game_dir && game_dir->string && game_dir->string[0]) ? game_dir->string : "crash";
	root = (write_dir && write_dir->string && write_dir->string[0]) ? write_dir->string
		: ((base_dir && base_dir->string && base_dir->string[0] && strcmp (base_dir->string, ".") != 0) ? base_dir->string : "");
	if (root[0])
		Com_sprintf (path, sizeof(path), "%s/%s/kpx_balance.dat", root, dir);
	else
		Com_sprintf (path, sizeof(path), "%s/kpx_balance.dat", dir);
	KPX_Bal_Init (&s_crash_bal, path);
	KPX_Bal_Load (&s_crash_bal, path);
	s_crash_round_active = false;
	s_crash_map_balanced = false;
}

void KPX_CrashBal_OnDisconnect (edict_t *ent)
{
	int slot;
	if (!ent || !ent->client)
		return;
	slot = (int)(ent - g_edicts - 1);
	KPX_Bal_ResetSlot (&s_crash_bal, slot);
}

void KPX_CrashBal_OnRoundStart (void)
{
	edict_t	*ent;
	int		i;

	if (!s_crash_bal.loaded)
		KPX_CrashBal_Init ();

	for (i = 0; i < (int)maxclients->value && i < KPX_BAL_MAX_SLOTS; i++)
	{
		s_crash_bal.slots[i].participated = 0;
	}

	for_each_player (ent, i)
	{
		int slot = (int)(ent - g_edicts - 1);
		if (!ent->inuse || !ent->client)
			continue;
		if (ent->client->pers.team != 1 && ent->client->pers.team != 2)
			continue;
		KPX_Bal_BeginRoundSlot (&s_crash_bal, slot, ent->client->pers.netname,
								ent->client->pers.team,
								ent->client->resp.score,
								ent->client->resp.deposited);
	}
	s_crash_round_active = true;
}

void KPX_CrashBal_OnRoundEnd (int winner)
{
	int		i;
	int		recorded = 0;

	if (!s_crash_round_active)
		return;
	s_crash_round_active = false;

	if (!s_crash_bal.loaded)
		KPX_CrashBal_Init ();

	for (i = 0; i < (int)maxclients->value && i < KPX_BAL_MAX_SLOTS; i++)
	{
		edict_t *ent = g_edicts + 1 + i;
		kpx_bal_slot_t *sl = &s_crash_bal.slots[i];
		int kills, deaths, survived, won;
		float perf;

		if (!sl->participated)
			continue;
		sl->participated = 0;

		if (!ent->inuse || !ent->client || !ent->client->pers.connected)
			continue;

		kills = ent->client->resp.score - sl->start_score;
		if (kills < 0) kills = 0;
		deaths = ent->client->resp.deposited - sl->start_deaths;
		if (deaths < 0) deaths = 0;
		survived = (ent->playing_ingame == TRUE && ent->health > 0) ? 1 : 0;
		if (winner == 1 || winner == 2)
			won = (sl->round_team == winner) ? 1 : -1;
		else
			won = 0;

		perf = KPX_Bal_ComputePerfCrash (kills, deaths, survived, won);
		KPX_Bal_RecordPerformance (&s_crash_bal, i, ent->client->pers.netname,
								   (JB_IsBot(ent) || KPX_Bal_IsBotName (ent->client->pers.netname)) ? 1 : 0,
								   perf, kills, deaths, survived, won, 0);
		recorded++;
	}

	if (recorded > 0)
		KPX_Bal_Save (&s_crash_bal);
}

void KPX_CrashBal_BetweenRounds (void)
{
	kpx_bal_player_t	list[KPX_BAL_MAX_SLOTS];
	edict_t				*ents[KPX_BAL_MAX_SLOTS];
	kpx_bal_result_t	res;
	edict_t				*ent;
	int					i, n = 0, n1 = 0, n2 = 0, swaps, mode;

	mode = sv_auto_balance ? (int)sv_auto_balance->value : 0;
	if (mode <= 0)
		return;
	if (mode == 1)
	{
		/* Per-map mode (default): balance once entering Round 1 of the map, never mid-match between rounds */
		if (s_crash_map_balanced || level.roundnum > 1)
			return;
	}

	if (!s_crash_bal.loaded)
		KPX_CrashBal_Init ();

	for_each_player (ent, i)
	{
		int slot = (int)(ent - g_edicts - 1);
		if (!ent->inuse || !ent->client || !ent->client->pers.connected)
			continue;
		if (ent->client->pers.team != 1 && ent->client->pers.team != 2)
			continue;
		if (n >= KPX_BAL_MAX_SLOTS)
			break;

		memset (&list[n], 0, sizeof(list[n]));
		list[n].slot = slot;
		list[n].name = ent->client->pers.netname;
		list[n].team = ent->client->pers.team;
		list[n].is_bot = (JB_IsBot(ent) || KPX_Bal_IsBotName (ent->client->pers.netname)) ? 1 : 0;
		ents[n] = ent;
		if (ent->client->pers.team == 1)
			n1++;
		else
			n2++;
		n++;
	}

	if (n < 2)
		return;
	if (mode == 1)
	{
		if (n1 <= 0 || n2 <= 0)
			return;
		s_crash_map_balanced = true;
	}

	swaps = KPX_Bal_ComputeBalance (&s_crash_bal, list, n, &res);
	if (swaps <= 0)
		return;

	for (i = 0; i < n; i++)
	{
		char userinfo[MAX_INFO_STRING];
		if (!list[i].swapped)
			continue;
		ent = ents[i];
		ent->client->pers.team = list[i].team;
		ent->crashType = CRASH_NORMAL;
		ent->pastVIP = FALSE;
		ent->skins[0] = 0;
		ent->move_frame = 0;
		if (JB_IsBot(ent))
		{
			jb_bot_t *jb = JB_GetBot(ent);
			if (jb)
			{
				const char *skin = JB_GetPersonaSkin(&jb->profile, list[i].team);
				jb->desired_team = list[i].team;
				if (skin && skin[0])
					Info_SetValueForKey(ent->client->pers.userinfo, "skin", (char *)skin);
			}
		}
		memcpy (userinfo, ent->client->pers.userinfo, sizeof(userinfo));
		ClientUserinfoChanged (ent, userinfo);
		gi.bprintf (PRINT_HIGH, "Auto-balance: moved %s to %s\n",
					ent->client->pers.netname, team_names[list[i].team]);
		if (!list[i].is_bot)
		{
			char pkt[128];
			Com_sprintf (pkt, sizeof(pkt), "\x7fp autobal %d %s\n", list[i].team, team_names[list[i].team]);
			gi.WriteByte (svc_stufftext);
			gi.WriteString (pkt);
			gi.unicast (ent, true);
			gi.centerprintf (ent, "Auto-balanced to %s\n", team_names[list[i].team]);
		}
	}
}

void KPX_CrashBal_OnLevelExit (void)
{
	s_crash_round_active = false;
	if (s_crash_bal.dirty)
		KPX_Bal_Save (&s_crash_bal);
}

void MatchStart()  // start the match
{
	KPX_CrashBal_BetweenRounds ();

	// snap - pick according to map VIP/BOMB
	if(level.crash_gametype == VIP_MAP)
		Assign_VIP();
	else if(level.crash_gametype == BOMB_MAP)
		Assign_BOMBHOLDER();
	// remove any dropped weapons/items from the map
	if(level.num_ent_free > 0)
		free_dropped_ents();
		
	level.modeset = FINALCOUNT;
	level.startframe = level.framenum;


}


void SpawnPlayers ()  // Same idea but 1 player per team
{
	edict_t		*self;
	int			i;
	int			team1,team2;

	team1 = false;
	team2 = false;

	//spawn 2 players
	for_each_player (self,i)
	{
		if (self->client->resp.is_spawn)
			continue;

		if (!team1 && self->client->pers.team == 1)
		{
			self->playing_ingame = TRUE;
			ClientBeginDeathmatch(self);
			self->client->resp.is_spawn = true;
			team1 = true;
		}
		if (!team2 && self->client->pers.team == 2)
		{
			self->playing_ingame = TRUE;
			ClientBeginDeathmatch(self);
			self->client->resp.is_spawn = true;
			team2 = true;
		}

		if (team1 && team2)
			break;
	}

	if (!team1 && !team2)
		level.is_spawn = true;
}

void Start_Match () // Starts the match
{
	edict_t		*self, *vip = NULL;
	int			i;

	level.startframe = level.framenum;
	level.modeset = STARTINGMATCH;
	level.is_spawn = false;
	for_each_player(self,i)
	{
/*		if(self->crashType == CRASH_NORMAL)
			gi.centerprintf(self,"round %d has started!\n", level.roundnum);*/ // MH: removed because centerprintf clears all other text from screen
		self->client->resp.is_spawn = false;
		self->client->resp.enterframe = level.framenum;
		KPX_CrashKickAirlockClear (self);
		// MH: clear round result message from screen
		if (self->client->showscores >= SCORE_ROUNDEND)
		{
			self->client->showscores = NO_SCOREBOARD;
			self->client->resp.scoreboard_frame = 0;
		}
		// MH: check if VIP/bomber
		if (self->crashType)
			vip = self;
		// KPX: immediately hide lingering dead player bodies from the previous round
		// before SpawnPlayers() staggers respawns across multiple ticks.
		if (self->deadflag)
		{
			self->svflags |= SVF_NOCLIENT;
			self->solid = SOLID_NOT;
			self->takedamage = DAMAGE_NO;
			self->s.modelindex = 0;
			self->s.num_parts = 0;
			self->s.effects = 0;
			self->s.sound = 0;
			gi.unlinkentity (self);
		}
		// KPX: notify KPX clients of round start so client-side ragdolls/synthetic corpses purge immediately
		if (!JB_IsBot(self) && self->client->pers.kpx_client)
		{
			gi.WriteByte (svc_stufftext);
			gi.WriteString (va ("\x7fp cround %d\n", level.roundnum));
			gi.unicast (self, true);
		}
	}
	// MH: show VIP/bomber
	if (vip)
		gi.bprintf (PRINT_HIGH, "Round %d has started, %s %s\n", level.roundnum, vip->client->pers.netname, vip->crashType == CRASH_BOMBHOLDER ? "has the bomb" : "is the VIP");

	// MH: reset doors
	for (self=NULL; self=G_Find(self, FOFS(classname), "func_door");)
	{
		self->activate_flags &= ~(ACTIVATE_STEALTH_OPEN | ACTIVATE_PULL_OPEN | ACTIVATE_PULLED_THIS_SWING);
		if (self->moveinfo.state == STATE_TOP || self->moveinfo.state == STATE_UP)
			door_go_down(self);
	}
	for (self=NULL; self=G_Find(self, FOFS(classname), "func_door_rotating");)
	{
		self->activate_flags &= ~(ACTIVATE_STEALTH_OPEN | ACTIVATE_PULL_OPEN | ACTIVATE_PULLED_THIS_SWING);
		if (self->moveinfo.state == STATE_TOP || self->moveinfo.state == STATE_UP)
			door_go_down(self);
	}

//CDEATH - Reset lifts
	for (self = NULL; self = G_Find(self, FOFS(classname), "func_lift");)
	{
		int sound_middle = self->moveinfo.sound_middle; // MH: preserve sound
		memset(&self->moveinfo, 0, sizeof(self->moveinfo));
		self->moveinfo.sound_middle = sound_middle;
		VectorClear(self->velocity);
		VectorClear(self->avelocity);
		self->activator = NULL;

		self->spawnflags = self->health_threshold;
		self->target = self->health_target;
		if (self->target)
		{
			st.noise = NULL;
			SP_func_lift(self);
		}
	}

	// MH: reset triggers
//	for (self = NULL; self = G_Find(self, FOFS(classname), "trigger_multiple");)
//		self->nextthink = 0;

//CDEATH - Reset triggers
	for (self = NULL; self = G_Find(self, FOFS(classname), "trigger_multiple");)
	{
		self->nextthink = 0;
		self->activator = NULL;
		SP_trigger_multiple(self);
	}

	// MH: reset trains
	for (self=NULL; self=G_Find(self, FOFS(classname), "func_train");)
	{
		int sound_middle = self->moveinfo.sound_middle;
		memset(&self->moveinfo, 0, sizeof(self->moveinfo));
		self->moveinfo.sound_middle = sound_middle;
		VectorClear(self->velocity);
		VectorClear(self->avelocity);
		self->activator = NULL;
		self->target_ent = NULL;
		self->spawnflags = self->health_threshold;
		self->target = self->health_target;
		if (self->target)
		{
			st.noise = NULL;
			SP_func_train(self);
		}
	}

//CDEATH - func_train_rotating
	for (self = NULL; self = G_Find(self, FOFS(classname), "func_train_rotating");)
	{
		int sound_middle = self->moveinfo.sound_middle; // MH: preserve sound
		memset(&self->moveinfo, 0, sizeof(self->moveinfo));
		self->moveinfo.sound_middle = sound_middle;
		VectorClear(self->velocity);
		VectorClear(self->avelocity);
		self->activator = NULL;
		self->target_ent = NULL; // MH: reset target
		self->spawnflags = self->health_threshold;
		self->target = self->health_target;
		if (self->target)
		{
			st.noise = NULL;
			SP_func_train_rotating(self);
		}
	}

	// MH/KPX: remove all previous-round bodies and lingering gibs/flames cleanly
	level.body_que = 0;
	for (i = 0; i < BODY_QUEUE_SIZE; i++)
	{
		self = &g_edicts[(int)maxclients->value + i + 1];
		self->svflags |= SVF_NOCLIENT;
		self->solid = SOLID_NOT; // 0.6d: stop shooting corpses that don't exist
		if (!crash_fix_corpses || crash_fix_corpses->value)
		{
			self->takedamage = DAMAGE_NO;
			self->movetype = MOVETYPE_NONE;
			self->think = NULL;
			self->nextthink = 0;
			self->die = NULL;
			self->deadflag = DEAD_NO;
			self->s.modelindex = 0;
			self->s.num_parts = 0;
			memset (self->s.model_parts, 0, sizeof(self->s.model_parts));
			self->s.skinnum = 0;
			self->s.frame = 0;
			self->s.effects = 0;
			self->s.renderfx = 0;
			self->s.renderfx2 = 0;
			self->s.sound = 0;
			self->s.event = 0;
			gi.unlinkentity (self);
		}
	}
	for (i = (int)maxclients->value + BODY_QUEUE_SIZE + 1; i < globals.num_edicts; i++)
	{
		self = &g_edicts[i];
		if (!self->inuse)
			continue;
		if ((self->s.effects & EF_GIB)
			|| ((self->s.effects & EF_FLAMETHROWER) && self->movetype == MOVETYPE_TOSS && self->think == G_FreeEdict))
		{
			G_FreeEdict (self);
		}
	}

	JB_CrashOnRoundStart ();
}


void CrashRoundRestart () // end of the match
{

	level.modeset = PUBLICROUNDSETUP;
	level.startframe = level.framenum;

}

void CheckAllPlayersSpawned () // when starting a match this function is called until all the players are in the game
{
	int		i;
	edict_t	*doot;
	int     team1=0;
	int		team2=0;

	SpawnPlayers ();

	if ((level.is_spawn) && (level.modeset == STARTINGMATCH)){
		// snap - moved these from matchstart(), was causing problem methinks
		level.roundover = FALSE;
		level.defused = FALSE;
		level.matchend_msg = FALSE;
		level.bomb_activated = FALSE;
		// snap, new breakable prop respawning code
		if(level.num_ent_respawn > 0){
			respawn_breakables();
		}

		for_each_player (doot,i)
		{
			if(doot->client->pers.team == 1 && doot->playing_ingame == TRUE)
				team1++;
			else if(doot->client->pers.team == 2 && doot->playing_ingame == TRUE)
				team2++;
		}

		if(team1 > 0 && team2 > 0)
		{
			level.modeset = MATCH;
			KPX_CrashBal_OnRoundStart ();
		}
		else{
			level.modeset = PRE_MATCH;
			gi.bprintf (PRINT_HIGH, "PREMATCH mode, game will start when each team has at least 1 player.\n");
		}
		// MH: trigger scoreboard updates
		for_each_player (doot,i)
			doot->client->resp.scoreboard_frame = 0;
	}
		
}

void CheckIdlePublicSetup () // snap, changed this function
{
	// HACK - FIXME
	if(level.roundnum == 0)
		level.roundnum++;

	MatchStart();

}


void CheckStartMatch () 
{
	Start_Match ();
}

// snap, new function, called when server is in PRE_MATCH state
void CheckRestartRound ()
{
	int			k;
	edict_t		*doot;
	int			team1ready = FALSE;
	int			team2ready = FALSE;
	int         dragons_numplayers_alive = 0;
	int         nikkis_numplayers_alive = 0;
	int         dragons_numplayers_dead = 0;
	int         nikkis_numplayers_dead = 0;
	int			clients=0;

	// if server settings are not defaults and empty after 50secs, reset it.
	if ( (strcmp(password->string, default_password) != 0) ||
		(strcmp(map_timelimit->string, default_map_timelimit) != 0) ||
		(strcmp(timelimit->string, default_timelimit) != 0)
		|| level.framenum > 0x100000) // MH: reset if map started a long time ago, before counters overflow
	{
		if(level.framenum > level.startframe + 500){
			for_each_player (doot,k){
				if (JB_IsBot(doot))
					continue;
				clients++;
			}
			if(clients == 0){
				JB_PopRestoreServerDefaults ();
				ResetServer();
				return;
			}
		}
	}	

	// if client triggers a win or loss, then start round over, don't give them a win though
	// 1 second delay before next round start on ROUND_RESTART
	// OR 7 sec delay on any other round start type
	if(level.roundover){
		if(!level.matchend_msg){
			gi.bprintf (PRINT_HIGH, "Restarting Round.\n");
			for_each_player (doot,k){
				doot->client->showscores = SCORE_R_RESTART;
				doot->client->resp.scoreboard_frame = 0; // MH: trigger scoreboard update instead of calling DeathmatchScoreboard
			}
			level.matchend_msg = TRUE;
		}
		if(level.framenum > level.round_end_frame + 60)
			CrashRoundRestart();	
		return;
	}

	for_each_player (doot,k)
	{
		if(doot->client->pers.team == 1){
			team1ready = TRUE;
			if(doot->playing_ingame == TRUE)
				dragons_numplayers_alive++;
			else
				dragons_numplayers_dead++;
		}
		else if(doot->client->pers.team == 2){
			team2ready = TRUE;
			if(doot->playing_ingame == TRUE)
				nikkis_numplayers_alive++;
			else
				nikkis_numplayers_dead++;
		}

	}
	// check for at least 1 player on each team, if so, then restart round
	// or, a team has all dead players
	if( (team1ready && team2ready) || (!dragons_numplayers_alive && dragons_numplayers_dead)
		|| (!nikkis_numplayers_alive && nikkis_numplayers_dead) ){
		level.round_end_frame = level.framenum;
		level.roundover = TRUE;
		level.roundover_type = ROUND_RESTART;
		return;
	}

}


void matchend_msg ()
{
	int			i;
	edict_t		*doot;

	switch(level.roundover_type)
	{
		case BOMB_DEFUSED:
			gi.bprintf(PRINT_HIGH, "Bomb Successfully Defused!\n" TEAM_NAME_1 " Wins Round %d!\n", level.roundnum);
			team_cash[1]++;
			UPDATESCORE
			break;
		case VIP_ESCAPED:
			gi.bprintf(PRINT_HIGH, "VIP Escaped!\n" TEAM_NAME_1 " Wins Round %d!\n", level.roundnum);
			team_cash[1]++;
			UPDATESCORE
			break;
		case VIP_LEFT:
			gi.bprintf (PRINT_HIGH, "VIP Left The Game!\nRound %d is a Tie!\n", level.roundnum);
			break;
		case TARGET_BOMBED:
			gi.bprintf(PRINT_HIGH, "Target Successfully Bombed!\n" TEAM_NAME_2 " Wins Round %d!\n", level.roundnum);
			team_cash[2]++;
			UPDATESCORE
			break;
		case VIP_KILLED:
			gi.bprintf(PRINT_HIGH, "VIP Was Killed!\n" TEAM_NAME_2 " Wins Round %d!\n", level.roundnum);
			team_cash[2]++;
			UPDATESCORE
			break;
		case TIMELIMIT_HIT_VIP:
			gi.bprintf (PRINT_HIGH, "Timelimit hit.\n");
			gi.bprintf(PRINT_HIGH, "VIP Did Not Escape!\n" TEAM_NAME_2 " Wins Round %d!\n", level.roundnum);
			team_cash[2]++;
			UPDATESCORE
			break;
		case TIMELIMIT_HIT_BOM:
			gi.bprintf (PRINT_HIGH, "Timelimit hit.\n");
			gi.bprintf(PRINT_HIGH, "Target Not Successfully Bombed!\n" TEAM_NAME_1 " Wins Round %d!\n", level.roundnum);
			team_cash[1]++;
			UPDATESCORE
			break;
		case TEAM_1_DEAD:
			gi.bprintf(PRINT_HIGH, TEAM_NAME_2 " Destroyed The " TEAM_NAME_1 "!\n" TEAM_NAME_2 " Wins Round %d!\n", level.roundnum);
			team_cash[2]++;
			UPDATESCORE
			break;
		case TEAM_2_DEAD:
			gi.bprintf(PRINT_HIGH, TEAM_NAME_1 " Eliminated The " TEAM_NAME_2 "!\n" TEAM_NAME_1 " Wins Round %d!\n", level.roundnum);
			team_cash[1]++;
			UPDATESCORE
			break;
		case BOTH_TEAMS_DEAD:
			gi.bprintf (PRINT_HIGH, "The Last Player On Both Teams Died!\nThere is a Tie!\n");
			break;
		default:
			break;
	}

	for_each_player (doot,i){
		doot->client->showscores = SCORE_ROUNDEND;
		doot->client->resp.scoreboard_frame = 0; // MH: trigger scoreboard update instead of calling DeathmatchScoreboard
	}

	{
		int bal_winner = 0;
		switch (level.roundover_type)
		{
			case BOMB_DEFUSED:
			case VIP_ESCAPED:
			case TEAM_2_DEAD:
				bal_winner = 1;
				break;
			case TARGET_BOMBED:
			case VIP_KILLED:
			case TEAM_1_DEAD:
				bal_winner = 2;
				break;
			case TIMELIMIT_HIT_VIP:
				bal_winner = 2;
				break;
			case TIMELIMIT_HIT_BOM:
				bal_winner = 1;
				break;
			default:
				break;
		}
		KPX_CrashBal_OnRoundEnd (bal_winner);
	}

	JB_CrashOnRoundEnd (level.roundover_type);

}
//snap, changed this function
void CheckEndMatch () // check if time,frag,cash limits have been reached in a match
{
	int			k,l;
	int			total_players_inserver = 0;
	edict_t		*doot;
	int         dragons_numplayers_alive = 0;
	int         nikkis_numplayers_alive = 0;

	// MH: start map timer
	if (!level.map_startframe)
		level.map_startframe = level.framenum;

	if(level.roundover){
		if(!level.matchend_msg){
			matchend_msg();
			level.matchend_msg = TRUE;
		}

		// MH: play a sound message from winning team
		if (level.framenum == level.round_end_frame + 10)
		{
			int winner = 0;
			switch (level.roundover_type)
			{
				case BOMB_DEFUSED:
				case VIP_ESCAPED:
				case TEAM_2_DEAD:
					winner = 1;
					break;
				case TARGET_BOMBED:
				case VIP_KILLED:
				case TEAM_1_DEAD:
					winner = 2;
					break;
				case TIMELIMIT_HIT_VIP:
					winner = 2;
					break;
				case TIMELIMIT_HIT_BOM:
					winner = 1;
					break;
			}
			if (winner)
				gi.sound(g_edicts, CHAN_AUTO, gi.soundindex(va("radio_%s/yes.wav", winner == 1 ? "crash" : "gang")), 1, ATTN_NONE, 0);
		}

		if(level.framenum > level.round_end_frame + 60){
			level.roundnum++;
			CrashRoundRestart();
		}
		return;
	}

	if(level.framenum == level.startframe + Crash_RoundHoldFrames ()){ // Pre-round spawn hold end
		for_each_player (doot,l)
		{
			if(doot->playing_ingame == TRUE){
				gi.cprintf(doot, PRINT_CHAT, "RADIO: Let's go\n");
				if (doot->client->pers.team == 1)				
					RadioSound(doot, "radio_crash/letsgo.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				else
					RadioSound(doot, "radio_gang/letsgo.wav"); // MH: use svc_sound instead of svc_stufftext to play it
			}
		}
	}

	if (level.defused)
	{
		level.round_end_frame = level.framenum;
		level.roundover = TRUE;
		level.roundover_type = BOMB_DEFUSED;
		return;
	}

	for_each_player (doot,k)
	{
		/* Count player alive while playing_ingame and either alive or within standard 1.0s post-death grace window
		 * (keeps human 2.5s 3P death cam symmetric with 1.0s bot death transition for simultaneous-kill checks) */
		if(doot->playing_ingame == TRUE && (!doot->deadflag || level.time <= doot->client->respawn_time))
		{
			switch(doot->client->pers.team)
			{
				case 1:
					dragons_numplayers_alive++;
					break;
				case 2:
					nikkis_numplayers_alive++;
					break;
				default:
					break;
			}
		}
		total_players_inserver++;
	}

	if(!dragons_numplayers_alive && nikkis_numplayers_alive)
	{
		level.round_end_frame = level.framenum;
		level.roundover = TRUE;
		level.roundover_type = TEAM_1_DEAD;
		return;
	}
	else if(!dragons_numplayers_alive && !nikkis_numplayers_alive)
	{
		level.round_end_frame = level.framenum;
		level.roundover = TRUE;
		if (level.bomb_activated && !level.defused)
			level.roundover_type = TEAM_1_DEAD;
		else
			level.roundover_type = BOTH_TEAMS_DEAD;
		return;
	}
	else if(level.bomb_activated){
		return;
	}
	else if(dragons_numplayers_alive && !nikkis_numplayers_alive && !level.vip_must_escape) // MH: check if VIP must escape to win
	{
		level.round_end_frame = level.framenum;
		level.roundover = TRUE;
		level.roundover_type = TEAM_2_DEAD;
		return;
	}
	else if(timelimit->value && level.framenum > (level.startframe + ((int)timelimit->value) * 600 - 1)) // MH: allow no time limit
	{
		level.round_end_frame = level.framenum;
		level.roundover = TRUE;
		if (level.crash_gametype == VIP_MAP)
			level.roundover_type = TIMELIMIT_HIT_VIP;
		else
			level.roundover_type = TIMELIMIT_HIT_BOM;
		return;
	}

}

void CheckVote() // check the timelimit for an admin or map vote
{
	// MH: 30s warning (fixed 0.6d typo: level.framenum == level.voteframe + 600)
	if (level.framenum == (level.voteframe + 600))
		gi.bprintf(PRINT_HIGH, "30 seconds left for voting\n");
	else if (level.framenum >= (level.voteframe + 900)) // MH: reduced from 1200
	{
		switch (level.voteset)
		{
			case VOTE_ON_ADMIN:
				gi.bprintf(PRINT_HIGH, "The request for admin has failed\n");
				break;
			// MH: map vote
			case VOTE_ON_MAP:
				gi.bprintf(PRINT_HIGH, "The request for a map change has failed\n");
				break;
			case VOTE_ON_BOTS:
				JB_VoteAnnounceFailed (true);
				break;
		}
		level.voteset = NO_VOTES;
	}
}

int	CheckNameBan (char *name)
{
	char n[64];
	int i;

	strncpy(n, name, sizeof(n) - 1);
	n[sizeof(n) - 1] = 0;
	kp_strlwr(n);
	for (i=0;i<num_netnames;i++) {
		if (strstr(n,netname[i].value))
			return true;
	}
	return false;
}

int	CheckPlayerBan (char *userinfo)
{
	char	*value;
	int		i,j;
	int		isSame;

	value = Info_ValueForKey (userinfo, "name");
	if (CheckNameBan(value))
		return true;

	value = Info_ValueForKey (userinfo, "ip");
	for (i=0;i<num_ips;i++) {
		isSame = true;
		j = 0;
		while ((isSame) && (value[j] != '\0') && (value[j] != ':'))
		{		
			if (ip[i].value[j] != value[j])
				isSame = false;
			j++;
		}
		if (isSame)
			return true;
	}

	return false;
}

// MH: map voting
void SetupMapVote()
{
	int		i, j, k;
	int		unique;
	int		selection;

	vote_winner = 0;

	// find current map index
	vote_set[0] = -1;
	for (i = 0; i < num_maps; i++)
	{
		if (Q_stricmp(maplist[i], level.mapname) == 0)
		{
			vote_set[0] = i;
			break;
		}
	}

	if (num_maps < 9) // less than 9 maps found, just display them all
	{
		i = vote_set[0];
		for (j = 1; j <= num_maps; j++)
		{
			i++;
			if (i == num_maps)
				i = 0;
			vote_set[j] = i;
		}
		num_vote_set = num_maps;
	}
	else
	{
		for (i = 1; i < 9; i++)
		{
			do
			{
				selection = rand() % num_maps;
				unique = true;
				for (k = 0; k < i; k++)
					if (selection == vote_set[k])
					{
						unique = false;
						break;
					}
			} while (!unique);
			vote_set[i] = selection;
		}
		num_vote_set = 8;
	}
}

// MH: check the timelimit for voting next level/start next map
void CheckEndVoteTime()
{
	int		i, count = 0, votes[9];

	if (vote_winner)
	{
		if (level.framenum > (level.startframe + 310))
			level.exitintermission = true;
		return;
	}

	memset(&votes, 0, sizeof(votes));

	for (i = 1; i <= maxclients->value; i++)
	{
		edict_t	*ent = g_edicts + i;
		if (ent->client->pers.connected && !JB_IsBot(ent))
		{
			if (ent->inuse)
				votes[ent->client->mapvote]++;
		}
	}

	if (level.framenum >= (level.startframe + 300))
	{
		vote_winner = 1;
		for (i = 2; i <= num_vote_set; i++)
		{
			if (votes[i] > votes[vote_winner])
				vote_winner = i;
		}
		level.changemap = maplist[vote_set[vote_winner]];
	}
}
