/*
 * jb_main.c -- Joybots lifecycle, fake-client spawning/eviction, Hambloch-safe
 *              bot naming, host & debug commands, context-tagged event hooks,
 *              volume-masked acoustics, and ClientThink driver.
 */

#include "jb_bot.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

#ifdef JB_MOD_CRASH
void cprintf(edict_t *ent, int printlevel, char *fmt, ...)
{
    va_list argptr;
    char text[2048];
    if (ent && JB_IsBot(ent))
        return;
    va_start(argptr, fmt);
#ifdef _WIN32
    _vsnprintf(text, sizeof(text) - 1, fmt, argptr);
#else
    vsnprintf(text, sizeof(text) - 1, fmt, argptr);
#endif
    va_end(argptr);
    text[sizeof(text) - 1] = '\0';
    gi.cprintf(ent, printlevel, "%s", text);
}
#endif

/* Cvars */
cvar_t *jb_enable;
cvar_t *jb_bot_mode_cv;
cvar_t *jb_skill;
cvar_t *jb_autofill;
cvar_t *jb_min_players;
cvar_t *jb_max_players;
cvar_t *jb_name_prefix;
cvar_t *jb_chat;
cvar_t *jb_debug;
cvar_t *jb_save_knowledge;
cvar_t *jb_use_nod_hints;
cvar_t *jb_pregame_time;
cvar_t *jb_allow_doppelganger;
cvar_t *jb_debug_menu;
cvar_t *jb_behav_mask;
cvar_t *jb_explore_pacifist;

jb_bot_t jb_bots[MAX_CLIENTS];
jb_player_track_t jb_player_track[MAX_CLIENTS];

static qboolean jb_debug_hud[MAX_CLIENTS];
static float    jb_debug_hud_next[MAX_CLIENTS];
static qboolean jb_kpx_synced[MAX_CLIENTS];

static int jb_generic_seed = 1;
static qboolean jb_inited = false;
static qboolean jb_gg_sent_this_map = false;
static float jb_global_greet_cooldown_until = 0.0f;
static qboolean jb_spawning_bot = false;

extern void PutClientInServer(edict_t *ent);
extern void ClientBegin(edict_t *ent);
extern qboolean ClientConnect(edict_t *ent, char *userinfo);
extern void ClientDisconnect(edict_t *ent);
extern void ClientUserinfoChanged(edict_t *ent, char *userinfo);
extern void ClientThink(edict_t *ent, usercmd_t *ucmd);
#ifndef JB_MOD_CRASH
extern void playerskin(int playernum, char *s);
#endif
extern void InitClientResp(gclient_t *client);
extern void Cmd_Reload_f(edict_t *ent);
extern void Use_Weapon(edict_t *ent, gitem_t *item);
extern void T_Damage(edict_t *targ, edict_t *inflictor, edict_t *attacker, vec3_t dir, vec3_t point, vec3_t normal, int damage, int knockback, int dflags, int mod);

/* =========================================================================
 * Behavior Mask & KPX Client Safety Helpers
 * ========================================================================= */
unsigned int JB_GetBehavMask(void)
{
    unsigned long v;
    const char *s;
    if (!jb_behav_mask || !jb_behav_mask->string || !jb_behav_mask->string[0])
        return JB_BEHAV_ALL;
    s = jb_behav_mask->string;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
        v = strtoul(s + 2, NULL, 16);
    else
        v = strtoul(s, NULL, 0);
    return (unsigned int)(v & JB_BEHAV_ALL);
}

qboolean JB_BehavEnabled(unsigned int flag)
{
    return (JB_GetBehavMask() & flag) != 0;
}

static qboolean jb_is_kpx_client(const edict_t *ent)
{
    const char *ver;
    if (!ent || !ent->inuse || !ent->client || JB_IsBot(ent))
        return false;
    ver = Info_ValueForKey(ent->client->pers.userinfo, "ver");
    if (ver && (strstr(ver, "kpx") || strstr(ver, "KPX")))
        return true;
    return false;
}

static qboolean jb_can_use_debug_sandbox(edict_t *ent)
{
    cvar_t *cv_cheats;
    if (!ent || !ent->inuse || !ent->client || JB_IsBot(ent))
        return false;
    if (JB_CanUseAdminMenu(ent))
        return true;
    cv_cheats = gi.cvar("cheats", "0", 0);
    if (cv_cheats && cv_cheats->value > 0)
        return true;
    cv_cheats = gi.cvar("sv_cheats", "0", 0);
    if (cv_cheats && cv_cheats->value > 0)
        return true;
    if (jb_debug_menu && jb_debug_menu->value > 0 && (!dedicated || !dedicated->value))
        return true;
    return false;
}

void JB_SyncDebugStateToClient(edict_t *ent)
{
    int slot;
    int allowed, hud_on;
    unsigned int mask;
    if (!jb_is_kpx_client(ent))
        return;
    slot = (int)(ent - g_edicts - 1);
    if (slot < 0 || slot >= MAX_CLIENTS)
        return;
    allowed = jb_can_use_debug_sandbox(ent) ? 1 : 0;
    mask = JB_GetBehavMask();
    hud_on = jb_debug_hud[slot] ? 1 : 0;
    gi.WriteByte(svc_stufftext);
    gi.WriteString(va("\x7fp vbotdbg %d %x %d\n", allowed, mask, hud_on));
    gi.unicast(ent, true);
}

void JB_SyncDebugStateAll(void)
{
    int i, mc;
    if (!g_edicts)
        return;
    mc = maxclients ? (int)maxclients->value : 0;
    if (game.maxclients > 0 && mc > game.maxclients) mc = game.maxclients;
    if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (e->inuse && !JB_IsBot(e) && e->client && e->client->pers.connected > 0)
            JB_SyncDebugStateToClient(e);
    }
}

qboolean JB_IsDebugHudEnabled(const edict_t *ent)
{
    int slot;
    if (!ent || !g_edicts || !ent->inuse || JB_IsBot(ent))
        return false;
    slot = (int)(ent - g_edicts - 1);
    if (slot < 0 || slot >= MAX_CLIENTS)
        return false;
    return jb_debug_hud[slot];
}

/* =========================================================================
 * Core Bot Lookup & Hambloch-Safe Name Formatting
 * ========================================================================= */
qboolean JB_IsBot(const edict_t *ent)
{
    int slot;
    if (!ent || !g_edicts)
        return false;
    slot = (int)(ent - g_edicts - 1);
    if (slot < 0 || slot >= MAX_CLIENTS)
        return false;
    return jb_bots[slot].active;
}

qboolean JB_IsSpawningBot(void)
{
    return jb_spawning_bot;
}

jb_bot_t *JB_GetBot(const edict_t *ent)
{
    int slot;
    if (!ent || !g_edicts)
        return NULL;
    slot = (int)(ent - g_edicts - 1);
    if (slot < 0 || slot >= MAX_CLIENTS)
        return NULL;
    if (!jb_bots[slot].active)
        return NULL;
    return &jb_bots[slot];
}

unsigned char JB_GetBotPrefixByte(void)
{
    unsigned char pfx = '+';

    if (jb_name_prefix && jb_name_prefix->string && jb_name_prefix->string[0])
    {
        const char *s = jb_name_prefix->string;
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X') && s[2])
        {
            unsigned long v = strtoul(s + 2, NULL, 16);
            unsigned char base = (unsigned char)(v & 0x7F);
            if (base > ' ' && base < 127 && base != '\\' && base != '"' && base != ';' && base != '%')
                pfx = base;
        }
        else
        {
            unsigned char base = (unsigned char)((unsigned char)s[0] & 0x7F);
            if (base > ' ' && base < 127 && base != '\\' && base != '"' && base != ';' && base != '%')
                pfx = base;
        }
    }
    return pfx;
}

qboolean JB_SanitizeHumanName(char *name, size_t cap)
{
    unsigned char pfx, base;
    char *p;
    qboolean changed = false;
    (void)cap;

    if (!name || !name[0])
        return false;

    pfx = JB_GetBotPrefixByte();
    base = (unsigned char)(pfx & 0x7F);

    p = name;
    while (*p)
    {
        unsigned char c = (unsigned char)*p;
        if (c >= 128 || c == 0x7F || c == pfx || c == base)
        {
            p++;
            changed = true;
        }
        else
        {
            break;
        }
    }

    if (changed)
        memmove(name, p, strlen(p) + 1);
    return changed;
}

void JB_FormatBotName(const char *base, char *out, size_t outsize)
{
    unsigned char pfx = JB_GetBotPrefixByte();
    unsigned char pfx7 = (unsigned char)(pfx & 0x7F);
    size_t max_base;

    max_base = (outsize > 14) ? 12 : (outsize > 2 ? outsize - 2 : 0);
    if (!base || !base[0])
        base = "Bot";

    if ((unsigned char)base[0] == pfx || (unsigned char)base[0] == pfx7 || (unsigned char)base[0] >= 128)
        base++;

    out[0] = (char)pfx;
    strncpy(out + 1, base, max_base);
    out[1 + max_base] = '\0';
}

void JB_Say(edict_t *bot_ent, const char *msg)
{
    char line[256];
    if (!bot_ent || !bot_ent->inuse || !bot_ent->client || !msg || !msg[0])
        return;
    JB_FormatSayLine(bot_ent, msg, line, sizeof(line));
    if (line[0])
        gi.bprintf(PRINT_CHAT, "%s", line);
}

static int jb_max_clients_clamped(void)
{
    int mc = maxclients ? (int)maxclients->value : 0;
    if (game.maxclients > 0 && mc > game.maxclients)
        mc = game.maxclients;
    if (mc > MAX_CLIENTS)
        mc = MAX_CLIENTS;
    if (mc < 0)
        mc = 0;
    return mc;
}

static qboolean jb_is_bot_client_slot(int slot)
{
    if (slot < 0 || slot >= MAX_CLIENTS)
        return false;
    if (jb_bots[slot].active)
        return true;
    if (g_edicts && slot < game.maxclients && g_edicts[slot + 1].jb_is_bot)
        return true;
    if (game.clients && slot < game.maxclients &&
        game.clients[slot].pers.connected &&
        strcmp(game.clients[slot].pers.ip, "127.0.0.1:0") == 0)
        return true;
    return false;
}

static void jb_purge_bot_slot_memory(int slot)
{
    if (slot < 0 || slot >= MAX_CLIENTS)
        return;

    if (game.clients && slot < game.maxclients)
        memset(&game.clients[slot], 0, sizeof(game.clients[slot]));

    if (g_edicts && slot < game.maxclients)
    {
        edict_t *ent = g_edicts + 1 + slot;
        ent->jb_is_bot = false;
        ent->inuse = false;
        ent->solid = SOLID_NOT;
        ent->s.modelindex = 0;
        ent->s.num_parts = 0;
        if (game.clients)
            ent->client = &game.clients[slot];
    }

    memset(&jb_bots[slot], 0, sizeof(jb_bots[slot]));
    jb_bots[slot].water_exit_idx = -1;
    jb_bots[slot].water_escape_exit_idx = -1;
    memset(&jb_trails[slot], 0, sizeof(jb_trails[slot]));
    memset(&jb_player_track[slot], 0, sizeof(jb_player_track[slot]));
    jb_trails[slot].last_node = -1;
}

static void jb_disconnect_bot_slot_ex(int slot, qboolean announce);

int JB_CountBots(int team_filter)
{
    int i, count = 0;
    int mc = jb_max_clients_clamped();
    if (!g_edicts)
        return 0;
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (!jb_bots[i].active || !e->inuse || !e->client || e->client->pers.connected <= 0)
            continue;
        if (teamplay && teamplay->value)
        {
            if (team_filter != 0 && e->client->pers.team != team_filter)
                continue;
        }
        else if (team_filter != 0)
        {
            continue;
        }
        count++;
    }
    return count;
}

int JB_CountActiveHumans(int team_filter)
{
    int i, count = 0;
    int mc = jb_max_clients_clamped();
    if (!g_edicts)
        return 0;
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (jb_bots[i].active || e->jb_is_bot)
            continue;
        if (!e->inuse || !e->client || e->client->pers.connected <= 0)
            continue;
        if (!JB_ModIsPlayerActiveOnTeam(e))
            continue;
        if (teamplay && teamplay->value)
        {
            if (e->client->pers.team != 1 && e->client->pers.team != 2)
                continue;
            if (team_filter != 0 && e->client->pers.team != team_filter)
                continue;
        }
        else if (team_filter != 0)
        {
            continue;
        }
        count++;
    }
    return count;
}

int JB_CountConnectedHumans(void)
{
    int i, count = 0;
    int mc = jb_max_clients_clamped();
    if (!g_edicts)
        return 0;
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (jb_bots[i].active || e->jb_is_bot)
            continue;
        if (!e->inuse || !e->client || e->client->pers.connected <= 0)
            continue;
        count++;
    }
    return count;
}

/* =========================================================================
 * Lifecycle: InitGame / ShutdownGame / LevelInit / LevelExit
 * ========================================================================= */
void JB_InitGame(void)
{
    jb_enable            = gi.cvar("jb_enable", "1", 0);
    jb_bot_mode_cv       = gi.cvar("jb_bot_mode", "autofill", 0);
    jb_skill             = gi.cvar("jb_skill", "1.0", 0);
    jb_autofill          = gi.cvar("jb_autofill", "1", 0);
    jb_min_players       = gi.cvar("jb_min_players", "0", 0);
    jb_max_players       = gi.cvar("jb_max_players", "0", 0);
    jb_name_prefix       = gi.cvar("jb_name_prefix", "+", 0);
    jb_chat              = gi.cvar("jb_chat", "1", 0);
    jb_debug             = gi.cvar("jb_debug", "0", 0);
    jb_save_knowledge    = gi.cvar("jb_save_knowledge", "1", 0);
    jb_use_nod_hints     = gi.cvar("jb_use_nod_hints", "1", 0);
    jb_pregame_time      = gi.cvar("jb_pregame_time", "5", 0);
    jb_allow_doppelganger = gi.cvar("jb_allow_doppelganger", "0", 0);
    jb_debug_menu        = gi.cvar("jb_debug_menu", "0", 0);
    jb_behav_mask        = gi.cvar("jb_behav_mask", "16383", 0);
    jb_explore_pacifist  = gi.cvar("jb_explore_pacifist", "0", 0);

    memset(jb_bots, 0, sizeof(jb_bots));
    memset(jb_player_track, 0, sizeof(jb_player_track));
    memset(jb_debug_hud, 0, sizeof(jb_debug_hud));
    memset(jb_debug_hud_next, 0, sizeof(jb_debug_hud_next));
    memset(jb_kpx_synced, 0, sizeof(jb_kpx_synced));
    JB_LoadAllPersonas();
    jb_inited = true;
}

