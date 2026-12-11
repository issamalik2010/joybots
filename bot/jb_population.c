/*
 * jb_population.c -- Per-level player count configs, automatic map-size
 *                    recommended player count fallback, and debounced dynamic
 *                    backfill when humans join, leave, or go into spectator.
 */

#include "jb_bot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

jb_map_cfg_t jb_map_cfg;

static float jb_pop_next_check = 0.0f;
static int   jb_pop_roster_cursor = 0;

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
    if (!Q_stricmp(tok, "1") || !Q_stricmp(tok, "d") || !Q_stricmp(tok, "dragon") || !Q_stricmp(tok, "dragons"))
        return 1;
    if (!Q_stricmp(tok, "2") || !Q_stricmp(tok, "n") || !Q_stricmp(tok, "nikki") || !Q_stricmp(tok, "nikkis"))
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
        {
            jb_map_cfg.target_players = !Q_stricmp(val, "auto") ? 0 : atoi(val);
        }
        else if (!Q_stricmp(key, "target_per_team") || !Q_stricmp(key, "team_players"))
        {
            jb_map_cfg.target_per_team = !Q_stricmp(val, "auto") ? 0 : atoi(val);
        }
        else if (!Q_stricmp(key, "target_dragons"))
        {
            jb_map_cfg.target_dragons = atoi(val);
        }
        else if (!Q_stricmp(key, "target_nikki"))
        {
            jb_map_cfg.target_nikki = atoi(val);
        }
        else if (!Q_stricmp(key, "skill"))
        {
            jb_map_cfg.skill_override = (float)atof(val);
        }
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

    /* Load global defaults first, then overlay map-specific config if present */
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

static void jb_get_effective_targets(int *out_dm_total, int *out_t1, int *out_t2)
{
    int max_cap = (int)maxclients->value;
    int cvar_min = jb_min_players ? (int)jb_min_players->value : 0;
    int cvar_max = jb_max_players ? (int)jb_max_players->value : 0;

    if (cvar_max > 0 && cvar_max < max_cap)
        max_cap = cvar_max;
    /* Always leave at least 1 open slot if maxclients allows so real players can join! */
    if (max_cap > 2 && max_cap == (int)maxclients->value)
        max_cap -= 1;

    if (teamplay && teamplay->value)
    {
        int per = jb_map_cfg.target_per_team > 0 ? jb_map_cfg.target_per_team : jb_nav.recommended_per_team;
        int t1 = jb_map_cfg.target_dragons > 0 ? jb_map_cfg.target_dragons : per;
        int t2 = jb_map_cfg.target_nikki > 0 ? jb_map_cfg.target_nikki : per;
        if (cvar_min > 0 && (t1 + t2) < cvar_min)
        {
            t1 = (cvar_min + 1) / 2;
            t2 = cvar_min - t1;
        }
        while ((t1 + t2) > max_cap && (t1 > 1 || t2 > 1))
        {
            if (t1 >= t2 && t1 > 1) t1--;
            else if (t2 > 1) t2--;
        }
        *out_dm_total = t1 + t2;
        *out_t1 = t1;
        *out_t2 = t2;
    }
    else
    {
        int dm = jb_map_cfg.target_players > 0 ? jb_map_cfg.target_players : jb_nav.recommended_dm;
        if (cvar_min > 0 && dm < cvar_min) dm = cvar_min;
        if (dm > max_cap) dm = max_cap;
        if (dm < 2) dm = 2;
        *out_dm_total = dm;
        *out_t1 = 0;
        *out_t2 = 0;
    }
}

