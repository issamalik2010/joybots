/*
 * jb_population.c -- Per-level player count configs, automatic map-size
 *                    recommended player count fallback, skill-balanced team
 *                    selection, 3-tier doppelganger avoidance, human-only
 *                    bot voting, empty-server auto-restore, and dynamic backfill.
 */

#include "jb_bot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

jb_map_cfg_t jb_map_cfg;

static float jb_pop_next_check = 0.0f;
static int   jb_pop_roster_cursor = 0;

/* Bot autofill mode & captured server defaults (restored when last human leaves) */
static int      jb_bot_mode = JB_MODE_AUTOFILL;
static qboolean jb_defaults_captured = false;
static qboolean jb_vote_modified_settings = false;
static char     jb_def_enable[16] = "1";
static char     jb_def_autofill[16] = "1";
static char     jb_def_skill[16] = "1.0";
static char     jb_def_chat[16] = "1";
static char     jb_def_min_players[16] = "0";
static char     jb_def_max_players[16] = "0";
static int      jb_def_bot_mode = JB_MODE_AUTOFILL;

/* Pending human-only bot vote state (VOTE_ON_BOTS) */
enum {
    JB_VT_NONE = 0,
    JB_VT_BOTS,
    JB_VT_NOBOTS,
    JB_VT_LEVELBOTS,
    JB_VT_SKILL,
    JB_VT_CHAT,
    JB_VT_MOREBOTS,
    JB_VT_LESSBOTS,
    JB_VT_BOTCOUNT,
    JB_VT_ADDBOT
};

static int   jb_pending_vote_type = JB_VT_NONE;
static float jb_pending_vote_fval = 0.0f;
static int   jb_pending_vote_ival = 0;
static char  jb_pending_vote_desc[96];

static void jb_pop_trim(char *s)
{
    int len;
    char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    len = (int)strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n'))
        s[--len] = '\0';
}

static int jb_parse_team_token(const char *tok)
{
    if (!tok || !tok[0]) return 0;
    if (!Q_stricmp(tok, "1") || !Q_stricmp(tok, "d") || !Q_stricmp(tok, "dragon") || !Q_stricmp(tok, "dragons") ||
        !Q_stricmp(tok, "c") || !Q_stricmp(tok, "cs") || !Q_stricmp(tok, "crash"))
        return 1;
    if (!Q_stricmp(tok, "2") || !Q_stricmp(tok, "n") || !Q_stricmp(tok, "nikki") || !Q_stricmp(tok, "nikkis") ||
        !Q_stricmp(tok, "m") || !Q_stricmp(tok, "cm") || !Q_stricmp(tok, "mafia") || !Q_stricmp(tok, "gang"))
        return 2;
    return 0;
}

static qboolean jb_load_map_cfg_file(const char *path)
{
    FILE *f;
    char line[256];

    f = fopen(path, "r");
    if (!f)
        return false;

    while (fgets(line, sizeof(line), f))
    {
        char key[64], val[64], val2[64];
        int n;
        jb_pop_trim(line);
        if (!line[0] || line[0] == '#' || (line[0] == '/' && line[1] == '/'))
            continue;

        key[0] = val[0] = val2[0] = '\0';
        n = sscanf(line, "%63s %63s %63s", key, val, val2);
        if (n < 2)
            continue;

        if (!Q_stricmp(key, "target_players") || !Q_stricmp(key, "dm_players"))
            jb_map_cfg.target_players = !Q_stricmp(val, "auto") ? 0 : atoi(val);
        else if (!Q_stricmp(key, "target_per_team") || !Q_stricmp(key, "team_players"))
            jb_map_cfg.target_per_team = !Q_stricmp(val, "auto") ? 0 : atoi(val);
        else if (!Q_stricmp(key, "target_dragons"))
            jb_map_cfg.target_dragons = atoi(val);
        else if (!Q_stricmp(key, "target_nikki"))
            jb_map_cfg.target_nikki = atoi(val);
        else if (!Q_stricmp(key, "skill"))
            jb_map_cfg.skill_override = (float)atof(val);
        else if ((!Q_stricmp(key, "bot") || !Q_stricmp(key, "pinned_bot")) &&
                 jb_map_cfg.num_pinned < JB_MAX_MAP_PINNED)
        {
            strncpy(jb_map_cfg.pinned_names[jb_map_cfg.num_pinned], val, 31);
            jb_map_cfg.pinned_names[jb_map_cfg.num_pinned][31] = '\0';
            jb_map_cfg.pinned_teams[jb_map_cfg.num_pinned] = (n >= 3) ? jb_parse_team_token(val2) : 0;
            jb_map_cfg.num_pinned++;
        }
    }

    fclose(f);
    return true;
}

void JB_PopLoadMapConfig(const char *mapname)
{
    cvar_t *gd = gi.cvar("game", "", 0);
    const char *gamedir = (gd && gd->string && gd->string[0]) ? gd->string : "joybots";
    char path[MAX_QPATH];

    memset(&jb_map_cfg, 0, sizeof(jb_map_cfg));
    jb_map_cfg.skill_override = -1.0f;
    jb_pop_next_check = level.time + 2.0f;

    Com_sprintf(path, sizeof(path), "%s/maps/_default.cfg", gamedir);
    jb_load_map_cfg_file(path);

    if (mapname && mapname[0])
    {
        Com_sprintf(path, sizeof(path), "%s/maps/%s.cfg", gamedir, mapname);
        if (jb_load_map_cfg_file(path))
            jb_map_cfg.has_file_cfg = true;
    }

    gi.dprintf("Joybots: map '%s' sizing -> spawns=%d spread=%.0fu | auto_dm=%d auto_per_team=%d | cfg_file=%s\n",
               mapname ? mapname : "",
               jb_nav.spawn_count,
               jb_nav.avg_spawn_spread,
               jb_nav.recommended_dm,
               jb_nav.recommended_per_team,
               jb_map_cfg.has_file_cfg ? "yes" : "auto");
}

static int jb_pop_max_clients(void)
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

/* =========================================================================
 * Server Defaults Capture / Restore & KPX Bot-Mode Sync
 * ========================================================================= */
int JB_PopGetBotMode(void)
{
    return jb_bot_mode;
}

static int jb_bot_mode_to_kpx_wire(int mode)
{
    /* KPX cl_vote.c contract: 0 = enabled/autofill, 1 = off/nobots, 2 = levelbots */
    if (mode == JB_MODE_OFF) return 1;
    if (mode == JB_MODE_LEVEL) return 2;
    return 0;
}

static qboolean jb_pop_is_kpx_client(const edict_t *ent)
{
    const char *ver;
    if (!ent || !ent->inuse || !ent->client || JB_IsBot(ent))
        return false;
#ifdef JB_MOD_CRASH
    if (ent->client->pers.kpx_client)
        return true;
#endif
    ver = Info_ValueForKey(ent->client->pers.userinfo, "ver");
    if (ver && (strstr(ver, "kpx") || strstr(ver, "KPX")))
        return true;
    return false;
}

static int jb_parse_bot_mode_str(const char *s)
{
    if (!s || !s[0])
        return JB_MODE_AUTOFILL;
    if (!Q_stricmp(s, "off") || !Q_stricmp(s, "none") || !Q_stricmp(s, "0"))
        return JB_MODE_OFF;
    if (!Q_stricmp(s, "level") || !Q_stricmp(s, "levelbots") || !Q_stricmp(s, "2"))
        return JB_MODE_LEVEL;
    return JB_MODE_AUTOFILL;
}

static const char *jb_bot_mode_to_str(int mode)
{
    if (mode == JB_MODE_OFF) return "off";
    if (mode == JB_MODE_LEVEL) return "level";
    return "autofill";
}

void JB_PopSyncBotState(edict_t *ent)
{
    float sk = (jb_skill && jb_skill->value > 0.0f) ? jb_skill->value : 1.0f;
    int chat_on = (jb_chat && jb_chat->value <= 0.0f) ? 0 : 1;

    if (!jb_pop_is_kpx_client(ent))
        return;
    gi.WriteByte(svc_stufftext);
    gi.WriteString(va("\x7fp vbots %d %.2f %d\n", jb_bot_mode_to_kpx_wire(jb_bot_mode), sk, chat_on));
    gi.unicast(ent, true);
}

void JB_PopSyncBotStateAll(void)
{
    int i, mc = jb_pop_max_clients();
    if (!g_edicts)
        return;
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (e->inuse && !JB_IsBot(e) && e->client && e->client->pers.connected > 0)
            JB_PopSyncBotState(e);
    }
}

