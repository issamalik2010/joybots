
// g_teamplay.c - teamplay oriented code

#include "g_local.h"
#include "bot/jb_bot.h"
#include "kpx_balance.h"


#define	CASH_ROLL			10
#define	CASH_BAG			25

#define	MAX_CASH_ITEMS		10		// never spawn more than this many cash items at once
int		num_cash_items;

char *team_names[] = {
	"(spectator)",
	"Dragons",
	"Nikki's Boyz",
	NULL
};

void KPX_ApplyXmasMode (void)
{
	extern int manual_tagset;
	qboolean xmas = (sv_xmas && sv_xmas->value) ? true : false;
	gitem_t *flamethrower = FindItemByClassname ("weapon_flamethrower");
	gitem_t *flametank = FindItemByClassname ("ammo_flametank");
	gitem_t *bazooka = FindItemByClassname ("weapon_bazooka");
	gitem_t *rockets = FindItemByClassname ("ammo_rockets");

	if (!manual_tagset)
	{
		setTeamName (1, xmas ? "Santas" : "Dragons");
		setTeamName (2, xmas ? "Elves" : "Nikki's Boyz");
	}
	if (xmas)
	{
		if (flamethrower)
		{
			flamethrower->pickup_name = "FreezeThrower";
			flamethrower->ammo = "Nitrous";
		}
		if (flametank)
		{
			flametank->pickup_name = "Nitrous";
		}
		if (bazooka)
		{
			bazooka->ammo = "Fairies";
		}
		if (rockets)
		{
			rockets->pickup_name = "Fairies";
			rockets->quantity = 5;
			rockets->pickup_sound = "world/pickups/fairy.wav";
			rockets->world_model = "models/pu_icon/fairy/tris.md2";
			rockets->icon = "/pics/h_fairy.tga";
		}
	}
	else
	{
		if (flamethrower)
		{
			flamethrower->pickup_name = "FlameThrower";
			flamethrower->ammo = "Gas";
		}
		if (flametank)
		{
			flametank->pickup_name = "Gas";
		}
		if (bazooka)
		{
			bazooka->ammo = "Rockets";
		}
		if (rockets)
		{
			rockets->pickup_name = "Rockets";
			rockets->quantity = 5;
			rockets->pickup_sound = "world/pickups/ammo.wav";
			rockets->world_model = "models/pu_icon/rocket/tris.md2";
			rockets->icon = "/pics/h_missle.tga";
		}
	}
}


int	team_cash[3];	// cash per team, 0 is neutral so just ignore

float	last_safe_withdrawal[3];
float	last_safe_deposit[3];

//=====================================================================
// Entity spawn functions

// ....................................................................
// Cash Spawning during GRAB DA LOOT

void cash_touch( edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	float speed;

	if (surf && plane && plane->normal[2] > 0.5)
	{	// let it rest here

		if ((speed = VectorLength( self->velocity )) > 10)
		{
			self->s.angles[ROLL]	= 0;
			self->s.angles[PITCH]	= 0;
			self->avelocity[PITCH]	= 0;
			self->avelocity[ROLL]	= 0;
			self->avelocity[YAW]	*= 0.5;

			// randomize bounce
			VectorAdd( self->velocity, tv( crandom()*speed*0.3, crandom()*speed*0.3, random()*speed*0.15 ), self->velocity );
		}
		else
		{
			VectorClear( self->velocity );
			VectorClear( self->avelocity );
			self->s.angles[PITCH] = 0;
			self->s.angles[ROLL] = 0;

			self->movetype = MOVETYPE_NONE;
		}

		return;
	}

	if (other->client)
	{
		if (other->client->pers.currentcash < MAX_CASH_PLAYER)
		{	// they can hold the cash

			if ((self->currentcash == CASH_BAG) || (self->movetype != MOVETYPE_NONE) || (other->client->ps.pmove.pm_flags & PMF_DUCKED))
			{	// they can pick it up

				Touch_Item( self, other, plane, surf );

				num_cash_items--;

				G_FreeEdict( self );
				return;
			}

		}
	}
}