void JB_ShutdownGame(void)
{
    JB_NavLevelShutdown();
    memset(jb_bots, 0, sizeof(jb_bots));
    memset(jb_player_track, 0, sizeof(jb_player_track));
    jb_inited = false;
}

void JB_LevelInit(const char *mapname)
{
    int mc, i;

    if (!jb_inited)
        JB_InitGame();

    /* Capture initial server defaults once server.cfg cvars have settled */
    JB_PopCaptureServerDefaults();

    /* Purge previous bot slots cleanly before wiping jb_bots[] */
    mc = jb_max_clients_clamped();
    for (i = 0; i < mc; i++)
    {
        if (jb_is_bot_client_slot(i))
            jb_purge_bot_slot_memory(i);
    }

    memset(jb_bots, 0, sizeof(jb_bots));
    memset(jb_player_track, 0, sizeof(jb_player_track));
    memset(jb_kpx_synced, 0, sizeof(jb_kpx_synced));
    memset(jb_debug_hud_next, 0, sizeof(jb_debug_hud_next));
    jb_gg_sent_this_map = false;
    jb_global_greet_cooldown_until = 0.0f;
    JB_ResetChatTimers();
    JB_VoteClear();

    JB_NavLevelInit(mapname);
    JB_PopLoadMapConfig(mapname);
}

void JB_LevelExit(void)
{
    int mc, i;

    JB_NavLevelShutdown();

    if (!jb_inited)
        return;

    mc = jb_max_clients_clamped();
    for (i = 0; i < mc; i++)
    {
        if (jb_is_bot_client_slot(i))
            jb_disconnect_bot_slot_ex(i, false);
    }
}

/* =========================================================================
 * Fake-Client Spawning, Eviction, Removal & Team Assignment
 * ========================================================================= */
static int jb_find_free_slot(void)
{
    int mc = jb_max_clients_clamped();
    int i;
    if (!g_edicts || !game.clients)
        return -1;
    for (i = mc - 1; i >= 0; i--)
    {
        edict_t *e = g_edicts + 1 + i;
        if (!e->inuse && !jb_bots[i].active && !game.clients[i].pers.connected)
            return i;
    }
    return -1;
}

static void jb_dedupe_name(char *formatted, size_t cap, qboolean pinned)
{
    int mc = jb_max_clients_clamped();
    int attempt, i;
    qboolean allow_dop = (pinned || (jb_allow_doppelganger && jb_allow_doppelganger->value > 0)) ? true : false;
    char orig[24];
    strncpy(orig, formatted, sizeof(orig) - 1);
    orig[sizeof(orig) - 1] = '\0';

    for (attempt = 0; attempt < 9; attempt++)
    {
        qboolean clash = (!allow_dop && JB_NameMatchesConnectedHuman(formatted)) ? true : false;
        for (i = 0; !clash && i < mc; i++)
        {
            edict_t *e = g_edicts + 1 + i;
            if (e->inuse && e->client && Q_stricmp(e->client->pers.netname, formatted) == 0)
            {
                clash = true;
                break;
            }
        }
        if (!clash)
            return;
        Com_sprintf(formatted, (int)cap, "%.12s%d", orig, attempt + 2);
    }
}

edict_t *JB_SpawnBot(const char *name_or_generic, int team, float skill_mult, qboolean pinned)
{
    int slot, pidx = -1;
    edict_t *ent;
    jb_bot_t *b;
    char base_name[32], formatted[32], userinfo[MAX_INFO_STRING];
    const char *skin;
    qboolean is_generic = false;
    qboolean is_bm = (teamplay && teamplay->value == 1);

    if (!jb_inited)
        JB_InitGame();

    slot = jb_find_free_slot();
    if (slot < 0)
    {
        gi.dprintf("Joybots: no free client slot (maxclients=%d)\n", (int)maxclients->value);
        return NULL;
    }

    ent = g_edicts + 1 + slot;
    b = &jb_bots[slot];
    memset(b, 0, sizeof(*b));
    memset(&jb_player_track[slot], 0, sizeof(jb_player_track[slot]));

    if (!name_or_generic || !name_or_generic[0] || !Q_stricmp(name_or_generic, "generic") || !Q_stricmp(name_or_generic, "random"))
    {
        is_generic = true;
        JB_InitGenericProfile(&b->profile, base_name, sizeof(base_name), jb_generic_seed++);
    }
    else
    {
        pidx = JB_FindPersonaByName(name_or_generic);
        if (pidx >= 0)
        {
            b->profile = jb_personas[pidx];
            strncpy(base_name, b->profile.name, sizeof(base_name) - 1);
            base_name[sizeof(base_name) - 1] = '\0';
        }
        else
        {
            is_generic = true;
            JB_InitGenericProfile(&b->profile, base_name, sizeof(base_name), jb_generic_seed++);
            strncpy(base_name, name_or_generic, sizeof(base_name) - 1);
            base_name[sizeof(base_name) - 1] = '\0';
            strncpy(b->profile.name, base_name, sizeof(b->profile.name) - 1);
            JB_MakeShortNickname(base_name, b->profile.nickname, sizeof(b->profile.nickname));
        }
    }

    if (!pinned && (!jb_allow_doppelganger || jb_allow_doppelganger->value <= 0) &&
        JB_NameMatchesConnectedHuman(base_name))
    {
        pidx = -1;
        is_generic = true;
        JB_InitGenericProfile(&b->profile, base_name, sizeof(base_name), jb_generic_seed++);
    }

    if (teamplay && teamplay->value)
    {
        if (team != 1 && team != 2)
        {
            int c1 = JB_CountActiveHumans(1) + JB_CountBots(1);
            int c2 = JB_CountActiveHumans(2) + JB_CountBots(2);
            team = (c1 <= c2) ? 1 : 2;
        }
    }
    else
    {
        team = 0;
    }

    JB_FormatBotName(base_name, formatted, sizeof(formatted));
    jb_dedupe_name(formatted, sizeof(formatted), pinned);

    skin = JB_GetPersonaSkin(&b->profile, team);

    strncpy(b->bot_netname, formatted, sizeof(b->bot_netname) - 1);
    b->bot_netname[sizeof(b->bot_netname) - 1] = '\0';

    userinfo[0] = '\0';
    Info_SetValueForKey(userinfo, "name", formatted);
    Info_SetValueForKey(userinfo, "skin", (char *)skin);
    Info_SetValueForKey(userinfo, "ip", "127.0.0.1:0");
    Info_SetValueForKey(userinfo, "ver", "121");
    Info_SetValueForKey(userinfo, "extras", "0");
    Info_SetValueForKey(userinfo, "fov", "90");
    Info_SetValueForKey(userinfo, "hand", "0");
    Info_SetValueForKey(userinfo, "msg", "0");
    if (password && password->string[0])
        Info_SetValueForKey(userinfo, "password", password->string);

    b->active = true;
    b->is_generic = is_generic;
    b->pinned = pinned;
    b->persona_idx = pidx;
    b->skill_mult = (skill_mult > 0.05f) ? skill_mult : 1.0f;
    b->desired_team = team;
    b->decision_seed = (float)(slot + 1) * 1.6180339f + random() * 6.28318f;
    b->cur_node = -1;
    b->prev_node = -1;
    b->goal_item_idx = -1;
    b->switch_safe_idx = -1;
    b->switch_opener_idx = -1;
    b->gate_idx = -1;
    b->flank_partner = -1;
    b->goal_best_dist = 1e9f;
    JB_NavResetWaterState(b);
    b->water_escape_cooldown = 0.0f;
    b->strafe_dir = (rand() & 1) ? 1.0f : -1.0f;
    b->spawn_time = level.time;
    b->last_think_time = level.time;
    b->next_chat_time = level.time + 2.0f;
    b->next_voice_taunt_time = level.time + 8.0f + random() * 14.0f;
    {
        int tc;
        for (tc = 0; tc < JB_T_COUNT; tc++)
            b->last_taunt_idx[tc] = -1;
    }

    ent->jb_is_bot = true;
    jb_spawning_bot = true;
    if (!ClientConnect(ent, userinfo))
    {
        jb_spawning_bot = false;
        jb_purge_bot_slot_memory(slot);
        return NULL;
    }
    jb_spawning_bot = false;

    ent->client->pers.connected = 1;
    ent->client->pers.team = team;
    JB_ModSetClientTeamMirror(ent, team);
    ent->client->pers.spectator = PLAYING;
#ifdef JB_MOD_CRASH
    ent->client->pers.noantilag = true;
#endif
    ent->client->showscores = NO_SCOREBOARD;

    ClientBegin(ent);

    ent->jb_is_bot = true;
    ent->inuse = true;
    strcpy(ent->client->pers.netname, b->bot_netname);
    ent->client->pers.team = team;
    JB_ModSetClientTeamMirror(ent, team);
    ent->client->showscores = NO_SCOREBOARD;

#ifdef JB_MOD_CRASH
    ent->radio_power = 1;
    if (level.modeset == PRE_MATCH || (level.modeset == MATCH && level.startframe + 150 > level.framenum))
    {
        ent->playing_ingame = TRUE;
        ent->client->pers.spectator = PLAYING;
        ClientBeginDeathmatch(ent);
        ent->client->resp.is_spawn = true;
        ent->jb_is_bot = true;
        strcpy(ent->client->pers.netname, b->bot_netname);
        ent->client->pers.team = team;
        ent->client->showscores = NO_SCOREBOARD;
    }
    else
    {
        ent->playing_ingame = FALSE;
        ent->client->pers.spectator = SPECTATING;
    }
    /* Clear any pre-team cached ent->skins from ClientConnect(team==0) and re-assert team-matched skin */
    ent->skins[0] = '\0';
    Info_SetValueForKey(userinfo, "skin", (char *)skin);
    ClientUserinfoChanged(ent, userinfo);
    strcpy(ent->client->pers.netname, b->bot_netname);
#else
    ent->client->pers.spectator = PLAYING;
    if (ent->solid == SOLID_NOT && (level.modeset == PUBLIC || level.modeset == MATCH))
    {
        PutClientInServer(ent);
        ent->jb_is_bot = true;
        strcpy(ent->client->pers.netname, b->bot_netname);
        ent->client->pers.team = team;
        JB_ModSetClientTeamMirror(ent, team);
        ent->client->pers.spectator = PLAYING;
        ent->client->showscores = NO_SCOREBOARD;
    }

    playerskin(slot, va("%s\\%s 0000", b->bot_netname, skin));
#endif

    VectorCopy(ent->s.angles, b->cur_angles);
    VectorCopy(ent->s.angles, b->ideal_angles);
    VectorCopy(ent->s.origin, b->stuck_ref_pos);
    VectorCopy(ent->s.origin, b->last_frame_pos);
    VectorCopy(ent->s.origin, jb_player_track[slot].last_pos);
    jb_player_track[slot].last_update_time = level.time;
    b->stuck_ref_time = level.time;

    JB_QueueTaunt(ent, JB_T_JOIN, 0.85f);

    gi.dprintf("Joybots: spawned %s (%s, team=%d, skill=%.2f, style=%d)\n",
               ent->client->pers.netname,
               is_generic ? "generic" : b->profile.slug,
               team, JB_GetPersonaModeSkill(&b->profile, is_bm) * b->skill_mult * (jb_skill ? jb_skill->value : 1.0f),
               JB_BotDominantStyleIndex(&b->profile));
    return ent;
}

static void jb_disconnect_bot_slot_ex(int slot, qboolean announce)
{
    edict_t *ent;
    int mc = jb_max_clients_clamped();
    int i;

    if (slot < 0 || slot >= mc || !jb_is_bot_client_slot(slot))
        return;

    ent = g_edicts ? (g_edicts + 1 + slot) : NULL;

    if (announce && ent && ent->client && ent->client->pers.connected)
    {
        ClientDisconnect(ent);
#ifdef JB_MOD_CRASH
        gi.configstring(KPX_CS_PLAYERSKINS() + slot, "");
#else
        playerskin(slot, "");
#endif
    }
    else if (ent)
    {
        if (ent->inuse)
        {
            for (i = 1; i <= mc; i++)
            {
                if (!g_edicts[i].inuse || !g_edicts[i].client)
                    continue;
                if (g_edicts[i].client->chase_target == ent)
#ifdef JB_MOD_CRASH
                    ChaseNext(&g_edicts[i], 0);
#else
                    ChaseStop(&g_edicts[i]);
#endif
            }
            gi.unlinkentity(ent);
        }
#ifdef JB_MOD_CRASH
        gi.configstring(KPX_CS_PLAYERSKINS() + slot, "");
#else
        playerskin(slot, "");
#endif
    }

    if (ent && ent->inuse)
        gi.unlinkentity(ent);

    jb_purge_bot_slot_memory(slot);
    if (ent)
        ent->classname = "disconnected";
}

static void jb_disconnect_bot_slot(int slot)
{
    jb_disconnect_bot_slot_ex(slot, true);
}

