/*
 * kpx_balance.h -- Persistent historical + last-round skill auto-balancer
 *
 * Self-contained C11 module shared across KPX game DLLs (Monkey Mod, Crash,
 * and stock/ragdoll gamex86_kpx.dll) plus offline unit tests (balance_test).
 */

#ifndef KPX_BALANCE_H
#define KPX_BALANCE_H

#ifdef __cplusplus
extern "C" {
#endif

#define KPX_BAL_MAX_HISTORY     256
#define KPX_BAL_MAX_SLOTS       64
#define KPX_BAL_KEY_LEN         48
#define KPX_BAL_DEFAULT_RATING  1000.0f
#define KPX_BAL_MIN_RATING      500.0f
#define KPX_BAL_MAX_RATING      2000.0f

typedef struct kpx_bal_record_s
{
    char      key[KPX_BAL_KEY_LEN];
    float     ema_rating;
    int       rounds;
    int       frags;
    int       deaths;
    int       obj;
    int       wins;
    int       losses;
    long long last_seen;
    int       is_bot;
} kpx_bal_record_t;

typedef struct kpx_bal_slot_s
{
    char  key[KPX_BAL_KEY_LEN];
    int   participated;
    int   round_team;
    int   start_score;
    int   start_deaths;
    int   deaths_accum;
    int   has_last_round;
    float last_round_perf;
    int   last_swap_round;
} kpx_bal_slot_t;

typedef struct kpx_bal_store_s
{
    kpx_bal_record_t records[KPX_BAL_MAX_HISTORY];
    int              count;
    int              loaded;
    int              dirty;
    int              round_seq;
    char             filepath[260];
    kpx_bal_slot_t   slots[KPX_BAL_MAX_SLOTS];
} kpx_bal_store_t;

typedef struct kpx_bal_player_s
{
    int         slot;       /* 0..KPX_BAL_MAX_SLOTS-1, or -1 if stateless */
    const char *name;
    int         team;       /* input: current team (1 or 2); output: balanced team (1 or 2) */
    int         is_bot;     /* 0 = human, 1 = bot (also auto-detected by name prefix) */
    float       eff_rating; /* output: blended rating used during balance */
    int         swapped;    /* output: 1 if team changed */
} kpx_bal_player_t;

typedef struct kpx_bal_result_s
{
    int   swaps;
    float before_diff;
    float after_diff;
    float team1_rating;
    float team2_rating;
} kpx_bal_result_t;

void KPX_Bal_Init (kpx_bal_store_t *st, const char *filepath);
int  KPX_Bal_Load (kpx_bal_store_t *st, const char *filepath);
int  KPX_Bal_Save (kpx_bal_store_t *st);

void KPX_Bal_NormalizeName (const char *name, char *out, int out_sz);
int  KPX_Bal_IsBotName (const char *name);

void KPX_Bal_ResetSlot (kpx_bal_store_t *st, int slot);
void KPX_Bal_NoteDeath (kpx_bal_store_t *st, int slot, const char *name);
void KPX_Bal_BeginRoundSlot (kpx_bal_store_t *st, int slot, const char *name,
                             int team, int start_score, int start_deaths);

float KPX_Bal_ComputePerfCrash (int kills, int deaths, int survived, int won_round);
float KPX_Bal_ComputePerfBagman (int frags, int deaths, int deposited, int stolen,
                                 float minutes, int won_match);
float KPX_Bal_ComputePerfTDM (int frags, int deaths, float minutes, int won_match);

void KPX_Bal_RecordPerformance (kpx_bal_store_t *st, int slot, const char *name,
                                int is_bot, float perf, int frags, int deaths,
                                int obj, int won, long long now_ts);

const kpx_bal_record_t *KPX_Bal_FindRecord (const kpx_bal_store_t *st, const char *name);
float KPX_Bal_GetEffectiveRating (const kpx_bal_store_t *st, int slot, const char *name);

int KPX_Bal_ComputeBalance (kpx_bal_store_t *st, kpx_bal_player_t *players,
                            int count, kpx_bal_result_t *out_res);

int KPX_Bal_PickJoinTeam (const kpx_bal_store_t *st, const kpx_bal_player_t *existing,
                          int count, const char *joiner_name, int joiner_is_bot);

#ifdef __cplusplus
}
#endif

#endif /* KPX_BALANCE_H */
