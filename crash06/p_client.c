
#include "g_local.h"
#include "m_player.h"
#include "bot/jb_bot.h"
//#include "stdlog.h"	//	Standard Logging
//#include "gslog.h"	//	Standard Logging

#include "voice_bitch.h"
#include "voice_punk.h"

#include <stddef.h> // MH: needed for offsetof

#define NAME_CLASH_STR    "<Name Clash>"
#define NAME_BLANK_STR    "<No Name>"

void ClientUserinfoChanged (edict_t *ent, char *userinfo);

void SP_misc_teleporter_dest (edict_t *ent);

//
// Gross, ugly, disgustuing hack section
//

// this function is an ugly as hell hack to fix some map flaws
//
// the coop spawn spots on some maps are SNAFU.  There are coop spots
// with the wrong targetname as well as spots with no name at all
//
// we use carnal knowledge of the maps to fix the coop spot targetnames to match
// that of the nearest named single player spot

static void SP_FixCoopSpots (edict_t *self)
{
	edict_t	*spot;
	vec3_t	d;

	spot = NULL;

	while(1)
	{
		spot = G_Find(spot, FOFS(classname), "info_player_start");
		if (!spot)
			return;
		if (!spot->targetname)
			continue;
		VectorSubtract(self->s.origin, spot->s.origin, d);
		if (VectorLength(d) < 384)
		{
			if ((!self->targetname) || Q_stricmp(self->targetname, spot->targetname) != 0)
			{
//				gi.dprintf("FixCoopSpots changed %s at %s targetname from %s to %s\n", self->classname, vtos(self->s.origin), self->targetname, spot->targetname);
				self->targetname = spot->targetname;
			}
			return;
		}
	}
}

// now if that one wasn't ugly enough for you then try this one on for size
// some maps don't have any coop spots at all, so we need to create them
// where they should have been

static void SP_CreateCoopSpots (edict_t *self)
{
	edict_t	*spot;

	if(Q_stricmp(level.mapname, "security") == 0)
	{
		spot = G_Spawn();
		spot->classname = "info_player_coop";
		spot->s.origin[0] = 188 - 64;
		spot->s.origin[1] = -164;
		spot->s.origin[2] = 80;
		spot->targetname = "jail3";
		spot->s.angles[1] = 90;

		spot = G_Spawn();
		spot->classname = "info_player_coop";
		spot->s.origin[0] = 188 + 64;
		spot->s.origin[1] = -164;
		spot->s.origin[2] = 80;
		spot->targetname = "jail3";
		spot->s.angles[1] = 90;

		spot = G_Spawn();
		spot->classname = "info_player_coop";
		spot->s.origin[0] = 188 + 128;
		spot->s.origin[1] = -164;
		spot->s.origin[2] = 80;
		spot->targetname = "jail3";
		spot->s.angles[1] = 90;

		return;
	}
}


/*QUAKED info_player_start (1 0 0) (-16 -16 -24) (16 16 48)
The normal starting point for a level.
*/
void SP_info_player_start(edict_t *self)
{

	extern void Show_Help (void);
	
	if (!(deathmatch->value))
	{
		if (	!strcmp(level.mapname, "sr1") 
			||	!strcmp(level.mapname, "pv_h")
			||	!strcmp(level.mapname, "sy_h")
			||	!strcmp(level.mapname, "steel1")
			||	!strcmp(level.mapname, "ty1")
			||	!strcmp(level.mapname, "rc1") )
		Show_Help ();
	}
	
	if (!coop->value)
		return;
	if(Q_stricmp(level.mapname, "security") == 0)
	{
		// invoke one of our gross, ugly, disgusting hacks
		self->think = SP_CreateCoopSpots;
		self->nextthink = level.time + FRAMETIME;
	}
}

// snap, spawns for crash
void SP_info_crash_start(edict_t *self)
{
	level.num_info_crash_start++;
//	gi.bprintf (PRINT_HIGH, "num info_crash_start: %i\n", level.num_info_crash_start);
}
void SP_info_gang_start(edict_t *self)
{
	level.num_info_gang_start++;
//	gi.bprintf (PRINT_HIGH, "num info_gang_start: %i\n", level.num_info_gang_start);
}
// MH: new (0.6d)
void SP_info_vip_start(edict_t *self)
{
}


/*QUAKED info_player_deathmatch (1 0 1) (-16 -16 -24) (16 16 48)
potential spawning position for deathmatch games

  style - team # for Teamplay (1 or 2)
*/
void SP_info_player_deathmatch(edict_t *self)
{
	if (!deathmatch->value)
	{
		G_FreeEdict (self);
		return;
	}
//	SP_misc_teleporter_dest (self);
}

/*QUAKED info_player_coop (1 0 1) (-16 -16 -24) (16 16 48)
potential spawning position for coop games
*/

void SP_info_player_coop(edict_t *self)
{
/*
	if (!coop->value)
	{
		G_FreeEdict (self);
		return;
	}

  if((Q_stricmp(level.mapname, "jail2") == 0)   ||
	   (Q_stricmp(level.mapname, "jail4") == 0)   ||
	   (Q_stricmp(level.mapname, "mine1") == 0)   ||
	   (Q_stricmp(level.mapname, "mine2") == 0)   ||
	   (Q_stricmp(level.mapname, "mine3") == 0)   ||
	   (Q_stricmp(level.mapname, "mine4") == 0)   ||
	   (Q_stricmp(level.mapname, "lab") == 0)     ||
	   (Q_stricmp(level.mapname, "boss1") == 0)   ||
	   (Q_stricmp(level.mapname, "fact3") == 0)   ||
	   (Q_stricmp(level.mapname, "biggun") == 0)  ||
	   (Q_stricmp(level.mapname, "space") == 0)   ||
	   (Q_stricmp(level.mapname, "command") == 0) ||
	   (Q_stricmp(level.mapname, "power2") == 0) ||
	   (Q_stricmp(level.mapname, "strike") == 0))
	{
		// invoke one of our gross, ugly, disgusting hacks
		self->think = SP_FixCoopSpots;
		self->nextthink = level.time + FRAMETIME;
	}
*/
}


/*QUAKED info_player_intermission (1 0 1) (-16 -16 -24) (16 16 32)
The deathmatch intermission point will be at one of these
Use 'angles' instead of 'angle', so you can set pitch or roll as well as yaw.  'pitch yaw roll'
*/
void SP_info_player_intermission(edict_t *self)
{
}


//=======================================================================


void player_pain (edict_t *self, edict_t *other, float kick, int damage, int mdx_part, int mdx_subobject)
{
	// player pain is handled at the end of the frame in P_DamageFeedback
}


qboolean IsFemale (edict_t *ent)
{
//	char		*info;

	if (!ent->client)
		return false;

	if (ent->gender == GENDER_FEMALE)
		return true;
/*
	info = Info_ValueForKey (ent->client->pers.userinfo, "gender");
	if (info[0] == 'f' || info[0] == 'F')
		return true;
*/
	return false;
}

qboolean IsNeutral (edict_t *ent)
{
//	char		*info;

	if (!ent->client)
		return false;

	if (ent->gender == GENDER_NONE)
		return true;
/*
	info = Info_ValueForKey (ent->client->pers.userinfo, "gender");
	if (info[0] != 'f' && info[0] != 'F' && info[0] != 'm' && info[0] != 'M')
		return true;
*/
	return false;
}

static void KPX_PrintKillerStats (edict_t *victim, edict_t *attacker)
{
	qboolean	show_health;
	qboolean	show_armor;
	gitem_t		*it;
	int			head_val = 0, body_val = 0, legs_val = 0;
	const char	*head_tag = NULL, *body_tag = NULL, *legs_tag = NULL;
	int			has_armor = 0;
	int			hp;
	char		buf[256];
	size_t		pos;

	if (!victim || !victim->client || !attacker || !attacker->client || victim == attacker)
		return;

	show_health = (sv_killer_health && sv_killer_health->value != 0.0f) ? true : false;
	show_armor = (sv_killer_armor && sv_killer_armor->value != 0.0f) ? true : false;
	if (!show_health && !show_armor)
		return;

	hp = (attacker->health > 0) ? attacker->health : 0;

	if (show_armor)
	{
		it = FindItem ("Helmet Armor Heavy");
		if (it && attacker->client->pers.inventory[ITEM_INDEX(it)] > 0)
		{
			head_val = attacker->client->pers.inventory[ITEM_INDEX(it)];
			head_tag = "HH";
		}
		else
		{
			it = FindItem ("Helmet Armor");
			if (it && attacker->client->pers.inventory[ITEM_INDEX(it)] > 0)
			{
				head_val = attacker->client->pers.inventory[ITEM_INDEX(it)];
				head_tag = "LH";
			}
		}

		it = FindItem ("Jacket Armor Heavy");
		if (it && attacker->client->pers.inventory[ITEM_INDEX(it)] > 0)
		{
			body_val = attacker->client->pers.inventory[ITEM_INDEX(it)];
			body_tag = "HB";
		}
		else
		{
			it = FindItem ("Jacket Armor");
			if (it && attacker->client->pers.inventory[ITEM_INDEX(it)] > 0)
			{
				body_val = attacker->client->pers.inventory[ITEM_INDEX(it)];
				body_tag = "LB";
			}
		}

		it = FindItem ("Legs Armor Heavy");
		if (it && attacker->client->pers.inventory[ITEM_INDEX(it)] > 0)
		{
			legs_val = attacker->client->pers.inventory[ITEM_INDEX(it)];
			legs_tag = "HL";
		}
		else
		{
			it = FindItem ("Legs Armor");
			if (it && attacker->client->pers.inventory[ITEM_INDEX(it)] > 0)
			{
				legs_val = attacker->client->pers.inventory[ITEM_INDEX(it)];
				legs_tag = "LL";
			}
		}

		has_armor = (head_tag || body_tag || legs_tag) ? 1 : 0;
	}

	if (show_health && !has_armor)
	{
		gi.cprintf (victim, PRINT_MEDIUM, "%s had %i health\n", attacker->client->pers.netname, hp);
		return;
	}
	if (!show_health && !has_armor)
		return;

	Com_sprintf (buf, sizeof(buf), "%s had ", attacker->client->pers.netname);
	if (show_health)
	{
		pos = strlen (buf);
		Com_sprintf (buf + pos, sizeof(buf) - pos, "+ %i", hp);
	}
	if (head_tag)
	{
		pos = strlen (buf);
		Com_sprintf (buf + pos, sizeof(buf) - pos, "%s%s %i", show_health ? "  " : "", head_tag, head_val);
	}
	if (body_tag)
	{
		pos = strlen (buf);
		Com_sprintf (buf + pos, sizeof(buf) - pos, "%s%s %i", (show_health || head_tag) ? "  " : "", body_tag, body_val);
	}
	if (legs_tag)
	{
		pos = strlen (buf);
		Com_sprintf (buf + pos, sizeof(buf) - pos, "%s%s %i", (show_health || head_tag || body_tag) ? "  " : "", legs_tag, legs_val);
	}

	gi.cprintf (victim, PRINT_MEDIUM, "%s\n", buf);
}

void ClientObituary (edict_t *self, edict_t *inflictor, edict_t *attacker)
{
	int			mod;
	char		*message;
	char		*message2;
	qboolean	ff;

	if (coop->value && attacker->client)
		meansOfDeath |= MOD_FRIENDLY_FIRE;

	if (deathmatch->value || coop->value)
	{
		qboolean sniper_hs = (meansOfDeath & MOD_SNIPER_HS) != 0;
		qboolean backstab = (meansOfDeath & MOD_BACKSTAB) != 0;
		ff = meansOfDeath & MOD_FRIENDLY_FIRE;
		mod = meansOfDeath & ~(MOD_FRIENDLY_FIRE | MOD_SNIPER_HS | MOD_BACKSTAB);
		message = NULL;
		message2 = "";

		// in realmode, track deaths
/*		if (dm_realmode->value && !teamplay->value)
			self->client->resp.deposited++;
		if (teamplay->value==4)
			self->client->resp.deposited++;*/
		if (mod!=MOD_RESTART && mod!=MOD_TELEFRAG && (teamplay->value==4
			|| (dm_realmode->value && !teamplay->value)))
			self->client->resp.deposited++;

		switch (mod)
		{
		case MOD_SUICIDE:
			message = "suicides";
			break;
		case MOD_FALLING:
			message = "cratered";
			break;
		case MOD_CRUSH:
			message = "was squished";
			break;
		case MOD_WATER:
			message = "sank like a rock";
			break;
		case MOD_SLIME:
			message = "melted";
			break;
		case MOD_LAVA:
			message = "does a back flip into the lava";
			break;
		case MOD_EXPLOSIVE:
		case MOD_BARREL:
			message = "blew up";
			break;
		case MOD_EXIT:
			message = "found a way out";
			break;
		case MOD_TARGET_LASER:
			message = "saw the light";
			break;
		case MOD_TARGET_BLASTER:
			message = "got blasted";
			break;
		case MOD_BOMB:
		case MOD_SPLASH:
		case MOD_TRIGGER_HURT:
			message = "was in the wrong place";
			break;
    // RAFAEL
		case MOD_GEKK:
		case MOD_BRAINTENTACLE:
			message = "that's gotta hurt";
			break;
    }
		if (attacker == self)
		{
      switch (mod)
			{
			case MOD_HELD_GRENADE:
				message = "tried to put the pin back in";
				break;
			case MOD_HG_SPLASH:
			case MOD_G_SPLASH:
				if (IsNeutral(self))
					message = "tripped on its own grenade";
				else if (IsFemale(self))
					message = "tripped on her own grenade";
				else
					message = "tripped on his own grenade";
				break;
			case MOD_R_SPLASH:
				if (IsNeutral(self))
					message = "blew itself up";
				else if (IsFemale(self))
					message = "blew herself up";
				else
					message = "blew himself up";
				break;
			case MOD_BFG_BLAST:
				message = "should have used a smaller gun";
				break;
			// RAFAEL 03-MAY-98
			case MOD_TRAP:
			 	message = "sucked into his own trap";
				break;
			case MOD_FLAMETHROWER:
				if (IsNeutral(self))
					message = "roasted itself";
				else if (IsFemale(self))
					message = "roasted herself";
				else
					message = "roasted himself";
				break;
			}
		}
		if (message)
		{
			gi.bprintf (PRINT_MEDIUM, "%s %s.\n", self->client->pers.netname, message);
			if ((deathmatch->value) && (mod != MOD_RESTART))
			{
				self->client->resp.score--;

/*				if ((int)teamplay->value == TM_GANGBANG) {
					team_cash[self->client->pers.team]--;
snap				UPDATESCORE
				}*/

			}
			self->enemy = NULL;
			return;
		}

		self->enemy = attacker;
		if (attacker && attacker->client)
		{
			if (backstab && attacker != self)
			{
				gi.bprintf (PRINT_MEDIUM, "%s was assassinated by %s\n", self->client->pers.netname, attacker->client->pers.netname);
				if (mod != MOD_RESTART && mod != MOD_TELEFRAG)
					KPX_PrintKillerStats (self, attacker);
				if ((deathmatch->value) && (mod != MOD_RESTART) && (mod != MOD_TELEFRAG))
				{
					if (ff)
						attacker->client->resp.score--;
					else
						attacker->client->resp.score++;
				}
				return;
			}
			if (sniper_hs && attacker != self)
			{
				gi.bprintf (PRINT_MEDIUM, "%s's head blown smoove off by %s\n", self->client->pers.netname, attacker->client->pers.netname);
				if (mod != MOD_RESTART && mod != MOD_TELEFRAG)
					KPX_PrintKillerStats (self, attacker);
				if ((deathmatch->value) && (mod != MOD_RESTART) && (mod != MOD_TELEFRAG))
				{
					if (ff)
						attacker->client->resp.score--;
					else
						attacker->client->resp.score++;
				}
				return;
			}
			switch (mod)
			{
			case MOD_BLACKJACK:
				message = "was mashed by";
				break;
			case MOD_CROWBAR:
				message = "was severely dented by";
				break;
			case MOD_PISTOL:
				message = "was busted by";
				message2 = "'s cap";
				break;
			case MOD_SILENCER:
				message = "was silenced by";
				break;
			case MOD_SHOTGUN:
				message = "accepted";
				message2 = "'s load";
				break;
/*			case MOD_MACHINEGUN:
				message = "bows to";
				message2 = "'s Tommygun";
				break;
			case MOD_FLAMETHROWER:
				message = "roasted in";
				message2 = "'s torch";
				break;*/
			case MOD_GRENADE:
				message = "fumbled";
				message2 = "'s grenade";
				break;
			case MOD_G_SPLASH:
				message = "was mortally wounded by";
				message2 = "'s shrapnel";
				break;
/*			case MOD_ROCKET:
				message = "was minced by";
				message2 = "'s rocket";
				break;
			case MOD_R_SPLASH:
				message = "couldn't escape";
				message2 = "'s blast";
				break;
*/			case MOD_TELEFRAG:
				message = "couldn't co-exist with";
				message2 = "";
				break;
			// JOSEPH 16-APR-99
/*			case MOD_BARMACHINEGUN:
				message = "was maimed by";
				message2 = "'s H.M.G.";
				break;
*/			// END JOSEPH
			//Sed new weaps
			case MOD_MP5:
				message = "bows to";
				message2 = "'s H-K Mp5";
				break;
			case MOD_UZI:
				message = "bows to";
				message2 = "'s UZI";
				break;
			case MOD_DESERT:
				message = "bows to";
				message2 = "'s desert eagle";
				break;
			//Sed new weaps end
			//snap
			case MOD_AWP:
				message = "was sniped by";
				message2 = "'s Arctic Warfare Super Magnum";
				break;
			case MOD_MSG90:
				message = "was sniped by";
				message2 = "'s H-K MSG90";
				break;
			case MOD_M4A1:
				message = "was fatally wounded by";
				message2 = "'s Colt m4a1 Carbine";
				break;
			case MOD_DRAG:
				message = "was fatally wounded by";
				message2 = "'s Dragunov";
				break;
			case MOD_FLAMETHROWER:
				message = "was cooked by";
				message2 = "'s molotov cocktail";
				break;
			}
			if (message)
			{
				gi.bprintf (PRINT_MEDIUM,"%s %s %s%s\n", self->client->pers.netname, message, attacker->client->pers.netname, message2);
				if (attacker != self && mod != MOD_RESTART && mod != MOD_TELEFRAG)
					KPX_PrintKillerStats (self, attacker);
				if ((deathmatch->value) && (mod != MOD_RESTART) && (mod != MOD_TELEFRAG))
				{
					if (ff)
					{
						attacker->client->resp.score--;

/*						if ((int)teamplay->value == TM_GANGBANG) {
							team_cash[attacker->client->pers.team]--;
snap						UPDATESCORE
						}*/
					}
					else
					{
						attacker->client->resp.score++;

/*						if ((int)teamplay->value == TM_GANGBANG) {
							team_cash[attacker->client->pers.team]++;
snap						UPDATESCORE
						}*/
					}
				}
				return;
			}
		}
	}

//	gi.bprintf (PRINT_MEDIUM,"%s died.\n", self->client->pers.netname);
	if ((deathmatch->value) && (mod != MOD_RESTART))
	{
		self->client->resp.score--;

/*		if ((int)teamplay->value == TM_GANGBANG) {
			team_cash[self->client->pers.team]--;
snap		UPDATESCORE
		}*/
	}
}