qboolean JB_RemoveBot(const char *selector)
{
    int mc = jb_max_clients_clamped();
    int i;

    if (!selector || !selector[0] || !Q_stricmp(selector, "one") || !Q_stricmp(selector, "single"))
    {
        for (i = mc - 1; i >= 0; i--)
        {
            if (jb_bots[i].active)
            {
                jb_disconnect_bot_slot(i);
                return true;
            }
        }
        return false;
    }

    if (!Q_stricmp(selector, "all"))
    {
        JB_RemoveAllBots();
        return true;
    }

    if (!Q_stricmp(selector, "generic"))
    {
        for (i = mc - 1; i >= 0; i--)
        {
            if (jb_bots[i].active && jb_bots[i].is_generic)
            {
                jb_disconnect_bot_slot(i);
                return true;
            }
        }
        return false;
    }

    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (!jb_bots[i].active || !e->client)
            continue;
        if (!Q_stricmp(e->client->pers.netname, selector))
        {
            jb_disconnect_bot_slot(i);
            return true;
        }
    }

    {
        const char *sel_clean = selector;
        unsigned char pfx = JB_GetBotPrefixByte();
        if ((unsigned char)sel_clean[0] == pfx || (unsigned char)sel_clean[0] == (pfx & 0x7Fu) || (unsigned char)sel_clean[0] >= 128)
            sel_clean++;
        for (i = 0; i < mc; i++)
        {
            edict_t *e = g_edicts + 1 + i;
            const char *nn;
            if (!jb_bots[i].active || !e->client)
                continue;
            nn = e->client->pers.netname;
            if ((nn[0] && !Q_stricmp(nn + 1, sel_clean)) ||
                !Q_stricmp(jb_bots[i].profile.slug, sel_clean) ||
                !Q_stricmp(jb_bots[i].profile.name, sel_clean))
            {
                jb_disconnect_bot_slot(i);
                return true;
            }
        }
    }
    return false;
}

void JB_RemoveAllBots(void)
{
    int mc = jb_max_clients_clamped();
    int i;
    for (i = 0; i < mc; i++)
    {
        if (jb_is_bot_client_slot(i))
            jb_disconnect_bot_slot(i);
    }
}

qboolean JB_SetBotTeam(const char *botname, int team)
{
    int mc = jb_max_clients_clamped();
    int i, pass;
    const char *bn_clean;
    unsigned char pfx;

    if (!botname || !botname[0] || (team != 1 && team != 2))
        return false;

    bn_clean = botname;
    pfx = JB_GetBotPrefixByte();
    if ((unsigned char)bn_clean[0] == pfx || (unsigned char)bn_clean[0] == (pfx & 0x7Fu) || (unsigned char)bn_clean[0] >= 128)
        bn_clean++;

    for (pass = 0; pass < 2; pass++)
    {
        for (i = 0; i < mc; i++)
        {
            edict_t *e = g_edicts + 1 + i;
            jb_bot_t *b = &jb_bots[i];
            const char *nn;
            qboolean match;
            const char *skin;

            if (!b->active || !e->inuse || !e->client)
                continue;
            nn = e->client->pers.netname;
            if (pass == 0)
                match = (Q_stricmp(nn, botname) == 0);
            else
                match = ((nn[0] && Q_stricmp(nn + 1, bn_clean) == 0) || Q_stricmp(b->profile.name, bn_clean) == 0);

            if (!match)
                continue;

            if (e->client->pers.team == team && b->desired_team == team)
                return true;

            skin = JB_GetPersonaSkin(&b->profile, team);
            b->desired_team = team;
#ifndef JB_MOD_CRASH
            if (e->solid != SOLID_NOT)
                DropCash(e);
#endif
            e->client->pers.team = team;
            JB_ModSetClientTeamMirror(e, team);
            Info_SetValueForKey(e->client->pers.userinfo, "skin", (char *)skin);
#ifdef JB_MOD_CRASH
            if (e->playing_ingame)
            {
                e->playing_ingame = FALSE;
                ClientBeginDeathmatch(e);
            }
            if (level.modeset == PRE_MATCH || (level.modeset == MATCH && level.startframe + 150 > level.framenum))
            {
                e->playing_ingame = TRUE;
                e->client->pers.spectator = PLAYING;
                ClientBeginDeathmatch(e);
                e->client->resp.is_spawn = true;
            }
            e->jb_is_bot = true;
            strcpy(e->client->pers.netname, b->bot_netname);
            e->client->pers.team = team;
            e->client->showscores = NO_SCOREBOARD;
            /* Clear cached ent->skins so ClientUserinfoChanged's move_frame+10 guard never restores old team skin! */
            e->skins[0] = '\0';
            Info_SetValueForKey(e->client->pers.userinfo, "skin", (char *)skin);
            ClientUserinfoChanged(e, e->client->pers.userinfo);
            strcpy(e->client->pers.netname, b->bot_netname);
#else
            if (level.modeset == PUBLIC || level.modeset == MATCH)
            {
                PutClientInServer(e);
                e->jb_is_bot = true;
                strcpy(e->client->pers.netname, b->bot_netname);
                e->client->pers.team = team;
                JB_ModSetClientTeamMirror(e, team);
                e->client->pers.spectator = PLAYING;
                e->client->showscores = NO_SCOREBOARD;

                b->enemy = NULL;
                b->path_len = 0;
                b->path_idx = 0;
                b->air_jumping = false;
                b->trick_phase = JB_TPHASE_NONE;
                b->trick_idx = -1;
                b->goal_start_time = 0.0f;
                b->goal_lock_until = 0.0f;
                b->next_goal_time = 0.0f;
                b->anchor_hold_until = 0.0f;
                b->kill_linger_until = 0.0f;
                b->activate_target = NULL;
                b->activate_until = 0.0f;
                b->switch_safe_idx = -1;
                b->switch_opener_idx = -1;
                b->switch_hold_until = 0.0f;
                b->gate_idx = -1;
                b->gate_hold_until = 0.0f;
                b->breakable_target = NULL;
                b->breakable_until = 0.0f;
                b->denial_target = NULL;
                b->denial_until = 0.0f;
                b->push_pad_time = 0.0f;
                JB_NavResetWaterState(b);
                b->water_escape_cooldown = 0.0f;
                VectorCopy(e->s.angles, b->cur_angles);
                VectorCopy(e->s.angles, b->ideal_angles);
                VectorCopy(e->s.origin, b->stuck_ref_pos);
                VectorCopy(e->s.origin, b->last_frame_pos);
                b->stuck_ref_time = level.time;
                jb_trails[i].last_node = -1;
            }
            playerskin(i, va("%s\\%s 0000", b->bot_netname, skin));
#endif
            gi.bprintf(PRINT_HIGH, "%s joined %s\n", e->client->pers.netname, team_names[team]);
            return true;
        }
    }
    return false;
}

void JB_OnHumanConnect(edict_t *ent)
{
    int slot;
    if (!ent || !g_edicts)
        return;
    slot = (int)(ent - g_edicts - 1);
    if (slot >= 0 && slot < jb_max_clients_clamped())
    {
        if (jb_is_bot_client_slot(slot))
            jb_disconnect_bot_slot(slot);
        memset(&jb_player_track[slot], 0, sizeof(jb_player_track[slot]));
        jb_debug_hud[slot] = false;
        jb_kpx_synced[slot] = false;
    }
}

void JB_OnHumanDisconnect(edict_t *ent)
{
    int slot, mc, i, rem_humans = 0;
    if (!ent || !g_edicts)
        return;
    slot = (int)(ent - g_edicts - 1);
    if (slot >= 0 && slot < MAX_CLIENTS)
    {
        jb_trails[slot].last_node = -1;
        memset(&jb_player_track[slot], 0, sizeof(jb_player_track[slot]));
        jb_debug_hud[slot] = false;
        jb_kpx_synced[slot] = false;
    }

    /* Check if any other real human remains connected (including spectators); if 0, restore defaults! */
    mc = jb_max_clients_clamped();
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (i == slot)
            continue;
        if (jb_bots[i].active || e->jb_is_bot)
            continue;
        if (e->inuse && e->client && e->client->pers.connected > 0)
            rem_humans++;
    }
    if (rem_humans == 0)
        JB_PopRestoreServerDefaults();
}

/* =========================================================================
 * Human Greeting Detection -> Natural Delayed Bot Replies
 * ========================================================================= */
static qboolean jb_norm_token_matches_player_or_persona(const char *tok)
{
    int i, mc;
    char tclean[32];
    size_t tn = 0;

    if (!tok || !tok[0])
        return false;
    while (*tok && tn + 1 < sizeof(tclean))
    {
        unsigned char c = (unsigned char)*tok++;
        if (isalnum(c))
            tclean[tn++] = (char)tolower(c);
    }
    tclean[tn] = '\0';
    if (tn < 2)
        return false;

    /* Check connected humans and active bots */
    mc = jb_max_clients_clamped();
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        char nclean[32];
        size_t nn = 0;
        const char *p;
        if (!e->inuse || !e->client || !e->client->pers.netname[0])
            continue;
        for (p = e->client->pers.netname; *p && nn + 1 < sizeof(nclean); p++)
        {
            unsigned char c = (unsigned char)*p & 0x7f;
            if (isalnum(c))
                nclean[nn++] = (char)tolower(c);
        }
        nclean[nn] = '\0';
        if (nn >= 2 && (!strcmp(nclean, tclean) || (tn >= 3 && strstr(nclean, tclean) != NULL)))
            return true;
    }

    /* Check loaded persona names, nicknames and slugs */
    for (i = 0; i < jb_num_personas; i++)
    {
        const char *fields[3];
        int f;
        if (!jb_personas[i].loaded)
            continue;
        fields[0] = jb_personas[i].name;
        fields[1] = jb_personas[i].nickname;
        fields[2] = jb_personas[i].slug;
        for (f = 0; f < 3; f++)
        {
            char pclean[32];
            size_t pn = 0;
            const char *p = fields[f];
            if (!p || !p[0])
                continue;
            for (; *p && pn + 1 < sizeof(pclean); p++)
            {
                unsigned char c = (unsigned char)*p;
                if (isalnum(c))
                    pclean[pn++] = (char)tolower(c);
            }
            pclean[pn] = '\0';
            if (pn >= 2 && !strcmp(pclean, tclean))
                return true;
        }
    }
    return false;
}

static qboolean jb_is_generic_greet_tail(const char *tail)
{
    static const char *generic_tails[] = {
        "all", "everyone", "everybody", "guys", "folks", "yall", "y'all",
        "team", "crew", "there", "gang", "peeps", "people", "boys", "fellas",
        "friends", "whats up", "what's up", "how goes it", "hows it going",
        "how's it going", "all whats up", "all what's up", "guys whats up",
        "guys what's up", NULL
    };
    int k;
    const char *p;

    if (!tail || !tail[0])
        return true;

    /* Reject immediately if any word in the tail addresses a specific player/persona! */
    p = tail;
    while (*p)
    {
        char word[32];
        size_t wn = 0;
        while (*p == ' ') p++;
        while (*p && *p != ' ' && wn + 1 < sizeof(word))
            word[wn++] = *p++;
        word[wn] = '\0';
        if (wn >= 2 && jb_norm_token_matches_player_or_persona(word))
            return false;
    }

    for (k = 0; generic_tails[k]; k++)
    {
        if (!strcmp(tail, generic_tails[k]))
            return true;
    }
    return false;
}

static qboolean jb_is_greeting_text(const char *msg)
{
    char buf[128];
    int n = 0;
    const char *p;
    if (!msg || !msg[0])
        return false;
    while (*msg == ' ' || *msg == '\t') msg++;
    for (p = msg; *p && n < (int)sizeof(buf) - 1; p++)
    {
        unsigned char c = (unsigned char)*p;
        if (c == '\r' || c == '\n') break;
        if (isalnum(c) || c == ' ' || c == '\'')
            buf[n++] = (char)tolower(c);
    }
    while (n > 0 && buf[n - 1] == ' ') n--;
    buf[n] = '\0';
    if (n <= 0 || n > 28)
        return false;

    if (!strcmp(buf, "hi") || !strcmp(buf, "hey") || !strcmp(buf, "yo") ||
        !strcmp(buf, "sup") || !strcmp(buf, "hello") || !strcmp(buf, "hiya") ||
        !strcmp(buf, "heya") || !strcmp(buf, "whats up") || !strcmp(buf, "what's up") ||
        !strcmp(buf, "howdy") || !strcmp(buf, "evening") || !strcmp(buf, "morning"))
        return true;

    /* Greetings with trailing words: only treat generic server-wide greetings ("hi all", "hey everyone",
     * "yo guys") as server-wide; ignore targeted greetings ("hello real trickle", "hey hud", "hi <name>")! */
    if (!strncmp(buf, "hi ", 3))    return jb_is_generic_greet_tail(buf + 3);
    if (!strncmp(buf, "hey ", 4))   return jb_is_generic_greet_tail(buf + 4);
    if (!strncmp(buf, "yo ", 3))    return jb_is_generic_greet_tail(buf + 3);
    if (!strncmp(buf, "sup ", 4))   return jb_is_generic_greet_tail(buf + 4);
    if (!strncmp(buf, "hello ", 6)) return jb_is_generic_greet_tail(buf + 6);
    if (!strncmp(buf, "hiya ", 5))  return jb_is_generic_greet_tail(buf + 5);
    if (!strncmp(buf, "heya ", 5))  return jb_is_generic_greet_tail(buf + 5);
    if (!strncmp(buf, "howdy ", 6)) return jb_is_generic_greet_tail(buf + 6);
    return false;
}

void JB_OnHumanChat(edict_t *speaker, const char *msg)
{
    int i, mc, replied = 0, max_replies;
    if (!speaker || JB_IsBot(speaker) || !msg || !msg[0])
        return;
    if (!JB_BehavEnabled(JB_BEHAV_CHAT) || !jb_chat || jb_chat->value <= 0)
        return;
    if (level.time < jb_global_greet_cooldown_until)
        return;
    if (!jb_is_greeting_text(msg))
        return;

    /* Cap burst replies to 1-2 bots max and start a server-wide 50s greeting cooldown */
    max_replies = (random() < 0.55f) ? 1 : 2;
    mc = jb_max_clients_clamped();
    for (i = 0; i < mc && replied < max_replies; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (!jb_bots[i].active || !e->inuse || !e->client)
            continue;
        if (jb_player_track[i].greeted_humans)
            continue;
        if (jb_bots[i].pending_chat_msg[0])
            continue;
        if (random() < (0.30f + jb_bots[i].profile.chat_rate * 0.08f))
        {
            jb_player_track[i].greeted_humans = true;
            JB_QueueGreetingReply(e, 1.0f + random() * 2.4f);
            replied++;
        }
    }
    if (replied > 0)
        jb_global_greet_cooldown_until = level.time + 50.0f;
}

