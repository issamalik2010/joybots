#ifndef GAME_INCLUDE
#include "g_local.h"
#endif
#include "bot/jb_bot.h"

void SP_func_explosive(edict_t *self);

// =================================================
//   crash_main.c
//     Main functions used in the mod.
//   -SnaP
// =================================================

void apply_kick (edict_t *ent, int amount){
	int i;
	int kickamt;
	int amt;

	if(amount == 0)
		return;

	amt = amount;

	if(amt > 3)
		amt = 3;

	if (sv_no_weapon_rng && sv_no_weapon_rng->value)
	{
		int max_k = amt - 1;
		int seq = ent->client ? ent->client->kpx_burst_shot : 0;
		if (max_k <= 0)
		{
			ent->client->kick_angles[0] = 0;
			ent->client->kick_angles[1] = 0;
			ent->client->kick_angles[2] = 0;
			return;
		}
		ent->client->kick_angles[0] = -((seq & 1) ? max_k : (max_k > 1 ? max_k - 1 : 1));
		ent->client->kick_angles[1] = ((seq & 1) ? 1 : -1) * ((seq & 2) ? max_k : 1);
		ent->client->kick_angles[2] = ((seq & 2) ? 1 : -1) * (max_k > 1 ? 1 : 0);
		return;
	}
	
	for(i=0; i<=2; i++){
		kickamt = rand()%amt;
		if(rand()%2)
			kickamt *= -1;
		ent->client->kick_angles[i] = kickamt;
	}
}


// *************************************************
//   snap, begin new respawn_breakables functions
// *************************************************

// this function will respawn a pushable chair
void respawn_chair (edict_t *self)
{
	// move the item back to where it's supposed to be if it was moved
	int temp;
	for(temp = 0; temp < 3; temp++){
		if(self->s.origin[temp] != self->map_origin[temp])
			self->s.origin[temp] = self->map_origin[temp];
	}
	VectorCopy(self->s.origin, self->save_avel);

	// reset everything else and make it visible
	self->solid = SOLID_BBOX;
	self->movetype = MOVETYPE_STEP;
	self->svflags &= ~SVF_NOCLIENT;
	self->takedamage = DAMAGE_YES;
	self->health = self->max_health;
	self->think = M_droptofloor;
	self->nextthink = level.time + 2 * FRAMETIME;

}

// this function will respawn a func_explosive ent
void respawn_funcexp (edict_t *self)
{
	self->svflags &= ~SVF_NOCLIENT;
	SP_func_explosive(self); // MH: full func_explosive reset
}

// this function will respawn an ammobox
void respawn_ammobox (edict_t *self)
{

	self->solid = SOLID_BBOX;
	self->movetype = MOVETYPE_NONE;
	self->svflags &= ~SVF_NOCLIENT;
	self->takedamage = DAMAGE_YES;
	self->health = self->max_health;

}

// relocks the door
void respawn_triggerunlock (edict_t *self){
	self->key = -1;
}

// this function will respawn broken breakable props
void respawn_breakables ()
{
	int i;

	for(i = 1; i <= level.num_ent_respawn; i++){
		switch(level.ent_to_respawn[i].ent_type)
		{
			case FUNCEXP:
				respawn_funcexp (level.ent_to_respawn[i].ent);
//				gi.dprintf ("respawning FUNCEXP entity. item number %d\n", i);
				break;
			case CHAIR:
				respawn_chair (level.ent_to_respawn[i].ent);
//				gi.dprintf ("respawning CHAIR entity. item number %d\n", i);
				break;
			case AMMOBOX:
				respawn_ammobox (level.ent_to_respawn[i].ent);
//				gi.dprintf ("respawning AMMOBOX entity. item number %d\n", i);
				break;
			case UNLOCK:
				respawn_triggerunlock (level.ent_to_respawn[i].ent);
//				gi.dprintf ("respawning UNLOCK entity. item number %d\n", i);
				break;
			default:
				break;
		}

	}

	level.num_ent_respawn = 0;
}


// adds entity to end of array
void add_ent_to_array(edict_t *thing){
	level.ent_to_free[++level.num_ent_free].ent = thing;
	thing->freenum = level.num_ent_free;	
}


// removes the entity from the ent to free array
// this is done when freeedict is called on the 
// ent before the entire array is freed
void remove_ent_from_array(edict_t *thing){

	int i;

	for(i=thing->freenum; i < level.num_ent_free; i++){
		level.ent_to_free[i].ent = level.ent_to_free[i+1].ent;
		level.ent_to_free[i].ent->freenum = i;
	}

	level.num_ent_free--;
}


// this freeedict doesnt do the ent_to_free array checking
void G_FreeEdict_2 (edict_t *ed)
{
	// Ridah, fixes Rockets crashing SR1
	if (ed->character_index)
		level.characters[ed->character_index] = NULL;

	gi.unlinkentity (ed);		// unlink from world

	if ((ed - g_edicts) <= (maxclients->value + BODY_QUEUE_SIZE))
	{
//		gi.dprintf("tried to free special edict\n");
		return;
	}

	memset (ed, 0, sizeof(*ed));
	ed->classname = "freed";
	ed->freetime = level.time;
	ed->inuse = false;
	ed->freenum = 0;
}


