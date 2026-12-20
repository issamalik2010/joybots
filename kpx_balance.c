/*
 * kpx_balance.c -- Persistent historical + last-round skill auto-balancer
 */

#include "kpx_balance.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

static float bal_clampf (float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float bal_fabsf (float v)
{
    return (v < 0.0f) ? -v : v;
}

static void bal_copy_str (char *dst, const char *src, int dst_sz)
{
    int i;
    if (!dst || dst_sz <= 0)
        return;
    if (!src)
    {
        dst[0] = '\0';
        return;
    }
    for (i = 0; i < dst_sz - 1 && src[i]; i++)
        dst[i] = src[i];
    dst[i] = '\0';
}

int KPX_Bal_IsBotName (const char *name)
{
    unsigned char c0;
    if (!name || !name[0])
        return 0;
    c0 = (unsigned char)name[0];
    if (c0 == '+' || c0 == 0xAB)
        return 1;
    if ((c0 & 0x7F) == '+' && (c0 & 0x80))
        return 1;
    return 0;
}

void KPX_Bal_NormalizeName (const char *name, char *out, int out_sz)
{
    int out_len = 0;
    int prev_sep = 1;
    const unsigned char *p;

    if (!out || out_sz <= 0)
        return;
    out[0] = '\0';
    if (!name)
        return;

    for (p = (const unsigned char *)name; *p && out_len < out_sz - 1; p++)
    {
        unsigned char c = (unsigned char)(*p & 0x7F);
        if (c < 32 || c == 127)
            continue;
        /* Skip whitespace/delimiters at start and collapse interior whitespace to '_' */
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
        {
            if (!prev_sep && out_len < out_sz - 1)
            {
                out[out_len++] = '_';
                prev_sep = 1;
            }
            continue;
        }
        /* Keep printable safe token characters */
        if (c == '#' || c == ';' || c == '"' || c == '\\')
            continue;
        if (c >= 'A' && c <= 'Z')
            c = (unsigned char)(c + ('a' - 'A'));
        out[out_len++] = (char)c;
        prev_sep = 0;
    }

    while (out_len > 0 && out[out_len - 1] == '_')
        out_len--;
    out[out_len] = '\0';
}

void KPX_Bal_Init (kpx_bal_store_t *st, const char *filepath)
{
    int i;
    if (!st)
        return;
    memset (st, 0, sizeof(*st));
    for (i = 0; i < KPX_BAL_MAX_SLOTS; i++)
        st->slots[i].last_swap_round = -999;
    if (filepath && filepath[0])
        bal_copy_str (st->filepath, filepath, (int)sizeof(st->filepath));
}

void KPX_Bal_ResetSlot (kpx_bal_store_t *st, int slot)
{
    if (!st || slot < 0 || slot >= KPX_BAL_MAX_SLOTS)
        return;
    memset (&st->slots[slot], 0, sizeof(st->slots[slot]));
    st->slots[slot].last_swap_round = -999;
}

static void bal_sync_slot_key (kpx_bal_store_t *st, int slot, const char *name)
{
    char key[KPX_BAL_KEY_LEN];
    if (!st || slot < 0 || slot >= KPX_BAL_MAX_SLOTS)
        return;
    KPX_Bal_NormalizeName (name, key, (int)sizeof(key));
    if (!key[0])
        return;
    if (st->slots[slot].key[0] && strcmp (st->slots[slot].key, key) != 0)
        KPX_Bal_ResetSlot (st, slot);
    bal_copy_str (st->slots[slot].key, key, KPX_BAL_KEY_LEN);
}

void KPX_Bal_NoteDeath (kpx_bal_store_t *st, int slot, const char *name)
{
    if (!st || slot < 0 || slot >= KPX_BAL_MAX_SLOTS)
        return;
    bal_sync_slot_key (st, slot, name);
    st->slots[slot].deaths_accum++;
}

void KPX_Bal_BeginRoundSlot (kpx_bal_store_t *st, int slot, const char *name,
                             int team, int start_score, int start_deaths)
{
    if (!st || slot < 0 || slot >= KPX_BAL_MAX_SLOTS)
        return;
    bal_sync_slot_key (st, slot, name);
    st->slots[slot].participated = 1;
    st->slots[slot].round_team = team;
    st->slots[slot].start_score = start_score;
    st->slots[slot].start_deaths = start_deaths;
    st->slots[slot].deaths_accum = 0;
}

static int bal_find_index_by_key (const kpx_bal_store_t *st, const char *key)
{
    int i;
    if (!st || !key || !key[0])
        return -1;
    for (i = 0; i < st->count; i++)
    {
        if (strcmp (st->records[i].key, key) == 0)
            return i;
    }
    return -1;
}

const kpx_bal_record_t *KPX_Bal_FindRecord (const kpx_bal_store_t *st, const char *name)
{
    char key[KPX_BAL_KEY_LEN];
    int idx;
    if (!st || !name)
        return NULL;
    KPX_Bal_NormalizeName (name, key, (int)sizeof(key));
    if (!key[0])
        return NULL;
    idx = bal_find_index_by_key (st, key);
    return (idx >= 0) ? &st->records[idx] : NULL;
}

static int bal_find_evict_index (const kpx_bal_store_t *st)
{
    int i, best = 0;
    for (i = 1; i < st->count; i++)
    {
        const kpx_bal_record_t *a = &st->records[i];
        const kpx_bal_record_t *b = &st->records[best];
        /* Prefer evicting bots before humans when table is full, otherwise LRU + fewest rounds */
        if (a->is_bot != b->is_bot)
        {
            if (a->is_bot)
                best = i;
            continue;
        }
        if (a->last_seen < b->last_seen ||
            (a->last_seen == b->last_seen && a->rounds < b->rounds))
        {
            best = i;
        }
    }
    return best;
}

static kpx_bal_record_t *bal_get_or_create (kpx_bal_store_t *st, const char *key,
                                            int is_bot, long long now_ts)
{
    int idx;
    kpx_bal_record_t *rec;

    if (!st || !key || !key[0])
        return NULL;

    idx = bal_find_index_by_key (st, key);
    if (idx >= 0)
        return &st->records[idx];

    if (st->count < KPX_BAL_MAX_HISTORY)
        idx = st->count++;
    else
        idx = bal_find_evict_index (st);

    rec = &st->records[idx];
    memset (rec, 0, sizeof(*rec));
    bal_copy_str (rec->key, key, KPX_BAL_KEY_LEN);
    rec->ema_rating = KPX_BAL_DEFAULT_RATING;
    rec->last_seen = now_ts;
    rec->is_bot = is_bot ? 1 : 0;
    return rec;
}

float KPX_Bal_ComputePerfCrash (int kills, int deaths, int survived, int won_round)
{
    float perf;
    if (kills < 0) kills = 0;
    if (deaths < 0) deaths = 0;
    perf = KPX_BAL_DEFAULT_RATING
         + (float)kills * 145.0f
         - (float)deaths * 75.0f
         + (survived ? 65.0f : 0.0f)
         + (float)won_round * 70.0f;
    return bal_clampf (perf, KPX_BAL_MIN_RATING, KPX_BAL_MAX_RATING);
}

float KPX_Bal_ComputePerfBagman (int frags, int deaths, int deposited, int stolen,
                                 float minutes, int won_match)
{
    float mins = (minutes < 1.0f) ? 1.0f : minutes;
    float conf = bal_clampf (minutes / 3.0f, 0.25f, 1.0f);
    float kd_term = bal_clampf (((float)(frags - deaths) / mins) * 35.0f, -280.0f, 380.0f);
    float frag_rate = bal_clampf ((((float)frags / mins) - 1.2f) * 70.0f, -220.0f, 320.0f);
    float obj_rate = ((float)deposited + 0.5f * (float)stolen) / mins;
    float obj_term = bal_clampf ((obj_rate - 120.0f) * 0.75f, -200.0f, 340.0f);
    float win_term = (float)won_match * 65.0f;
    float perf = KPX_BAL_DEFAULT_RATING + conf * (kd_term + frag_rate + obj_term + win_term);
    return bal_clampf (perf, KPX_BAL_MIN_RATING, KPX_BAL_MAX_RATING);
}

float KPX_Bal_ComputePerfTDM (int frags, int deaths, float minutes, int won_match)
{
    float mins = (minutes < 1.0f) ? 1.0f : minutes;
    float conf = bal_clampf (minutes / 3.0f, 0.25f, 1.0f);
    float kd_term = bal_clampf (((float)(frags - deaths) / mins) * 48.0f, -340.0f, 440.0f);
    float frag_rate = bal_clampf ((((float)frags / mins) - 1.4f) * 85.0f, -240.0f, 360.0f);
    float win_term = (float)won_match * 65.0f;
    float perf = KPX_BAL_DEFAULT_RATING + conf * (kd_term + frag_rate + win_term);
    return bal_clampf (perf, KPX_BAL_MIN_RATING, KPX_BAL_MAX_RATING);
}

void KPX_Bal_RecordPerformance (kpx_bal_store_t *st, int slot, const char *name,
                                int is_bot, float perf, int frags, int deaths,
                                int obj, int won, long long now_ts)
{
    char key[KPX_BAL_KEY_LEN];
    kpx_bal_record_t *rec;
    float alpha;

    if (!st || !name || !name[0])
        return;

    KPX_Bal_NormalizeName (name, key, (int)sizeof(key));
    if (!key[0])
        return;

    if (now_ts <= 0)
        now_ts = (long long)time (NULL);

    perf = bal_clampf (perf, KPX_BAL_MIN_RATING, KPX_BAL_MAX_RATING);
    if (!is_bot && KPX_Bal_IsBotName (name))
        is_bot = 1;

    rec = bal_get_or_create (st, key, is_bot, now_ts);
    if (rec)
    {
        alpha = (rec->rounds < 5) ? (1.0f / (float)(rec->rounds + 2)) : 0.18f;
        rec->ema_rating = bal_clampf (rec->ema_rating * (1.0f - alpha) + perf * alpha,
                                      KPX_BAL_MIN_RATING, KPX_BAL_MAX_RATING);
        rec->rounds++;
        if (frags > 0) rec->frags += frags;
        if (deaths > 0) rec->deaths += deaths;
        if (obj > 0) rec->obj += obj;
        if (won > 0) rec->wins++;
        else if (won < 0) rec->losses++;
        rec->last_seen = now_ts;
        rec->is_bot = is_bot ? 1 : 0;
        st->dirty = 1;
    }

    if (slot >= 0 && slot < KPX_BAL_MAX_SLOTS)
    {
        bal_sync_slot_key (st, slot, name);
        st->slots[slot].has_last_round = 1;
        st->slots[slot].last_round_perf = perf;
        st->slots[slot].participated = 0;
    }
}

float KPX_Bal_GetEffectiveRating (const kpx_bal_store_t *st, int slot, const char *name)
{
    char key[KPX_BAL_KEY_LEN];
    const kpx_bal_record_t *rec = NULL;
    float hist_ema = KPX_BAL_DEFAULT_RATING;
    int hist_rounds = 0;
    int has_last = 0;
    float last_perf = KPX_BAL_DEFAULT_RATING;

    if (!st || !name || !name[0])
        return KPX_BAL_DEFAULT_RATING;

    KPX_Bal_NormalizeName (name, key, (int)sizeof(key));
    if (!key[0])
        return KPX_BAL_DEFAULT_RATING;

    {
        int idx = bal_find_index_by_key (st, key);
        if (idx >= 0)
        {
            rec = &st->records[idx];
            hist_ema = rec->ema_rating;
            hist_rounds = rec->rounds;
        }
    }

    if (slot >= 0 && slot < KPX_BAL_MAX_SLOTS)
    {
        const kpx_bal_slot_t *sl = &st->slots[slot];
        if (sl->has_last_round && sl->key[0] && strcmp (sl->key, key) == 0)
        {
            has_last = 1;
            last_perf = sl->last_round_perf;
        }
    }

    if (has_last)
    {
        /* Blend historical EMA with last-round performance (35%..75% last round depending on history depth) */
        float hist_w = bal_clampf (0.25f + 0.08f * (float)hist_rounds, 0.25f, 0.65f);
        if (!rec)
            hist_w = 0.20f;
        return bal_clampf (hist_w * hist_ema + (1.0f - hist_w) * last_perf,
                           KPX_BAL_MIN_RATING, KPX_BAL_MAX_RATING);
    }

    return bal_clampf (hist_ema, KPX_BAL_MIN_RATING, KPX_BAL_MAX_RATING);
}

int KPX_Bal_Load (kpx_bal_store_t *st, const char *filepath)
{
    FILE *fp;
    char line[256];

    if (!st)
        return 0;

    if (filepath && filepath[0])
        bal_copy_str (st->filepath, filepath, (int)sizeof(st->filepath));

    st->loaded = 1;
    st->count = 0;
    st->dirty = 0;

    if (!st->filepath[0])
        return 0;

    fp = fopen (st->filepath, "r");
    if (!fp)
        return 0;

    while (fgets (line, sizeof(line), fp))
    {
        char key[KPX_BAL_KEY_LEN];
        float ema = KPX_BAL_DEFAULT_RATING;
        int rounds = 0, frags = 0, deaths = 0, obj = 0, wins = 0, losses = 0, is_bot = 0;
        long long last_seen = 0;
        int n;
        char *p = line;

        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '\0' || *p == '\r' || *p == '\n' || *p == '#')
            continue;

        n = sscanf (p, "%47s %f %d %d %d %d %d %d %lld %d",
                    key, &ema, &rounds, &frags, &deaths, &obj, &wins, &losses, &last_seen, &is_bot);
        if (n < 3)
            continue;
        if (strcmp (key, "KPXBAL") == 0)
            continue;
        if (rounds < 0) rounds = 0;
        if (frags < 0) frags = 0;
        if (deaths < 0) deaths = 0;
        if (obj < 0) obj = 0;
        if (wins < 0) wins = 0;
        if (losses < 0) losses = 0;

        {
            char norm[KPX_BAL_KEY_LEN];
            kpx_bal_record_t *rec;
            KPX_Bal_NormalizeName (key, norm, (int)sizeof(norm));
            if (!norm[0])
                continue;
            rec = bal_get_or_create (st, norm, is_bot, last_seen);
            if (rec)
            {
                rec->ema_rating = bal_clampf (ema, KPX_BAL_MIN_RATING, KPX_BAL_MAX_RATING);
                rec->rounds = rounds;
                rec->frags = frags;
                rec->deaths = deaths;
                rec->obj = obj;
                rec->wins = wins;
                rec->losses = losses;
                rec->last_seen = last_seen;
                rec->is_bot = is_bot ? 1 : 0;
            }
        }
    }

    fclose (fp);
    return 1;
}

