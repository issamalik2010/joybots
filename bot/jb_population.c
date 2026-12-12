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
        if (!e->inuse || game.clients[i].pers.spectator != PLAYING ||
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
    /* Reserve 1 open slot on an empty dedicated server so the first joining human never
     * has to evict a bot. Once humans are playing (or on a local listen server where the
     * host is already in-game), allow all non-spectator slots to fill cleanly (e.g. full
     * 4v4 at maxclients=8 instead of clamping down to 3v3!). */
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

        /* Normalize any explicit per-team overrides to a symmetric target so autofill
         * NEVER intentionally targets lopsided teams (e.g. 3v4 or 5v2). */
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

        /* Clamp symmetrically so Dragons target ALWAYS equals Nikki target!
         * E.g. on maxclients=8 (max_cap=7), 4v4 clamps cleanly to 3v3 rather than 3v4. */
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

/* Pick the least disruptive bot to disconnect/move; strictly filters team when require_team > 0! */
static edict_t *jb_pick_bot_to_evict(int require_team)
{
    edict_t *best = NULL;
    float best_evict_score = -1e9f;
    int i, mc = jb_pop_max_clients();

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

        if (b->is_generic)
            sc += 50.0f;       /* Disconnect generic bots before named community personas */
        if (!b->pinned)
            sc += 35.0f;       /* Disconnect unpinned bots before map-pinned bots */
        if (e->deadflag)
            sc += 25.0f;       /* Prefer disconnecting/swapping a dead bot cleanly */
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
        int max_cap = jb_pop_max_cap();
        int desired_per = target_t1;
        int guard;

        /* If humans stack one team above the map's default per-team target, raise desired_per
         * to match the larger human side rather than evicting bots from the opposing team. */
        if (h1 > desired_per) desired_per = h1;
        if (h2 > desired_per) desired_per = h2;

        /* PHASE 1 (ZERO DEBOUNCE — EVERY SERVER FRAME):
         * Enforce strict |Dragons - Nikki| <= 1 (and Dragons == Nikki whenever total is even)
         * immediately on human team switches, multi-human joins, or simultaneous leaves. */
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
                /* Atomic team swap (e.g. 5v3 -> 4v4 in a single move when a human switches teams!) */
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

        /* PHASE 2 (DEBOUNCED): Smoothly converge balanced teams toward desired_per v desired_per
         * without EVER violating |tot1 - tot2| <= 1. */
        if (level.time < jb_pop_next_check)
            return;

        /* 2a. Evict excess bots strictly from a team that is >= the other team */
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

        /* 2b. Backfill missing slots strictly on the smaller team (or equal team below target) */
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

    gi.dprintf("=== Joybots Status (map=%s mode=%s) ===\n",
               jb_nav.mapname,
               (teamplay && teamplay->value) ? "TEAM/BAGMAN" : "DEATHMATCH");
    gi.dprintf("  Targets: total=%d (Dragons=%d Nikki=%d) | Active humans: total=%d (D=%d N=%d) | Bots: total=%d (D=%d N=%d) | cnct_slots=%d\n",
               tdm, t1, t2,
               JB_CountActiveHumans(0), JB_CountActiveHumans(1), JB_CountActiveHumans(2),
               JB_CountBots(0), JB_CountBots(1), JB_CountBots(2),
               cnct_slots);
    {
        int disc = 0, air_n = 0, jump_n = 0, jump_e = 0, j;
        int tot_doors = 0, tot_switches = 0, tot_pads = 0, tot_denials = 0;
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
        }
        gi.dprintf("  Map Knowledge: %d nodes (cap=%d jump=%d air=%d jump_edges=%d), %d fixtures (%d discovered), auto_dm=%d, auto_per_team=%d\n",
                   jb_nav.num_nodes, jb_nav.cap_nodes, jump_n, air_n, jump_e, jb_nav.num_items,
                   disc, jb_nav.recommended_dm, jb_nav.recommended_per_team);
        gi.dprintf("  Mechanics: safes=%d push_pads=%d | doors_activated=%d switches_activated=%d jump_pads_used=%d door_denials=%d\n",
                   jb_nav.num_safes, jb_nav.num_push_pads,
                   tot_doors, tot_switches, tot_pads, tot_denials);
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
        gi.dprintf("  [slot %2d] %-14s team=%d role=%d goal=%d hp=%3d arm=%3d cash=$%d+%d frags=%d dep=$%d stole=$%d moved=%.0fu stuck=%d spin=%d hmg=%d cool=%d active_s=%.1f stuck_sec=%.2f cruise_s=%.1f yaw_avg=%.1f yaw_max=%.1f yaw_rev=%d yaw_rev_rate=%.2f pitch_avg=%.1f goal_switches=%d doors=%d switches=%d jump_pads=%d denials=%d\n",
                   i, e->client->pers.netname, e->client->pers.team,
                   b->bm_role, b->goal_type, e->health, JB_BotArmorTotal(e),
                   e->client->pers.currentcash, e->client->pers.bagcash,
                   e->client->resp.score, e->client->resp.deposited, e->client->resp.stole,
                   b->total_dist_moved, b->total_stuck_recoveries, b->total_spin_breaks,
                   JB_BotHasHMG(e) ? 1 : 0, JB_BotHasHMGCooling(e) ? 1 : 0,
                   b->active_time, b->stuck_seconds, b->cruise_time,
                   yaw_avg, b->cruise_yaw_rate_max, b->cruise_yaw_reversals,
                   yaw_rev_rate, pitch_avg, b->goal_switches,
                   b->doors_activated, b->switches_activated,
                   b->jump_pads_used, b->door_denials);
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
                   e->client->chasemode,
                   e->client->pov,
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