void Touch_Item (edict_t *ent, edict_t *other, cplane_t *plane, csurface_t *surf);
void Weapon_grenade_Fire(edict_t *ent, int speed); // MH: release a grenade
void Weapon_molotov_Fire(edict_t *ent, int speed); // MH: release a molotov

void TossClientWeapon (edict_t *self)
{
	gitem_t		*item;
	edict_t		*drop;
//	qboolean	quad;
	// RAFAEL
//	qboolean	quadfire;
//	float		spread;

	if (!deathmatch->value)
		return;	

	item = self->client->pers.weapon;
//	if (! self->client->pers.inventory[self->client->ammo_index] )
//		item = NULL;
//	if (item && (strcmp (item->pickup_name, "Blaster") == 0))
//		item = NULL;

//	if (!((int)(dmflags->value) & DF_QUAD_DROP))
//		quad = false;
//	else
//		quad = (self->client->quad_framenum > (level.framenum + 10));

	// RAFAEL
//	if (!((int)(dmflags->value) & DF_QUADFIRE_DROP))
//		quadfire = false;
//	else
//		quadfire = (self->client->quadfire_framenum > (level.framenum + 10));

	
//	if (item && quad)
//		spread = 22.5;
//	else if (item && quadfire)
//		spread = 12.5;
//	else
//		spread = 0.0;

	if (item)
	{
		// MH: don't drop a 2nd bomb when killed just after planting
		if (!strcmp(item->classname, "weapon_bomb") && G_Find(NULL, FOFS(classname), "weapon_bomb"))
			return;

		// MH: drop a primed grenade or molotov (stock Crash 0.6 frames)
		if (self->client->weaponstate == WEAPON_FIRING)
		{
			int nade_live_f = (crash_nade_sync && crash_nade_sync->value) ? 18 : 21;
			int nade_rel_f = 26;
			int molo_live_f = (crash_nade_sync && crash_nade_sync->value) ? 13 : 14;
			int molo_rel_f = 21;
			if (!strcmp(self->client->pers.weapon->pickup_name, "grenade") && self->client->ps.gunframe >= nade_live_f)
			{
				if (self->client->ps.gunframe <= nade_rel_f)
					Weapon_grenade_Fire(self, 50);
				return;
			}
			if (!strcmp(self->client->pers.weapon->pickup_name, "molotov") && self->client->ps.gunframe >= molo_live_f)
			{
				if (self->client->ps.gunframe <= molo_rel_f)
					Weapon_molotov_Fire(self, 50);
				return;
			}
		}

		self->client->v_angle[YAW];// -= spread;
		drop = Drop_Item (self, item);
		self->client->v_angle[YAW];// += spread;
		drop->spawnflags = DROPPED_PLAYER_ITEM;
	}

/*	if (quad)
	{
		self->client->v_angle[YAW] += spread;
		drop = Drop_Item (self, FindItemByClassname ("item_quad"));
		self->client->v_angle[YAW] -= spread;
		drop->spawnflags |= DROPPED_PLAYER_ITEM;

		drop->touch = Touch_Item;
		drop->nextthink = level.time + (self->client->quad_framenum - level.framenum) * FRAMETIME;
		drop->think = G_FreeEdict;
	}

	// RAFAEL
	if (quadfire)
	{
		self->client->v_angle[YAW] += spread;
		drop = Drop_Item (self, FindItemByClassname ("item_quadfire"));
		self->client->v_angle[YAW] -= spread;
		drop->spawnflags |= DROPPED_PLAYER_ITEM;

		drop->touch = Touch_Item;
		drop->nextthink = level.time + (self->client->quadfire_framenum - level.framenum) * FRAMETIME;
		drop->think = G_FreeEdict;
	}*/
}


/*
==================
LookAtKiller
==================
*/
void LookAtKiller (edict_t *self, edict_t *inflictor, edict_t *attacker)
{
	vec3_t		dir;

	if (attacker && attacker != world && attacker != self)
	{
		VectorSubtract (attacker->s.origin, self->s.origin, dir);
	}
	else if (inflictor && inflictor != world && inflictor != self)
	{
		VectorSubtract (inflictor->s.origin, self->s.origin, dir);
	}
	else
	{
		self->client->killer_yaw = self->s.angles[YAW];
		return;
	}

	self->client->killer_yaw = 180/M_PI*atan2(dir[1], dir[0]);
}

/*
==================
player_die
==================
*/
extern void VelocityForDamage (int damage, vec3_t v);

void player_die (edict_t *self, edict_t *inflictor, edict_t *attacker, int damage, vec3_t point, int mdx_part, int mdx_subobject)
{
	int		n;

	// MH: make sure the body shows up in the client's current position
	G_UnTimeShiftClient( self );

	VectorClear (self->avelocity);

	if (dm_ragdoll_corpses && dm_ragdoll_corpses->value)
	{
		self->solid = SOLID_NOT;
		self->takedamage = DAMAGE_NO;
	}
	else
	{
		self->takedamage = DAMAGE_YES;
	}
	self->movetype = MOVETYPE_TOSS;

//	self->s.modelindex2 = 0;	// remove linked weapon model
	self->s.model_parts[PART_GUN].modelindex = 0;

	self->s.renderfx2 &= ~RF2_FLAMETHROWER;
	self->s.renderfx2 &= ~RF2_MONEYBAG;

	self->s.angles[0] = 0;
	self->s.angles[2] = 0;

	self->s.sound = 0;
	self->client->weapon_sound = 0;

	self->maxs[2] = -8;

//	self->solid = SOLID_NOT;
	self->svflags |= SVF_DEADMONSTER;

	if (!self->deadflag && (self->health + damage > 0))
	{
		self->client->respawn_time = level.time + 1.0;
		self->client->latched_buttons = 0;
		LookAtKiller (self, inflictor, attacker);

		self->client->ps.pmove.pm_type = PM_DEAD;
		if (level.modeset == MATCH && !level.roundover) // MH: only show obituary (and count score) in match mode
			ClientObituary (self, inflictor, attacker);

//		sl_WriteStdLogDeath( &gi, level, self, inflictor, attacker);	// Standard Logging

		// snap, dont drop VIP's weapon when he dies
		// dont' drop defuse or projectile weapons
		if ( meansOfDeath!=MOD_RESTART
			&& self->crashType == CRASH_NORMAL
			&& strcmp(self->client->pers.weapon->pickup_name, "Pipe") != 0
			&& strcmp(self->client->pers.weapon->pickup_name, "defuse") != 0){
			TossClientWeapon (self);
		}

		// snap, bombholder drops bomb now
		if(self->crashType == CRASH_BOMBHOLDER){ 

			gitem_t		*item;
			edict_t		*drop;

			item = FindItem("bomb"); 
			drop = Drop_Item (self, item);
			drop->spawnflags = DROPPED_PLAYER_ITEM;
			self->crashType = CRASH_NORMAL;
	
			gi.bprintf (PRINT_HIGH, "%s Dropped The Bomb!\n", self->client->pers.netname);

		}
/*		if (deathmatch->value && meansOfDeath!=MOD_RESTART)
			Cmd_Help_f (self, 0);		// show scores*/

		// clear inventory
		// this is kind of ugly, but it's how we want to handle keys in coop
		for (n = 0; n < game.num_items; n++)
		{
			if (coop->value && itemlist[n].flags & IT_KEY)
				self->client->resp.coop_respawn.inventory[n] = self->client->pers.inventory[n];
			self->client->pers.inventory[n] = 0;
		}

		// yell at us?
		if (rand()%6 == 0 && attacker->last_talk_time < (level.time - TALK_FIGHTING_DELAY))
		{
/*			#define F_NUM_FIGHTING	8
			#define NUM_FIGHTING	10
			extern voice_table_t f_fightsounds[];
			extern voice_table_t fightsounds[];
*/
			if (attacker->gender == GENDER_MALE)
				Voice_Random(attacker, self, fightsounds, NUM_FIGHTING);
			else if (attacker->gender == GENDER_FEMALE)
				Voice_Random(attacker, self, f_fightsounds, F_NUM_FIGHTING);
		}

		// snap, not using this commented stuff
		// drop cash if we have some
		// Papa - fixed bug where you didn't drop cash if you killed yourself
/*		if (deathmatch->value  && (!self->client->pers.friendly_vulnerable))
		{
			edict_t *cash;

			// always drop at least 10 bucks, to reward the killer
//			if (teamplay->value && (teamplay_mode != TM_GANGBANG) && (attacker->client) && (attacker->client->pers.team != self->client->pers.team))
			if (teamplay->value && (teamplay->value != TM_GANGBANG) && (attacker->client) && (attacker->client->pers.team != self->client->pers.team))
			{
				if (self->client->pers.currentcash < MAX_CASH_PLAYER)
				{
					self->client->pers.currentcash += 10;
				}

				if (self->client->pers.bagcash < MAX_BAGCASH_PLAYER)
				{
					// if they were killed in the enemy base, reward them with some extra cash
					cash = NULL;
					while (cash = G_Find( cash, FOFS(classname), "dm_safebag" ))
					{
						if (cash->style != self->client->pers.team)
						{
							if (	gi.inPHS( cash->s.origin, self->s.origin )
								||	(VectorDistance( cash->s.origin, self->s.origin ) < 512))
								self->client->pers.bagcash += 30;

							if (self->client->pers.bagcash > MAX_BAGCASH_PLAYER)
								self->client->pers.bagcash = MAX_BAGCASH_PLAYER;

							break;
						}
					}
				}
			}

			if (self->client->pers.currentcash)
			{
				cash = SpawnTheWeapon( self, "item_cashroll" );
				cash->currentcash = self->client->pers.currentcash;
				self->client->pers.currentcash = 0;

				cash->velocity[0] = crandom() * 100;
				cash->velocity[1] = crandom() * 100;
				cash->velocity[2] = 0;

				VectorNormalize( cash->velocity );
				VectorScale( cash->velocity, 100, cash->velocity );
				cash->velocity[2] = 300;
			}

			if (self->client->pers.bagcash)
			{
				if (self->client->pers.bagcash > 100)
					cash = SpawnTheWeapon( self, "item_cashbaglarge" );
				else
					cash = SpawnTheWeapon( self, "item_cashbagsmall" );

//				cash->nextthink = level.time + 120;

				cash->currentcash = -self->client->pers.bagcash;
				self->client->pers.bagcash = 0;

				cash->velocity[0] = crandom() * 100;
				cash->velocity[1] = crandom() * 100;
				cash->velocity[2] = 0;

				VectorNormalize( cash->velocity );
				VectorScale( cash->velocity, 100, cash->velocity );
				cash->velocity[2] = 300;
			}
		}*/

	}

	// remove powerups
	self->client->quad_framenum = 0;
	self->client->invincible_framenum = 0;
	self->client->breather_framenum = 0;
	self->client->enviro_framenum = 0;
	self->flags &= ~FL_POWER_ARMOR;

	// RAFAEL
	self->client->quadfire_framenum = 0;
	

// Ridah
	self->moveout_ent = NULL;
// done.

	self->s.renderfx2 = 0;

	if (damage >= 50 && self->health < -30 && !inflictor->client)
	{	// gib
		GibEntity( self, inflictor, damage );
		self->s.renderfx2 |= RF2_ONLY_PARENTAL_LOCKED;
	}

	{	// normal death
		if (!self->deadflag)
		{
			static int i;

			i = (i+1)%4;
			// start a death animation
			self->client->anim_priority = ANIM_DEATH;
			if (self->client->ps.pmove.pm_flags & PMF_DUCKED)
			{
				self->s.frame = FRAME_crouch_death_01-1;
				self->client->anim_end = FRAME_crouch_death_12;
			}
			else switch (i)
			{
			case 0:
				self->s.frame = FRAME_death1_01-1;
				self->client->anim_end = FRAME_death1_19;
				break;
			case 1:
				self->s.frame = FRAME_death2_01-1;
				self->client->anim_end = FRAME_death2_16;
				break;
			case 2:
				self->s.frame = FRAME_death3_01-1;
				self->client->anim_end = FRAME_death3_28;
				break;
			default:
				self->s.frame = FRAME_death4_01-1;
				self->client->anim_end = FRAME_death4_13;
				break;
			}
			if (meansOfDeath!=MOD_RESTART)
			gi.sound (self, CHAN_VOICE, gi.soundindex(va("*death%i.wav", (rand()%4)+1)), 1, ATTN_NORM, 0);
		}
	}

	self->deadflag = DEAD_DEAD;

	gi.linkentity (self);

	killscope(self); // MH: turn off scope (reset fov & mouse sensitivity)
	self->client->kpx_activate_held = false;
	self->client->kpx_easy_bomb_active = false;
	self->client->kpx_easy_bomb_return = NULL;
	self->client->kpx_bomb_prog = 0;
	self->client->kpx_bomb_last_bar = -1;
	self->client->kpx_quick_nade_active = false;
	self->client->kpx_quick_nade_return = NULL;
	KPX_DoorClearOpener (self);
	KPX_CrashKickClear (self);
}

//=======================================================================

/*
==============
InitClientPersistant

This is only called when the game first initializes in single player,
but is called after each death and level change in deathmatch
==============
*/
extern void AutoLoadWeapon( gclient_t *client, gitem_t *weapon, gitem_t *ammo );

// 0.6d helper: give weapon/item with ammo autoload
static gitem_t *giveNewItem(gclient_t *client, char *itemName, int itemCount, int ammoCount)
{
	gitem_t *wep, *ammo;
	wep = FindItem(itemName);
	client->pers.selected_item = ITEM_INDEX(wep);
	client->pers.inventory[client->pers.selected_item] = itemCount;
	if (ammoCount)
	{
		ammo = FindItem(wep->ammo);
		client->ammo_index = ITEM_INDEX(ammo);
		client->pers.inventory[client->ammo_index] = ammoCount;
		AutoLoadWeapon(client, wep, ammo);
	}
	return wep;
}

// snap, changed this around alot to control what each type of player
//    will spawn with: weapons, ammo, armor, etc
void InitClientPersistant (gclient_t *client, edict_t *ent)
{
	gitem_t		*item;

	// MH: not clearing stuff that should persist at respawn (instead of copying it back and forth)
	memset(&client->pers, 0, offsetof(client_persistant_t, version));

	// Ridah, start with Pistol in deathmatch
	if (deathmatch->value && ent->playing_ingame == TRUE && (ent->crashType == CRASH_NORMAL || ent->crashType == CRASH_BOMBHOLDER))
	{
		// ** WEAPONS ** //
		item = giveNewItem(client, "Pipe", 1, 0);
		giveNewItem(client, "Pistol", 1, 40);
		giveNewItem(client, "Shotgun", 1, 32);

		if (client->pers.team == 1)
		{
			if(ent->crashType == CRASH_NORMAL && level.crash_gametype == BOMB_MAP)
				giveNewItem(client, "defuse", 1, 0);
			giveNewItem(client, "grenade", 1, 0);
			giveNewItem(client, "msg90", 1, 10);
			giveNewItem(client, "mp5", 1, 180);
			item = giveNewItem(client, "m4a1", 1, 120);
		}
		else if (client->pers.team == 2)
		{
			giveNewItem(client, "molotov", 1, 0);
			giveNewItem(client, "awsm", 1, 10);
			giveNewItem(client, "uzi", 1, 180);
			item = giveNewItem(client, "dragunov", 1, 120);
			if(ent->crashType == CRASH_BOMBHOLDER)
				item = giveNewItem(client, "bomb", 1, 0);
		}
		client->pers.weapon = item;

		// ** ARMOR ** //
		giveNewItem(client, "Jacket Armor", 100, 0);
		giveNewItem(client, "Helmet Armor", 100, 0);
		giveNewItem(client, "Legs Armor", 100, 0);

		// ** OTHER ** //
		giveNewItem(client, "flashlight", 1, 0);

		client->pers.health			= 100;
		client->pers.max_health		= 100;
		client->pers.max_uzical     = 180;
		client->pers.max_mp5cal     = 180;
		client->pers.max_awpcal     = 30;
		client->pers.max_msg90cal   = 30;
		client->pers.max_m4a1cal	= 120;
		client->pers.max_dragcal	= 120;
		client->pers.max_desertcal  = 0;
		client->pers.max_bullets	= 200;
		client->pers.max_shells		= 100;
	}
	else if (deathmatch->value && ent->playing_ingame == TRUE && ent->crashType == CRASH_VIP)
	{
		// ** WEAPONS ** //
		giveNewItem(client, "crowbar", 1, 0);
		client->pers.weapon = giveNewItem(client, "desert", 1, 56);

		// ** ARMOR ** //
		giveNewItem(client, "Jacket Armor", 100, 0);
		giveNewItem(client, "Helmet Armor", 100, 0);
		giveNewItem(client, "Legs Armor", 100, 0);

		// ** OTHER ** //
		giveNewItem(client, "flashlight", 1, 0);

		client->pers.health			= 100;
		client->pers.max_health		= 100;
		client->pers.max_uzical     = 0;
		client->pers.max_mp5cal     = 0;
		client->pers.max_awpcal     = 0;
		client->pers.max_msg90cal   = 0;
		client->pers.max_m4a1cal	= 0;
		client->pers.max_dragcal	= 0;
		client->pers.max_desertcal  = 56;
		client->pers.max_bullets	= 0;
		client->pers.max_shells		= 0;
	}
	else	// start holstered in single player
	{
		client->pers.holsteredweapon = NULL;
		client->pers.weapon = NULL;

		client->pers.health			= 100;
		client->pers.max_health		= 100;

		client->pers.max_bullets	= 0;
		client->pers.max_shells		= 0;
	}

	client->pers.connected = true;
}


void InitClientResp (gclient_t *client)
{
	memset (&client->resp, 0, sizeof(client->resp));
	client->resp.enterframe = level.framenum;
	client->resp.coop_respawn = client->pers;
}

/*
==================
SaveClientData

Some information that should be persistant, like health, 
is still stored in the edict structure, so it needs to
be mirrored out to the client structure before all the
edicts are wiped.
==================
*/
void SaveClientData (void)
{
	int		i;
	edict_t	*ent;

	for (i=0 ; i<game.maxclients ; i++)
	{
		ent = &g_edicts[1+i];
		if (!ent->inuse)
			continue;
		game.clients[i].pers.health = ent->health;
		game.clients[i].pers.max_health = ent->max_health;
		game.clients[i].pers.savedFlags = (ent->flags & (FL_GODMODE|FL_NOTARGET|FL_POWER_ARMOR));
		if (coop->value)
			game.clients[i].pers.score = ent->client->resp.score;
	}
}

void FetchClientEntData (edict_t *ent)
{
	ent->health = ent->client->pers.health;
	ent->max_health = ent->client->pers.max_health;
	ent->flags |= ent->client->pers.savedFlags;
	if (coop->value)
		ent->client->resp.score = ent->client->pers.score;
}