static void jb_pop_sanitize_token(const char *src, char *dst, size_t cap)
{
    size_t o = 0;
    if (!dst || cap == 0)
        return;
    if (!src)
    {
        dst[0] = '\0';
        return;
    }
    while (*src && o + 1 < cap)
    {
        unsigned char c = (unsigned char)*src++;
        if (c < 32 || c >= 127 || c == '|' || c == '\t' || c == ';' || c == '"')
            continue;
        dst[o++] = (char)c;
    }
    dst[o] = '\0';
}

void JB_PopSendBotList(edict_t *ent)
{
    int i;
    char batch[460];
    size_t blen = 0;
    qboolean is_bm = JB_MOD_IS_BAGMAN();

    if (!ent || !ent->inuse || !ent->client || JB_IsBot(ent))
        return;

    gi.WriteByte(svc_stufftext);
    gi.WriteString("\x7fp vbl0\n");
    gi.unicast(ent, true);

    batch[0] = '\0';
    for (i = 0; i < jb_num_personas; i++)
    {
        char slug[32], disp[32], info[48], entry[128];
        float sk = JB_GetPersonaModeSkill(&jb_personas[i], is_bm);
        size_t elen;

        if (!jb_personas[i].loaded || jb_personas[i].is_generic)
            continue;
        jb_pop_sanitize_token(jb_personas[i].slug[0] ? jb_personas[i].slug : jb_personas[i].name, slug, sizeof(slug));
        jb_pop_sanitize_token(jb_personas[i].name, disp, sizeof(disp));
        if (!slug[0] || !disp[0])
            continue;

        if (!jb_personas[i].auto_spawn)
            Com_sprintf(info, sizeof(info), "Skill %.2f (Manual)", sk);
        else
            Com_sprintf(info, sizeof(info), "Skill %.2f", sk);

        Com_sprintf(entry, sizeof(entry), "%s\t%s\t%s", slug, disp, info);
        elen = strlen(entry);

        if (blen > 0 && blen + 1 + elen >= 400)
        {
            gi.WriteByte(svc_stufftext);
            gi.WriteString(va("\x7fp vblb %s\n", batch));
            gi.unicast(ent, true);
            batch[0] = '\0';
            blen = 0;
        }
        if (blen > 0)
            batch[blen++] = '|';
        memcpy(batch + blen, entry, elen);
        blen += elen;
        batch[blen] = '\0';
    }

    if (blen > 0)
    {
        gi.WriteByte(svc_stufftext);
        gi.WriteString(va("\x7fp vblb %s\n", batch));
        gi.unicast(ent, true);
    }

    gi.WriteByte(svc_stufftext);
    gi.WriteString("\x7fp vbl1\n");
    gi.unicast(ent, true);
}

void JB_PopCaptureServerDefaults(void)
{
    if (jb_defaults_captured)
        return;
    jb_defaults_captured = true;
    if (jb_enable && jb_enable->string)
        { strncpy(jb_def_enable, jb_enable->string, sizeof(jb_def_enable) - 1); jb_def_enable[sizeof(jb_def_enable) - 1] = '\0'; }
    if (jb_autofill && jb_autofill->string)
        { strncpy(jb_def_autofill, jb_autofill->string, sizeof(jb_def_autofill) - 1); jb_def_autofill[sizeof(jb_def_autofill) - 1] = '\0'; }
    if (jb_skill && jb_skill->string)
        { strncpy(jb_def_skill, jb_skill->string, sizeof(jb_def_skill) - 1); jb_def_skill[sizeof(jb_def_skill) - 1] = '\0'; }
    if (jb_chat && jb_chat->string)
        { strncpy(jb_def_chat, jb_chat->string, sizeof(jb_def_chat) - 1); jb_def_chat[sizeof(jb_def_chat) - 1] = '\0'; }
    if (jb_min_players && jb_min_players->string)
        { strncpy(jb_def_min_players, jb_min_players->string, sizeof(jb_def_min_players) - 1); jb_def_min_players[sizeof(jb_def_min_players) - 1] = '\0'; }
    if (jb_max_players && jb_max_players->string)
        { strncpy(jb_def_max_players, jb_max_players->string, sizeof(jb_def_max_players) - 1); jb_def_max_players[sizeof(jb_def_max_players) - 1] = '\0'; }

    if (jb_enable && jb_enable->value <= 0)
        jb_bot_mode = JB_MODE_OFF;
    else if (jb_bot_mode_cv && jb_bot_mode_cv->string && jb_bot_mode_cv->string[0])
        jb_bot_mode = jb_parse_bot_mode_str(jb_bot_mode_cv->string);
    else
        jb_bot_mode = JB_MODE_AUTOFILL;
    jb_def_bot_mode = jb_bot_mode;
}

void JB_PopRestoreServerDefaults(void)
{
    if (!jb_defaults_captured || !jb_vote_modified_settings)
        return;
    jb_vote_modified_settings = false;
    jb_bot_mode = jb_def_bot_mode;
    gi.cvar_set("jb_bot_mode", (char *)jb_bot_mode_to_str(jb_bot_mode));
    gi.cvar_set("jb_enable", jb_def_enable);
    gi.cvar_set("jb_autofill", jb_def_autofill);
    gi.cvar_set("jb_skill", jb_def_skill);
    gi.cvar_set("jb_chat", jb_def_chat);
    gi.cvar_set("jb_min_players", jb_def_min_players);
    gi.cvar_set("jb_max_players", jb_def_max_players);
    jb_pop_next_check = level.time + 0.5f;
    gi.bprintf(PRINT_HIGH, "Joybots: all human players left; restoring default bot mode\n");
    JB_PopSyncBotStateAll();
}

static int jb_pop_count_nonplaying_humans(void)
{
    int mc = jb_pop_max_clients();
    int i, cnt = 0;
    if (!g_edicts || !game.clients)
        return 0;
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (jb_bots[i].active || e->jb_is_bot)
            continue;
        if (!game.clients[i].pers.connected)
            continue;
        if (!e->inuse || !JB_ModIsPlayerActiveOnTeam(e) ||
            (teamplay && teamplay->value && game.clients[i].pers.team != 1 && game.clients[i].pers.team != 2))
            cnt++;
    }
    return cnt;
}

static int jb_pop_max_cap(void)
{
    int mc = jb_pop_max_clients();
    int nonplay = jb_pop_count_nonplaying_humans();
    int active_h = JB_CountActiveHumans(0);
    int max_cap = mc - nonplay;
    int cvar_max = jb_max_players ? (int)jb_max_players->value : 0;

    if (max_cap < 0)
        max_cap = 0;
    if (cvar_max > 0 && cvar_max < max_cap)
        max_cap = cvar_max;
    if (dedicated && dedicated->value && active_h == 0 && nonplay == 0 &&
        max_cap > 2 && max_cap == mc)
        max_cap -= 1;
    return max_cap;
}

static int jb_pop_count_free_slots(void)
{
    int mc = jb_pop_max_clients();
    int i, free_cnt = 0;
    if (!g_edicts || !game.clients)
        return 0;
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (!e->inuse && !jb_bots[i].active && !game.clients[i].pers.connected)
            free_cnt++;
    }
    return free_cnt;
}

static void jb_get_effective_targets(int *out_dm_total, int *out_t1, int *out_t2)
{
    int max_cap = jb_pop_max_cap();
    int cvar_min = jb_min_players ? (int)jb_min_players->value : 0;

    if (teamplay && teamplay->value)
    {
        int per = jb_map_cfg.target_per_team > 0 ? jb_map_cfg.target_per_team : jb_nav.recommended_per_team;
        if (per < 1)
            per = 1;

        if (jb_map_cfg.target_dragons > 0 || jb_map_cfg.target_nikki > 0)
        {
            int raw1 = jb_map_cfg.target_dragons > 0 ? jb_map_cfg.target_dragons : per;
            int raw2 = jb_map_cfg.target_nikki > 0 ? jb_map_cfg.target_nikki : per;
            per = (raw1 + raw2 + 1) / 2;
            if (per < 1)
                per = 1;
        }

        if (cvar_min > 0 && (per * 2) < cvar_min)
            per = (cvar_min + 1) / 2;

        while ((per * 2) > max_cap && per > 1)
            per--;

        if (max_cap < 2)
            per = 0;

        *out_dm_total = per * 2;
        *out_t1 = per;
        *out_t2 = per;
    }
    else
    {
        int dm = jb_map_cfg.target_players > 0 ? jb_map_cfg.target_players : jb_nav.recommended_dm;
        if (cvar_min > 0 && dm < cvar_min) dm = cvar_min;
        if (dm > max_cap) dm = max_cap;
        if (dm < 2 && max_cap >= 2) dm = 2;
        else if (dm < 0) dm = 0;
        *out_dm_total = dm;
        *out_t1 = 0;
        *out_t2 = 0;
    }
}