/* =========================================================================
 * Volume-Masked Acoustic Event Propagation
 * ========================================================================= */
void JB_OnSoundEvent(edict_t *source_ent, vec3_t pos, float loudness)
{
    int i, mc;
    float max_range;
    if (!pos || loudness <= 0.02f || !g_edicts)
        return;
    if (!JB_BehavEnabled(JB_BEHAV_HEARING))
        return;

    max_range = 360.0f + loudness * 720.0f;
    mc = jb_max_clients_clamped();

    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        jb_bot_t *b;
        float d, atten, sig, noise_boost;
        qboolean is_enemy = true;

        if (!jb_bots[i].active || !e->inuse || e->deadflag || e == source_ent)
            continue;
        b = &jb_bots[i];

        d = VectorDistance(e->s.origin, pos);
        if (d > max_range)
            continue;

        /* Require PVS for softer non-gunfire sounds (pickups/footsteps), and attenuate gunfire behind walls! */
        if (loudness < 0.75f && !gi.inPVS(e->s.origin, pos))
            continue;

        atten = 1.0f - (d / max_range);
        sig = loudness * atten;
        {
            vec3_t eye_e, src_p;
            trace_t str;
            VectorCopy(e->s.origin, eye_e); eye_e[2] += 20.0f;
            VectorCopy(pos, src_p); src_p[2] += 20.0f;
            str = gi.trace(eye_e, vec3_origin, vec3_origin, src_p, e, MASK_OPAQUE);
            if (str.fraction < 0.94f)
                sig *= 0.42f; /* Solid walls dampen cross-map shots so cruising gaze stays calm! */
        }

        /* All nearby loud combat sounds (friend or foe!) raise the bot's local acoustic floor */
        if (loudness >= 0.65f)
        {
            noise_boost = sig * 0.85f;
            if (b->local_noise_level < noise_boost)
                b->local_noise_level = noise_boost;
        }

        if (source_ent && source_ent->client && teamplay && teamplay->value &&
            e->client && e->client->pers.team == source_ent->client->pers.team)
            is_enemy = false;

        if (!is_enemy)
            continue;

        /* Only alert to an enemy sound if it rises cleanly above the local acoustic floor! */
        if (sig > b->local_noise_level * 0.55f + 0.16f &&
            (d < 620.0f || sig > 0.45f) &&
            (level.time - b->threat_time) >= 1.2f)
        {
            if (!b->enemy || (level.time - b->enemy_seen_time) > 1.2f)
            {
                VectorCopy(pos, b->threat_pos);
                b->threat_time = level.time;
                if (loudness >= 0.75f && d < 620.0f && random() < b->profile.dm_third_party * 0.35f)
                {
                    VectorCopy(pos, b->enemy_last_pos);
                    b->enemy_seen_time = level.time - 2.0f;
                }
            }
        }
    }
}

void JB_OnGunSound(edict_t *shooter, vec3_t pos)
{
    if (!shooter || !shooter->client)
        return;
    JB_OnSoundEvent(shooter, pos, 0.90f);
}

/* =========================================================================
 * Combat & Bagman Event Hooks (Post-Damage Cover Duck + Context Taunts + Voice)
 * ========================================================================= */
static qboolean jb_probe_cover_duck(edict_t *bot_ent, edict_t *attacker, vec3_t out_pos)
{
    static const float ang_offs[5] = { 90.0f, -90.0f, 135.0f, -135.0f, 180.0f };
    vec3_t to_att, att_eye, mins, maxs;
    float base_yaw;
    int i;

    if (!bot_ent || !attacker)
        return false;
    VectorSubtract(attacker->s.origin, bot_ent->s.origin, to_att);
    to_att[2] = 0.0f;
    if (VectorLength(to_att) < 48.0f)
        return false;
    base_yaw = (float)(atan2(to_att[1], to_att[0]) * (180.0 / M_PI));

    VectorCopy(attacker->s.origin, att_eye);
    att_eye[2] += 22.0f;
    VectorSet(mins, -15.0f, -15.0f, -20.0f);
    VectorSet(maxs, 15.0f, 15.0f, 28.0f);

    for (i = 0; i < 5; i++)
    {
        float rad = (base_yaw + ang_offs[i]) * (float)(M_PI / 180.0);
        vec3_t cand, cand_eye;
        trace_t move_tr, los_tr;

        cand[0] = bot_ent->s.origin[0] + (float)cos(rad) * 84.0f;
        cand[1] = bot_ent->s.origin[1] + (float)sin(rad) * 84.0f;
        cand[2] = bot_ent->s.origin[2];

        move_tr = gi.trace(bot_ent->s.origin, mins, maxs, cand, bot_ent, MASK_PLAYERSOLID);
        if (move_tr.fraction < 0.55f)
            continue;
        VectorCopy(move_tr.endpos, cand);
        if (bot_ent->waterlevel == 0)
        {
            vec3_t down;
            trace_t dtr;
            VectorSet(down, cand[0], cand[1], cand[2] - 140.0f);
            dtr = gi.trace(cand, tv(-10.0f, -10.0f, -2.0f), tv(10.0f, 10.0f, 2.0f),
                           down, bot_ent, MASK_SOLID | MASK_WATER);
            if ((dtr.contents & MASK_WATER) || (gi.pointcontents(dtr.endpos) & MASK_WATER))
                continue;
        }
        VectorCopy(cand, cand_eye);
        cand_eye[2] += 20.0f;
        if (!JB_NavHasVisionLOS(cand_eye, att_eye, bot_ent, attacker))
        {
            VectorCopy(cand, out_pos);
            return true;
        }
        (void)los_tr;
    }
    return false;
}

void JB_OnPlayerDamage(edict_t *targ, edict_t *attacker, vec3_t dir, int damage)
{
    jb_bot_t *b = JB_GetBot(targ);
    int att_slot = (attacker && g_edicts) ? (int)(attacker - g_edicts - 1) : -1;
    int targ_slot = (targ && g_edicts) ? (int)(targ - g_edicts - 1) : -1;

    if (!targ || !attacker || attacker == targ || !attacker->client)
        return;
    if (teamplay && teamplay->value && targ->client && targ->client->pers.team == attacker->client->pers.team)
        return;

    JB_CrashNoteVipHurt(targ, attacker);

    /* Track exchange damage & TTK for ALL players (humans and bots) for [melted] / [ambush_camp] */
    if (att_slot >= 0 && att_slot < MAX_CLIENTS && targ_slot >= 0 && targ_slot < MAX_CLIENTS)
    {
        jb_player_track_t *pt_att = &jb_player_track[att_slot];
        jb_player_track_t *pt_targ = &jb_player_track[targ_slot];
        if (level.time - pt_att->dmg_dealt_time[targ_slot] > 5.0f)
            pt_att->dmg_dealt[targ_slot] = 0.0f;
        pt_att->dmg_dealt[targ_slot] += (float)damage;
        pt_att->dmg_dealt_time[targ_slot] = level.time;

        if (pt_targ->first_hurt_by_time[att_slot] <= 0.0f ||
            level.time - pt_targ->first_hurt_by_time[att_slot] > 5.0f)
            pt_targ->first_hurt_by_time[att_slot] = level.time;
    }

    if (!b || JB_IsExplorePacifist())
        return;

    b->last_hurt_time = level.time;
    b->last_attacker = attacker;
    VectorCopy(attacker->s.origin, b->threat_pos);
    b->threat_time = level.time;
    b->kill_linger_until = 0.0f;
    if (dir)
        VectorCopy(dir, b->last_hurt_dir);

    if (b->local_noise_level < 0.75f)
        b->local_noise_level = 0.75f;

    /* Post-damage burst cover duck: slip behind nearby cover (more proactive in single-life Crash!) */
    if (level.time > b->burst_dmg_window_end)
    {
        b->burst_dmg_accum = 0.0f;
        b->burst_dmg_window_end = level.time + 0.55f;
    }
    b->burst_dmg_accum += (float)damage;
#ifdef JB_MOD_CRASH
    if (b->cr_cautious_until < level.time + 1.8f)
        b->cr_cautious_until = level.time + 1.8f;
    if ((b->burst_dmg_accum >= 25.0f || targ->health < 55) && level.time >= b->cover_duck_until &&
        JB_BehavEnabled(JB_BEHAV_DODGE) && targ->health > 0 && targ->health < 88)
    {
        vec3_t cov;
        if (JB_CrashFindNearbyCover(targ, attacker, cov) || jb_probe_cover_duck(targ, attacker, cov))
        {
            VectorCopy(cov, b->cover_duck_pos);
            b->cover_duck_until = level.time + 1.05f;
        }
        b->burst_dmg_accum = 0.0f;
    }
#else
    if (b->burst_dmg_accum >= 45.0f && level.time >= b->cover_duck_until &&
        JB_BehavEnabled(JB_BEHAV_DODGE) && targ->health > 0 && targ->health < 80)
    {
        vec3_t cov;
        if (jb_probe_cover_duck(targ, attacker, cov))
        {
            VectorCopy(cov, b->cover_duck_pos);
            b->cover_duck_until = level.time + 0.85f;
        }
        b->burst_dmg_accum = 0.0f;
    }
#endif

    if (damage >= 20 || targ->health < (int)b->profile.retreat_hp)
        b->next_goal_time = 0.0f;
}

static unsigned short jb_mod_to_cond_flag(int mod)
{
    int m = mod & ~MOD_FRIENDLY_FIRE;
    if (m == MOD_GRENADE || m == MOD_G_SPLASH || m == MOD_HANDGRENADE || m == MOD_HG_SPLASH || m == MOD_HELD_GRENADE)
        return JB_TC_WEAP_GRENADE;
    if (m == MOD_FLAMETHROWER)
        return JB_TC_WEAP_FLAME;
    if (m == MOD_ROCKET || m == MOD_R_SPLASH)
        return JB_TC_WEAP_ROCKET;
    if (m == MOD_SHOTGUN)
        return JB_TC_WEAP_SHOTGUN;
    return 0;
}

/* Overflow-safe bounded Kingpin voice curse/taunt helper:
 * Caps dynamic gi.soundindex() usage to <= 12 classic lines (never overflows MAX_SOUNDS on heavy maps!),
 * respects MonkeyMod's disable_curse & global level.speaktime rate limit, and uses non-reliable CHAN_VOICE. */
static void jb_play_voice_taunt(edict_t *ent)
{
    static const char *male_curses[6] = {
        "actors/player/male/profanity/level2/cuss2-1.wav",
        "actors/player/male/profanity/level2/cuss2-5.wav",
        "actors/player/male/profanity/level2/cuss2-6.wav",
        "actors/player/male/profanity/level2/cuss2-7.wav",
        "actors/player/male/profanity/level2/cuss2-11.wav",
        "actors/player/male/profanity/level2/cuss2-12.wav"
    };
    static const char *female_curses[6] = {
        "actors/female/profanity/level2/f_cuss2-1.wav",
        "actors/female/profanity/level2/f_cuss2-2.wav",
        "actors/female/profanity/level2/f_cuss2-3.wav",
        "actors/female/profanity/level2/f_cuss2-4.wav",
        "actors/female/profanity/level3/f_cuss3-1.wav",
        "actors/female/profanity/level3/f_cuss3-3.wav"
    };
    const char *wav;
    int sidx;

    if (!ent || !ent->inuse || !ent->client || ent->deadflag || ent->health <= 0)
        return;
#if defined(JB_MOD_CRASH) || !defined(JB_MOD_MMOD21)
    if (level.speaktime > level.time)
        return;
#else
    if (disable_curse)
        return;
    if (level.last_talk_time > level.time - 7.0f)
        return;
#endif

    wav = (ent->gender == GENDER_FEMALE) ? female_curses[rand() % 6] : male_curses[rand() % 6];
    sidx = gi.soundindex((char *)wav);
    if (sidx > 0)
    {
        gi.sound(ent, CHAN_VOICE, sidx, 1.0f, ATTN_NORM, 0);
#if defined(JB_MOD_CRASH) || !defined(JB_MOD_MMOD21)
        ent->client->last_wave = level.time;
        level.speaktime = level.time + 7.0f;
#else
        ent->last_talk_time = level.time;
        level.last_talk_time = level.time;
#endif
    }
}

