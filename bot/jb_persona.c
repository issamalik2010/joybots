/*
 * jb_persona.c -- Loads demo-mined player personas (.jbp), synthesizes
 *                 generic community bots, computes natural short nicknames,
 *                 and drives strictly condition-gated situational taunts.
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

static float jb_clampf(float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/* =========================================================================
 * Condition-Tag Parsing ([tag] prefix on .jbp taunt entries)
 * ========================================================================= */
unsigned short JB_ParseTauntCondTags(const char *raw, char *clean_out, size_t clean_cap)
{
    unsigned short mask = JB_TC_ANY;
    const char *p = raw;

    if (!raw || !clean_out || clean_cap == 0)
        return JB_TC_ANY;

    while (*p == ' ' || *p == '\t')
        p++;

    while (*p == '[')
    {
        const char *end = strchr(p + 1, ']');
        char tag[32];
        size_t len;
        if (!end)
            break;
        len = (size_t)(end - (p + 1));
        if (len == 0 || len >= sizeof(tag))
            break;
        memcpy(tag, p + 1, len);
        tag[len] = '\0';

        if (!Q_stricmp(tag, "weap_grenade") || !Q_stricmp(tag, "weap:grenade"))      mask |= JB_TC_WEAP_GRENADE;
        else if (!Q_stricmp(tag, "weap_flame") || !Q_stricmp(tag, "weap:flame"))     mask |= JB_TC_WEAP_FLAME;
        else if (!Q_stricmp(tag, "weap_rocket") || !Q_stricmp(tag, "weap:rocket"))   mask |= JB_TC_WEAP_ROCKET;
        else if (!Q_stricmp(tag, "weap_shotgun") || !Q_stricmp(tag, "weap:shotgun")) mask |= JB_TC_WEAP_SHOTGUN;
        else if (!Q_stricmp(tag, "ambush_camp"))    mask |= JB_TC_AMBUSH_CAMP;
        else if (!Q_stricmp(tag, "dominated"))      mask |= JB_TC_DOMINATED;
        else if (!Q_stricmp(tag, "melted"))         mask |= JB_TC_MELTED;
        else if (!Q_stricmp(tag, "nice_shot"))      mask |= JB_TC_NICE_SHOT;
        else if (!Q_stricmp(tag, "close_surprise")) mask |= JB_TC_CLOSE_SURPRISE;
        else if (!Q_stricmp(tag, "mk3"))            mask |= JB_TC_MK3;
        else if (!Q_stricmp(tag, "mk4"))            mask |= JB_TC_MK4;
        else if (!Q_stricmp(tag, "heist_deposit"))  mask |= JB_TC_HEIST_DEPOSIT;
        else if (!Q_stricmp(tag, "bag_robbed"))     mask |= JB_TC_BAG_ROBBED;
        else if (!Q_stricmp(tag, "revenge_kill"))   mask |= JB_TC_REVENGE_KILL;
        else
            break; /* Unknown bracketed text -> treat as part of message */

        p = end + 1;
        while (*p == ' ' || *p == '\t')
            p++;
    }

    strncpy(clean_out, p, clean_cap - 1);
    clean_out[clean_cap - 1] = '\0';
    jb_trim(clean_out);
    return mask;
}

/* =========================================================================
 * Natural Short Nickname Extraction for Any Player (Bots or Random Humans)
 * ========================================================================= */