/* =========================================================================
 * 3-Tier Doppelganger Avoidance + Skill-Balanced Team Selection
 * ========================================================================= */
static qboolean jb_persona_already_in_game(int persona_idx)
{
    int i, mc = jb_pop_max_clients();
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        jb_bot_t *b;
        if (!e->inuse || !e->jb_is_bot)
            continue;
        b = JB_GetBot(e);
        if (b && b->active && b->persona_idx == persona_idx)
            return true;
    }
    return false;
}

/* Returns:
 *   0 = no connected human matches persona_idx (Tier 1: preferred)
 *   1 = matching human is connected as spectator only (Tier 2: blocked when allow_dop==0)
 *   2 = matching human is actively playing (Tier 3: blocked when allow_dop==0) */
static int jb_persona_human_tier(int persona_idx)
{
    int i, mc = jb_pop_max_clients();
    int worst_tier = 0;
    if (persona_idx < 0 || persona_idx >= jb_num_personas)
        return 0;

    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        int match_p;
        qboolean direct_name_match;
        if (!e->inuse || e->jb_is_bot || jb_bots[i].active || !e->client || e->client->pers.connected <= 0)
            continue;
        match_p = JB_FindPersonaByName(e->client->pers.netname);
        direct_name_match = (Q_stricmp(e->client->pers.netname, jb_personas[persona_idx].name) == 0);
        if (match_p == persona_idx || direct_name_match)
        {
            int tier = JB_ModIsPlayerActiveOnTeam(e) ? 2 : 1;
            if (tier > worst_tier)
                worst_tier = tier;
        }
    }
    if (worst_tier == 0 && JB_NameMatchesConnectedHuman(jb_personas[persona_idx].name))
        worst_tier = 1;
    return worst_tier;
}

static float jb_team_skill_sum(int team, int *out_count)
{
    int i, mc = jb_pop_max_clients(), cnt = 0;
    float sum = 0.0f;
    qboolean is_bm = JB_MOD_IS_BAGMAN();

    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (!JB_ModIsPlayerActiveOnTeam(e))
            continue;
        if (e->client->pers.team != team)
            continue;
        cnt++;
        if (jb_bots[i].active)
        {
            sum += JB_GetPersonaBalanceSkill(&jb_bots[i].profile, is_bm);
        }
        else
        {
            int pidx = JB_FindPersonaByName(e->client->pers.netname);
            if (pidx >= 0)
                sum += JB_GetPersonaBalanceSkill(&jb_personas[pidx], is_bm);
            else
            {
                /* Unknown human: estimate smoothly around community mean 1.05 from live impact */
                float mins = (level.time > 30.0f) ? (level.time / 60.0f) : 0.5f;
                float fpm = (float)e->client->resp.score / mins;
                float est = 0.90f + fpm * 0.14f;
#ifndef JB_MOD_CRASH
                if (is_bm)
                {
                    float cash10 = (float)(e->client->resp.deposited + e->client->resp.stole) * (10.0f / mins);
                    float bm_est = 0.85f + (cash10 / 2200.0f);
                    est = 0.45f * est + 0.55f * bm_est;
                }
#endif
                if (est < 0.75f) est = 0.75f;
                if (est > 1.45f) est = 1.45f;
                sum += est;
            }
        }
    }
    if (out_count) *out_count = cnt;
    return sum;
}

static const char *jb_pick_next_bot_name(int desired_team, qboolean *out_pinned)
{
    int i;
    qboolean allow_dop = (jb_allow_doppelganger && jb_allow_doppelganger->value > 0);
    qboolean is_bm = JB_MOD_IS_BAGMAN();
    *out_pinned = false;

    /* 1. Honor any map-pinned named bots not yet spawned (NEVER collide with any connected human!) */
    for (i = 0; i < jb_map_cfg.num_pinned; i++)
    {
        int pidx;
        if (desired_team != 0 && jb_map_cfg.pinned_teams[i] != 0 &&
            jb_map_cfg.pinned_teams[i] != desired_team)
            continue;
        pidx = JB_FindPersonaByName(jb_map_cfg.pinned_names[i]);
        if (pidx >= 0 && !jb_persona_already_in_game(pidx))
        {
            if (!allow_dop && (jb_persona_human_tier(pidx) >= 1 || JB_NameMatchesConnectedHuman(jb_personas[pidx].name)))
                continue;
            *out_pinned = true;
            return jb_personas[pidx].name;
        }
    }

    /* 2. Draw from demo-mined named personas with strict human-name avoidance & skill-balanced selection */
    if (jb_num_personas > 0)
    {
        int max_tier, max_tier_limit = allow_dop ? 2 : 0;
        int my_cnt = 0, opp_cnt = 0;
        float my_sum = 0.0f, opp_sum = 0.0f, ideal_skill = 1.05f;
        qboolean balance_skill = false;

        if (teamplay && teamplay->value && (desired_team == 1 || desired_team == 2))
        {
            int opp_team = (desired_team == 1) ? 2 : 1;
            my_sum = jb_team_skill_sum(desired_team, &my_cnt);
            opp_sum = jb_team_skill_sum(opp_team, &opp_cnt);
            if (opp_cnt > 0)
            {
                float opp_avg = opp_sum / (float)opp_cnt;
                ideal_skill = opp_avg * (float)(my_cnt + 1) - my_sum;
                if (ideal_skill < 0.72f) ideal_skill = 0.72f;
                if (ideal_skill > 1.50f) ideal_skill = 1.50f;
                balance_skill = true;
            }
        }

        for (max_tier = 0; max_tier <= max_tier_limit; max_tier++)
        {
            int k;
            int best_idx = -1;
            float best_cost = 1e9f;
            int tier_cap = allow_dop ? 2 : max_tier;

            for (k = 0; k < jb_num_personas; k++)
            {
                int idx = (jb_pop_roster_cursor + k) % jb_num_personas;
                int htier;
                float cost;

                if (!jb_personas[idx].auto_spawn)
                    continue;
                if (jb_persona_already_in_game(idx))
                    continue;
                if (!allow_dop && JB_NameMatchesConnectedHuman(jb_personas[idx].name))
                    continue;
                htier = jb_persona_human_tier(idx);
                if (htier > tier_cap)
                    continue;

                if (!balance_skill)
                {
                    jb_pop_roster_cursor = (idx + 1) % jb_num_personas;
                    return jb_personas[idx].name;
                }

                cost = (float)fabs(JB_GetPersonaBalanceSkill(&jb_personas[idx], is_bm) - ideal_skill);
                /* Gentle rotation diversity jitter so lobbies stay varied while keeping teams fair */
                cost += (float)(k % 11) * 0.014f + random() * 0.08f;
                if (cost < best_cost)
                {
                    best_cost = cost;
                    best_idx = idx;
                }
            }

            if (best_idx >= 0)
            {
                jb_pop_roster_cursor = (best_idx + 1) % jb_num_personas;
                return jb_personas[best_idx].name;
            }
            if (allow_dop)
                break;
        }
    }

    return "generic";
}

/* Pick the least disruptive bot to disconnect/move; prioritizes evicting doppelgangers! */
static edict_t *jb_pick_bot_to_evict(int require_team)
{
    edict_t *best = NULL;
    float best_evict_score = -1e9f;
    int i, mc = jb_pop_max_clients();
    qboolean allow_dop = (jb_allow_doppelganger && jb_allow_doppelganger->value > 0);

    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        jb_bot_t *b;
        float sc = 0.0f;

        if (!e->inuse || !e->jb_is_bot || !e->client)
            continue;
        b = JB_GetBot(e);
        if (!b || !b->active)
            continue;
        if (require_team > 0 && e->client->pers.team != require_team)
            continue;

        /* Evict a bot whose human counterpart just entered active play FIRST (never pinned/voted bots!) */
        if (!allow_dop && !b->pinned && b->persona_idx >= 0)
        {
            int htier = jb_persona_human_tier(b->persona_idx);
            if (htier >= 2) sc += 120.0f;
            else if (htier == 1) sc += 30.0f;
        }

        if (b->is_generic)
            sc += 50.0f;
        if (!b->pinned)
            sc += 35.0f;
        if (e->deadflag)
            sc += 25.0f;
        if (JB_BotTotalCash(e) >= 100)
            sc -= 60.0f;
#ifdef JB_MOD_CRASH
        /* Never disruptively evict the live Crash VIP or Bomb Carrier if any other bot exists! */
        if (e->crashType == CRASH_VIP || e->crashType == CRASH_BOMBHOLDER)
            sc -= 300.0f;
        if (!e->playing_ingame)
            sc += 25.0f;
#endif

        if (sc > best_evict_score)
        {
            best_evict_score = sc;
            best = e;
        }
    }
    return best;
}