void JB_OnPlayerKilled(edict_t *targ, edict_t *attacker, int mod)
{
    jb_bot_t *bt = JB_GetBot(targ);
    jb_bot_t *ba = JB_GetBot(attacker);
    int att_slot = (attacker && g_edicts) ? (int)(attacker - g_edicts - 1) : -1;
    int targ_slot = (targ && g_edicts) ? (int)(targ - g_edicts - 1) : -1;
    unsigned short weap_cond = jb_mod_to_cond_flag(mod);
    unsigned short death_conds = weap_cond;
    unsigned short kill_conds = weap_cond;
    float dist = (targ && attacker) ? VectorDistance(targ->s.origin, attacker->s.origin) : 0.0f;
    int victim_bagcash = 0;

    if (targ_slot >= 0 && targ_slot < MAX_CLIENTS)
    {
        victim_bagcash = jb_player_track[targ_slot].last_bagcash;
        jb_trails[targ_slot].last_node = -1;
        jb_trails[targ_slot].in_air_arc = false;
        jb_trails[targ_slot].air_was_jump = false;
        jb_trails[targ_slot].num_air_samples = 0;
        jb_trails[targ_slot].was_on_ground = false;
        jb_player_track[targ_slot].kill_streak = 0;
        jb_player_track[targ_slot].slow_duration = 0.0f;
    }

    if (attacker && attacker != targ && att_slot >= 0 && att_slot < MAX_CLIENTS)
    {
        jb_player_track[att_slot].kill_streak++;
    }

    /* Evaluate fine-grained situational condition bitmask for authentic context-gated chat */
    if (attacker && attacker != targ && targ && att_slot >= 0 && att_slot < MAX_CLIENTS &&
        targ_slot >= 0 && targ_slot < MAX_CLIENTS)
    {
        jb_player_track_t *pt_att = &jb_player_track[att_slot];
        jb_player_track_t *pt_targ = &jb_player_track[targ_slot];
        float victim_dmg = (level.time - pt_targ->dmg_dealt_time[att_slot] <= 5.0f) ? pt_targ->dmg_dealt[att_slot] : 0.0f;
        float ttk = (pt_targ->first_hurt_by_time[att_slot] > 0.0f) ? (level.time - pt_targ->first_hurt_by_time[att_slot]) : 9.0f;

        if (level.time - pt_targ->last_killed_by_time[att_slot] <= 45.0f)
        {
            if (pt_targ->recent_killed_by[att_slot] < 250)
                pt_targ->recent_killed_by[att_slot]++;
        }
        else
        {
            pt_targ->recent_killed_by[att_slot] = 1;
        }
        pt_targ->last_killed_by_time[att_slot] = level.time;

        if (pt_att->slow_duration >= 2.0f)
            death_conds |= JB_TC_AMBUSH_CAMP;
        else if (bt && victim_dmg < 15.0f)
        {
            vec3_t to_att, fwd;
            VectorSubtract(attacker->s.origin, targ->s.origin, to_att);
            VectorNormalize(to_att);
            AngleVectors(bt->cur_angles, fwd, NULL, NULL);
            if (DotProduct(fwd, to_att) < 0.25f)
                death_conds |= JB_TC_AMBUSH_CAMP;
        }

        if (pt_targ->recent_killed_by[att_slot] >= 2 || pt_att->kill_streak >= 4)
            death_conds |= JB_TC_DOMINATED;

        if (victim_dmg < 30.0f || ttk < 0.75f)
            death_conds |= JB_TC_MELTED;
        else if (teamplay && teamplay->value == 1 && targ->client)
        {
            int mt = targ->client->pers.team;
            int et = (mt == 1) ? 2 : 1;
            if ((mt == 1 || mt == 2) && (team_cash[mt] - team_cash[et]) <= -300)
                death_conds |= JB_TC_MELTED;
        }

        if (dist >= 420.0f || !targ->groundentity)
        {
            death_conds |= JB_TC_NICE_SHOT;
            kill_conds |= JB_TC_NICE_SHOT;
        }
        if (dist > 1.0f && dist < 180.0f)
        {
            death_conds |= JB_TC_CLOSE_SURPRISE;
            kill_conds |= JB_TC_CLOSE_SURPRISE;
        }
        if (victim_bagcash >= 100)
        {
            death_conds |= JB_TC_BAG_ROBBED;
            kill_conds |= JB_TC_BAG_ROBBED;
        }

        /* Reset per-exchange damage timers cleanly */
        pt_targ->dmg_dealt[att_slot] = 0.0f;
        pt_targ->first_hurt_by_time[att_slot] = 0.0f;
        pt_att->dmg_dealt[targ_slot] = 0.0f;
        pt_att->first_hurt_by_time[targ_slot] = 0.0f;
    }

    if (bt)
    {
        bt->enemy = NULL;
        bt->seen_raider_ent = NULL;
        bt->seen_raider_time = 0.0f;
        bt->bm_urgent_eval_cd = 0.0f;
        bt->path_len = 0;
        bt->air_jumping = false;
        bt->trick_phase = JB_TPHASE_NONE;
        bt->trick_idx = -1;
        bt->goal_start_time = 0.0f;
        bt->goal_lock_until = 0.0f;
        bt->next_goal_time = 0.0f;
        bt->anchor_hold_until = 0.0f;
        bt->cover_duck_until = 0.0f;
        bt->kill_linger_until = 0.0f;
        bt->activate_target = NULL;
        bt->activate_until = 0.0f;
        bt->switch_safe_idx = -1;
        bt->switch_opener_idx = -1;
        bt->switch_hold_until = 0.0f;
        bt->gate_idx = -1;
        bt->gate_hold_until = 0.0f;
        bt->breakable_target = NULL;
        bt->breakable_until = 0.0f;
        bt->denial_target = NULL;
        bt->denial_until = 0.0f;
        bt->push_pad_time = 0.0f;
        JB_NavResetWaterState(bt);
        bt->water_escape_cooldown = 0.0f;

        /* Anti-feed death position memory + revenge targeting */
        VectorCopy(targ->s.origin, bt->last_death_pos);
        bt->last_death_time = level.time;

        if (attacker && attacker != targ && att_slot >= 0 && att_slot < MAX_CLIENTS)
        {
            bt->last_killer_ent = attacker;
            bt->revenge_until = level.time + 28.0f + bt->profile.revenge_drive * 18.0f;

            if (bt->killed_by_count[att_slot] < 250)
                bt->killed_by_count[att_slot]++;
            if (bt->killed_by_count[att_slot] >= 3)
                death_conds |= JB_TC_DOMINATED;

            /* 1. Try condition-gated {name} directed death reaction first (works on ANY opponent!) */
            if (death_conds != 0)
                JB_QueueDirectedTaunt(targ, attacker, false, death_conds, 1.15f);
            /* 2. Rival-specific death line when dominated by that specific rival */
            if (!bt->pending_chat_msg[0] && bt->killed_by_count[att_slot] >= 2)
                JB_QueueRivalTaunt(targ, attacker, false, 1.35f);
        }
        if (!bt->pending_chat_msg[0])
            JB_QueueTauntEx(targ, JB_T_DEATH, death_conds, 0.80f);
    }

    if (ba && attacker != targ)
    {
        qboolean is_bm = (teamplay && teamplay->value == 1);
        if (targ)
        {
            float sk = JB_GetPersonaModeSkill(&ba->profile, is_bm) * ba->skill_mult * (jb_skill ? jb_skill->value : 1.0f);
            float linger = 0.46f - (sk - 0.7f) * 0.16f + (1.0f - ba->profile.aggression) * 0.08f;
            if (linger < 0.24f) linger = 0.24f;
            if (linger > 0.56f) linger = 0.56f;
            VectorCopy(targ->s.origin, ba->kill_linger_pos);
            ba->kill_linger_pos[2] += 6.0f;
            ba->kill_linger_until = level.time + linger;
        }

        if (targ_slot >= 0 && targ_slot < MAX_CLIENTS)
        {
            if (ba->killed_by_count[targ_slot] >= 2)
                kill_conds |= JB_TC_REVENGE_KILL;
            ba->killed_by_count[targ_slot] = 0;
        }
        if (ba->last_killer_ent == targ)
        {
            ba->last_killer_ent = NULL;
            ba->revenge_until = 0.0f;
        }
        if (ba->seen_raider_ent == targ)
        {
            ba->seen_raider_ent = NULL;
            ba->seen_raider_time = 0.0f;
        }
        /* Killed a Bagman bag-carrier -> break goal lock so killer immediately grabs the dropped raided bag! */
        if (is_bm && victim_bagcash > 0 && attacker && attacker->client &&
            attacker->client->pers.bagcash < MAX_BAGCASH_PLAYER)
        {
            ba->goal_lock_until = 0.0f;
            ba->next_goal_time = 0.0f;
            ba->bm_urgent_eval_cd = 0.0f;
        }

        if (level.time - ba->last_kill_time <= 6.0f)
            ba->recent_kills++;
        else
            ba->recent_kills = 1;
        ba->last_kill_time = level.time;

        if (ba->recent_kills == 3)
            kill_conds |= JB_TC_MK3;
        else if (ba->recent_kills >= 4)
            kill_conds |= JB_TC_MK4;

        /* Authentic Kingpin character voice curse/taunt scaled by mined voice_taunt_rate */
        if (JB_BehavEnabled(JB_BEHAV_CHAT) && level.time >= ba->next_voice_taunt_time && !attacker->deadflag)
        {
            float vchance = (ba->profile.voice_taunt_rate / 18.0f) * ((ba->recent_kills >= 2) ? 1.8f : 1.0f);
            if (vchance > 0.55f) vchance = 0.55f;
            if (random() < vchance)
            {
                jb_play_voice_taunt(attacker);
                ba->next_voice_taunt_time = level.time + 9.0f + random() * 12.0f;
            }
        }

        if (kill_conds != 0)
            JB_QueueDirectedTaunt(attacker, targ, true, kill_conds, 1.0f);
        if (!ba->pending_chat_msg[0])
            JB_QueueRivalTaunt(attacker, targ, true, 1.0f);
        if (!ba->pending_chat_msg[0])
        {
            if (ba->recent_kills >= 2)
                JB_QueueTauntEx(attacker, JB_T_MULTIKILL, kill_conds, 1.15f);
            else
                JB_QueueTauntEx(attacker, JB_T_KILL, kill_conds, 0.70f);
        }
    }
}

void JB_OnItemPickup(edict_t *item_ent, edict_t *picker)
{
    jb_bot_t *b = JB_GetBot(picker);
    int i;
    if (b)
    {
        b->total_pickups++;
        b->next_goal_time = 0.0f;
        /* Grabbing a raided bag off the ground -> break goal lock immediately to return it to base! */
        if (picker && picker->client && picker->client->pers.bagcash > 0 &&
            b->goal_type != JB_GOAL_BM_DEPOSIT && b->goal_type != JB_GOAL_BM_RAID_SAFE)
        {
            b->goal_lock_until = 0.0f;
            b->bm_urgent_eval_cd = 0.0f;
        }
    }
    if (!item_ent)
        return;

    /* Item pickup sound cue (audible nearby when quiet!) */
    if (picker && picker->client)
        JB_OnSoundEvent(picker, item_ent->s.origin, 0.50f);

    for (i = 0; i < jb_nav.num_items; i++)
    {
        if (jb_nav.items[i].ent == item_ent)
        {
            jb_nav.items[i].discovered = 1;
            jb_nav.items[i].available = 0;
            jb_nav.items[i].next_expected_spawn = level.time + jb_nav.items[i].respawn_interval;
            break;
        }
    }
}

void JB_OnSafeSteal(edict_t *thief, int victim_team, int amount)
{
    int i;
    (void)amount;
    if (victim_team == 1 || victim_team == 2)
    {
        jb_nav.safe_raid_time[victim_team] = level.time;
        jb_nav.safe_raider[victim_team] = thief;
        if (thief)
        {
            VectorCopy(thief->s.origin, jb_nav.safe_raid_pos[victim_team]);
            JB_OnSoundEvent(thief, thief->s.origin, 0.65f);
        }

        {
            int mc = jb_max_clients_clamped();
            for (i = 0; i < mc; i++)
            {
                edict_t *e = g_edicts + 1 + i;
                jb_bot_t *ob;
                if (!jb_bots[i].active || !e->inuse || !e->client)
                    continue;
                if (e->client->pers.team == victim_team)
                {
                    qboolean keep_bag_lock = false;
                    ob = &jb_bots[i];
                    ob->next_goal_time = 0.0f;
                    ob->anchor_hold_until = 0.0f;
                    if ((ob->goal_type == JB_GOAL_BM_DEPOSIT && e->client->pers.bagcash > 0) ||
                        (ob->goal_type == JB_GOAL_ITEM && ob->goal_ent && ob->goal_ent->inuse && ob->goal_ent->currentcash < 0))
                        keep_bag_lock = true;
                    if (!keep_bag_lock)
                    {
                        ob->goal_lock_until = 0.0f;
                        ob->bm_urgent_eval_cd = 0.0f;
                    }
                    if (thief)
                    {
                        VectorCopy(thief->s.origin, ob->threat_pos);
                        ob->threat_time = level.time;
                        if (!e->deadflag && thief->inuse && !thief->deadflag &&
                            VectorDistance(e->s.origin, thief->s.origin) < 750.0f &&
                            gi.inPVS(e->s.origin, thief->s.origin))
                        {
                            ob->seen_raider_ent = thief;
                            ob->seen_raider_time = level.time;
                            VectorCopy(thief->s.origin, ob->seen_raider_pos);
                        }
                    }
                    JB_QueueTauntEx(e, JB_T_RAIDED, JB_TC_ANY, 0.55f);
                }
            }
        }
    }
    if (JB_IsBot(thief))
    {
        jb_bot_t *bt = JB_GetBot(thief);
        if (bt)
        {
            bt->next_goal_time = 0.0f;
            if (JB_BehavEnabled(JB_BEHAV_CHAT) && level.time >= bt->next_voice_taunt_time &&
                random() < (bt->profile.voice_taunt_rate / 16.0f))
            {
                jb_play_voice_taunt(thief);
                bt->next_voice_taunt_time = level.time + 10.0f;
            }
        }
        JB_QueueTauntEx(thief, JB_T_STEAL, JB_TC_ANY, 1.15f);
    }
}

void JB_OnSafeDeposit(edict_t *player, int team, int amount)
{
    int slot = (player && g_edicts) ? (int)(player - g_edicts - 1) : -1;
    unsigned short conds = JB_TC_ANY;
    (void)team;
    if (slot >= 0 && slot < MAX_CLIENTS && jb_player_track[slot].last_bagcash >= 100)
        conds |= JB_TC_HEIST_DEPOSIT;

    if (JB_IsBot(player))
    {
        jb_bot_t *bp = JB_GetBot(player);
        if (bp) bp->next_goal_time = 0.0f;
        if (amount >= 80)
            JB_QueueTauntEx(player, JB_T_DEPOSIT, conds, 0.90f);
    }
}