/*
=======================================================================

  SelectSpawnPoint

=======================================================================
*/


/*
================
PlayersRangeFromSpot

Returns the distance to the nearest player from the given spot
================
*/
float PlayersRangeFromSpot(edict_t *spot, edict_t *ent)
{
	edict_t	*player;
	float	nearestplayerdistance;
	vec3_t	v;
	int		n;
	float	playerdistance;

	nearestplayerdistance = 9999;

	// snap, changed this
	for_each_player(player, n)
	{
		// MH: ignore self
		if (player == ent)
			continue;

		if (player->playing_ingame == TRUE) {
			VectorSubtract(spot->s.origin, player->s.origin, v);
			playerdistance = VectorLength(v);

			// MH: prioritise distance from enemy
			if (ent->client->pers.team && player->client->pers.team != ent->client->pers.team)
				playerdistance = playerdistance * 0.5 - 1;

			if (playerdistance < nearestplayerdistance)
				nearestplayerdistance = playerdistance;
		}
	}

	return nearestplayerdistance;
}

/*
================
SelectRandomDeathmatchSpawnPoint

go to a random point, but NOT the two points closest
to other players
================
*//*
edict_t *SelectRandomDeathmatchSpawnPoint (edict_t *ent)
{
	edict_t	*spot, *spot1, *spot2;
	int		count = 0;
	int		selection;
	float	range, range1, range2;

	spot = NULL;
	range1 = range2 = 99999;
	spot1 = spot2 = NULL;

	while ((spot = G_Find (spot, FOFS(classname), "info_player_deathmatch")) != NULL)
	{
		count++;
		range = PlayersRangeFromSpot(spot);
		if (range < range1)
		{
			range1 = range;
			spot1 = spot;
		}
		else if (range < range2)
		{
			range2 = range;
			spot2 = spot;
		}
	}

	if (!count)
		return NULL;

	if (count <= 2)
	{
		spot1 = spot2 = NULL;
	}
	else
		count -= 2;

	selection = rand() % count;

	spot = NULL;
	do
	{
		spot = G_Find (spot, FOFS(classname), "info_player_deathmatch");
		if (spot == spot1 || spot == spot2)
			selection++;
	} while(selection--);

	return spot;
}
*/
// sed, commented this out
/*
================
SelectFarthestDeathmatchSpawnPoint

================
*/
// MH: updated
edict_t *SelectFarthestDeathmatchSpawnPoint(edict_t *ent, qboolean team_spawnbase)
{
	edict_t	*bestspot;
	float	bestdistance, bestplayerdistance;
	edict_t	*spot;

spotagain:

	spot = NULL;
	bestspot = NULL;
	bestdistance = -1;
	while ((spot = G_Find(spot, FOFS(classname), "info_player_deathmatch")) != NULL)
	{
		// Teamplay, don't go here if it's not in our base
		if (teamplay->value && ent->client->pers.team
			&& spot->style && spot->style != ent->client->pers.team)	// Never spawn in the enemy base
		{
			continue;
		}

		if (team_spawnbase && spot->style != ent->client->pers.team)
		{
			continue;
		}
		// teamplay, done.

		bestplayerdistance = PlayersRangeFromSpot(spot, ent);

		if ((0.8 * bestplayerdistance) > bestdistance
			|| (bestplayerdistance >= (0.8 * bestdistance) && !(rand() & 3)))
		{
			bestspot = spot;
			bestdistance = bestplayerdistance;
		}
	}

	if (!bestspot && team_spawnbase)
	{
		team_spawnbase = false;
		goto spotagain;
	}

	return bestspot;
}

// snap - put a player in correct spawn area away from other players
edict_t *SelectDeathmatchSpawnPoint (edict_t *ent)
{
	edict_t	*bestspot;
	float	bestdistance=0.0;
	float	nearestplayerdistance;
	edict_t	*spot;

	spot = NULL;
	bestspot = NULL;
	bestdistance = 0.0;

	if(ent->client->pers.team && ent->playing_ingame){
		if(ent->client->pers.team == 1){
			// MH: dedicated VIP spawnpoint (0.6d)
			if (ent->crashType == CRASH_VIP) {
				bestspot = G_Find(NULL, FOFS(classname), "info_vip_start");
				if (bestspot) return bestspot;
			}
			while ((spot = G_Find (spot, FOFS(classname), "info_crash_start")) != NULL){
				nearestplayerdistance = PlayersRangeFromSpot (spot,ent);
				if (nearestplayerdistance > bestdistance){
					bestspot = spot;
					bestdistance = nearestplayerdistance;
				}
			}
		}
		else if(ent->client->pers.team == 2){
			while ((spot = G_Find (spot, FOFS(classname), "info_gang_start")) != NULL){
				nearestplayerdistance = PlayersRangeFromSpot (spot,ent);
				if (nearestplayerdistance > bestdistance){
					bestspot = spot;
					bestdistance = nearestplayerdistance;
				}
			}
		}
//		gi.bprintf (PRINT_HIGH, "smart spawn\n");
	}
	// MH:
	if (!bestspot)
		bestspot = SelectFarthestDeathmatchSpawnPoint(ent, true);

	return bestspot;
}

// end snap


edict_t *SelectCoopSpawnPoint (edict_t *ent)
{
	int		index;
	edict_t	*spot = NULL;
	char	*target;

	index = ent->client - game.clients;

	// player 0 starts in normal player spawn point
	if (!index)
		return NULL;

	spot = NULL;

	// assume there are four coop spots at each spawnpoint
	while (1)
	{
		spot = G_Find (spot, FOFS(classname), "info_player_coop");
		if (!spot)
			return NULL;	// we didn't have enough...

		target = spot->targetname;
		if (!target)
			target = "";
		if ( Q_stricmp(game.spawnpoint, target) == 0 )
		{	// this is a coop spawn point for one of the clients here
			index--;
			if (!index)
				return spot;		// this is it
		}
	}


	return spot;
}


/*
===========
SelectSpawnPoint

Chooses a player start, deathmatch start, coop start, etc
============
*/
void	SelectSpawnPoint (edict_t *ent, vec3_t origin, vec3_t angles)
{
	edict_t	*spot = NULL;

	if (deathmatch->value)
		spot = SelectDeathmatchSpawnPoint (ent);
	else if (coop->value)
		spot = SelectCoopSpawnPoint (ent);

	// find a single player start spot
	if (!spot)
	{
		while ((spot = G_Find (spot, FOFS(classname), "info_player_start")) != NULL)
		{
			if (!game.spawnpoint[0] && !spot->targetname)
				break;

			if (!game.spawnpoint[0] || !spot->targetname)
				continue;

			if (Q_stricmp(game.spawnpoint, spot->targetname) == 0)
				break;
		}

		if (!spot)
		{
			if (!game.spawnpoint[0])
			{	// there wasn't a spawnpoint without a target, so use any
				spot = G_Find (spot, FOFS(classname), "info_player_start");
			}
			if (!spot)
				gi.error ("Couldn't find spawn point %s\n", game.spawnpoint);
		}
	}

	VectorCopy (spot->s.origin, origin);
	origin[2] += 9;
	VectorCopy (spot->s.angles, angles);
}

//======================================================================


void InitBodyQue (void)
{
	int		i;
	edict_t	*ent;

	level.body_que = 0;
	for (i=0; i<BODY_QUEUE_SIZE ; i++)
	{
		ent = G_Spawn();
		ent->classname = "bodyque";
		ent->svflags = SVF_NOCLIENT; // MH:
	}
}

void body_die (edict_t *self, edict_t *inflictor, edict_t *attacker, int damage, vec3_t point, int mdx_part, int mdx_subobject)
{
//	int	n;

	if (damage > 50)
	{
		// send the client-side gib message
		gi.WriteByte (svc_temp_entity);
		gi.WriteByte (TE_GIBS);
		gi.WritePosition (self->s.origin);
		gi.WriteDir (vec3_origin);
		gi.WriteByte ( 20 );	// number of gibs
		gi.WriteByte ( 0 );	// scale of direction to add to velocity
		gi.WriteByte ( 16 );	// random offset scale
		gi.WriteByte ( 200 );	// random velocity scale
		gi.multicast (self->s.origin, MULTICAST_PVS);

		self->s.origin[2] -= 48;
		ThrowClientHead (self, damage);
		self->takedamage = DAMAGE_NO;
	}
}

void HideBody( edict_t *ent )
{
//	ent->svflags |= SVF_NOCLIENT;
	ent->s.effects &= ~EF_FLAMETHROWER;
}

void Body_Animate( edict_t *ent )
{
	ent->s.frame++;

	if (ent->s.frame >= ent->cal)
	{
		ent->s.frame = ent->cal;
		// MH: keep bodies (don't sink into ground) during a game
		if (level.modeset == MATCH)
			return;
	}

	// sink into ground
	if ((ent->timestamp < (level.time - 5)) && ((int)(10.0*level.time) & 1))
	{
		ent->s.renderfx2 |= RF2_NOSHADOW; // MH: remove shadow when sinking
		ent->s.origin[2] -= 0.5;

		if (ent->s.origin[2] + 24 < ent->take_cover_time)
		{
			// done with this body
			ent->svflags |= SVF_NOCLIENT;
			return;
		}
	}

	ent->nextthink = level.time + 0.1;
}

void CopyToBodyQue (edict_t *ent)
{
	edict_t		*body;
	trace_t		tr;

	// grab a body que and cycle to the next one
	body = &g_edicts[(int)maxclients->value + level.body_que + 1];
	level.body_que = (level.body_que + 1) % BODY_QUEUE_SIZE;

	// FIXME: send an effect on the removed body

	gi.unlinkentity (ent);

	gi.unlinkentity (body);
	body->s = ent->s;
	body->s.number = body - g_edicts;

	body->cal = ent->client->anim_end;

	body->svflags = ent->svflags;
//	VectorCopy (ent->mins, body->mins);
//	VectorCopy (ent->maxs, body->maxs);

	// MH: smaller bounding box (0.6d)
	VectorSet (body->mins, -32, -32, -24);
	VectorSet (body->maxs,  32,  32, -4);

	// MH: don't expand bounding box if it won't fit
	tr = gi.trace(body->s.origin, body->mins, body->maxs, body->s.origin, NULL, MASK_SOLID);
	if (tr.startsolid)
	{
		body->mins[1] = body->mins[0] = -16;
		body->maxs[1] = body->maxs[0] = 16;
	}

	VectorCopy (ent->absmin, body->absmin);
	VectorCopy (ent->absmax, body->absmax);
	VectorCopy (ent->size, body->size);
	VectorCopy (ent->velocity, body->velocity); // MH: preserve velocity
	body->solid = ent->solid;
	body->clipmask = ent->clipmask;
	body->owner = ent->owner;
	body->movetype = ent->movetype;

	body->svflags &= ~SVF_NOCLIENT;

	if (dm_ragdoll_corpses && dm_ragdoll_corpses->value)
	{
		body->svflags &= ~(SVF_MONSTER | SVF_DEADMONSTER);
		body->solid = SOLID_NOT;
	}
	else
	{
		// Ridah so we can shoot the body
		body->svflags |= (SVF_MONSTER | SVF_DEADMONSTER);
	}

	body->cast_info.scale = 1.0;

	body->s.renderfx = 0;
	body->s.renderfx2 = (ent->s.renderfx2 & RF2_ONLY_PARENTAL_LOCKED);
	body->s.renderfx2 |= (ent->s.renderfx2 & (RF2_NOSHADOW | RF2_DIR_LIGHTS)); // MH: copy flags for same appearance
	body->s.effects = 0;
	body->s.angles[PITCH] = 0;

	body->gender = ent->gender;
	body->deadflag = ent->deadflag;

	// MH: preserve ground entity
	body->groundentity = ent->groundentity;
	if (body->groundentity)
		body->groundentity_linkcount = body->groundentity->linkcount;

	body->die = body_die;
	body->takedamage = (dm_ragdoll_corpses && dm_ragdoll_corpses->value) ? DAMAGE_NO : DAMAGE_YES;

	body->take_cover_time = body->s.origin[2];
	body->timestamp = level.time;

//	body->think = HideBody;
//	body->nextthink = level.time + 30;
	body->think = Body_Animate;
	body->nextthink = level.time + 0.1;

	gi.linkentity (body);
}


void respawn (edict_t *self)
{
	if (deathmatch->value || coop->value)
	{
		// make sure on the last death frame
//		self->s.frame = self->client->anim_end;

		CopyToBodyQue (self);
		PutClientInServer (self);

		// add a teleportation effect
		self->s.event = EV_PLAYER_TELEPORT;

		// hold in place briefly
		self->client->ps.pmove.pm_flags = PMF_TIME_TELEPORT;
		self->client->ps.pmove.pm_time = 14;

		self->client->respawn_time = level.time;

		return;
	}

	// restart the entire server
	gi.AddCommandString ("menu_loadgame\n");
}

//==============================================================