/* =========================================================================
 * Human-Only Bot Voting (`vote bots|nobots|levelbots|botskill|botchat|morebots|lessbots|botcount`)
 * ========================================================================= */
void JB_VoteClear(void)
{
    jb_pending_vote_type = JB_VT_NONE;
    jb_pending_vote_fval = 0.0f;
    jb_pending_vote_ival = 0;
    jb_pending_vote_desc[0] = '\0';
}

static void jb_apply_bot_vote_now(int vtype, float fval, int ival, const char *desc)
{
    char buf[24];
    int tdm = 0, t1 = 0, t2 = 0;
    jb_vote_modified_settings = true;

    switch (vtype)
    {
    case JB_VT_NOBOTS:
        jb_bot_mode = JB_MODE_OFF;
        gi.cvar_set("jb_bot_mode", "off");
        gi.cvar_set("jb_enable", "0");
        JB_RemoveAllBots();
        gi.bprintf(PRINT_HIGH, "The bot vote has passed (%s)\n", desc);
        gi.bprintf(PRINT_HIGH, "All bots have been removed by vote\n");
        JB_PopSyncBotStateAll();
        break;

    case JB_VT_LEVELBOTS:
        jb_bot_mode = JB_MODE_LEVEL;
        gi.cvar_set("jb_bot_mode", "level");
        gi.cvar_set("jb_enable", "1");
        gi.cvar_set("jb_autofill", "1");
        jb_pop_next_check = level.time;
        gi.bprintf(PRINT_HIGH, "The bot vote has passed (%s)\n", desc);
        gi.bprintf(PRINT_HIGH, "Bots set to level teams only by vote\n");
        JB_PopSyncBotStateAll();
        break;

    case JB_VT_BOTS:
        jb_bot_mode = JB_MODE_AUTOFILL;
        gi.cvar_set("jb_bot_mode", "autofill");
        gi.cvar_set("jb_enable", "1");
        gi.cvar_set("jb_autofill", "1");
        jb_pop_next_check = level.time;
        gi.bprintf(PRINT_HIGH, "The bot vote has passed (%s)\n", desc);
        gi.bprintf(PRINT_HIGH, "Bots have been re-enabled by vote\n");
        JB_PopSyncBotStateAll();
        break;

    case JB_VT_SKILL:
        Com_sprintf(buf, sizeof(buf), "%.2f", fval);
        gi.cvar_set("jb_skill", buf);
        gi.bprintf(PRINT_HIGH, "The bot vote has passed (%s)\n", desc);
        JB_PopSyncBotStateAll();
        break;

    case JB_VT_CHAT:
        gi.cvar_set("jb_chat", ival ? "1" : "0");
        gi.bprintf(PRINT_HIGH, "The bot vote has passed (%s)\n", desc);
        JB_PopSyncBotStateAll();
        break;

    case JB_VT_MOREBOTS:
    case JB_VT_LESSBOTS:
        jb_get_effective_targets(&tdm, &t1, &t2);
        {
            int step = (teamplay && teamplay->value) ? 2 : 1;
            int nv = (vtype == JB_VT_MOREBOTS) ? (tdm + step) : (tdm - step);
            int mc = jb_pop_max_clients();
            if (nv < 2) nv = 2;
            if (nv > mc) nv = mc;
            Com_sprintf(buf, sizeof(buf), "%d", nv);
            gi.cvar_set("jb_min_players", buf);
            gi.cvar_set("jb_max_players", buf);
            if (jb_bot_mode != JB_MODE_AUTOFILL)
            {
                jb_bot_mode = JB_MODE_AUTOFILL;
                gi.cvar_set("jb_bot_mode", "autofill");
                gi.cvar_set("jb_enable", "1");
                gi.cvar_set("jb_autofill", "1");
            }
            jb_pop_next_check = level.time;
            gi.bprintf(PRINT_HIGH, "The bot vote has passed (target players = %d)\n", nv);
            JB_PopSyncBotStateAll();
        }
        break;

    case JB_VT_BOTCOUNT:
        if (ival <= 0)
        {
            gi.cvar_set("jb_min_players", "0");
            gi.cvar_set("jb_max_players", "0");
            gi.bprintf(PRINT_HIGH, "The bot vote has passed (bot count reset to auto)\n");
        }
        else
        {
            int mc = jb_pop_max_clients();
            int nv = ival;
            if (nv > mc) nv = mc;
            Com_sprintf(buf, sizeof(buf), "%d", nv);
            gi.cvar_set("jb_min_players", buf);
            gi.cvar_set("jb_max_players", buf);
            if (jb_bot_mode != JB_MODE_AUTOFILL)
            {
                jb_bot_mode = JB_MODE_AUTOFILL;
                gi.cvar_set("jb_bot_mode", "autofill");
                gi.cvar_set("jb_enable", "1");
                gi.cvar_set("jb_autofill", "1");
            }
            gi.bprintf(PRINT_HIGH, "The bot vote has passed (target players = %d)\n", nv);
        }
        jb_pop_next_check = level.time;
        JB_PopSyncBotStateAll();
        break;

    case JB_VT_ADDBOT:
        if (ival >= 0 && ival < jb_num_personas)
        {
            const char *bname = jb_personas[ival].name;
            float skill_mult = (jb_map_cfg.skill_override > 0.0f) ? jb_map_cfg.skill_override : 1.0f;
            int spawn_team = 0;
            int max_cap = jb_pop_max_cap();

            if (jb_persona_already_in_game(ival))
            {
                gi.bprintf(PRINT_HIGH, "Bot +%s is already in the match\n", bname);
                break;
            }

            if (jb_bot_mode == JB_MODE_OFF)
            {
                jb_bot_mode = JB_MODE_AUTOFILL;
                gi.cvar_set("jb_bot_mode", "autofill");
                gi.cvar_set("jb_enable", "1");
                gi.cvar_set("jb_autofill", "1");
            }

            jb_get_effective_targets(&tdm, &t1, &t2);

            if (teamplay && teamplay->value)
            {
                int h1 = JB_CountActiveHumans(1), h2 = JB_CountActiveHumans(2);
                int b1 = JB_CountBots(1), b2 = JB_CountBots(2);
                int tot1 = h1 + b1, tot2 = h2 + b2;
                int desired_per = t1;
                int tot_sp;
                if (h1 > desired_per) desired_per = h1;
                if (h2 > desired_per) desired_per = h2;

                if (tot1 < tot2)
                    spawn_team = 1;
                else if (tot2 < tot1)
                    spawn_team = 2;
                else
                {
                    int c1 = 0, c2 = 0;
                    float s1 = jb_team_skill_sum(1, &c1);
                    float s2 = jb_team_skill_sum(2, &c2);
                    spawn_team = (s1 <= s2) ? 1 : 2;
                }

                tot_sp = (spawn_team == 1) ? tot1 : tot2;
                if (jb_bot_mode == JB_MODE_AUTOFILL && tot_sp >= desired_per)
                {
                    edict_t *ev = jb_pick_bot_to_evict(spawn_team);
                    if (ev && JB_GetBot(ev) && !JB_GetBot(ev)->pinned)
                    {
                        JB_RemoveBot(ev->client->pers.netname);
                    }
                    else if ((desired_per + 1) * 2 <= max_cap)
                    {
                        int nv = (desired_per + 1) * 2;
                        Com_sprintf(buf, sizeof(buf), "%d", nv);
                        gi.cvar_set("jb_min_players", buf);
                        gi.cvar_set("jb_max_players", buf);
                    }
                }
                else if (jb_bot_mode == JB_MODE_LEVEL)
                {
                    /* Switching from level-only to autofill with enough room so voted bot stays */
                    int nv = (tot1 > tot2 ? tot1 : tot2) * 2;
                    if (tot1 == tot2) nv += 2;
                    if (nv < 2) nv = 2;
                    if (nv > max_cap) nv = max_cap;
                    jb_bot_mode = JB_MODE_AUTOFILL;
                    gi.cvar_set("jb_bot_mode", "autofill");
                    Com_sprintf(buf, sizeof(buf), "%d", nv);
                    gi.cvar_set("jb_min_players", buf);
                    gi.cvar_set("jb_max_players", buf);
                }

                if (jb_pop_count_free_slots() <= 0)
                {
                    edict_t *ev = jb_pick_bot_to_evict(spawn_team);
                    if (!ev) ev = jb_pick_bot_to_evict(0);
                    if (ev) JB_RemoveBot(ev->client->pers.netname);
                }
            }
            else
            {
                int cur_tot = JB_CountActiveHumans(0) + JB_CountBots(0);
                if (jb_bot_mode == JB_MODE_LEVEL)
                {
                    jb_bot_mode = JB_MODE_AUTOFILL;
                    gi.cvar_set("jb_bot_mode", "autofill");
                }
                if (jb_pop_count_free_slots() <= 0)
                {
                    edict_t *ev = jb_pick_bot_to_evict(0);
                    if (ev) JB_RemoveBot(ev->client->pers.netname);
                }
                else if (cur_tot + 1 > tdm && cur_tot + 1 <= max_cap)
                {
                    Com_sprintf(buf, sizeof(buf), "%d", cur_tot + 1);
                    gi.cvar_set("jb_min_players", buf);
                    gi.cvar_set("jb_max_players", buf);
                }
            }

            if (JB_SpawnBot(bname, spawn_team, skill_mult, true))
                gi.bprintf(PRINT_HIGH, "The bot vote has passed (added +%s)\n", bname);
            else
                gi.bprintf(PRINT_HIGH, "The bot vote passed, but no slot was free for +%s\n", bname);

            jb_pop_next_check = level.time + 0.75f;
            JB_PopSyncBotStateAll();
        }
        break;
    }
}