int KPX_Bal_Save (kpx_bal_store_t *st)
{
    char tmppath[280];
    FILE *fp;
    int i;
    int direct = 0;

    if (!st || !st->filepath[0])
        return 0;

    snprintf (tmppath, sizeof(tmppath), "%s.tmp", st->filepath);
    fp = fopen (tmppath, "w");
    if (!fp)
    {
        fp = fopen (st->filepath, "w");
        if (!fp)
            return 0;
        direct = 1;
    }

    fprintf (fp, "# KPX Auto-Balance Historical Skill Store\n");
    fprintf (fp, "KPXBAL 1\n");
    for (i = 0; i < st->count; i++)
    {
        const kpx_bal_record_t *r = &st->records[i];
        if (!r->key[0])
            continue;
        fprintf (fp, "%s %.2f %d %d %d %d %d %d %lld %d\n",
                 r->key, r->ema_rating, r->rounds, r->frags, r->deaths,
                 r->obj, r->wins, r->losses, r->last_seen, r->is_bot ? 1 : 0);
    }

    if (fclose (fp) != 0)
    {
        if (!direct)
            remove (tmppath);
        return 0;
    }

    if (!direct)
    {
#ifdef _WIN32
        if (!MoveFileExA (tmppath, st->filepath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            remove (st->filepath);
            if (rename (tmppath, st->filepath) != 0)
            {
                remove (tmppath);
                return 0;
            }
        }
#else
        if (rename (tmppath, st->filepath) != 0)
        {
            remove (tmppath);
            return 0;
        }
#endif
    }

    st->dirty = 0;
    return 1;
}

static int bal_is_recently_swapped (const kpx_bal_store_t *st, int slot, const char *name)
{
    char key[KPX_BAL_KEY_LEN];
    if (!st || slot < 0 || slot >= KPX_BAL_MAX_SLOTS || !name)
        return 0;
    KPX_Bal_NormalizeName (name, key, (int)sizeof(key));
    if (!key[0] || strcmp (st->slots[slot].key, key) != 0)
        return 0;
    return ((st->round_seq - st->slots[slot].last_swap_round) <= 1) ? 1 : 0;
}

static void bal_eval_assignment (const int *assign, const float *ratings, const int *cur_team,
                                 const int *is_bot, const int *recent, int n, int has_bots,
                                 float *out_imbalance, float *out_cost,
                                 float *out_s1, float *out_s2, int *out_swaps)
{
    float s1 = 0.0f, s2 = 0.0f;
    float h1 = 0.0f, h2 = 0.0f;
    int swaps = 0, rswaps = 0;
    int i;
    float imb;

    for (i = 0; i < n; i++)
    {
        if (assign[i] == 1)
        {
            s1 += ratings[i];
            if (!is_bot[i]) h1 += ratings[i];
        }
        else
        {
            s2 += ratings[i];
            if (!is_bot[i]) h2 += ratings[i];
        }
        if (assign[i] != cur_team[i])
        {
            swaps++;
            if (recent[i])
                rswaps++;
        }
    }

    imb = bal_fabsf (s1 - s2);
    if (has_bots)
        imb += 0.35f * bal_fabsf (h1 - h2);

    *out_imbalance = imb;
    *out_cost = imb + 28.0f * (float)swaps + 75.0f * (float)rswaps;
    *out_s1 = s1;
    *out_s2 = s2;
    *out_swaps = swaps;
}

int KPX_Bal_ComputeBalance (kpx_bal_store_t *st, kpx_bal_player_t *players,
                            int count, kpx_bal_result_t *out_res)
{
    float ratings[KPX_BAL_MAX_SLOTS];
    int cur_team[KPX_BAL_MAX_SLOTS];
    int is_bot[KPX_BAL_MAX_SLOTS];
    int recent[KPX_BAL_MAX_SLOTS];
    int best_assign[KPX_BAL_MAX_SLOTS];
    int n, i;
    int total_humans = 0, has_bots = 0;
    int cur_n1 = 0, cur_n2 = 0, cur_h1 = 0, cur_h2 = 0;
    int n_small, n_large, h_small, h_large;
    int cur_counts_ok;
    float cur_imb = 0.0f, cur_cost = 0.0f, cur_s1 = 0.0f, cur_s2 = 0.0f;
    int cur_swaps = 0;
    float best_cost = 1e30f, best_imb = 1e30f, best_s1 = 0.0f, best_s2 = 0.0f;
    int best_swaps = 0;

    if (out_res)
        memset (out_res, 0, sizeof(*out_res));
    if (!players || count <= 0)
        return 0;

    n = (count > KPX_BAL_MAX_SLOTS) ? KPX_BAL_MAX_SLOTS : count;

    for (i = 0; i < n; i++)
    {
        players[i].swapped = 0;
        cur_team[i] = (players[i].team == 2) ? 2 : 1;
        is_bot[i] = (players[i].is_bot || KPX_Bal_IsBotName (players[i].name)) ? 1 : 0;
        if (is_bot[i])
            has_bots = 1;
        else
            total_humans++;

        ratings[i] = st ? KPX_Bal_GetEffectiveRating (st, players[i].slot, players[i].name)
                        : KPX_BAL_DEFAULT_RATING;
        players[i].eff_rating = ratings[i];
        recent[i] = st ? bal_is_recently_swapped (st, players[i].slot, players[i].name) : 0;

        if (cur_team[i] == 1)
        {
            cur_n1++;
            if (!is_bot[i]) cur_h1++;
        }
        else
        {
            cur_n2++;
            if (!is_bot[i]) cur_h2++;
        }
        best_assign[i] = cur_team[i];
    }

    bal_eval_assignment (cur_team, ratings, cur_team, is_bot, recent, n, has_bots,
                         &cur_imb, &cur_cost, &cur_s1, &cur_s2, &cur_swaps);

    if (n < 2)
    {
        if (out_res)
        {
            out_res->before_diff = bal_fabsf (cur_s1 - cur_s2);
            out_res->after_diff = out_res->before_diff;
            out_res->team1_rating = cur_s1;
            out_res->team2_rating = cur_s2;
        }
        return 0;
    }

    n_small = n / 2;
    n_large = (n + 1) / 2;
    h_small = total_humans / 2;
    h_large = (total_humans + 1) / 2;

    cur_counts_ok = (abs (cur_n1 - cur_n2) <= 1) && (abs (cur_h1 - cur_h2) <= 1);

    if (n <= 16)
    {
        /* Exact optimal subset enumeration using Gosper's hack (at most C(16,8)/2 = 6435 states) */
        unsigned int mask = (1u << n_small) - 1u;
        unsigned int limit = 1u << n;
        int even_n = (n_small == n_large);

        while (mask < limit)
        {
            if (!even_n || (mask & 1u) == 0u)
            {
                int h_mask = 0;
                for (i = 0; i < n; i++)
                {
                    if ((mask & (1u << i)) && !is_bot[i])
                        h_mask++;
                }

                if (h_mask == h_small || h_mask == h_large)
                {
                    int orient;
                    for (orient = 0; orient < 2; orient++)
                    {
                        int cand[16];
                        float imb, cost, s1, s2;
                        int sw;
                        for (i = 0; i < n; i++)
                        {
                            int in_m = (mask & (1u << i)) ? 1 : 0;
                            cand[i] = orient ? (in_m ? 2 : 1) : (in_m ? 1 : 2);
                        }
                        bal_eval_assignment (cand, ratings, cur_team, is_bot, recent, n, has_bots,
                                             &imb, &cost, &s1, &s2, &sw);
                        if (cost < best_cost - 1e-4f ||
                            (bal_fabsf (cost - best_cost) <= 1e-4f && sw < best_swaps))
                        {
                            best_cost = cost;
                            best_imb = imb;
                            best_s1 = s1;
                            best_s2 = s2;
                            best_swaps = sw;
                            memcpy (best_assign, cand, (size_t)n * sizeof(int));
                        }
                    }
                }
            }

            {
                unsigned int c = mask & (unsigned int)(-(int)mask);
                unsigned int r = mask + c;
                if (r == 0u)
                    break;
                mask = (((r ^ mask) >> 2) / c) | r;
            }
        }
    }
    else
    {
        /* Large lobby (N > 16): rating-sorted draft respecting human/total counts + 2-opt refinement */
        int order[KPX_BAL_MAX_SLOTS];
        int cand_a[KPX_BAL_MAX_SLOTS], cand_b[KPX_BAL_MAX_SLOTS];
        int a_n1 = 0, a_n2 = 0, a_h1 = 0, a_h2 = 0;
        float sum1 = 0.0f, sum2 = 0.0f;
        int j, improved;

        for (i = 0; i < n; i++)
            order[i] = i;

        /* Insertion sort: humans first (descending rating), then bots (descending rating) */
        for (i = 1; i < n; i++)
        {
            int key_i = order[i];
            j = i - 1;
            while (j >= 0)
            {
                int prev = order[j];
                int swap_needed = 0;
                if (is_bot[prev] != is_bot[key_i])
                    swap_needed = is_bot[prev] > is_bot[key_i];
                else if (ratings[prev] < ratings[key_i])
                    swap_needed = 1;
                if (!swap_needed)
                    break;
                order[j + 1] = order[j];
                j--;
            }
            order[j + 1] = key_i;
        }

        for (i = 0; i < n; i++)
        {
            int idx = order[i];
            int pick = 1;
            int can1 = (a_n1 < n_large) && (is_bot[idx] || a_h1 < h_large);
            int can2 = (a_n2 < n_large) && (is_bot[idx] || a_h2 < h_large);

            if (!can1) pick = 2;
            else if (!can2) pick = 1;
            else if (!is_bot[idx] && a_h1 != a_h2) pick = (a_h1 < a_h2) ? 1 : 2;
            else if (a_n1 != a_n2 && (a_n1 >= n_small || a_n2 >= n_small)) pick = (a_n1 < a_n2) ? 1 : 2;
            else pick = (sum1 <= sum2) ? 1 : 2;

            cand_a[idx] = pick;
            if (pick == 1)
            {
                a_n1++;
                if (!is_bot[idx]) a_h1++;
                sum1 += ratings[idx];
            }
            else
            {
                a_n2++;
                if (!is_bot[idx]) a_h2++;
                sum2 += ratings[idx];
            }
        }

        /* 2-opt swaps on pure skill imbalance preserving human & total counts */
        for (improved = 1; improved; )
        {
            float base_imb, base_cost, s1, s2;
            int sw;
            improved = 0;
            bal_eval_assignment (cand_a, ratings, cur_team, is_bot, recent, n, has_bots,
                                 &base_imb, &base_cost, &s1, &s2, &sw);
            for (i = 0; i < n && !improved; i++)
            {
                for (j = i + 1; j < n; j++)
                {
                    if (cand_a[i] == cand_a[j] || is_bot[i] != is_bot[j])
                        continue;
                    {
                        int tmp = cand_a[i];
                        float imb2, cost2, ts1, ts2;
                        int sw2;
                        cand_a[i] = cand_a[j];
                        cand_a[j] = tmp;
                        bal_eval_assignment (cand_a, ratings, cur_team, is_bot, recent, n, has_bots,
                                             &imb2, &cost2, &ts1, &ts2, &sw2);
                        if (imb2 < base_imb - 0.5f)
                        {
                            improved = 1;
                            break;
                        }
                        cand_a[j] = cand_a[i];
                        cand_a[i] = tmp;
                    }
                }
            }
        }

        /* Evaluate both orientations to minimize swaps, then refine with full cost */
        for (i = 0; i < n; i++)
            cand_b[i] = (cand_a[i] == 1) ? 2 : 1;

        {
            float imb_a, cost_a, s1_a, s2_a;
            float imb_b, cost_b, s1_b, s2_b;
            int sw_a, sw_b;
            bal_eval_assignment (cand_a, ratings, cur_team, is_bot, recent, n, has_bots,
                                 &imb_a, &cost_a, &s1_a, &s2_a, &sw_a);
            bal_eval_assignment (cand_b, ratings, cur_team, is_bot, recent, n, has_bots,
                                 &imb_b, &cost_b, &s1_b, &s2_b, &sw_b);
            if (cost_b < cost_a)
            {
                memcpy (best_assign, cand_b, (size_t)n * sizeof(int));
                best_cost = cost_b; best_imb = imb_b; best_s1 = s1_b; best_s2 = s2_b; best_swaps = sw_b;
            }
            else
            {
                memcpy (best_assign, cand_a, (size_t)n * sizeof(int));
                best_cost = cost_a; best_imb = imb_a; best_s1 = s1_a; best_s2 = s2_a; best_swaps = sw_a;
            }
        }

        for (improved = 1; improved; )
        {
            improved = 0;
            for (i = 0; i < n && !improved; i++)
            {
                for (j = i + 1; j < n; j++)
                {
                    if (best_assign[i] == best_assign[j] || is_bot[i] != is_bot[j])
                        continue;
                    {
                        int tmp = best_assign[i];
                        float imb2, cost2, ts1, ts2;
                        int sw2;
                        best_assign[i] = best_assign[j];
                        best_assign[j] = tmp;
                        bal_eval_assignment (best_assign, ratings, cur_team, is_bot, recent, n, has_bots,
                                             &imb2, &cost2, &ts1, &ts2, &sw2);
                        if (cost2 < best_cost - 0.5f)
                        {
                            best_cost = cost2;
                            best_imb = imb2;
                            best_s1 = ts1;
                            best_s2 = ts2;
                            best_swaps = sw2;
                            improved = 1;
                            break;
                        }
                        best_assign[j] = best_assign[i];
                        best_assign[i] = tmp;
                    }
                }
            }
        }
    }

    if (st)
        st->round_seq++;

    /* Stability hysteresis: if counts are already valid, only swap for meaningful skill improvement */
    if (cur_counts_ok && (cur_imb <= 95.0f || (cur_imb - best_imb) < 110.0f))
    {
        if (out_res)
        {
            out_res->swaps = 0;
            out_res->before_diff = bal_fabsf (cur_s1 - cur_s2);
            out_res->after_diff = out_res->before_diff;
            out_res->team1_rating = cur_s1;
            out_res->team2_rating = cur_s2;
        }
        return 0;
    }

    best_swaps = 0;
    for (i = 0; i < n; i++)
    {
        if (best_assign[i] != cur_team[i])
        {
            players[i].team = best_assign[i];
            players[i].swapped = 1;
            best_swaps++;
            if (st && players[i].slot >= 0 && players[i].slot < KPX_BAL_MAX_SLOTS)
            {
                bal_sync_slot_key (st, players[i].slot, players[i].name);
                st->slots[players[i].slot].last_swap_round = st->round_seq;
            }
        }
        else
        {
            players[i].team = cur_team[i];
            players[i].swapped = 0;
        }
    }

    if (out_res)
    {
        out_res->swaps = best_swaps;
        out_res->before_diff = bal_fabsf (cur_s1 - cur_s2);
        out_res->after_diff = bal_fabsf (best_s1 - best_s2);
        out_res->team1_rating = best_s1;
        out_res->team2_rating = best_s2;
    }
    return best_swaps;
}

int KPX_Bal_PickJoinTeam (const kpx_bal_store_t *st, const kpx_bal_player_t *existing,
                          int count, const char *joiner_name, int joiner_is_bot)
{
    int n1 = 0, n2 = 0, h1 = 0, h2 = 0;
    float s1 = 0.0f, s2 = 0.0f;
    int i;

    (void)joiner_name;
    if (!joiner_is_bot && joiner_name && KPX_Bal_IsBotName (joiner_name))
        joiner_is_bot = 1;

    for (i = 0; i < count; i++)
    {
        float r = st ? KPX_Bal_GetEffectiveRating (st, existing[i].slot, existing[i].name)
                     : KPX_BAL_DEFAULT_RATING;
        int bot = (existing[i].is_bot || KPX_Bal_IsBotName (existing[i].name)) ? 1 : 0;
        if (existing[i].team == 1)
        {
            n1++;
            if (!bot) h1++;
            s1 += r;
        }
        else if (existing[i].team == 2)
        {
            n2++;
            if (!bot) h2++;
            s2 += r;
        }
    }

    if (n1 < n2) return 1;
    if (n2 < n1) return 2;

    if (!joiner_is_bot)
    {
        if (h1 < h2) return 1;
        if (h2 < h1) return 2;
    }

    return (s1 <= s2) ? 1 : 2;
}