/*
===========
PutClientInServer

Called when a player connects to a server or respawns in
a deathmatch.
============
*/
void PutClientInServer (edict_t *ent)
{
	vec3_t	mins = {-16, -16, -24};
	vec3_t	maxs = {16, 16, 48};
	int		index;
	vec3_t	spawn_origin, spawn_angles;
	gclient_t	*client;
	int		i;
	client_persistant_t	saved;
	client_respawn_t	resp;


	// find a spawn point
	// do it before setting health back up, so farthest
	// ranging doesn't count this client
	SelectSpawnPoint (ent, spawn_origin, spawn_angles);

	index = ent-g_edicts-1;
	client = ent->client;

	// deathmatch wipes most client data every spawn
	if (deathmatch->value)
	{
		char		userinfo[MAX_INFO_STRING];

		resp = client->resp;
		memcpy (userinfo, client->pers.userinfo, sizeof(userinfo));
		InitClientPersistant (client, ent);
		ent->skins[0] = 0;
		ent->move_frame = 0;
		ent->recoiltime = 1;
		ClientUserinfoChanged (ent, userinfo);
	}

	else
	{

		if (ent != level.characters[0])
		{
			AddCharacterToGame(ent);
		}

		memset (&resp, 0, sizeof(resp));
	}

	ent->name_index = -1;

	// clear everything but the persistant data
	KPX_CrashKickAirlockClear (ent);
	saved = client->pers;
	memset (client, 0, sizeof(*client));
	client->pers = saved;
	if (client->pers.health <= 0)
		InitClientPersistant(client, ent);
	client->resp = resp;

	// copy some data from the client to the entity
	FetchClientEntData (ent);

	// clear entity values
	ent->groundentity = NULL;
	ent->client = &game.clients[index];
	ent->takedamage = DAMAGE_AIM;

	// snap, changed this
/*	if(ent->playing_ingame == TRUE)
	{
		ent->movetype = MOVETYPE_WALK;
		ent->solid = SOLID_BBOX;
		ent->svflags &= ~(SVF_DEADMONSTER|SVF_NOCLIENT);
	}
	else
	{
		ent->movetype = MOVETYPE_NOCLIP;
		ent->solid = SOLID_NOT;
		ent->svflags |= SVF_NOCLIENT;
		ent->client->pers.weapon = NULL;
		ent->client->pers.spectator = SPECTATING;
	}*/

	// RAFAEL
	ent->viewheight = 40;

	ent->inuse = true;
	ent->classname = "player";
	ent->mass = 200;
	ent->deadflag = DEAD_NO;
	ent->air_finished = level.time + 12;
	ent->clipmask = MASK_PLAYERSOLID;
//	ent->model = "players/male/tris.md2";
	ent->pain = player_pain;
	ent->die = player_die;
	ent->waterlevel = 0;
	ent->watertype = 0;
	ent->flags &= ~FL_NO_KNOCKBACK;
	
	ent->s.renderfx2 = 0;
	ent->onfiretime = 0;

	ent->cast_info.aiflags |= AI_GOAL_RUN;	// make AI run towards us if in pursuit

	VectorCopy (mins, ent->mins);
	VectorCopy (maxs, ent->maxs);
	VectorClear (ent->velocity);

	ent->cast_info.standing_max_z = ent->maxs[2];

	ent->cast_info.scale = MODEL_SCALE;
	ent->s.scale = ent->cast_info.scale - 1.0;

	// clear playerstate values
	memset (&ent->client->ps, 0, sizeof(client->ps));

	// MH: move if spawnpoint is occupied
	if (ent->solid)
	{
		trace_t tr;
		tr = gi.trace(spawn_origin, ent->mins, ent->maxs, spawn_origin, NULL, CONTENTS_MONSTER);
		if (tr.startsolid)
		{
			// spawn point is occupied, try next to it
			vec3_t origin1, start, end;
			float elev;
			int c;
			VectorCopy(spawn_origin, end);
			end[2] -= 100;
			tr = gi.trace(spawn_origin, ent->mins, ent->maxs, end, NULL, MASK_SOLID);
			elev = tr.fraction * 100;
			VectorCopy(spawn_origin, origin1);
			for (c = 0;;)
			{
				for (i = 0; i < 4; i++)
				{
					float angle = (spawn_angles[YAW] + i * 90 - 45) / 360 * M_PI * 2;
					start[0] = spawn_origin[0] + cos(angle) * 50;
					start[1] = spawn_origin[1] + sin(angle) * 50;
					start[2] = spawn_origin[2];
					VectorCopy(start, end);
					end[2] -= elev + 20;
					tr = gi.trace(start, ent->mins, ent->maxs, end, NULL, MASK_PLAYERSOLID);
					if (!tr.startsolid && tr.fraction < 1)
					{
						VectorCopy(start, spawn_origin);
						break;
					}
				}
				if (i < 4)
					break;
				if (++c == 2)
					break;
				// try another spawn point
				for (i = 0; i < 3; i++)
				{
					SelectSpawnPoint(ent, spawn_origin, spawn_angles);
					if (!VectorCompare(spawn_origin, origin1))
						break;
				}
				if (i == 3)
					break;
			}
		}
	}

	client->ps.pmove.origin[0] = spawn_origin[0]*8;
	client->ps.pmove.origin[1] = spawn_origin[1]*8;
	client->ps.pmove.origin[2] = spawn_origin[2]*8;

	
	// snap, disabled fov checking here
	ent->client->ps.fov = ent->oldfov;


	// RAFAEL
	// weapon mdx
	{
		int i;
	
		memset(&(client->ps.model_parts[0]), 0, sizeof(model_part_t) * MAX_MODEL_PARTS);

		client->ps.num_parts++;
	// JOSEPH 22-JAN-99
		if (client->pers.weapon)
			client->ps.model_parts[PART_HEAD].modelindex = gi.modelindex(client->pers.weapon->view_model);
		
		for (i=0; i<MAX_MODELPART_OBJECTS; i++)
			client->ps.model_parts[PART_HEAD].skinnum[i] = 0; // will we have more than one skin???
	}

	if (client->pers.weapon)
		client->ps.gunindex = gi.modelindex(client->pers.weapon->view_model);
	// END JOSEPH

	// clear entity state values
	ent->s.effects = 0;
	ent->s.skinnum = ent - g_edicts - 1;
	ent->s.modelindex = 255;		// will use the skin specified model
//	ent->s.modelindex2 = 255;		// custom gun model
	ent->s.frame = 0;
	VectorCopy (spawn_origin, ent->s.origin);
	ent->s.origin[2] += 1;	// make sure off ground
	VectorCopy (ent->s.origin, ent->s.old_origin);

// bikestuff
ent->biketime = 0;
ent->bikestate = 0;

// JOSEPH 29-MAR-99
//gi.soundindex ("vehicles/motorcycle/idle.wav");
// gi.soundindex ("motorcycle/running.wav");
//gi.soundindex ("vehicles/motorcycle/decel.wav");
//gi.soundindex ("vehicles/motorcycle/accel1.wav");
//gi.soundindex ("vehicles/motorcycle/accel2.wav");
//gi.soundindex ("vehicles/motorcycle/accel3.wav");
//gi.soundindex ("vehicles/motorcycle/accel4.wav");
// END JOSEPH

// snap, not used anymore
// Ridah, Hovercars
/*
	if (g_vehicle_test->value)
	{
		if (g_vehicle_test->value == 3)
			ent->s.modelindex = gi.modelindex ("models/props/moto/moto.mdx");
		else
			ent->s.modelindex = gi.modelindex ("models/vehicles/cars/viper/tris_test.md2");

//		ent->s.modelindex2 = 0;
		ent->s.skinnum = 0;
		ent->s.frame = 0;

		if ((int)g_vehicle_test->value == 1)
			ent->flags |= FL_HOVERCAR_GROUND;
		else if ((int)g_vehicle_test->value == 2)
			ent->flags |= FL_HOVERCAR;
		else if ((int)g_vehicle_test->value == 3)
			ent->flags |= FL_BIKE;
		else if ((int)g_vehicle_test->value == 4)
			ent->flags |= FL_CAR;
	}
// done.
*/

// Ridah, not used anymore, since the frames don't match. In single player, we just enforce the thug with correct skins in UserinfoChanged()
/*
	else if (!deathmatch->value)	// normal fighting
	{
		char	skinstr[16];
		int		skin;

		strcpy( skinstr, "001" );
		// skinstr[2] += (char) (rand() % 6);

		// ------------------------------------------------------------------------
		// initialize all model_part data

		// ent->s.skinnum = 12;
		ent->s.skinnum = 0;

		memset(&(ent->s.model_parts[0]), 0, sizeof(model_part_t) * MAX_MODEL_PARTS);

		ent->s.num_parts++;
		ent->s.model_parts[PART_HEAD].modelindex = gi.modelindex("models/actors/punk/head.mdx");
		skin = gi.skinindex( ent->s.model_parts[PART_HEAD].modelindex, "018" );
		for (i=0; i<MAX_MODELPART_OBJECTS; i++)
			ent->s.model_parts[PART_HEAD].baseskin = ent->s.model_parts[PART_HEAD].skinnum[i] = skin;

		ent->s.num_parts++;
		ent->s.model_parts[PART_LEGS].modelindex = gi.modelindex("models/actors/punk/legs.mdx");
		skin = gi.skinindex( ent->s.model_parts[PART_LEGS].modelindex, "010" );
		for (i=0; i<MAX_MODELPART_OBJECTS; i++)
			ent->s.model_parts[PART_LEGS].baseskin = ent->s.model_parts[PART_LEGS].skinnum[i] = skin;

		ent->s.num_parts++;
		ent->s.model_parts[PART_BODY].modelindex = gi.modelindex("models/actors/punk/body.mdx");
		skin = gi.skinindex( ent->s.model_parts[PART_BODY].modelindex, "016" );	
		for (i=0; i<MAX_MODELPART_OBJECTS; i++)
			ent->s.model_parts[PART_BODY].baseskin = ent->s.model_parts[PART_BODY].skinnum[i] = skin;

				
		// ------------------------------------------------------------------------
	}
*/

// snap, not using loc damage
/*	else if (dm_locational_damage->value)	// deathmatch, note models must exist on server for client's to use them, but if the server has a model a client doesn't that client will see the default male model
	{
		char	*s;
		char	modeldir[MAX_QPATH];//, *skins;
		int		len;
		int		did_slash;
		char	modelname[MAX_QPATH];
//		int		skin;

		// NOTE: this is just here for collision detection, modelindex's aren't actually set

		ent->s.num_parts = 0;		// so the client's setup the model for viewing

		s = Info_ValueForKey (client->pers.userinfo, "skin");

//		skins = strstr( s, "/" ) + 1;

		// converts some characters to NULL's
		len = strlen( s );
		did_slash = 0;
		for (i=0; i<len; i++)
		{
			if (s[i] == '/')
			{
				s[i] = '\0';
				did_slash = true;
			}
			else if (s[i] == ' ' && did_slash)
			{
				s[i] = '\0';
			}
		}

		if (strlen(s) > MAX_QPATH-1)
			s[MAX_QPATH-1] = '\0';

		strcpy(modeldir, s);
		
		if (strlen(modeldir) < 1)
			strcpy( modeldir, "male_thug" );
		
		memset(&(ent->s.model_parts[0]), 0, sizeof(model_part_t) * MAX_MODEL_PARTS);
		
		ent->s.num_parts++;
		strcpy( modelname, "players/" );
		strcat( modelname, modeldir );
		strcat( modelname, "/head.mdx" );
		ent->s.model_parts[ent->s.num_parts-1].modelindex = 255;
		gi.GetObjectBounds( modelname, &ent->s.model_parts[ent->s.num_parts-1] );
		if (!ent->s.model_parts[ent->s.num_parts-1].object_bounds[0])
			gi.GetObjectBounds( "players/male_thug/head.mdx", &ent->s.model_parts[ent->s.num_parts-1] );

		ent->s.num_parts++;
		strcpy( modelname, "players/" );
		strcat( modelname, modeldir );
		strcat( modelname, "/legs.mdx" );
		ent->s.model_parts[ent->s.num_parts-1].modelindex = 255;
		gi.GetObjectBounds( modelname, &ent->s.model_parts[ent->s.num_parts-1] );
		if (!ent->s.model_parts[ent->s.num_parts-1].object_bounds[0])
			gi.GetObjectBounds( "players/male_thug/legs.mdx", &ent->s.model_parts[ent->s.num_parts-1] );

		ent->s.num_parts++;
		strcpy( modelname, "players/" );
		strcat( modelname, modeldir );
		strcat( modelname, "/body.mdx" );
		ent->s.model_parts[ent->s.num_parts-1].modelindex = 255;
		gi.GetObjectBounds( modelname, &ent->s.model_parts[ent->s.num_parts-1] );
		if (!ent->s.model_parts[ent->s.num_parts-1].object_bounds[0])
			gi.GetObjectBounds( "players/male_thug/body.mdx", &ent->s.model_parts[ent->s.num_parts-1] );

		ent->s.num_parts++;
		ent->s.model_parts[PART_GUN].modelindex = 255;
	}
	else	// make sure we can see their weapon
	{*/
		memset(&(ent->s.model_parts[0]), 0, sizeof(model_part_t) * MAX_MODEL_PARTS);
		ent->s.model_parts[PART_GUN].modelindex = 255;
		ent->s.num_parts = PART_GUN+1;	// make sure old clients recieve the view weapon index
//	}
// end snap

	// set the delta angle
	for (i=0 ; i<3 ; i++)
		client->ps.pmove.delta_angles[i] = ANGLE2SHORT(spawn_angles[i] - client->resp.cmd_angles[i]);

	ent->s.angles[PITCH] = 0;
	ent->s.angles[YAW] = spawn_angles[YAW];
	ent->s.angles[ROLL] = 0;
	VectorCopy (ent->s.angles, client->ps.viewangles);
	VectorCopy (ent->s.angles, client->v_angle);

// snap
/*	if (!KillBox (ent))
	{	// could't spawn in?
	}*/

	// snap - we only killbox if this client is not spectating
	if(ent->playing_ingame == TRUE)
		KillBox (ent);

	gi.linkentity (ent);

	// MH: we don't want players being backward-reconciled to the place they died
	if (antilag->value && ent->solid != SOLID_NOT)
		G_ResetHistory(ent);

	// force the current weapon up
	client->newweapon = client->pers.weapon;
	ChangeWeapon (ent);

	ent->client->resp.scoreboard_frame = 0; // MH: trigger scoreboard update
}

/*
=====================
ClientBeginDeathmatch

A client has just connected to the server in 
deathmatch mode, so clear everything out before starting them.

  NOTE: called every level load/change in deathmatch
=====================
*/
//extern void Teamplay_AutoJoinTeam( edict_t *self );

// Papa - Here is where I control how a player enters the game 

// snap - made major changes to this function
void ClientBeginDeathmatch (edict_t *ent)
{
	G_InitEdict (ent);

	ent->health = 0;	// so we're not counted in spawn point checking
	ent->client->resp.enterframe = level.framenum;
	ent->flags &= ~FL_GODMODE;
	meansOfDeath = MOD_RESTART;

	if(ent->playing_ingame == TRUE){
		ent->client->pers.spectator = PLAYING;
		ent->movetype = MOVETYPE_WALK;
		ent->solid = SOLID_BBOX;
		ent->svflags &= ~(SVF_DEADMONSTER|SVF_NOCLIENT);
	}
	else{
		ent->client->pers.spectator = SPECTATING;
		ent->movetype = MOVETYPE_NOCLIP;
		ent->solid = SOLID_NOT;
		ent->svflags |= SVF_NOCLIENT;
		ent->client->pers.weapon = NULL;
	}

	// locate ent at a spawn point
	PutClientInServer (ent);

	// MH: force them to chase a teammate if dead, so they can't spec other team
	if (ent->client->pers.team && !ent->playing_ingame)
	{
		ChaseNext(ent, 0);
		if (ent->client->chase_target)
		{
			// MH: chase the VIP or bomb holder by default
			if (level.crash_gametype == VIP_MAP && ent->client->pers.team == 1)
			{
				edict_t	*doot;
				int i;
				for_each_player (doot,i)
				{
					if (doot->crashType == CRASH_VIP)
					{
						ent->client->chase_target = doot;
						break;
					}
				}
			}
			else if (level.crash_gametype == BOMB_MAP && ent->client->pers.team == 2)
			{
				edict_t	*doot;
				int i;
				for_each_player (doot,i)
				{
					if (doot->crashType == CRASH_BOMBHOLDER)
					{
						ent->client->chase_target = doot;
						break;
					}
				}
			}
		}
	}

	// send effect
	gi.WriteByte (svc_muzzleflash);
	gi.WriteShort (ent-g_edicts);
	gi.WriteByte (MZ_LOGIN);
	gi.multicast (ent->s.origin, MULTICAST_PVS);
 
//	if(ent->playing_ingame == TRUE)
//		ent->client->showscores = NO_SCOREBOARD; //snap
//	else
//		ent->client->showscores = SCOREBOARD;

	// make sure all view stuff is valid
	ClientEndServerFrame (ent);

	killscope(ent);
/* // MH: removed because centerprintf clears all other text from screen
	if (ent->crashType == CRASH_VIP)
		gi.centerprintf( ent, "you are the vip!\n\ntry to get to the\nvip rescue zone alive" );
	else if(ent->crashType == CRASH_BOMBHOLDER)
		gi.centerprintf( ent, "you have the bomb!\n\ntry to setup the bomb\nat the target" );*/

}



/*
===========
ClientBegin

called when a client has finished connecting, and is ready
to be placed into the game.  This will happen every level load.
============
*/
extern void MoveClientToPawnoMatic (edict_t *ent);	// note to Rafael, was causing an undefined warning
extern void ED_CallSpawn (edict_t *ent);

int	num_followers = 0;
follower_t	followers[MAX_FOLLOWERS];

extern int client_connected;

extern qboolean	changing_levels;
extern void Cmd_HolsterBar_f (edict_t *ent);

// snap, extern for raincloud
extern void think_raincloud (edict_t *ent);
extern void think_new_first_raincloud_client(edict_t *self, edict_t *clent);
extern void think_new_first_snowcloud_client(edict_t *self, edict_t *clent);

void ClientBegin (edict_t *ent)
{
	int		i;
	char *a;



	client_connected = 1;

	ent->client = game.clients + (ent - g_edicts - 1);

	// MH: tweaked to retain admin type
	if (keep_admin_status) {
		edict_t *player;
		for (i=0 ; i<maxclients->value ; i++) {
			player = g_edicts + 1 + i;
			if (!player->inuse) continue;
			if (player->client->pers.admin>NOT_ADMIN) {
				gi.cvar_set("modadmin","");
				ent->client->pers.admin=NOT_ADMIN;
				break;
			}
		}
		if (i==maxclients->value) {
			a=gi.cvar("modadmin","",0)->string;
			if (a[0] && !strcmp(a+2,ent->client->pers.ip)) {
				ent->client->pers.admin = atoi(a);
				gi.cvar_set("modadmin","");
				gi.bprintf(PRINT_HIGH,"%s is now admin.\n",ent->client->pers.netname);
			}
		}
	}
	else
		ent->client->pers.admin=NOT_ADMIN;

	a=gi.cvar("rconx","",0)->string;
	if (a[0]) {
		char *s,buf[256];
		strcpy(buf,a);
		if (s=Info_ValueForKey(buf,ent->client->pers.ip)) {
			strcpy(ent->client->pers.rconx,s);
			Info_RemoveKey(buf,ent->client->pers.ip);
			gi.cvar_set("rconx",buf);
		}
	}

	ent->client->pers.lastpacket = curtime; // MH: update last packet time

	// snap - get initial fov setting from client (MH: now handled in ClientUserinfoChanged)
/*	ent->client->ps.fov = ent->oldfov = atoi(Info_ValueForKey(ent->client->pers.userinfo, "fov"));
	if (ent->client->ps.fov < 90)
		ent->client->ps.fov = ent->oldfov = 90;
	else if (ent->client->ps.fov > 160)
		ent->client->ps.fov = ent->oldfov = 160;*/

//CDEATH - Added elements initialisation from CTF
// send weather effects
	{
		edict_t *cloud = NULL;
		while (cloud = G_Find(cloud, FOFS(classname), "elements_raincloud"))
			think_new_first_raincloud_client(cloud, ent);
		while (cloud = G_Find(cloud, FOFS(classname), "elements_snowcloud"))
			think_new_first_snowcloud_client(cloud, ent);
	}

	if (deathmatch->value)
	{
/* CDEATH - Disabled old elements code.
		// snap - send raincloud entity info to the client, if raincloud ent used in map
		if(level.raincloud_number > 0)
			think_raincloud (ent);
*/
		// MH: check the client version if just connected
		if (!JB_IsBot(ent) && !ent->client->resp.enterframe)
			check_version(ent);

		// MH: get mouse sensitivity (skip for KPX native FOV zoom sensitivity clients)
		if (!JB_IsBot(ent) && !ent->client->pers.kpx_clzs)
		{
			gi.WriteByte(13);
			gi.WriteString(va("%s $sensitivity\n",sens_check));
			gi.unicast(ent, true);
		}

		// MH: clear the respawning variables
		InitClientResp (ent->client);

		//snap, keep player stats thru rounds in a map, clear on map change
		ent->client->pers.bagcash = 0;
		ent->client->pers.currentcash = 0;
		ent->client->resp.score = 0;
		ent->client->resp.deposited = 0;

		// snap, newstuff. init client that connected
		ent->scope = OFF;
		ent->radio_power = 1;
		ent->client->pers.team = 0;
		ent->skins[0] = 0;
		ent->move_frame = 0;
		ent->client->resp.is_spawn = false;
		ent->crashType = CRASH_NORMAL;
		ent->pastVIP = FALSE;

		ent->playing_ingame = FALSE;
		ClientBeginDeathmatch (ent);

		// MH: start with MOTD screen
		ent->client->showscores = SCORE_MOTD;

		return;
	}


	ent->cast_group = 1;

	// Ridah, copy the episode_flags over
	ent->episode_flags = ent->client->pers.episode_flags;

	level.speaktime = 0;

	// if there is already a body waiting for us (a loadgame), just
	// take it, otherwise spawn one from scratch
	if (ent->inuse == true)
	{
		// the client has cleared the client side viewangles upon
		// connecting to the server, which is different than the
		// state when the game is saved, so we need to compensate
		// with deltaangles
		for (i=0 ; i<3 ; i++)
			ent->client->ps.pmove.delta_angles[i] = ANGLE2SHORT(ent->client->ps.viewangles[i]);
	}
	else
	{
		// a spawn point will completely reinitialize the entity
		// except for the persistant data that was initialized at
		// ClientConnect() time
		G_InitEdict (ent);
		ent->classname = "player";
		InitClientResp (ent->client);
		PutClientInServer (ent);
	}

	if (level.intermissiontime)
	{
		MoveClientToIntermission (ent);
	}
	else if (level.cut_scene_time)
	{
		MoveClientToCutScene (ent);
	}
	else if (level.pawn_time || strstr (level.mapname, "pawn_"))
	{
		level.pawn_time = 1.0;
		MoveClientToPawnoMatic (ent);
	}
	else if (strstr (level.mapname, "bar_"))
	{
		level.bar_lvl = true;
		Cmd_HolsterBar_f (ent);
		
		if (level.episode == 1)
		{
		//ent->episode_flags |= EP_BAR_FIRST_TIME;
		//ent->client->pers.episode_flags |= EP_BAR_FIRST_TIME;
		EP_Skidrow_Register_EPFLAG (ent, EP_BAR_FIRST_TIME);
		}
		else if (level.episode == 2)
		{
			EP_Skidrow_Register_EPFLAG (ent, EP_PV_BAR_FIRST_TIME);
		}
		
	}
	else if (strstr(level.mapname, "office_"))
	{
		level.bar_lvl = true;
		Cmd_HolsterBar_f (ent);
		
		if (level.episode == 2)
		{
			EP_Skidrow_Register_EPFLAG (ent, EP_PV_OFFICE_FIRST_TIME);
		}
	}
	else
	{
		
		// send effect if in a multiplayer game
		if (game.maxclients > 1)
		{
			gi.WriteByte (svc_muzzleflash);
			gi.WriteShort (ent-g_edicts);
			gi.WriteByte (MZ_LOGIN);
			gi.multicast (ent->s.origin, MULTICAST_PVS);

			gi.bprintf (PRINT_HIGH, "%s entered the game\n", ent->client->pers.netname);
		}
		
	}

	// Ridah, restore any following characters
	if (num_followers > 0)
	{
		int j, k;
		follower_t	*fol;
		edict_t		*newent, *spawnspot;
		qboolean	killed, fakespawn;

		if (num_followers > MAX_FOLLOWERS)
			num_followers = MAX_FOLLOWERS;

		for (i=0; i<num_followers; i++)
		{
			fol = &followers[i];
			killed = false;

			// spawn a similar entity

			newent = G_Spawn();

			// copy the necessary data for spawning
			newent->classname = gi.TagMalloc( strlen( fol->classname ) + 1, TAG_LEVEL );
			strcpy( newent->classname, fol->classname );

			if (fol->name)
			{
				newent->name = gi.TagMalloc( strlen( fol->name ) + 1, TAG_LEVEL );
				strcpy( newent->name, fol->name );
			}

			if (fol->art_skins)
			{
				newent->art_skins = gi.TagMalloc( strlen( fol->art_skins ) + 1, TAG_LEVEL );
				strcpy( newent->art_skins, fol->art_skins );
			}

			newent->cast_info.scale = fol->scale;
			newent->head = fol->head;
			newent->cast_group = 1;
			newent->spawnflags = fol->spawnflags;
			newent->count = fol->count;

			// find a spawn spot
			spawnspot = NULL;
			while (1)
			{
				if (!(spawnspot = G_Find( spawnspot, FOFS(classname), "info_player_coop" )))
					break;

				if (VectorDistance( spawnspot->s.origin, ent->s.origin ) > 384)
					continue;

				if (!ValidBoxAtLoc( spawnspot->s.origin, tv(-16, -16, -24), tv(16, 16, 48), NULL, MASK_PLAYERSOLID|CONTENTS_MONSTERCLIP ))
				{
					if(developer->value)
						gi.dprintf( "WARNING: coop spawn in solid at: %i, %i, %i\n", (int)spawnspot->s.origin[0], (int)spawnspot->s.origin[1], (int)spawnspot->s.origin[2] );
					continue;
				}

				if (!(spawnspot->spawnflags & 0x10000000))
				{
					spawnspot->spawnflags |= 0x10000000;
					break;
				}
			}

			fakespawn = false;

			if (!spawnspot)
			{
				vec3_t	 vec;

				gi.dprintf( "** WARNING: Unable to find a coop spawn for %s. Hacking a spawn spot.\n", fol->classname );

				spawnspot = G_Spawn();
				AngleVectors( ent->s.angles, vec, NULL, NULL );

				VectorMA( ent->s.origin, -48*(i+1), vec, spawnspot->s.origin );
				VectorCopy( ent->s.angles, spawnspot->s.angles );

				fakespawn = true;
			}

			VectorCopy( spawnspot->s.origin, newent->s.origin );
			newent->s.origin[2] += 1;
			
			VectorCopy( spawnspot->s.angles, newent->s.angles );

			if (fakespawn)
				G_FreeEdict( spawnspot );

			// add it to the characters listing
			if (killed)
			{
				level.characters[j] = newent;
			}
			else
			{
				AddCharacterToGame( newent );
			}


			// spawn it!
			ED_CallSpawn( newent );		// will get added to the game in here


			// make them aware of and hired by us
			AI_RecordSighting( newent, ent, 64 );		// dist = 64 will do, will get updated next sight anyway
			level.global_cast_memory[newent->character_index][ent->character_index]->flags |= (MEMORY_HIRED | MEMORY_HIRE_FIRST_TIME | MEMORY_HIRE_ASK);

			// make them follow us
			newent->leader = ent;

			// restore pain skins
			for (j=0; j<newent->s.num_parts; j++)
			{
				for (k=0; k<MAX_MODELPART_OBJECTS; k++)
				{
					newent->s.model_parts[j].skinnum[k] += (byte)fol->skinofs[j][k];
				}
			}

			// restore health
			newent->health = fol->health;
			newent->max_health = fol->max_health;

		}

		num_followers = 0;

		// clear coop spawnflags
		spawnspot = NULL;
		while (1)
		{
			if (!(spawnspot = G_Find( spawnspot, FOFS(classname), "info_player_coop" )))
				break;

			spawnspot->spawnflags &= ~0x10000000;
		}
	}

	// make sure all view stuff is valid
	ClientEndServerFrame (ent);

	// Ridah, if we've come from another level, save the current game (fixes hired guy's disappearing after restarting a level after dying)
	if (changing_levels)
	{
		gi.SaveCurrentGame();
		changing_levels = false;
	}
	
}