void cash_kill( edict_t *self )
{
	num_cash_items--;
	G_FreeEdict( self );
}

void cashroll_animate( edict_t *self )
{
	// reduce XY velocity (air friction)
	self->velocity[0] *= 0.9;
	self->velocity[1] *= 0.9;

	if (level.time > (self->timestamp))
	{
		cash_kill( self );
		return;
	}

	if (self->movetype != MOVETYPE_NONE)
	{

		if (VectorDistance( self->s.origin, self->pos1 ) < 1)
			self->count++;
		else
			self->count = 0;

		VectorCopy( self->s.origin, self->pos1 );

		if (self->count > 2)	// rested for 2 frames
		{
			VectorClear( self->velocity );
			VectorClear( self->avelocity );
			self->s.angles[PITCH] = 0;
			self->s.angles[ROLL] = 0;

			self->movetype = MOVETYPE_NONE;
		}
	}

	self->nextthink = level.time + 0.1;
}

void cashspawn_think( edict_t *self )
{
	edict_t	*cash;

	if ((num_cash_items > MAX_CASH_ITEMS) || (level.modeset == MATCHSETUP) || (level.modeset == MATCHCOUNT) || (level.modeset == PREGAME))
	{
		self->nextthink = level.time + self->delay;
		return;
	}

	// spawn some money
	cash = G_Spawn();

	VectorCopy( self->s.origin, cash->s.origin );
	cash->movetype = MOVETYPE_BOUNCE;
	cash->solid = SOLID_TRIGGER;

	AngleVectors( self->s.angles, cash->velocity, NULL, NULL );
	VectorScale( cash->velocity, self->speed, cash->velocity );

	// randomize the velocity a bit
	VectorAdd( cash->velocity, tv( crandom()*self->speed*0.3, crandom()*self->speed*0.3, crandom()*self->speed*0.15 ), cash->velocity );

	if (!shadows->value)
		cash->s.renderfx2 |= RF2_NOSHADOW;

	// FIXME: doh this doesn't work, need to spawn actual item's, so the HUD is updated automatically when picking up

	if (self->type && !strcmp(self->type, "cashroll"))
	{	// small dollar notes
		cash->s.modelindex = gi.modelindex( "models/pu_icon/cash/tris.md2" );
		if (sv_xmas && sv_xmas->value)
			cash->s.skinnum = rand() % 6;
		cash->gravity = 0.1 + random()*0.5;

		cash->think = cashroll_animate;
		cash->nextthink = level.time + 0.1;
		cash->s.angles[PITCH] = 10;
		VectorSet( cash->avelocity, 0, 10000 * cash->gravity, 0 );

		VectorSet( cash->mins, -4, -4, -15 );
		VectorSet( cash->maxs,  4,  4, -13 );

		cash->item = FindItem("Cash");

		cash->currentcash = CASH_ROLL;
		cash->touch = cash_touch;

		cash->timestamp = level.time + 60;

		cash->think = cashroll_animate;
		cash->nextthink = level.time + 0.1;
	}
	else
	{
		cash->s.modelindex = gi.modelindex( "models/pu_icon/money/money_sm.md2" );
		if (sv_xmas && sv_xmas->value)
			cash->s.skinnum = rand() % 6;
		cash->gravity = 1.0;

		VectorSet( cash->mins, -12, -12, -15 );
		VectorSet( cash->maxs,  12,  12,  10 );

		cash->item = FindItem("Small Cash Bag");

		cash->currentcash = CASH_BAG;
		cash->touch = cash_touch;

		cash->think = cash_kill;
		cash->nextthink = level.time + 60;
	}

	num_cash_items++;

	self->nextthink = level.time + self->delay;

}