void JB_VoteApplyPassed(void)
{
    if (jb_pending_vote_type != JB_VT_NONE)
        jb_apply_bot_vote_now(jb_pending_vote_type, jb_pending_vote_fval, jb_pending_vote_ival, jb_pending_vote_desc);
    JB_VoteClear();
}

void JB_VoteAnnounceFailed(qboolean timed_out)
{
    if (timed_out)
        gi.bprintf(PRINT_HIGH, "The bot vote has failed\n");
    else
        gi.bprintf(PRINT_HIGH, "The bot vote has been voted down\n");
    JB_VoteClear();
}

qboolean JB_VoteStart(edict_t *ent, const char *subcmd, const char *arg)
{
    int vtype = JB_VT_NONE;
    float fval = 0.0f;
    int ival = 0;
    char desc[96];
    edict_t *dude;
    int i, human_voters = 0;

    if (!ent || !ent->client || JB_IsBot(ent) || !subcmd || !subcmd[0])
        return false;

    if (!Q_stricmp(subcmd, "nobots"))
    {
        if (jb_bot_mode == JB_MODE_OFF)
        {
            cprintf(ent, PRINT_HIGH, "Bots have already been voted off\n");
            return true;
        }
        vtype = JB_VT_NOBOTS;
        Com_sprintf(desc, sizeof(desc), "removing all bots");
    }
    else if (!Q_stricmp(subcmd, "levelbots"))
    {
        if (jb_bot_mode == JB_MODE_LEVEL)
        {
            cprintf(ent, PRINT_HIGH, "Bots are already set to level teams only\n");
            return true;
        }
        vtype = JB_VT_LEVELBOTS;
        Com_sprintf(desc, sizeof(desc), "bots to level teams only");
    }
    else if (!Q_stricmp(subcmd, "bots"))
    {
        if (jb_bot_mode == JB_MODE_AUTOFILL && jb_enable && jb_enable->value > 0)
        {
            cprintf(ent, PRINT_HIGH, "Bots are already enabled\n");
            return true;
        }
        vtype = JB_VT_BOTS;
        Com_sprintf(desc, sizeof(desc), "re-enabling bots");
    }
    else if (!Q_stricmp(subcmd, "botskill"))
    {
        if (!arg || !arg[0])
        {
            cprintf(ent, PRINT_HIGH, "Usage: vote botskill <soft|easy|medium|hard|real|0.50..2.00>\n");
            return true;
        }
        if (!Q_stricmp(arg, "soft")) fval = 0.65f;
        else if (!Q_stricmp(arg, "easy") || !Q_stricmp(arg, "casual")) fval = 0.85f;
        else if (!Q_stricmp(arg, "medium") || !Q_stricmp(arg, "normal")) fval = 1.00f;
        else if (!Q_stricmp(arg, "hard")) fval = 1.25f;
        else if (!Q_stricmp(arg, "real") || !Q_stricmp(arg, "brutal") || !Q_stricmp(arg, "nightmare")) fval = 1.50f;
        else fval = (float)atof(arg);
        if (fval < 0.50f || fval > 2.00f)
        {
            cprintf(ent, PRINT_HIGH, "Bot skill must be between 0.50 and 2.00 (or soft/easy/medium/hard/real)\n");
            return true;
        }
        vtype = JB_VT_SKILL;
        Com_sprintf(desc, sizeof(desc), "bot skill %.2f", fval);
    }
    else if (!Q_stricmp(subcmd, "botchat"))
    {
        if (!arg || !arg[0])
            ival = (jb_chat && jb_chat->value > 0) ? 0 : 1;
        else if (!Q_stricmp(arg, "on") || !Q_stricmp(arg, "1") || !Q_stricmp(arg, "yes"))
            ival = 1;
        else if (!Q_stricmp(arg, "off") || !Q_stricmp(arg, "0") || !Q_stricmp(arg, "no"))
            ival = 0;
        else
        {
            cprintf(ent, PRINT_HIGH, "Usage: vote botchat <on|off>\n");
            return true;
        }
        vtype = JB_VT_CHAT;
        Com_sprintf(desc, sizeof(desc), "bot chat %s", ival ? "ON" : "OFF");
    }
    else if (!Q_stricmp(subcmd, "morebots"))
    {
        vtype = JB_VT_MOREBOTS;
        Com_sprintf(desc, sizeof(desc), "more bots");
    }
    else if (!Q_stricmp(subcmd, "lessbots"))
    {
        vtype = JB_VT_LESSBOTS;
        Com_sprintf(desc, sizeof(desc), "fewer bots");
    }
    else if (!Q_stricmp(subcmd, "botcount"))
    {
        if (!arg || !arg[0])
        {
            cprintf(ent, PRINT_HIGH, "Usage: vote botcount <N|default>\n");
            return true;
        }
        if (!Q_stricmp(arg, "default") || !Q_stricmp(arg, "auto") || !Q_stricmp(arg, "0"))
        {
            ival = 0;
            Com_sprintf(desc, sizeof(desc), "default bot count");
        }
        else
        {
            ival = atoi(arg);
            if (ival < 2 || ival > 24)
            {
                cprintf(ent, PRINT_HIGH, "Bot count must be 2..24 (or 'default')\n");
                return true;
            }
            Com_sprintf(desc, sizeof(desc), "target player count %d", ival);
        }
        vtype = JB_VT_BOTCOUNT;
    }
    else if (!Q_stricmp(subcmd, "addbot"))
    {
        int pidx;
        if (!arg || !arg[0])
        {
            cprintf(ent, PRINT_HIGH, "Usage: vote addbot <botname>\n");
            return true;
        }
        pidx = JB_FindPersonaByName(arg);
        if (pidx < 0 || pidx >= jb_num_personas)
        {
            cprintf(ent, PRINT_HIGH, "Unknown bot '%s'\n", arg);
            return true;
        }
        if (jb_persona_already_in_game(pidx))
        {
            cprintf(ent, PRINT_HIGH, "Bot +%s is already in the match\n", jb_personas[pidx].name);
            return true;
        }
        ival = pidx;
        vtype = JB_VT_ADDBOT;
        Com_sprintf(desc, sizeof(desc), "adding bot +%s", jb_personas[pidx].name);
    }
    else
    {
        return false;
    }

    if (level.voteset != NO_VOTES)
    {
        cprintf(ent, PRINT_HIGH, "A vote is already in progress\n");
        return true;
    }

    /* Count eligible human voters (bots NEVER count or vote).
     * Spectators may call votes; when active players exist, include the calling
     * spectator in the required voter pool alongside active humans (matching KPX). */
    {
        int active_humans = 0;
#ifdef JB_MOD_MMOD21
        ent->client->pers.idle = 0;
#endif
#ifdef JB_MOD_CRASH
        /* In Crash, dead teammates waiting for next round have pers.spectator==SPECTATING
         * while still assigned to team 1 or 2; true spectators always have pers.team == 0. */
        qboolean caller_spec = (teamplay && teamplay->value)
            ? (ent->client->pers.team != 1 && ent->client->pers.team != 2)
            : (ent->client->pers.spectator == SPECTATING);
#else
        qboolean caller_spec = (ent->client->pers.spectator == SPECTATING ||
                                (teamplay && teamplay->value && ent->client->pers.team != 1 && ent->client->pers.team != 2));
#endif
        for_each_player(dude, i)
        {
            qboolean is_spec;
            if (JB_IsBot(dude))
                continue;
#ifdef JB_MOD_MMOD21
            if (dude != ent && !dude->client->resp.vote && dude->client->pers.idle > 120)
                continue;
#endif
#ifdef JB_MOD_CRASH
            is_spec = (teamplay && teamplay->value)
                ? (dude->client->pers.team != 1 && dude->client->pers.team != 2)
                : (dude->client->pers.spectator == SPECTATING);
#else
            is_spec = (dude->client->pers.spectator == SPECTATING ||
                       (teamplay && teamplay->value && dude->client->pers.team != 1 && dude->client->pers.team != 2));
#endif
            human_voters++;
            if (!is_spec)
                active_humans++;
        }
        if (active_humans > 0)
            human_voters = active_humans + (caller_spec ? 1 : 0);
    }

    if (human_voters <= 1)
    {
        /* Solo human passes immediately without waiting on a nonexistent second voter */
        jb_apply_bot_vote_now(vtype, fval, ival, desc);
        return true;
    }

    for_each_player(dude, i)
    {
        if (JB_IsBot(dude))
            continue;
        dude->client->resp.vote = HASNT_VOTED;
    }
    ent->client->resp.vote = CALLED_VOTE;
    level.voteset = VOTE_ON_BOTS;
#ifdef JB_MOD_CRASH
    level.voteframe = level.framenum;
#else
    level.voteframe = 0;
#endif

    jb_pending_vote_type = vtype;
    jb_pending_vote_fval = fval;
    jb_pending_vote_ival = ival;
    strncpy(jb_pending_vote_desc, desc, sizeof(jb_pending_vote_desc) - 1);
    jb_pending_vote_desc[sizeof(jb_pending_vote_desc) - 1] = '\0';

    gi.bprintf(PRINT_CHAT, "%s has requested %s. Please vote YES or NO\n",
               ent->client->pers.netname, desc);
    return true;
}

