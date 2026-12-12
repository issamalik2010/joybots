/*
 * jb_main.c -- Joybots lifecycle, fake-client spawning/eviction, Hambloch-safe
 *              bot naming, host server commands, event hooks, and ClientThink driver.
 */

#include "jb_bot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* Cvars */
cvar_t *jb_enable;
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

jb_bot_t jb_bots[MAX_CLIENTS];

static int jb_generic_seed = 1;
static qboolean jb_inited = false;
static qboolean jb_gg_sent_this_map = false;
static qboolean jb_spawning_bot = false;

extern void PutClientInServer(edict_t *ent);
extern void ClientBegin(edict_t *ent);
extern qboolean ClientConnect(edict_t *ent, char *userinfo);
extern void ClientDisconnect(edict_t *ent);
extern void ClientUserinfoChanged(edict_t *ent, char *userinfo);
extern void ClientThink(edict_t *ent, usercmd_t *ucmd);
extern void playerskin(int playernum, char *s);
extern void InitClientPersistant(gclient_t *client);
extern void InitClientResp(gclient_t *client);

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
    /* Default 7-bit '+' (0x2B): < 0x80 so Kingpin/KPX console.c NEVER routes bot killfeed,
     * deposit, steal, or join notices into the chat area (byte 0 >= 0x80 triggers chat mode!),
     * 0 collisions across all demo names, clean in Hambloch logs, and unspoofable by humans
     * because JB_SanitizeHumanName() strips leading '+' / high-bit bytes from human names. */
    unsigned char pfx = '+';

    if (jb_name_prefix && jb_name_prefix->string && jb_name_prefix->string[0])
    {
        const char *s = jb_name_prefix->string;
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X') && s[2])
        {
            unsigned long v = strtoul(s + 2, NULL, 16);
            unsigned char base = (unsigned char)(v & 0x7F);
            if (base > ' ' && base < 127 && base != '\\' && base != '"' && base != ';' && base != '%')
                pfx = base; /* Always 7-bit (< 0x80) so system lines never leak into chat */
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

    /* Strip any leading high-bit byte (>=128), DEL (0x7F), or matching bot prefix char so humans
     * can NEVER spoof a bot name on the scoreboard or in logs! */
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

    /* MonkeyMod truncates netname at 13 chars on the scoreboard: 1 prefix + up to 12 base chars */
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
    if (!bot_ent || !bot_ent->inuse || !bot_ent->client || !msg || !msg[0])
        return;
    /* Emit standard PRINT_CHAT format matching MonkeyMod Cmd_Say_f */
    gi.bprintf(PRINT_CHAT, ":%s: %s\n", bot_ent->client->pers.netname, msg);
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

/* Pure memory reset for a bot client slot (safe during SpawnEntities / JB_LevelInit
 * after SV_ClearWorld when world area links and configstrings have already been wiped). */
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
    memset(&jb_trails[slot], 0, sizeof(jb_trails[slot]));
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
        /* Never count connecting (<0), disconnected (0), or non-inuse CNCT slots as active humans! */
        if (!e->inuse || !e->client || e->client->pers.connected <= 0)
            continue;
        /* Spectators do NOT count as active playing humans! */
        if (e->client->pers.spectator != PLAYING)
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

/* =========================================================================
 * Lifecycle: InitGame / ShutdownGame / LevelInit / LevelExit
 * ========================================================================= */
void JB_InitGame(void)
{
    jb_enable        = gi.cvar("jb_enable", "1", CVAR_SERVERINFO);
    jb_skill         = gi.cvar("jb_skill", "1.0", CVAR_SERVERINFO);
    jb_autofill      = gi.cvar("jb_autofill", "1", 0);
    jb_min_players   = gi.cvar("jb_min_players", "0", 0);
    jb_max_players   = gi.cvar("jb_max_players", "0", 0);
    jb_name_prefix   = gi.cvar("jb_name_prefix", "+", 0);
    jb_chat          = gi.cvar("jb_chat", "1", 0);
    jb_debug         = gi.cvar("jb_debug", "0", 0);
    jb_save_knowledge = gi.cvar("jb_save_knowledge", "1", 0);
    jb_use_nod_hints = gi.cvar("jb_use_nod_hints", "1", 0);
    jb_pregame_time  = gi.cvar("jb_pregame_time", "5", 0);

    memset(jb_bots, 0, sizeof(jb_bots));
    JB_LoadAllPersonas();
    jb_inited = true;
}

void JB_ShutdownGame(void)
{
    JB_NavLevelShutdown();
    memset(jb_bots, 0, sizeof(jb_bots));
    jb_inited = false;
}

void JB_LevelInit(const char *mapname)
{
    int mc, i;

    if (!jb_inited)
        JB_InitGame();

    /* CRITICAL: In Q2/Kingpin, game.clients[].pers persists across SpawnEntities map
     * changes (gamemap, map vote, admin changemap). Purge every previous bot slot's
     * game.clients[] BEFORE wiping jb_bots[] so old bots NEVER remain half-connected
     * ("CNCT" zombies) that block jb_find_free_slot() or corrupt team counts. Real
     * human slots (not in jb_bots[] and ip != "127.0.0.1:0") remain completely intact. */
    mc = jb_max_clients_clamped();
    for (i = 0; i < mc; i++)
    {
        if (jb_is_bot_client_slot(i))
            jb_purge_bot_slot_memory(i);
    }

    memset(jb_bots, 0, sizeof(jb_bots));
    jb_gg_sent_this_map = false;
    JB_ResetChatTimers();

    JB_NavLevelInit(mapname);
    JB_PopLoadMapConfig(mapname);
}

void JB_LevelExit(void)
{
    int mc, i;

    JB_NavLevelShutdown();

    if (!jb_inited)
        return;

    /* Cleanly tear down all active bots while the outgoing level is still live so
     * no stale entity links, playerskins, chasers, or game.clients[].pers.connected
     * survive into the next map. */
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
    /* Allocate bots from the TOP of maxclients downward so real human slots (0 upward) stay clean */
    for (i = mc - 1; i >= 0; i--)
    {
        edict_t *e = g_edicts + 1 + i;
        if (!e->inuse && !jb_bots[i].active && !game.clients[i].pers.connected)
            return i;
    }
    return -1;
}

static void jb_dedupe_name(char *formatted, size_t cap)
{
    int mc = jb_max_clients_clamped();
    int attempt, i;
    char orig[24];
    strncpy(orig, formatted, sizeof(orig) - 1);
    orig[sizeof(orig) - 1] = '\0';

    for (attempt = 0; attempt < 9; attempt++)
    {
        qboolean clash = false;
        for (i = 0; i < mc; i++)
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
            /* Host asked for a custom bot name not in demo roster -> borrow generic community profile */
            is_generic = true;
            JB_InitGenericProfile(&b->profile, base_name, sizeof(base_name), jb_generic_seed++);
            strncpy(base_name, name_or_generic, sizeof(base_name) - 1);
            base_name[sizeof(base_name) - 1] = '\0';
            strncpy(b->profile.name, base_name, sizeof(b->profile.name) - 1);
        }
    }

    /* Choose balanced team automatically if teamplay is active and no explicit team given */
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
    jb_dedupe_name(formatted, sizeof(formatted));

    skin = JB_GetPersonaSkin(&b->profile, team);

    /* Preserve exact unspoofable high-bit bot name (e.g. 0xAB + base) on the sidecar BEFORE
     * ClientConnect runs, since Q2 Info_SetValueForKey strips bytes >= 127 inside userinfo! */
    strncpy(b->bot_netname, formatted, sizeof(b->bot_netname) - 1);
    b->bot_netname[sizeof(b->bot_netname) - 1] = '\0';

    /* Build valid Kingpin userinfo string */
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

    /* Mark sidecar active BEFORE ClientConnect so safe wrappers protect this slot immediately */
    b->active = true;
    b->is_generic = is_generic;
    b->pinned = pinned;
    b->persona_idx = pidx;
    b->skill_mult = (skill_mult > 0.05f) ? skill_mult : 1.0f;
    b->desired_team = team;
    b->cur_node = -1;
    b->prev_node = -1;
    b->goal_item_idx = -1;
    b->switch_safe_idx = -1;
    b->switch_opener_idx = -1;
    b->strafe_dir = (rand() & 1) ? 1.0f : -1.0f;
    b->spawn_time = level.time;
    b->last_think_time = level.time;
    b->next_chat_time = level.time + 2.0f;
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
    ent->client->team = team;
    ent->client->pers.spectator = PLAYING;
    ent->client->pers.noantilag = true;
    ent->client->showscores = NO_SCOREBOARD;

    /* Run MonkeyMod's real ClientBegin -> PutClientInServer */
    ClientBegin(ent);

    /* Restore fields cleared by G_InitEdict / ClientBegin & ensure unspoofable netname */
    ent->jb_is_bot = true;
    ent->inuse = true;
    strcpy(ent->client->pers.netname, b->bot_netname);
    ent->client->pers.team = team;
    ent->client->team = team;
    ent->client->pers.spectator = PLAYING;
    ent->client->showscores = NO_SCOREBOARD;

    if (ent->solid == SOLID_NOT && (level.modeset == PUBLIC || level.modeset == MATCH))
    {
        PutClientInServer(ent);
        ent->jb_is_bot = true;
        strcpy(ent->client->pers.netname, b->bot_netname);
        ent->client->pers.team = team;
        ent->client->team = team;
        ent->client->pers.spectator = PLAYING;
        ent->client->showscores = NO_SCOREBOARD;
    }

    /* Broadcast exact player skin & unspoofable name configstring */
    playerskin(slot, va("%s\\%s 0000", b->bot_netname, skin));

    VectorCopy(ent->s.angles, b->cur_angles);
    VectorCopy(ent->s.angles, b->ideal_angles);
    VectorCopy(ent->s.origin, b->stuck_ref_pos);
    VectorCopy(ent->s.origin, b->last_frame_pos);
    b->stuck_ref_time = level.time;

    JB_BrainUpdateBagmanRole(ent, b);
    JB_QueueTaunt(ent, JB_T_JOIN, 0.85f);

    gi.dprintf("Joybots: spawned %s (%s, team=%d, skill=%.2f, role=%d)\n",
               ent->client->pers.netname,
               is_generic ? "generic" : b->profile.slug,
               team, b->profile.skill * b->skill_mult * (jb_skill ? jb_skill->value : 1.0f),
               b->bm_role);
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
        /* Keep jb_bots[slot].active true across ClientDisconnect so MonkeyMod skips
         * human rejoin history and JB_OnHumanDisconnect(). */
        ClientDisconnect(ent);
        playerskin(slot, "");
    }
    else if (ent)
    {
        /* Silent teardown (used on level exit): stop chasers, unlink entity, clear skin */
        if (ent->inuse)
        {
            for (i = 1; i <= mc; i++)
            {
                if (!g_edicts[i].inuse || !g_edicts[i].client)
                    continue;
                if (g_edicts[i].client->chase_target == ent)
                    ChaseStop(&g_edicts[i]);
            }
            gi.unlinkentity(ent);
        }
        playerskin(slot, "");
    }

    if (ent && ent->inuse)
        gi.unlinkentity(ent);

    /* Always zero game.clients[slot] completely so pers.connected, pers.team, netname,
     * and client->team NEVER survive as CNCT zombies or stale team counts. */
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

    /* Pass 1: Exact netname match first so unique names never hit a wrong prefix-stripped match */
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

    /* Pass 2: Match by stripped display name or persona slug */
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
            if (e->solid != SOLID_NOT)
                DropCash(e);
            e->client->pers.team = team;
            e->client->team = team;
            Info_SetValueForKey(e->client->pers.userinfo, "skin", (char *)skin);
            if (level.modeset == PUBLIC || level.modeset == MATCH)
            {
                PutClientInServer(e);
                e->jb_is_bot = true;
                strcpy(e->client->pers.netname, b->bot_netname);
                e->client->pers.team = team;
                e->client->team = team;
                e->client->pers.spectator = PLAYING;
                e->client->showscores = NO_SCOREBOARD;

                /* Reset stale combat, path, interaction, and position trackers after base teleport */
                b->enemy = NULL;
                b->path_len = 0;
                b->path_idx = 0;
                b->air_jumping = false;
                b->goal_start_time = 0.0f;
                b->goal_lock_until = 0.0f;
                b->next_goal_time = 0.0f;
                b->kill_linger_until = 0.0f;
                b->activate_target = NULL;
                b->activate_until = 0.0f;
                b->switch_safe_idx = -1;
                b->switch_opener_idx = -1;
                b->switch_hold_until = 0.0f;
                b->denial_target = NULL;
                b->denial_until = 0.0f;
                b->push_pad_time = 0.0f;
                VectorCopy(e->s.angles, b->cur_angles);
                VectorCopy(e->s.angles, b->ideal_angles);
                VectorCopy(e->s.origin, b->stuck_ref_pos);
                VectorCopy(e->s.origin, b->last_frame_pos);
                b->stuck_ref_time = level.time;
                jb_trails[i].last_node = -1;
            }
            playerskin(i, va("%s\\%s 0000", b->bot_netname, skin));
            JB_BrainUpdateBagmanRole(e, b);
            gi.bprintf(PRINT_HIGH, "%s joined %s\n", e->client->pers.netname, team_names[team]);
            return true;
        }
    }
    return false;
}