void maxrate_think(edict_t *self)
{
	edict_t *ent=self->owner;
	char *r=Info_ValueForKey(ent->client->pers.userinfo,"rate");
	gi.cprintf(ent, PRINT_HIGH, "Server restricting rate to %s\n",r);
	G_FreeEdict(self);
}

void nameclash_think(edict_t *self)
{
	gi.cprintf(self->owner, PRINT_HIGH, "Another player on the server is already using this name.\n");
	G_FreeEdict(self);
}

/*
===========
ClientUserInfoChanged

called whenever the player updates a userinfo variable.

The game can override any of the settings in place
(forcing skins or names, etc) before copying it off.
============
*/

static qboolean Crash_SkinMatchesTeam (const char *skinstr, int team, char **valid_models)
{
	const char *slash;
	char model[MAX_QPATH];
	size_t mlen;
	int i;
	qboolean model_ok = false;

	if (!skinstr || !skinstr[0])
		return false;
	slash = strrchr (skinstr, '/');
	if (!slash || slash == skinstr)
		return false;
	mlen = (size_t)(slash - skinstr);
	if (mlen >= sizeof(model))
		return false;
	memcpy (model, skinstr, mlen);
	model[mlen] = '\0';
	for (i = 0; valid_models[i]; i++)
	{
		if (!Q_stricmp (model, valid_models[i]))
		{
			model_ok = true;
			break;
		}
	}
	if (!model_ok)
		return false;

	if (strlen (slash) < 12 || slash[4] != ' ' || slash[8] != ' ')
		return false;
	if (team == 1)
		return (strncmp (slash + 5, "056", 3) == 0 && strncmp (slash + 9, "057", 3) == 0) ? true : false;
	if (team == 2)
		return (strncmp (slash + 5, "031", 3) == 0 && strncmp (slash + 9, "031", 3) == 0) ? true : false;
	return false;
}

void ClientUserinfoChanged (edict_t *ent, char *userinfo)
{
	char	*s,*s2;
//	char	*fog;
	int		playernum;
	char	*extras;
    int     fIgnoreName = 0,a;

	// check for malformed or illegal info strings
	if (!Info_Validate(userinfo))
	{
		// strcpy (userinfo, "\\name\\badinfo\\skin\\male_thug/018 016 010\\extras\\0");
		strcpy (userinfo, "\\name\\badinfo\\skin\\male_thug/009 019 017\\extras\\0");
	}

	// set name
    /* Standard Logging - don't change name */
/*    if( '\0' != ent->client->pers.netname[0] )
    {
        Info_SetValueForKey (userinfo, "name", ent->client->pers.netname);
        fIgnoreName = 1;
    }
*/    
	// set name
	if (JB_IsBot(ent))
	{
		jb_bot_t *jb = JB_GetBot(ent);
		if (jb && jb->bot_netname[0])
			strcpy(ent->client->pers.netname, jb->bot_netname);
		s = ent->client->pers.netname;
	}
	else
	{
	s = Info_ValueForKey (userinfo, "name");
	if (JB_SanitizeHumanName(s, 32))
		Info_SetValueForKey (userinfo, "name", s);
	if (s2=strchr(s,'%')) {
		while (s2=strchr(s,'%')) *s2=' ';
		Info_SetValueForKey (userinfo, "name", s);
	}
	a = strlen(s);
	if (a > 13)
		a = 13; // MH: limit names to 13 chars (max shown in scoreboard)
	while (--a >= 0)
		if (s[a] > ' ')
			break;
	if (a < 0) // blank name
	{
			s=NAME_BLANK_STR;
	} else {
		if (s[a + 1])
		{
			s[a + 1] = 0;
			Info_SetValueForKey(userinfo, "name", s); // MH: set truncated name
		}

    // Standard Logging - stop name clashes
    if( !fIgnoreName )
    {
        edict_t		*cl_ent;
        unsigned int i;

        for (i=0 ; i<game.maxclients ; i++)
        {
            cl_ent = g_edicts + 1 + i;
            if( cl_ent->inuse &&
                (cl_ent != ent) &&
                !strcmp(cl_ent->client->pers.netname, s) )
            {
				// MH: only delay message if they are connecting
				if (!ent->client->resp.enterframe)
				{
					edict_t *thinker;
					thinker = G_Spawn();
					thinker->think = nameclash_think;
					thinker->nextthink = level.time + 2 + random()*2;
					thinker->owner = ent;
				}
				else
					gi.cprintf(ent, PRINT_HIGH, "Another player on the server is already using this name.\n");
				s = NAME_CLASH_STR;

                Info_SetValueForKey (userinfo, "name", s);
				break; // MH: only need 1 clash
            }
        }
    }
	}
    // Standard Logging

    if( !fIgnoreName )
    {
        // start - Standard Logging
        // Has the player got a name
/*        if( strlen(ent->client->pers.netname) )
        {
            // has the name changed
            if( strcmp( ent->client->pers.netname, s ) )
            {
                // Standard Logging -  log player rename
                sl_LogPlayerRename( &gi,
                                    ent->client->pers.netname,
                                    s,
                                    level.time );
            }
        }
*/        // end - Standard Logging

        strncpy (ent->client->pers.netname, s, sizeof(ent->client->pers.netname)-1);
    }
	}

	if (!JB_IsBot(ent) && CheckNameBan(s))
		KICKENT(ent,"%s is being kicked because they're banned!\n");

	// check maxrate
	s = Info_ValueForKey (userinfo, "rate");
	if (strlen(s) && (a=atoi(s))) {
		if ((int)maxrate->value && a>(int)maxrate->value && (int)maxrate->value<15000) { // MH: the server will limit to 15000 so don't bother with higher here
			if (!ent->client->resp.enterframe) {
				edict_t *thinker;
				thinker = G_Spawn();
				thinker->think = maxrate_think;
				thinker->nextthink = level.time + 2 + random()*2;
				thinker->owner = ent;
			} else {
				gi.cprintf(ent, PRINT_HIGH, "Server restricting rate to %d\n",(int)maxrate->value);
/*				{
					char buf[32];
					sprintf(buf,"rate %d\n",(int)maxrate->value);
					gi.WriteByte(13);
					gi.WriteString(buf);
					gi.unicast(ent, true);
				}*/
			}
			Info_SetValueForKey( userinfo, "rate", va("%i", (int)maxrate->value) );
		}
	}

	// KPX client capability userinfo flags (crdr=smooth radar, clzs=native FOV zoom sens, ctrm=team/model arms, cgmn=HD G-Man VIP 1P arms, ver=kpx)
	s = Info_ValueForKey (userinfo, "crdr");
	ent->client->pers.kpx_crdr = (s && atoi(s) != 0) ? true : false;
	s = Info_ValueForKey (userinfo, "clzs");
	ent->client->pers.kpx_clzs = (s && atoi(s) != 0) ? true : false;
	s = Info_ValueForKey (userinfo, "ctrm");
	ent->client->pers.kpx_ctrm = (s && atoi(s) != 0) ? true : false;
	s = Info_ValueForKey (userinfo, "cgmn");
	ent->client->pers.kpx_cgmn = (s && atoi(s) != 0) ? true : false;
	{
		const char *pnas = Info_ValueForKey (userinfo, "pnas");
		const char *ver_s = Info_ValueForKey (userinfo, "ver");
		ent->client->pers.kpx_client = (ent->client->pers.kpx_crdr || ent->client->pers.kpx_clzs
			|| ent->client->pers.kpx_ctrm || ent->client->pers.kpx_cgmn
			|| (pnas && pnas[0])
			|| (ver_s && ver_s[0] && (strstr (ver_s, "kpx") || strstr (ver_s, "KPX")))) ? true : false;
	}

	// set skin
	s = Info_ValueForKey (userinfo, "skin");

	{
		// MH: set a spectator's skin too, to avoid model/skin downloads. VIP skin set lower down
		// NOTE: skin order is "HEAD BODY LEGS"
		static char *valid_models_stock[] = { "male_thug", NULL };
		static char *valid_models_extra[] = { "male_thug", "female_chick", "male_runt", NULL };
		char **valid_models = (crash_extra_models && crash_extra_models->value) ? valid_models_extra : valid_models_stock;
		static char *valid_skinsets[][2][2][2] =
			// ordering here is {"LEGS", "BODY"}
			{
				{	// male_thug
					{{"057","056"}, {"057","056"}},		// Team 1
					{{"031","031"}, {"031","031"}}		// Team 2
				},
				{	// female_chick
					{{"057","056"}, {"057","056"}},		// Team 1
					{{"031","031"}, {"031","031"}}		// Team 2
				},
				{	// male_runt (legs shared with thug)
					{{"057","056"}, {"057","056"}},		// Team 1
					{{"031","031"}, {"031","031"}}		// Team 2
				}
			};
		int pteam = ent->client->pers.team;
		qboolean use_cached = (!JB_IsBot(ent)
			&& ent->skins[0]
			&& ent->move_frame > 0
			&& level.framenum < (ent->move_frame + 10)
			&& ent->crashType != CRASH_VIP
			&& (pteam == 1 || pteam == 2)
			&& Crash_SkinMatchesTeam (ent->skins, pteam, valid_models));

		if (use_cached)
		{
			Info_SetValueForKey (userinfo, "skin", ent->skins);
		}
		else
		{
			const char *slash;
			char model_buf[MAX_QPATH];
			char head[4];
			char tempstr[MAX_QPATH];
			int i, valid, model_index, num_models;
			int team_idx = (pteam == 1) ? 0 : ((pteam == 2) ? 1 : (rand() & 1));
			const char *body_code, *legs_code;

			num_models = 0;
			while (valid_models[num_models])
				num_models++;

			valid = false;
			model_index = 0;
			slash = s ? strrchr (s, '/') : NULL;

			if (!slash || slash == s)
			{
				model_index = 0;
				valid = true;
			}
			else
			{
				size_t mlen = (size_t)(slash - s);
				if (mlen >= sizeof(model_buf))
					mlen = sizeof(model_buf) - 1;
				memcpy (model_buf, s, mlen);
				model_buf[mlen] = '\0';

				for (i = 0; valid_models[i]; i++)
				{
					if (!Q_stricmp (model_buf, valid_models[i]))
					{
						valid = true;
						model_index = i;
						break;
					}
				}

				if (!valid)
				{
					model_index = -1;
					for (i = 0; valid_models[i]; i++)
					{
						if (!Q_strncasecmp (model_buf, valid_models[i], 4))
						{
							model_index = i;
							break;
						}
					}
					if (model_index < 0)
						model_index = rand() % num_models;
				}
			}

			/* Extract 3-character head code (must be exact length 3 so client crosshair team check aligns) */
			strcpy (head, "001");
			if (slash && slash[1] && slash[2] && slash[3]
				&& slash[1] > ' ' && slash[2] > ' ' && slash[3] > ' '
				&& (slash[4] == '\0' || slash[4] == ' '))
			{
				head[0] = slash[1];
				head[1] = slash[2];
				head[2] = slash[3];
				head[3] = '\0';
			}

			body_code = valid_skinsets[model_index][team_idx][0][1];
			legs_code = valid_skinsets[model_index][team_idx][0][0];
			Com_sprintf (tempstr, sizeof(tempstr), "%s/%s %s %s",
				valid_models[model_index], head, body_code, legs_code);

			Info_SetValueForKey (userinfo, "skin", tempstr);
			if (pteam == 1 || pteam == 2)
				strcpy (ent->skins, tempstr);
			else
				ent->skins[0] = '\0';
		}
	}

	// now check it again after the filtering, and set the Gender accordingly
	s = Info_ValueForKey (userinfo, "skin");

	// Standard Crash 0.6 VIP skin (G-Man VIP is strictly client-side optional via cl_crash_gman_vip)
	if (ent->client->pers.team == 1 && ent->crashType == CRASH_VIP)
		s = "male_vip/001 056 057";

	if ((strstr(s, "female") == s))
		ent->gender = GENDER_FEMALE;
	else if ((strstr(s, "male") == s) || (strstr(s, "thug")))
		ent->gender = GENDER_MALE;
	else
		ent->gender = GENDER_NONE;

	extras = Info_ValueForKey (userinfo, "extras");

	playernum = ent-g_edicts-1;

	// combine name and skin into a configstring
	gi.configstring (KPX_CS_PLAYERSKINS()+playernum, va("%s\\%s %s", ent->client->pers.netname, s, extras) );


	// MH: allow "fov" changes (90 or above) when not using scope
	ent->oldfov = atoi(Info_ValueForKey(userinfo, "fov"));
	if (ent->oldfov < 90)
		ent->oldfov = 90;
	else if (ent->oldfov > 160)
		ent->oldfov = 160;
	if (ent->scope == OFF)
		ent->client->ps.fov = ent->oldfov;


	/*
	{
		vec3_t vars1, vars2;

		fog = Info_ValueForKey (userinfo, "fogcolor");

		if (strlen (fog) == 17)
		{
			int i, cnt;
			char *varR, *varG, *varB;
			
			for (i=0; i<17; i++)
			{
				if (i < 5)
				{
					varR[i] = fog[i];
				}
				else if (i == 5)
					continue;
				else if (i < 11)
				{
					varG[i-5] = fog[i];
				}
				else if (i == 11)
					continue;
				else
				{
					varB[i-11] = fog[i];
				}
			}

			vars1[0] = atof (varR);
			vars1[1] = atof (varG);
			vars1[2] = atof (varB);

			gi.WriteByte (svc_temp_entity);
			gi.WriteByte (TE_FOG_BRUSH);

			gi.WritePosition (vars1);
			gi.WritePosition (vars2);

			gi.multicast (ent->s.origin, MULTICAST_PVS);

			gi.dprintf ("fog color <%s %s %s>\n", varR, varG, varB); 
		}
		else
			gi.dprintf ("must be in <0.000 0.000 0.000> format\n");
	}
	*/

	// handedness
	s = Info_ValueForKey (userinfo, "hand");
	if (strlen(s))
	{
		ent->client->pers.hand = atoi(s);
	}

	// client exe version & patch level
	s = Info_ValueForKey (userinfo, "ver");
	if (s && strlen(s))
	{
		ent->client->pers.version = atoi(s);
		if (!strncmp(s, "121p", 4))
			ent->client->pers.patched = atoi(s + 4);
		else if (!strncmp(s, "122kpx", 6) || strstr(s, "kpx") || strstr(s, "KPX"))
			ent->client->pers.patched = 4; // KPX supports all MH patch v3/v4 HUD tokens ("dt", etc.)
	}
	else if (!ent->client->pers.version)
	{
		ent->client->pers.version = 100;
	}

	// screen width (for 4x2 end-of-game map vote thumbnail grid)
	{
		qboolean is_kpx = ent->client->pers.kpx_client;
		if (!is_kpx && ent->client->pers.version >= 122)
			is_kpx = true;
		if (!is_kpx)
		{
			s = Info_ValueForKey (userinfo, "pnas");
			if (s && s[0])
				is_kpx = true;
		}
		if (!is_kpx)
		{
			s = Info_ValueForKey (userinfo, "clzs");
			if (s && s[0])
				is_kpx = true;
		}
		if (!is_kpx)
		{
			s = Info_ValueForKey (userinfo, "crdr");
			if (s && s[0])
				is_kpx = true;
		}
		if (!is_kpx)
		{
			s = Info_ValueForKey (userinfo, "ver");
			if (s && s[0] && (strstr (s, "kpx") || strstr (s, "KPX")))
				is_kpx = true;
		}

		s = Info_ValueForKey (userinfo, "gl_mode");
		if (s && s[0])
		{
			s2 = strchr (s, '(');
			if (s2)
				ent->client->pers.screenwidth = atoi (s2 + 1);
			else if (is_kpx)
				ent->client->pers.screenwidth = 1280;
			else
			{
				switch (atoi (s))
				{
				case 0: ent->client->pers.screenwidth = 640; break;
				case 1: ent->client->pers.screenwidth = 800; break;
				case 2: ent->client->pers.screenwidth = 960; break;
				case 3: ent->client->pers.screenwidth = 1024; break;
				case 4: ent->client->pers.screenwidth = 1152; break;
				default: ent->client->pers.screenwidth = 1280; break;
				}
			}
		}
		else
		{
			// KPX and clients that do not report gl_mode in userinfo: default to 1280 for the 4x2 thumbnail grid
			ent->client->pers.screenwidth = 1280;
		}
	}

	s = Info_ValueForKey (userinfo, "ip");
	if (strlen(s))
	{
		strcpy(ent->client->pers.ip,s);
	}

	// save off the userinfo in case we want to check something later
	if (ent->client->pers.userinfo != userinfo)
	{
		strncpy (ent->client->pers.userinfo, userinfo, sizeof(ent->client->pers.userinfo)-1);
		ent->client->pers.userinfo[sizeof(ent->client->pers.userinfo)-1] = '\0';
	}

	if (ent->inuse && ent->health > 0 && !ent->deadflag && ent->client->ps.gunindex)
		Crash_ApplyViewmodelArms (ent);
}