/* =========================================================================
 * Admin / Host / Cheats Bot Debug Sandbox (`jb_test` & `botinfo`)
 * ========================================================================= */
static edict_t *jb_find_crosshair_or_spectated_bot(edict_t *viewer)
{
    vec3_t eye, fwd, end;
    trace_t tr;
    int i, mc;
    edict_t *best = NULL;
    float best_dot = 0.92f;

    if (!viewer || !viewer->client)
        return NULL;
    if (viewer->client->chase_target && JB_IsBot(viewer->client->chase_target))
        return viewer->client->chase_target;

    VectorCopy(viewer->s.origin, eye);
    eye[2] += (float)viewer->viewheight;
    AngleVectors(viewer->client->v_angle, fwd, NULL, NULL);
    VectorMA(eye, 2048.0f, fwd, end);
    tr = gi.trace(eye, vec3_origin, vec3_origin, end, viewer, MASK_SHOT);
    if (tr.ent && JB_IsBot(tr.ent))
        return tr.ent;

    /* Cone fallback so selecting a moving bot under crosshair is forgiving */
    mc = jb_max_clients_clamped();
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        vec3_t to_b;
        float d, dot;
        if (!jb_bots[i].active || !e->inuse || e->deadflag)
            continue;
        VectorSubtract(e->s.origin, eye, to_b);
        d = VectorNormalize(to_b);
        if (d > 1600.0f) continue;
        dot = DotProduct(fwd, to_b);
        if (dot > best_dot)
        {
            best_dot = dot;
            best = e;
        }
    }
    return best;
}

static void jb_print_bot_info(edict_t *viewer, edict_t *bot_ent)
{
    jb_bot_t *b = JB_GetBot(bot_ent);
    if (!viewer || !bot_ent || !b || !bot_ent->client)
    {
        if (viewer)
            cprintf(viewer, PRINT_HIGH, "botinfo: no bot under crosshair or spectated.\n");
        return;
    }
    cprintf(viewer, PRINT_HIGH,
            "=== BotInfo: %s (%s) team=%d hp=%d arm=%d cash=$%d+$%d ===\n"
            "  Goal: %s | Path: %d/%d | Node: %d | Noise: %.2f | Mask: 0x%03X\n"
            "  Style: cash=%.2f raid=%.2f slay=%.2f anchor=%.2f stealth=%.2f | Skill: bm=%.2f dm=%.2f\n",
            bot_ent->client->pers.netname,
            b->is_generic ? "generic" : b->profile.slug,
            bot_ent->client->pers.team,
            bot_ent->health, JB_BotArmorTotal(bot_ent),
            bot_ent->client->pers.currentcash, bot_ent->client->pers.bagcash,
            JB_GoalTypeName(b->goal_type),
            b->path_idx, b->path_len, b->cur_node,
            b->local_noise_level, JB_GetBehavMask(),
            b->profile.bm_cash_drive, b->profile.bm_raid_drive,
            b->profile.bm_slay_drive, b->profile.bm_anchor_bias,
            b->profile.bm_raid_stealth,
            b->profile.bm_skill, b->profile.dm_skill);
}

static void jb_give_test_weapon(edict_t *bot_ent, const char *wname)
{
    gitem_t *it = NULL;
    gitem_t *ammo = NULL;
    int clip_idx;
    if (!bot_ent || !bot_ent->client || !wname)
        return;

    if (!Q_stricmp(wname, "pipe"))
        it = FindItem("Pipe");
    else if (!Q_stricmp(wname, "crowbar"))
        it = FindItem("Crowbar");
    else if (!Q_stricmp(wname, "pistol"))
        { it = FindItem("pistol"); ammo = FindItem("Bullets"); }
    else if (!Q_stricmp(wname, "shotgun"))
        { it = FindItem("Shotgun"); ammo = FindItem("Shells"); }
#ifdef JB_MOD_CRASH
    else if (!Q_stricmp(wname, "m4a1"))
        { it = FindItem("m4a1"); ammo = FindItem("m4a1Ammo"); }
    else if (!Q_stricmp(wname, "dragunov") || !Q_stricmp(wname, "drag"))
        { it = FindItem("dragunov"); ammo = FindItem("dragAmmo"); }
    else if (!Q_stricmp(wname, "mp5"))
        { it = FindItem("mp5"); ammo = FindItem("mp5Ammo"); }
    else if (!Q_stricmp(wname, "uzi"))
        { it = FindItem("uzi"); ammo = FindItem("uziAmmo"); }
    else if (!Q_stricmp(wname, "awsm") || !Q_stricmp(wname, "awp"))
        { it = FindItem("awsm"); ammo = FindItem("awsmAmmo"); }
    else if (!Q_stricmp(wname, "msg90"))
        { it = FindItem("msg90"); ammo = FindItem("msg90Ammo"); }
    else if (!Q_stricmp(wname, "desert") || !Q_stricmp(wname, "deagle"))
        { it = FindItem("desert"); ammo = FindItem("desertAmmo"); }
    else if (!Q_stricmp(wname, "grenade"))
        it = FindItem("grenade");
    else if (!Q_stricmp(wname, "molotov"))
        it = FindItem("molotov");
    else if (!Q_stricmp(wname, "bomb"))
        it = FindItem("bomb");
    else if (!Q_stricmp(wname, "defuse"))
        it = FindItem("defuse");
#else
    else if (!Q_stricmp(wname, "tommy") || !Q_stricmp(wname, "tommygun"))
        { it = FindItem("Tommygun"); ammo = FindItem("Bullets"); }
    else if (!Q_stricmp(wname, "hmg"))
        { it = FindItem("Heavy machinegun"); ammo = FindItem("308cal"); }
    else if (!Q_stricmp(wname, "cooling_hmg") || !Q_stricmp(wname, "hmg_cooling"))
        {
            gitem_t *cm = FindItem("HMG Cooling Mod");
            it = FindItem("Heavy machinegun");
            ammo = FindItem("308cal");
            if (cm) bot_ent->client->pers.inventory[ITEM_INDEX(cm)] = 1;
            bot_ent->client->pers.hmg_shots = 30;
        }
    else if (!Q_stricmp(wname, "bazooka") || !Q_stricmp(wname, "rocket"))
        { it = FindItem("Bazooka"); ammo = FindItem("Rockets"); }
    else if (!Q_stricmp(wname, "grenade") || !Q_stricmp(wname, "gl"))
        { it = FindItem("Grenade Launcher"); ammo = FindItem("Grenades"); }
    else if (!Q_stricmp(wname, "flame") || !Q_stricmp(wname, "flamethrower")
        || !Q_stricmp(wname, "freeze") || !Q_stricmp(wname, "freezethrower"))
        { it = FindItem("FlameThrower"); ammo = FindItem("Gas"); }
#endif
    else if (!Q_stricmp(wname, "next"))
    {
        static const char *cycle[] = { "pistol", "shotgun", "tommy", "hmg", "bazooka", "grenade", "flame", "pipe" };
        const char *cur = bot_ent->client->pers.weapon ? bot_ent->client->pers.weapon->pickup_name : "";
        int idx = 0;
        if (strstr(cur, "Pistol")) idx = 1;
        else if (strstr(cur, "Shotgun")) idx = 2;
        else if (strstr(cur, "Tommy")) idx = 3;
        else if (strstr(cur, "Heavy")) idx = 4;
        else if (strstr(cur, "Bazooka")) idx = 5;
        else if (strstr(cur, "Grenade")) idx = 6;
        else if (strstr(cur, "Flame") || strstr(cur, "Freeze")) idx = 7;
        jb_give_test_weapon(bot_ent, cycle[idx]);
        return;
    }

    if (!it)
        return;
    bot_ent->client->pers.inventory[ITEM_INDEX(it)] = 1;
    if (ammo)
        bot_ent->client->pers.inventory[ITEM_INDEX(ammo)] = 120;
    clip_idx = QweryClipIndex(it);
    if (clip_idx > 0 && bot_ent->client->pers.weapon_clip[clip_idx] <= 0)
        bot_ent->client->pers.weapon_clip[clip_idx] = 10;
    Use_Weapon(bot_ent, it);
}

static void jb_exec_test_action(edict_t *caller, edict_t *bot_ent, const char *action, const char *arg)
{
    jb_bot_t *b = JB_GetBot(bot_ent);
    if (!bot_ent || !b || !bot_ent->client || !action)
        return;

    if (!Q_stricmp(action, "reload"))
    {
        if (bot_ent->client->pers.weapon)
        {
            int cidx = QweryClipIndex(bot_ent->client->pers.weapon);
            if (cidx > 0 && bot_ent->client->pers.weapon_clip[cidx] > 1)
                bot_ent->client->pers.weapon_clip[cidx] -= 1;
            if (bot_ent->client->ammo_index > 0 && bot_ent->client->pers.inventory[bot_ent->client->ammo_index] < 10)
                bot_ent->client->pers.inventory[bot_ent->client->ammo_index] = 30;
            Cmd_Reload_f(bot_ent);
        }
    }
    else if (!Q_stricmp(action, "giveweap"))
    {
        jb_give_test_weapon(bot_ent, (arg && arg[0]) ? arg : "next");
    }
    else if (!Q_stricmp(action, "crouch"))
    {
        if (b->test_force_crouch_until > level.time)
            b->test_force_crouch_until = 0.0f;
        else
            b->test_force_crouch_until = level.time + 10.0f;
    }
    else if (!Q_stricmp(action, "jump"))
    {
        if (bot_ent->groundentity)
        {
            bot_ent->velocity[2] = 275.0f;
            bot_ent->groundentity = NULL;
        }
    }
    else if (!Q_stricmp(action, "fire_burst"))
    {
        b->test_force_fire_until = level.time + 1.0f;
    }
    else if (!Q_stricmp(action, "grenade"))
    {
        jb_give_test_weapon(bot_ent, "grenade");
        b->test_force_fire_until = level.time + 0.65f;
    }
    else if (!Q_stricmp(action, "voice_taunt"))
    {
        jb_play_voice_taunt(bot_ent);
    }
    else if (!Q_stricmp(action, "pace"))
    {
        if (!arg || !arg[0] || !Q_stricmp(arg, "normal"))
            { b->test_pace_mode = JB_PACE_NORMAL; b->test_pace_until = 0.0f; }
        else if (!Q_stricmp(arg, "run"))
            { b->test_pace_mode = JB_PACE_RUN; b->test_pace_until = level.time + 20.0f; }
        else if (!Q_stricmp(arg, "strafe"))
            { b->test_pace_mode = JB_PACE_STRAFE; b->test_pace_until = level.time + 20.0f; }
        else if (!Q_stricmp(arg, "walk"))
            { b->test_pace_mode = JB_PACE_WALK; b->test_pace_until = level.time + 20.0f; }
        else if (!Q_stricmp(arg, "follow") || !Q_stricmp(arg, "follow_me"))
            { b->test_pace_mode = JB_PACE_FOLLOW_ME; b->test_follow_ent = caller; b->test_pace_until = level.time + 30.0f; }
    }
    else if (!Q_stricmp(action, "givebag"))
    {
        int amt = (arg && arg[0]) ? atoi(arg) : 200;
        if (amt <= 0) amt = 200;
        if (amt > MAX_BAGCASH_PLAYER) amt = MAX_BAGCASH_PLAYER;
        bot_ent->client->pers.bagcash = amt;
        b->goal_lock_until = 0.0f;
        b->next_goal_time = 0.0f;
    }
    else if (!Q_stricmp(action, "givecash"))
    {
        int amt = (arg && arg[0]) ? atoi(arg) : 100;
        if (amt <= 0) amt = 100;
        if (amt > MAX_CASH_PLAYER) amt = MAX_CASH_PLAYER;
        bot_ent->client->pers.currentcash = amt;
        b->goal_lock_until = 0.0f;
        b->next_goal_time = 0.0f;
    }
    else if (!Q_stricmp(action, "raid_safe"))
    {
        int et = (bot_ent->client->pers.team == 1) ? 2 : 1;
        vec3_t spos;
        edict_t *sent = NULL;
        if (JB_NavPickBestSafe(bot_ent, b, et, spos, &sent))
        {
            b->goal_type = JB_GOAL_BM_RAID_SAFE;
            b->goal_ent = sent;
            VectorCopy(spos, b->goal_pos);
            b->goal_lock_until = level.time + 15.0f;
            b->path_len = 0;
        }
    }
    else if (!Q_stricmp(action, "go_cash"))
    {
        int i;
        for (i = 0; i < jb_nav.num_items; i++)
        {
            if (jb_nav.items[i].kind == JB_ITEM_CASH_SPAWN)
            {
                b->goal_type = JB_GOAL_BM_CASH_DROP;
                b->goal_item_idx = i;
                b->goal_ent = jb_nav.items[i].ent;
                VectorCopy(jb_nav.items[i].origin, b->goal_pos);
                b->goal_lock_until = level.time + 15.0f;
                b->path_len = 0;
                break;
            }
        }
    }
    else if (!Q_stricmp(action, "kill"))
    {
        vec3_t dir = { 1, 0, 0 };
        int mod = MOD_BARMACHINEGUN;
        if (arg && !Q_stricmp(arg, "shotgun")) mod = MOD_SHOTGUN;
        else if (arg && !Q_stricmp(arg, "rocket")) mod = MOD_ROCKET;
        else if (arg && !Q_stricmp(arg, "flame")) mod = MOD_FLAMETHROWER;
        if (caller)
        {
            VectorSubtract(bot_ent->s.origin, caller->s.origin, dir);
            VectorNormalize(dir);
        }
        T_Damage(bot_ent, caller ? caller : bot_ent, caller ? caller : bot_ent,
                 dir, bot_ent->s.origin, vec3_origin, 500, 120, 0, mod);
    }
    else if (!Q_stricmp(action, "hurt"))
    {
        int dmg = (arg && arg[0]) ? atoi(arg) : 50;
        if (dmg <= 0) dmg = 50;
        T_Damage(bot_ent, caller ? caller : bot_ent, caller ? caller : bot_ent,
                 vec3_origin, bot_ent->s.origin, vec3_origin, dmg, 0, 0, MOD_BARMACHINEGUN);
    }
    else if (!Q_stricmp(action, "tp_here") && caller)
    {
        vec3_t fwd, dst;
        trace_t tr;
        AngleVectors(caller->client->v_angle, fwd, NULL, NULL);
        fwd[2] = 0.0f;
        VectorNormalize(fwd);
        VectorMA(caller->s.origin, 120.0f, fwd, dst);
        dst[2] = caller->s.origin[2] + 8.0f;
        tr = gi.trace(caller->s.origin, bot_ent->mins, bot_ent->maxs, dst, caller, MASK_PLAYERSOLID);
        VectorCopy(tr.endpos, bot_ent->s.origin);
        VectorClear(bot_ent->velocity);
        gi.linkentity(bot_ent);
        b->path_len = 0;
    }
}