/* =========================================================================
 * Population Backfill Driver (AUTOFILL & LEVELBOTS)
 * ========================================================================= */
void JB_PopThink(void)
{
    int target_dm = 0, target_t1 = 0, target_t2 = 0;
    float skill_mult = 1.0f;

    if (!jb_enable || jb_enable->value <= 0 || jb_bot_mode == JB_MODE_OFF)
        return;
    if (!jb_autofill || jb_autofill->value <= 0)
        return;
#ifdef JB_MOD_CRASH
    if (level.intermissiontime || level.modeset == ENDGAMEVOTE)
        return;
#else
    if (level.intermissiontime || (level.modeset != PUBLIC && level.modeset != MATCH))
        return;
#endif

    if (jb_map_cfg.skill_override > 0.0f)
        skill_mult = jb_map_cfg.skill_override;

    /* LEVELBOTS mode: 0 bots when human teams are even (or DM), bots ONLY to level uneven human teams! */
    if (jb_bot_mode == JB_MODE_LEVEL)
    {
        if (!teamplay || !teamplay->value)
        {
            if (JB_CountBots(0) > 0 && level.time >= jb_pop_next_check)
            {
                JB_RemoveAllBots();
                jb_pop_next_check = level.time + 1.0f;
            }
            return;
        }
        else
        {
            int h1 = JB_CountActiveHumans(1);
            int h2 = JB_CountActiveHumans(2);
            int need_b1 = (h2 > h1) ? (h2 - h1) : 0;
            int need_b2 = (h1 > h2) ? (h1 - h2) : 0;
            int b1 = JB_CountBots(1);
            int b2 = JB_CountBots(2);

            if (level.time < jb_pop_next_check)
                return;

            if (b1 > need_b1)
            {
                edict_t *ev = jb_pick_bot_to_evict(1);
                if (ev) JB_RemoveBot(ev->client->pers.netname);
                jb_pop_next_check = level.time + 0.75f;
                return;
            }
            if (b2 > need_b2)
            {
                edict_t *ev = jb_pick_bot_to_evict(2);
                if (ev) JB_RemoveBot(ev->client->pers.netname);
                jb_pop_next_check = level.time + 0.75f;
                return;
            }
            if (b1 < need_b1 && jb_pop_count_free_slots() > 0)
            {
                qboolean pinned = false;
                const char *bname = jb_pick_next_bot_name(1, &pinned);
                JB_SpawnBot(bname, 1, skill_mult, pinned);
                jb_pop_next_check = level.time + 0.75f;
                return;
            }
            if (b2 < need_b2 && jb_pop_count_free_slots() > 0)
            {
                qboolean pinned = false;
                const char *bname = jb_pick_next_bot_name(2, &pinned);
                JB_SpawnBot(bname, 2, skill_mult, pinned);
                jb_pop_next_check = level.time + 0.75f;
                return;
            }
            jb_pop_next_check = level.time + 1.0f;
            return;
        }
    }

    jb_get_effective_targets(&target_dm, &target_t1, &target_t2);

    if (teamplay && teamplay->value)
    {
        int h1 = JB_CountActiveHumans(1);
        int h2 = JB_CountActiveHumans(2);
        int b1 = JB_CountBots(1);
        int b2 = JB_CountBots(2);
        int tot1 = h1 + b1;
        int tot2 = h2 + b2;
        int max_cap = jb_pop_max_cap();
        int desired_per = target_t1;
        int guard;

        if (h1 > desired_per) desired_per = h1;
        if (h2 > desired_per) desired_per = h2;

        /* PHASE 1 (ZERO DEBOUNCE): enforce strict |Dragons - Nikki| <= 1 every frame */
        for (guard = 0; guard < MAX_CLIENTS && abs(tot1 - tot2) > 1; guard++)
        {
            int big_team = (tot1 > tot2) ? 1 : 2;
            int small_team = (big_team == 1) ? 2 : 1;
            int big_tot = (big_team == 1) ? tot1 : tot2;
            int small_tot = (small_team == 1) ? tot1 : tot2;
            int big_bots = (big_team == 1) ? b1 : b2;
            int tot_all = tot1 + tot2;
            qboolean acted = false;

            if (tot_all > desired_per * 2 && big_bots > 0)
            {
                edict_t *ev = jb_pick_bot_to_evict(big_team);
                if (ev && JB_RemoveBot(ev->client->pers.netname))
                    acted = true;
            }
            else if (big_tot > desired_per && big_bots > 0 && small_tot < desired_per)
            {
                edict_t *ev = jb_pick_bot_to_evict(big_team);
                if (ev && JB_SetBotTeam(ev->client->pers.netname, small_team))
                    acted = true;
            }
            else if (small_tot < desired_per &&
                     (tot_all < max_cap || (big_bots == 0 && jb_pop_count_free_slots() > 0)))
            {
                qboolean pinned = false;
                const char *bname = jb_pick_next_bot_name(small_team, &pinned);
                if (JB_SpawnBot(bname, small_team, skill_mult, pinned))
                    acted = true;
            }
            else if (big_bots > 0)
            {
                edict_t *ev = jb_pick_bot_to_evict(big_team);
                if (ev)
                {
                    if (small_tot < desired_per)
                        acted = JB_SetBotTeam(ev->client->pers.netname, small_team);
                    else
                        acted = JB_RemoveBot(ev->client->pers.netname);
                }
            }

            if (!acted)
                break;

            h1 = JB_CountActiveHumans(1);
            h2 = JB_CountActiveHumans(2);
            b1 = JB_CountBots(1);
            b2 = JB_CountBots(2);
            tot1 = h1 + b1;
            tot2 = h2 + b2;
            jb_pop_next_check = level.time + 0.75f;
        }

        /* PHASE 2 (DEBOUNCED): converge smoothly toward desired_per v desired_per */
        if (level.time < jb_pop_next_check)
            return;

        /* 2.0. Active doppelganger replacement: if jb_allow_doppelganger == 0 and a human
         *      entered active play whose persona is already running on EITHER team, replace
         *      that bot seamlessly with a different persona on the same team! */
        if (!jb_allow_doppelganger || jb_allow_doppelganger->value <= 0)
        {
            int si, mc_s = jb_pop_max_clients();
            for (si = 0; si < mc_s; si++)
            {
                edict_t *be = g_edicts + 1 + si;
                jb_bot_t *bb;
                if (!be->inuse || !be->jb_is_bot || !be->client)
                    continue;
                bb = JB_GetBot(be);
                if (!bb || !bb->active || bb->pinned)
                    continue;
                if (((bb->persona_idx >= 0 && jb_persona_human_tier(bb->persona_idx) >= 1) ||
                     JB_NameMatchesConnectedHuman(bb->profile.name)) &&
                    JB_BotTotalCash(be) < 100 &&
                    !JB_CrashIsVIP(be) && !JB_CrashIsBombHolder(be))
                {
                    int bteam = be->client->pers.team;
                    qboolean pinned = false;
                    const char *rep = jb_pick_next_bot_name(bteam, &pinned);
                    if (rep && Q_stricmp(rep, bb->profile.name) != 0)
                    {
                        JB_RemoveBot(be->client->pers.netname);
                        JB_SpawnBot(rep, bteam, skill_mult, pinned);
                        jb_pop_next_check = level.time + 0.75f;
                        return;
                    }
                }
            }
        }

        if ((tot1 > desired_per && b1 > 0 && tot1 >= tot2) ||
            (tot2 > desired_per && b2 > 0 && tot2 >= tot1))
        {
            int ev_team = 0;
            if (tot1 > tot2 && tot1 > desired_per && b1 > 0)
                ev_team = 1;
            else if (tot2 > tot1 && tot2 > desired_per && b2 > 0)
                ev_team = 2;
            else if (tot1 > desired_per && b1 > 0 && (b1 >= b2 || !(tot2 > desired_per && b2 > 0)))
                ev_team = 1;
            else if (tot2 > desired_per && b2 > 0)
                ev_team = 2;

            if (ev_team != 0)
            {
                edict_t *ev = jb_pick_bot_to_evict(ev_team);
                if (ev)
                {
                    JB_RemoveBot(ev->client->pers.netname);
                    jb_pop_next_check = level.time + 1.0f;
                    return;
                }
            }
        }

        if ((tot1 < desired_per || tot2 < desired_per) && (tot1 + tot2) < max_cap)
        {
            int spawn_team;
            qboolean pinned = false;
            const char *bname;

            if (tot1 < tot2)
                spawn_team = 1;
            else if (tot2 < tot1)
                spawn_team = 2;
            else
                spawn_team = (h1 <= h2) ? 1 : 2;

            if ((spawn_team == 1 && tot1 < desired_per) ||
                (spawn_team == 2 && tot2 < desired_per))
            {
                bname = jb_pick_next_bot_name(spawn_team, &pinned);
                JB_SpawnBot(bname, spawn_team, skill_mult, pinned);
                jb_pop_next_check = level.time + 0.75f;
                return;
            }
        }
        else if (tot1 != tot2 && jb_pop_count_free_slots() > 0 &&
                 ((tot1 < tot2 && tot1 < desired_per && b2 == 0) ||
                  (tot2 < tot1 && tot2 < desired_per && b1 == 0)))
        {
            int spawn_team = (tot1 < tot2) ? 1 : 2;
            qboolean pinned = false;
            const char *bname = jb_pick_next_bot_name(spawn_team, &pinned);
            JB_SpawnBot(bname, spawn_team, skill_mult, pinned);
            jb_pop_next_check = level.time + 0.75f;
            return;
        }

        jb_pop_next_check = level.time + 1.0f;
    }
    else
    {
        int humans, bots, total;
        if (level.time < jb_pop_next_check)
            return;

        humans = JB_CountActiveHumans(0);
        bots = JB_CountBots(0);
        total = humans + bots;

        /* Active doppelganger replacement in DM too */
        if (!jb_allow_doppelganger || jb_allow_doppelganger->value <= 0)
        {
            int si, mc_s = jb_pop_max_clients();
            for (si = 0; si < mc_s; si++)
            {
                edict_t *be = g_edicts + 1 + si;
                jb_bot_t *bb;
                if (!be->inuse || !be->jb_is_bot || !be->client)
                    continue;
                bb = JB_GetBot(be);
                if (!bb || !bb->active || bb->pinned)
                    continue;
                if ((bb->persona_idx >= 0 && jb_persona_human_tier(bb->persona_idx) >= 1) ||
                    JB_NameMatchesConnectedHuman(bb->profile.name))
                {
                    qboolean pinned = false;
                    const char *rep = jb_pick_next_bot_name(0, &pinned);
                    if (rep && Q_stricmp(rep, bb->profile.name) != 0)
                    {
                        JB_RemoveBot(be->client->pers.netname);
                        JB_SpawnBot(rep, 0, skill_mult, pinned);
                        jb_pop_next_check = level.time + 0.75f;
                        return;
                    }
                }
            }
        }

        if (total > target_dm && bots > 0)
        {
            edict_t *ev = jb_pick_bot_to_evict(0);
            if (ev)
                JB_RemoveBot(ev->client->pers.netname);
            jb_pop_next_check = level.time + 1.0f;
        }
        else if (total < target_dm)
        {
            qboolean pinned = false;
            const char *bname = jb_pick_next_bot_name(0, &pinned);
            JB_SpawnBot(bname, 0, skill_mult, pinned);
            jb_pop_next_check = level.time + 0.75f;
        }
        else
        {
            jb_pop_next_check = level.time + 1.0f;
        }
    }
}

