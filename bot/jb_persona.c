/*
 * jb_persona.c -- Loads demo-mined player personas (.jbp), synthesizes
 *                 generic community bots, and drives context-triggered taunts.
 */

#include "jb_bot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

jb_persona_t    jb_personas[JB_MAX_PERSONAS];
int             jb_num_personas = 0;
jb_persona_t    jb_generic_persona;

static float    jb_last_global_chat_time = 0.0f;

static const char *jb_generic_names[] = {
    "Thug", "Blunt", "Lamont", "Fingers", "BigWillie", "Louie",
    "Lenny", "Heilman", "Moker", "Runt", "Slug", "Stacy",
    "Vasquez", "Carl", "Carly", "Buster"
};

static const char *jb_generic_models[] = {
    "male_thug", "male_thug", "female_chick", "male_runt"
};

static const char *jb_generic_heads_thug[] = { "009", "010", "018", "024", "025", "029", "046", "051", "113", "122" };
static const char *jb_generic_heads_chick[] = { "005", "018", "059", "080" };
static const char *jb_generic_heads_runt[] = { "003", "021", "043", "120", "121" };

static void jb_trim(char *s)
{
    int len;
    char *start = s;
    while (*start && (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n'))
        start++;
    if (start != s)
        memmove(s, start, strlen(start) + 1);
    len = (int)strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n'))
        s[--len] = '\0';
}

static void jb_set_default_persona(jb_persona_t *p)
{
    int i;
    memset(p, 0, sizeof(*p));
    strcpy(p->name, "Thug");
    strcpy(p->slug, "generic_profile");
    strcpy(p->model, "male_thug");
    strcpy(p->skin_dm, "male_thug/009 019 017");
    strcpy(p->skin_dragons, "male_thug/009 091 058");
    strcpy(p->skin_nikki, "male_thug/009 031 031");

    p->skill = 1.0f;
    p->aggression = 0.55f;
    p->retreat_hp = 42.0f;
    p->engage_dist = 460.0f;
    p->burst_discipline = 0.45f;
    p->strafe_freq = 0.90f;
    p->jump_rate = 0.22f;
    p->crouch_rate = 0.14f;
    p->move_pace = 1.00f;
    p->aim_turn_speed = 310.0f;
    p->flick_bias = 0.45f;
    p->hmg_priority = 1.85f;

    p->w_dm[JB_W_HMG] = 0.36f; p->w_dm[JB_W_TOMMY] = 0.24f; p->w_dm[JB_W_SHOTGUN] = 0.18f;
    p->w_dm[JB_W_BAZOOKA] = 0.10f; p->w_dm[JB_W_FLAME] = 0.04f; p->w_dm[JB_W_PISTOL] = 0.05f;
    p->w_dm[JB_W_GRENADE] = 0.02f; p->w_dm[JB_W_PIPE] = 0.01f;
    for (i = 0; i < JB_W_COUNT; i++)
        p->w_bm[i] = p->w_dm[i];

    p->dist_shotgun = 260.0f;
    p->dist_tommy = 460.0f;
    p->dist_hmg = 560.0f;
    p->dist_bazooka = 480.0f;

    p->dm_aggression = 0.60f;
    p->dm_roam_bias = 0.65f;
    p->dm_item_greed = 0.82f;
    p->dm_third_party = 0.62f;

    p->bm_role_runner = 0.28f;
    p->bm_role_raider = 0.22f;
    p->bm_role_defender = 0.25f;
    p->bm_role_slayer = 0.25f;
    p->bm_deposit_threshold = 80.0f;
    p->bm_deposit_greedy = 170.0f;
    p->bm_carrier_caution = 0.68f;
    p->bm_safe_defense = 0.72f;
    p->chat_rate = 0.8f;
}

static void jb_add_taunt(jb_persona_t *p, int cat, const char *line)
{
    int idx;
    if (cat < 0 || cat >= JB_T_COUNT || !line || !line[0])
        return;
    idx = p->taunt_counts[cat];
    if (idx >= JB_MAX_TAUNTS_PER_CAT)
        return;
    strncpy(p->taunts[cat][idx], line, JB_MAX_TAUNT_LEN - 1);
    p->taunts[cat][idx][JB_MAX_TAUNT_LEN - 1] = '\0';
    p->taunt_counts[cat]++;
}

static void jb_add_rival_taunt(jb_persona_t *p, qboolean is_kill, const char *val)
{
    const char *sep;
    char slug[32], msg[JB_MAX_TAUNT_LEN];
    size_t slen;

    if (!p || !val || p->num_rivals >= JB_MAX_RIVAL_TAUNTS)
        return;
    sep = strchr(val, '|');
    if (!sep)
        return;
    slen = (size_t)(sep - val);
    if (slen >= sizeof(slug)) slen = sizeof(slug) - 1;
    memcpy(slug, val, slen);
    slug[slen] = '\0';
    jb_trim(slug);

    strncpy(msg, sep + 1, sizeof(msg) - 1);
    msg[sizeof(msg) - 1] = '\0';
    jb_trim(msg);

    if (!slug[0] || !msg[0])
        return;

    strncpy(p->rivals[p->num_rivals].target_slug, slug, sizeof(p->rivals[p->num_rivals].target_slug) - 1);
    p->rivals[p->num_rivals].is_kill = is_kill;
    strncpy(p->rivals[p->num_rivals].msg, msg, JB_MAX_TAUNT_LEN - 1);
    p->num_rivals++;
}

static qboolean jb_load_jbp_file(const char *path, jb_persona_t *p)
{
    FILE *f;
    char line[256];

    f = fopen(path, "r");
    if (!f)
        return false;

    jb_set_default_persona(p);

    while (fgets(line, sizeof(line), f))
    {
        char *eq, *k, *v;
        jb_trim(line);
        if (!line[0] || line[0] == '#' || (line[0] == '/' && line[1] == '/'))
            continue;
        eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = '\0';
        k = line;
        v = eq + 1;
        jb_trim(k);
        jb_trim(v);
        if (!k[0] || !v[0])
            continue;

        if (!strcmp(k, "name"))                 strncpy(p->name, v, sizeof(p->name) - 1);
        else if (!strcmp(k, "slug"))            strncpy(p->slug, v, sizeof(p->slug) - 1);
        else if (!strcmp(k, "model"))           strncpy(p->model, v, sizeof(p->model) - 1);
        else if (!strcmp(k, "skin_dm"))         strncpy(p->skin_dm, v, sizeof(p->skin_dm) - 1);
        else if (!strcmp(k, "skin_dragons"))    strncpy(p->skin_dragons, v, sizeof(p->skin_dragons) - 1);
        else if (!strcmp(k, "skin_nikki"))      strncpy(p->skin_nikki, v, sizeof(p->skin_nikki) - 1);
        else if (!strcmp(k, "skill"))           p->skill = (float)atof(v);
        else if (!strcmp(k, "aggression"))      p->aggression = (float)atof(v);
        else if (!strcmp(k, "retreat_hp"))      p->retreat_hp = (float)atof(v);
        else if (!strcmp(k, "engage_dist"))     p->engage_dist = (float)atof(v);
        else if (!strcmp(k, "burst_discipline")) p->burst_discipline = (float)atof(v);
        else if (!strcmp(k, "strafe_freq"))     p->strafe_freq = (float)atof(v);
        else if (!strcmp(k, "jump_rate"))       p->jump_rate = (float)atof(v);
        else if (!strcmp(k, "crouch_rate"))     p->crouch_rate = (float)atof(v);
        else if (!strcmp(k, "move_pace"))       p->move_pace = (float)atof(v);
        else if (!strcmp(k, "aim_turn_speed"))  p->aim_turn_speed = (float)atof(v);
        else if (!strcmp(k, "flick_bias"))      p->flick_bias = (float)atof(v);
        else if (!strcmp(k, "hmg_priority"))    p->hmg_priority = (float)atof(v);
        else if (!strcmp(k, "dm_w_hmg"))            p->w_dm[JB_W_HMG] = (float)atof(v);
        else if (!strcmp(k, "dm_w_tommy"))          p->w_dm[JB_W_TOMMY] = (float)atof(v);
        else if (!strcmp(k, "dm_w_shotgun"))        p->w_dm[JB_W_SHOTGUN] = (float)atof(v);
        else if (!strcmp(k, "dm_w_bazooka"))        p->w_dm[JB_W_BAZOOKA] = (float)atof(v);
        else if (!strcmp(k, "dm_w_flamethrower"))   p->w_dm[JB_W_FLAME] = (float)atof(v);
        else if (!strcmp(k, "dm_w_pistol"))         p->w_dm[JB_W_PISTOL] = (float)atof(v);
        else if (!strcmp(k, "dm_w_grenade"))        p->w_dm[JB_W_GRENADE] = (float)atof(v);
        else if (!strcmp(k, "dm_w_pipe"))           p->w_dm[JB_W_PIPE] = (float)atof(v);
        else if (!strcmp(k, "bm_w_hmg"))            p->w_bm[JB_W_HMG] = (float)atof(v);
        else if (!strcmp(k, "bm_w_tommy"))          p->w_bm[JB_W_TOMMY] = (float)atof(v);
        else if (!strcmp(k, "bm_w_shotgun"))        p->w_bm[JB_W_SHOTGUN] = (float)atof(v);
        else if (!strcmp(k, "bm_w_bazooka"))        p->w_bm[JB_W_BAZOOKA] = (float)atof(v);
        else if (!strcmp(k, "bm_w_flamethrower"))   p->w_bm[JB_W_FLAME] = (float)atof(v);
        else if (!strcmp(k, "bm_w_pistol"))         p->w_bm[JB_W_PISTOL] = (float)atof(v);
        else if (!strcmp(k, "bm_w_grenade"))        p->w_bm[JB_W_GRENADE] = (float)atof(v);
        else if (!strcmp(k, "bm_w_pipe"))           p->w_bm[JB_W_PIPE] = (float)atof(v);
        else if (!strcmp(k, "dist_shotgun"))        p->dist_shotgun = (float)atof(v);
        else if (!strcmp(k, "dist_tommy"))          p->dist_tommy = (float)atof(v);
        else if (!strcmp(k, "dist_hmg"))            p->dist_hmg = (float)atof(v);
        else if (!strcmp(k, "dist_bazooka"))        p->dist_bazooka = (float)atof(v);
        else if (!strcmp(k, "dm_aggression"))       p->dm_aggression = (float)atof(v);
        else if (!strcmp(k, "dm_roam_bias"))        p->dm_roam_bias = (float)atof(v);
        else if (!strcmp(k, "dm_item_greed"))       p->dm_item_greed = (float)atof(v);
        else if (!strcmp(k, "dm_third_party"))      p->dm_third_party = (float)atof(v);
        else if (!strcmp(k, "bm_role_runner"))      p->bm_role_runner = (float)atof(v);
        else if (!strcmp(k, "bm_role_raider"))      p->bm_role_raider = (float)atof(v);
        else if (!strcmp(k, "bm_role_defender"))    p->bm_role_defender = (float)atof(v);
        else if (!strcmp(k, "bm_role_slayer"))      p->bm_role_slayer = (float)atof(v);
        else if (!strcmp(k, "bm_deposit_threshold")) p->bm_deposit_threshold = (float)atof(v);
        else if (!strcmp(k, "bm_deposit_greedy"))   p->bm_deposit_greedy = (float)atof(v);
        else if (!strcmp(k, "bm_carrier_caution"))  p->bm_carrier_caution = (float)atof(v);
        else if (!strcmp(k, "bm_safe_defense"))     p->bm_safe_defense = (float)atof(v);
        else if (!strcmp(k, "chat_rate"))           p->chat_rate = (float)atof(v);
        else if (!strcmp(k, "map_zone") && p->num_zones < JB_MAX_MAP_ZONES)
        {
            jb_map_zone_t *mz = &p->zones[p->num_zones];
            if (sscanf(v, "%31s %f %f %f", mz->mapname, &mz->x, &mz->y, &mz->weight) == 4)
                p->num_zones++;
        }
        else if (!strcmp(k, "taunt_kill"))      jb_add_taunt(p, JB_T_KILL, v);
        else if (!strcmp(k, "taunt_multikill")) jb_add_taunt(p, JB_T_MULTIKILL, v);
        else if (!strcmp(k, "taunt_death"))     jb_add_taunt(p, JB_T_DEATH, v);
        else if (!strcmp(k, "taunt_steal"))     jb_add_taunt(p, JB_T_STEAL, v);
        else if (!strcmp(k, "taunt_deposit"))   jb_add_taunt(p, JB_T_DEPOSIT, v);
        else if (!strcmp(k, "taunt_raided"))    jb_add_taunt(p, JB_T_RAIDED, v);
        else if (!strcmp(k, "taunt_join"))        jb_add_taunt(p, JB_T_JOIN, v);
        else if (!strcmp(k, "taunt_gg"))          jb_add_taunt(p, JB_T_GG, v);
        else if (!strcmp(k, "taunt_teams"))       jb_add_taunt(p, JB_T_TEAMS, v);
        else if (!strcmp(k, "taunt_rival_death")) jb_add_rival_taunt(p, false, v);
        else if (!strcmp(k, "taunt_rival_kill"))  jb_add_rival_taunt(p, true, v);
    }

    fclose(f);
    p->loaded = true;
    return true;
}

void JB_LoadAllPersonas(void)
{
    cvar_t *gd = gi.cvar("game", "", 0);
    const char *gamedir = (gd && gd->string && gd->string[0]) ? gd->string : "joybots";
    char path[MAX_QPATH], line[128];
    FILE *f;

    jb_num_personas = 0;
    jb_set_default_persona(&jb_generic_persona);
    jb_generic_persona.is_generic = true;
    jb_generic_persona.loaded = true;

    Com_sprintf(path, sizeof(path), "%s/personas/generic_profile.jbp", gamedir);
    if (jb_load_jbp_file(path, &jb_generic_persona))
        jb_generic_persona.is_generic = true;

    Com_sprintf(path, sizeof(path), "%s/personas/roster.cfg", gamedir);
    f = fopen(path, "r");
    if (!f)
    {
        gi.dprintf("Joybots: no persona roster found at %s (generic bots only)\n", path);
        return;
    }

    while (fgets(line, sizeof(line), f) && jb_num_personas < JB_MAX_PERSONAS)
    {
        char ppath[MAX_QPATH];
        jb_trim(line);
        if (!line[0] || line[0] == '#' || (line[0] == '/' && line[1] == '/'))
            continue;
        Com_sprintf(ppath, sizeof(ppath), "%s/personas/%s.jbp", gamedir, line);
        if (jb_load_jbp_file(ppath, &jb_personas[jb_num_personas]))
        {
            jb_personas[jb_num_personas].is_generic = false;
            jb_num_personas++;
        }
    }
    fclose(f);
    gi.dprintf("Joybots: loaded %d demo-mined player personas (+ generic profile)\n", jb_num_personas);
}

int JB_FindPersonaByName(const char *name)
{
    int i;
    const char *clean = name;
    unsigned char pfx;
    if (!name || !name[0])
        return -1;
    /* Allow matching with or without the bot prefix byte (raw or 7-bit base) */
    pfx = JB_GetBotPrefixByte();
    if ((unsigned char)clean[0] == pfx || (unsigned char)clean[0] == (pfx & 0x7Fu) || (unsigned char)clean[0] >= 128)
        clean++;

    for (i = 0; i < jb_num_personas; i++)
    {
        if (Q_stricmp(jb_personas[i].name, clean) == 0 ||
            Q_stricmp(jb_personas[i].slug, clean) == 0)
            return i;
    }
    /* Partial prefix match fallback (e.g. "sv jb_add joy" -> Joyeuse) */
    for (i = 0; i < jb_num_personas; i++)
    {
        if (Q_strncasecmp(jb_personas[i].name, clean, (int)strlen(clean)) == 0)
            return i;
    }
    return -1;
}

void JB_InitGenericProfile(jb_persona_t *out, char *name_out, size_t name_cap, int seed)
{
    int n_names = (int)(sizeof(jb_generic_names) / sizeof(jb_generic_names[0]));
    int n_models = (int)(sizeof(jb_generic_models) / sizeof(jb_generic_models[0]));
    const char *model, *head;
    float j1, j2;

    *out = jb_generic_persona;
    out->is_generic = true;

    /* Pick a classic Kingpin generic name not currently in use */
    {
        int i, k;
        const char *chosen = jb_generic_names[abs(seed) % n_names];
        for (k = 0; k < n_names; k++)
        {
            const char *cand = jb_generic_names[(abs(seed) + k) % n_names];
            char formatted[32];
            qboolean taken = false;
            JB_FormatBotName(cand, formatted, sizeof(formatted));
            for (i = 0; i < (int)maxclients->value; i++)
            {
                edict_t *e = g_edicts + 1 + i;
                if (e->inuse && e->client && Q_stricmp(e->client->pers.netname, formatted) == 0)
                {
                    taken = true;
                    break;
                }
            }
            if (!taken)
            {
                chosen = cand;
                break;
            }
        }
        strncpy(out->name, chosen, sizeof(out->name) - 1);
        strncpy(name_out, chosen, name_cap - 1);
        name_out[name_cap - 1] = '\0';
    }

    model = jb_generic_models[abs(seed * 7 + 3) % n_models];
    strncpy(out->model, model, sizeof(out->model) - 1);
    if (!strcmp(model, "female_chick"))
    {
        head = jb_generic_heads_chick[abs(seed) % 4];
        Com_sprintf(out->skin_dm, sizeof(out->skin_dm), "female_chick/%s %s %s", head, head, head);
        Com_sprintf(out->skin_dragons, sizeof(out->skin_dragons), "female_chick/%s 058 056", head);
        Com_sprintf(out->skin_nikki, sizeof(out->skin_nikki), "female_chick/%s 032 033", head);
    }
    else if (!strcmp(model, "male_runt"))
    {
        head = jb_generic_heads_runt[abs(seed) % 5];
        Com_sprintf(out->skin_dm, sizeof(out->skin_dm), "male_runt/%s %s %s", head, head, head);
        Com_sprintf(out->skin_dragons, sizeof(out->skin_dragons), "male_runt/%s 056 058", head);
        Com_sprintf(out->skin_nikki, sizeof(out->skin_nikki), "male_runt/%s 030 031", head);
    }
    else
    {
        head = jb_generic_heads_thug[abs(seed) % 10];
        Com_sprintf(out->skin_dm, sizeof(out->skin_dm), "male_thug/%s 019 017", head);
        Com_sprintf(out->skin_dragons, sizeof(out->skin_dragons), "male_thug/%s 091 058", head);
        Com_sprintf(out->skin_nikki, sizeof(out->skin_nikki), "male_thug/%s 031 031", head);
    }

    /* Subtle realistic variation around community median + Kingpin best practices */
    j1 = crandom() * 0.14f;
    j2 = crandom() * 0.12f;
    out->skill = jb_generic_persona.skill + j1;
    if (out->skill < 0.70f) out->skill = 0.70f;
    if (out->skill > 1.35f) out->skill = 1.35f;
    out->aggression = jb_generic_persona.aggression + j2;
    if (out->aggression < 0.25f) out->aggression = 0.25f;
    if (out->aggression > 0.85f) out->aggression = 0.85f;
    out->bm_deposit_threshold = jb_generic_persona.bm_deposit_threshold + crandom() * 35.0f;
    if (out->bm_deposit_threshold < 40.0f) out->bm_deposit_threshold = 40.0f;
}

const char *JB_GetPersonaSkin(const jb_persona_t *p, int team)
{
    if (!p)
        return "male_thug/009 019 017";
    if (teamplay->value)
    {
        if (team == 1 && p->skin_dragons[0])
            return p->skin_dragons;
        if (team == 2 && p->skin_nikki[0])
            return p->skin_nikki;
    }
    return p->skin_dm[0] ? p->skin_dm : "male_thug/009 019 017";
}

/* =========================================================================
 * Strictly Situational Authentic Taunts & Chat (Zero Random Banter!)
 * ========================================================================= */
void JB_QueueTaunt(edict_t *bot_ent, int category, float chance_mult)
{
    jb_bot_t *b = JB_GetBot(bot_ent);
    int cnt, pick;
    float base_prob, prob;

    if (!b || !jb_chat || jb_chat->value <= 0)
        return;
    if (category < 0 || category >= JB_T_COUNT)
        return;
    if (b->pending_chat_msg[0])
        return;
    if (category != JB_T_GG && level.time < b->next_chat_time)
        return;
    if (category != JB_T_GG && level.time < jb_last_global_chat_time + 4.5f)
        return;

    /* Respect quiet players' authentic chat rate (everyone still says "gg" at match end!) */
    if (b->profile.chat_rate < 0.12f && category != JB_T_GG && category != JB_T_TEAMS)
        return;

    cnt = b->profile.taunt_counts[category];
    if (cnt <= 0)
    {
        /* Strictly situational: if this persona has no verified lines for this trigger, stay quiet!
         * Only match-end GG gets a universal "gg" fallback just like real Kingpin lobbies. */
        if (category == JB_T_GG)
        {
            if (random() <= 0.78f)
            {
                strcpy(b->pending_chat_msg, "gg");
                b->pending_chat_time = level.time + 0.6f + random() * 2.6f;
            }
        }
        return;
    }

    if (category == JB_T_GG)
    {
        /* Match end: almost everyone chimes in with their real GG line, naturally staggered! */
        prob = 0.80f * chance_mult;
        if (prob > 0.92f) prob = 0.92f;
        if (random() > prob)
            return;
        pick = rand() % cnt;
        strncpy(b->pending_chat_msg, b->profile.taunts[category][pick], JB_MAX_TAUNT_LEN - 1);
        b->pending_chat_msg[JB_MAX_TAUNT_LEN - 1] = '\0';
        b->pending_chat_time = level.time + 0.5f + random() * 2.8f;
        return;
    }

    /* Probability scales naturally with player's actual chats_per_10min */
    base_prob = (b->profile.chat_rate / 6.0f) * 0.34f;
    if (category == JB_T_TEAMS)
        base_prob = 0.65f;
    else if (category == JB_T_MULTIKILL || category == JB_T_STEAL)
        base_prob *= 1.55f;
    prob = base_prob * chance_mult;
    if (prob > 0.75f) prob = 0.75f;
    if (random() > prob)
        return;

    pick = rand() % cnt;
    if (cnt > 1 && pick == b->last_taunt_idx[category])
        pick = (pick + 1) % cnt;
    b->last_taunt_idx[category] = pick;

    strncpy(b->pending_chat_msg, b->profile.taunts[category][pick], JB_MAX_TAUNT_LEN - 1);
    b->pending_chat_msg[JB_MAX_TAUNT_LEN - 1] = '\0';
    /* Realistic human typing delay (0.8s .. 2.1s) */
    b->pending_chat_time = level.time + 0.8f + random() * 1.3f;
    b->next_chat_time = level.time + 14.0f + (18.0f / (b->profile.chat_rate + 0.4f));
}

static qboolean jb_resolve_entity_slug(const edict_t *ent, char *out, size_t cap)
{
    jb_bot_t *ob;
    int pidx;
    if (!ent || !ent->inuse || !ent->client)
        return false;
    ob = JB_GetBot(ent);
    if (ob && ob->profile.slug[0] && !ob->is_generic)
    {
        strncpy(out, ob->profile.slug, cap - 1);
        out[cap - 1] = '\0';
        return true;
    }
    pidx = JB_FindPersonaByName(ent->client->pers.netname);
    if (pidx >= 0)
    {
        strncpy(out, jb_personas[pidx].slug, cap - 1);
        out[cap - 1] = '\0';
        return true;
    }
    return false;
}

void JB_QueueRivalTaunt(edict_t *bot_ent, edict_t *other_ent, qboolean is_kill, float chance_mult)
{
    jb_bot_t *b = JB_GetBot(bot_ent);
    char target_slug[32];
    int matches[JB_MAX_RIVAL_TAUNTS];
    int n_match = 0, i, pick;
    float prob;

    if (!b || !other_ent || !jb_chat || jb_chat->value <= 0)
        return;
    if (b->profile.num_rivals <= 0)
        return;
    if (b->pending_chat_msg[0] || level.time < b->next_chat_time)
        return;
    if (level.time < jb_last_global_chat_time + 4.0f)
        return;
    if (!jb_resolve_entity_slug(other_ent, target_slug, sizeof(target_slug)))
        return;

    for (i = 0; i < b->profile.num_rivals; i++)
    {
        if (b->profile.rivals[i].is_kill == is_kill &&
            Q_stricmp(b->profile.rivals[i].target_slug, target_slug) == 0)
        {
            matches[n_match++] = i;
        }
    }
    if (n_match <= 0)
        return;

    prob = (0.35f + (b->profile.chat_rate / 10.0f) * 0.35f) * chance_mult;
    if (prob > 0.75f) prob = 0.75f;
    if (random() > prob)
        return;

    pick = matches[rand() % n_match];
    strncpy(b->pending_chat_msg, b->profile.rivals[pick].msg, JB_MAX_TAUNT_LEN - 1);
    b->pending_chat_msg[JB_MAX_TAUNT_LEN - 1] = '\0';
    b->pending_chat_time = level.time + 0.8f + random() * 1.2f;
    b->next_chat_time = level.time + 22.0f + (18.0f / (b->profile.chat_rate + 0.4f));
}

void JB_ResetChatTimers(void)
{
    jb_last_global_chat_time = 0.0f;
}

void JB_PumpChat(edict_t *bot_ent, jb_bot_t *b)
{
    float min_spacing;
    if (!b || !b->pending_chat_msg[0])
        return;
    if (level.time < b->pending_chat_time)
        return;
    min_spacing = level.intermissiontime ? 0.35f : 2.5f;
    if (jb_chat && jb_chat->value > 0 && level.time >= jb_last_global_chat_time + min_spacing)
    {
        JB_Say(bot_ent, b->pending_chat_msg);
        jb_last_global_chat_time = level.time;
        b->pending_chat_msg[0] = '\0';
    }
    else if (!level.intermissiontime)
    {
        b->pending_chat_msg[0] = '\0';
    }
}