/*QUAKED dm_cashspawn (0.5 0 1) (-16 -16 -16) (16 16 16)
Spawn location for cash during "Grab da Loot" games

  angle - direction to project cash upon spawning
  speed - speed of projection
  type	- "cashroll" or "cashbag" (more money, longer delay)
*/
void SP_dm_cashspawn( edict_t *self )
{
	if ((int)teamplay->value != 1)
	{
		G_FreeEdict(self);
		return;
	}

	num_cash_items = 0;

	if (self->type && !strcmp(self->type, "cashroll"))
	{
		self->delay = (float)g_cashspawndelay->value;
		gi.modelindex("models/pu_icon/cash/tris.md2");
	}
	else	// bag, so longer delay
	{
		self->delay = (float)g_cashspawndelay->value * (CASH_BAG / CASH_ROLL);
		gi.modelindex("models/pu_icon/money/money_sm.md2");
	}

	if (!self->speed)
		self->speed = 10;

	self->think = cashspawn_think;
	self->nextthink = level.time + self->delay;
}

// ....................................................................
// Safe Bag, used for Grab Da Loot and teamplay Cash-Match 

void safebag_touch( edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	static float	last_touch_time[3];
	static edict_t	*last_touch_ent[3];
	static int		last_touch_count[3];

	if (!other->client)
		return;

	if (level.time < last_touch_time[self->style] || (last_touch_time[self->style] && (last_touch_time[self->style] < (level.time - 2.0)))
		|| (last_touch_ent[self->style] && last_touch_ent[self->style] != other))
	{	// reset
		last_touch_time[self->style] = 0;
		last_touch_ent[self->style] = NULL;
		last_touch_count[self->style] = 0;
	}
	else if (last_touch_time[self->style] == level.time)
	{
		return;
	}
	else
	{
		last_touch_count[self->style]++;
		last_touch_time[self->style] = level.time;

		if (last_touch_count[self->style] > (int)(framerate * (other->client->pers.team == self->style ? 7.5 : 5)))
		{
			// let them go away on their own terms
			T_Damage( other, other, other, vec3_origin, other->s.origin, vec3_origin, 9999, 0, 0, MOD_SAFECAMPER );
			last_touch_count[self->style] = 0;
			return;
		}
	}

	last_touch_ent[self->style] = other;

	if (other->client->pers.team != self->style && level.time < last_safe_withdrawal[self->style] + 1.0)
		return;

	// depositing, or withdrawing?

	if (other->client->pers.team == self->style)
	{	// deposit
		
		if (other->client->pers.currentcash > 0 || other->client->pers.bagcash > 0)
		{
			int	precash, amount;

			precash = team_cash[self->style];

			team_cash[self->style] += other->client->pers.currentcash;
			team_cash[self->style] += other->client->pers.bagcash;
			UpdateScore();

			other->client->resp.deposited += other->client->pers.currentcash;
			other->client->resp.deposited += other->client->pers.bagcash;

			other->client->pers.currentcash = 0;
			other->client->pers.bagcash = 0;
			other->client->kpx_bag_source_team = 0;

			gi.sound(other, CHAN_ITEM, gi.soundindex("world/pickups/cash.wav"), 1, 3, 0);

			// make a droping sound
			gi.positioned_sound(self->s.origin, self, CHAN_ITEM, gi.soundindex("world/doors/dr1_end.wav"), 1, 1, 0);

			// let everyone know how much was deposited
			amount = team_cash[self->style] - precash;
			gi.bprintf( PRINT_MEDIUM, "%s deposited $%i\n", other->client->pers.netname, amount );
			if (!JB_IsBot(other))
			{
				char	kpx_tot[32];
				int		tot = team_cash[self->style];
				if (tot >= 1000)
					Com_sprintf (kpx_tot, sizeof(kpx_tot), "%i,%03i", tot / 1000, tot % 1000);
				else
					Com_sprintf (kpx_tot, sizeof(kpx_tot), "%i", tot);
				gi.centerprintf (other, "You deposited $%i\n%s: $%s\n", amount, team_names[self->style], kpx_tot);
			}
			other->client->stolen = 0;

			if (!other->client->showscores)
			{
				other->client->message_count = amount;
				other->client->message_time = level.time + 2;
				other->client->resp.scoreboard_time = 0;
			}

			last_safe_deposit[self->style] = level.time;
			JB_OnSafeDeposit (other, self->style, amount);
		}

	}
	else if (team_cash[self->style] > 0)
	{	// withdrawal

		if (other->client->pers.bagcash < MAX_BAGCASH_PLAYER)
		{
			int	precash, amount;

			precash = team_cash[self->style];

			team_cash[self->style] -= (MAX_BAGCASH_PLAYER - other->client->pers.bagcash);
			other->client->pers.bagcash += (MAX_BAGCASH_PLAYER - other->client->pers.bagcash);

			if (team_cash[self->style] < 0)
			{	// don't take more than they have
				other->client->pers.bagcash += team_cash[self->style];
				team_cash[self->style] = 0;
			}
			UpdateScore();

			gi.sound(other, CHAN_ITEM, gi.soundindex("world/pickups/cash.wav"), 1, 3, 0);

			// alarm!
			gi.positioned_sound(self->s.origin, self, CHAN_ITEM, gi.soundindex("misc/cashmatch_alarm.wav"), 1, 1, 0);

			// let everyone know how much was stolen
			other->client->stolen = amount = precash - team_cash[self->style];
			gi.bprintf( PRINT_MEDIUM, "%s stole $%i from %s's safe!\n", other->client->pers.netname, amount, team_names[self->style] );
			if (!JB_IsBot(other))
				gi.centerprintf( other, "You stole $%i from %s's safe!\n", amount, team_names[self->style] );

			if (!other->client->showscores)
			{
				other->client->message_count = -amount;
				other->client->message_time = level.time + 2;
				other->client->resp.scoreboard_time = 0;
			}

			last_safe_withdrawal[self->style] = level.time;

			other->client->resp.stole += amount;
			other->client->kpx_bag_source_team = self->style;
			JB_OnSafeSteal (other, self->style, amount);
		}

	}
}