/* Called at the very start of ClientConnect when a real human connects */
void JB_OnHumanConnect(edict_t *ent)
{
    int slot;
    if (!ent || !g_edicts)
        return;
    slot = (int)(ent - g_edicts - 1);
    if (slot >= 0 && slot < jb_max_clients_clamped() && jb_is_bot_client_slot(slot))
    {
        /* Human took a slot occupied by a bot (or orphaned bot slot) -> cleanly evict first! */
        jb_disconnect_bot_slot(slot);
    }
}

void JB_OnHumanDisconnect(edict_t *ent)
{
    int slot;
    if (!ent || !g_edicts)
        return;
    slot = (int)(ent - g_edicts - 1);
    if (slot >= 0 && slot < MAX_CLIENTS)
        jb_trails[slot].last_node = -1;
}

/* =========================================================================
 * Combat & Bagman Event Hooks (Instant Perception + Authentic Taunts)
 * ========================================================================= */
void JB_OnPlayerDamage(edict_t *targ, edict_t *attacker, vec3_t dir, int damage)
{
    jb_bot_t *b = JB_GetBot(targ);
    if (!b || !attacker || attacker == targ || !attacker->client)
        return;
    if (teamplay && teamplay->value && targ->client && targ->client->pers.team == attacker->client->pers.team)
        return;
    b->last_hurt_time = level.time;
    b->last_attacker = attacker;
    VectorCopy(attacker->s.origin, b->threat_pos);
    b->threat_time = level.time;
    b->kill_linger_until = 0.0f; /* Fresh threat immediately overrides post-kill confirmation */
    if (dir)
        VectorCopy(dir, b->last_hurt_dir);
    /* Force rapid goal re-eval if hurt hard while holding cash or dropping low HP */
    if (damage >= 20 || targ->health < (int)b->profile.retreat_hp)
        b->next_goal_time = 0.0f;
}