static qboolean jb_is_vowel_strict(char c)
{
    c = (char)tolower((unsigned char)c);
    return (c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u') ? true : false;
}

static qboolean jb_is_filler_prefix(const char *tok)
{
    return (!Q_stricmp(tok, "my") || !Q_stricmp(tok, "the") ||
            !Q_stricmp(tok, "its") || !Q_stricmp(tok, "itz") ||
            !Q_stricmp(tok, "im") || !Q_stricmp(tok, "real") ||
            !Q_stricmp(tok, "da")) ? true : false;
}

static int jb_count_alpha(const char *s)
{
    int n = 0;
    while (s && *s)
    {
        if (isalpha((unsigned char)*s))
            n++;
        s++;
    }
    return n;
}

qboolean JB_MakeShortNickname(const char *raw_name, char *out, size_t cap)
{
    char work[64];
    char tokens[8][32];
    int ntok = 0;
    char chosen[32];
    char collapsed[32];
    int i, len, out_i;
    qboolean changed;

    if (!out || cap < 4)
        return false;
    out[0] = '\0';
    if (!raw_name || !raw_name[0])
        return false;

    strncpy(work, raw_name, sizeof(work) - 1);
    work[sizeof(work) - 1] = '\0';

    /* 1. Strip bot prefix byte ('+' / 0xAB / high-bit) */
    {
        unsigned char pfx = JB_GetBotPrefixByte();
        unsigned char c0 = (unsigned char)work[0];
        if (c0 == pfx || c0 == (pfx & 0x7Fu) || c0 >= 128)
            memmove(work, work + 1, strlen(work));
    }
    jb_trim(work);

    /* 2. Strip leading & trailing clan tags iteratively:
     *    (...), [...], {...}, <...>, )TAG(, ]TAG[, =TAG=, *...*, TAG//, TAG|, TAG^, TAG., TAG: */
    for (i = 0; i < 4; i++)
    {
        char *p = work;
        changed = false;
        jb_trim(work);
        len = (int)strlen(work);
        if (len < 3)
            break;

        /* Paired leading bracket tags: (TAG), [TAG], {TAG}, <TAG>, )TAG(, ]TAG[, =TAG=, *TAG* */
        {
            char open_c = p[0], close_c = 0;
            if (open_c == '(') close_c = ')';
            else if (open_c == '[') close_c = ']';
            else if (open_c == '{') close_c = '}';
            else if (open_c == '<') close_c = '>';
            else if (open_c == ')') close_c = '(';
            else if (open_c == ']') close_c = '[';
            else if (open_c == '=' || open_c == '*') close_c = open_c;

            if (close_c)
            {
                char *q = strchr(p + 1, close_c);
                if (q && (q - p) <= 10 && jb_count_alpha(q + 1) >= 2)
                {
                    memmove(work, q + 1, strlen(q + 1) + 1);
                    changed = true;
                    continue;
                }
            }
        }

        /* Leading delimiter clan tag: TAG//, TAG|, TAG^, TAG., TAG: (tag <= 6 chars) */
        {
            char *sep = NULL;
            int sep_skip = 1;
            int k;
            for (k = 1; k < len && k <= 6; k++)
            {
                if (work[k] == '/' && work[k + 1] == '/') { sep = work + k; sep_skip = 2; break; }
                if (work[k] == '|' || work[k] == '^' || work[k] == ':' || work[k] == '.')
                {
                    sep = work + k;
                    sep_skip = 1;
                    break;
                }
            }
            if (sep && jb_count_alpha(sep + sep_skip) >= 2)
            {
                memmove(work, sep + sep_skip, strlen(sep + sep_skip) + 1);
                changed = true;
                continue;
            }
        }

        /* Trailing bracket tags: [TAG], (TAG), {TAG}, <TAG> */
        if (len >= 5)
        {
            char last_c = work[len - 1], open_c = 0;
            if (last_c == ']') open_c = '[';
            else if (last_c == ')') open_c = '(';
            else if (last_c == '}') open_c = '{';
            else if (last_c == '>') open_c = '<';
            if (open_c)
            {
                char *q = strrchr(work, open_c);
                if (q && q > work && (work + len - q) <= 10)
                {
                    *q = '\0';
                    if (jb_count_alpha(work) >= 2)
                    {
                        changed = true;
                        continue;
                    }
                    else
                    {
                        *q = open_c;
                    }
                }
            }
        }

        /* Leading/trailing decorative wrappers: xX_ ... _Xx, *...* */
        if (len > 4 && tolower((unsigned char)work[0]) == 'x' &&
            tolower((unsigned char)work[1]) == 'x' &&
            (work[2] == '_' || work[2] == '-' || isalpha((unsigned char)work[2])))
        {
            int skip = (work[2] == '_' || work[2] == '-') ? 3 : 2;
            if (jb_count_alpha(work + skip) >= 2)
            {
                memmove(work, work + skip, strlen(work + skip) + 1);
                changed = true;
                continue;
            }
        }
        if (len > 4 && tolower((unsigned char)work[len - 1]) == 'x' &&
            tolower((unsigned char)work[len - 2]) == 'x')
        {
            int cut = (len > 4 && (work[len - 3] == '_' || work[len - 3] == '-')) ? len - 3 : len - 2;
            char saved = work[cut];
            work[cut] = '\0';
            if (jb_count_alpha(work) >= 2)
            {
                changed = true;
                continue;
            }
            work[cut] = saved;
        }

        if (!changed)
            break;
    }

    /* Strip leading/trailing punctuation */
    {
        char *s = work;
        while (*s && !isalnum((unsigned char)*s)) s++;
        if (s != work) memmove(work, s, strlen(s) + 1);
        len = (int)strlen(work);
        while (len > 0 && !isalnum((unsigned char)work[len - 1]))
            work[--len] = '\0';
    }

    /* Strip trailing numbers (e.g. 420, 69, 99, 112, 2024) if >= 2 letters remain */
    {
        int cut = (int)strlen(work);
        while (cut > 0 && isdigit((unsigned char)work[cut - 1]))
            cut--;
        if (cut < (int)strlen(work))
        {
            char saved = work[cut];
            work[cut] = '\0';
            if (jb_count_alpha(work) < 2)
                work[cut] = saved;
        }
    }

    if (jb_count_alpha(work) < 2)
        return false;

    /* 3. Tokenize on separators AND camelCase boundaries (lower -> UPPER, or ACRONYM -> Word) */
    {
        int wlen = (int)strlen(work);
        int start = 0;
        for (i = 0; i <= wlen && ntok < 8; i++)
        {
            qboolean is_end = (i == wlen);
            qboolean is_sep = (!is_end && !isalnum((unsigned char)work[i]));
            qboolean is_camel = false;
            if (!is_end && !is_sep && i > start)
            {
                unsigned char prev = (unsigned char)work[i - 1];
                unsigned char cur = (unsigned char)work[i];
                unsigned char next = (i + 1 < wlen) ? (unsigned char)work[i + 1] : 0;
                if (islower(prev) && isupper(cur))
                    is_camel = true;
                else if (isupper(prev) && isupper(cur) && next && islower(next) && (i - start) >= 2)
                    is_camel = true;
            }
            if (is_end || is_sep || is_camel)
            {
                int tlen = i - start;
                if (tlen > 0)
                {
                    if (tlen >= 31) tlen = 31;
                    memcpy(tokens[ntok], work + start, (size_t)tlen);
                    tokens[ntok][tlen] = '\0';
                    if (jb_count_alpha(tokens[ntok]) >= 1)
                        ntok++;
                }
                start = is_sep ? (i + 1) : i;
            }
        }
    }

    if (ntok <= 0)
        return false;

    /* Drop leading trivial filler prefixes ("my", "the", "its", "itz", "im", "real", "da")
     * when followed by a meatier core token (e.g. myAZZZ -> AZZZ). */
    {
        int pick_idx = 0;
        if (ntok >= 2 && jb_is_filler_prefix(tokens[0]) && jb_count_alpha(tokens[1]) >= 2)
            pick_idx = 1;
        strncpy(chosen, tokens[pick_idx], sizeof(chosen) - 1);
        chosen[sizeof(chosen) - 1] = '\0';

        /* Strip trailing digits on chosen token too */
        len = (int)strlen(chosen);
        while (len > 2 && isdigit((unsigned char)chosen[len - 1]))
            chosen[--len] = '\0';
    }

    /* 4. Lowercase + collapse 3+ consecutive repeated letters down to 2 (AZZZ -> azz) */
    out_i = 0;
    for (i = 0; chosen[i] && out_i < (int)sizeof(collapsed) - 1; i++)
    {
        char c = (char)tolower((unsigned char)chosen[i]);
        if (!isalnum((unsigned char)c))
            continue;
        if (out_i >= 2 && collapsed[out_i - 1] == c && collapsed[out_i - 2] == c)
            continue;
        collapsed[out_i++] = c;
    }
    collapsed[out_i] = '\0';

    if (jb_count_alpha(collapsed) < 2)
        return false;

    /* 5. Syllable-coda shortening for long flat handles (len >= 7):
     *    willdeharp -> will, centurion -> cent, cleopatra -> cleo, blackice -> black, terminator -> term */
    len = (int)strlen(collapsed);
    if (len >= 7)
    {
        int pos = 0;
        int cut = 5;
        /* Initial consonant onset */
        while (pos < len && !jb_is_vowel_strict(collapsed[pos]))
            pos++;
        /* First vowel nucleus */
        while (pos < len && jb_is_vowel_strict(collapsed[pos]))
            pos++;

        if (pos >= 4 && pos <= 5)
        {
            /* Already 4..5 chars with clean open syllable (e.g. cleo from cleopatra) */
            cut = pos;
        }
        else if (pos < len)
        {
            int c_start = pos;
            int c_end = pos;
            int c_len;
            while (c_end < len && !jb_is_vowel_strict(collapsed[c_end]) && collapsed[c_end] != 'y')
                c_end++;
            c_len = c_end - c_start;

            if (c_len >= 2 && collapsed[c_start] == collapsed[c_start + 1])
            {
                /* Doubled consonant coda (willdeharp -> will, willynelson -> willy) */
                cut = c_start + 2;
                if (cut < len && collapsed[cut] == 'y')
                    cut++;
            }
            else if (c_len >= 2)
            {
                /* Consonant cluster coda (centurion -> cent, blackice -> black, terminator -> term) */
                cut = c_start + 2;
            }
            else if (c_len == 1)
            {
                cut = c_start + 1;
            }
            else
            {
                cut = pos;
            }
        }
        if (cut < 3) cut = 3;
        if (cut > 5) cut = 5;
        if (cut < len)
            collapsed[cut] = '\0';
    }

    if (jb_count_alpha(collapsed) < 2)
        return false;

    strncpy(out, collapsed, cap - 1);
    out[cap - 1] = '\0';
    return true;
}

qboolean JB_GetPlayerNickname(const edict_t *ent, char *out, size_t cap)
{
    jb_bot_t *ob;
    int pidx;
    if (!ent || !ent->inuse || !ent->client || !out || cap < 4)
        return false;
    out[0] = '\0';

    ob = JB_GetBot(ent);
    if (ob && !ob->is_generic && ob->profile.nickname[0])
    {
        strncpy(out, ob->profile.nickname, cap - 1);
        out[cap - 1] = '\0';
        return true;
    }

    pidx = JB_FindPersonaByName(ent->client->pers.netname);
    if (pidx >= 0 && jb_personas[pidx].nickname[0])
    {
        strncpy(out, jb_personas[pidx].nickname, cap - 1);
        out[cap - 1] = '\0';
        return true;
    }

    return JB_MakeShortNickname(ent->client->pers.netname, out, cap);
}

/* =========================================================================
 * Persona Defaults, Parsing & Accessors
 * ========================================================================= */
static void jb_set_default_persona(jb_persona_t *p)
{
    int i;
    memset(p, 0, sizeof(*p));
    strcpy(p->name, "Thug");
    strcpy(p->nickname, "thug");
    strcpy(p->slug, "generic_profile");
    strcpy(p->model, "male_thug");
    strcpy(p->skin_dm, "male_thug/009 019 017");
    strcpy(p->skin_dragons, "male_thug/009 091 058");
    strcpy(p->skin_nikki, "male_thug/009 031 031");

    p->skill = 1.0f;
    p->bm_skill = 1.0f;
    p->bm_impact = 1.0f;
    p->dm_skill = 1.0f;
    p->m_hmg = 1.0f;
    p->m_rocket = 1.0f;
    p->m_grenade = 1.0f;
    p->m_shotgun = 1.0f;
    p->m_tommy = 1.0f;

    p->aggression = 0.55f;
    p->retreat_hp = 42.0f;
    p->engage_dist = 360.0f;
    p->burst_discipline = 0.25f;
    p->strafe_freq = 1.00f;
    p->jump_rate = 0.08f;
    p->crouch_rate = 0.04f;
    p->crouch_tap_rate = 0.12f;
    p->move_pace = 0.92f;
    p->aim_turn_speed = 285.0f;
    p->flick_bias = 0.42f;
    p->high_ground_bias = 0.50f;
    p->rearm_discipline = 0.45f;
    p->item_camp_bias = 0.38f;
    p->item_route_bias = 0.40f;
    p->voice_taunt_rate = 5.0f;
    p->movement_tech = 0.25f;
    p->hmg_priority = 1.85f;

    p->w_dm[JB_W_HMG] = 0.36f; p->w_dm[JB_W_TOMMY] = 0.24f; p->w_dm[JB_W_SHOTGUN] = 0.18f;
    p->w_dm[JB_W_BAZOOKA] = 0.10f; p->w_dm[JB_W_FLAME] = 0.04f; p->w_dm[JB_W_PISTOL] = 0.05f;
    p->w_dm[JB_W_GRENADE] = 0.02f; p->w_dm[JB_W_PIPE] = 0.01f;
    for (i = 0; i < JB_W_COUNT; i++)
        p->w_bm[i] = p->w_dm[i];

    p->dist_shotgun = 300.0f;
    p->dist_tommy = 340.0f;
    p->dist_hmg = 380.0f;
    p->dist_bazooka = 370.0f;

    p->dm_aggression = 0.58f;
    p->dm_roam_bias = 0.75f;
    p->dm_item_greed = 0.80f;
    p->dm_third_party = 0.60f;

    p->has_v2_affinities = false;
    p->bm_cash_drive = 0.52f;
    p->bm_raid_drive = 0.45f;
    p->bm_slay_drive = 0.50f;
    p->bm_anchor_bias = 0.38f;
    p->bm_raid_stealth = 0.28f;
    p->bm_carrier_focus = 0.50f;
    p->bm_thief_chase = 0.48f;
    p->chase_bias = 0.50f;
    p->revenge_drive = 0.50f;

    p->bm_role_runner = 0.28f;
    p->bm_role_raider = 0.22f;
    p->bm_role_defender = 0.25f;
    p->bm_role_slayer = 0.25f;

    p->bm_deposit_threshold = 40.0f;
    p->bm_deposit_greedy = 65.0f;
    p->bm_carrier_caution = 0.68f;
    p->bm_safe_defense = 0.65f;
    p->chat_rate = 0.8f;
    p->auto_spawn = true;

    /* Phase 2: Crash Squad 0.6 defaults */
    p->has_crash_stats = false;
    p->cr_matches = 0;
    p->cr_skill = 1.05f;
    p->cr_aggression = 0.52f;
    p->cr_patience = 0.52f;
    p->cr_w[JB_CR_W_M4A1] = 0.34f;
    p->cr_w[JB_CR_W_DRAGUNOV] = 0.30f;
    p->cr_w[JB_CR_W_MP5] = 0.08f;
    p->cr_w[JB_CR_W_UZI] = 0.08f;
    p->cr_w[JB_CR_W_AWSM] = 0.06f;
    p->cr_w[JB_CR_W_MSG90] = 0.04f;
    p->cr_w[JB_CR_W_SHOTGUN] = 0.05f;
    p->cr_w[JB_CR_W_PISTOL] = 0.02f;
    p->cr_w[JB_CR_W_GRENADE] = 0.015f;
    p->cr_w[JB_CR_W_MOLOTOV] = 0.015f;
    p->cr_plant_drive = 0.52f;
    p->cr_defuse_drive = 0.52f;
    p->cr_vip_caution = 0.58f;
    p->cr_vip_pace = 0.94f;
    p->cr_vip_aggression = 0.38f;
    p->cr_num_zones = 0;
}

static void jb_add_taunt(jb_persona_t *p, int cat, const char *line)
{
    int idx;
    char clean[JB_MAX_TAUNT_LEN];
    unsigned short cmask;

    if (cat < 0 || cat >= JB_T_COUNT || !line || !line[0])
        return;
    idx = p->taunt_counts[cat];
    if (idx >= JB_MAX_TAUNTS_PER_CAT)
        return;

    cmask = JB_ParseTauntCondTags(line, clean, sizeof(clean));
    if (!clean[0])
        return;

    p->taunts[cat][idx].cond_mask = cmask;
    strncpy(p->taunts[cat][idx].msg, clean, JB_MAX_TAUNT_LEN - 1);
    p->taunts[cat][idx].msg[JB_MAX_TAUNT_LEN - 1] = '\0';
    p->taunt_counts[cat]++;
}

static void jb_add_directed_taunt(jb_persona_t *p, qboolean is_kill, const char *val)
{
    char clean[JB_MAX_TAUNT_LEN];
    unsigned short cmask;
    jb_taunt_entry_t *arr;
    int *cnt;

    if (!p || !val || !val[0])
        return;

    arr = is_kill ? p->directed_kill : p->directed_death;
    cnt = is_kill ? &p->num_directed_kill : &p->num_directed_death;
    if (*cnt >= JB_MAX_DIRECTED_TAUNTS)
        return;

    cmask = JB_ParseTauntCondTags(val, clean, sizeof(clean));
    if (!clean[0])
        return;

    arr[*cnt].cond_mask = cmask;
    strncpy(arr[*cnt].msg, clean, JB_MAX_TAUNT_LEN - 1);
    arr[*cnt].msg[JB_MAX_TAUNT_LEN - 1] = '\0';
    (*cnt)++;
}

static void jb_add_rival_taunt(jb_persona_t *p, qboolean is_kill, const char *val)
{
    const char *sep;
    char slug[32], clean[JB_MAX_TAUNT_LEN];
    unsigned short cmask;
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

    cmask = JB_ParseTauntCondTags(sep + 1, clean, sizeof(clean));
    if (!slug[0] || !clean[0])
        return;

    strncpy(p->rivals[p->num_rivals].target_slug, slug, sizeof(p->rivals[p->num_rivals].target_slug) - 1);
    p->rivals[p->num_rivals].is_kill = is_kill;
    p->rivals[p->num_rivals].cond_mask = cmask;
    strncpy(p->rivals[p->num_rivals].msg, clean, JB_MAX_TAUNT_LEN - 1);
    p->num_rivals++;
}

static qboolean jb_load_jbp_file(const char *path, jb_persona_t *p)
{
    FILE *f;
    char line[256];
    qboolean has_bm_skill = false, has_bm_impact = false, has_dm_skill = false;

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
        else if (!strcmp(k, "nickname"))        strncpy(p->nickname, v, sizeof(p->nickname) - 1);
        else if (!strcmp(k, "slug"))            strncpy(p->slug, v, sizeof(p->slug) - 1);
        else if (!strcmp(k, "auto_spawn"))      p->auto_spawn = (atoi(v) != 0) ? true : false;
        else if (!strcmp(k, "no_autofill"))     p->auto_spawn = (atoi(v) != 0) ? false : true;
        else if (!strcmp(k, "model"))           strncpy(p->model, v, sizeof(p->model) - 1);
        else if (!strcmp(k, "skin_dm"))         strncpy(p->skin_dm, v, sizeof(p->skin_dm) - 1);
        else if (!strcmp(k, "skin_dragons"))    strncpy(p->skin_dragons, v, sizeof(p->skin_dragons) - 1);
        else if (!strcmp(k, "skin_nikki"))      strncpy(p->skin_nikki, v, sizeof(p->skin_nikki) - 1);
        else if (!strcmp(k, "skill"))           p->skill = (float)atof(v);
        else if (!strcmp(k, "bm_skill"))        { p->bm_skill = (float)atof(v); has_bm_skill = true; }
        else if (!strcmp(k, "bm_impact"))       { p->bm_impact = (float)atof(v); has_bm_impact = true; }
        else if (!strcmp(k, "dm_skill"))        { p->dm_skill = (float)atof(v); has_dm_skill = true; }
        else if (!strcmp(k, "m_hmg"))           p->m_hmg = jb_clampf((float)atof(v), 0.85f, 1.15f);
        else if (!strcmp(k, "m_rocket"))        p->m_rocket = jb_clampf((float)atof(v), 0.85f, 1.15f);
        else if (!strcmp(k, "m_grenade"))       p->m_grenade = jb_clampf((float)atof(v), 0.85f, 1.15f);
        else if (!strcmp(k, "m_shotgun"))       p->m_shotgun = jb_clampf((float)atof(v), 0.85f, 1.15f);
        else if (!strcmp(k, "m_tommy"))         p->m_tommy = jb_clampf((float)atof(v), 0.85f, 1.15f);
        else if (!strcmp(k, "aggression"))      p->aggression = (float)atof(v);
        else if (!strcmp(k, "retreat_hp"))      p->retreat_hp = (float)atof(v);
        else if (!strcmp(k, "engage_dist"))     p->engage_dist = (float)atof(v);
        else if (!strcmp(k, "burst_discipline")) p->burst_discipline = (float)atof(v);
        else if (!strcmp(k, "strafe_freq"))     p->strafe_freq = (float)atof(v);
        else if (!strcmp(k, "jump_rate"))       p->jump_rate = (float)atof(v);
        else if (!strcmp(k, "crouch_rate"))     p->crouch_rate = (float)atof(v);
        else if (!strcmp(k, "crouch_tap_rate")) p->crouch_tap_rate = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "move_pace"))       p->move_pace = (float)atof(v);
        else if (!strcmp(k, "aim_turn_speed"))  p->aim_turn_speed = (float)atof(v);
        else if (!strcmp(k, "flick_bias"))      p->flick_bias = (float)atof(v);
        else if (!strcmp(k, "high_ground_bias")) p->high_ground_bias = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "rearm_discipline")) p->rearm_discipline = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "item_camp_bias"))  p->item_camp_bias = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "item_route_bias")) p->item_route_bias = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "voice_taunt_rate")) p->voice_taunt_rate = jb_clampf((float)atof(v), 0.0f, 40.0f);
        else if (!strcmp(k, "movement_tech"))   p->movement_tech = jb_clampf((float)atof(v), 0.0f, 1.0f);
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
        else if (!strcmp(k, "bm_cash_drive"))       { p->bm_cash_drive = jb_clampf((float)atof(v), 0.05f, 1.0f); p->has_v2_affinities = true; }
        else if (!strcmp(k, "bm_raid_drive"))       { p->bm_raid_drive = jb_clampf((float)atof(v), 0.05f, 1.0f); p->has_v2_affinities = true; }
        else if (!strcmp(k, "bm_slay_drive"))       { p->bm_slay_drive = jb_clampf((float)atof(v), 0.05f, 1.0f); p->has_v2_affinities = true; }
        else if (!strcmp(k, "bm_anchor_bias"))      { p->bm_anchor_bias = jb_clampf((float)atof(v), 0.05f, 1.0f); p->has_v2_affinities = true; }
        else if (!strcmp(k, "bm_raid_stealth"))     p->bm_raid_stealth = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "bm_carrier_focus"))    p->bm_carrier_focus = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "bm_thief_chase"))      p->bm_thief_chase = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "chase_bias"))          p->chase_bias = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "revenge_drive"))       p->revenge_drive = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "bm_role_runner"))      p->bm_role_runner = (float)atof(v);
        else if (!strcmp(k, "bm_role_raider"))      p->bm_role_raider = (float)atof(v);
        else if (!strcmp(k, "bm_role_defender"))    p->bm_role_defender = (float)atof(v);
        else if (!strcmp(k, "bm_role_slayer"))      p->bm_role_slayer = (float)atof(v);
        else if (!strcmp(k, "bm_deposit_threshold")) p->bm_deposit_threshold = (float)atof(v);
        else if (!strcmp(k, "bm_deposit_greedy"))   p->bm_deposit_greedy = (float)atof(v);
        else if (!strcmp(k, "bm_carrier_caution"))  p->bm_carrier_caution = (float)atof(v);
        else if (!strcmp(k, "bm_safe_defense"))     p->bm_safe_defense = (float)atof(v);
        else if (!strcmp(k, "chat_rate"))           p->chat_rate = (float)atof(v);
        else if (!strcmp(k, "rival_target") && p->num_rival_targets < JB_MAX_RIVAL_TARGETS)
        {
            jb_rival_target_t *rt = &p->rival_targets[p->num_rival_targets];
            if (sscanf(v, "%31s %f", rt->target_slug, &rt->weight) == 2 && rt->weight > 1.0f)
                p->num_rival_targets++;
        }
        else if (!strcmp(k, "map_zone3d") && p->num_zones < JB_MAX_MAP_ZONES)
        {
            jb_map_zone_t *mz = &p->zones[p->num_zones];
            if (sscanf(v, "%31s %f %f %f %f", mz->mapname, &mz->x, &mz->y, &mz->z, &mz->weight) == 5)
            {
                mz->has_z = true;
                p->num_zones++;
            }
        }
        else if (!strcmp(k, "map_zone") && p->num_zones < JB_MAX_MAP_ZONES)
        {
            jb_map_zone_t *mz = &p->zones[p->num_zones];
            if (sscanf(v, "%31s %f %f %f", mz->mapname, &mz->x, &mz->y, &mz->weight) == 4)
            {
                mz->z = 0.0f;
                mz->has_z = false;
                p->num_zones++;
            }
        }
        else if (!strcmp(k, "taunt_kill"))           jb_add_taunt(p, JB_T_KILL, v);
        else if (!strcmp(k, "taunt_multikill"))      jb_add_taunt(p, JB_T_MULTIKILL, v);
        else if (!strcmp(k, "taunt_death"))          jb_add_taunt(p, JB_T_DEATH, v);
        else if (!strcmp(k, "taunt_steal"))          jb_add_taunt(p, JB_T_STEAL, v);
        else if (!strcmp(k, "taunt_deposit"))        jb_add_taunt(p, JB_T_DEPOSIT, v);
        else if (!strcmp(k, "taunt_raided"))         jb_add_taunt(p, JB_T_RAIDED, v);
        else if (!strcmp(k, "taunt_join"))           jb_add_taunt(p, JB_T_JOIN, v);
        else if (!strcmp(k, "taunt_gg"))             jb_add_taunt(p, JB_T_GG, v);
        else if (!strcmp(k, "taunt_teams"))          jb_add_taunt(p, JB_T_TEAMS, v);
        else if (!strcmp(k, "taunt_cr_plant"))       jb_add_taunt(p, JB_T_CR_PLANT, v);
        else if (!strcmp(k, "taunt_cr_defuse"))      jb_add_taunt(p, JB_T_CR_DEFUSE, v);
        else if (!strcmp(k, "taunt_cr_vip"))         jb_add_taunt(p, JB_T_CR_VIP, v);
        else if (!strcmp(k, "taunt_cr_roundwin"))    jb_add_taunt(p, JB_T_CR_ROUNDWIN, v);
        else if (!strcmp(k, "taunt_directed_death")) jb_add_directed_taunt(p, false, v);
        else if (!strcmp(k, "taunt_directed_kill"))  jb_add_directed_taunt(p, true, v);
        else if (!strcmp(k, "taunt_rival_death"))    jb_add_rival_taunt(p, false, v);
        else if (!strcmp(k, "taunt_rival_kill"))     jb_add_rival_taunt(p, true, v);
        else if (!strcmp(k, "cr_matches"))           { p->cr_matches = atoi(v); p->has_crash_stats = true; }
        else if (!strcmp(k, "cr_skill"))             { p->cr_skill = jb_clampf((float)atof(v), 0.50f, 1.80f); p->has_crash_stats = true; }
        else if (!strcmp(k, "cr_aggression"))        p->cr_aggression = jb_clampf((float)atof(v), 0.10f, 0.98f);
        else if (!strcmp(k, "cr_patience"))          p->cr_patience = jb_clampf((float)atof(v), 0.10f, 0.98f);
        else if (!strcmp(k, "cr_w_m4a1"))            p->cr_w[JB_CR_W_M4A1] = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "cr_w_dragunov"))        p->cr_w[JB_CR_W_DRAGUNOV] = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "cr_w_mp5"))             p->cr_w[JB_CR_W_MP5] = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "cr_w_uzi"))             p->cr_w[JB_CR_W_UZI] = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "cr_w_awsm"))            p->cr_w[JB_CR_W_AWSM] = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "cr_w_msg90"))           p->cr_w[JB_CR_W_MSG90] = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "cr_w_shotgun"))         p->cr_w[JB_CR_W_SHOTGUN] = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "cr_w_pistol"))          p->cr_w[JB_CR_W_PISTOL] = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "cr_w_grenade"))         p->cr_w[JB_CR_W_GRENADE] = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "cr_w_molotov"))         p->cr_w[JB_CR_W_MOLOTOV] = jb_clampf((float)atof(v), 0.0f, 1.0f);
        else if (!strcmp(k, "cr_plant_drive"))       p->cr_plant_drive = jb_clampf((float)atof(v), 0.10f, 0.98f);
        else if (!strcmp(k, "cr_defuse_drive"))      p->cr_defuse_drive = jb_clampf((float)atof(v), 0.10f, 0.98f);
        else if (!strcmp(k, "cr_vip_caution"))       p->cr_vip_caution = jb_clampf((float)atof(v), 0.15f, 0.95f);
        else if (!strcmp(k, "cr_vip_pace"))          p->cr_vip_pace = jb_clampf((float)atof(v), 0.50f, 1.30f);
        else if (!strcmp(k, "cr_vip_aggression"))    p->cr_vip_aggression = jb_clampf((float)atof(v), 0.08f, 0.95f);
        else if (!strcmp(k, "cr_map_zone3d") && p->cr_num_zones < JB_MAX_CR_MAP_ZONES)
        {
            jb_map_zone_t *mz = &p->cr_zones[p->cr_num_zones];
            if (sscanf(v, "%31s %f %f %f %f", mz->mapname, &mz->x, &mz->y, &mz->z, &mz->weight) == 5)
            {
                mz->has_z = true;
                p->cr_num_zones++;
            }
        }
    }

    fclose(f);

    if (!has_bm_skill) p->bm_skill = p->skill;
    if (!has_bm_impact) p->bm_impact = p->bm_skill;
    if (!has_dm_skill) p->dm_skill = p->skill;
    if (!p->has_crash_stats)
    {
        p->cr_skill = jb_clampf(0.55f * p->skill + 0.45f * 1.05f, 0.65f, 1.50f);
        p->cr_aggression = jb_clampf(0.65f * p->aggression + 0.35f * 0.50f, 0.18f, 0.90f);
        p->cr_patience = jb_clampf(0.55f * p->bm_anchor_bias + 0.45f * (1.0f - p->aggression), 0.22f, 0.88f);
    }

    /* Clean fallback derivation if an older v1 .jbp without continuous affinities is loaded */
    if (!p->has_v2_affinities)
    {
        p->bm_cash_drive = jb_clampf(p->bm_role_runner * 2.1f, 0.08f, 0.95f);
        p->bm_raid_drive = jb_clampf(p->bm_role_raider * 2.1f, 0.06f, 0.96f);
        p->bm_slay_drive = jb_clampf(p->bm_role_slayer * 2.1f, 0.08f, 0.95f);
        p->bm_anchor_bias = jb_clampf(p->bm_role_defender * 1.9f, 0.12f, 0.88f);
    }

    /* Guarantee a valid short nickname if the .jbp omitted one */
    if (!p->nickname[0] || !Q_stricmp(p->nickname, "thug"))
    {
        char derived[24];
        if (JB_MakeShortNickname(p->name, derived, sizeof(derived)))
            strncpy(p->nickname, derived, sizeof(p->nickname) - 1);
    }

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
    char short_in[24];
    qboolean has_short;

    if (!name || !name[0])
        return -1;
    pfx = JB_GetBotPrefixByte();
    if ((unsigned char)clean[0] == pfx || (unsigned char)clean[0] == (pfx & 0x7Fu) || (unsigned char)clean[0] >= 128)
        clean++;

    for (i = 0; i < jb_num_personas; i++)
    {
        if (Q_stricmp(jb_personas[i].name, clean) == 0 ||
            Q_stricmp(jb_personas[i].slug, clean) == 0)
            return i;
    }

    /* Match clan-stripped handles (e.g. human "KING joyeuse" or "[F^]LOUIE68" -> persona) */
    has_short = JB_MakeShortNickname(clean, short_in, sizeof(short_in));
    for (i = 0; i < jb_num_personas; i++)
    {
        if (Q_strncasecmp(jb_personas[i].name, (char *)clean, (int)strlen(clean)) == 0)
            return i;
        if (has_short && jb_personas[i].nickname[0] &&
            Q_stricmp(jb_personas[i].nickname, short_in) == 0 &&
            strlen(short_in) >= 3)
            return i;
    }
    return -1;
}