/*
===========
ClientConnect

Called when a player begins connecting to the server.
The game can refuse entrance to a client by returning false.
If the client is allowed, the connection process will continue
and eventually get to ClientBegin()
Changing levels will NOT cause this to be called again, but
loadgames will.
============
*/
qboolean ClientConnect (edict_t *ent, char *userinfo)
{
	char	*value;
//	char    *skinvalue;
//	int		i;
//snap, not needed because rejoin feature disabled



	ent->client = NULL;
	ent->inuse = false;
	ent->flags = 0; // MH: reset flags
	ent->skins[0]=0;
	ent->move_frame=0;
	ent->scope = OFF;
	ent->recoiltime = 1;

	if (!JB_IsSpawningBot())
		JB_OnHumanConnect (ent);

	// check to see if they are on the banned IP list
	if (!JB_IsSpawningBot())
	{
		value = Info_ValueForKey (userinfo, "ip");
		if (SV_FilterPacket(value))
		{
			// MH: reason to give the client
			if (kpded2)
				Info_SetValueForKey(userinfo, "rejmsg", "Banned.");
			return false;
		}

		// check for a password
		value = Info_ValueForKey (userinfo, "password");
		if (strcmp(password->string, value) != 0)
			return false;
		
		if (CheckPlayerBan (userinfo))
		{
			// MH: reason to give the client
			if (kpded2)
				Info_SetValueForKey(userinfo, "rejmsg", "Banned.");
			return false;
		}
	}

// Ridah, if this isn't a loadgame, try to add them to the character list
	if (!deathmatch->value && (ent->inuse == false))
	{
		if (!AddCharacterToGame(ent))
		{
			return false;
		}
	}
// Ridah, done.

	// they can connect
	ent->client = game.clients + (ent - g_edicts - 1);

	// if there is already a body waiting for us (a loadgame), just
	// take it, otherwise spawn one from scratch
	if (ent->inuse == false)
	{
		// clear the respawning variables
		InitClientResp (ent->client);
		if (!game.autosaved || !ent->client->pers.weapon) {
			memset(&ent->client->pers, 0, sizeof(ent->client->pers)); // MH: just clear the whole thing
			InitClientPersistant (ent->client, ent);
		}

		// JOSEPH 14-MAR-99
		if (!strcmp(level.mapname, "sr1") || !strcmp(level.mapname, "kpcut1"))
		{
			if (!(game.maxclients > 1))
			{
				ent->client->pers.health = 68;
				ent->health = 68;
			}	
		}
		// END JOSEPH	
	}

	// MH: moved here from ClientUserinfoChanged (0.6d)
	value = Info_ValueForKey(userinfo, "ip");
	if (value && value[0])
		strncpy(ent->client->pers.ip, value, sizeof(ent->client->pers.ip) - 1);

	// MH: get the client's country from kpded2
	if (kpded2)
	{
		value = Info_ValueForKey (userinfo, "country");
		strncpy(ent->client->pers.country, value, sizeof(ent->client->pers.country) - 1);
	}

	// client exe version (MH: 0.6d)
	value = Info_ValueForKey(userinfo, "ver");
	if (value && strlen(value))
	{
		ent->client->pers.version = atoi(value);
		if (!strncmp(value, "121p", 4))
			ent->client->pers.patched = atoi(value + 4);
		else if (!strncmp(value, "122kpx", 6) || strstr(value, "kpx") || strstr(value, "KPX"))
			ent->client->pers.patched = 4;
	}
	else
		ent->client->pers.version = 100;

	ent->client->resp.enterframe = 0;
	ClientUserinfoChanged (ent, userinfo);

/*	// snap - get initial fov setting from client
	ent->client->ps.fov = ent->oldfov = atoi(Info_ValueForKey(ent->client->pers.userinfo, "fov"));
	if (ent->client->ps.fov < 90)
		ent->client->ps.fov = ent->oldfov = 90;
	else if (ent->client->ps.fov > 160)
		ent->client->ps.fov = ent->oldfov = 160;
*/
	if (game.maxclients > 1)
	{
		edict_t	*doot;
		int j;

		// MH: log the client's country
		if (ent->client->pers.country[0])
			gi.dprintf ("%s (%s) connected from %s\n", ent->client->pers.netname, ent->client->pers.ip, ent->client->pers.country);
		else
			gi.dprintf ("%s (%s) connected\n", ent->client->pers.netname,ent->client->pers.ip);
		// MH: notify everyone of the connecting player
		for_each_player (doot,j)
			if ((doot->client->pers.admin == ADMIN) || (doot->client->pers.rconx[0]))
			{
				// MH: display the client's country
				if (ent->client->pers.country[0])
					gi.cprintf(doot, PRINT_CHAT, "%s (%s) connected from %s\n", ent->client->pers.netname, ent->client->pers.ip, ent->client->pers.country);
				else
					gi.cprintf(doot, PRINT_CHAT, "%s (%s) connected\n", ent->client->pers.netname,ent->client->pers.ip);
			}
			else // MH: also tell non-admins about the connecting player
			{
				// MH: display the client's country
				if (ent->client->pers.country[0])
					gi.cprintf(doot, PRINT_CHAT, "%s connected from %s\n", ent->client->pers.netname, ent->client->pers.country);
				else
					gi.cprintf(doot, PRINT_CHAT, "%s connected\n", ent->client->pers.netname);
			}
	}

	// Ridah, make sure they have to join a team

	if (teamplay->value)
		ent->client->pers.team = 0;

/* check to see if a player was disconnected
	i = 0;
	skinvalue = Info_ValueForKey (userinfo, "skin");
	while (i < level.player_num)
	{
		if (!teamplay->value)
			if ((Q_stricmp (ent->client->pers.netname,playerlist[i].netname) == 0) && 
				(Q_stricmp (skinvalue,playerlist[i].skin) == 0))
				ent->client->showscores = SCORE_REJOIN;
			else;
		else if (Q_stricmp (ent->client->pers.netname,playerlist[i].netname) == 0)
				ent->client->showscores = SCORE_REJOIN;

		i++;
	}
snap, disabled this
*/

	if (!teamplay->value) ent->client->pers.spectator = PLAYING;

	ent->client->pers.lastpacket = curtime; // MH: set last packet time

	return true;
}
/*
qboolean ClientConnect (edict_t *ent, char *userinfo)
{
	char	*value, *skinvalue;
	int		i;

	ent->client = NULL;
	ent->inuse = false;
	ent->skins[0]=0;
	ent->move_frame=0;

	// check to see if they are on the banned IP list
	value = Info_ValueForKey (userinfo, "ip");
	if (SV_FilterPacket(value))
		return false;

	// check for a password
	value = Info_ValueForKey (userinfo, "password");
	if (strcmp(password->string, value) != 0)
		return false;
	
	if (CheckPlayerBan (userinfo))
		return false;

// Ridah, if this isn't a loadgame, try to add them to the character list
	if (!deathmatch->value && (ent->inuse == false))
	{
		if (!AddCharacterToGame(ent))
		{
			return false;
		}
	}
// Ridah, done.

	// they can connect
	ent->client = game.clients + (ent - g_edicts - 1);

	// if there is already a body waiting for us (a loadgame), just
	// take it, otherwise spawn one from scratch
	if (ent->inuse == false)
	{
		// clear the respawning variables
		InitClientResp (ent->client);
		if (!game.autosaved || !ent->client->pers.weapon) {
			memset(ent->client->pers.rconx,0,32);
			ent->client->pers.textbuf[0]=0;
			InitClientPersistant (ent->client);
		}

		// JOSEPH 14-MAR-99
		if (!strcmp(level.mapname, "sr1") || !strcmp(level.mapname, "kpcut1"))
		{
			if (!(game.maxclients > 1))
			{
				ent->client->pers.health = 68;
				ent->health = 68;
			}	
		}
		// END JOSEPH	
	}

	ent->client->resp.enterframe = 0;
	ClientUserinfoChanged (ent, userinfo);

	if (game.maxclients > 1)
		gi.dprintf ("%s (%s) connected\n", ent->client->pers.netname,ent->client->pers.ip);

	// Ridah, make sure they have to join a team

	if (teamplay->value)
		ent->client->pers.team = 0;

// check to see if a player was disconnected
	i = 0;
	skinvalue = Info_ValueForKey (userinfo, "skin");
	while (i < level.player_num)
	{
		if (!teamplay->value)
			if ((Q_stricmp (ent->client->pers.netname,playerlist[i].netname) == 0) && 
				(Q_stricmp (skinvalue,playerlist[i].skin) == 0))
				ent->client->showscores = SCORE_REJOIN;
			else;
		else if (Q_stricmp (ent->client->pers.netname,playerlist[i].netname) == 0)
				ent->client->showscores = SCORE_REJOIN;

		i++;
	}

	if (!teamplay->value) ent->client->pers.spectator = PLAYING;

	for (i=1;i<=maxclients->value;i++) {
		if (g_edicts[i].inuse && g_edicts[i].client && g_edicts[i].client->pers.rconx[0]) {
			cprintf(g_edicts+i,PRINT_HIGH,"%s is connecting\n",ent->client->pers.netname);
		}
	}

	return true;
}*/

/*
===========
ClientDisconnect

Called when a player drops from the server.
Will not be called between levels.
============
*/
void ClientDisconnect (edict_t *ent)
{
	int		playernum;
	int		i;

	if (!ent->client || !ent->client->pers.connected) // MH: added connected check
		return;

	// MH: check they have fully connected (might be cancelled connection)
	if (ent->inuse)
	{
		KPX_DoorClearOpener (ent);
		KPX_CrashKickClear (ent);
		KPX_CrashBal_OnDisconnect (ent);
		// snap, bombholder drops bomb now if they disconnect
		if(ent->crashType == CRASH_BOMBHOLDER){ 
			gitem_t		*item;
			edict_t		*drop;

			item = FindItem("bomb"); 

			drop = Drop_Item (ent, item);
			
			drop->spawnflags = DROPPED_PLAYER_ITEM;

			ent->crashType = CRASH_NORMAL;

			gi.bprintf (PRINT_HIGH, "%s Dropped The Bomb!\n", ent->client->pers.netname);
		}

		// snap, VIP left the game, team2 wins
		if (!level.roundover && ent->crashType == CRASH_VIP)
		{
			ent->crashType = CRASH_NORMAL;

			level.round_end_frame = level.framenum;
			level.roundover = TRUE;
			level.roundover_type = VIP_LEFT;

		}

		// MH: cancel their vote
		if (ent->client->resp.vote == CALLED_VOTE)
		{
			if (level.voteset == VOTE_ON_BOTS)
				JB_VoteClear ();
			level.voteset = NO_VOTES;
		}

		// send effect
		gi.WriteByte (svc_muzzleflash);
		gi.WriteShort (ent-g_edicts);
		gi.WriteByte (MZ_LOGOUT);
		gi.multicast (ent->s.origin, MULTICAST_PVS);

		gi.unlinkentity (ent);
		ent->s.modelindex = 0;
		ent->s.num_parts = 0;
		ent->solid = SOLID_NOT;
		ent->inuse = false;
		ent->playing_ingame = false; // MH:

		// MH: moved from above to clear things before ChaseNext
		for (i = 1; i <= maxclients->value; i++)
		{
			if (!g_edicts[i].inuse)
				continue;
			if (!g_edicts[i].client)
				continue;
			if (g_edicts[i].client->chase_target == ent)
				ChaseNext(&g_edicts[i], 0); // MH: chase someone else (fixed arg!)
		}

		// MH: moved from below
		playernum = ent-g_edicts-1;
		gi.configstring (KPX_CS_PLAYERSKINS()+playernum, "");
	}

	// MH: kpded2 sets ping negative if they are reconnecting
	if (kpded2 && ent->client->ping < 0)
		gi.bprintf (PRINT_HIGH, "%s is reconnecting\n", ent->client->pers.netname);
	else
		gi.bprintf (PRINT_HIGH, "%s checked out\n", ent->client->pers.netname);

	// MH: moved from above
	ent->classname = "disconnected";
	ent->client->pers.connected = false;
	if (!JB_IsBot(ent))
		JB_OnHumanDisconnect (ent);
}

//==============================================================


edict_t	*pm_passent;

// pmove doesn't need to know about passent and contentmask
#if __linux__
// MH: callee_pop_aggregate_return attribute allows modern GCC to be used
trace_t	__attribute__((callee_pop_aggregate_return(0))) PM_trace (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end)
#else
trace_t	PM_trace (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end)
#endif
{
	if (pm_passent->health > 0)
	{
		if (nav_dynamic->value)	// if dynamic on, get blocked by MONSTERCLIP brushes as the AI will be
			return gi.trace (start, mins, maxs, end, pm_passent, MASK_PLAYERSOLID | CONTENTS_MONSTERCLIP);
		else
			return gi.trace (start, mins, maxs, end, pm_passent, MASK_PLAYERSOLID);
	}
	else
		return gi.trace (start, mins, maxs, end, pm_passent, MASK_DEADSOLID);
}

unsigned CheckBlock (void *b, int c)
{
	int	v,i;
	v = 0;
	for (i=0 ; i<c ; i++)
		v+= ((byte *)b)[i];
	return v;
}
void PrintPmove (pmove_t *pm)
{
	unsigned	c1, c2;

	c1 = CheckBlock (&pm->s, sizeof(pm->s));
	c2 = CheckBlock (&pm->cmd, sizeof(pm->cmd));
	Com_Printf ("sv %3i:%i %i\n", pm->cmd.impulse, c1, c2);
}