void free_dropped_ents ()
{
	int i;

	// array pos 0 is always not used
	for(i = 1; i <= level.num_ent_free; i++){
//		// snap, for debug purposes
//		gi.bprintf(PRINT_HIGH,"free dropped edict classname: %s\n", level.ent_to_free[i].ent->classname);
		G_FreeEdict_2(level.ent_to_free[i].ent);
	}

	level.num_ent_free = 0;
}

// *************************************************
//   snap, end new respawn_breakables functions
// *************************************************

// snap, this function will pick a new VIP
void Assign_VIP()
{
	edict_t	*doot;
	int i;
	int human_team1 = 0;
	int eligible_count = 0;
	int eligible_past = 0;
	qboolean restrict_to_humans;

	// reset all players and count active human players on team 1
	for_each_player (doot,i)
	{
		if(doot->client->pers.team == 1){
			if (!JB_IsBot(doot))
				human_team1++;
		}
		else{
			doot->pastVIP = FALSE;
		}
		doot->crashType = CRASH_NORMAL;  // reset all players
	}

	// If jb_crash_bot_vip == 0 and at least 1 human is on Crash Squad, restrict VIP to humans.
	// If only bots are on Crash Squad (human_team1 == 0), allow bots so every round has a VIP.
	restrict_to_humans = (jb_crash_bot_vip && !jb_crash_bot_vip->value && human_team1 > 0) ? true : false;

	for_each_player (doot,i)
	{
		if(doot->client->pers.team != 1)
			continue;
		if(restrict_to_humans && JB_IsBot(doot))
			continue;
		eligible_count++;
		if(doot->pastVIP == TRUE)
			eligible_past++;
	}

	// reset eligible players' past VIP status if every eligible candidate has been VIP already
	if(eligible_count > 0 && eligible_count == eligible_past){
		for_each_player (doot,i)
		{
			if(doot->client->pers.team != 1)
				continue;
			if(restrict_to_humans && JB_IsBot(doot))
				continue;
			doot->pastVIP = FALSE;
		}
	}

	// figure out who we need to assign VIP status to, and do it
	for_each_player (doot,i)
	{
		if(doot->client->pers.team != 1)
			continue;
		if(restrict_to_humans && JB_IsBot(doot))
			continue;
		if(doot->pastVIP == FALSE){
			doot->crashType = CRASH_VIP;
			doot->pastVIP = TRUE;
//			gi.bprintf (PRINT_HIGH, "%s Is The VIP!\n", doot->client->pers.netname); // MH: displayed in Start_Match instead
			return;
		}
	}
}

// snap, this function will pick a new BOMBHOLDER
//		note: pastVIP is used to note if the client has been a bomber already on this map
void Assign_BOMBHOLDER()
{
	edict_t	*doot;
	int i;
	int human_team2 = 0;
	int eligible_count = 0;
	int eligible_past = 0;
	qboolean restrict_to_humans;

	// reset all players and count active human players on team 2
	for_each_player (doot,i)
	{
		if(doot->client->pers.team == 2){
			if (!JB_IsBot(doot))
				human_team2++;
		}
		else{
			doot->pastVIP = FALSE;
		}
		doot->crashType = CRASH_NORMAL; // reset all players
	}

	// If jb_crash_bot_bomb == 0 and at least 1 human is on Mafia, restrict bomb carrier to humans.
	// If only bots are on Mafia (human_team2 == 0), allow bots so every round has a bomb carrier.
	restrict_to_humans = (jb_crash_bot_bomb && !jb_crash_bot_bomb->value && human_team2 > 0) ? true : false;

	for_each_player (doot,i)
	{
		if(doot->client->pers.team != 2)
			continue;
		if(restrict_to_humans && JB_IsBot(doot))
			continue;
		eligible_count++;
		if(doot->pastVIP == TRUE)
			eligible_past++;
	}

	// reset eligible players' past bomber status if every eligible candidate has held the bomb already
	if(eligible_count > 0 && eligible_count == eligible_past){
		for_each_player (doot,i)
		{
			if(doot->client->pers.team != 2)
				continue;
			if(restrict_to_humans && JB_IsBot(doot))
				continue;
			doot->pastVIP = FALSE;
		}
	}

	// figure out who we need to assign Bomber status to, and do it
	for_each_player (doot,i)
	{
		if(doot->client->pers.team != 2)
			continue;
		if(restrict_to_humans && JB_IsBot(doot))
			continue;
		if(doot->pastVIP == FALSE){
			doot->crashType = CRASH_BOMBHOLDER;
			doot->pastVIP = TRUE;
//			gi.bprintf (PRINT_HIGH, "%s Has The Bomb!\n", doot->client->pers.netname); // MH: displayed in Start_Match instead
			return;
		}
	}
}

int Crash_RoundHoldFrames (void)
{
	if (crash_round_hold && crash_round_hold->value != 0)
		return 30;
	return 10;
}

qboolean Crash_IsRoundHoldActive (void)
{
	if (level.modeset == STARTINGMATCH)
		return true;
	if (level.modeset == MATCH)
	{
		if (!level.is_spawn)
			return true;
		if (level.framenum < level.startframe + Crash_RoundHoldFrames ())
			return true;
	}
	return false;
}