static qboolean jb_persona_already_in_game(int persona_idx)
{
    int i;
    for (i = 0; i < (int)maxclients->value; i++)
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

static const char *jb_pick_next_bot_name(int desired_team, qboolean *out_pinned)
{
    int i;
    *out_pinned = false;

    /* 1. Honor any map-pinned named bots not yet spawned */
    for (i = 0; i < jb_map_cfg.num_pinned; i++)
    {
        int pidx;
        if (desired_team != 0 && jb_map_cfg.pinned_teams[i] != 0 &&
            jb_map_cfg.pinned_teams[i] != desired_team)
            continue;
        pidx = JB_FindPersonaByName(jb_map_cfg.pinned_names[i]);
        if (pidx >= 0 && !jb_persona_already_in_game(pidx))
        {
            *out_pinned = true;
            return jb_personas[pidx].name;
        }
    }

    /* 2. Draw from the top demo-mined named community personas (cycling smoothly) */
    if (jb_num_personas > 0)
    {
        int k;
        /* Favor top 24 most recognizable regulars first, then the rest of the 48 */
        int pool = jb_num_personas;
        for (k = 0; k < pool; k++)
        {
            int idx = (jb_pop_roster_cursor + k) % pool;
            if (!jb_persona_already_in_game(idx))
            {
                jb_pop_roster_cursor = (idx + 1) % pool;
                return jb_personas[idx].name;
            }
        }
    }

    /* 3. Fall back to generic community bot */
    return "generic";
}

/* Pick the least disruptive bot to disconnect when a real human joins */
static edict_t *jb_pick_bot_to_evict(int prefer_team)
{
    edict_t *best = NULL;
    float best_evict_score = -1e9f;
    int i;

    for (i = 0; i < (int)maxclients->value; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        jb_bot_t *b;
        float sc = 0.0f;

        if (!e->inuse || !e->jb_is_bot || !e->client)
            continue;
        b = JB_GetBot(e);
        if (!b || !b->active)
            continue;

        if (prefer_team > 0 && e->client->pers.team == prefer_team)
            sc += 100.0f;
        if (b->is_generic)
            sc += 50.0f;       /* Disconnect generic bots before named community personas */
        if (!b->pinned)
            sc += 35.0f;       /* Disconnect unpinned bots before map-pinned bots */
        if (e->deadflag)
            sc += 25.0f;       /* Prefer disconnecting a dead bot cleanly */
        if (JB_BotTotalCash(e) >= 100)
            sc -= 60.0f;       /* Avoid kicking a bot mid-extraction with a huge cash bag */

        if (sc > best_evict_score)
        {
            best_evict_score = sc;
            best = e;
        }
    }
    return best;
}

void JB_PopThink(void)
{
    int target_dm = 0, target_t1 = 0, target_t2 = 0;
    float skill_mult = 1.0f;

    if (!jb_enable || jb_enable->value <= 0)
        return;
    if (!jb_autofill || jb_autofill->value <= 0)
        return;
    if (level.intermissiontime || (level.modeset != PUBLIC && level.modeset != MATCH))
        return;
    if (level.time < jb_pop_next_check)
        return;

    /* Debounce ~1.25s between join/leave adjustments so slots never thrash */
    jb_pop_next_check = level.time + 1.25f;

    jb_get_effective_targets(&target_dm, &target_t1, &target_t2);
    if (jb_map_cfg.skill_override > 0.0f)
        skill_mult = jb_map_cfg.skill_override;

    if (teamplay && teamplay->value)
    {
        int h1 = JB_CountActiveHumans(1);
        int h2 = JB_CountActiveHumans(2);
        int b1 = JB_CountBots(1);
        int b2 = JB_CountBots(2);
        int tot1 = h1 + b1;
        int tot2 = h2 + b2;
        int tot_all = tot1 + tot2;
        int target_all = target_t1 + target_t2;

        /* If active humans + bots exceed total target, disconnect one bot from the over-represented side */
        if (tot_all > target_all && (b1 + b2) > 0)
        {
            int pref_team = (tot1 > target_t1 && b1 > 0) ? 1 : ((tot2 > target_t2 && b2 > 0) ? 2 : ((tot1 >= tot2 && b1 > 0) ? 1 : 2));
            edict_t *ev = jb_pick_bot_to_evict(pref_team);
            if (ev)
            {
                JB_RemoveBot(ev->client->pers.netname);
                return;
            }
        }

        /* Also keep team sizes balanced when humans stack one side */
        if (tot1 > target_t1 && b1 > 0 && tot2 < target_t2)
        {
            edict_t *ev = jb_pick_bot_to_evict(1);
            if (ev)
            {
                JB_SetBotTeam(ev->client->pers.netname, 2);
                return;
            }
        }
        if (tot2 > target_t2 && b2 > 0 && tot1 < target_t1)
        {
            edict_t *ev = jb_pick_bot_to_evict(2);
            if (ev)
            {
                JB_SetBotTeam(ev->client->pers.netname, 1);
                return;
            }
        }

        /* Backfill missing slots on whichever team is further below target */
        if (tot1 < target_t1 || tot2 < target_t2)
        {
            int need1 = target_t1 - tot1;
            int need2 = target_t2 - tot2;
            int team = (need1 >= need2) ? 1 : 2;
            qboolean pinned = false;
            const char *bname = jb_pick_next_bot_name(team, &pinned);
            JB_SpawnBot(bname, team, skill_mult, pinned);
        }
    }
    else
    {
        int humans = JB_CountActiveHumans(0);
        int bots = JB_CountBots(0);
        int total = humans + bots;

        if (total > target_dm && bots > 0)
        {
            edict_t *ev = jb_pick_bot_to_evict(0);
            if (ev)
                JB_RemoveBot(ev->client->pers.netname);
        }
        else if (total < target_dm)
        {
            qboolean pinned = false;
            const char *bname = jb_pick_next_bot_name(0, &pinned);
            JB_SpawnBot(bname, 0, skill_mult, pinned);
        }
    }
}

void JB_PopPrintStatus(void)
{
    int tdm = 0, t1 = 0, t2 = 0;
    int i;
    jb_get_effective_targets(&tdm, &t1, &t2);
    gi.dprintf("=== Joybots Status (map=%s mode=%s) ===\n",
               jb_nav.mapname,
               (teamplay && teamplay->value) ? "TEAM/BAGMAN" : "DEATHMATCH");
    gi.dprintf("  Targets: total=%d (Dragons=%d Nikki=%d) | Active humans: total=%d (D=%d N=%d) | Bots: total=%d (D=%d N=%d)\n",
               tdm, t1, t2,
               JB_CountActiveHumans(0), JB_CountActiveHumans(1), JB_CountActiveHumans(2),
               JB_CountBots(0), JB_CountBots(1), JB_CountBots(2));
    {
        int disc = 0, air_n = 0, jump_n = 0, jump_e = 0, j;
        for (i = 0; i < jb_nav.num_items; i++)
            if (jb_nav.items[i].discovered) disc++;
        if (jb_nav.nodes)
        {
            for (i = 0; i < jb_nav.num_nodes; i++)
            {
                if (jb_nav.nodes[i].type == JB_NODE_AIR) air_n++;
                else if (jb_nav.nodes[i].type == JB_NODE_JUMP) jump_n++;
                for (j = 0; j < jb_nav.nodes[i].num_edges; j++)
                    if (jb_nav.nodes[i].edges[j].move_type == JB_EDGE_JUMP) jump_e++;
            }
        }
        gi.dprintf("  Map Knowledge: %d nodes (cap=%d jump=%d air=%d jump_edges=%d), %d fixtures (%d discovered), auto_dm=%d, auto_per_team=%d\n",
                   jb_nav.num_nodes, jb_nav.cap_nodes, jump_n, air_n, jump_e, jb_nav.num_items,
                   disc, jb_nav.recommended_dm, jb_nav.recommended_per_team);
    }
    for (i = 0; i < (int)maxclients->value; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        jb_bot_t *b;
        if (!e->inuse || !e->jb_is_bot || !e->client)
            continue;
        b = JB_GetBot(e);
        if (!b) continue;
        gi.dprintf("  [slot %2d] %-14s team=%d role=%d goal=%d hp=%3d arm=%3d cash=$%d+%d frags=%d dep=$%d stole=$%d moved=%.0fu stuck=%d spin=%d hmg=%d cool=%d\n",
                   i, e->client->pers.netname, e->client->pers.team,
                   b->bm_role, b->goal_type, e->health, JB_BotArmorTotal(e),
                   e->client->pers.currentcash, e->client->pers.bagcash,
                   e->client->resp.score, e->client->resp.deposited, e->client->resp.stole,
                   b->total_dist_moved, b->total_stuck_recoveries, b->total_spin_breaks,
                   JB_BotHasHMG(e) ? 1 : 0, JB_BotHasHMGCooling(e) ? 1 : 0);
    }
    for (i = 0; i < (int)maxclients->value; i++)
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
                   e->client->chasemode,
                   e->client->pov,
                   (e->client->ps.pmove.pm_flags & PMF_CHASECAM) ? 1 : 0);
    }
}