static qboolean jb_handle_test_cmd(edict_t *caller, const char *sub, const char *a1, const char *a2, const char *a3)
{
    unsigned int mask = JB_GetBehavMask();
    char buf[24];

    if (!sub || !sub[0] || !Q_stricmp(sub, "status"))
    {
        if (caller)
            cprintf(caller, PRINT_HIGH, "jb_test: mask=0x%03X (move=%d fire=%d humans=%d aim=%d dodge=%d pads=%d doors=%d loot=%d bm=%d anchor=%d hear=%d chat=%d)\n",
                    mask,
                    (mask & JB_BEHAV_MOVE) ? 1 : 0, (mask & JB_BEHAV_FIRE) ? 1 : 0,
                    (mask & JB_BEHAV_TARGET_HUMANS) ? 1 : 0, (mask & JB_BEHAV_AIM) ? 1 : 0,
                    (mask & JB_BEHAV_DODGE) ? 1 : 0, (mask & JB_BEHAV_JUMPPADS) ? 1 : 0,
                    (mask & JB_BEHAV_DOORS) ? 1 : 0, (mask & JB_BEHAV_LOOT) ? 1 : 0,
                    (mask & JB_BEHAV_BAGMAN) ? 1 : 0, (mask & JB_BEHAV_ANCHOR) ? 1 : 0,
                    (mask & JB_BEHAV_HEARING) ? 1 : 0, (mask & JB_BEHAV_CHAT) ? 1 : 0);
        else
            gi.dprintf("jb_test: mask=0x%03X\n", mask);
        return true;
    }

    if (!Q_stricmp(sub, "sync"))
    {
        if (caller) JB_SyncDebugStateToClient(caller);
        else JB_SyncDebugStateAll();
        return true;
    }

    if (!Q_stricmp(sub, "hud") && caller)
    {
        int slot = (int)(caller - g_edicts - 1);
        if (slot >= 0 && slot < MAX_CLIENTS)
        {
            jb_debug_hud[slot] = (a1 && a1[0]) ? (atoi(a1) != 0) : !jb_debug_hud[slot];
            cprintf(caller, PRINT_HIGH, "Joybots Debug HUD: %s\n", jb_debug_hud[slot] ? "ON" : "OFF");
            JB_SyncDebugStateToClient(caller);
        }
        return true;
    }

    if (!Q_stricmp(sub, "mask") && a1 && a1[0])
    {
        unsigned long nm = (a1[0] == '0' && (a1[1] == 'x' || a1[1] == 'X')) ? strtoul(a1 + 2, NULL, 16) : strtoul(a1, NULL, 16);
        Com_sprintf(buf, sizeof(buf), "%u", (unsigned int)(nm & JB_BEHAV_ALL));
        gi.cvar_set("jb_behav_mask", buf);
        JB_SyncDebugStateAll();
        if (caller) cprintf(caller, PRINT_HIGH, "jb_behav_mask = 0x%03X\n", JB_GetBehavMask());
        return true;
    }

    if (!Q_stricmp(sub, "toggle") && a1 && a1[0])
    {
        int bit = -1;
        if (a1[0] >= '0' && a1[0] <= '9')
            bit = atoi(a1);
        else if (!Q_stricmp(a1, "move")) bit = 0;
        else if (!Q_stricmp(a1, "fire")) bit = 1;
        else if (!Q_stricmp(a1, "target_humans") || !Q_stricmp(a1, "humans")) bit = 2;
        else if (!Q_stricmp(a1, "aim")) bit = 3;
        else if (!Q_stricmp(a1, "dodge")) bit = 4;
        else if (!Q_stricmp(a1, "jumppads")) bit = 5;
        else if (!Q_stricmp(a1, "doors")) bit = 6;
        else if (!Q_stricmp(a1, "loot")) bit = 7;
        else if (!Q_stricmp(a1, "bagman")) bit = 8;
        else if (!Q_stricmp(a1, "anchor")) bit = 9;
        else if (!Q_stricmp(a1, "hearing")) bit = 10;
        else if (!Q_stricmp(a1, "chat")) bit = 11;
        else if (!Q_stricmp(a1, "cr_bomb") || !Q_stricmp(a1, "bomb")) bit = 12;
        else if (!Q_stricmp(a1, "cr_vip") || !Q_stricmp(a1, "vip")) bit = 13;

        if (bit >= 0 && bit <= 13)
        {
            mask ^= (1u << bit);
            Com_sprintf(buf, sizeof(buf), "%u", mask & JB_BEHAV_ALL);
            gi.cvar_set("jb_behav_mask", buf);
            JB_SyncDebugStateAll();
            if (caller) cprintf(caller, PRINT_HIGH, "jb_test: toggled bit %d -> mask 0x%04X\n", bit, JB_GetBehavMask());
        }
        return true;
    }

    if (!Q_stricmp(sub, "preset") && a1 && a1[0])
    {
        unsigned int nm = JB_BEHAV_ALL;
        if (!Q_stricmp(a1, "none") || !Q_stricmp(a1, "off"))
            nm = 0;
        else if (!Q_stricmp(a1, "showcase") || !Q_stricmp(a1, "peaceful"))
            nm = JB_BEHAV_MOVE | JB_BEHAV_JUMPPADS | JB_BEHAV_DOORS | JB_BEHAV_BAGMAN | JB_BEHAV_LOOT |
                 JB_BEHAV_CR_BOMB | JB_BEHAV_CR_VIP;
        Com_sprintf(buf, sizeof(buf), "%u", nm);
        gi.cvar_set("jb_behav_mask", buf);
        JB_SyncDebugStateAll();
        if (caller) cprintf(caller, PRINT_HIGH, "jb_test: preset '%s' -> mask 0x%04X\n", a1, nm);
        return true;
    }

    if (!Q_stricmp(sub, "reset"))
    {
        Com_sprintf(buf, sizeof(buf), "%u", (unsigned int)JB_BEHAV_ALL);
        gi.cvar_set("jb_behav_mask", buf);
        JB_SyncDebugStateAll();
        if (caller) cprintf(caller, PRINT_HIGH, "jb_test: reset -> mask 0x%04X\n", JB_GetBehavMask());
        return true;
    }

    if (!Q_stricmp(sub, "do") && a1 && a1[0] && a2 && a2[0])
    {
        int i, mc = jb_max_clients_clamped(), count = 0;
        if (!Q_stricmp(a1, "crosshair") || !Q_stricmp(a1, "spec"))
        {
            edict_t *tb = jb_find_crosshair_or_spectated_bot(caller);
            if (tb) { jb_exec_test_action(caller, tb, a2, a3); count = 1; }
        }
        else
        {
            int filter_team = 0;
            qboolean match_all = (!Q_stricmp(a1, "all"));
            if (!Q_stricmp(a1, "dragons") || !Q_stricmp(a1, "team1") || !Q_stricmp(a1, "1")) filter_team = 1;
            else if (!Q_stricmp(a1, "nikki") || !Q_stricmp(a1, "team2") || !Q_stricmp(a1, "2")) filter_team = 2;

            for (i = 0; i < mc; i++)
            {
                edict_t *e = g_edicts + 1 + i;
                if (!jb_bots[i].active || !e->inuse || !e->client)
                    continue;
                if (match_all ||
                    (filter_team > 0 && e->client->pers.team == filter_team) ||
                    (!filter_team && (!Q_stricmp(e->client->pers.netname, a1) ||
                                      !Q_stricmp(e->client->pers.netname + 1, a1) ||
                                      !Q_stricmp(jb_bots[i].profile.slug, a1))))
                {
                    jb_exec_test_action(caller, e, a2, a3);
                    count++;
                }
            }
        }
        if (caller)
            cprintf(caller, PRINT_HIGH, "jb_test: executed '%s' on %d bot(s)\n", a2, count);
        return true;
    }

    if (caller)
        cprintf(caller, PRINT_HIGH, "Usage: jb_test <status|mask|toggle|preset|hud|sync|do> ...\n");
    return true;
}

qboolean JB_ClientCommand(edict_t *ent, const char *cmd)
{
    if (!ent || !cmd)
        return false;

    if (!Q_stricmp(cmd, "jb_botlist"))
    {
        JB_PopSendBotList(ent);
        return true;
    }

    if (!Q_stricmp(cmd, "jb_test"))
    {
        if (!jb_can_use_debug_sandbox(ent))
        {
            cprintf(ent, PRINT_HIGH, "jb_test is restricted to server admins, local hosts, or cheats mode.\n");
            return true;
        }
        return jb_handle_test_cmd(ent, gi.argv(1), gi.argv(2), gi.argv(3), gi.argv(4));
    }

    if (!Q_stricmp(cmd, "botinfo"))
    {
        edict_t *tb;
        if (!jb_can_use_debug_sandbox(ent))
        {
            cprintf(ent, PRINT_HIGH, "botinfo is restricted to server admins, local hosts, or cheats mode.\n");
            return true;
        }
        tb = jb_find_crosshair_or_spectated_bot(ent);
        jb_print_bot_info(ent, tb);
        return true;
    }

    return false;
}

/* =========================================================================
 * Main Per-Server-Frame Driver (Called Inside G_RunFrame)
 * ========================================================================= */
