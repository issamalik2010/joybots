#ifndef GAME_INCLUDE
#include "g_local.h"
#endif
#include "bot/jb_bot.h"

// MH: use a svc_sound message to play radio sounds
void RadioSound(edict_t *self, char *file)
{
	int index;
	if (!self || JB_IsBot(self))
		return;
	index = gi.soundindex(file);
	gi.WriteByte(11); // svc_sound
	gi.WriteByte(8); // SND_ENT
	gi.WriteByte(index);
	gi.WriteShort(((self - g_edicts) << 3) | CHAN_AUTO);
	gi.unicast(self, true);
}

// snap - turn the radio on or off
void RadioToggle_f(edict_t *self)
{
	if(self->radio_power){
		self->radio_power = 0;
		if (!JB_IsBot(self))
			gi.cprintf(self, PRINT_CHAT, "> RADIO power is OFF\n"); // MH: removed newline

		RadioSound(self, "misc/talk.wav");
	}
	else{
		self->radio_power = 1;
		if (!JB_IsBot(self))
			gi.cprintf(self, PRINT_CHAT, "> RADIO power is ON\n"); // MH: removed newline

		RadioSound(self, "misc/talk.wav");
	}
		
}


// snap - changed the centerprints to print_chats
//        kingpin's centerprints are nasty, they clear the chat messages
void Radio_f(edict_t *self, char *channel)
{
	edict_t	*player;
	int		i;
	gclient_t *cl;

	// snap, check to make sure they arent dead before playing radio
	if(!self->playing_ingame || !self->radio_power)
		return;

	// JoyBots: deduplicate redundant bot radio callouts already reported nearby by a teammate
	if (JB_IsBot(self) && JB_CrashRadioShouldSuppress(self, channel))
		return;

	// snap - flood protection for clients spamming radio messages
	if (flood_msgs->value && !JB_IsBot(self)) {
		cl = self->client;

      if (level.time < cl->R_flood_locktill) {
			gi.cprintf(self, PRINT_HIGH, "You can't use the radio for %d more seconds\n",
				(int)(cl->R_flood_locktill - level.time));
            return;
      }
      i = cl->R_flood_whenhead - flood_msgs->value + 1;
      if (i < 0)
          i = (sizeof(cl->R_flood_when)/sizeof(cl->R_flood_when[0])) + i;
		if (cl->R_flood_when[i] && 
			level.time - cl->R_flood_when[i] < flood_persecond->value) {
			cl->R_flood_locktill = level.time + flood_waitdelay->value;
			gi.cprintf(self, PRINT_CHAT, "Flood protection:  You can't use the radio for %d seconds.\n",
				(int)flood_waitdelay->value);
         return;
      }

      // if they repeat themselves really quickly, bitch-slap time
		if (cl->R_flood_when[cl->R_flood_whenhead] && (cl->R_flood_when[cl->R_flood_whenhead] > level.time - 1) &&
			!strcmp( self->client->R_flood_lastmsg, channel ))
		{
			cl->R_flood_locktill = level.time + flood_waitdelay->value;
			gi.cprintf(self, PRINT_CHAT, "Repeat Flood protection:  You can't use the radio for %d seconds.\n",
				(int)flood_waitdelay->value);
         return;
		}

		cl->R_flood_whenhead = (cl->R_flood_whenhead + 1) %
			(sizeof(cl->R_flood_when)/sizeof(cl->R_flood_when[0]));
		cl->R_flood_when[cl->R_flood_whenhead] = level.time;
	}

	strcpy( self->client->R_flood_lastmsg, channel );

	JB_CrashOnRadio (self, channel);

	// snap - turn off the radio hud if displayed
	if(self->client->showscores == SCORE_RADIO){
		self->client->showscores = NO_SCOREBOARD;
		DeathmatchScoreboard (self);
	}

	if (Q_stricmp (channel, "clear") == 0)
	{
		for_each_player(player, i)
		{
			// snap, check to make sure they are playing and have radio on to hear this
			if (player->radio_power && player->client->pers.team == self->client->pers.team && player->playing_ingame)
			{
				if (player->client->pers.team == 1){
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: The coast is clear, let's go\n", self->client->pers.netname);
					RadioSound(player, "radio_crash/clear.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
				else{
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: I don't see shit\n", self->client->pers.netname);
					RadioSound(player, "radio_gang/clear.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
			}
		}
         return;
	}
	else if (Q_stricmp (channel, "cover") == 0)
	{
		for_each_player(player, i)
		{
			// snap, check to make sure they are playing and have radio on to hear this
			if (player->radio_power && player->client->pers.team == self->client->pers.team && player->playing_ingame)
			{
				if (player->client->pers.team == 1){
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: Cover me I'm goin in\n", self->client->pers.netname);
					RadioSound(player, "radio_crash/cover.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
				else{
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: Get my back\n", self->client->pers.netname);
					RadioSound(player, "radio_gang/cover.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
			}
		}
         return;
	}
	else if (Q_stricmp (channel, "follow") == 0)
	{
		for_each_player(player, i)
		{
			// snap, check to make sure they are playing and have radio on to hear this
			if (player->radio_power && player->client->pers.team == self->client->pers.team && player->playing_ingame)
			{
				if (player->client->pers.team == 1){
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: Follow my lead\n", self->client->pers.netname);
					RadioSound(player, "radio_crash/follow.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
				else{
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: Follow me\n", self->client->pers.netname);
					RadioSound(player, "radio_gang/follow.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
			}
		}
         return;
	}
	else if (Q_stricmp (channel, "hold") == 0)
	{
		for_each_player(player, i)
		{
			// snap, check to make sure they are playing and have radio on to hear this
			if (player->radio_power && player->client->pers.team == self->client->pers.team && player->playing_ingame)
			{
				if (player->client->pers.team == 1){
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: Hold this ground\n", self->client->pers.netname);
					RadioSound(player, "radio_crash/hold.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
				else{
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: Stay over here\n", self->client->pers.netname);
					RadioSound(player, "radio_gang/hold.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
			}
		}
         return;
	}
	else if (Q_stricmp (channel, "icenemy") == 0)
	{
		for_each_player(player, i)
		{
			// snap, check to make sure they are playing and have radio on to hear this
			if (player->radio_power && player->client->pers.team == self->client->pers.team && player->playing_ingame)
			{
				if (player->client->pers.team == 1){
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: I have visual confirmation\n", self->client->pers.netname);
					RadioSound(player, "radio_crash/icenemy.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
				else{
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: I see them\n", self->client->pers.netname);
					RadioSound(player, "radio_gang/icenemy.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
			}
		}
         return;
	}
	else if (Q_stricmp (channel, "kill") == 0)
	{
		for_each_player(player, i)
		{
			// snap, check to make sure they are playing and have radio on to hear this
			if (player->radio_power && player->client->pers.team == self->client->pers.team && player->playing_ingame)
			{
				if (player->client->pers.team == 1){
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: Take these motherfuckers down\n", self->client->pers.netname);
					RadioSound(player, "radio_crash/kill.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
				else{
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: Let's fuck these bitches up\n", self->client->pers.netname);
					RadioSound(player, "radio_gang/kill.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
			}
		}
         return;
	}
	else if (Q_stricmp (channel, "letsgo") == 0)
	{
		for_each_player(player, i)
		{
			// snap, check to make sure they are playing and have radio on to hear this
			if (player->radio_power && player->client->pers.team == self->client->pers.team && player->playing_ingame)
			{
				if (player->client->pers.team == 1){
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: Let's go\n", self->client->pers.netname);
					RadioSound(player, "radio_crash/letsgo.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
				else{
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: Let's go\n", self->client->pers.netname);
					RadioSound(player, "radio_gang/letsgo.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
			}
		}
         return;
	}
	else if (Q_stricmp (channel, "no") == 0)
	{
		for_each_player(player, i)
		{
			// snap, check to make sure they are playing and have radio on to hear this
			if (player->radio_power && player->client->pers.team == self->client->pers.team && player->playing_ingame)
			{
				if (player->client->pers.team == 1){
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: That's a negative\n", self->client->pers.netname);
					RadioSound(player, "radio_crash/no.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
				else{
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: Nah man\n", self->client->pers.netname);
					RadioSound(player, "radio_gang/no.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
			}
		}
         return;
	}
	else if (Q_stricmp (channel, "stay") == 0)
	{
		for_each_player(player, i)
		{
			// snap, check to make sure they are playing and have radio on to hear this
			if (player->radio_power && player->client->pers.team == self->client->pers.team && player->playing_ingame)
			{
				if (player->client->pers.team == 1){
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: Stay close team\n", self->client->pers.netname);
					RadioSound(player, "radio_crash/stay.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
				else{
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: Don't break the pack\n", self->client->pers.netname);
					RadioSound(player, "radio_gang/stay.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
			}
		}
         return;
	}
	else if (Q_stricmp (channel, "yes") == 0)
	{
		for_each_player(player, i)
		{
			// snap, check to make sure they are playing and have radio on to hear this
			if (player->radio_power && player->client->pers.team == self->client->pers.team && player->playing_ingame)
			{
				if (player->client->pers.team == 1){
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: Affirmative\n", self->client->pers.netname);
					RadioSound(player, "radio_crash/yes.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
				else{
					if (!JB_IsBot(player))
						gi.cprintf(player, PRINT_CHAT, "(%s):RADIO: Yeah that's it\n", self->client->pers.netname);
					RadioSound(player, "radio_gang/yes.wav"); // MH: use svc_sound instead of svc_stufftext to play it
				}
			}
		}
         return;
	}
}