void JB_PopPrintStatus(void)
{
    int tdm = 0, t1 = 0, t2 = 0;
    int i, mc = jb_pop_max_clients();
    int cnct_slots = 0;

    jb_get_effective_targets(&tdm, &t1, &t2);
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        if (!e->inuse && game.clients && game.clients[i].pers.connected)
            cnct_slots++;
    }

    gi.dprintf("=== Joybots Status (map=%s mode=%s bot_mode=%d mask=0x%04X) ===\n",
               jb_nav.mapname,
#ifdef JB_MOD_CRASH
               "CRASH",
#else
               (teamplay && teamplay->value) ? "TEAM/BAGMAN" : "DEATHMATCH",
#endif
               jb_bot_mode, JB_GetBehavMask());
    gi.dprintf("  Targets: total=%d (Dragons=%d Nikki=%d) | Active humans: total=%d (D=%d N=%d) | Bots: total=%d (D=%d N=%d) | cnct_slots=%d\n",
               tdm, t1, t2,
               JB_CountActiveHumans(0), JB_CountActiveHumans(1), JB_CountActiveHumans(2),
               JB_CountBots(0), JB_CountBots(1), JB_CountBots(2),
               cnct_slots);
#ifdef JB_MOD_CRASH
    {
        int cr_pl = 0, cr_df = 0, cr_ve = 0, cr_rs = 0, cr_ro = 0;
        JB_CrashGetStats(&cr_pl, &cr_df, &cr_ve, &cr_rs, &cr_ro);
        gi.dprintf("  Crash: gametype=%d modeset=%d roundover=%d bomb_armed=%d bomb_sites=%d vip_zones=%d unlocks=%d plants=%d defuses=%d vip_escapes=%d radio_sent=%d radio_obeyed=%d\n",
                   level.crash_gametype, level.modeset, level.roundover, level.bomb_activated,
                   jb_nav.num_cr_bomb_sites, jb_nav.num_cr_vip_zones, jb_nav.num_cr_unlocks,
                   cr_pl, cr_df, cr_ve, cr_rs, cr_ro);
    }
#endif
    {
        int disc = 0, air_n = 0, jump_n = 0, jump_e = 0, trick_e = 0, j;
        int tot_doors = 0, tot_switches = 0, tot_pads = 0, tot_denials = 0;
        int tot_trk_att = 0, tot_trk_land = 0, tot_trk_whiff = 0;
        for (i = 0; i < jb_nav.num_items; i++)
            if (jb_nav.items[i].discovered) disc++;
        if (jb_nav.nodes)
        {
            for (i = 0; i < jb_nav.num_nodes; i++)
            {
                if (jb_nav.nodes[i].type == JB_NODE_AIR) air_n++;
                else if (jb_nav.nodes[i].type == JB_NODE_JUMP) jump_n++;
                for (j = 0; j < jb_nav.nodes[i].num_edges; j++)
                {
                    if (jb_nav.nodes[i].edges[j].move_type == JB_EDGE_JUMP) jump_e++;
                    else if (jb_nav.nodes[i].edges[j].move_type == JB_EDGE_TRICK) trick_e++;
                }
            }
        }
        for (i = 0; i < mc; i++)
        {
            edict_t *e = g_edicts + 1 + i;
            jb_bot_t *b;
            if (!e->inuse || !e->jb_is_bot || !e->client)
                continue;
            b = JB_GetBot(e);
            if (!b) continue;
            tot_doors += b->doors_activated;
            tot_switches += b->switches_activated;
            tot_pads += b->jump_pads_used;
            tot_denials += b->door_denials;
            tot_trk_att += b->tricks_attempted;
            tot_trk_land += b->tricks_landed;
            tot_trk_whiff += b->trick_whiffs;
        }
        gi.dprintf("  Map Knowledge: %d nodes (cap=%d jump=%d air=%d jump_edges=%d trick_edges=%d tricks=%d), %d fixtures (%d discovered), auto_dm=%d, auto_per_team=%d\n",
                   jb_nav.num_nodes, jb_nav.cap_nodes, jump_n, air_n, jump_e, trick_e, jb_nav.num_tricks, jb_nav.num_items,
                   disc, jb_nav.recommended_dm, jb_nav.recommended_per_team);
        gi.dprintf("  Mechanics: safes=%d push_pads=%d switch_gates=%d ambient=%d | doors_activated=%d switches_activated=%d jump_pads_used=%d door_denials=%d tricks=%d/%d(whiff=%d)\n",
                   jb_nav.num_safes, jb_nav.num_push_pads, jb_nav.num_switch_gates, jb_nav.num_ambient_emitters,
                   tot_doors, tot_switches, tot_pads, tot_denials,
                   tot_trk_land, tot_trk_att, tot_trk_whiff);
    }
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        jb_bot_t *b;
        float yaw_avg, yaw_rev_rate, pitch_avg;
        if (!e->inuse || !e->jb_is_bot || !e->client)
            continue;
        b = JB_GetBot(e);
        if (!b) continue;
        yaw_avg = (b->cruise_time > 0.05f) ? (b->cruise_yaw_deg_total / b->cruise_time) : 0.0f;
        yaw_rev_rate = (b->cruise_time > 0.05f) ? ((float)b->cruise_yaw_reversals / b->cruise_time) : 0.0f;
        pitch_avg = (b->cruise_yaw_samples > 0) ? (b->cruise_pitch_abs_total / (float)b->cruise_yaw_samples) : 0.0f;