// Safebag think, if a friendly guy has been standing near us for more than a few seconds, make them vulnerable to friendly fire
void safebag_think(edict_t *self)
{
	int	i;
	edict_t *trav;
	qboolean	noenemies = true;
	#define	SAFE_CLOSE_DIST		128
	#define	MAX_TIMEATSAFE		8.0

	// first, check if we have any unwanted enemies around, if so, don't count
	for (i=0; i<maxclients->value; i++)
	{
		trav = &g_edicts[i+1];

		if (!trav->inuse || !trav->client)
			continue;

		if (trav->health <= 0)
			continue;

		if (!trav->client->pers.team || (trav->client->pers.team == self->style))
			continue;

		if (VectorDistance( self->s.origin, trav->s.origin ) > 512)
			continue;

		if (!gi.inPVS( self->s.origin, trav->s.origin ))
			continue;

		noenemies = false;
		break;
	}

	for (i=0; i<maxclients->value; i++)
	{
		trav = &g_edicts[i+1];

		if (!trav->inuse || !trav->client)
			continue;

		if (trav->health <= 0)
			continue;

		if (!trav->client->pers.team || (trav->client->pers.team != self->style))
			continue;

		if (noenemies)
		{

			if (VectorDistance( self->s.origin, trav->s.origin ) > SAFE_CLOSE_DIST)
			{
				trav->client->pers.timeatsafe -= 0.2;

				if (trav->client->pers.timeatsafe < 0)
					trav->client->pers.timeatsafe = 0;
			}
			else
			{
				trav->client->pers.timeatsafe += 0.2;

				if (trav->client->pers.timeatsafe > MAX_TIMEATSAFE)
					trav->client->pers.timeatsafe = MAX_TIMEATSAFE;
			}

			if (trav->client->pers.timeatsafe >= MAX_TIMEATSAFE)
				trav->client->pers.friendly_vulnerable = true;
			else
				trav->client->pers.friendly_vulnerable = false;

		}
		else	// turn off vulnerability, there is an enemy in range
		{
			trav->client->pers.friendly_vulnerable = false;
		}
	}

	self->nextthink = level.time + 0.2;
}