/*
==============
ClientThink

This will be called once for each client frame, which will
usually be a couple times for each server frame.
==============
*/
void ClientThink (edict_t *ent, usercmd_t *ucmd)
{
	gclient_t	*client;
	edict_t	*other;
	int		i, j;
	pmove_t	pm;
//	vec3_t	bike_premove_vel;
	float	xyspeed;

	ent->client->pers.lastpacket = Sys_Milliseconds(); // MH: get packet's time

	// MH: kpded2 temporarily sets "ping" to current ping (instead of average) for ClientThink - retain it for more precise antilag
	ent->client->currentping = ent->client->ping;

	// disabled velocity capping
	// snap, hit by bullet, slow them down
/*	if(ent->hitframe+5 >= level.framenum){
		xyspeed = (sqrt(ent->velocity[0]*ent->velocity[0] + ent->velocity[1]*ent->velocity[1]));
		if ( xyspeed >100.0){
			ent->velocity[0]*=100.0/xyspeed;
			ent->velocity[1]*=100.0/xyspeed;
		}
	}
*/

	if (ucmd->forwardmove|ucmd->sidemove|ucmd->upmove)
		ent->move_frame=level.framenum;

	if (ucmd->buttons|ucmd->forwardmove|ucmd->sidemove|ucmd->upmove)
		ent->client->pers.idle = 0; // MH: reset idle timer

	// BOT! (*nothing* uses impulse command so safe to assume)
	if (ucmd->impulse && !JB_IsBot(ent)) {
		gi.dprintf("Received impulse: %s (%d)\n",ent->client->pers.netname,ucmd->impulse);
		KICKENT(ent,"%s is being kicked for using a bot!\n");
	}

	level.current_entity = ent;
	client = ent->client;

	// snap, not needed
	/*
	// JOSEPH 24-FEB-99
	if (level.cut_scene_end_count)
	{
		level.cut_scene_end_count--;

		if (!level.cut_scene_end_count)
			level.cut_scene_camera_switch = 0;
	}
	// END JOSEPH
*/
	if (level.intermissiontime)
	{
		client->ps.pmove.pm_type = PM_FREEZE;
		// can exit intermission after five seconds

// snap
//		if (level.time > level.intermissiontime + 11.0 && (ucmd->buttons & BUTTON_ANY) )
//			level.exitintermission = true;

		return;
	}

	// snap, not needed
	/*
	// RAFAEL
	else if (level.cut_scene_time)
	{
		client->ps.pmove.pm_type = PM_FREEZE;
		
		// note to self
		// need to do any precanned player move stuff
		
		if (level.time > level.cut_scene_time + 5.0 
			&& (ucmd->buttons & BUTTON_ANY) )
			level.cut_scene_time = 0;

		return;
	}
	else if (level.pawn_time)
	{
		client->ps.pmove.pm_type = PM_FREEZE;
		return;
	}
	*/

	pm_passent = ent;

	// set up for pmove
	memset (&pm, 0, sizeof(pm));

	if (ent->client->chase_target)
	{
		// 0.6d: cycle chase modes (LOCKED -> FREE -> EYECAM)
		if (ucmd->upmove && 10 < (level.framenum - ent->client->chase_check))
		{
			ent->client->chase_check = level.framenum;
			ent->client->chasemode++;
			if (ent->client->chasemode >= CHASE_COUNT)
				ent->client->chasemode = CHASE_1ST;

			if (ent->client->prechase_ps.fov)
			{
				if (ent->client->chasemode == CHASE_FREE)
				{
					ent->client->prechase_ps.pmove.delta_angles[PITCH] = ANGLE2SHORT(ent->client->ps.viewangles[PITCH] - ent->client->resp.cmd_angles[PITCH] + 10);
					ent->client->prechase_ps.pmove.delta_angles[YAW] = ANGLE2SHORT(ent->client->ps.viewangles[YAW] - ent->client->resp.cmd_angles[YAW]);
				}
				ent->client->ps = ent->client->prechase_ps;
			}
			ent->client->resp.scoreboard_frame = 0;
		}
		if (ent->solid != SOLID_NOT)
		{
			ChaseStop(ent);
		}
		else
		{
			if (ent->client->chasemode != CHASE_FREE)
				return;
			goto chasing;
		}
	}

	if (ent->flags & FL_CHASECAM)
	{
		client->ps.pmove.pm_flags |= PMF_CHASECAM;
	}
	else
	{
		client->ps.pmove.pm_flags &= ~PMF_CHASECAM;
	}

	if (ent->movetype == MOVETYPE_NOCLIP)
		client->ps.pmove.pm_type = PM_SPECTATOR;
/*
	// Ridah, Hovercars
	else if (ent->flags & FL_HOVERCAR)
	{
		ent->viewheight = 0;
		client->ps.pmove.pm_type = PM_HOVERCAR;

		ent->s.renderfx |= RF_REFL_MAP;		// FIXME: remove this once this flag is set in .mdx
	}
	else if (ent->flags & FL_HOVERCAR_GROUND)
	{
		ent->viewheight = 0;
		client->ps.pmove.pm_type = PM_HOVERCAR_GROUND;

		ent->s.renderfx |= RF_REFL_MAP;		// FIXME: remove this once this flag is set in .mdx
	}
	else if (ent->flags & FL_BIKE)
	{
		client->ps.pmove.pm_type = PM_BIKE;

		ent->s.renderfx |= RF_REFL_MAP;		// FIXME: remove this once this flag is set in .mdx

		if ((client->latched_buttons & BUTTON_ACTIVATE) && (ent->duration < level.time))
		{	// Thruster
			VectorScale( ent->velocity, 2, ent->velocity );
			ent->duration = level.time + 4;

			client->kick_angles[PITCH] = -20;

			gi.cprintf( ent, PRINT_HIGH, "Sound Todo: Thruster\n");
		}

		VectorCopy( ent->velocity, bike_premove_vel );
	}
	else if (ent->flags & FL_CAR)
	{
		// Cars don't use client-side prediction

		client->ps.pmove.pm_type = PM_CAR;
		client->ps.pmove.pm_flags |= PMF_NO_PREDICTION;

		ent->s.renderfx |= RF_REFL_MAP;		// FIXME: remove this once this flag is set in .mdx

		// Set the pmove up as usual..

		client->ps.pmove.gravity = sv_gravity->value;
		pm.s = client->ps.pmove;

		if (memcmp(&client->old_pmove, &pm.s, sizeof(pm.s)))
		{
			pm.snapinitial = true;
		}

		pm.cmd = *ucmd;

		pm.trace = PM_trace;	// adds default parms

		pm.pointcontents = gi.pointcontents;

		// do controls, then get outta here

		Veh_ProcessFrame( ent, ucmd, &pm );

		goto car_resume;
	}*/
	// done.

	else if (ent->s.modelindex != 255)
		client->ps.pmove.pm_type = PM_GIB;
	else if (ent->deadflag)
		client->ps.pmove.pm_type = PM_DEAD;
	else
	{

		// snap, disabled this, not using jetpack etc..
/*		if (ent->flags & FL_JETPACK){
			client->ps.pmove.pm_type = PM_NORMAL_WITH_JETPACK;	// Ridah, debugging
			gi.dprintf( "SOUND TODO: Jet Pack firing\n" );
			ent->s.sound = gi.soundindex("weapons/flame_thrower/flamepilot.wav");	// this should go into G_SetClientSound()
		}
		else */
		if (ent->playing_ingame && Crash_IsRoundHoldActive ())
		{
			// Pre-round hold: block movement and firing, allow weapon switching;
			// set PMF_NO_PREDICTION so high-ping clients don't predict forward and rubberband back
			ucmd->buttons &= ~BUTTON_ATTACK;
			client->buttons &= ~BUTTON_ATTACK;
			client->latched_buttons &= ~BUTTON_ATTACK;
			ucmd->forwardmove = 0;
			ucmd->sidemove = 0;
			ucmd->upmove = 0;
			client->ps.pmove.pm_type = PM_NORMAL;
			client->ps.pmove.pm_flags |= PMF_NO_PREDICTION;
		}
		else
		{
			client->ps.pmove.pm_type = PM_NORMAL;
			if (!ent->client->chase_target)
				client->ps.pmove.pm_flags &= ~PMF_NO_PREDICTION;
		}
		

	}

chasing:

	if (client->kpx_kick_airlock)
	{
		vec3_t lnorm;
		if (!ent->groundentity)
			client->kpx_kick_airlock_left_ground = true;
		if ((ent->groundentity != NULL && (client->kpx_kick_airlock_left_ground || (level.time - client->kpx_kick_airlock_time) > 0.25f))
			|| ent->deadflag || ent->health <= 0 || ent->waterlevel >= 2
			|| client->ps.pmove.pm_type != PM_NORMAL
			|| KPX_FindAdjacentLadder (ent, lnorm))
		{
			KPX_CrashKickAirlockClear (ent);
		}
		else if (!ent->groundentity && !client->pers.kpx_client)
		{
			client->ps.pmove.pm_flags |= PMF_NO_PREDICTION;
		}
	}

	client->ps.pmove.gravity = sv_gravity->value;
	pm.s = client->ps.pmove;

	// KPX bm_team_softcoll + KPX Layer B 32-bit PmoveEx dual support
	{
		edict_t	*soft_ents[256];
		int		soft_count = 0;
		int		pm_org32[3];
		int		pm_vel32[3];
		qboolean use_kpx_pm = (kpx_active && kpx_PmoveEx) ? true : false;

		if (use_kpx_pm)
		{
			for (i=0 ; i<3 ; i++)
			{
				pm_org32[i] = KPX_FloatToCoord32 (ent->s.origin[i]);
				pm_vel32[i] = KPX_FloatToCoord32 (ent->velocity[i]);
				pm.s.origin[i] = KPX_ClampShort (pm_org32[i]);
				pm.s.velocity[i] = KPX_ClampShort (pm_vel32[i]);
			}

			if (memcmp(&client->old_pmove, &pm.s, sizeof(pm.s)) ||
				memcmp(client->kpx_old_pmove.origin, pm_org32, sizeof(pm_org32)) ||
				memcmp(client->kpx_old_pmove.velocity, pm_vel32, sizeof(pm_vel32)))
			{
				pm.snapinitial = true;
			}
		}
		else
		{
			for (i=0 ; i<3 ; i++)
			{
				pm.s.origin[i] = ent->s.origin[i]*8;
				// MH: make sure the velocity can overflow ("trigger_push" may exceed the limit) for back-compatibility (newer GCC may otherwise give 0x8000)
				pm.s.velocity[i] = (int)(ent->velocity[i]*8);
			}

			if (memcmp(&client->old_pmove, &pm.s, sizeof(pm.s)))
			{
				pm.snapinitial = true;
			}
		}

		pm.cmd = *ucmd;
		if (client->kpx_kick_airlock && !ent->groundentity)
		{
			pm.cmd.forwardmove = 0;
			pm.cmd.sidemove = 0;
			pm.cmd.upmove = 0;
		}
		pm.trace = PM_trace;	// adds default parms
		pm.pointcontents = gi.pointcontents;

		if (bm_team_softcoll && bm_team_softcoll->value && deathmatch->value &&
			client->pers.team && ent->solid == SOLID_BBOX && !ent->deadflag &&
			ent->health > 0 && ent->movetype == MOVETYPE_WALK)
		{
			int max_cl = (int)maxclients->value;
			float ent_feet = ent->s.origin[2] + ent->mins[2];
			float ent_head = ent->s.origin[2] + ent->maxs[2];
			if (max_cl > 256)
				max_cl = 256;
			for (i = 1; i <= max_cl; i++)
			{
				edict_t *mate = &g_edicts[i];
				float oth_feet, oth_head;
				if (mate == ent || !mate->inuse || !mate->client)
					continue;
				if (mate->client->pers.team != client->pers.team)
					continue;
				if (mate->solid != SOLID_BBOX || mate->deadflag || mate->health <= 0)
					continue;
				oth_feet = mate->s.origin[2] + mate->mins[2];
				oth_head = mate->s.origin[2] + mate->maxs[2];
				if (ent_feet >= oth_head - 8.0f || oth_feet >= ent_head - 8.0f)
					continue;
				mate->solid = SOLID_NOT;
				soft_ents[soft_count++] = mate;
			}
		}

		if (use_kpx_pm)
		{
			kpx_PmoveEx (&pm, pm_org32, pm_vel32);

			client->ps.pmove = pm.s;
			client->old_pmove = pm.s;
			for (i=0 ; i<3 ; i++)
			{
				client->kpx_pmove.origin[i] = pm_org32[i];
				client->kpx_pmove.velocity[i] = pm_vel32[i];
				client->kpx_old_pmove.origin[i] = pm_org32[i];
				client->kpx_old_pmove.velocity[i] = pm_vel32[i];
				client->ps.pmove.origin[i] = KPX_ClampShort (pm_org32[i]);
				client->ps.pmove.velocity[i] = KPX_ClampShort (pm_vel32[i]);
				client->old_pmove.origin[i] = client->ps.pmove.origin[i];
				client->old_pmove.velocity[i] = client->ps.pmove.velocity[i];
			}

			ent->footsteptype = pm.footsteptype;

			for (i=0 ; i<3 ; i++)
			{
				ent->s.origin[i] = KPX_Coord32ToFloat (pm_org32[i]);
				ent->velocity[i] = KPX_Coord32ToFloat (pm_vel32[i]);
			}
		}
		else
		{
			// perform a pmove
			gi.Pmove (&pm);

			// save results of pmove
			client->ps.pmove = pm.s;
			client->old_pmove = pm.s;

			// JOSEPH 1-SEP-98
			ent->footsteptype = pm.footsteptype;

			for (i=0 ; i<3 ; i++)
			{
				ent->s.origin[i] = pm.s.origin[i]*0.125;
				ent->velocity[i] = pm.s.velocity[i]*0.125;
			}
		}

		if (soft_count > 0)
		{
			float dt = (float)ucmd->msec * 0.001f;
			float push_x = 0.0f, push_y = 0.0f;
			float max_overlap = 0.0f;
			float ent_feet = ent->s.origin[2] + ent->mins[2];
			float ent_head = ent->s.origin[2] + ent->maxs[2];

			for (i = 0; i < soft_count; i++)
				soft_ents[i]->solid = SOLID_BBOX;

			if (dt < 0.001f) dt = 0.001f;
			if (dt > 0.1f) dt = 0.1f;

			for (i = 0; i < soft_count; i++)
			{
				edict_t *mate = soft_ents[i];
				float oth_feet = mate->s.origin[2] + mate->mins[2];
				float oth_head = mate->s.origin[2] + mate->maxs[2];
				float dx, dy, dist2d, rx, ry, tx, ty, side, nx, ny, nlen, frac, scale;
				float vlen, cur_proj, max_v, add_v;

				if (ent_feet >= oth_head - 8.0f || oth_feet >= ent_head - 8.0f)
					continue;

				dx = ent->s.origin[0] - mate->s.origin[0];
				dy = ent->s.origin[1] - mate->s.origin[1];
				dist2d = (float)sqrt (dx * dx + dy * dy);
				if (dist2d >= 32.0f)
					continue;

				vlen = (float)sqrt (ent->velocity[0] * ent->velocity[0] + ent->velocity[1] * ent->velocity[1]);
				if (dist2d < 0.5f)
				{
					int pair_seed = (int)(ent - g_edicts) + (int)(mate - g_edicts);
					float ang = (float)(pair_seed & 7) * 0.78539816f;
					float sgn = (ent > mate) ? 1.0f : -1.0f;
					rx = sgn * (float)cos (ang);
					ry = sgn * (float)sin (ang);
					dist2d = 0.0f;
				}
				else
				{
					rx = dx / dist2d;
					ry = dy / dist2d;
				}

				if (vlen > 20.0f)
				{
					float lat_pos;
					tx = -ent->velocity[1] / vlen;
					ty =  ent->velocity[0] / vlen;
					lat_pos = dx * tx + dy * ty;
					if (lat_pos > 1.0f)
						side = 1.0f;
					else if (lat_pos < -1.0f)
						side = -1.0f;
					else
						side = (ent > mate) ? 1.0f : -1.0f;
					nx = rx * 0.25f + tx * side * 0.97f;
					ny = ry * 0.25f + ty * side * 0.97f;
				}
				else
				{
					nx = rx;
					ny = ry;
				}
				nlen = (float)sqrt (nx * nx + ny * ny);
				if (nlen > 0.001f) { nx /= nlen; ny /= nlen; }

				frac = (32.0f - dist2d) / 32.0f;
				if (frac > max_overlap)
					max_overlap = frac;
				scale = 0.45f + 0.55f * frac;

				max_v = 170.0f * scale;
				cur_proj = ent->velocity[0] * nx + ent->velocity[1] * ny;
				if (cur_proj < max_v)
				{
					add_v = 1150.0f * scale * dt;
					if (cur_proj + add_v > max_v)
						add_v = max_v - cur_proj;
					push_x += nx * add_v;
					push_y += ny * add_v;
				}

				if (mate->movetype == MOVETYPE_WALK && !mate->deadflag && mate->health > 0)
				{
					float omax = 155.0f * scale;
					float oproj = -(mate->velocity[0] * nx + mate->velocity[1] * ny);
					if (oproj < omax)
					{
						float oadd = 1050.0f * scale * dt;
						if (oproj + oadd > omax)
							oadd = omax - oproj;
						mate->velocity[0] -= nx * oadd;
						mate->velocity[1] -= ny * oadd;
						mate->client->ps.pmove.velocity[0] = (short)(mate->velocity[0] * 8.0f);
						mate->client->ps.pmove.velocity[1] = (short)(mate->velocity[1] * 8.0f);
					}
				}
			}

			if (max_overlap > 0.0f)
			{
				float damp = 1.0f - 2.8f * max_overlap * dt;
				if (damp < 0.75f) damp = 0.75f;
				ent->velocity[0] *= damp;
				ent->velocity[1] *= damp;
			}
			if (push_x != 0.0f || push_y != 0.0f || max_overlap > 0.0f)
			{
				ent->velocity[0] += push_x;
				ent->velocity[1] += push_y;
				client->ps.pmove.velocity[0] = (short)(ent->velocity[0] * 8.0f);
				client->ps.pmove.velocity[1] = (short)(ent->velocity[1] * 8.0f);
				client->old_pmove.velocity[0] = client->ps.pmove.velocity[0];
				client->old_pmove.velocity[1] = client->ps.pmove.velocity[1];
			}
		}
	}

	VectorCopy (pm.mins, ent->mins);
	VectorCopy (pm.maxs, ent->maxs);

	client->resp.cmd_angles[0] = SHORT2ANGLE(ucmd->angles[0]);
	client->resp.cmd_angles[1] = SHORT2ANGLE(ucmd->angles[1]);
	client->resp.cmd_angles[2] = SHORT2ANGLE(ucmd->angles[2]);

	// Ridah, Hovercars
	if (!(ent->flags & (FL_HOVERCAR | FL_HOVERCAR_GROUND)))
	// done.
	if (ent->groundentity && !pm.groundentity && (pm.cmd.upmove >= 10) && (pm.waterlevel == 0))
	{
		int rval;
		rval = rand()%100;
		if (rval > 66)	
			gi.sound(ent, CHAN_VOICE, gi.soundindex("*jump1.wav"), 1, ATTN_NORM, 0);
		else if (rval > 33)
			gi.sound(ent, CHAN_VOICE, gi.soundindex("*jump2.wav"), 1, ATTN_NORM, 0);
		else
			gi.sound(ent, CHAN_VOICE, gi.soundindex("*jump3.wav"), 1, ATTN_NORM, 0);
			
		PlayerNoise(ent, ent->s.origin, PNOISE_SELF);
		// BEGIN Snap, bunnyhop
		//store this jump frame
		ent->jump_framenum = level.framenum;
	}
	if (!ent->groundentity && pm.groundentity) // client landing
		ent->land_framenum = level.framenum;
	if (ent->land_framenum == ent->jump_framenum){  // they did a doublejump
		if(ent->strafejump_count == 0)
			ent->firstjump_frame = level.framenum;
		ent->strafejump_count++;
		ent->land_framenum--;  // so they wont be equal
	}
	if(ent->strafejump_count == 2){
		if(ent->firstjump_frame >= level.framenum - 50){   // they are bunnyhopping
			xyspeed = (sqrt(ent->velocity[0]*ent->velocity[0] + ent->velocity[1]*ent->velocity[1]));
			if ( xyspeed >300.0){
				ent->velocity[0]*=300.0/xyspeed;
				ent->velocity[1]*=300.0/xyspeed;
			}
		}
		ent->strafejump_count = 0;
	}

/*
#if !DEMO
	// bikestuff
	if (ent->flags & (FL_BIKE) || ent->flags & (FL_HOVERCAR | FL_HOVERCAR_GROUND) )
	{
		
		int		oldbikestate;
		qboolean accel = false;
		static  int bikegear = 0;
		float	xyspeed;
		static	float	old_xyspeed;
		vec3_t	xyvel;

		if (ent->flags & FL_BIKE)
		{
			vec3_t diffvec;
			float	difflength, prelength;

			VectorSubtract( bike_premove_vel, ent->velocity, diffvec );

			difflength = VectorLength( diffvec );
			prelength = VectorLength( bike_premove_vel );

			if (	((prelength > 300) && (difflength >= 300)))
//				||	((VectorLength( bike_premove_vel ) > 300) && (DotProduct(bike_premove_vel, ent->velocity) < 0)))
			{
				gi.dprintf( "SOUND TODO: CRASH!\n" );
			}
			else if (pm.wall_collision)
			{
				gi.dprintf( "SOUND TODO: Scraped wall\n");
			}
		}

		VectorCopy( ent->velocity, xyvel );
		xyvel[2] = 0;

		xyspeed = VectorLength( xyvel );
		
		oldbikestate = ent->bikestate;

		if (ucmd->forwardmove > 0 && ((old_xyspeed < xyspeed) || xyspeed>50))
		{
			//gi.dprintf ("ACCEL: %5.3f\n", xyspeed);
			accel = true;
			ent->bikestate = 2;
		}
		else
		{
			//gi.dprintf ("NO ACCEL: %5.3f\n", xyspeed);
			if (ent->bikestate == 2)
				ent->bikestate = 1;
			else if (ent->bikestate == 1)
			{
				if (xyspeed < 100)
					ent->bikestate = 0;
			}
		}

		// need a state change check
		
		if (ent->biketime < level.time || oldbikestate != ent->bikestate)	
		{
			if (xyspeed < 400 && (accel == false))
			{
				if ((bikegear <= 1) || ent->biketime < level.time)
				{
					gi.sound ( ent, CHAN_VOICE, gi.soundindex ("motorcycle/idle.wav"), 0.5, ATTN_NORM, 0);
					ent->s.sound = 0;
					ent->biketime = level.time + 2.4;
				}

				bikegear = 0;
			}
			else 
			{
				if (accel)
				{
					bikegear = (int)floor((xyspeed+100) / 280);

					if (oldbikestate == 0 || bikegear == 0)
					{
						gi.sound ( ent, CHAN_VOICE, gi.soundindex ("motorcycle/accel1.wav"), 1, ATTN_NORM, 0);
						ent->s.sound = 0;
						ent->biketime = level.time + 1.8;
						bikegear = 1;
					}
					else
					{
						if (bikegear == 1)
						{
							gi.sound ( ent, CHAN_VOICE, gi.soundindex ("motorcycle/accel2.wav"), 1, ATTN_NORM, 0);
							ent->s.sound = 0;
							ent->biketime = level.time + 2.4;
						}
						else if (bikegear == 2)
						{
							gi.sound ( ent, CHAN_VOICE, gi.soundindex ("motorcycle/accel3.wav"), 1, ATTN_NORM, 0);
							ent->s.sound = 0;
							ent->biketime = level.time + 2.4;
						}

						else	// TODO: high speed rev (looped)
						{
//							gi.sound ( ent, CHAN_VOICE, gi.soundindex ("motorcycle/running.wav"), 1, ATTN_NORM, 0);
							ent->s.sound = gi.soundindex ("motorcycle/running.wav");
							ent->biketime = level.time + 9999;
							ent->volume = 1.0;
						}

					}
				}
				else
				{
					ent->s.sound = 0;
					gi.sound ( ent, CHAN_VOICE, gi.soundindex ("motorcycle/decel.wav"), 1, ATTN_NORM, 0);

					bikegear--;
					if (bikegear > 0 && xyspeed > 100)
					{
						ent->biketime = level.time + 0.7 - (0.2 * bikegear);
						bikegear = 0;		// only do this short one once
					}
					else
					{
						bikegear = 0;
						ent->biketime = level.time + 2.4;
					}
				}
			}
		}

		old_xyspeed = xyspeed;
	}
#endif // DEMO
*/
// END Snap
	ent->viewheight = pm.viewheight;
	ent->waterlevel = pm.waterlevel;
	ent->watertype = pm.watertype;
	ent->groundentity = pm.groundentity;
	if (client->kpx_kick_airlock)
	{
		vec3_t lnorm;
		if (!ent->groundentity)
			client->kpx_kick_airlock_left_ground = true;
		if ((ent->groundentity != NULL && (client->kpx_kick_airlock_left_ground || (level.time - client->kpx_kick_airlock_time) > 0.25f))
			|| ent->waterlevel >= 2 || KPX_FindAdjacentLadder (ent, lnorm))
			KPX_CrashKickAirlockClear (ent);
	}
	if (pm.groundentity)
	{
		ent->groundentity_linkcount = pm.groundentity->linkcount;

		// if standing on an AI, get off
		if (pm.groundentity->svflags & SVF_MONSTER)
		{
			VectorSet( ent->velocity, rand()%400 - 200, rand()%400 - 200, 200 );

			if (pm.groundentity->maxs[2] == pm.groundentity->cast_info.standing_max_z)
			{	// duck
				if (pm.groundentity->cast_info.move_crouch_down)
					pm.groundentity->cast_info.currentmove = pm.groundentity->cast_info.move_crouch_down;
				pm.groundentity->maxs[2] = DUCKING_MAX_Z;
			}

			// avoid
			pm.groundentity->cast_info.avoid( pm.groundentity, ent, false );

		}
	}

	if (ent->deadflag)
	{
		if (dm_ragdoll_corpses && dm_ragdoll_corpses->value)
		{
			client->ps.viewangles[ROLL] = 0;
			client->ps.viewangles[PITCH] = 30;
			client->ps.viewangles[YAW] = client->killer_yaw;
		}
		else
		{
			client->ps.viewangles[ROLL] = 40;
			client->ps.viewangles[PITCH] = -15;
			client->ps.viewangles[YAW] = client->killer_yaw;
		}
	}
	else
	{
		VectorCopy (pm.viewangles, client->v_angle);
		VectorCopy (pm.viewangles, client->ps.viewangles);
	}

	gi.linkentity (ent);

	{
		qboolean prev_act_held = client->kpx_activate_held;
		client->kpx_last_forwardmove = ucmd->forwardmove;
		if (ucmd->buttons & BUTTON_ACTIVATE)
			client->kpx_activate_held = true;
		if (ent->movetype != MOVETYPE_NOCLIP)
			G_TouchTriggers (ent);
		client->kpx_activate_held = prev_act_held;
	}

	// touch other objects
	for (i=0 ; i<pm.numtouch ; i++)
	{
		other = pm.touchents[i];
		for (j=0 ; j<i ; j++)
			if (pm.touchents[j] == other)
				break;
		if (j != i)
			continue;	// duplicated
		if (!other->touch)
			continue;
		other->touch (other, ent, NULL, NULL);
	}

	// JOSEPH 22-JAN-99
	// Activate button is pressed
	if (((client->latched_buttons|client->buttons) & BUTTON_ACTIVATE))
	{
		edict_t		*trav, *best;
		float		best_dist=9999, this_dist;
	
		// find the nearest pull-enabled object 
		trav = best = NULL;
		while (trav = findradius( trav, ent->s.origin, 48 ))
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
			cplane_t plane;
			
			plane.type = 123;
			best->touch (best, ent, &plane, NULL);	
		
			// Slow down the player
			// JOSEPH 24-MAY-99
			ent->velocity[0] /= 8;
			ent->velocity[1] /= 8;
			// END JOSEPH
		}
	}
	// END JOSEPH