void JB_RunFrame(void)
{
    int mc, i;

    if (!jb_inited)
        return;

    mc = jb_max_clients_clamped();

    /* 0. Update human/bot shared context trackers (slow_duration, bagcash) + one-time KPX client sync */
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (!e->inuse || !e->client || e->client->pers.connected <= 0)
            continue;

        if (!jb_bots[i].active && !jb_kpx_synced[i])
        {
            jb_kpx_synced[i] = true;
            JB_PopSyncBotState(e);
            JB_SyncDebugStateToClient(e);
        }

        if (JB_ModIsPlayerAlive(e))
        {
            jb_player_track_t *pt = &jb_player_track[i];
            float dt_t = level.time - pt->last_update_time;
            if (dt_t > 0.01f && dt_t < 0.5f)
            {
                float spd2d = (float)sqrt(e->velocity[0] * e->velocity[0] + e->velocity[1] * e->velocity[1]);
                if (spd2d < 75.0f)
                    pt->slow_duration += dt_t;
                else
                    pt->slow_duration = 0.0f;
            }
            VectorCopy(e->s.origin, pt->last_pos);
            pt->last_update_time = level.time;
            pt->last_bagcash = e->client->pers.bagcash;

            /* Record real human trails too (ReaperBot learns human shortcuts!) */
            if (!jb_bots[i].active)
                JB_NavRecordActor(e);
        }

        /* Optional live debug HUD center/console stream for admins with `jb_test hud 1` */
        if (!jb_bots[i].active && jb_debug_hud[i] && level.time >= jb_debug_hud_next[i] &&
            e->client->showscores == NO_SCOREBOARD)
        {
            edict_t *tb = jb_find_crosshair_or_spectated_bot(e);
            jb_debug_hud_next[i] = level.time + 0.5f;
            if (tb && tb->client)
            {
                jb_bot_t *tb_ai = JB_GetBot(tb);
                if (tb_ai)
                {
                    char layout[512];
                    Com_sprintf(layout, sizeof(layout),
                        "xl 8 yb -92 dmstr 883 \"BOT: %s [%s] HP:%d $%d+$%d\" "
                        "xl 8 yb -76 dmstr 686 \"Goal:%s Node:%d Path:%d/%d Noise:%.2f Mask:%03X\" "
                        "xl 8 yb -60 dmstr 668 \"Cash:%.2f Raid:%.2f Slay:%.2f Anch:%.2f Stlth:%.2f\" ",
                        tb->client->pers.netname,
                        tb_ai->is_generic ? "generic" : tb_ai->profile.slug,
                        tb->health, tb->client->pers.currentcash, tb->client->pers.bagcash,
                        JB_GoalTypeName(tb_ai->goal_type), tb_ai->cur_node, tb_ai->path_idx, tb_ai->path_len,
                        tb_ai->local_noise_level, JB_GetBehavMask(),
                        tb_ai->profile.bm_cash_drive, tb_ai->profile.bm_raid_drive,
                        tb_ai->profile.bm_slay_drive, tb_ai->profile.bm_anchor_bias,
                        tb_ai->profile.bm_raid_stealth);
                    gi.WriteByte(svc_layout);
                    gi.WriteString(layout);
                    gi.unicast(e, false);
                }
            }
        }
    }

    if (!jb_enable || jb_enable->value <= 0)
        return;

    /* 2. Dynamic per-map population backfill & levelbots balance */
    JB_PopThink();

    /* 3. End-of-match GG chorus */
    if (level.intermissiontime && !jb_gg_sent_this_map)
    {
        jb_gg_sent_this_map = true;
        for (i = 0; i < mc; i++)
        {
            edict_t *e = g_edicts + 1 + i;
            if (jb_bots[i].active && e->inuse)
            {
                jb_bots[i].pending_chat_msg[0] = '\0';
                jb_bots[i].next_chat_time = 0.0f;
                JB_QueueTaunt(e, JB_T_GG, 1.25f);
            }
        }
    }

    /* 4. Periodic safe persistence of learned map knowledge (every 90s, or 25s in pacifist exploration) */
    if (jb_nav.loaded && jb_nav.dirty &&
        (level.time - jb_nav.last_save_time) > (JB_IsExplorePacifist() ? 25.0f : 90.0f))
        JB_NavSaveKnowledge();

    /* 5. Step every active bot through MonkeyMod's real ClientThink */
    for (i = 0; i < mc; i++)
    {
        edict_t *ent = g_edicts + 1 + i;
        jb_bot_t *b = &jb_bots[i];
        usercmd_t ucmd;
        float dt;
        int k;

        if (!b->active)
            continue;
        if (!ent->inuse || !ent->client)
        {
            jb_purge_bot_slot_memory(i);
            continue;
        }
        ent->jb_is_bot = true;

        dt = level.time - b->last_think_time;
        if (dt <= 0.001f) dt = FRAMETIME;
        if (dt > 0.15f) dt = 0.15f;
        b->last_think_time = level.time;

        memset(&ucmd, 0, sizeof(ucmd));
        ucmd.msec = (byte)(dt * 1000.0f);
        if (ucmd.msec < 10) ucmd.msec = 10;
        if (ucmd.msec > 150) ucmd.msec = 150;
        ucmd.impulse = 0;

        if (level.intermissiontime)
        {
            JB_PumpChat(ent, b);
            continue;
        }

        if (!JB_MOD_IS_MATCH_LIVE())
        {
            ClientThink(ent, &ucmd);
            continue;
        }

#ifdef JB_MOD_CRASH
        /* Crash Squad 0.6: one-life round discipline!
         * Bots that are dead / spectating waiting for next round stay silent & still. */
        if (!ent->playing_ingame || ent->solid == SOLID_NOT)
        {
            JB_PumpChat(ent, b);
            ClientThink(ent, &ucmd);
            continue;
        }
        if (JB_MOD_IS_FREEZE_TIME() || level.roundover)
        {
            if (level.roundover)
                JB_PumpChat(ent, b);
            ClientThink(ent, &ucmd);
            continue;
        }
#else
        if (ent->solid == SOLID_NOT && !ent->deadflag)
        {
            ent->client->pers.spectator = PLAYING;
            if (teamplay && teamplay->value && ent->client->pers.team != 1 && ent->client->pers.team != 2)
            {
                int c1 = JB_CountActiveHumans(1) + JB_CountBots(1);
                int c2 = JB_CountActiveHumans(2) + JB_CountBots(2);
                ent->client->pers.team = (b->desired_team == 1 || b->desired_team == 2) ? b->desired_team : ((c1 <= c2) ? 1 : 2);
            }
            PutClientInServer(ent);
            ent->jb_is_bot = true;
            strcpy(ent->client->pers.netname, b->bot_netname);
            JB_ModSetClientTeamMirror(ent, ent->client->pers.team);
            ent->client->showscores = NO_SCOREBOARD;
            b->goal_start_time = 0.0f;
            b->goal_lock_until = 0.0f;
            b->next_goal_time = 0.0f;
            b->anchor_hold_until = 0.0f;
            b->activate_target = NULL;
            b->activate_until = 0.0f;
            b->switch_safe_idx = -1;
            b->switch_opener_idx = -1;
            b->switch_hold_until = 0.0f;
            b->gate_idx = -1;
            b->gate_hold_until = 0.0f;
            b->breakable_target = NULL;
            b->breakable_until = 0.0f;
            b->denial_target = NULL;
            b->denial_until = 0.0f;
            JB_ClearFlankState(b);
            b->seen_raider_ent = NULL;
            b->seen_raider_time = 0.0f;
            b->bm_urgent_eval_cd = 0.0f;
            b->push_pad_time = 0.0f;
            JB_NavResetWaterState(b);
            b->water_escape_cooldown = 0.0f;
            VectorCopy(ent->s.angles, b->cur_angles);
            VectorCopy(ent->s.angles, b->ideal_angles);
            VectorCopy(ent->s.origin, b->stuck_ref_pos);
            VectorCopy(ent->s.origin, b->last_frame_pos);
            b->stuck_ref_time = level.time;
            continue;
        }
#endif

        if (ent->deadflag)
        {
            JB_ResetHumanMoveLimits(b);
            if (level.time >= ent->client->respawn_time + 1.3f)
                ucmd.buttons = BUTTON_ATTACK;
            JB_PumpChat(ent, b);
        }
#ifndef JB_MOD_CRASH
        else if (ent->kpx_frozen)
        {
            b->stuck_ref_time = level.time;
            VectorCopy(ent->s.origin, b->stuck_ref_pos);
            VectorCopy(ent->s.origin, b->last_frame_pos);
        }
#endif
        else
        {
            float moved = VectorDistance(ent->s.origin, b->last_frame_pos);
            if (moved < 250.0f)
                b->total_dist_moved += moved;
            VectorCopy(ent->s.origin, b->last_frame_pos);

            JB_BrainThink(ent, b, dt, &ucmd);
            JB_ApplyHumanMovementLimits(ent, b, dt, &ucmd);
        }

        for (k = 0; k < 3; k++)
        {
            float delta = SHORT2ANGLE(ent->client->ps.pmove.delta_angles[k]);
            ucmd.angles[k] = (short)ANGLE2SHORT(b->cur_angles[k] - delta);
        }

        ClientThink(ent, &ucmd);

        if (ent->deadflag)
            VectorCopy(ent->s.angles, b->cur_angles);
    }
}

/* =========================================================================
 * Host Server Commands (`sv jb_*`)
 * ========================================================================= */
static int jb_parse_team_arg(const char *s)
{
    if (!s || !s[0]) return 0;
    if (!Q_stricmp(s, "1") || !Q_stricmp(s, "d") || !Q_stricmp(s, "dragon") || !Q_stricmp(s, "dragons")) return 1;
    if (!Q_stricmp(s, "2") || !Q_stricmp(s, "n") || !Q_stricmp(s, "nikki") || !Q_stricmp(s, "nikkis")) return 2;
    return 0;
}

qboolean JB_ServerCommand(void)
{
    char *cmd = gi.argv(1);
    if (!cmd || !cmd[0])
        return false;

    if (!Q_stricmp(cmd, "jb_add") || !Q_stricmp(cmd, "addbot"))
    {
        const char *name = (gi.argc() >= 3) ? gi.argv(2) : "generic";
        int team = (gi.argc() >= 4) ? jb_parse_team_arg(gi.argv(3)) : 0;
        float sk = (gi.argc() >= 5) ? (float)atof(gi.argv(4)) : 1.0f;
        JB_SpawnBot(name, team, sk, true);
        return true;
    }

    if (!Q_stricmp(cmd, "jb_remove") || !Q_stricmp(cmd, "removebot"))
    {
        const char *sel = (gi.argc() >= 3) ? gi.argv(2) : "one";
        if (!JB_RemoveBot(sel))
            gi.dprintf("Joybots: no matching bot '%s' to remove\n", sel);
        return true;
    }

    if (!Q_stricmp(cmd, "jb_team"))
    {
        if (gi.argc() < 4)
        {
            gi.dprintf("Usage: sv jb_team <botname> <dragons|nikki|1|2>\n");
            return true;
        }
        if (!JB_SetBotTeam(gi.argv(2), jb_parse_team_arg(gi.argv(3))))
            gi.dprintf("Joybots: could not move '%s' to team '%s'\n", gi.argv(2), gi.argv(3));
        return true;
    }

    if (!Q_stricmp(cmd, "jb_skill"))
    {
        if (gi.argc() >= 3)
            gi.cvar_set("jb_skill", gi.argv(2));
        gi.dprintf("Joybots: jb_skill = %s\n", jb_skill ? jb_skill->string : "1.0");
        return true;
    }

    if (!Q_stricmp(cmd, "jb_doppelganger"))
    {
        if (gi.argc() >= 3)
            gi.cvar_set("jb_allow_doppelganger", gi.argv(2));
        gi.dprintf("Joybots: jb_allow_doppelganger = %s\n",
                   jb_allow_doppelganger ? jb_allow_doppelganger->string : "0");
        return true;
    }

    if (!Q_stricmp(cmd, "jb_explore_pacifist"))
    {
        int i, mc;
        if (gi.argc() >= 3)
            gi.cvar_set("jb_explore_pacifist", gi.argv(2));
        mc = jb_max_clients_clamped();
        for (i = 0; i < mc; i++)
        {
            if (jb_bots[i].active)
            {
                jb_bots[i].enemy = NULL;
                jb_bots[i].next_goal_time = 0.0f;
                jb_bots[i].goal_lock_until = 0.0f;
                jb_bots[i].path_len = 0;
                JB_ClearFlankState(&jb_bots[i]);
            }
        }
        gi.dprintf("Joybots: jb_explore_pacifist = %s\n",
                   jb_explore_pacifist ? jb_explore_pacifist->string : "0");
        return true;
    }

    if (!Q_stricmp(cmd, "jb_test"))
    {
        return jb_handle_test_cmd(NULL, gi.argv(2), gi.argv(3), gi.argv(4), gi.argv(5));
    }

    if (!Q_stricmp(cmd, "jb_status") || !Q_stricmp(cmd, "jb_list"))
    {
        JB_PopPrintStatus();
        return true;
    }

    if (!Q_stricmp(cmd, "jb_trace"))
    {
        int i, mc = jb_max_clients_clamped();
        for (i = 0; i < mc; i++)
        {
            edict_t *e = g_edicts + 1 + i;
            jb_bot_t *b = &jb_bots[i];
            int wn = (b->path_len > 0 && b->path_idx < b->path_len) ? b->path[b->path_idx] : -1;
            int wlast = (b->path_len > 0) ? b->path[b->path_len - 1] : -1;
            if (!b->active || !e->inuse || !e->client)
                continue;
            gi.dprintf("JBTRACE %-12s T%d hp=%3d $%d+%d dep=$%d wl=%d gnd=%d pos=(%.0f,%.0f,%.0f) g=%d(%s) gp=(%.0f,%.0f,%.0f) cur=N%d wp=%d/%d:N%d(%.0f,%.0f,%.0f)->N%d en=%s(%.1f) esc=%.1f stk=%.2f/%d\n",
                       e->client->pers.netname, e->client->pers.team, e->health,
                       e->client->pers.currentcash, e->client->pers.bagcash, e->client->resp.deposited,
                       e->waterlevel, e->groundentity ? 1 : 0,
                       e->s.origin[0], e->s.origin[1], e->s.origin[2],
                       (int)b->goal_type, JB_GoalTypeName(b->goal_type),
                       b->goal_pos[0], b->goal_pos[1], b->goal_pos[2],
                       b->cur_node, b->path_idx, b->path_len, wn,
                       (wn >= 0 && jb_nav.nodes && wn < jb_nav.num_nodes) ? jb_nav.nodes[wn].origin[0] : 0.0f,
                       (wn >= 0 && jb_nav.nodes && wn < jb_nav.num_nodes) ? jb_nav.nodes[wn].origin[1] : 0.0f,
                       (wn >= 0 && jb_nav.nodes && wn < jb_nav.num_nodes) ? jb_nav.nodes[wn].origin[2] : 0.0f,
                       wlast,
                       (b->enemy && b->enemy->client) ? b->enemy->client->pers.netname : "-",
                       b->enemy ? b->enemy_lost_time : 0.0f,
                       (b->escape_until > level.time) ? (b->escape_until - level.time) : 0.0f,
                       b->stuck_accum, b->stuck_stage);
        }
        return true;
    }

    if (!Q_stricmp(cmd, "jb_personas"))
    {
        int i;
        gi.dprintf("=== Joybots Loaded Demo Personas (%d) ===\n", jb_num_personas);
        for (i = 0; i < jb_num_personas; i++)
        {
            char fmt[32];
            JB_FormatBotName(jb_personas[i].name, fmt, sizeof(fmt));
            gi.dprintf("  %2d. %-14s (slug=%-14s bm=%.2f imp=%.2f dm=%.2f cash=%.2f raid=%.2f slay=%.2f anch=%.2f bank=$%.0f chat=%.1f)\n",
                       i + 1, fmt, jb_personas[i].slug, jb_personas[i].bm_skill, jb_personas[i].bm_impact, jb_personas[i].dm_skill,
                       jb_personas[i].bm_cash_drive, jb_personas[i].bm_raid_drive,
                       jb_personas[i].bm_slay_drive, jb_personas[i].bm_anchor_bias,
                       jb_personas[i].bm_deposit_threshold, jb_personas[i].chat_rate);
        }
        return true;
    }

    if (!Q_stricmp(cmd, "jb_save"))
    {
        JB_NavSaveKnowledge();
        return true;
    }

#ifdef JB_MOD_CRASH
    if (!Q_stricmp(cmd, "jb_crash_radio") && gi.argc() >= 4)
    {
        /* Host test helper: trigger a human-style radio order on team 1 or 2 */
        int tm = jb_parse_team_arg(gi.argv(2));
        const char *ch = gi.argv(3);
        int i, mc = jb_max_clients_clamped();
        edict_t *sender = NULL;
        for (i = 0; i < mc; i++)
        {
            edict_t *e = g_edicts + 1 + i;
            if (JB_ModIsPlayerAlive(e) && e->client->pers.team == tm)
            {
                if (!JB_IsBot(e) || !sender)
                    sender = e;
                if (!JB_IsBot(e))
                    break;
            }
        }
        if (sender)
        {
            int slot = (int)(sender - g_edicts - 1);
            qboolean was_active = (slot >= 0 && slot < MAX_CLIENTS) ? jb_bots[slot].active : false;
            if (slot >= 0 && slot < MAX_CLIENTS)
                jb_bots[slot].active = false;
            JB_CrashOnRadio(sender, ch);
            if (slot >= 0 && slot < MAX_CLIENTS)
                jb_bots[slot].active = was_active;
            gi.dprintf("Joybots Crash: injected radio '%s' for team %d via %s\n", ch, tm, sender->client->pers.netname);
        }
        return true;
    }
#endif

    return false;
}