/*QUAKED dm_safebag (0.5 0 1) (-12 -12 -16) (12 12 12)
Bag that holds the money in the safe.

  style - team that this bag belongs to (1 or 2)
*/
void SP_dm_safebag( edict_t *self )
{
	if ((int)teamplay->value != 1)
	{
		G_FreeEdict( self );
		return;
	}

	if (self->style < 1 || self->style > 2)
	{
		gi.dprintf( "dm_safebag has invalid \"style\" at %s, should be 1 or 2.\n", vtos(self->s.origin));
		G_FreeEdict( self );
		return;
	}

	self->s.modelindex = gi.modelindex("models/pu_icon/money/money_lg.md2");
	if (sv_xmas && sv_xmas->value)
		self->s.skinnum = self->style;
	VectorSet( self->mins, -12, -12, -16 );
	VectorSet( self->maxs,  12,  12,  12 );

	self->movetype = MOVETYPE_NONE;
	self->solid = SOLID_TRIGGER;

	gi.linkentity( self );

	self->touch = safebag_touch;
	self->currentcash = 0;	// start with no cash

	self->think = safebag_think;
	self->nextthink = level.time + 2;

	// precache sounds
	gi.soundindex("world/pickups/cash.wav");
	gi.soundindex("world/doors/dr1_end.wav");
	gi.soundindex("misc/cashmatch_alarm.wav");
}


/*QUAKED dm_props_banner (.5 0 1) (-4 -4 -4) (4 4 4)
Temp banner for teamplay

 style = team (1 / 2)
 scale = scale the size up/down (2 = double size)

model="models\props\temp\triangle\small.md2"
*/
void SP_dm_props_banner (edict_t *self)
{
//	vec3_t	end, bestnorm, bestend;
//	float bestdist;
//	int	x,y;
//	trace_t tr;

	if (!deathmatch_value || !teamplay->value)
	{	// remove
		G_FreeEdict (self);
		return;
	}
	
	if (!self->style)
	{
		gi.dprintf( "%s has invalid style (should be 1 or 2) at %s\n", self->classname, vtos(self->s.origin) );
		G_FreeEdict (self);
		return;
	}
/*
	// trace a line back, to get the wall, then go out
	{
		bestdist = 9999;

		for (x=-256; x<300; x+= 256)
		{
			VectorCopy( self->s.origin, end );
			end[0] = self->s.origin[0] + x;
			tr = gi.trace( self->s.origin, NULL, NULL, end, NULL, MASK_SOLID );
			if (tr.fraction < bestdist)
			{
				VectorCopy( tr.plane.normal, bestnorm );
				VectorCopy( tr.endpos, bestend );
				bestdist = tr.fraction;
			}
		}
		for (y=-256; y<300; y+= 256)
		{
			VectorCopy( self->s.origin, end );
			end[1] = self->s.origin[1] + y;
			tr = gi.trace( self->s.origin, NULL, NULL, end, NULL, MASK_SOLID );
			if (tr.fraction < bestdist)
			{
				VectorCopy( tr.plane.normal, bestnorm );
				VectorCopy( tr.endpos, bestend );
				bestdist = tr.fraction;
			}
		}

		vectoangles( bestnorm, self->s.angles );

		VectorMA( bestend, 40 * self->cast_info.scale, bestnorm, self->s.origin );
	}

*/
// Ridah, 1-jun-99, use flag models for now
#if 1
	{
		void think_flag (edict_t *self);

//		self->solid = SOLID_BBOX;
		self->movetype = MOVETYPE_NONE;

		if (self->style == 2)
		{
			self->model = "models/props/flag/flag1.md2";
		}
		else
		{
			self->model = "models/props/flag/flag3.md2";
		}

		self->s.modelindex = gi.modelindex (self->model);

		self->s.renderfx2 |= RF2_NOSHADOW;
		self->s.renderfx |= RF_MINLIGHT;

		if (!self->cast_info.scale)
			self->cast_info.scale = 1;

		self->s.scale = (self->cast_info.scale - 1);

//		VectorMA( bestend, 40 * self->cast_info.scale, bestnorm, self->s.origin );

		/* KPX: removed dead `self->cast_info.scale *= 0.3;` from old triangle banner */

		gi.linkentity (self);

		self->s.effects |= EF_ANIM_ALLFAST_NEW;
		self->s.renderfx2 |= RF2_MODULUS_FRAME;
		self->s.renderfx2 |= RDF_NOLERP;

// Disabled, doesn't animate much, and uses bandwidth
//		self->nextthink = level.time + FRAMETIME *2;
//		self->think = think_flag;
	}

#else // TRIANGULAR ROTATING ICONS

	self->solid = SOLID_NOT;
	self->movetype = MOVETYPE_NONE;

	self->s.skinnum = self->style - 1;

	self->s.renderfx2 |= RF2_NOSHADOW;	
	self->s.renderfx |= RF_MINLIGHT;

	if (!self->cast_info.scale)
		self->cast_info.scale = 1;

	self->s.scale = self->cast_info.scale - 1;

	self->s.modelindex = gi.modelindex ("models/props/temp/triangle/small.md2");

	gi.linkentity (self);

	{
		edict_t *arm;

		arm = G_Spawn();
		arm->solid = self->solid;
		arm->movetype = self->movetype;
		arm->s.renderfx2 |= RF2_NOSHADOW;
		arm->s.scale = self->s.scale;

		VectorCopy( self->s.origin, arm->s.origin );
		VectorCopy( self->s.angles, arm->s.angles );

		arm->s.modelindex = gi.modelindex ("models/props/temp/triangle/arm.md2");
		gi.linkentity (arm);
	}

	VectorCopy( self->s.angles, self->last_step_pos );
	VectorClear( self->move_angles );
#endif
}