void JB_OnPlayerKilled(edict_t *targ, edict_t *attacker, int mod)
{
    jb_bot_t *bt = JB_GetBot(targ);
    jb_bot_t *ba = JB_GetBot(attacker);
    int att_slot = (attacker && g_edicts) ? (int)(attacker - g_edicts - 1) : -1;
    int targ_slot = (targ && g_edicts) ? (int)(targ - g_edicts - 1) : -1;
    (void)mod;

    if (targ_slot >= 0 && targ_slot < MAX_CLIENTS)
    {
        jb_trails[targ_slot].last_node = -1;
        jb_trails[targ_slot].in_air_arc = false;
        jb_trails[targ_slot].air_was_jump = false;
        jb_trails[targ_slot].num_air_samples = 0;
        jb_trails[targ_slot].was_on_ground = false;
    }

    if (bt)
    {
        bt->enemy = NULL;
        bt->path_len = 0;
        bt->air_jumping = false;
        bt->goal_start_time = 0.0f;
        bt->goal_lock_until = 0.0f;
        bt->next_goal_time = 0.0f;
        bt->kill_linger_until = 0.0f;
        bt->activate_target = NULL;
        bt->activate_until = 0.0f;
        bt->switch_safe_idx = -1;
        bt->switch_opener_idx = -1;
        bt->switch_hold_until = 0.0f;
        bt->denial_target = NULL;
        bt->denial_until = 0.0f;
        bt->push_pad_time = 0.0f;

        if (attacker && attacker != targ && att_slot >= 0 && att_slot < MAX_CLIENTS)
        {
            if (bt->killed_by_count[att_slot] < 250)
                bt->killed_by_count[att_slot]++;
            /* Trigger targeted rival death line (e.g. Titan "fuck you joy") ONLY when killed
             * multiple times by that specific opponent! */
            if (bt->killed_by_count[att_slot] >= 2)
                JB_QueueRivalTaunt(targ, attacker, false, 1.35f);
        }
        if (!bt->pending_chat_msg[0])
            JB_QueueTaunt(targ, JB_T_DEATH, 0.80f);
    }

    if (ba && attacker != targ)
    {
        if (targ)
        {
            /* Brief human post-kill verification linger (~0.26-0.52s, shorter for faster/higher-skill personas) */
            float sk = ba->profile.skill * ba->skill_mult * (jb_skill ? jb_skill->value : 1.0f);
            float linger = 0.46f - (sk - 0.7f) * 0.16f + (1.0f - ba->profile.aggression) * 0.08f;
            if (linger < 0.24f) linger = 0.24f;
            if (linger > 0.56f) linger = 0.56f;
            VectorCopy(targ->s.origin, ba->kill_linger_pos);
            ba->kill_linger_pos[2] += 6.0f;
            ba->kill_linger_until = level.time + linger;
        }
        if (targ_slot >= 0 && targ_slot < MAX_CLIENTS)
            ba->killed_by_count[targ_slot] = 0;

        if (level.time - ba->last_kill_time <= 6.0f)
            ba->recent_kills++;
        else
            ba->recent_kills = 1;
        ba->last_kill_time = level.time;

        JB_QueueRivalTaunt(attacker, targ, true, 1.0f);
        if (!ba->pending_chat_msg[0])
        {
            if (ba->recent_kills >= 2)
                JB_QueueTaunt(attacker, JB_T_MULTIKILL, 1.15f);
            else
                JB_QueueTaunt(attacker, JB_T_KILL, 0.70f);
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
        b->next_goal_time = 0.0f; /* Immediately pick next objective */
    }
    if (!item_ent)
        return;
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
            VectorCopy(thief->s.origin, jb_nav.safe_raid_pos[victim_team]);

        /* Alert victim team bots immediately! */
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
                    ob = &jb_bots[i];
                    ob->next_goal_time = 0.0f;
                    if (thief)
                    {
                        VectorCopy(thief->s.origin, ob->threat_pos);
                        ob->threat_time = level.time;
                    }
                    JB_QueueTaunt(e, JB_T_RAIDED, 0.55f);
                }
            }
        }
    }
    if (JB_IsBot(thief))
    {
        jb_bot_t *bt = JB_GetBot(thief);
        if (bt) bt->next_goal_time = 0.0f; /* Immediately switch to banking extraction! */
        JB_QueueTaunt(thief, JB_T_STEAL, 1.15f);
    }
}