// snap - not used
/*
#if !DEMO
car_resume:
#endif
*/
	client->oldbuttons = client->buttons;
	client->buttons = ucmd->buttons;
	client->latched_buttons |= client->buttons & ~client->oldbuttons;
	client->kpx_last_forwardmove = ucmd->forwardmove;
	if (client->buttons & BUTTON_ACTIVATE)
	{
		client->kpx_seen_btn_activate = true;
		client->kpx_activate_held = false;
	}
	KPX_DoorNoteClientThink (ent);
	KPX_CrashKickThink (ent);

	// save light level the player is standing on for
	// monster sighting AI
	ent->light_level = ucmd->lightlevel;
	
	// KPX crash_easy_bomb: crouch + hold +activate in bomb site or over armed bomb auto-switches & arms/disarms
	if (crash_easy_bomb && crash_easy_bomb->value && !Crash_IsRoundHoldActive () && ent->playing_ingame && !ent->deadflag && ent->health > 0)
	{
		qboolean act_crouch = ((client->kpx_activate_held || ((client->latched_buttons|client->buttons) & BUTTON_ACTIVATE))
			&& (client->ps.pmove.pm_flags & PMF_DUCKED));
		qboolean can_plant = (act_crouch && ent->crashType == CRASH_BOMBHOLDER
			&& ent->at_target_frame > (level.framenum - 5) && !level.bomb_activated);
		qboolean can_defuse = (act_crouch && client->pers.team == 1
			&& ent->deactivate_frame > (level.framenum - 5) && level.bomb_activated && !level.defused);

		if (can_plant || can_defuse)
		{
			gitem_t *bitem = FindItem(can_plant ? "bomb" : "defuse");
			if (bitem && client->pers.inventory[ITEM_INDEX(bitem)] > 0)
			{
				if (client->pers.weapon != bitem)
				{
					if (!client->kpx_easy_bomb_active)
					{
						client->kpx_easy_bomb_return = client->pers.weapon;
						client->kpx_easy_bomb_active = true;
					}
					if (client->newweapon != bitem)
					{
						killscope2(ent);
						client->reload_weapon = false;
						client->newweapon = bitem;
						if (client->weaponstate == WEAPON_RELOADING)
							client->weaponstate = WEAPON_READY;
					}
				}
			}
		}
		else if (client->kpx_easy_bomb_active)
		{
			qboolean retract_hold = (crash_bomb_retract && crash_bomb_retract->value != 0.0f
				&& client->kpx_bomb_prog > 0
				&& (client->ps.pmove.pm_flags & PMF_DUCKED)
				&& ((ent->crashType == CRASH_BOMBHOLDER && ent->at_target_frame > (level.framenum - 5) && !level.bomb_activated)
					|| (client->pers.team == 1 && ent->deactivate_frame > (level.framenum - 5) && level.bomb_activated && !level.defused)));
			if (!retract_hold)
			{
				gitem_t *ret = client->kpx_easy_bomb_return;
				client->kpx_easy_bomb_active = false;
				client->kpx_easy_bomb_return = NULL;
				if (ret && ret != client->pers.weapon && client->pers.inventory[ITEM_INDEX(ret)] > 0
					&& client->pers.weapon
					&& (!strcmp(client->pers.weapon->pickup_name, "bomb") || !strcmp(client->pers.weapon->pickup_name, "defuse")))
				{
					client->newweapon = ret;
				}
			}
		}
	}

	// fire weapon from final position if needed
	if (client->latched_buttons & BUTTON_ATTACK)
	{
		if (!client->weapon_thunk)
		{
			client->weapon_thunk = true;
			Think_Weapon (ent);
		}
	}

	Think_FlashLight (ent);

	// snap, not needed
	/*
	// BEGIN:	Xatrix/Ridah/Navigator/18-mar-1998
	if (!deathmatch->value && nav_dynamic->value && !(ent->flags & (FL_HOVERCAR_GROUND | FL_HOVERCAR | FL_BIKE | FL_CAR)))
	{
		static float alpha;

		// check for nodes
		NAV_EvaluateMove( ent );

		// optimize routes (flash screen if lots of optimizations
		if (NAV_OptimizeRoutes( ent->active_node_data ) > 50)
		{
			alpha += 0.05;
			if (alpha > 1)
				alpha = 1;
		}
		else if (alpha > 0)
		{
			alpha -= 0.05;
		}

		if (nav_debug->value)
			ent->client->bonus_alpha = alpha;
	}
	// END:		Xatrix/Ridah/Navigator/18-mar-1998

	// Ridah, new AI
	if (maxclients->value == 1)
	{
		AI_UpdateCharacterMemories( 16 );
	}
	// done.


	// Ridah, special burn surface code for artists
	if ((maxclients->value == 1) && burn_enabled->value)
	{
		static vec3_t	last_endpos;

		if (!(client->buttons & BUTTON_ATTACK))
		{	// next press must draw, since they've just hit the attack button
			last_endpos[0] = -9999;
			last_endpos[1] = -9999;
			last_endpos[2] = -9999;
		}
		else if (num_lpbuf >= 0xFFFF)
		{
			gi.dprintf( "LightPaint buffers are full, you must save to continue painting.\n");
		}
		else
		{
			trace_t tr;
			vec3_t	start, end, fwd;

			VectorCopy( ent->s.origin, start );
			start[2] += ent->viewheight;

			AngleVectors( ent->client->v_angle, fwd, NULL, NULL );

			VectorMA( start, 4000, fwd, end );

			tr = gi.trace( start, NULL, NULL, end, ent, (MASK_OPAQUE & ~CONTENTS_MONSTER) );

			if (tr.fraction < 1 && (VectorDistance( last_endpos, tr.endpos ) > ((float)burn_size->value)*0.5))
			{
				VectorMA( tr.endpos, 1, tr.plane.normal, last_endpos );

				// spawn a burn ent at this location
				gi.WriteByte (svc_temp_entity);
				gi.WriteByte (TE_ART_BURN);
				gi.WritePosition (last_endpos);

				gi.WriteShort( (int)burn_size->value );

				gi.WriteByte ( (int) (255.0 * (float)burn_r->value) );
				gi.WriteByte ( (int) (255.0 * (float)burn_g->value) );
				gi.WriteByte ( (int) (255.0 * (float)burn_b->value) );

				gi.WriteByte ( (int) (127.0 * (float)burn_intensity->value) + 127 );

				gi.multicast (ent->s.origin, MULTICAST_ALL);

				// record this, so we can save them to a file
				lpbuf[num_lpbuf] = malloc( LP_SIZE );

				memcpy( lpbuf[num_lpbuf], last_endpos, 12 );

				*((short *) (lpbuf[num_lpbuf]+12)) = (short) burn_size->value;
				*(lpbuf[num_lpbuf]+14) = (unsigned char) (255.0 * (float)burn_r->value);
				*(lpbuf[num_lpbuf]+15) = (unsigned char) (255.0 * (float)burn_g->value);
				*(lpbuf[num_lpbuf]+16) = (unsigned char) (255.0 * (float)burn_b->value);
				*(lpbuf[num_lpbuf]+17) = (unsigned char) ((127.0 * (float)burn_intensity->value) + 127.0);

				num_lpbuf++;
			}
		}
	}
*/
}


/*
==============
ClientBeginServerFrame

This will be called once for each server frame, before running
any other entities in the world.
==============
*/

void ClientBeginServerFrame (edict_t *ent)
{
	gclient_t	*client;
	int			buttonMask;

	if (ent->kickdelay) {
		if (!--ent->kickdelay) {
			gi.bprintf(PRINT_HIGH,ent->kickmess,ent->client->pers.netname);
			gi.AddCommandString(va("kick %i\n", (int)(ent - g_edicts - 1)));
		}
		return;
	}

	if (ent->moveout_ent && ent->moveout_ent->health <= 0)
	{
		ent->moveout_ent = NULL;
	}

	if (level.intermissiontime)
		return;

	// RAFAEL
	if (level.cut_scene_time)
		return;

	if (level.pawn_time)
		return;

/*
	if (teamplay->value && !ent->client->pers.team && (ent->movetype == MOVETYPE_NOCLIP) && ((int)(level.time*10)%10 == 0))
	{
		gi.centerprintf( ent, "--------------------------------------------------------\n\nYou are a spectator!\n\nPress the corresponding number\nto join a team.\n\nValid teams are:\n\n%12s - 1\n%12s - 2\n\n--------------------------------------------------------\n", team_names[1], team_names[2] );
	}
*/

	client = ent->client;

	// MH: check if they're lagged-out
	if (!JB_IsBot(ent) && client->pers.spectator != SPECTATING && curtime-client->pers.lastpacket >= 5000)
	{
		// 5 seconds since last contact from the client
		gi.bprintf(PRINT_HIGH, "%s has lost contact with the server\n", client->pers.netname);
		// make them a spectator
		Cmd_Spec_f(ent);
	}

	// MH: increase idle timer except when dead (0.6d)
	if (!JB_IsBot(ent) && (ent->playing_ingame == TRUE || !client->pers.team))
		ent->client->pers.idle += FRAMETIME;

	// MH: check if they've been idle for too long
	if (!JB_IsBot(ent) && client->pers.team && client->pers.idle > idle_client->value)
	{
		gi.bprintf(PRINT_HIGH, "%s has been idle for over %d seconds\n", client->pers.netname, (int)idle_client->value);
		// make them a spectator
		Cmd_Spec_f(ent);
	}

	// Ridah, hack, make sure we duplicate the episode flags
	ent->episode_flags |= ent->client->pers.episode_flags;
	ent->client->pers.episode_flags |= ent->episode_flags;

	// run weapon animations if it hasn't been done by a ucmd_t
	if (!client->weapon_thunk)
		Think_Weapon (ent);
	else
		client->weapon_thunk = false;

	KPX_CrashKickThink (ent);
	Think_FlashLight (ent);

	if (ent->deadflag)
	{
		if (level.time <= client->respawn_time)
		{
			// Discard reflex fire clicks during the first 1.0s so they don't cut the death cam short
			client->latched_buttons = 0;
			return;
		}

		// wait for any button just going down
		if (!level.roundover && level.modeset != STARTINGMATCH && level.modeset != FINALCOUNT && level.modeset != PUBLICROUNDSETUP) // MH/KPX: don't respawn or push corpse to bodyque during round transition
		{
			//snap, make the person that dies a spectator, but still on the team
			if(ent->playing_ingame == TRUE && level.modeset == MATCH) // MH: only if in match mode
			{
				qboolean ready_to_spec;

				// we killed the VIP! round is over!
				if(!level.roundover && ent->crashType == CRASH_VIP){

					level.round_end_frame = level.framenum;
					level.roundover = TRUE;
					level.roundover_type = VIP_KILLED;
					// Keep dead VIP in 3rd-person ragdoll death cam during round-end pause
					if (!JB_IsBot(ent))
						return;
				}

				// Give human players a clean ~2.5s 3rd-person ragdoll death cam beat (skippable via fire after 1.0s)
				ready_to_spec = JB_IsBot(ent)
					|| (level.time > client->respawn_time + 1.5f)
					|| ((client->latched_buttons & BUTTON_ATTACK) != 0);
				if (!ready_to_spec)
					return;

				client->latched_buttons = 0;

				// 0.6d: keep crashType until round reset so corpse skin doesn't switch on death
				ent->playing_ingame = FALSE;

				CopyToBodyQue (ent); // MH: copy to body queue first
				ClientBeginDeathmatch( ent );

				return;
			}

			// in deathmatch, only wait for attack button
			if (deathmatch->value)
				buttonMask = BUTTON_ATTACK;
			else
				buttonMask = -1;

			if ( ( client->latched_buttons & buttonMask ) ||
				(deathmatch->value && ((int)dmflags->value & DF_FORCE_RESPAWN) ) )
			{
				respawn(ent);
				client->latched_buttons = 0;
			}
		}
		return;
	}

// BEGIN: Xatrix/Ridah/Navigator/16-apr-1998
	if (!deathmatch->value && !ent->nav_build_data && nav_dynamic->value)
	{
		// create the nav_build_data structure, so we can begin dropping nodes
		ent->nav_build_data = gi.TagMalloc(sizeof(nav_build_data_t), TAG_LEVEL);
		memset(ent->nav_build_data, 0, sizeof(ent->nav_build_data));

		ent->nav_build_data->jump_ent = G_Spawn();
		VectorCopy(ent->maxs, ent->nav_build_data->jump_ent->maxs );
		VectorCopy(ent->mins, ent->nav_build_data->jump_ent->mins );
	}
// END:		Xatrix/Ridah/Navigator/16-apr-1998

	// snap - disabled this
	/*
	// BEGIN:	Xatrix/Ridah/Navigator/23-mar-1998
	// show the debug path
	{
		extern int		showpath_on;
		extern edict_t	*showpath_ent;

		if (showpath_on)
		{
			NAV_Debug_DrawPath(ent, showpath_ent);
		}
	}
	// END:		Xatrix/Ridah/Navigator/23-mar-1998
	*/
	client->latched_buttons = 0;

	if (!(ent->flags & FL_JETPACK))
	{
		ent->client->jetpack_warned = false;

		if (ent->client->jetpack_power < 15.0)
			ent->client->jetpack_power += 0.05;
	}
	else
	{
		ent->client->jetpack_power -= 0.1;

		if (ent->client->jetpack_power <= 0.0)
		{	// disable the jetpack
			gitem_t	*jetpack;

			jetpack = FindItem("Jet Pack");
			jetpack->use( ent, jetpack );
		}
		else if (!ent->client->jetpack_warned && ent->client->jetpack_power < 5.0)
		{
			ent->client->jetpack_warned = true;
			gi.cprintf( ent, PRINT_HIGH, "SOUND TODO: WARNING: Jet Pack power is LOW\n");
		}
	}
}