// ....................................................................

void Teamplay_ValidateSkin( edict_t *self )
{
	// TODO: we need color coded skins, for now, just use any skin
}

extern void ClientUserinfoChanged (edict_t *ent, char *userinfo);

// Papa - made some changes to this function

qboolean Teamplay_ValidateJoinTeam( edict_t *self, int teamindex )
{
	// NOTE: this is called by each player on level change, as well as when a player issues a "join XXX" command

	// TODO: player limit per team? cvar?


	Teamplay_ValidateSkin( self );

//	InitClientPersistant (self->client);

	self->client->pers.team = teamindex;
	self->client->pers.spectator = PLAYING;
	if ((level.modeset != MATCHSPAWN) && (level.modeset != PUBLICSPAWN))
	{
		gi.bprintf( PRINT_HIGH, "%s joined %s\n", self->client->pers.netname, team_names[teamindex] );
		if (level.modeset == PREGAME || level.modeset == MATCHSETUP)
		{
			self->client->showscores = SCOREBOARD;
			self->client->resp.scoreboard_time = 0;
		}
	}

	if ((level.modeset == PUBLIC) || (level.modeset == MATCH) || (level.modeset == MATCHSPAWN) || (level.modeset == PUBLICSPAWN))
	{
/*
	// Validate skins
	{
		char *str[256];

		strcpy( str, self->client->pers.userinfo );
		ClientUserinfoChanged ( self, str );
	}
*/
		if (self->client->resp.enterframe != level.framenum)
			PutClientInServer( self );	// find a new spawn point
	}
	return true;
}

// KPX: Historical + last-round skill auto-balancer (sv_auto_balance)
static kpx_bal_store_t	s_mm_bal;
static qboolean			s_mm_recorded = false;

void KPX_MMBal_Init (void)
{
	cvar_t		*game_dir, *write_dir, *base_dir;
	const char	*dir, *root;
	char		path[260];

	game_dir = gi.cvar ("game", "", 0);
	write_dir = gi.cvar ("kp_writedir", "", 0);
	base_dir = gi.cvar ("basedir", "", 0);
	dir = (game_dir && game_dir->string && game_dir->string[0]) ? game_dir->string : "main";
	root = (write_dir && write_dir->string && write_dir->string[0]) ? write_dir->string
		: ((base_dir && base_dir->string && base_dir->string[0] && strcmp (base_dir->string, ".") != 0) ? base_dir->string : "");
	if (root[0])
		Com_sprintf (path, sizeof(path), "%s/%s/kpx_balance.dat", root, dir);
	else
		Com_sprintf (path, sizeof(path), "%s/kpx_balance.dat", dir);
	KPX_Bal_Init (&s_mm_bal, path);
	KPX_Bal_Load (&s_mm_bal, path);
	s_mm_recorded = false;
}