void JB_OnSafeDeposit(edict_t *player, int team, int amount)
{
    (void)team;
    if (JB_IsBot(player))
    {
        jb_bot_t *bp = JB_GetBot(player);
        if (bp) bp->next_goal_time = 0.0f;
        if (amount >= 80)
            JB_QueueTaunt(player, JB_T_DEPOSIT, 0.90f);
    }
}

void JB_OnGunSound(edict_t *shooter, vec3_t pos)
{
    int i, mc;
    if (!shooter || !shooter->client)
        return;
    mc = jb_max_clients_clamped();
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        jb_bot_t *b;
        float d;
        if (!jb_bots[i].active || !e->inuse || e->deadflag || e == shooter)
            continue;
        if (teamplay && teamplay->value && e->client && e->client->pers.team == shooter->client->pers.team)
            continue;
        b = &jb_bots[i];
        if (b->enemy)
            continue;
        d = VectorDistance(e->s.origin, pos);
        if (d < 900.0f)
        {
            VectorCopy(pos, b->threat_pos);
            b->threat_time = level.time;
            if (d < 720.0f && random() < b->profile.dm_third_party * 0.35f)
            {
                VectorCopy(pos, b->enemy_last_pos);
                b->enemy_seen_time = level.time - 2.0f;
            }
        }
    }
}