#ifdef JB_MOD_CRASH
        gi.dprintf("  [slot %2d] %-14s team=%d role=%d goal=%d ctype=%d alive=%d hp=%3d arm=%3d cash=$%d+%d frags=%d dep=$%d stole=$%d moved=%.0fu stuck=%d spin=%d hmg=%d cool=%d active_s=%.1f stuck_sec=%.2f cruise_s=%.1f yaw_avg=%.1f yaw_max=%.1f yaw_rev=%d yaw_rev_rate=%.2f pitch_avg=%.1f goal_switches=%d doors=%d switches=%d jump_pads=%d denials=%d anchor_s=%.1f noise=%.2f trk=%d/%d weap=%s\n",
                   i, e->client->pers.netname, e->client->pers.team,
                   JB_BotDominantStyleIndex(&b->profile), b->goal_type,
                   e->crashType, JB_ModIsPlayerAlive(e) ? 1 : 0,
                   e->health, JB_BotArmorTotal(e),
                   e->client->pers.currentcash, e->client->pers.bagcash,
                   e->client->resp.score, e->client->resp.deposited, 0,
                   b->total_dist_moved, b->total_stuck_recoveries, b->total_spin_breaks,
                   0, 0,
                   b->active_time, b->stuck_seconds, b->cruise_time,
                   yaw_avg, b->cruise_yaw_rate_max, b->cruise_yaw_reversals,
                   yaw_rev_rate, pitch_avg, b->goal_switches,
                   b->doors_activated, b->switches_activated,
                   b->jump_pads_used, b->door_denials,
                   b->anchor_time_total, b->local_noise_level,
                   b->tricks_landed, b->tricks_attempted,
                   (e->client->pers.weapon && e->client->pers.weapon->pickup_name) ? e->client->pers.weapon->pickup_name : "none");
#else
        gi.dprintf("  [slot %2d] %-14s team=%d role=%d goal=%d hp=%3d arm=%3d cash=$%d+%d frags=%d dep=$%d stole=$%d moved=%.0fu stuck=%d spin=%d hmg=%d cool=%d active_s=%.1f stuck_sec=%.2f cruise_s=%.1f yaw_avg=%.1f yaw_max=%.1f yaw_rev=%d yaw_rev_rate=%.2f pitch_avg=%.1f goal_switches=%d doors=%d switches=%d jump_pads=%d denials=%d anchor_s=%.1f noise=%.2f trk=%d/%d\n",
                   i, e->client->pers.netname, e->client->pers.team,
                   JB_BotDominantStyleIndex(&b->profile), b->goal_type, e->health, JB_BotArmorTotal(e),
                   e->client->pers.currentcash, e->client->pers.bagcash,
                   e->client->resp.score, e->client->resp.deposited, e->client->resp.stole,
                   b->total_dist_moved, b->total_stuck_recoveries, b->total_spin_breaks,
                   JB_BotHasHMG(e) ? 1 : 0, JB_BotHasHMGCooling(e) ? 1 : 0,
                   b->active_time, b->stuck_seconds, b->cruise_time,
                   yaw_avg, b->cruise_yaw_rate_max, b->cruise_yaw_reversals,
                   yaw_rev_rate, pitch_avg, b->goal_switches,
                   b->doors_activated, b->switches_activated,
                   b->jump_pads_used, b->door_denials,
                   b->anchor_time_total, b->local_noise_level,
                   b->tricks_landed, b->tricks_attempted);
#endif
    }
    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        edict_t *ct;
        if (!e->inuse || e->jb_is_bot || !e->client || !e->client->pers.connected)
            continue;
        ct = e->client->chase_target;
        gi.dprintf("  [human %2d] name=%s team=%d spec=%d dead=%d chase=%s chase_dead=%d chasemode=%d pov=%d pm_chase=%d\n",
                   i, e->client->pers.netname, e->client->pers.team,
                   (e->client->pers.spectator == SPECTATING) ? 1 : 0,
                   e->deadflag ? 1 : 0,
                   (ct && ct->client) ? ct->client->pers.netname : "none",
                   (ct && ct->deadflag) ? 1 : 0,
#ifdef JB_MOD_MMOD21
                   e->client->chase_mode,
                   e->client->pov,
#elif defined(JB_MOD_CRASH)
                   e->client->chasemode,
                   0,
#else
                   e->client->chasemode,
                   e->client->pov,
#endif
                   (e->client->ps.pmove.pm_flags & PMF_CHASECAM) ? 1 : 0);
    }
    if (cnct_slots > 0)
    {
        for (i = 0; i < mc; i++)
        {
            edict_t *e = g_edicts + 1 + i;
            if (!e->inuse && game.clients && game.clients[i].pers.connected)
            {
                gi.dprintf("  [cnct %2d] name=%s ip=%s connected=%d bot=%d\n",
                           i, game.clients[i].pers.netname, game.clients[i].pers.ip,
                           game.clients[i].pers.connected, jb_bots[i].active ? 1 : 0);
            }
        }
    }
}

void JB_GetEffectiveTargets(int *out_dm_total, int *out_t1, int *out_t2)
{
    jb_get_effective_targets(out_dm_total, out_t1, out_t2);
}

qboolean JB_RemoveBalancedBot(void)
{
    edict_t *ev = NULL;
    if (teamplay && teamplay->value)
    {
        int tot1 = JB_CountActiveHumans(1) + JB_CountBots(1);
        int tot2 = JB_CountActiveHumans(2) + JB_CountBots(2);
        int b1 = JB_CountBots(1);
        int b2 = JB_CountBots(2);
        int pref = (tot1 >= tot2 && b1 > 0) ? 1 : (b2 > 0 ? 2 : (b1 > 0 ? 1 : 0));
        if (pref > 0)
            ev = jb_pick_bot_to_evict(pref);
    }
    else
    {
        ev = jb_pick_bot_to_evict(0);
    }
    if (ev && ev->client)
        return JB_RemoveBot(ev->client->pers.netname);
    return JB_RemoveBot("one");
}

void JB_RebalanceTeams(void)
{
    int guard;
    if (!teamplay || !teamplay->value)
        return;

    for (guard = 0; guard < MAX_CLIENTS; guard++)
    {
        int h1 = JB_CountActiveHumans(1);
        int h2 = JB_CountActiveHumans(2);
        int b1 = JB_CountBots(1);
        int b2 = JB_CountBots(2);
        int tot1 = h1 + b1;
        int tot2 = h2 + b2;
        int big_team, small_team, big_bots;

        if (abs(tot1 - tot2) <= 1)
            break;

        big_team = (tot1 > tot2) ? 1 : 2;
        small_team = (big_team == 1) ? 2 : 1;
        big_bots = (big_team == 1) ? b1 : b2;

        if (big_bots > 0)
        {
            edict_t *ev = jb_pick_bot_to_evict(big_team);
            if (!ev || !JB_SetBotTeam(ev->client->pers.netname, small_team))
                break;
        }
        else if (jb_pop_count_free_slots() > 0)
        {
            qboolean pinned = false;
            const char *bname = jb_pick_next_bot_name(small_team, &pinned);
            float skill_mult = (jb_map_cfg.skill_override > 0.0f) ? jb_map_cfg.skill_override : 1.0f;
            if (!JB_SpawnBot(bname, small_team, skill_mult, pinned))
                break;
        }
        else
        {
            break;
        }
    }
    jb_pop_next_check = level.time;
}