void KPX_MMBal_OnDisconnect (edict_t *ent)
{
	int slot;
	if (!ent || !ent->client)
		return;
	slot = (int)(ent - g_edicts - 1);
	KPX_Bal_ResetSlot (&s_mm_bal, slot);
}

void KPX_MMBal_NoteDeath (edict_t *ent)
{
	int slot;
	if (!ent || !ent->client)
		return;
	slot = (int)(ent - g_edicts - 1);
	KPX_Bal_NoteDeath (&s_mm_bal, slot, ent->client->pers.netname);
}

void KPX_MMBal_OnMatchEnd (void)
{
	edict_t	*ent;
	int		i, winner = 0, recorded = 0;

	if (!teamplay->value || level.modeset != PUBLIC || s_mm_recorded)
		return;
	if (level.modeframe < 15 * framerate)
		return;

	if (!s_mm_bal.loaded)
		KPX_MMBal_Init ();

	if (team_cash[1] > team_cash[2])
		winner = 1;
	else if (team_cash[2] > team_cash[1])
		winner = 2;

	for_each_player (ent, i)
	{
		int slot = (int)(ent - g_edicts - 1);
		int team, frags, deaths, dep, stole, won;
		float minutes, perf;

		if (!ent->inuse || !ent->client || !ent->client->pers.connected)
			continue;
		if (ent->client->pers.spectator != PLAYING)
			continue;
		team = ent->client->pers.team;
		if (team != 1 && team != 2)
			continue;

		frags = ent->client->resp.score;
		if ((int)teamplay->value == 1)
		{
			deaths = (slot >= 0 && slot < KPX_BAL_MAX_SLOTS) ? s_mm_bal.slots[slot].deaths_accum : 0;
			dep = ent->client->resp.deposited;
			stole = ent->client->resp.stole;
		}
		else
		{
			deaths = ent->client->resp.deposited;
			if (slot >= 0 && slot < KPX_BAL_MAX_SLOTS && s_mm_bal.slots[slot].deaths_accum > deaths)
				deaths = s_mm_bal.slots[slot].deaths_accum;
			dep = 0;
			stole = 0;
		}

		if (ent->client->resp.time > 0)
			minutes = (float)ent->client->resp.time / (60.0f * framerate);
		else
			minutes = (float)(level.framenum - ent->client->resp.enterframe) / (60.0f * framerate);
		if (minutes < 0.5f && frags == 0 && deaths == 0 && dep == 0 && stole == 0)
			continue;
		if (minutes < 0.5f)
			minutes = 0.5f;

		won = (winner == 0) ? 0 : ((team == winner) ? 1 : -1);
		if ((int)teamplay->value == 1)
			perf = KPX_Bal_ComputePerfBagman (frags, deaths, dep, stole, minutes, won);
		else
			perf = KPX_Bal_ComputePerfTDM (frags, deaths, minutes, won);

		KPX_Bal_RecordPerformance (&s_mm_bal, slot, ent->client->pers.netname,
								   JB_IsBot(ent) ? 1 : 0, perf, frags, deaths, dep + stole, won, 0);
		recorded++;
	}

	s_mm_recorded = true;
	if (recorded > 0)
		KPX_Bal_Save (&s_mm_bal);
}