/* =========================================================================
 * Main Per-Server-Frame Driver (Called Inside G_RunFrame)
 * ========================================================================= */
void JB_RunFrame(void)
{
    int mc, i;

    if (!jb_inited || !jb_enable || jb_enable->value <= 0)
        return;

    mc = jb_max_clients_clamped();

    /* 1. Record human players' movement trails too (ReaperBot learns human shortcuts!) */
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (!jb_bots[i].active && e->inuse && e->client && !e->deadflag && e->client->pers.spectator == PLAYING)
            JB_NavRecordActor(e);
    }

    /* 2. Dynamic per-map population backfill */
    JB_PopThink();

    /* 3. End-of-match GG chorus (just like real Kingpin lobbies!) */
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

    /* 4. Periodic safe persistence of learned map knowledge (every 90s if dirty) */
    if (jb_nav.loaded && jb_nav.dirty && (level.time - jb_nav.last_save_time) > 90.0f)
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
        ucmd.impulse = 0; /* Never trigger MonkeyMod anti-cheat impulse kick! */

        if (level.intermissiontime)
        {
            JB_PumpChat(ent, b);
            continue;
        }

        if (level.modeset != PUBLIC && level.modeset != MATCH)
        {
            /* Wait cleanly during pregame/matchsetup */
            ClientThink(ent, &ucmd);
            continue;
        }

        /* Ensure bot actually enters the world once PUBLIC/MATCH starts */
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
            ent->client->team = ent->client->pers.team;
            ent->client->showscores = NO_SCOREBOARD;
            b->goal_start_time = 0.0f;
            b->goal_lock_until = 0.0f;
            b->next_goal_time = 0.0f;
            b->activate_target = NULL;
            b->activate_until = 0.0f;
            b->switch_safe_idx = -1;
            b->switch_opener_idx = -1;
            b->switch_hold_until = 0.0f;
            b->denial_target = NULL;
            b->denial_until = 0.0f;
            b->push_pad_time = 0.0f;
            VectorCopy(ent->s.angles, b->cur_angles);
            VectorCopy(ent->s.angles, b->ideal_angles);
            VectorCopy(ent->s.origin, b->stuck_ref_pos);
            VectorCopy(ent->s.origin, b->last_frame_pos);
            b->stuck_ref_time = level.time;
            continue;
        }

        if (ent->deadflag)
        {
            /* Auto-respawn smoothly ~2.3s after death (gives spectators time to watch 3rd-person ragdoll!) */
            if (level.time >= ent->client->respawn_time + 1.3f)
                ucmd.buttons = BUTTON_ATTACK;
            JB_PumpChat(ent, b);
        }
        else
        {
            float moved = VectorDistance(ent->s.origin, b->last_frame_pos);
            if (moved < 250.0f)
                b->total_dist_moved += moved;
            VectorCopy(ent->s.origin, b->last_frame_pos);

            JB_BrainThink(ent, b, dt, &ucmd);
        }

        /* Convert smooth world viewangles into exact usercmd delta-compensated short angles */
        for (k = 0; k < 3; k++)
        {
            float delta = SHORT2ANGLE(ent->client->ps.pmove.delta_angles[k]);
            ucmd.angles[k] = (short)ANGLE2SHORT(b->cur_angles[k] - delta);
        }

        ClientThink(ent, &ucmd);

        /* Keep live bot view synced after respawn/teleport */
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

    if (!Q_stricmp(cmd, "jb_status") || !Q_stricmp(cmd, "jb_list"))
    {
        JB_PopPrintStatus();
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
            gi.dprintf("  %2d. %-14s (slug=%-14s skill=%.2f hmg=%.2f bank=$%.0f chat=%.1f)\n",
                       i + 1, fmt, jb_personas[i].slug, jb_personas[i].skill,
                       jb_personas[i].hmg_priority, jb_personas[i].bm_deposit_threshold,
                       jb_personas[i].chat_rate);
        }
        return true;
    }

    if (!Q_stricmp(cmd, "jb_save"))
    {
        JB_NavSaveKnowledge();
        return true;
    }

    return false;
}