float JB_GetPersonaModeSkill(const jb_persona_t *p, qboolean is_bagman)
{
    float sk;
    if (!p)
        return 1.0f;
    if (JB_MOD_IS_CRASH())
        sk = (p->cr_skill > 0.1f) ? p->cr_skill : p->skill;
    else
        sk = is_bagman ? p->bm_skill : p->dm_skill;
    if (sk <= 0.1f)
        sk = p->skill;
    if (sk < 0.40f) sk = 0.40f;
    if (sk > 2.00f) sk = 2.00f;
    return sk;
}

float JB_GetPersonaBalanceSkill(const jb_persona_t *p, qboolean is_bagman)
{
    float sk;
    if (!p)
        return 1.0f;
    if (JB_MOD_IS_CRASH())
        sk = (p->cr_skill > 0.1f) ? p->cr_skill : p->skill;
    else
        sk = is_bagman ? p->bm_impact : p->dm_skill;
    if (sk <= 0.1f)
        sk = JB_GetPersonaModeSkill(p, is_bagman);
    if (sk < 0.40f) sk = 0.40f;
    if (sk > 2.00f) sk = 2.00f;
    return sk;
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

float JB_GetPersonaRivalLift(const jb_persona_t *p, const edict_t *other_ent)
{
    char slug[32];
    int i;
    if (!p || p->num_rival_targets <= 0 || !other_ent)
        return 1.0f;
    if (!jb_resolve_entity_slug(other_ent, slug, sizeof(slug)))
        return 1.0f;
    for (i = 0; i < p->num_rival_targets; i++)
    {
        if (Q_stricmp(p->rival_targets[i].target_slug, slug) == 0)
            return p->rival_targets[i].weight;
    }
    return 1.0f;
}

static void jb_strip_name_prefix(const char *raw, char *out, size_t cap)
{
    const char *s = raw;
    unsigned char pfx = JB_GetBotPrefixByte();
    unsigned char pfx7 = (unsigned char)(pfx & 0x7Fu);
    size_t len;

    if (!out || cap == 0)
        return;
    out[0] = '\0';
    if (!s)
        return;

    while (*s && ((unsigned char)*s <= ' '))
        s++;
    if (*s && ((unsigned char)*s == pfx || (unsigned char)*s == pfx7 ||
               *s == '+' || (unsigned char)*s >= 128))
    {
        s++;
        while (*s && ((unsigned char)*s <= ' '))
            s++;
    }

    strncpy(out, s, cap - 1);
    out[cap - 1] = '\0';
    len = strlen(out);
    while (len > 0 && (unsigned char)out[len - 1] <= ' ')
        out[--len] = '\0';
}

/* Returns true iff bot_base_name (with or without bot prefix) matches ANY connected
 * human player's netname (active OR spectating), case-insensitively! */
qboolean JB_NameMatchesConnectedHuman(const char *bot_base_name)
{
    char cand_clean[32], cand_full[32], cand_short[24];
    qboolean cand_has_short;
    int i, mc;

    if (!bot_base_name || !bot_base_name[0] || !g_edicts || !maxclients)
        return false;

    jb_strip_name_prefix(bot_base_name, cand_clean, sizeof(cand_clean));
    if (!cand_clean[0])
        return false;

    JB_FormatBotName(cand_clean, cand_full, sizeof(cand_full));
    cand_has_short = JB_MakeShortNickname(cand_clean, cand_short, sizeof(cand_short));

    mc = (int)maxclients->value;
    if (mc > MAX_CLIENTS) mc = MAX_CLIENTS;
    if (mc < 0) mc = 0;

    for (i = 0; i < mc; i++)
    {
        edict_t *e = g_edicts + 1 + i;
        char h_trim[32], h_clean[32], h_short[24];
        size_t hlen;

        if (!e->inuse || !e->client)
            continue;
        if (e->jb_is_bot || jb_bots[i].active)
            continue;
        if (e->client->pers.connected <= 0 || !e->client->pers.netname[0])
            continue;

        strncpy(h_trim, e->client->pers.netname, sizeof(h_trim) - 1);
        h_trim[sizeof(h_trim) - 1] = '\0';
        jb_trim(h_trim);
        if (!h_trim[0])
            continue;

        if (Q_stricmp(h_trim, cand_full) == 0 || Q_stricmp(h_trim, cand_clean) == 0)
            return true;

        jb_strip_name_prefix(h_trim, h_clean, sizeof(h_clean));
        if (h_clean[0] && Q_stricmp(h_clean, cand_clean) == 0)
            return true;

        if (JB_MakeShortNickname(h_clean[0] ? h_clean : h_trim, h_short, sizeof(h_short)))
        {
            hlen = strlen(h_short);
            if (hlen >= 3)
            {
                if (Q_stricmp(h_short, cand_clean) == 0)
                    return true;
                if (cand_has_short && strlen(cand_short) >= 3 && Q_stricmp(h_short, cand_short) == 0)
                    return true;
            }
        }
    }
    return false;
}

/* Format bot chat line identically to Crash/Kingpin Cmd_Say_f:
 * Under JB_MOD_CRASH, dead teamed bots (!playing_ingame || deadflag || health <= 0)
 * get the authentic `:(dead)%s: %s\n` prefix matching human players! */
void JB_FormatSayLine(const edict_t *bot_ent, const char *msg, char *out, size_t out_cap)
{
    qboolean is_dead = false;

    if (!out || out_cap == 0)
        return;
    out[0] = '\0';
    if (!bot_ent || !bot_ent->client || !msg || !msg[0])
        return;

#ifdef JB_MOD_CRASH
    if (bot_ent->client->pers.team != 0 &&
        (!bot_ent->playing_ingame || bot_ent->deadflag || bot_ent->health <= 0))
    {
        is_dead = true;
    }
#endif

    if (is_dead)
        Com_sprintf(out, (int)out_cap, ":(dead)%s: %s\n", bot_ent->client->pers.netname, msg);
    else
        Com_sprintf(out, (int)out_cap, ":%s: %s\n", bot_ent->client->pers.netname, msg);
}

void JB_InitGenericProfile(jb_persona_t *out, char *name_out, size_t name_cap, int seed)
{
    int n_names = (int)(sizeof(jb_generic_names) / sizeof(jb_generic_names[0]));
    int n_models = (int)(sizeof(jb_generic_models) / sizeof(jb_generic_models[0]));
    const char *model, *head;
    float j1, j2;

    *out = jb_generic_persona;
    out->is_generic = true;

    {
        int i, k;
        const char *chosen = jb_generic_names[abs(seed) % n_names];
        for (k = 0; k < n_names; k++)
        {
            const char *cand = jb_generic_names[(abs(seed) + k) % n_names];
            char formatted[32];
            qboolean taken = false;
            JB_FormatBotName(cand, formatted, sizeof(formatted));
            if (JB_NameMatchesConnectedHuman(cand))
                taken = true;
            for (i = 0; !taken && i < (int)maxclients->value; i++)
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
        JB_MakeShortNickname(chosen, out->nickname, sizeof(out->nickname));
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

    j1 = crandom() * 0.14f;
    j2 = crandom() * 0.12f;
    out->skill = jb_clampf(jb_generic_persona.skill + j1, 0.70f, 1.35f);
    out->bm_skill = jb_clampf(jb_generic_persona.bm_skill + j1, 0.70f, 1.35f);
    out->bm_impact = jb_clampf(jb_generic_persona.bm_impact + j1, 0.70f, 1.35f);
    out->dm_skill = jb_clampf(jb_generic_persona.dm_skill + j1, 0.70f, 1.35f);
    out->aggression = jb_clampf(jb_generic_persona.aggression + j2, 0.25f, 0.85f);
    out->bm_deposit_threshold = jb_clampf(jb_generic_persona.bm_deposit_threshold + crandom() * 15.0f, 30.0f, 60.0f);
    /* Give generic bots natural Bagman playstyle variety around community medians */
    switch (abs(seed) & 3)
    {
    case 0: out->bm_slay_drive = jb_clampf(out->bm_slay_drive + 0.18f, 0.15f, 0.95f); break;
    case 1: out->bm_cash_drive = jb_clampf(out->bm_cash_drive + 0.18f, 0.15f, 0.95f); break;
    case 2: out->bm_raid_drive = jb_clampf(out->bm_raid_drive + 0.20f, 0.15f, 0.95f); break;
    default: out->bm_anchor_bias = jb_clampf(out->bm_anchor_bias + 0.22f, 0.15f, 0.95f); break;
    }
}

const char *JB_GetPersonaSkin(const jb_persona_t *p, int team)
{
#ifdef JB_MOD_CRASH
    static char cr_skin_buf[4][64];
    static int cr_skin_idx = 0;
    const char *src = NULL;
    char model[24], head[16];
    const char *slash, *sp;
    char *out = cr_skin_buf[cr_skin_idx++ & 3];

    if (p)
    {
        if (team == 1 && p->skin_dragons[0]) src = p->skin_dragons;
        else if (team == 2 && p->skin_nikki[0]) src = p->skin_nikki;
        else if (p->skin_dm[0]) src = p->skin_dm;
    }
    strcpy(model, "male_thug");
    strcpy(head, "009");
    if (src && src[0])
    {
        slash = strchr(src, '/');
        if (slash && slash > src && (size_t)(slash - src) < sizeof(model))
        {
            size_t mlen = (size_t)(slash - src);
            memcpy(model, src, mlen);
            model[mlen] = '\0';
            slash++;
            sp = strchr(slash, ' ');
            if (sp && sp > slash && (size_t)(sp - slash) < sizeof(head))
            {
                size_t hlen = (size_t)(sp - slash);
                memcpy(head, slash, hlen);
                head[hlen] = '\0';
            }
            else if (strlen(slash) > 0 && strlen(slash) < sizeof(head))
            {
                strcpy(head, slash);
            }
        }
    }
    /* Match Crash Squad (056 057) vs Crenshaw Mafia (031 031) team skinsets from p_client.c! */
    if (team == 1)
        Com_sprintf(out, 64, "%s/%s 056 057", model, head);
    else if (team == 2)
        Com_sprintf(out, 64, "%s/%s 031 031", model, head);
    else
        Com_sprintf(out, 64, "%s/%s 019 017", model, head);
    return out;
#else
    if (sv_xmas && sv_xmas->value && teamplay && teamplay->value && (team == 1 || team == 2))
    {
        const char *src = NULL;
        if (p)
        {
            if (team == 1 && p->skin_dragons[0]) src = p->skin_dragons;
            else if (team == 2 && p->skin_nikki[0]) src = p->skin_nikki;
            else if (p->skin_dm[0]) src = p->skin_dm;
        }
        if (src && !Q_strncasecmp(src, "female", 6))
            return (team == 1) ? "female_chick/slh slh slh" : "female_chick/elf elf elf";
        if (src && !Q_strncasecmp(src, "male_runt", 9))
            return (team == 1) ? "male_runt/snt snt snt" : "male_runt/elt elt elt";
        return (team == 1) ? "male_thug/snt snt snt" : "male_thug/elt elt elt";
    }
    if (!p)
        return "male_thug/009 019 017";
    if (teamplay && teamplay->value)
    {
        if (team == 1 && p->skin_dragons[0])
            return p->skin_dragons;
        if (team == 2 && p->skin_nikki[0])
            return p->skin_nikki;
    }
    return p->skin_dm[0] ? p->skin_dm : "male_thug/009 019 017";
#endif
}

/* =========================================================================
 * Strictly Condition-Gated Authentic Taunts, {name} Templates & Greetings
 * ========================================================================= */
static qboolean jb_format_name_template(const char *tmpl, const char *nick, char *out, size_t cap)
{
    const char *p = tmpl;
    size_t oi = 0;

    if (!tmpl || !nick || !nick[0] || !out || cap < 4)
        return false;

    while (*p && oi < cap - 1)
    {
        if (p[0] == '{' && p[1] == 'n' && p[2] == 'a' && p[3] == 'm' && p[4] == 'e' && p[5] == '}')
        {
            const char *np = nick;
            while (*np && oi < cap - 1)
                out[oi++] = *np++;
            p += 6;
        }
        else
        {
            out[oi++] = *p++;
        }
    }
    out[oi] = '\0';
    return (oi > 0) ? true : false;
}

static int jb_pick_matching_entry(const jb_taunt_entry_t *entries, int cnt,
                                  unsigned short event_conds, int avoid_idx)
{
    int tagged[JB_MAX_TAUNTS_PER_CAT + JB_MAX_DIRECTED_TAUNTS];
    int untagged[JB_MAX_TAUNTS_PER_CAT + JB_MAX_DIRECTED_TAUNTS];
    int n_tag = 0, n_untag = 0, i;

    for (i = 0; i < cnt; i++)
    {
        unsigned short cm = entries[i].cond_mask;
        if (!entries[i].msg[0])
            continue;
        if (cm != JB_TC_ANY)
        {
            /* Strict predicate gate: EVERY required condition bit must hold! */
            if ((event_conds & cm) == cm)
                tagged[n_tag++] = i;
        }
        else
        {
            untagged[n_untag++] = i;
        }
    }

    /* Strongly prefer exact situational condition-matched lines over generic untagged lines */
    if (n_tag > 0)
    {
        int pick = tagged[rand() % n_tag];
        if (n_tag > 1 && pick == avoid_idx)
            pick = tagged[(rand() % (n_tag - 1) + 1) % n_tag];
        return pick;
    }
    if (n_untag > 0)
    {
        int pick = untagged[rand() % n_untag];
        if (n_untag > 1 && pick == avoid_idx)
            pick = untagged[(rand() % (n_untag - 1) + 1) % n_untag];
        return pick;
    }
    return -1;
}

void JB_QueueTauntEx(edict_t *bot_ent, int category, unsigned short event_conds, float chance_mult)
{
    jb_bot_t *b = JB_GetBot(bot_ent);
    int cnt, pick;
    float base_prob, prob;

    if (!b || !jb_chat || jb_chat->value <= 0 || !JB_BehavEnabled(JB_BEHAV_CHAT))
        return;
    if (category < 0 || category >= JB_T_COUNT)
        return;
    if (b->pending_chat_msg[0])
        return;
    if (category != JB_T_GG && level.time < b->next_chat_time)
        return;
    if (category != JB_T_GG && level.time < jb_last_global_chat_time + 4.5f)
        return;

    if (b->profile.chat_rate < 0.12f && category != JB_T_GG && category != JB_T_TEAMS)
        return;

    cnt = b->profile.taunt_counts[category];
    if (cnt <= 0)
    {
        if (category == JB_T_GG && random() <= 0.86f)
        {
            strcpy(b->pending_chat_msg, "gg");
            b->pending_chat_is_gg = true;
            b->pending_chat_queued_at = level.time;
            b->pending_chat_time = level.time + 0.35f + random() * 1.9f;
        }
        return;
    }

    if (category == JB_T_GG)
    {
        prob = 0.86f * chance_mult;
        if (prob > 0.95f) prob = 0.95f;
        if (random() > prob)
            return;
        pick = rand() % cnt;
        strncpy(b->pending_chat_msg, b->profile.taunts[category][pick].msg, JB_MAX_TAUNT_LEN - 1);
        b->pending_chat_msg[JB_MAX_TAUNT_LEN - 1] = '\0';
        b->pending_chat_is_gg = true;
        b->pending_chat_queued_at = level.time;
        b->pending_chat_time = level.time + 0.35f + random() * 1.9f;
        return;
    }

    pick = jb_pick_matching_entry(b->profile.taunts[category], cnt, event_conds, b->last_taunt_idx[category]);
    if (pick < 0)
        return;

    base_prob = (b->profile.chat_rate / 6.0f) * 0.34f;
    if (category == JB_T_TEAMS)
        base_prob = 0.65f;
    else if (category == JB_T_MULTIKILL || category == JB_T_STEAL)
        base_prob *= 1.55f;
    if (b->profile.taunts[category][pick].cond_mask != JB_TC_ANY)
        base_prob *= 1.35f; /* Reward exact situational match! */
    prob = base_prob * chance_mult;
    if (prob > 0.78f) prob = 0.78f;
    if (random() > prob)
        return;

    b->last_taunt_idx[category] = pick;
    strncpy(b->pending_chat_msg, b->profile.taunts[category][pick].msg, JB_MAX_TAUNT_LEN - 1);
    b->pending_chat_msg[JB_MAX_TAUNT_LEN - 1] = '\0';
    b->pending_chat_is_gg = false;
    b->pending_chat_queued_at = level.time;
    b->pending_chat_time = level.time + 0.8f + random() * 1.3f;
    b->next_chat_time = level.time + 14.0f + (18.0f / (b->profile.chat_rate + 0.4f));
}

void JB_QueueTaunt(edict_t *bot_ent, int category, float chance_mult)
{
    JB_QueueTauntEx(bot_ent, category, JB_TC_ANY, chance_mult);
}

void JB_QueueDirectedTaunt(edict_t *bot_ent, edict_t *other_ent, qboolean is_kill,
                           unsigned short event_conds, float chance_mult)
{
    jb_bot_t *b = JB_GetBot(bot_ent);
    char nick[24], formatted[JB_MAX_TAUNT_LEN];
    const jb_taunt_entry_t *arr;
    int cnt, pick;
    float prob;

    if (!b || !other_ent || !jb_chat || jb_chat->value <= 0 || !JB_BehavEnabled(JB_BEHAV_CHAT))
        return;
    if (b->pending_chat_msg[0] || level.time < b->next_chat_time)
        return;
    if (level.time < jb_last_global_chat_time + 4.0f)
        return;

    arr = is_kill ? b->profile.directed_kill : b->profile.directed_death;
    cnt = is_kill ? b->profile.num_directed_kill : b->profile.num_directed_death;
    if (cnt <= 0)
        return;

    /* Safety guard: skip directed {name} taunt if target handle has < 2 usable letters */
    if (!JB_GetPlayerNickname(other_ent, nick, sizeof(nick)))
        return;

    pick = jb_pick_matching_entry(arr, cnt, event_conds, -1);
    if (pick < 0)
        return;

    prob = (0.32f + (b->profile.chat_rate / 10.0f) * 0.34f) * chance_mult;
    if (arr[pick].cond_mask != JB_TC_ANY)
        prob *= 1.35f;
    if (prob > 0.78f) prob = 0.78f;
    if (random() > prob)
        return;

    if (!jb_format_name_template(arr[pick].msg, nick, formatted, sizeof(formatted)))
        return;

    strncpy(b->pending_chat_msg, formatted, JB_MAX_TAUNT_LEN - 1);
    b->pending_chat_msg[JB_MAX_TAUNT_LEN - 1] = '\0';
    b->pending_chat_is_gg = false;
    b->pending_chat_queued_at = level.time;
    b->pending_chat_time = level.time + 0.9f + random() * 1.2f;
    b->next_chat_time = level.time + 20.0f + (18.0f / (b->profile.chat_rate + 0.4f));
}

void JB_QueueRivalTaunt(edict_t *bot_ent, edict_t *other_ent, qboolean is_kill, float chance_mult)
{
    jb_bot_t *b = JB_GetBot(bot_ent);
    char target_slug[32];
    int matches[JB_MAX_RIVAL_TAUNTS];
    int n_match = 0, i, pick;
    float prob;

    if (!b || !other_ent || !jb_chat || jb_chat->value <= 0 || !JB_BehavEnabled(JB_BEHAV_CHAT))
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
    b->pending_chat_is_gg = false;
    b->pending_chat_queued_at = level.time;
    b->pending_chat_time = level.time + 0.8f + random() * 1.2f;
    b->next_chat_time = level.time + 22.0f + (18.0f / (b->profile.chat_rate + 0.4f));
}

void JB_QueueGreetingReply(edict_t *bot_ent, float delay_sec)
{
    jb_bot_t *b = JB_GetBot(bot_ent);
    int cnt;
    const char *msg = "yo";

    if (!b || !jb_chat || jb_chat->value <= 0 || !JB_BehavEnabled(JB_BEHAV_CHAT))
        return;
    if (b->pending_chat_msg[0])
        return;

    cnt = b->profile.taunt_counts[JB_T_JOIN];
    if (cnt > 0)
        msg = b->profile.taunts[JB_T_JOIN][rand() % cnt].msg;
    else
        msg = (rand() & 1) ? "hi" : "yo";

    strncpy(b->pending_chat_msg, msg, JB_MAX_TAUNT_LEN - 1);
    b->pending_chat_msg[JB_MAX_TAUNT_LEN - 1] = '\0';
    b->pending_chat_is_gg = false;
    b->pending_chat_queued_at = level.time;
    b->pending_chat_time = level.time + delay_sec;
    b->next_chat_time = level.time + 15.0f;
}

void JB_ResetChatTimers(void)
{
    jb_last_global_chat_time = 0.0f;
}

void JB_PumpChat(edict_t *bot_ent, jb_bot_t *b)
{
    float min_spacing;
    qboolean safe_to_type;

    if (!b || !b->pending_chat_msg[0])
        return;
    if (level.time < b->pending_chat_time)
        return;
    if (!jb_chat || jb_chat->value <= 0 || !JB_BehavEnabled(JB_BEHAV_CHAT))
    {
        b->pending_chat_msg[0] = '\0';
        return;
    }

    /* Typing-when-safe delay: never type mid-gunfight while actively shooting/strafing a visible enemy! */
    safe_to_type = (level.intermissiontime || b->pending_chat_is_gg || !bot_ent ||
                    bot_ent->deadflag || !b->enemy || b->enemy_lost_time > 0.25f) ? true : false;
    if (!safe_to_type)
    {
        /* Defer while actively fighting; discard if the moment has grown stale (> 4.5s) */
        if (level.time - b->pending_chat_queued_at > 4.5f)
            b->pending_chat_msg[0] = '\0';
        return;
    }

    min_spacing = level.intermissiontime ? 0.35f : 2.5f;
    if (level.time >= jb_last_global_chat_time + min_spacing)
    {
        JB_Say(bot_ent, b->pending_chat_msg);
        jb_last_global_chat_time = level.time;
        b->pending_chat_msg[0] = '\0';
        b->pending_chat_is_gg = false;
    }
    else if (!level.intermissiontime && (level.time - b->pending_chat_queued_at > 4.5f))
    {
        b->pending_chat_msg[0] = '\0';
        b->pending_chat_is_gg = false;
    }
}