int KPX_MMBal_BetweenMatches (edict_t *swapped_out[], int max_out)
{
	kpx_bal_player_t	list[KPX_BAL_MAX_SLOTS];
	edict_t				*ents[KPX_BAL_MAX_SLOTS];
	kpx_bal_result_t	res;
	edict_t				*ent;
	int					i, n = 0, swaps, out_n = 0;

	s_mm_recorded = false;
	for (i = 0; i < KPX_BAL_MAX_SLOTS; i++)
		s_mm_bal.slots[i].deaths_accum = 0;

	if (!teamplay->value || !sv_auto_balance || (int)sv_auto_balance->value <= 0)
		return 0;

	if (!s_mm_bal.loaded)
		KPX_MMBal_Init ();

	for_each_player (ent, i)
	{
		int slot = (int)(ent - g_edicts - 1);
		if (!ent->inuse || !ent->client || !ent->client->pers.connected)
			continue;
		if (ent->client->pers.spectator != PLAYING)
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
		n++;
	}

	if (n < 2)
		return 0;

	swaps = KPX_Bal_ComputeBalance (&s_mm_bal, list, n, &res);
	if (swaps <= 0)
		return 0;

	for (i = 0; i < n; i++)
	{
		if (!list[i].swapped)
			continue;
		ent = ents[i];
		ent->client->pers.team = list[i].team;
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
			ent->client->team = list[i].team;
		}
		ClientUserinfoChanged (ent, ent->client->pers.userinfo);
		gi.bprintf (PRINT_HIGH, "Auto-balance: moved %s to %s\n",
					ent->client->pers.netname, team_names[list[i].team]);
		if (!list[i].is_bot)
			KPX_SendPatchCmd (ent, va ("autobal %d %s\n", list[i].team, team_names[list[i].team]));
		if (swapped_out && out_n < max_out)
			swapped_out[out_n++] = ent;
	}
	return out_n;
}

int KPX_MMBal_PickJoinTeam (edict_t *self)
{
	kpx_bal_player_t	existing[KPX_BAL_MAX_SLOTS];
	edict_t				*ent;
	int					i, n = 0;

	if (!s_mm_bal.loaded)
		KPX_MMBal_Init ();

	for (i = 1; i <= (int)maxclients->value && n < KPX_BAL_MAX_SLOTS; i++)
	{
		ent = &g_edicts[i];
		if (!ent->inuse || !ent->client || ent == self)
			continue;
		if (ent->client->pers.spectator != PLAYING)
			continue;
		if (ent->client->pers.team != 1 && ent->client->pers.team != 2)
			continue;

		memset (&existing[n], 0, sizeof(existing[n]));
		existing[n].slot = i - 1;
		existing[n].name = ent->client->pers.netname;
		existing[n].team = ent->client->pers.team;
		existing[n].is_bot = (JB_IsBot(ent) || KPX_Bal_IsBotName (ent->client->pers.netname)) ? 1 : 0;
		n++;
	}

	return KPX_Bal_PickJoinTeam (&s_mm_bal, existing, n,
								 self->client->pers.netname,
								 (JB_IsBot(self) || KPX_Bal_IsBotName (self->client->pers.netname)) ? 1 : 0);
}

void Teamplay_AutoJoinTeam( edict_t *self )
{
	int	team_count[2];
	int	i;

	if (sv_auto_balance && (int)sv_auto_balance->value > 0)
	{
		self->client->pers.team = KPX_MMBal_PickJoinTeam (self);
		self->client->pers.spectator = PLAYING;
		Teamplay_ValidateJoinTeam (self, self->client->pers.team);
		return;
	}

	// count number of players on each team, assign the team with least players

	team_count[0] = 0;
	team_count[1] = 0;

	for (i=1; i<maxclients->value; i++)
	{
		if (g_edicts[i].client && g_edicts[i].client->pers.team)
			team_count[g_edicts[i].client->pers.team - 1]++;
	}

	if (team_count[0] > team_count[1])
		self->client->pers.team = 2;
	else
		self->client->pers.team = 1;
	self->client->pers.spectator = PLAYING;

	Teamplay_ValidateJoinTeam( self, self->client->pers.team );
}


void Teamplay_InitTeamplay (void)
{
	num_cash_items = 0;
	memset( team_cash, 0, sizeof(team_cash) );
	memset( last_safe_withdrawal, 0, sizeof(last_safe_withdrawal) );
	memset( last_safe_deposit, 0, sizeof(last_safe_deposit) );

	if (teamplay->value)
		UpdateScore();
}
