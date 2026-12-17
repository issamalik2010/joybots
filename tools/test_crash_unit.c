/*
 * test_crash_unit.c -- Deterministic Crash 0.6d + JoyBots tactical AI unit test suite.
 *
 * Covers:
 *   1. Landmark discovery (trigger_bomb, trigger_vip, trigger_unlock)
 *   2. Crouched 4s bomb plant & locked door redirect
 *   3. Bomb plant/defuse caution (solo threat abort, covered plant/defuse, <8s desperate defuse)
 *   4. VIP Deagle-first weapon selection & Crowbar fallback
 *   5. Human radio command adherence
 *   6. MATCH_HOLD_DELAY=30 freeze-time & Crash 0.6d round-end hooks
 *   7. Bug #1: 2v2 Mafia firing fix (no dry-clip ping-pong, crouched defuser LOS/aim/fire,
 *      live vs dead friendly-fire lane clearing, dry-clip reload release)
 *   8. Crash tactical cover: low-obstacle crouch-fire, waist-high cover duck, hurt/reload cover retreat
 *   9. Radio chatter deduplication across teammates within radius + zero bot cprintf/unicast
 *  10. VIP defensive caution (trail behind bodyguards, retreat when hurt/threatened, solo break when clear/alone)
 *  11. Unknown-level explorer ("wanderer") per-team assignment & unvisited frontier selection
 *  12. func_explosive blocker detection (multi-height vents/grates, stuck proximity scan, dmg>0)
 *  13. Crash team-skin consistency (Team 1 = 056 057, Team 2 = 031 031)
 */

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../bot/jb_bot.h"

#ifdef _WIN32
__declspec(dllimport) void *__stdcall LoadLibraryA(const char *lpLibFileName);
__declspec(dllimport) void *__stdcall GetProcAddress(void *hModule, const char *lpProcName);
__declspec(dllimport) int   __stdcall FreeLibrary(void *hLibModule);
#endif

game_import_t    gi;
game_export_ex_t globals_ex;
game_locals_t    game;
level_locals_t   level;
edict_t          *g_edicts = NULL;

static edict_t   mock_edicts[96];
static gclient_t mock_clients[MAX_CLIENTS];

cvar_t cvar_maxclients, cvar_teamplay, cvar_chat, cvar_skill, cvar_timelimit;
cvar_t cvar_dmflags, cvar_debug, cvar_save_knowledge, cvar_use_nod_hints;
cvar_t cvar_flood_msgs, cvar_flood_persecond, cvar_flood_waitdelay;
cvar_t cvar_name_prefix, cvar_sv_reload_cancel, cvar_sv_gravity, cvar_g_cashspawndelay;
cvar_t cvar_explore_pacifist;
cvar_t cvar_jb_crash_bot_vip, cvar_jb_crash_bot_bomb;
cvar_t cvar_crash_round_hold, cvar_sv_no_weapon_rng;

cvar_t *maxclients       = &cvar_maxclients;
cvar_t *teamplay         = &cvar_teamplay;
cvar_t *jb_chat          = &cvar_chat;
cvar_t *jb_skill         = &cvar_skill;
cvar_t *timelimit        = &cvar_timelimit;
cvar_t *dmflags          = &cvar_dmflags;
cvar_t *jb_debug         = &cvar_debug;
cvar_t *jb_save_knowledge = &cvar_save_knowledge;
cvar_t *jb_use_nod_hints = &cvar_use_nod_hints;
cvar_t *jb_name_prefix   = &cvar_name_prefix;
cvar_t *sv_reload_cancel = &cvar_sv_reload_cancel;
cvar_t *sv_gravity       = &cvar_sv_gravity;
cvar_t *g_cashspawndelay = &cvar_g_cashspawndelay;
cvar_t *jb_explore_pacifist = &cvar_explore_pacifist;
cvar_t *flood_msgs       = &cvar_flood_msgs;
cvar_t *flood_persecond  = &cvar_flood_persecond;
cvar_t *flood_waitdelay  = &cvar_flood_waitdelay;
cvar_t *jb_crash_bot_vip = &cvar_jb_crash_bot_vip;
cvar_t *jb_crash_bot_bomb = &cvar_jb_crash_bot_bomb;
cvar_t *crash_round_hold = &cvar_crash_round_hold;
cvar_t *sv_no_weapon_rng = &cvar_sv_no_weapon_rng;

jb_bot_t           jb_bots[MAX_CLIENTS];
jb_trail_t         jb_trails[MAX_CLIENTS];
jb_player_track_t  jb_player_track[MAX_CLIENTS];
gitem_t            itemlist[32];
vec3_t             vec3_origin = { 0, 0, 0 };

static unsigned int mock_mask = JB_BEHAV_ALL;
static int          mock_bot_cprintf_count = 0;
static int          mock_human_cprintf_count = 0;
static int          mock_bot_unicast_count = 0;
static int          mock_human_unicast_count = 0;
static int          mock_use_weapon_calls = 0;

/* Configurable trace hook for geometry, low cover, crouched defuser, FF & func_explosive tests */
typedef trace_t (*mock_trace_hook_t)(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *passent, int mask);
static mock_trace_hook_t mock_trace_hook = NULL;

static trace_t mock_trace(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *passent, int mask)
{
    trace_t tr;
    if (mock_trace_hook)
        return mock_trace_hook(start, mins, maxs, end, passent, mask);
    (void)start; (void)mins; (void)maxs; (void)passent; (void)mask;
    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    VectorCopy(end, tr.endpos);
    return tr;
}

static qboolean mock_inPVS(vec3_t p1, vec3_t p2)
{
    (void)p1; (void)p2;
    return true;
}

static int mock_pointcontents(vec3_t point)
{
    (void)point;
    return 0;
}

static void mock_dprintf(char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

static void mock_cprintf(edict_t *ent, int printlevel, char *fmt, ...)
{
    (void)printlevel; (void)fmt;
    if (ent && ent->jb_is_bot)
        mock_bot_cprintf_count++;
    else
        mock_human_cprintf_count++;
}

static int mock_soundindex(char *name)
{
    (void)name;
    return 1;
}

static void mock_writebyte(int c) { (void)c; }
static void mock_writeshort(int c) { (void)c; }
static void mock_unicast(edict_t *ent, qboolean reliable)
{
    (void)reliable;
    if (ent && ent->jb_is_bot)
        mock_bot_unicast_count++;
    else
        mock_human_unicast_count++;
}

void DeathmatchScoreboard(edict_t *ent) { (void)ent; }
void JB_Say(edict_t *bot_ent, const char *msg) { (void)bot_ent; (void)msg; }

int Q_strcasecmp(const char *s1, const char *s2) { return _stricmp(s1, s2); }
int Q_strncasecmp(const char *s1, const char *s2, int n) { return _strnicmp(s1, s2, (size_t)n); }
void Com_sprintf(char *dest, int size, char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(dest, (size_t)size, fmt, ap);
    va_end(ap);
    dest[size - 1] = '\0';
}

float VectorLength(vec3_t v) { return sqrtf(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]); }
float VectorNormalize(vec3_t v)
{
    float l = VectorLength(v);
    if (l > 0.0f) { v[0] /= l; v[1] /= l; v[2] /= l; }
    return l;
}
void VectorMA(vec3_t a, float s, vec3_t b, vec3_t o) { o[0]=a[0]+s*b[0]; o[1]=a[1]+s*b[1]; o[2]=a[2]+s*b[2]; }
void VectorScale(vec3_t in, vec_t scale, vec3_t out) { out[0]=in[0]*scale; out[1]=in[1]*scale; out[2]=in[2]*scale; }
float VectorDistance(vec3_t v1, vec3_t v2)
{
    vec3_t d;
    d[0] = v1[0] - v2[0]; d[1] = v1[1] - v2[1]; d[2] = v1[2] - v2[2];
    return VectorLength(d);
}
void _VectorScale(vec3_t in, vec_t scale, vec3_t out) { VectorScale(in, scale, out); }
void _VectorAdd(vec3_t a, vec3_t b, vec3_t o) { o[0]=a[0]+b[0]; o[1]=a[1]+b[1]; o[2]=a[2]+b[2]; }
void _VectorSubtract(vec3_t a, vec3_t b, vec3_t o) { o[0]=a[0]-b[0]; o[1]=a[1]-b[1]; o[2]=a[2]-b[2]; }
void _VectorCopy(vec3_t in, vec3_t out) { out[0]=in[0]; out[1]=in[1]; out[2]=in[2]; }
vec_t _DotProduct(vec3_t v1, vec3_t v2) { return v1[0]*v2[0] + v1[1]*v2[1] + v1[2]*v2[2]; }
void CrossProduct(vec3_t v1, vec3_t v2, vec3_t cross)
{
    cross[0] = v1[1]*v2[2] - v1[2]*v2[1];
    cross[1] = v1[2]*v2[0] - v1[0]*v2[2];
    cross[2] = v1[0]*v2[1] - v1[1]*v2[0];
}
vec_t VectorNormalize2(vec3_t v, vec3_t out)
{
    float l = VectorLength(v);
    if (l > 0.0f) { out[0]=v[0]/l; out[1]=v[1]/l; out[2]=v[2]/l; }
    else { out[0]=out[1]=out[2]=0.0f; }
    return l;
}

float *tv(float x, float y, float z)
{
    static int idx = 0;
    static vec3_t vecs[8];
    float *v = vecs[idx++ & 7];
    v[0] = x; v[1] = y; v[2] = z;
    return v;
}

void AngleVectors(vec3_t angles, vec3_t forward, vec3_t right, vec3_t up)
{
    float y = angles[YAW] * (3.14159265358979323846f / 180.0f);
    float p = angles[PITCH] * (3.14159265358979323846f / 180.0f);
    float cy = cosf(y), sy = sinf(y);
    float cp = cosf(p), sp = sinf(p);
    if (forward) { forward[0] = cp * cy; forward[1] = cp * sy; forward[2] = -sp; }
    if (right)   { right[0] = sy; right[1] = -cy; right[2] = 0.0f; }
    if (up)      { up[0] = sp * cy; up[1] = sp * sy; up[2] = cp; }
}

float vectoyaw(vec3_t vec)
{
    if (vec[0] == 0.0f && vec[1] == 0.0f)
        return 0.0f;
    return atan2f(vec[1], vec[0]) * (180.0f / 3.14159265358979323846f);
}

void vectoangles(vec3_t v, vec3_t a)
{
    float horiz = sqrtf(v[0]*v[0] + v[1]*v[1]);
    a[YAW] = (v[0] == 0.0f && v[1] == 0.0f) ? 0.0f : (atan2f(v[1], v[0]) * (180.0f / 3.14159265358979323846f));
    a[PITCH] = -atan2f(v[2], horiz) * (180.0f / 3.14159265358979323846f);
    a[ROLL] = 0.0f;
}

gitem_t *FindItem(char *pickup_name)
{
    int i;
    if (!pickup_name) return NULL;
    for (i = 1; i < 28; i++)
        if (itemlist[i].pickup_name && !Q_stricmp(itemlist[i].pickup_name, pickup_name))
            return &itemlist[i];
    return NULL;
}

edict_t *G_Find(edict_t *from, int fieldofs, char *match)
{
    char *s;
    if (!from) from = g_edicts;
    else from++;
    for (; from < &g_edicts[globals.num_edicts]; from++)
    {
        if (!from->inuse) continue;
        s = *(char **)((byte *)from + fieldofs);
        if (!s) continue;
        if (!Q_stricmp(s, match)) return from;
    }
    return NULL;
}

int QweryClipIndex(gitem_t *item) { return (item && item > itemlist) ? (int)(item - itemlist) : CLIP_NONE; }
void Use_Weapon(edict_t *ent, gitem_t *item)
{
    mock_use_weapon_calls++;
    if (ent && ent->client)
        ent->client->pers.weapon = item;
}
void Cmd_usescope_f(edict_t *ent) { if (ent) ent->scope = 1; }
void killscope(edict_t *ent) { if (ent) ent->scope = 0; }

qboolean JB_BehavEnabled(unsigned int flag) { return (mock_mask & flag) != 0; }
qboolean JB_IsBot(const edict_t *ent) { return (ent && ent->jb_is_bot) ? true : false; }
jb_bot_t *JB_GetBot(const edict_t *ent)
{
    int slot;
    if (!ent || !g_edicts) return NULL;
    slot = (int)(ent - g_edicts - 1);
    if (slot < 0 || slot >= MAX_CLIENTS || !jb_bots[slot].active) return NULL;
    return &jb_bots[slot];
}
unsigned char JB_GetBotPrefixByte(void) { return '+'; }
void JB_FormatBotName(const char *base, char *out, size_t outsize)
{
    if (!out || outsize == 0) return;
    Com_sprintf(out, (int)outsize, "+%s", base ? base : "Bot");
}
qboolean JB_BotHasHMGCooling(const edict_t *ent) { (void)ent; return false; }
int JB_BotTotalCash(const edict_t *ent) { (void)ent; return 0; }
int JB_BotArmorTotal(const edict_t *ent)
{
    if (!ent || !ent->client) return 0;
    return ent->client->pers.inventory[20] + ent->client->pers.inventory[21];
}
void JB_OnSoundEvent(edict_t *source_ent, vec3_t pos, float loudness) { (void)source_ent; (void)pos; (void)loudness; }
int JB_CountBots(int team_filter) { (void)team_filter; return 0; }
int JB_CountActiveHumans(int team_filter) { (void)team_filter; return 0; }

static void mock_unlinkentity(edict_t *ent) { (void)ent; }
void SP_func_explosive(edict_t *self) { (void)self; }
void M_droptofloor(edict_t *ent) { (void)ent; }

/* Include ACTUAL production implementation files for real end-to-end unit testing! */
#include "../bot/jb_persona.c"
#include "../bot/jb_crash.c"
#include "../bot/jb_combat.c"
#include "../crash06/crash_radio.c"
#include "../crash06/crash_main.c"
#include "../bot/jb_nav.c"

/* =========================================================================
 * Live GetGameAPI Harness for BOTH Crash DLLs (Tests 23-29)
 * ========================================================================= */
typedef struct {
    char   name[64];
    char   val[64];
    cvar_t cv;
} dll_cvar_rec_t;

static dll_cvar_rec_t g_dll_cvars[256];
static int            g_dll_cvar_count = 0;
static jmp_buf        g_dll_err_jmp;
static game_export_t *g_dll_ge = NULL;

static char           g_dll_cs[4096][256];
static char           g_dll_models[512][128];
static int            g_dll_model_count = 0;
static char           g_dll_sounds[512][128];
static int            g_dll_sound_count = 0;
static char           g_dll_images[512][128];
static int            g_dll_image_count = 0;

static int            g_dll_msg_cmd = -1;
static char           g_dll_msg_str[2048];
static char           g_dll_last_layout[16][2048];
static int            g_dll_layout_count[16];
static int            g_dll_sound_log[128];
static int            g_dll_sound_log_count = 0;
static char           g_dll_stuff_log[64][128];
static int            g_dll_stuff_log_count = 0;
static char           g_dll_ver_check[64];
static char           g_dll_last_addcmd[256];
static char           g_dll_last_bprintf[512];
static char           g_dll_last_cprintf[512];

static int            g_dll_argc = 0;
static char           g_dll_argv_buf[8][128];
static char           g_dll_args_buf[512];

/* Trace modes:
 * 0 = normal world floor at z=0 + SOLID_BBOX player intersection
 * 1 = tree floor drop (solid floor 44u below start[2] -> drops 29u with -15 mins[2])
 * 2 = ladder brush at x >= 66 (normal -1,0,0) + SOLID_BBOX player intersection */
static int            g_dll_trace_mode = 0;
static vec3_t         g_dll_last_shot_start;
static vec3_t         g_dll_last_shot_end;
static int            g_dll_shot_trace_count = 0;

static edict_t *dll_ent(game_export_t *ge, int num)
{
    return (edict_t *)((byte *)ge->edicts + num * ge->edict_size);
}

static int dll_ent_num(game_export_t *ge, const edict_t *ent)
{
    if (!ge || !ge->edicts || !ent || ge->edict_size <= 0)
        return -1;
    return (int)(((const byte *)ent - (const byte *)ge->edicts) / ge->edict_size);
}

static cvar_t *dll_find_or_set_cvar(const char *name, const char *val, qboolean overwrite)
{
    int i;
    for (i = 0; i < g_dll_cvar_count; i++)
    {
        if (Q_stricmp(g_dll_cvars[i].name, name) == 0)
        {
            if (overwrite && val)
            {
                strncpy(g_dll_cvars[i].val, val, sizeof(g_dll_cvars[i].val) - 1);
                g_dll_cvars[i].val[sizeof(g_dll_cvars[i].val) - 1] = '\0';
                g_dll_cvars[i].cv.string = g_dll_cvars[i].val;
                g_dll_cvars[i].cv.value = (float)atof(g_dll_cvars[i].val);
                g_dll_cvars[i].cv.modified = true;
            }
            return &g_dll_cvars[i].cv;
        }
    }
    if (g_dll_cvar_count < 256)
    {
        dll_cvar_rec_t *r = &g_dll_cvars[g_dll_cvar_count++];
        memset(r, 0, sizeof(*r));
        strncpy(r->name, name ? name : "", sizeof(r->name) - 1);
        strncpy(r->val, val ? val : "", sizeof(r->val) - 1);
        r->cv.name = r->name;
        r->cv.string = r->val;
        r->cv.value = (float)atof(r->val);
        return &r->cv;
    }
    return &g_dll_cvars[0].cv;
}

static cvar_t *dll_gi_cvar(char *var_name, char *value, int flags)
{
    (void)flags;
    return dll_find_or_set_cvar(var_name, value, false);
}
static cvar_t *dll_gi_cvar_set(char *var_name, char *value)
{
    return dll_find_or_set_cvar(var_name, value, true);
}
static void dll_gi_dprintf(char *fmt, ...) { (void)fmt; }
static void dll_gi_bprintf(int level_p, char *fmt, ...)
{
    va_list ap;
    (void)level_p;
    va_start(ap, fmt);
    _vsnprintf(g_dll_last_bprintf, sizeof(g_dll_last_bprintf) - 1, fmt, ap);
    va_end(ap);
    g_dll_last_bprintf[sizeof(g_dll_last_bprintf) - 1] = '\0';
}
static void dll_gi_cprintf(edict_t *ent, int level_p, char *fmt, ...)
{
    va_list ap;
    (void)ent; (void)level_p;
    va_start(ap, fmt);
    _vsnprintf(g_dll_last_cprintf, sizeof(g_dll_last_cprintf) - 1, fmt, ap);
    va_end(ap);
    g_dll_last_cprintf[sizeof(g_dll_last_cprintf) - 1] = '\0';
}
static void dll_gi_centerprintf(edict_t *ent, char *fmt, ...) { (void)ent; (void)fmt; }
static void dll_gi_sound(edict_t *ent, int channel, int soundindex, float volume, float attenuation, float timeofs)
{
    (void)ent; (void)channel; (void)volume; (void)attenuation; (void)timeofs;
    if (g_dll_sound_log_count < 128)
        g_dll_sound_log[g_dll_sound_log_count++] = soundindex;
}
static void dll_gi_positioned_sound(vec3_t origin, edict_t *ent, int channel, int soundindex, float volume, float attenuation, float timeofs)
{
    (void)origin; (void)ent; (void)channel; (void)volume; (void)attenuation; (void)timeofs;
    if (g_dll_sound_log_count < 128)
        g_dll_sound_log[g_dll_sound_log_count++] = soundindex;
}
static void dll_gi_error(char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "DLL ERROR: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    fflush(stderr);
    va_end(ap);
    longjmp(g_dll_err_jmp, 1);
}
static void dll_gi_configstring(int num, char *str)
{
    if (num >= 0 && num < 4096)
    {
        strncpy(g_dll_cs[num], str ? str : "", sizeof(g_dll_cs[num]) - 1);
        g_dll_cs[num][sizeof(g_dll_cs[num]) - 1] = '\0';
    }
}
static int dll_gi_modelindex(char *name)
{
    int i;
    if (!name || !name[0]) return 0;
    for (i = 1; i <= g_dll_model_count; i++)
        if (Q_stricmp(g_dll_models[i], name) == 0)
            return i;
    if (g_dll_model_count < 511)
    {
        g_dll_model_count++;
        strncpy(g_dll_models[g_dll_model_count], name, sizeof(g_dll_models[0]) - 1);
        g_dll_models[g_dll_model_count][sizeof(g_dll_models[0]) - 1] = '\0';
        return g_dll_model_count;
    }
    return 1;
}
static int dll_gi_soundindex(char *name)
{
    int i;
    if (!name || !name[0]) return 0;
    for (i = 1; i <= g_dll_sound_count; i++)
        if (Q_stricmp(g_dll_sounds[i], name) == 0)
            return i;
    if (g_dll_sound_count < 511)
    {
        g_dll_sound_count++;
        strncpy(g_dll_sounds[g_dll_sound_count], name, sizeof(g_dll_sounds[0]) - 1);
        g_dll_sounds[g_dll_sound_count][sizeof(g_dll_sounds[0]) - 1] = '\0';
        return g_dll_sound_count;
    }
    return 1;
}
static int dll_gi_imageindex(char *name)
{
    int i;
    if (!name || !name[0]) return 0;
    for (i = 1; i <= g_dll_image_count; i++)
        if (Q_stricmp(g_dll_images[i], name) == 0)
            return i;
    if (g_dll_image_count < 511)
    {
        g_dll_image_count++;
        strncpy(g_dll_images[g_dll_image_count], name, sizeof(g_dll_images[0]) - 1);
        g_dll_images[g_dll_image_count][sizeof(g_dll_images[0]) - 1] = '\0';
        return g_dll_image_count;
    }
    return 1;
}
static int dll_gi_skinindex(int modelindex, char *name) { (void)modelindex; (void)name; return 1; }
static void dll_gi_setmodel(edict_t *ent, char *name)
{
    if (!ent) return;
    ent->model = name;
    ent->s.modelindex = dll_gi_modelindex(name);
    if (name && name[0] == '*')
    {
        if (g_dll_trace_mode == 3 && strcmp(name, "*2") == 0)
        {
            /* Real vip_felicity_ext_b6.bsp ent#8 horizontal floor grill */
            VectorSet(ent->mins, -807.0f, 1080.0f, 599.0f);
            VectorSet(ent->maxs, -754.0f, 1133.0f, 603.0f);
        }
        else if (g_dll_trace_mode == 3 && strcmp(name, "*3") == 0)
        {
            /* Real vip_felicity_ext_b6.bsp ent#702 vertical duct grate */
            VectorSet(ent->mins, -698.0f, 1186.0f, 592.0f);
            VectorSet(ent->maxs, -653.0f, 1190.0f, 692.0f);
        }
        else
        {
            VectorSet(ent->mins, -64.0f, -64.0f, -64.0f);
            VectorSet(ent->maxs,  64.0f,  64.0f,  64.0f);
        }
    }
}
static void dll_gi_linkentity(edict_t *ent)
{
    if (!ent) return;
    VectorAdd(ent->s.origin, ent->mins, ent->absmin);
    VectorAdd(ent->s.origin, ent->maxs, ent->absmax);
    VectorSubtract(ent->maxs, ent->mins, ent->size);
    ent->area.prev = (link_t *)1;
    ent->linkcount++;
}
static void dll_gi_unlinkentity(edict_t *ent)
{
    if (!ent) return;
    ent->area.prev = NULL;
}
static int dll_gi_pointcontents(vec3_t point)
{
    if (g_dll_trace_mode == 2 && point[0] >= 66.0f && point[0] <= 80.0f && fabsf(point[1]) <= 40.0f)
        return CONTENTS_LADDER;
    return 0;
}
static qboolean dll_gi_inPVS(vec3_t p1, vec3_t p2) { (void)p1; (void)p2; return true; }
static qboolean dll_gi_inPHS(vec3_t p1, vec3_t p2) { (void)p1; (void)p2; return true; }
static void dll_gi_SetAreaPortalState(int portalnum, qboolean open) { (void)portalnum; (void)open; }
static qboolean dll_gi_AreasConnected(int area1, int area2) { (void)area1; (void)area2; return true; }
static int dll_gi_BoxEdicts(vec3_t mins, vec3_t maxs, edict_t **list, int maxcount, int areatype)
{
    int i, count = 0;
    if (!g_dll_ge || !g_dll_ge->edicts) return 0;
    for (i = 1; i < g_dll_ge->num_edicts && count < maxcount; i++)
    {
        edict_t *e = dll_ent(g_dll_ge, i);
        if (!e->inuse || !e->area.prev) continue;
        if (areatype == AREA_TRIGGERS && e->solid != SOLID_TRIGGER) continue;
        if (areatype == AREA_SOLID && (e->solid == SOLID_NOT || e->solid == SOLID_TRIGGER)) continue;
        if (e->absmin[0] > maxs[0] || e->absmax[0] < mins[0] ||
            e->absmin[1] > maxs[1] || e->absmax[1] < mins[1] ||
            e->absmin[2] > maxs[2] || e->absmax[2] < mins[2])
            continue;
        list[count++] = e;
    }
    return count;
}
static trace_t dll_gi_trace(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *passent, int contentmask)
{
    static csurface_t default_surf;
    trace_t tr;
    vec3_t bmins, bmaxs;
    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    tr.surface = &default_surf;
    VectorCopy(end, tr.endpos);
    if (mins) VectorCopy(mins, bmins); else VectorClear(bmins);
    if (maxs) VectorCopy(maxs, bmaxs); else VectorClear(bmaxs);

    if (g_dll_trace_mode == 1)
    {
        /* Tree floor drop: terrain sits 44u below start[2] -> -15 mins[2] stops at start[2] - 29 */
        if (end[2] < start[2] - 10.0f)
        {
            float floor_z = start[2] - 44.0f;
            float hit_z = floor_z - bmins[2];
            if (hit_z >= end[2] && hit_z <= start[2])
            {
                tr.fraction = (start[2] - hit_z) / (start[2] - end[2]);
                tr.endpos[0] = start[0];
                tr.endpos[1] = start[1];
                tr.endpos[2] = hit_z;
                tr.plane.normal[2] = 1.0f;
                tr.ent = g_dll_ge ? g_dll_ge->edicts : NULL;
                return tr;
            }
        }
        return tr;
    }

    /* Mode 2: ladder brush at x >= 66 (face normal (-1, 0, 0)) */
    if (g_dll_trace_mode == 2 && (contentmask & CONTENTS_LADDER))
    {
        float x_max_start = start[0] + bmaxs[0];
        float x_max_end   = end[0]   + bmaxs[0];
        if (x_max_end >= 66.0f && fabsf(start[1]) <= 40.0f)
        {
            float dx = x_max_end - x_max_start;
            tr.fraction = (dx > 0.001f) ? ((66.0f - x_max_start) / dx) : 0.0f;
            if (tr.fraction < 0.0f) tr.fraction = 0.0f;
            if (tr.fraction > 1.0f) tr.fraction = 1.0f;
            tr.endpos[0] = start[0] + (end[0] - start[0]) * tr.fraction;
            tr.endpos[1] = start[1] + (end[1] - start[1]) * tr.fraction;
            tr.endpos[2] = start[2] + (end[2] - start[2]) * tr.fraction;
            tr.plane.normal[0] = -1.0f;
            tr.plane.normal[1] = 0.0f;
            tr.plane.normal[2] = 0.0f;
            tr.contents = CONTENTS_LADDER;
            tr.ent = g_dll_ge ? g_dll_ge->edicts : NULL;
            return tr;
        }
        if (contentmask == CONTENTS_LADDER)
            return tr;
    }

    /* Mode 3: Real vip_felicity_ext_b6.bsp roof slab, duct trim, and ent#8 (*2) / ent#702 (*3) func_explosive bmodels */
    if (g_dll_trace_mode == 3)
    {
        static const float fel_world[][6] = {
            /* Roof slab (z=592..600) split around ent#8 hole [-807..-754]x[1080..1133] and duct shaft [-698..-653]x[1133..1186] */
            { -1600.0f,   600.0f, 592.0f,  -807.0f, 1600.0f, 600.0f }, /* West of ent#8 */
            {  -807.0f,   600.0f, 592.0f,  -754.0f, 1080.0f, 600.0f }, /* South of ent#8 */
            {  -807.0f,  1133.0f, 592.0f,  -754.0f, 1600.0f, 600.0f }, /* North of ent#8 */
            {  -754.0f,   600.0f, 592.0f,  -698.0f, 1600.0f, 600.0f }, /* Between ent#8 & duct */
            {  -698.0f,   600.0f, 592.0f,  -653.0f, 1133.0f, 600.0f }, /* South of duct shaft */
            {  -698.0f,  1186.0f, 592.0f,  -653.0f, 1600.0f, 600.0f }, /* North of ent#702 grate */
            {  -653.0f,   600.0f, 592.0f,   400.0f, 1600.0f, 600.0f }, /* East of duct */
            /* Solid vertical duct trim walls framing ent#702 at X<=-696 and X>=-653 */
            {  -716.0f,  1184.0f, 592.0f,  -696.0f, 1194.0f, 692.0f },
            {  -653.0f,  1184.0f, 592.0f,  -632.0f, 1194.0f, 692.0f },
            /* Bathroom ceiling / lower separator at z=392..400 so roof Mafia bot never has direct LOS to Crash below at z=24 */
            { -1600.0f,  -400.0f, 392.0f,   800.0f, 1600.0f, 400.0f },
            /* Ground floor at z=-32..0 */
            { -1600.0f,  -400.0f, -32.0f,   800.0f, 1600.0f,   0.0f }
        };
        int i, wb;
        float best_t = 1.0f;
        edict_t *best_ent = NULL;
        vec3_t best_norm = { 0, 0, 0 };
        int best_contents = 0;
        vec3_t d;
        VectorSubtract(end, start, d);

        if (contentmask & (MASK_SOLID | MASK_SHOT | MASK_OPAQUE | MASK_PLAYERSOLID | MASK_ALPHA))
        {
            /* 1) World brushes */
            for (wb = 0; wb < (int)(sizeof(fel_world) / sizeof(fel_world[0])); wb++)
            {
                float tmin = 0.0f, tmax = 1.0f;
                int hit_axis = -1, a;
                float hit_sign = 0.0f;
                for (a = 0; a < 3; a++)
                {
                    float lo = fel_world[wb][a] - bmaxs[a];
                    float hi = fel_world[wb][a + 3] - bmins[a];
                    if (fabsf(d[a]) < 1e-6f)
                    {
                        if (start[a] < lo || start[a] > hi) { tmin = 2.0f; break; }
                    }
                    else
                    {
                        float inv = 1.0f / d[a];
                        float t1 = (lo - start[a]) * inv;
                        float t2 = (hi - start[a]) * inv;
                        float sgn = -1.0f;
                        if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; sgn = 1.0f; }
                        if (t1 > tmin) { tmin = t1; hit_axis = a; hit_sign = sgn; }
                        if (t2 < tmax) tmax = t2;
                        if (tmin > tmax) { tmin = 2.0f; break; }
                    }
                }
                if (tmin <= tmax && tmin >= 0.0f && tmin < best_t)
                {
                    best_t = tmin;
                    best_ent = g_dll_ge ? g_dll_ge->edicts : NULL;
                    VectorClear(best_norm);
                    if (hit_axis >= 0) best_norm[hit_axis] = hit_sign;
                    best_contents = CONTENTS_SOLID;
                }
            }

            /* 2) Active SOLID_BBOX and SOLID_BSP entities (ent#8 *2 has WINDOW|ALPHA|TRANSLUCENT) */
            if (g_dll_ge && g_dll_ge->edicts)
            {
                for (i = 1; i < g_dll_ge->num_edicts; i++)
                {
                    edict_t *e = dll_ent(g_dll_ge, i);
                    float tmin = 0.0f, tmax = 1.0f;
                    int hit_axis = -1, a;
                    float hit_sign = 0.0f;
                    qboolean is_alpha_grill;
                    if (!e->inuse || !e->area.prev || e == passent || (e->solid != SOLID_BBOX && e->solid != SOLID_BSP))
                        continue;
                    if (!passent && e->client)
                        continue; /* Pmove trace ignores players' own SOLID_BBOX */
                    if (e->solid == SOLID_BSP && e->absmax[0] <= e->absmin[0] && e->absmax[1] <= e->absmin[1])
                        continue;
                    if (passent && e->owner == passent)
                        continue;
                    is_alpha_grill = (e->model && strcmp(e->model, "*2") == 0) ? true : false;
                    if (is_alpha_grill && !(contentmask & (CONTENTS_WINDOW | CONTENTS_ALPHA | MASK_PLAYERSOLID)))
                        continue;
                    for (a = 0; a < 3; a++)
                    {
                        float lo = e->absmin[a] - bmaxs[a];
                        float hi = e->absmax[a] - bmins[a];
                        if (fabsf(d[a]) < 1e-6f)
                        {
                            if (start[a] < lo || start[a] > hi) { tmin = 2.0f; break; }
                        }
                        else
                        {
                            float inv = 1.0f / d[a];
                            float t1 = (lo - start[a]) * inv;
                            float t2 = (hi - start[a]) * inv;
                            float sgn = -1.0f;
                            if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; sgn = 1.0f; }
                            if (t1 > tmin) { tmin = t1; hit_axis = a; hit_sign = sgn; }
                            if (t2 < tmax) tmax = t2;
                            if (tmin > tmax) { tmin = 2.0f; break; }
                        }
                    }
                    if (tmin <= tmax && tmin >= 0.0f && tmin < best_t)
                    {
                        best_t = tmin;
                        best_ent = e;
                        VectorClear(best_norm);
                        if (hit_axis >= 0) best_norm[hit_axis] = hit_sign;
                        best_contents = is_alpha_grill ? (CONTENTS_WINDOW | CONTENTS_ALPHA | CONTENTS_TRANSLUCENT) : CONTENTS_SOLID;
                    }
                }
            }
        }
        if (best_ent)
        {
            tr.fraction = best_t;
            tr.endpos[0] = start[0] + d[0] * best_t;
            tr.endpos[1] = start[1] + d[1] * best_t;
            tr.endpos[2] = start[2] + d[2] * best_t;
            VectorCopy(best_norm, tr.plane.normal);
            tr.contents = best_contents;
            tr.ent = best_ent;
        }
        return tr;
    }

    /* Record long MASK_SHOT rays (for sniper spread verification) */
    if ((contentmask & MASK_SHOT) == MASK_SHOT && VectorDistance(start, end) > 200.0f)
    {
        VectorCopy(start, g_dll_last_shot_start);
        VectorCopy(end, g_dll_last_shot_end);
        g_dll_shot_trace_count++;
    }

    /* Ray/swept-AABB hit test against active SOLID_BBOX entities != passent */
    if (g_dll_ge && g_dll_ge->edicts && (contentmask & (MASK_SHOT | MASK_SOLID)))
    {
        int i;
        float best_t = 1.0f;
        edict_t *best_ent = NULL;
        vec3_t best_norm = { 0, 0, 0 };
        vec3_t d;
        VectorSubtract(end, start, d);

        for (i = 1; i < g_dll_ge->num_edicts; i++)
        {
            edict_t *e = dll_ent(g_dll_ge, i);
            float tmin = 0.0f, tmax = 1.0f;
            int hit_axis = -1;
            float hit_sign = 0.0f;
            int a;
            if (!e->inuse || !e->area.prev || e == passent || (e->solid != SOLID_BBOX && e->solid != SOLID_BSP))
                continue;
            if (e->solid == SOLID_BSP && e->absmax[0] <= e->absmin[0] && e->absmax[1] <= e->absmin[1])
                continue;
            if (passent && e->owner == passent)
                continue;
            for (a = 0; a < 3; a++)
            {
                float lo = e->absmin[a] - bmaxs[a];
                float hi = e->absmax[a] - bmins[a];
                if (fabsf(d[a]) < 1e-6f)
                {
                    if (start[a] < lo || start[a] > hi) { tmin = 2.0f; break; }
                }
                else
                {
                    float inv = 1.0f / d[a];
                    float t1 = (lo - start[a]) * inv;
                    float t2 = (hi - start[a]) * inv;
                    float sgn = -1.0f;
                    if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; sgn = 1.0f; }
                    if (t1 > tmin) { tmin = t1; hit_axis = a; hit_sign = sgn; }
                    if (t2 < tmax) tmax = t2;
                    if (tmin > tmax) { tmin = 2.0f; break; }
                }
            }
            if (tmin <= tmax && tmin >= 0.0f && tmin < best_t)
            {
                best_t = tmin;
                best_ent = e;
                VectorClear(best_norm);
                if (hit_axis >= 0) best_norm[hit_axis] = hit_sign;
            }
        }
        if (best_ent)
        {
            tr.fraction = best_t;
            tr.endpos[0] = start[0] + d[0] * best_t;
            tr.endpos[1] = start[1] + d[1] * best_t;
            tr.endpos[2] = start[2] + d[2] * best_t;
            VectorCopy(best_norm, tr.plane.normal);
            tr.ent = best_ent;
            return tr;
        }
    }

    /* Flat floor at z=0 for downward traces */
    if (end[2] < start[2] && (contentmask & MASK_SOLID))
    {
        float hit_z = 0.0f - bmins[2];
        if (start[2] >= hit_z && end[2] <= hit_z)
        {
            tr.fraction = (start[2] - hit_z) / (start[2] - end[2]);
            tr.endpos[0] = start[0] + (end[0] - start[0]) * tr.fraction;
            tr.endpos[1] = start[1] + (end[1] - start[1]) * tr.fraction;
            tr.endpos[2] = hit_z;
            tr.plane.normal[2] = 1.0f;
            tr.ent = g_dll_ge ? g_dll_ge->edicts : NULL;
        }
    }
    return tr;
}
static void dll_gi_Pmove(pmove_t *pm)
{
    VectorSet(pm->mins, -16.0f, -16.0f, -24.0f);
    if (pm->cmd.upmove < 0)
    {
        VectorSet(pm->maxs, 16.0f, 16.0f, 24.0f);
        pm->viewheight = 14.0f;
        pm->s.pm_flags |= PMF_DUCKED;
    }
    else
    {
        VectorSet(pm->maxs, 16.0f, 16.0f, 48.0f);
        pm->viewheight = 22.0f;
        pm->s.pm_flags &= ~PMF_DUCKED;
    }
    if (g_dll_trace_mode == 3)
    {
        /* Faithful PM_ClampAngles + real groundentity trace for live JoyBots breakable test */
        int k;
        vec3_t org, down;
        trace_t tr;
        for (k = 0; k < 3; k++)
        {
            float a = SHORT2ANGLE((short)(pm->cmd.angles[k] + pm->s.delta_angles[k]));
            if (k == PITCH)
            {
                while (a > 180.0f) a -= 360.0f;
                while (a < -180.0f) a += 360.0f;
                if (a > 89.0f) a = 89.0f;
                if (a < -89.0f) a = -89.0f;
            }
            pm->viewangles[k] = a;
        }
        org[0] = pm->s.origin[0] * 0.125f;
        org[1] = pm->s.origin[1] * 0.125f;
        org[2] = pm->s.origin[2] * 0.125f;
        if (pm->s.pm_type == PM_NORMAL && (pm->cmd.forwardmove != 0 || pm->cmd.sidemove != 0))
        {
            float yaw = pm->viewangles[YAW] * (3.14159265358979323846f / 180.0f);
            float cy = cosf(yaw), sy = sinf(yaw);
            float dt = (pm->cmd.msec > 0) ? (pm->cmd.msec * 0.001f) : 0.1f;
            float dx = (cy * pm->cmd.forwardmove + sy * pm->cmd.sidemove) * 0.5f * dt;
            float dy = (sy * pm->cmd.forwardmove - cy * pm->cmd.sidemove) * 0.5f * dt;
            vec3_t dst;
            VectorSet(dst, org[0] + dx, org[1] + dy, org[2]);
            tr = dll_gi_trace(org, pm->mins, pm->maxs, dst, NULL, MASK_PLAYERSOLID);
            VectorCopy(tr.endpos, org);
            pm->s.origin[0] = (short)(org[0] * 8.0f);
            pm->s.origin[1] = (short)(org[1] * 8.0f);
        }
        VectorSet(down, org[0], org[1], org[2] - 2.5f);
        tr = dll_gi_trace(org, pm->mins, pm->maxs, down, NULL, MASK_PLAYERSOLID);
        if (tr.fraction < 1.0f && tr.plane.normal[2] >= 0.7f)
            pm->groundentity = tr.ent ? tr.ent : (g_dll_ge ? g_dll_ge->edicts : NULL);
        else
            pm->groundentity = NULL;
        return;
    }
    if (pm->s.pm_type == PM_NORMAL)
    {
        pm->s.origin[0] = (short)(pm->s.origin[0] + (pm->cmd.forwardmove / 4));
        pm->s.origin[1] = (short)(pm->s.origin[1] + (pm->cmd.sidemove / 4));
    }
    if ((pm->s.pm_flags & PMF_TIME_LAND) || pm->s.velocity[2] > 80 || pm->s.origin[2] > (25 * 8))
        pm->groundentity = NULL;
    else
        pm->groundentity = g_dll_ge ? g_dll_ge->edicts : NULL;
}
static void dll_gi_WriteChar(int c) { (void)c; }
static void dll_gi_WriteByte(int c)
{
    if (g_dll_msg_cmd < 0)
        g_dll_msg_cmd = c;
}
static void dll_gi_WriteShort(int c) { (void)c; }
static void dll_gi_WriteLong(int c) { (void)c; }
static void dll_gi_WriteFloat(float f) { (void)f; }
static void dll_gi_WriteString(char *s)
{
    if (s)
    {
        strncpy(g_dll_msg_str, s, sizeof(g_dll_msg_str) - 1);
        g_dll_msg_str[sizeof(g_dll_msg_str) - 1] = '\0';
    }
}
static void dll_gi_WritePosition(vec3_t pos) { (void)pos; }
static void dll_gi_WriteDir(vec3_t pos) { (void)pos; }
static void dll_gi_WriteAngle(float f) { (void)f; }
static void dll_gi_multicast(vec3_t origin, multicast_t to)
{
    (void)origin; (void)to;
    g_dll_msg_cmd = -1;
    g_dll_msg_str[0] = '\0';
}
static void dll_gi_unicast(edict_t *ent, qboolean reliable)
{
    int num = dll_ent_num(g_dll_ge, ent);
    (void)reliable;
    if (g_dll_msg_cmd == svc_layout && num >= 1 && num <= 16)
    {
        strncpy(g_dll_last_layout[num - 1], g_dll_msg_str, sizeof(g_dll_last_layout[0]) - 1);
        g_dll_last_layout[num - 1][sizeof(g_dll_last_layout[0]) - 1] = '\0';
        g_dll_layout_count[num - 1]++;
    }
    else if (g_dll_msg_cmd == 13)
    {
        if (g_dll_stuff_log_count < 64)
        {
            strncpy(g_dll_stuff_log[g_dll_stuff_log_count], g_dll_msg_str, sizeof(g_dll_stuff_log[0]) - 1);
            g_dll_stuff_log[g_dll_stuff_log_count][sizeof(g_dll_stuff_log[0]) - 1] = '\0';
            g_dll_stuff_log_count++;
        }
        if (strstr(g_dll_msg_str, "$cv") != NULL)
        {
            /* Capture randomized ver_check token from check_version() stufftext "<tok> $cv\n" */
            char *sp = strchr(g_dll_msg_str, ' ');
            if (sp)
            {
                size_t n = (size_t)(sp - g_dll_msg_str);
                if (n >= sizeof(g_dll_ver_check)) n = sizeof(g_dll_ver_check) - 1;
                memcpy(g_dll_ver_check, g_dll_msg_str, n);
                g_dll_ver_check[n] = '\0';
            }
        }
    }
    g_dll_msg_cmd = -1;
    g_dll_msg_str[0] = '\0';
}
static void *dll_gi_tagmalloc(int size, int tag) { (void)tag; return calloc(1, (size_t)(size > 0 ? size : 1)); }
static void dll_gi_tagfree(void *block) { free(block); }
static void dll_gi_freetags(int tag) { (void)tag; }
static void dll_gi_ClearObjectBoundsCached(void) {}
static void dll_gi_StopRender(void) {}
static int  dll_gi_argc(void) { return g_dll_argc; }
static char *dll_gi_argv(int n) { return (n >= 0 && n < g_dll_argc) ? g_dll_argv_buf[n] : ""; }
static char *dll_gi_args(void) { return g_dll_args_buf; }
static void dll_gi_addcmd(char *text)
{
    if (text)
    {
        strncpy(g_dll_last_addcmd, text, sizeof(g_dll_last_addcmd) - 1);
        g_dll_last_addcmd[sizeof(g_dll_last_addcmd) - 1] = '\0';
    }
}
static void dll_gi_DebugGraph(float value, int color) { (void)value; (void)color; }
static void dll_gi_GetObjectBounds(char *mdx_filename, model_part_t *model_part) { (void)mdx_filename; (void)model_part; }
static void dll_gi_SaveCurrentGame(void) {}

static const char *dll_get_cvar_str(const char *name)
{
    int i;
    for (i = 0; i < g_dll_cvar_count; i++)
        if (Q_stricmp(g_dll_cvars[i].name, name) == 0)
            return g_dll_cvars[i].val;
    return NULL;
}

static void dll_init_gi(game_import_t *dgi)
{
    memset(dgi, 0, sizeof(*dgi));
    g_dll_cvar_count = 0;
    g_dll_model_count = 0;
    g_dll_sound_count = 0;
    g_dll_image_count = 0;
    g_dll_msg_cmd = -1;
    g_dll_msg_str[0] = '\0';
    g_dll_ver_check[0] = '\0';
    g_dll_last_addcmd[0] = '\0';
    g_dll_last_bprintf[0] = '\0';
    g_dll_last_cprintf[0] = '\0';
    g_dll_trace_mode = 0;
    g_dll_shot_trace_count = 0;
    memset(g_dll_cs, 0, sizeof(g_dll_cs));
    memset(g_dll_last_layout, 0, sizeof(g_dll_last_layout));
    memset(g_dll_layout_count, 0, sizeof(g_dll_layout_count));
    g_dll_sound_log_count = 0;
    g_dll_stuff_log_count = 0;

    dgi->bprintf = dll_gi_bprintf;
    dgi->dprintf = dll_gi_dprintf;
    dgi->cprintf = dll_gi_cprintf;
    dgi->centerprintf = dll_gi_centerprintf;
    dgi->sound = dll_gi_sound;
    dgi->positioned_sound = dll_gi_positioned_sound;
    dgi->configstring = dll_gi_configstring;
    dgi->error = dll_gi_error;
    dgi->modelindex = dll_gi_modelindex;
    dgi->soundindex = dll_gi_soundindex;
    dgi->imageindex = dll_gi_imageindex;
    dgi->skinindex = dll_gi_skinindex;
    dgi->setmodel = dll_gi_setmodel;
    dgi->trace = dll_gi_trace;
    dgi->pointcontents = dll_gi_pointcontents;
    dgi->inPVS = dll_gi_inPVS;
    dgi->inPHS = dll_gi_inPHS;
    dgi->SetAreaPortalState = dll_gi_SetAreaPortalState;
    dgi->AreasConnected = dll_gi_AreasConnected;
    dgi->linkentity = dll_gi_linkentity;
    dgi->unlinkentity = dll_gi_unlinkentity;
    dgi->BoxEdicts = dll_gi_BoxEdicts;
    dgi->Pmove = dll_gi_Pmove;
    dgi->multicast = dll_gi_multicast;
    dgi->unicast = dll_gi_unicast;
    dgi->WriteChar = dll_gi_WriteChar;
    dgi->WriteByte = dll_gi_WriteByte;
    dgi->WriteShort = dll_gi_WriteShort;
    dgi->WriteLong = dll_gi_WriteLong;
    dgi->WriteFloat = dll_gi_WriteFloat;
    dgi->WriteString = dll_gi_WriteString;
    dgi->WritePosition = dll_gi_WritePosition;
    dgi->WriteDir = dll_gi_WriteDir;
    dgi->WriteAngle = dll_gi_WriteAngle;
    dgi->TagMalloc = dll_gi_tagmalloc;
    dgi->TagFree = dll_gi_tagfree;
    dgi->FreeTags = dll_gi_freetags;
    dgi->ClearObjectBoundsCached = dll_gi_ClearObjectBoundsCached;
    dgi->StopRender = dll_gi_StopRender;
    dgi->cvar = dll_gi_cvar;
    dgi->cvar_set = dll_gi_cvar_set;
    dgi->cvar_forceset = dll_gi_cvar_set;
    dgi->argc = dll_gi_argc;
    dgi->argv = dll_gi_argv;
    dgi->args = dll_gi_args;
    dgi->AddCommandString = dll_gi_addcmd;
    dgi->DebugGraph = dll_gi_DebugGraph;
    dgi->GetObjectBounds = dll_gi_GetObjectBounds;
    dgi->SaveCurrentGame = dll_gi_SaveCurrentGame;
}

static void dll_exec_cmd(game_export_t *ge, edict_t *ent, const char *cmdline)
{
    const char *p = cmdline;
    g_dll_argc = 0;
    g_dll_args_buf[0] = '\0';
    while (*p && g_dll_argc < 8)
    {
        int len = 0;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (g_dll_argc == 1)
        {
            strncpy(g_dll_args_buf, p, sizeof(g_dll_args_buf) - 1);
            g_dll_args_buf[sizeof(g_dll_args_buf) - 1] = '\0';
        }
        while (*p && *p != ' ' && *p != '\t' && len < 127)
            g_dll_argv_buf[g_dll_argc][len++] = *p++;
        g_dll_argv_buf[g_dll_argc][len] = '\0';
        g_dll_argc++;
    }
    ge->ClientCommand(ent);
}

static void dll_exec_svcmd(game_export_t *ge, const char *cmdline)
{
    const char *p = cmdline;
    g_dll_argc = 0;
    g_dll_args_buf[0] = '\0';
    while (*p && g_dll_argc < 8)
    {
        int len = 0;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (g_dll_argc == 1)
        {
            strncpy(g_dll_args_buf, p, sizeof(g_dll_args_buf) - 1);
            g_dll_args_buf[sizeof(g_dll_args_buf) - 1] = '\0';
        }
        while (*p && *p != ' ' && *p != '\t' && len < 127)
            g_dll_argv_buf[g_dll_argc][len++] = *p++;
        g_dll_argv_buf[g_dll_argc][len] = '\0';
        g_dll_argc++;
    }
    ge->ServerCommand();
}

static void dll_step_clients_and_frame(game_export_t *ge, int num_clients, usercmd_t *cmds)
{
    int i;
    usercmd_t zero_cmd;
    memset(&zero_cmd, 0, sizeof(zero_cmd));
    zero_cmd.msec = 100;
    for (i = 0; i < num_clients; i++)
    {
        edict_t *e = dll_ent(ge, i + 1);
        if (e->inuse && e->client && e->client->pers.connected)
        {
            usercmd_t *u = (cmds) ? &cmds[i] : &zero_cmd;
            if (u->msec == 0) u->msec = 100;
            ge->ClientThink(e, u);
        }
    }
    ge->RunFrame();
}

static void dll_connect_client(game_export_t *ge, int slot, const char *name, const char *extra_info)
{
    char uinfo[512];
    edict_t *e = dll_ent(ge, slot + 1);
    Com_sprintf(uinfo, sizeof(uinfo), "\\name\\%s\\skin\\male_thug/001 001 001\\ip\\127.0.0.1:27901\\fov\\90\\hand\\0\\ver\\121%s",
        name, extra_info ? extra_info : "");
    assert(ge->ClientConnect(e, uinfo) == true);
    ge->ClientBegin(e);
    if (g_dll_ver_check[0])
    {
        char vcmd[96];
        Com_sprintf(vcmd, sizeof(vcmd), "%s 6", g_dll_ver_check);
        dll_exec_cmd(ge, e, vcmd);
    }
}

/* Measure exact 10Hz ticks for Draw, Hide, Reload, and Fire/Throw on a live weapon */
static void dll_equip_instant(game_export_t *ge, edict_t *ent, const char *wname, int num_clients)
{
    char cmd[64];
    int guard;
    Com_sprintf(cmd, sizeof(cmd), "use %s", wname);
    dll_exec_cmd(ge, ent, cmd);
    for (guard = 0; guard < 60; guard++)
    {
        dll_step_clients_and_frame(ge, num_clients, NULL);
        if (ent->client->pers.weapon &&
            Q_stricmp(ent->client->pers.weapon->pickup_name, wname) == 0 &&
            ent->client->weaponstate == WEAPON_READY &&
            !ent->client->newweapon)
            break;
    }
    if (!ent->client->pers.weapon || Q_stricmp(ent->client->pers.weapon->pickup_name, wname) != 0)
    {
        int j;
        fprintf(stderr, "EQUIP FAIL: want='%s' got='%s' new='%s' state=%d spec=%d show=%d playing=%d cprintf='%s' bprintf='%s' inv=",
            wname,
            ent->client->pers.weapon ? ent->client->pers.weapon->pickup_name : "NULL",
            ent->client->newweapon ? ent->client->newweapon->pickup_name : "NULL",
            ent->client->weaponstate, ent->client->pers.spectator, ent->client->showscores,
            ent->playing_ingame, g_dll_last_cprintf, g_dll_last_bprintf);
        for (j = 0; j < 40; j++)
            if (ent->client->pers.inventory[j])
                fprintf(stderr, "%d:%d ", j, ent->client->pers.inventory[j]);
        fprintf(stderr, "\n");
    }
    assert(ent->client->pers.weapon && Q_stricmp(ent->client->pers.weapon->pickup_name, wname) == 0);
    assert(ent->client->weaponstate == WEAPON_READY);
}

static void dll_measure_gun_pair_ticks(game_export_t *ge, edict_t *ent, int slot, int num_clients,
    const char *wname, const char *other_wname,
    int *out_draw, int *out_hide, int *out_reload, int *out_fire)
{
    usercmd_t cmds[4];
    int ticks;
    char cmd[64];

    /* Start from other_wname READY, switch to wname, count Hide of other (ignored) then Draw of wname */
    dll_equip_instant(ge, ent, other_wname, num_clients);
    Com_sprintf(cmd, sizeof(cmd), "use %s", wname);
    dll_exec_cmd(ge, ent, cmd);
    /* Wait until ChangeWeapon happens (weapon becomes wname, state WEAPON_ACTIVATING, gunframe 0) */
    for (ticks = 0; ticks < 40; ticks++)
    {
        dll_step_clients_and_frame(ge, num_clients, NULL);
        if (ent->client->pers.weapon && Q_stricmp(ent->client->pers.weapon->pickup_name, wname) == 0)
            break;
    }
    assert(ent->client->weaponstate == WEAPON_ACTIVATING);
    ticks = 0;
    while (ent->client->weaponstate == WEAPON_ACTIVATING && ticks < 50)
    {
        dll_step_clients_and_frame(ge, num_clients, NULL);
        ticks++;
    }
    assert(ent->client->weaponstate == WEAPON_READY);
    *out_draw = ticks;

    /* Measure Fire cycle (shot-to-shot cadence or time to return READY) */
    memset(cmds, 0, sizeof(cmds));
    cmds[slot].buttons = BUTTON_ATTACK;
    {
        int clip_before = ent->client->pers.weapon_clip[ent->client->clip_index];
        dll_step_clients_and_frame(ge, num_clients, cmds);
        assert(ent->client->pers.weapon_clip[ent->client->clip_index] == clip_before - 1);
        /* Measure shot-to-shot cadence while holding BUTTON_ATTACK */
        ticks = 0;
        while (ent->client->pers.weapon_clip[ent->client->clip_index] == clip_before - 1 && ticks < 40)
        {
            dll_step_clients_and_frame(ge, num_clients, cmds);
            ticks++;
        }
        *out_fire = ticks;
    }
    /* Release fire and let weapon settle back to READY */
    for (ticks = 0; ticks < 40 && ent->client->weaponstate != WEAPON_READY; ticks++)
        dll_step_clients_and_frame(ge, num_clients, NULL);
    assert(ent->client->weaponstate == WEAPON_READY);

    /* Measure Reload ticks */
    dll_exec_cmd(ge, ent, "reload");
    dll_step_clients_and_frame(ge, num_clients, NULL); /* enters WEAPON_RELOADING at RELOAD_FIRST */
    assert(ent->client->weaponstate == WEAPON_RELOADING);
    ticks = 0;
    while (ent->client->weaponstate == WEAPON_RELOADING && ticks < 60)
    {
        dll_step_clients_and_frame(ge, num_clients, NULL);
        ticks++;
    }
    assert(ent->client->weaponstate == WEAPON_READY);
    *out_reload = ticks;

    /* Measure Hide ticks */
    Com_sprintf(cmd, sizeof(cmd), "use %s", other_wname);
    dll_exec_cmd(ge, ent, cmd);
    dll_step_clients_and_frame(ge, num_clients, NULL); /* enters WEAPON_DROPPING at HIDE_FIRST */
    assert(ent->client->weaponstate == WEAPON_DROPPING);
    ticks = 0;
    while (ent->client->pers.weapon && Q_stricmp(ent->client->pers.weapon->pickup_name, wname) == 0 && ticks < 40)
    {
        dll_step_clients_and_frame(ge, num_clients, NULL);
        ticks++;
    }
    *out_hide = ticks;
}

static void dll_measure_throwable_ticks(game_export_t *ge, edict_t *ent, int slot, int num_clients,
    const char *wname, const char *other_wname,
    int *out_draw, int *out_hide, int *out_arm, int *out_release)
{
    usercmd_t cmds[4];
    int ticks;
    char cmd[64];

    /* Draw */
    dll_equip_instant(ge, ent, other_wname, num_clients);
    Com_sprintf(cmd, sizeof(cmd), "use %s", wname);
    dll_exec_cmd(ge, ent, cmd);
    for (ticks = 0; ticks < 40; ticks++)
    {
        dll_step_clients_and_frame(ge, num_clients, NULL);
        if (ent->client->pers.weapon && Q_stricmp(ent->client->pers.weapon->pickup_name, wname) == 0)
            break;
    }
    assert(ent->client->weaponstate == WEAPON_ACTIVATING);
    ticks = 0;
    while (ent->client->weaponstate == WEAPON_ACTIVATING && ticks < 40)
    {
        dll_step_clients_and_frame(ge, num_clients, NULL);
        ticks++;
    }
    assert(ent->client->weaponstate == WEAPON_READY);
    *out_draw = ticks;

    /* Hide */
    Com_sprintf(cmd, sizeof(cmd), "use %s", other_wname);
    dll_exec_cmd(ge, ent, cmd);
    dll_step_clients_and_frame(ge, num_clients, NULL);
    assert(ent->client->weaponstate == WEAPON_DROPPING);
    ticks = 0;
    while (ent->client->pers.weapon && Q_stricmp(ent->client->pers.weapon->pickup_name, wname) == 0 && ticks < 40)
    {
        dll_step_clients_and_frame(ge, num_clients, NULL);
        ticks++;
    }
    *out_hide = ticks;

    /* Arm & Release/Switch-back */
    dll_equip_instant(ge, ent, wname, num_clients);
    ent->client->grenade_time = 0.0f;
    memset(cmds, 0, sizeof(cmds));
    cmds[slot].buttons = BUTTON_ATTACK;
    dll_step_clients_and_frame(ge, num_clients, cmds); /* Tick 0: enters WEAPON_FIRING at frame 7 */
    assert(ent->client->weaponstate == WEAPON_FIRING);
    *out_arm = 0;
    *out_release = 0;
    for (ticks = 1; ticks <= 35; ticks++)
    {
        dll_step_clients_and_frame(ge, num_clients, NULL);
        if (*out_arm == 0 && ent->client->grenade_time > 0.0f)
            *out_arm = ticks;
        if (!ent->client->pers.weapon || Q_stricmp(ent->client->pers.weapon->pickup_name, wname) != 0)
        {
            *out_release = ticks;
            break;
        }
    }
    assert(*out_arm > 0 && *out_release > 0);
}

static const char *TEST_BOMB_MAP_ENTS =
    "{\n\"classname\" \"worldspawn\"\n\"message\" \"bom_unit\"\n}\n"
    "{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 0 24\"\n}\n"
    "{\n\"classname\" \"info_crash_start\"\n\"origin\" \"0 0 24\"\n\"angle\" \"0\"\n}\n"
    "{\n\"classname\" \"info_gang_start\"\n\"origin\" \"200 0 24\"\n\"angle\" \"180\"\n}\n"
    "{\n\"classname\" \"trigger_bomb\"\n\"model\" \"*1\"\n\"origin\" \"100 0 24\"\n}\n";

static const char *TEST_VIP_MAP_ENTS =
    "{\n\"classname\" \"worldspawn\"\n\"message\" \"vip_unit\"\n}\n"
    "{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 0 24\"\n}\n"
    "{\n\"classname\" \"info_crash_start\"\n\"origin\" \"0 0 24\"\n\"angle\" \"0\"\n}\n"
    "{\n\"classname\" \"info_gang_start\"\n\"origin\" \"200 0 24\"\n\"angle\" \"180\"\n}\n"
    "{\n\"classname\" \"trigger_vip\"\n\"model\" \"*1\"\n\"origin\" \"400 0 24\"\n}\n";

static const char *TEST_TREES_MAP_ENTS =
    "{\n\"classname\" \"worldspawn\"\n\"message\" \"bom_cold\"\n}\n"
    "{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 0 24\"\n}\n"
    "{\n\"classname\" \"trigger_bomb\"\n\"model\" \"*1\"\n\"origin\" \"100 0 24\"\n}\n"
    /* 5 exact bom_cold item_pack trees (models/egypt/spru.md2) */
    "{\n\"angle\" \"0\"\n\"model\" \"models/egypt/spru.md2\"\n\"origin\" \"-352 -416 324\"\n\"classname\" \"item_pack\"\n}\n"
    "{\n\"classname\" \"item_pack\"\n\"origin\" \"304 3040 196\"\n\"model\" \"models/egypt/spru.md2\"\n\"angle\" \"0\"\n}\n"
    "{\n\"classname\" \"item_pack\"\n\"origin\" \"16 672 68\"\n\"model\" \"models/egypt/spru.md2\"\n\"angle\" \"0\"\n}\n"
    "{\n\"angle\" \"0\"\n\"model\" \"models/egypt/spru.md2\"\n\"origin\" \"-798 352 324\"\n\"classname\" \"item_pack\"\n}\n"
    "{\n\"angle\" \"0\"\n\"model\" \"models/egypt/spru.md2\"\n\"origin\" \"-990 3216 196\"\n\"classname\" \"item_pack\"\n}\n"
    /* 5 exact bom_heat item_pack trees (models/egypt/tree.md2) */
    "{\n\"angle\" \"0\"\n\"model\" \"models/egypt/tree.md2\"\n\"origin\" \"-352 -416 324\"\n\"classname\" \"item_pack\"\n}\n"
    "{\n\"classname\" \"item_pack\"\n\"origin\" \"304 3040 196\"\n\"model\" \"models/egypt/tree.md2\"\n\"angle\" \"0\"\n}\n"
    "{\n\"classname\" \"item_pack\"\n\"origin\" \"16 672 68\"\n\"model\" \"models/egypt/tree.md2\"\n\"angle\" \"0\"\n}\n"
    "{\n\"angle\" \"0\"\n\"model\" \"models/egypt/tree.md2\"\n\"origin\" \"-798 352 324\"\n\"classname\" \"item_pack\"\n}\n"
    "{\n\"angle\" \"0\"\n\"model\" \"models/egypt/tree.md2\"\n\"origin\" \"-990 3216 196\"\n\"classname\" \"item_pack\"\n}\n"
    /* Native misc_model to verify MH 0.6c 8-byte rounding on height/distance & no forced drop */
    "{\n\"classname\" \"misc_model\"\n\"model\" \"models/egypt/tree.md2\"\n\"origin\" \"100 100 200\"\n\"height\" \"35\"\n\"distance\" \"25\"\n\"spawnflags\" \"8\"\n}\n";

static void dll_boot_match_bomb(game_export_t *ge, edict_t **out_p1, edict_t **out_p2, edict_t **out_spec)
{
    int i;
    edict_t *p1, *p2, *spec;
    ge->SpawnEntities("bom_unit", (char *)TEST_BOMB_MAP_ENTS, "");
    dll_connect_client(ge, 0, "CrashHuman", "\\chyp\\1\\cgmn\\1\\cv\\7");
    dll_connect_client(ge, 1, "MafiaHuman", "\\chyp\\1\\cgmn\\1\\cv\\7");
    dll_connect_client(ge, 2, "SpecWatcher", "");
    p1 = dll_ent(ge, 1);
    p2 = dll_ent(ge, 2);
    spec = dll_ent(ge, 3);
    dll_exec_cmd(ge, p1, "join crash");
    dll_exec_cmd(ge, p2, "join crenshaw");
    /* Advance until both teams are spawned into a real MATCH round (bomber assigned + weapons equipped) */
    for (i = 0; i < 300; i++)
    {
        dll_step_clients_and_frame(ge, 3, NULL);
        if (p1->playing_ingame == TRUE && p2->playing_ingame == TRUE &&
            p2->crashType == CRASH_BOMBHOLDER &&
            p1->client->pers.weapon && p2->client->pers.weapon &&
            p1->client->showscores == NO_SCOREBOARD)
            break;
    }
    assert(p1->playing_ingame == TRUE && p2->playing_ingame == TRUE && p2->crashType == CRASH_BOMBHOLDER);
    assert(spec->client->pers.team == 0 && spec->client->pers.spectator == SPECTATING);
    if (out_p1) *out_p1 = p1;
    if (out_p2) *out_p2 = p2;
    if (out_spec) *out_spec = spec;
}

static void run_live_dll_suite(const char *label, const char *dll_path, qboolean is_joybots_dll)
{
    typedef game_export_t *(*getgameapi_fn)(game_import_t *);
    void *hmod;
    getgameapi_fn pGetGameAPI;
    game_import_t dgi;
    game_export_t *ge;
    edict_t *p1, *p2, *spec;
    int i;

    printf("\n--- Live GetGameAPI Suite [%s]: %s ---\n", label, dll_path);
    hmod = LoadLibraryA(dll_path);
    assert(hmod != NULL);
    pGetGameAPI = (getgameapi_fn)GetProcAddress(hmod, "GetGameAPI");
    assert(pGetGameAPI != NULL);

    dll_init_gi(&dgi);
    /* Write minimal crash.cfg in build-crash/ so InitGame() loads cleanly without gi.error */
    {
        FILE *cf = fopen("build-crash\\crash.cfg", "w");
        if (cf)
        {
            fprintf(cf, "// unit test crash.cfg\ndefault_map bom_unit\ndefault_timelimit 4\ndefault_map_timelimit 30\n");
            fclose(cf);
        }
    }
    /* Engine-level cvars (maxclients/deathmatch/teamplay/game) */
    dll_gi_cvar_set("game", "build-crash");
    dll_gi_cvar_set("maxclients", "8");
    dll_gi_cvar_set("deathmatch", "1");
    dll_gi_cvar_set("teamplay", "4");

    ge = pGetGameAPI(&dgi);
    assert(ge != NULL && ge->Init != NULL);
    g_dll_ge = ge;
    if (setjmp(g_dll_err_jmp) != 0)
        assert(!"Unexpected gi.error during live DLL suite");

    ge->Init();

    /* ===== TEST 23A: Cvar Defaults ===== */
    assert(dll_get_cvar_str("crash_weap_order")      && strcmp(dll_get_cvar_str("crash_weap_order"), "1") == 0);
    assert(dll_get_cvar_str("crash_round_hold")      && strcmp(dll_get_cvar_str("crash_round_hold"), "1") == 0);
    assert(dll_get_cvar_str("sv_reload_cancel")      && strcmp(dll_get_cvar_str("sv_reload_cancel"), "1") == 0);
    assert(dll_get_cvar_str("sv_killer_health")      && strcmp(dll_get_cvar_str("sv_killer_health"), "1") == 0);
    assert(dll_get_cvar_str("sv_killer_armor")       && strcmp(dll_get_cvar_str("sv_killer_armor"), "1") == 0);
    assert(dll_get_cvar_str("crash_team_outline")    && strcmp(dll_get_cvar_str("crash_team_outline"), "0") == 0);
    assert(dll_get_cvar_str("crash_radar_teammates") && strcmp(dll_get_cvar_str("crash_radar_teammates"), "1") == 0);
    assert(dll_get_cvar_str("crash_kick")            && strcmp(dll_get_cvar_str("crash_kick"), "1") == 0);
    assert(dll_get_cvar_str("crash_fast_equip")      && strcmp(dll_get_cvar_str("crash_fast_equip"), "1") == 0);
    assert(dll_get_cvar_str("crash_nade_sync")       && strcmp(dll_get_cvar_str("crash_nade_sync"), "1") == 0);
    assert(dll_get_cvar_str("crash_easy_bomb")       && strcmp(dll_get_cvar_str("crash_easy_bomb"), "1") == 0);
    assert(dll_get_cvar_str("crash_bomb_retract")    && strcmp(dll_get_cvar_str("crash_bomb_retract"), "1") == 0);
    assert(dll_get_cvar_str("crash_pointblank_2x")   && strcmp(dll_get_cvar_str("crash_pointblank_2x"), "1") == 0);
    assert(dll_get_cvar_str("crash_melee_50")        && strcmp(dll_get_cvar_str("crash_melee_50"), "1") == 0);
    assert(dll_get_cvar_str("crash_backstab")        && strcmp(dll_get_cvar_str("crash_backstab"), "1") == 0);
    assert(dll_get_cvar_str("crash_sniper_hs")       && strcmp(dll_get_cvar_str("crash_sniper_hs"), "0") == 0);
    assert(dll_get_cvar_str("bm_team_grenades")      && strcmp(dll_get_cvar_str("bm_team_grenades"), "0") == 0);
    assert(dll_get_cvar_str("sv_stealth_doors")      && strcmp(dll_get_cvar_str("sv_stealth_doors"), "1") == 0);
    assert(dll_get_cvar_str("sv_pull_doors")         && strcmp(dll_get_cvar_str("sv_pull_doors"), "1") == 0);
    if (is_joybots_dll)
    {
        assert(dll_get_cvar_str("jb_crash_bot_vip")  && strcmp(dll_get_cvar_str("jb_crash_bot_vip"), "0") == 0);
        assert(dll_get_cvar_str("jb_crash_bot_bomb") && strcmp(dll_get_cvar_str("jb_crash_bot_bomb"), "0") == 0);
        /* Disable autofill bots for deterministic live human-client tests */
        dll_gi_cvar_set("jb_enable", "0");
        dll_gi_cvar_set("jb_autofill", "0");
    }
    printf("  [%s] 23A Cvar defaults verified: OK!\n", label);

    /* ===== TEST 23B: All 10 bom_cold/bom_heat trees grounded via misc_model in g_misc.c + MH 0.6c 8-byte rounding + zero hypov8 molotov ===== */
    {
        static const float orig_z[10] = { 324, 196, 68, 324, 196, 324, 196, 68, 324, 196 };
        int tree_ents[10];
        int tree_count = 0;
        int native_ent = -1;
        qboolean saw_stock_molotov = false;
        qboolean saw_hypo_molotov = false;

        g_dll_trace_mode = 1;
        g_dll_model_count = 0;
        ge->SpawnEntities("bom_cold", (char *)TEST_TREES_MAP_ENTS, "");

        for (i = 1; i <= g_dll_model_count; i++)
        {
            if (strstr(g_dll_models[i], "v_molotov/molotov.mdx")) saw_stock_molotov = true;
            if (strstr(g_dll_models[i], "v_molotov/v_molotov.mdx") || strstr(g_dll_models[i], "v_molotov/hand.mdx"))
                saw_hypo_molotov = true;
        }
        assert(saw_stock_molotov == true);
        assert(saw_hypo_molotov == false);

        for (i = 9; i < ge->num_edicts; i++)
        {
            edict_t *e = dll_ent(ge, i);
            if (!e->inuse || !e->classname || strcmp(e->classname, "misc_model") != 0)
                continue;
            if (e->spawnflags & 8)
                native_ent = i;
            else if (tree_count < 10)
                tree_ents[tree_count++] = i;
        }
        assert(tree_count == 10);
        assert(native_ent >= 0);

        /* Verify MH 0.6c 8-byte rounding on native misc_model: height 35 -> 40, distance 25 -> +-32 */
        {
            edict_t *ne = dll_ent(ge, native_ent);
            assert(fabsf(ne->maxs[2] - 40.0f) < 0.01f);
            assert(fabsf(ne->mins[0] - (-32.0f)) < 0.01f && fabsf(ne->maxs[0] - 32.0f) < 0.01f);
            assert(fabsf(ne->mins[1] - (-32.0f)) < 0.01f && fabsf(ne->maxs[1] - 32.0f) < 0.01f);
        }

        /* Run 4 frames so deferred misc_model_droptofloor executes at +2 FRAMETIME */
        for (i = 0; i < 4; i++)
            ge->RunFrame();

        for (i = 0; i < 10; i++)
        {
            edict_t *te = dll_ent(ge, tree_ents[i]);
            assert(te->inuse == true);
            assert((te->s.effects & EF_ROTATE) == 0);
            assert(te->think == NULL);
            /* Dropped 29u from orig_z onto simulated terrain 44u below origin */
            assert(fabsf(te->s.origin[2] - (orig_z[i] - 29.0f)) < 0.1f);
        }
        /* Native misc_model did NOT drop */
        assert(fabsf(dll_ent(ge, native_ent)->s.origin[2] - 200.0f) < 0.1f);
        g_dll_trace_mode = 0;
        printf("  [%s] 23B All 10 bom_cold/bom_heat trees grounded via g_misc.c misc_model + 8-byte rounding + stock molotov.mdx: OK!\n", label);
    }

    /* ===== TEST 24: Key-number weapnext/weapprev order (crash_weap_order=1 vs 0) ===== */
    {
        static const char *t1_order[8] = { "Pipe", "Pistol", "Shotgun", "mp5", "m4a1", "grenade", "msg90", "defuse" };
        static const char *t2_order[8] = { "Pipe", "Pistol", "Shotgun", "uzi", "dragunov", "molotov", "awsm", "bomb" };
        int k;

        dll_gi_cvar_set("crash_weap_order", "1");
        dll_gi_cvar_set("crash_round_hold", "0");
        dll_boot_match_bomb(ge, &p1, &p2, &spec);
        for (i = 0; i < 15; i++) dll_step_clients_and_frame(ge, 3, NULL); /* clear 1s hold */

        /* Team 1 forward 1..8 + wrap */
        dll_equip_instant(ge, p1, "Pipe", 3);
        for (k = 1; k <= 8; k++)
        {
            const char *want = t1_order[k % 8];
            dll_exec_cmd(ge, p1, "weapnext");
            assert(p1->client->newweapon && Q_stricmp(p1->client->newweapon->pickup_name, want) == 0);
            dll_equip_instant(ge, p1, want, 3);
        }
        /* Team 1 backward wrap 1->8->7..->1 */
        for (k = 7; k >= 0; k--)
        {
            const char *want = t1_order[k];
            dll_exec_cmd(ge, p1, "weapprev");
            assert(p1->client->newweapon && Q_stricmp(p1->client->newweapon->pickup_name, want) == 0);
            dll_equip_instant(ge, p1, want, 3);
        }
        /* Empty-ammo skip check: empty Shotgun (clip=0 & shells=0) while holding Pistol -> weapnext skips Shotgun to mp5! */
        {
            int sh_clip_idx, sh_ammo_idx;
            dll_equip_instant(ge, p1, "Shotgun", 3);
            sh_clip_idx = p1->client->clip_index;
            sh_ammo_idx = p1->client->ammo_index;
            dll_equip_instant(ge, p1, "Pistol", 3);
            p1->client->pers.weapon_clip[sh_clip_idx] = 0;
            p1->client->pers.inventory[sh_ammo_idx] = 0;
            dll_exec_cmd(ge, p1, "weapnext");
            assert(p1->client->newweapon && Q_stricmp(p1->client->newweapon->pickup_name, "mp5") == 0);
            /* Restore Shotgun ammo for later tests */
            p1->client->pers.weapon_clip[sh_clip_idx] = 8;
        }
        /* Team 2 forward 1..8 + wrap */
        dll_equip_instant(ge, p2, "Pipe", 3);
        for (k = 1; k <= 8; k++)
        {
            const char *want = t2_order[k % 8];
            dll_exec_cmd(ge, p2, "weapnext");
            assert(p2->client->newweapon && Q_stricmp(p2->client->newweapon->pickup_name, want) == 0);
            dll_equip_instant(ge, p2, want, 3);
        }
        /* crash_weap_order = 0: falls back to stock itemlist[] order (from m4a1 -> msg90, NOT grenade!) */
        dll_gi_cvar_set("crash_weap_order", "0");
        dll_equip_instant(ge, p1, "m4a1", 3);
        dll_exec_cmd(ge, p1, "weapnext");
        assert(p1->client->newweapon && Q_stricmp(p1->client->newweapon->pickup_name, "msg90") == 0);
        dll_gi_cvar_set("crash_weap_order", "1");
        printf("  [%s] 24 Key-number weapnext/weapprev order (1..8 wrap, empty-ammo skip, stock fallback): OK!\n", label);
    }

    /* ===== TEST 25: Pre-round spawn hold (crash_round_hold=1 -> 30f/3s, 0 -> 10f/1s) ===== */
    {
        int mode;
        for (mode = 1; mode >= 0; mode--)
        {
            int hold_frames = mode ? 30 : 10;
            int f;
            float start_x;
            int clip0;
            usercmd_t cmds[4];

            dll_gi_cvar_set("crash_round_hold", mode ? "1" : "0");
            ge->SpawnEntities("bom_unit", (char *)TEST_BOMB_MAP_ENTS, "");
            dll_connect_client(ge, 0, "HoldCrash", "");
            dll_connect_client(ge, 1, "HoldMafia", "");
            p1 = dll_ent(ge, 1);
            p2 = dll_ent(ge, 2);
            dll_exec_cmd(ge, p1, "join crash");
            dll_exec_cmd(ge, p2, "join crenshaw");
            /* Step until the EXACT frame SpawnPlayers spawns players into MATCH (bomber assigned) */
            for (f = 0; f < 300; f++)
            {
                dll_step_clients_and_frame(ge, 2, NULL);
                if (p1->playing_ingame == TRUE && p2->playing_ingame == TRUE &&
                    p2->crashType == CRASH_BOMBHOLDER && p1->client->pers.weapon)
                    break;
            }
            assert(p1->playing_ingame == TRUE && p2->crashType == CRASH_BOMBHOLDER);
            start_x = p1->s.origin[0];
            clip0 = p1->client->pers.weapon_clip[p1->client->clip_index];

            /* During hold: try moving + shooting + quicknade + doorkick -> ALL blocked, while weapon swap SUCCEEDS! */
            dll_exec_cmd(ge, p1, "use Pistol");
            for (f = 2; f < hold_frames; f++)
            {
                memset(cmds, 0, sizeof(cmds));
                cmds[0].forwardmove = 400;
                cmds[0].buttons = BUTTON_ATTACK;
                dll_step_clients_and_frame(ge, 2, cmds);
                assert((p1->client->ps.pmove.pm_flags & PMF_NO_PREDICTION) != 0);
                assert(fabsf(p1->s.origin[0] - start_x) < 0.01f);
            }
            /* Weapon swap to Pistol MUST have completed cleanly during hold, and Pistol MUST NOT have fired! */
            assert(p1->client->pers.weapon && Q_stricmp(p1->client->pers.weapon->pickup_name, "Pistol") == 0);
            assert(p1->client->pers.weapon_clip[p1->client->clip_index] == 10);
            assert(p1->client->weaponstate == WEAPON_READY);

            /* Quicknade & doorkick blocked during hold */
            dll_exec_cmd(ge, p1, "quicknade");
            assert(!p1->client->newweapon);
            p1->client->kpx_kick_next_time = 0.0f;
            dll_exec_cmd(ge, p1, "doorkick");
            assert(p1->client->kpx_kick_next_time == 0.0f);

            /* Advance past hold_frames -> PMF_NO_PREDICTION clears, player moves AND fires! */
            for (f = 0; f < 3; f++)
            {
                memset(cmds, 0, sizeof(cmds));
                cmds[0].forwardmove = 400;
                cmds[0].buttons = BUTTON_ATTACK;
                dll_step_clients_and_frame(ge, 2, cmds);
            }
            assert((p1->client->ps.pmove.pm_flags & PMF_NO_PREDICTION) == 0);
            assert(p1->s.origin[0] > start_x + 1.0f);
            assert(p1->client->pers.weapon_clip[p1->client->clip_index] < 10);
        }
        dll_gi_cvar_set("crash_round_hold", "1");
        printf("  [%s] 25 Pre-round hold (30f/3s & 10f/1s: move/fire/nade/kick blocked, weapon swap allowed): OK!\n", label);
    }

    /* ===== TEST 26: Mid-fire switch blocked, reload cancel & reload queue kept, clips, sniper 150/spread, molotov 24u, pakversion=6, VIP skin ===== */
    {
        usercmd_t cmds[4];
        dll_gi_cvar_set("crash_round_hold", "0");
        dll_boot_match_bomb(ge, &p1, &p2, &spec);
        for (i = 0; i < 15; i++) dll_step_clients_and_frame(ge, 3, NULL);

        /* 26A: Stock 0.6 clip sizes */
        dll_equip_instant(ge, p1, "Pistol", 3);   assert(p1->client->pers.weapon_clip[p1->client->clip_index] == 10);
        dll_equip_instant(ge, p1, "Shotgun", 3);  assert(p1->client->pers.weapon_clip[p1->client->clip_index] == 8);
        dll_equip_instant(ge, p1, "mp5", 3);      assert(p1->client->pers.weapon_clip[p1->client->clip_index] == 30);
        dll_equip_instant(ge, p1, "m4a1", 3);     assert(p1->client->pers.weapon_clip[p1->client->clip_index] == 30);
        dll_equip_instant(ge, p1, "msg90", 3);    assert(p1->client->pers.weapon_clip[p1->client->clip_index] == 5);
        dll_equip_instant(ge, p2, "uzi", 3);      assert(p2->client->pers.weapon_clip[p2->client->clip_index] == 30);
        dll_equip_instant(ge, p2, "dragunov", 3); assert(p2->client->pers.weapon_clip[p2->client->clip_index] == 30);
        dll_equip_instant(ge, p2, "awsm", 3);     assert(p2->client->pers.weapon_clip[p2->client->clip_index] == 5);

        /* 26B: Mid-fire weapon switch BLOCKED on New_Weapon_Generic (AWP), Weapon_Generic (Pistol), and Shotgun */
        dll_equip_instant(ge, p2, "awsm", 3);
        memset(cmds, 0, sizeof(cmds));
        cmds[1].buttons = BUTTON_ATTACK;
        dll_step_clients_and_frame(ge, 3, cmds); /* fires AWP, enters WEAPON_FIRING (frame 7 of 6..24) */
        assert(p2->client->weaponstate == WEAPON_FIRING);
        dll_exec_cmd(ge, p2, "use Pistol");
        dll_step_clients_and_frame(ge, 3, NULL);
        assert(p2->client->weaponstate == WEAPON_FIRING); /* MUST NOT cancel mid-shot! */
        assert(Q_stricmp(p2->client->pers.weapon->pickup_name, "awsm") == 0);
        /* Wait for shot to finish -> then swaps to Pistol cleanly */
        for (i = 0; i < 30; i++)
        {
            dll_step_clients_and_frame(ge, 3, NULL);
            if (Q_stricmp(p2->client->pers.weapon->pickup_name, "Pistol") == 0) break;
        }
        assert(Q_stricmp(p2->client->pers.weapon->pickup_name, "Pistol") == 0);

        /* Pistol mid-fire switch blocked */
        dll_equip_instant(ge, p1, "Pistol", 3);
        memset(cmds, 0, sizeof(cmds));
        cmds[0].buttons = BUTTON_ATTACK;
        dll_step_clients_and_frame(ge, 3, cmds);
        assert(p1->client->weaponstate == WEAPON_FIRING);
        dll_exec_cmd(ge, p1, "use Pipe");
        dll_step_clients_and_frame(ge, 3, NULL);
        assert(p1->client->weaponstate == WEAPON_FIRING); /* MUST NOT cancel mid-shot! */
        for (i = 0; i < 20; i++) dll_step_clients_and_frame(ge, 3, NULL);

        /* Shotgun mid-fire switch blocked */
        dll_equip_instant(ge, p1, "Shotgun", 3);
        memset(cmds, 0, sizeof(cmds));
        cmds[0].buttons = BUTTON_ATTACK;
        dll_step_clients_and_frame(ge, 3, cmds);
        assert(p1->client->weaponstate == WEAPON_FIRING);
        dll_exec_cmd(ge, p1, "use Pipe");
        dll_step_clients_and_frame(ge, 3, NULL);
        assert(p1->client->weaponstate == WEAPON_FIRING); /* MUST NOT cancel mid-shot! */
        for (i = 0; i < 40; i++) dll_step_clients_and_frame(ge, 3, NULL);

        /* 26C: sv_reload_cancel=1 cancels WEAPON_RELOADING and WEAPON_ACTIVATING */
        dll_equip_instant(ge, p1, "m4a1", 3);
        p1->client->pers.weapon_clip[p1->client->clip_index] = 15;
        dll_exec_cmd(ge, p1, "reload");
        dll_step_clients_and_frame(ge, 3, NULL);
        assert(p1->client->weaponstate == WEAPON_RELOADING);
        dll_exec_cmd(ge, p1, "use Pistol");
        dll_step_clients_and_frame(ge, 3, NULL);
        assert(p1->client->weaponstate == WEAPON_DROPPING);
        for (i = 0; i < 20 && Q_stricmp(p1->client->pers.weapon->pickup_name, "Pistol") != 0; i++)
            dll_step_clients_and_frame(ge, 3, NULL);
        assert(p1->client->weaponstate == WEAPON_ACTIVATING);
        dll_exec_cmd(ge, p1, "use m4a1");
        dll_step_clients_and_frame(ge, 3, NULL);
        assert(p1->client->weaponstate == WEAPON_DROPPING);
        for (i = 0; i < 20; i++) dll_step_clients_and_frame(ge, 3, NULL);

        /* 26D: 0.6d reload-queuing while firing KEPT */
        dll_equip_instant(ge, p2, "awsm", 3);
        memset(cmds, 0, sizeof(cmds));
        cmds[1].buttons = BUTTON_ATTACK;
        dll_step_clients_and_frame(ge, 3, cmds); /* fires 1 round (clip 4->3), enters WEAPON_FIRING */
        assert(p2->client->weaponstate == WEAPON_FIRING);
        dll_exec_cmd(ge, p2, "reload");
        assert(p2->client->reload_weapon == true);
        dll_step_clients_and_frame(ge, 3, NULL);
        assert(p2->client->weaponstate == WEAPON_FIRING); /* finishes shot first! */
        for (i = 0; i < 25 && p2->client->weaponstate == WEAPON_FIRING; i++)
            dll_step_clients_and_frame(ge, 3, NULL);
        assert(p2->client->weaponstate == WEAPON_RELOADING); /* transitions cleanly to reload! */
        for (i = 0; i < 40 && p2->client->weaponstate != WEAPON_READY; i++)
            dll_step_clients_and_frame(ge, 3, NULL);

        /* 26E: Sniper unscoped damage = 150, spread = 500 (unscoped still) vs 0 (scoped still) */
        {
            float unscoped_dev = 0.0f, scoped_dev = 0.0f;
            int shots;
            dll_equip_instant(ge, p1, "msg90", 3);
            VectorSet(p1->s.origin, 0.0f, 0.0f, 24.0f);
            VectorClear(p1->client->v_angle);
            dll_gi_linkentity(p1);
            /* Move p2 out of line first to measure pure spread on long ray */
            VectorSet(p2->s.origin, 0.0f, 400.0f, 24.0f);
            dll_gi_linkentity(p2);
            /* Wait 4 ticks still so move_frame+2 < framenum (still) */
            for (i = 0; i < 4; i++) dll_step_clients_and_frame(ge, 3, NULL);
            p1->scope = 0;
            for (shots = 0; shots < 3; shots++)
            {
                memset(cmds, 0, sizeof(cmds));
                cmds[0].buttons = BUTTON_ATTACK;
                g_dll_shot_trace_count = 0;
                dll_step_clients_and_frame(ge, 3, cmds);
                assert(g_dll_shot_trace_count >= 1);
                {
                    float dy = fabsf(g_dll_last_shot_end[1] - g_dll_last_shot_start[1]);
                    float dz = fabsf(g_dll_last_shot_end[2] - g_dll_last_shot_start[2]);
                    if (dy + dz > unscoped_dev) unscoped_dev = dy + dz;
                }
                for (i = 0; i < 22; i++) dll_step_clients_and_frame(ge, 3, NULL);
            }
            assert(unscoped_dev > 10.0f); /* Unscoped has 500 spread */
            /* Scoped still -> zero spread! */
            p1->scope = 1;
            p1->client->pers.weapon_clip[p1->client->clip_index] = 5;
            memset(cmds, 0, sizeof(cmds));
            cmds[0].buttons = BUTTON_ATTACK;
            g_dll_shot_trace_count = 0;
            dll_step_clients_and_frame(ge, 3, cmds);
            assert(g_dll_shot_trace_count >= 1);
            scoped_dev = fabsf(g_dll_last_shot_end[1] - g_dll_last_shot_start[1]) +
                         fabsf(g_dll_last_shot_end[2] - g_dll_last_shot_start[2]);
            assert(scoped_dev < 0.5f);
            for (i = 0; i < 22; i++) dll_step_clients_and_frame(ge, 3, NULL);
            /* Scoped moving -> +500 spread! */
            {
                float move_dev = 0.0f;
                for (shots = 0; shots < 3; shots++)
                {
                    memset(cmds, 0, sizeof(cmds));
                    cmds[0].forwardmove = 400;
                    cmds[0].buttons = BUTTON_ATTACK;
                    g_dll_shot_trace_count = 0;
                    dll_step_clients_and_frame(ge, 3, cmds);
                    assert(g_dll_shot_trace_count >= 1);
                    {
                        float dy = fabsf(g_dll_last_shot_end[1] - g_dll_last_shot_start[1]);
                        float dz = fabsf(g_dll_last_shot_end[2] - g_dll_last_shot_start[2]);
                        if (dy + dz > move_dev) move_dev = dy + dz;
                    }
                    for (i = 0; i < 22; i++) dll_step_clients_and_frame(ge, 3, NULL);
                }
                assert(move_dev > 10.0f); /* Moving adds +500 spread even when scoped! */
            }
            /* Unscoped direct close hit deals full 150 damage (step 3 frames so unlagged history sits at target pos) */
            p1->scope = 0;
            p1->client->pers.weapon_clip[p1->client->clip_index] = 5;
            VectorSet(p1->s.origin, 0.0f, 0.0f, 24.0f);
            dll_gi_linkentity(p1);
            VectorSet(p2->s.origin, 80.0f, 0.0f, 24.0f);
            dll_gi_linkentity(p2);
            memset(p2->client->pers.inventory, 0, sizeof(p2->client->pers.inventory));
            p2->health = 200;
            for (i = 0; i < 3; i++) dll_step_clients_and_frame(ge, 3, NULL);
            memset(cmds, 0, sizeof(cmds));
            cmds[0].buttons = BUTTON_ATTACK;
            dll_step_clients_and_frame(ge, 3, cmds);
            if (p2->health != 50)
                fprintf(stderr, "SNIPER DMG FAIL: p2->health=%d p1_org=(%.1f,%.1f,%.1f) p2_org=(%.1f,%.1f,%.1f) shot_end=(%.1f,%.1f,%.1f)\n",
                    p2->health, p1->s.origin[0], p1->s.origin[1], p1->s.origin[2],
                    p2->s.origin[0], p2->s.origin[1], p2->s.origin[2],
                    g_dll_last_shot_end[0], g_dll_last_shot_end[1], g_dll_last_shot_end[2]);
            assert(p2->health == 50); /* 200 - 150 = 50! */
            for (i = 0; i < 22; i++) dll_step_clients_and_frame(ge, 3, NULL);
        }

        /* 26F: Molotov forward spawn offset = 24 (not 16) */
        {
            edict_t *molo_ent = NULL;
            dll_boot_match_bomb(ge, &p1, &p2, &spec);
            for (i = 0; i < 15; i++) dll_step_clients_and_frame(ge, 3, NULL);
            dll_equip_instant(ge, p2, "molotov", 3);
            VectorSet(p2->s.origin, 100.0f, 0.0f, 24.0f);
            VectorClear(p2->client->v_angle);
            dll_gi_linkentity(p2);
            memset(cmds, 0, sizeof(cmds));
            cmds[1].buttons = BUTTON_ATTACK;
            dll_step_clients_and_frame(ge, 3, cmds); /* tick 0 */
            for (i = 1; i <= 15; i++)
                dll_step_clients_and_frame(ge, 3, NULL);
            /* Find newly spawned molotov entity (classname "molotov") */
            for (i = 9; i < ge->num_edicts; i++)
            {
                edict_t *e = dll_ent(ge, i);
                if (e->inuse && e->classname && strcmp(e->classname, "molotov") == 0)
                {
                    molo_ent = e;
                    break;
                }
            }
            assert(molo_ent != NULL);
            /* On release frame, velocity is 750 along +X so after 1 physics step s.origin[0] = 100 + 24 + 75 = 199 (vs 191 for 16u) */
            assert(fabsf(molo_ent->s.origin[0] - 199.0f) < 2.0f);
        }

        /* 26G: pakversion=6 accepted, pakversion=5 kicked, VIP skin ALWAYS male_vip/001 056 057 (NEVER gm1!) */
        {
            char vcmd[96];
            edict_t *vp1, *vp2;
            ge->SpawnEntities("vip_unit", (char *)TEST_VIP_MAP_ENTS, "");
            dll_connect_client(ge, 0, "VipCrash", "\\chyp\\1\\cgmn\\1\\cv\\7");
            dll_connect_client(ge, 1, "VipMafia", "\\chyp\\1\\cgmn\\1\\cv\\7");
            vp1 = dll_ent(ge, 1);
            vp2 = dll_ent(ge, 2);
            assert(vp1->kickdelay == 0); /* pakversion=6 accepted! */
            /* Verify pakversion=5 gets rejected on a fresh check */
            if (g_dll_ver_check[0])
            {
                Com_sprintf(vcmd, sizeof(vcmd), "%s 5", g_dll_ver_check);
                dll_exec_cmd(ge, vp2, vcmd);
                assert(vp2->kickdelay > 0);
                vp2->kickdelay = 0;
                Com_sprintf(vcmd, sizeof(vcmd), "%s 6", g_dll_ver_check);
                dll_exec_cmd(ge, vp2, vcmd);
                assert(vp2->kickdelay == 0);
            }
            dll_exec_cmd(ge, vp1, "join crash");
            dll_exec_cmd(ge, vp2, "join crenshaw");
            for (i = 0; i < 300; i++)
            {
                dll_step_clients_and_frame(ge, 2, NULL);
                if (vp1->playing_ingame == TRUE && vp2->playing_ingame == TRUE)
                    break;
            }
            assert(vp1->crashType == CRASH_VIP);
            /* VIP Desert Eagle clip = 7 */
            assert(vp1->client->pers.weapon && Q_stricmp(vp1->client->pers.weapon->pickup_name, "desert") == 0);
            assert(vp1->client->pers.weapon_clip[vp1->client->clip_index] == 7);
            /* CS_PLAYERSKINS for slot 0 MUST contain male_vip/001 056 057 and NEVER gm1! */
            assert(strstr(g_dll_cs[CS_PLAYERSKINS + 0], "male_vip/001 056 057") != NULL);
            assert(strstr(g_dll_cs[CS_PLAYERSKINS + 0], "gm1") == NULL);
        }
        printf("  [%s] 26 Mid-fire block, reload cancel/queue, clips (30/5/10/8/7), sniper 150+spread, molotov 24u, pak6, VIP skin: OK!\n", label);
    }

    /* ===== TEST 27: Paired Weapon Animation Tick Parity Table (Live Measured) ===== */
    {
        int mp5_d, mp5_h, mp5_r, mp5_f, uzi_d, uzi_h, uzi_r, uzi_f;
        int m4_d, m4_h, m4_r, m4_f, dr_d, dr_h, dr_r, dr_f;
        int awp_d, awp_h, awp_r, awp_f, msg_d, msg_h, msg_r, msg_f;
        int gr_d, gr_h, gr_a, gr_rel, mo_d, mo_h, mo_a, mo_rel;

        dll_gi_cvar_set("crash_fast_equip", "1");
        dll_gi_cvar_set("crash_nade_sync", "1");
        dll_gi_cvar_set("crash_round_hold", "0");
        dll_boot_match_bomb(ge, &p1, &p2, &spec);
        for (i = 0; i < 15; i++) dll_step_clients_and_frame(ge, 3, NULL);
        /* Keep players far apart so shots never kill each other */
        VectorSet(p1->s.origin, 0.0f, -500.0f, 24.0f); dll_gi_linkentity(p1);
        VectorSet(p2->s.origin, 0.0f,  500.0f, 24.0f); dll_gi_linkentity(p2);

        dll_measure_gun_pair_ticks(ge, p1, 0, 3, "mp5",      "Pipe", &mp5_d, &mp5_h, &mp5_r, &mp5_f);
        dll_measure_gun_pair_ticks(ge, p2, 1, 3, "uzi",      "Pipe", &uzi_d, &uzi_h, &uzi_r, &uzi_f);
        dll_measure_gun_pair_ticks(ge, p1, 0, 3, "m4a1",     "Pipe", &m4_d,  &m4_h,  &m4_r,  &m4_f);
        dll_measure_gun_pair_ticks(ge, p2, 1, 3, "dragunov", "Pipe", &dr_d,  &dr_h,  &dr_r,  &dr_f);
        dll_measure_gun_pair_ticks(ge, p2, 1, 3, "awsm",     "Pipe", &awp_d, &awp_h, &awp_r, &awp_f);
        dll_measure_gun_pair_ticks(ge, p1, 0, 3, "msg90",    "Pipe", &msg_d, &msg_h, &msg_r, &msg_f);
        dll_measure_throwable_ticks(ge, p1, 0, 3, "grenade", "Pipe", &gr_d,  &gr_h,  &gr_a,  &gr_rel);
        dll_measure_throwable_ticks(ge, p2, 1, 3, "molotov", "Pipe", &mo_d,  &mo_h,  &mo_a,  &mo_rel);

        assert(mp5_d == 6  && uzi_d == 6  && mp5_h == 3 && uzi_h == 3 && mp5_r == 18 && uzi_r == 18 && mp5_f == 1  && uzi_f == 1);
        assert(m4_d  == 4  && dr_d  == 4  && m4_h  == 3 && dr_h  == 3 && m4_r  == 10 && dr_r  == 10 && m4_f  == 1  && dr_f  == 1);
        assert(awp_d == 4  && msg_d == 4  && awp_h == 2 && msg_h == 2 && awp_r == 27 && msg_r == 27 && awp_f == 18 && msg_f == 18);
        assert(gr_d  == 4  && mo_d  == 4  && gr_h  == 3 && mo_h  == 3 && gr_a  == 7  && mo_a  == 7  && gr_rel == 15 && mo_rel == 15);

        printf("  [%s] 27 Paired Weapon Tick Parity (10Hz): SMG(%d/%d/%d/%d==%d/%d/%d/%d) AR(%d/%d/%d/%d==%d/%d/%d/%d) SNP(%d/%d/%d/%d==%d/%d/%d/%d) THROW(%d/%d/%d/%d==%d/%d/%d/%d): OK!\n",
            label,
            mp5_d, mp5_h, mp5_r, mp5_f, uzi_d, uzi_h, uzi_r, uzi_f,
            m4_d, m4_h, m4_r, m4_f, dr_d, dr_h, dr_r, dr_f,
            awp_d, awp_h, awp_r, awp_f, msg_d, msg_h, msg_r, msg_f,
            gr_d, gr_h, gr_a, gr_rel, mo_d, mo_h, mo_a, mo_rel);
    }

    /* ===== TEST 28: CheckEndMatch() Active Bomb + All Dead = Mafia Win + Team-Colored HUD Visible to Spectators ===== */
    {
        usercmd_t cmds[4];

        /* 28A: Plant real bomb, then kill BOTH teams simultaneously -> MUST be Mafia win (dmstr 944, NEVER tie!), visible to spectator! */
        dll_gi_cvar_set("crash_round_hold", "0");
        dll_gi_cvar_set("timelimit", "4");
        dll_gi_cvar_set("map_timelimit", "30");
        dll_boot_match_bomb(ge, &p1, &p2, &spec);
        for (i = 0; i < 15; i++) dll_step_clients_and_frame(ge, 3, NULL);

        /* Move Mafia bomber into trigger_bomb (100,0,24), crouch & plant 4.0s bomb */
        VectorSet(p2->s.origin, 100.0f, 0.0f, 24.0f);
        dll_gi_linkentity(p2);
        dll_equip_instant(ge, p2, "bomb", 3);
        memset(cmds, 0, sizeof(cmds));
        cmds[1].upmove = -400;
        cmds[1].buttons = BUTTON_ATTACK;
        for (i = 0; i < 55; i++)
        {
            dll_step_clients_and_frame(ge, 3, cmds);
            if (p2->crashType == CRASH_NORMAL) /* Bomb planted! */
                break;
        }
        assert(p2->crashType == CRASH_NORMAL);

        /* Sub-case 28A-1: Kill ONLY Mafia bomber while bomb is active -> round MUST CONTINUE (Crash still alive to defuse)! */
        p2->movetype = MOVETYPE_TOSS;
        p2->deadflag = DEAD_DEAD;
        p2->health = 0;
        p2->client->respawn_time = 0.0f;
        p2->playing_ingame = FALSE;
        for (i = 0; i < 5; i++) dll_step_clients_and_frame(ge, 3, NULL);
        assert(p1->client->showscores != SCORE_ROUNDEND);

        /* Sub-case 28A-2: Now kill last Crash player too (ALL players dead with active bomb!) -> Mafia win (dmstr 944), visible to spec! */
        memset(g_dll_last_layout, 0, sizeof(g_dll_last_layout));
        memset(g_dll_layout_count, 0, sizeof(g_dll_layout_count));
        p1->movetype = MOVETYPE_TOSS;
        p1->deadflag = DEAD_DEAD;
        p1->health = 0;
        p1->client->respawn_time = 0.0f;
        for (i = 0; i < 5; i++) dll_step_clients_and_frame(ge, 3, NULL);
        assert(spec->client->showscores == SCORE_ROUNDEND);
        assert(g_dll_layout_count[2] >= 1);
        assert(strstr(g_dll_last_layout[2], "dmstr 944") != NULL); /* Mafia red! */
        assert(strstr(g_dll_last_layout[2], "Crenshaw Mafia win this round!") != NULL);
        assert(strstr(g_dll_last_layout[2], "tie") == NULL);

        /* 28B: Active bomb + EXACT simultaneous death on same frame -> Mafia win (dmstr 944), NEVER tie! */
        dll_boot_match_bomb(ge, &p1, &p2, &spec);
        for (i = 0; i < 15; i++) dll_step_clients_and_frame(ge, 3, NULL);
        VectorSet(p2->s.origin, 100.0f, 0.0f, 24.0f);
        dll_gi_linkentity(p2);
        dll_equip_instant(ge, p2, "bomb", 3);
        memset(cmds, 0, sizeof(cmds));
        cmds[1].upmove = -400;
        cmds[1].buttons = BUTTON_ATTACK;
        for (i = 0; i < 55 && p2->crashType != CRASH_NORMAL; i++)
            dll_step_clients_and_frame(ge, 3, cmds);
        assert(p2->crashType == CRASH_NORMAL);

        memset(g_dll_last_layout, 0, sizeof(g_dll_last_layout));
        memset(g_dll_layout_count, 0, sizeof(g_dll_layout_count));
        p1->movetype = MOVETYPE_TOSS; p1->deadflag = DEAD_DEAD; p1->health = 0; p1->client->respawn_time = 0.0f;
        p2->movetype = MOVETYPE_TOSS; p2->deadflag = DEAD_DEAD; p2->health = 0; p2->client->respawn_time = 0.0f;
        for (i = 0; i < 5; i++) dll_step_clients_and_frame(ge, 3, NULL);
        assert(spec->client->showscores == SCORE_ROUNDEND);
        assert(strstr(g_dll_last_layout[2], "dmstr 944") != NULL);
        assert(strstr(g_dll_last_layout[2], "Crenshaw Mafia win this round!") != NULL);

        /* 28B-2: Real bomb detonation killing BOTH teams -> TARGET_BOMBED Mafia win (dmstr 944), visible to spec! */
        dll_boot_match_bomb(ge, &p1, &p2, &spec);
        for (i = 0; i < 15; i++) dll_step_clients_and_frame(ge, 3, NULL);
        VectorSet(p1->s.origin, 110.0f, 0.0f, 24.0f); dll_gi_linkentity(p1);
        VectorSet(p2->s.origin, 100.0f, 0.0f, 24.0f); dll_gi_linkentity(p2);
        dll_equip_instant(ge, p2, "bomb", 3);
        memset(cmds, 0, sizeof(cmds));
        cmds[1].upmove = -400;
        cmds[1].buttons = BUTTON_ATTACK;
        for (i = 0; i < 55 && p2->crashType != CRASH_NORMAL; i++)
            dll_step_clients_and_frame(ge, 3, cmds);
        assert(p2->crashType == CRASH_NORMAL);
        memset(g_dll_last_layout, 0, sizeof(g_dll_last_layout));
        for (i = 0; i < 620; i++)
        {
            dll_step_clients_and_frame(ge, 3, NULL);
            if (spec->client->showscores == SCORE_ROUNDEND)
                break;
        }
        assert(spec->client->showscores == SCORE_ROUNDEND);
        assert(strstr(g_dll_last_layout[2], "dmstr 944") != NULL);
        assert(strstr(g_dll_last_layout[2], "Target Bombed!") != NULL);

        /* 28C: No active bomb + last Mafia dies -> Crash Squad win (dmstr 579 blue!), visible to spec! */
        dll_boot_match_bomb(ge, &p1, &p2, &spec);
        for (i = 0; i < 15; i++) dll_step_clients_and_frame(ge, 3, NULL);
        memset(g_dll_last_layout, 0, sizeof(g_dll_last_layout));
        memset(g_dll_layout_count, 0, sizeof(g_dll_layout_count));
        p2->movetype = MOVETYPE_TOSS; p2->deadflag = DEAD_DEAD; p2->health = 0; p2->client->respawn_time = 0.0f;
        for (i = 0; i < 5; i++) dll_step_clients_and_frame(ge, 3, NULL);
        assert(spec->client->showscores == SCORE_ROUNDEND);
        assert(strstr(g_dll_last_layout[2], "dmstr 579") != NULL); /* Crash blue! */
        assert(strstr(g_dll_last_layout[2], "Crash Squad win this round!") != NULL);

        /* 28D: No active bomb + simultaneous both dead -> Tie (dmstr 985 gold!), visible to spec! */
        dll_boot_match_bomb(ge, &p1, &p2, &spec);
        for (i = 0; i < 15; i++) dll_step_clients_and_frame(ge, 3, NULL);
        memset(g_dll_last_layout, 0, sizeof(g_dll_last_layout));
        memset(g_dll_layout_count, 0, sizeof(g_dll_layout_count));
        p1->movetype = MOVETYPE_TOSS; p1->deadflag = DEAD_DEAD; p1->health = 0; p1->client->respawn_time = 0.0f;
        p2->movetype = MOVETYPE_TOSS; p2->deadflag = DEAD_DEAD; p2->health = 0; p2->client->respawn_time = 0.0f;
        for (i = 0; i < 5; i++) dll_step_clients_and_frame(ge, 3, NULL);
        assert(spec->client->showscores == SCORE_ROUNDEND);
        assert(strstr(g_dll_last_layout[2], "dmstr 985") != NULL); /* Neutral tie gold! */
        assert(strstr(g_dll_last_layout[2], "This round is a tie!") != NULL);

        /* 28E: Map-end GameMSGScoreboardMessage (intermission): verify blue (Crash win), red (Mafia win), gold (Tie) */
        {
            int outcome;
            for (outcome = 0; outcome < 3; outcome++)
            {
                /* 0 = Tie (0-0), 1 = Crash win (1-0), 2 = Mafia win (0-1) */
                dll_gi_cvar_set("map_timelimit", "1"); /* 600 frames */
                dll_boot_match_bomb(ge, &p1, &p2, &spec);
                for (i = 0; i < 605; i++) dll_step_clients_and_frame(ge, 3, NULL);
                if (outcome == 0)
                {
                    p1->movetype = MOVETYPE_TOSS; p1->deadflag = DEAD_DEAD; p1->health = 0; p1->client->respawn_time = 0.0f;
                    p2->movetype = MOVETYPE_TOSS; p2->deadflag = DEAD_DEAD; p2->health = 0; p2->client->respawn_time = 0.0f;
                }
                else if (outcome == 1)
                {
                    p2->movetype = MOVETYPE_TOSS; p2->deadflag = DEAD_DEAD; p2->health = 0; p2->client->respawn_time = 0.0f;
                }
                else
                {
                    p1->movetype = MOVETYPE_TOSS; p1->deadflag = DEAD_DEAD; p1->health = 0; p1->client->respawn_time = 0.0f;
                }
                /* Wait for round-end pause (60f) -> CrashRoundRestart -> Map Timelimit hit! */
                memset(g_dll_last_layout, 0, sizeof(g_dll_last_layout));
                for (i = 0; i < 120; i++)
                {
                    dll_step_clients_and_frame(ge, 3, NULL);
                    if (strstr(g_dll_last_layout[2], "this map!") != NULL)
                        break;
                }
                assert(strstr(g_dll_last_layout[2], "this map!") != NULL);
                if (outcome == 0)
                {
                    assert(strstr(g_dll_last_layout[2], "dmstr 985") != NULL);
                    assert(strstr(g_dll_last_layout[2], "TIE on this map!") != NULL);
                }
                else if (outcome == 1)
                {
                    assert(strstr(g_dll_last_layout[2], "dmstr 579") != NULL);
                    assert(strstr(g_dll_last_layout[2], "Crash Squad win this map!") != NULL);
                }
                else
                {
                    assert(strstr(g_dll_last_layout[2], "dmstr 944") != NULL);
                    assert(strstr(g_dll_last_layout[2], "Crenshaw Mafia win this map!") != NULL);
                }
            }
            dll_gi_cvar_set("map_timelimit", "30");
        }
        printf("  [%s] 28 CheckEndMatch() active-bomb+all-dead=Mafia & team-colored HUD (579/944/985) visible to spectators: OK!\n", label);
    }

    /* ===== TEST 29: Crash Kick Knocks Players Off Ladders (Even Kicked Toward Ladder Face!) ===== */
    {
        float lad_vx, lad_vz;
        int lad_pmt;

        dll_gi_cvar_set("crash_round_hold", "0");
        dll_gi_cvar_set("crash_kick", "1");
        dll_boot_match_bomb(ge, &p1, &p2, &spec);
        for (i = 0; i < 15; i++) dll_step_clients_and_frame(ge, 3, NULL);

        /* 29A: Victim on ladder at x=48 with ladder face at x=66 (normal -1,0,0).
         * Kicker at x=0 faces +X (kicking STRAIGHT INTO the ladder wall!) -> MUST knock victim AWAY along -X! */
        g_dll_trace_mode = 2;
        VectorSet(p1->s.origin, 0.0f, 0.0f, 24.0f);
        VectorClear(p1->client->v_angle);
        VectorClear(p1->velocity);
        dll_gi_linkentity(p1);
        VectorSet(p2->s.origin, 48.0f, 0.0f, 24.0f);
        VectorClear(p2->velocity);
        memset(p2->client->pers.inventory, 0, sizeof(p2->client->pers.inventory));
        p2->health = 100;
        p2->groundentity = ge->edicts;
        p2->client->ps.pmove.pm_flags = PMF_ON_GROUND;
        p2->client->ps.pmove.pm_time = 0;
        dll_gi_linkentity(p2);
        p1->client->kpx_kick_next_time = 0.0f;

        dll_exec_cmd(ge, p1, "doorkick");

        assert(p2->health == 100); /* Crash kick is zero-damage (safe on teammates too) */
        assert(p2->groundentity == NULL);
        assert((p2->client->ps.pmove.pm_flags & PMF_ON_GROUND) == 0);
        assert(p2->velocity[0] <= -280.0f); /* Kicked AWAY from ladder wall (-X), NOT pinned into +X! */
        assert(p2->velocity[2] >= 120.0f);  /* Upward pop off rungs */
        assert((p2->client->ps.pmove.pm_flags & PMF_TIME_LAND) != 0);
        assert(p2->client->ps.pmove.pm_time >= 40); /* Suppresses immediate ladder re-grab (~320ms) */
        lad_vx = p2->velocity[0];
        lad_vz = p2->velocity[2];
        lad_pmt = (int)p2->client->ps.pmove.pm_time;

        /* 29B: Normal ground kick (no ladder): pushes forward (+X), pm_time stays 0 */
        g_dll_trace_mode = 0;
        VectorSet(p2->s.origin, 48.0f, 0.0f, 24.0f);
        VectorClear(p2->velocity);
        memset(p2->client->pers.inventory, 0, sizeof(p2->client->pers.inventory));
        p2->health = 100;
        p2->groundentity = ge->edicts;
        p2->client->ps.pmove.pm_flags = PMF_ON_GROUND;
        p2->client->ps.pmove.pm_time = 0;
        dll_gi_linkentity(p2);
        p1->client->kpx_kick_next_time = 0.0f;

        dll_exec_cmd(ge, p1, "doorkick");

        assert(p2->health == 100);
        assert(p2->velocity[0] >= 250.0f); /* Forward knockback along +X */
        assert(p2->client->ps.pmove.pm_time == 0); /* No ladder re-grab timer needed */
        printf("  [%s] 29 Crash kick ladder knock-off (inward kick -> outward vx=%.0f, vz=%.0f, pm_time=%d) + ground kick (vx=%.0f, pm_time=0): OK!\n",
            label, lad_vx, lad_vz, lad_pmt, p2->velocity[0]);
    }

    /* ===== TEST 30: Quiet + Inward Bidirectional Swing-Through Doors & Early/Late Release Sounds ===== */
    {
        static const char *door_ents =
            "{\n\"classname\" \"worldspawn\"\n\"message\" \"Door Test\"\n}\n"
            "{\n\"classname\" \"info_player_deathmatch\"\n\"origin\" \"0 0 24\"\n}\n"
            "{\n\"classname\" \"info_crash_start\"\n\"origin\" \"-80 0 24\"\n}\n"
            "{\n\"classname\" \"info_gang_start\"\n\"origin\" \"400 0 24\"\n}\n"
            "{\n\"classname\" \"trigger_bomb\"\n\"model\" \"*1\"\n\"origin\" \"350 0 24\"\n}\n"
            "{\n\"classname\" \"func_door_rotating\"\n\"model\" \"*2\"\n\"origin\" \"0 -32 0\"\n\"speed\" \"100\"\n\"distance\" \"90\"\n\"wait\" \"-1\"\n}\n"
            "{\n\"classname\" \"func_door_rotating\"\n\"model\" \"*3\"\n\"origin\" \"200 -32 0\"\n\"speed\" \"100\"\n\"distance\" \"90\"\n\"wait\" \"-1\"\n\"team\" \"dbl\"\n}\n"
            "{\n\"classname\" \"func_door_rotating\"\n\"model\" \"*4\"\n\"origin\" \"200 32 0\"\n\"speed\" \"100\"\n\"distance\" \"90\"\n\"wait\" \"-1\"\n\"team\" \"dbl\"\n}\n";
        edict_t *door = NULL, *dbl_l = NULL, *dbl_r = NULL;
        edict_t *dp1, *dp2;
        usercmd_t cmds[2];
        int k, found_close_ofs = 0, found_close_end = 0, found_open_ofs = 0, found_open_end = 0;

        dll_gi_cvar_set("sv_stealth_doors", "1");
        dll_gi_cvar_set("sv_pull_doors", "1");
        dll_gi_cvar_set("crash_round_hold", "0");
        dll_gi_cvar_set("timelimit", "10");
        dll_gi_cvar_set("map_timelimit", "30");
        ge->SpawnEntities("bom_doortest", (char *)door_ents, "");
        for (i = 0; i < 4; i++) ge->RunFrame();

        for (i = 1; i < ge->num_edicts; i++)
        {
            edict_t *e = dll_ent(ge, i);
            if (!e->inuse || !e->classname || strcmp(e->classname, "func_door_rotating") != 0)
                continue;
            if (!e->team)
                door = e;
            else if (e->s.origin[1] < 0.0f)
                dbl_l = e;
            else
                dbl_r = e;
        }
        assert(door != NULL && dbl_l != NULL && dbl_r != NULL);
        /* Give single door realistic hinge geometry: hinge at (0,-32,0), leaf extends along +Y [0..64], thin along X [-4..4] */
        VectorSet(door->mins, -4.0f, 0.0f, 0.0f);
        VectorSet(door->maxs,  4.0f, 64.0f, 96.0f);
        door->moveinfo.sound_start  = 101;
        door->moveinfo.sound_middle = 102;
        door->moveinfo.sound_end    = 103;
        door->moveinfo.sound_start2  = 201;
        door->moveinfo.sound_middle2 = 202;
        door->moveinfo.sound_end2    = 203;
        door->activate_flags |= ACTIVATE_GENERAL;
        dll_gi_linkentity(door);

        /* Give teamed double doors mirrored leaf geometry: left extends +Y [0..32], right extends -Y [-32..0] */
        VectorSet(dbl_l->mins, -4.0f, 0.0f, 0.0f);
        VectorSet(dbl_l->maxs,  4.0f, 32.0f, 96.0f);
        VectorSet(dbl_r->mins, -4.0f, -32.0f, 0.0f);
        VectorSet(dbl_r->maxs,  4.0f, 0.0f, 96.0f);
        dbl_l->activate_flags |= ACTIVATE_GENERAL;
        dbl_r->activate_flags |= ACTIVATE_GENERAL;
        dll_gi_linkentity(dbl_l);
        dll_gi_linkentity(dbl_r);

        dp1 = dll_ent(ge, 1);
        dp2 = dll_ent(ge, 2);
        dll_connect_client(ge, 0, "DoorTester", "\\kpx\\1");
        dll_connect_client(ge, 1, "Opponent", "");
        dll_exec_cmd(ge, dp1, "join crash");
        dll_exec_cmd(ge, dp2, "join crenshaw");
        for (i = 0; i < 300; i++)
        {
            dll_step_clients_and_frame(ge, 2, NULL);
            if (dp1->playing_ingame == TRUE && dp2->playing_ingame == TRUE &&
                dp2->crashType == CRASH_BOMBHOLDER &&
                dp1->client->pers.weapon && dp2->client->pers.weapon &&
                dp1->client->showscores == NO_SCOREBOARD)
                break;
        }
        assert(dp1->playing_ingame == TRUE && dp2->crashType == CRASH_BOMBHOLDER);
        for (i = 0; i < 15; i++) dll_step_clients_and_frame(ge, 2, NULL);

        /* Place dp1 on -X side of door looking straight along +X (yaw=0) so away = +X swing (-90 deg yaw), toward = -X swing (+90 deg yaw) */
        dp1->client->pers.kpx_client = true;
        VectorSet(dp1->s.origin, -36.0f, 0.0f, 24.0f);
        VectorSet(dp1->client->v_angle, 0.0f, 0.0f, 0.0f);
        VectorSet(dp1->client->ps.viewangles, 0.0f, 0.0f, 0.0f);
        dll_gi_linkentity(dp1);

        /* 30A: Hold Activate outward -> wait -> walk backward -> swings past 0 deg continuously into inward open (silent!) */
        g_dll_sound_log_count = 0;
        g_dll_stuff_log_count = 0;
        memset(cmds, 0, sizeof(cmds));
        cmds[0].buttons = BUTTON_ACTIVATE;
        cmds[0].forwardmove = 0;
        dll_step_clients_and_frame(ge, 2, cmds);
        dll_exec_cmd(ge, dp1, "+activate");
        /* Hold motionless for 10 ticks (~1.0s) so door swings partway away */
        for (i = 0; i < 10; i++)
        {
            VectorSet(dp1->s.origin, -36.0f, 0.0f, 24.0f);
            dll_gi_linkentity(dp1);
            dll_step_clients_and_frame(ge, 2, cmds);
        }
        {
            float away_yaw = door->s.angles[1];
            assert(fabsf(away_yaw) >= 15.0f && fabsf(away_yaw) <= 45.0f);
            assert(door->moveinfo.state == STATE_UP);

            /* Now walk backward while still holding Activate -> must reverse to closing, cross 0, and open to opposite side! */
            cmds[0].forwardmove = -200;
            dll_step_clients_and_frame(ge, 2, cmds);
            assert(door->moveinfo.state == STATE_DOWN);

            /* Keep holding Activate while swinging through closed all the way to full inward open */
            for (i = 0; i < 60; i++)
            {
                VectorSet(dp1->s.origin, -36.0f, 0.0f, 24.0f);
                dll_gi_linkentity(dp1);
                dll_step_clients_and_frame(ge, 2, cmds);
                if (door->moveinfo.state == STATE_TOP)
                    break;
            }
            assert(door->moveinfo.state == STATE_TOP);
            assert(fabsf(door->s.angles[1]) >= 89.0f && door->s.angles[1] * away_yaw < 0.0f); /* Opposite sign & full ~90 deg open! */
            assert((door->activate_flags & ACTIVATE_PULLED_THIS_SWING) != 0);
            assert(g_dll_sound_log_count == 0);
            for (k = 0; k < g_dll_stuff_log_count; k++)
                assert(strstr(g_dll_stuff_log[k], "sndofs") == NULL);
        }

        /* 30B: Now reset to closed -> pull inward -> wait -> walk forward -> swings past 0 deg into outward open! */
        VectorClear(door->s.angles);
        VectorClear(door->avelocity);
        door->moveinfo.state = STATE_BOTTOM;
        door->think = NULL;
        door->nextthink = 0;
        door->activate_flags &= ~(ACTIVATE_PULL_OPEN | ACTIVATE_PULLED_THIS_SWING | ACTIVATE_STEALTH_OPEN);
        dll_gi_linkentity(door);

        g_dll_sound_log_count = 0;
        g_dll_stuff_log_count = 0;
        cmds[0].buttons = BUTTON_ACTIVATE;
        cmds[0].forwardmove = -200;
        dll_step_clients_and_frame(ge, 2, cmds);
        dll_exec_cmd(ge, dp1, "+activate");
        for (i = 0; i < 10; i++)
        {
            VectorSet(dp1->s.origin, -36.0f, 0.0f, 24.0f);
            dll_gi_linkentity(dp1);
            dll_step_clients_and_frame(ge, 2, cmds);
        }
        {
            float inward_yaw = door->s.angles[1];
            assert(fabsf(inward_yaw) >= 15.0f && fabsf(inward_yaw) <= 45.0f);
            assert((door->activate_flags & ACTIVATE_PULLED_THIS_SWING) != 0);

            /* Walk forward while still holding Activate -> must close, cross 0, and open outward! */
            cmds[0].forwardmove = 200;
            dll_step_clients_and_frame(ge, 2, cmds);
            assert(door->moveinfo.state == STATE_DOWN);

            for (i = 0; i < 60; i++)
            {
                VectorSet(dp1->s.origin, -36.0f, 0.0f, 24.0f);
                dll_gi_linkentity(dp1);
                dll_step_clients_and_frame(ge, 2, cmds);
                if (door->moveinfo.state == STATE_TOP)
                    break;
            }
            assert(door->moveinfo.state == STATE_TOP);
            assert(fabsf(door->s.angles[1]) >= 89.0f && door->s.angles[1] * inward_yaw < 0.0f);
            assert((door->activate_flags & ACTIVATE_PULLED_THIS_SWING) == 0);
            assert(g_dll_sound_log_count == 0);
        }

        /* 30C: Outward -> wait -> walk backward -> LET GO BEFORE CLOSING -> closes to 0 deg + plays close SFX + close sound! */
        VectorClear(door->s.angles);
        VectorClear(door->avelocity);
        door->moveinfo.state = STATE_BOTTOM;
        door->think = NULL;
        door->nextthink = 0;
        door->activate_flags &= ~(ACTIVATE_PULL_OPEN | ACTIVATE_PULLED_THIS_SWING | ACTIVATE_STEALTH_OPEN);
        dll_gi_linkentity(door);

        g_dll_sound_log_count = 0;
        g_dll_stuff_log_count = 0;
        cmds[0].buttons = BUTTON_ACTIVATE;
        cmds[0].forwardmove = 0;
        dll_step_clients_and_frame(ge, 2, cmds);
        dll_exec_cmd(ge, dp1, "+activate");
        for (i = 0; i < 12; i++)
        {
            VectorSet(dp1->s.origin, -36.0f, 0.0f, 24.0f);
            dll_gi_linkentity(dp1);
            dll_step_clients_and_frame(ge, 2, cmds);
        }
        /* Reverse backward for 4 ticks so door is halfway back (~15 deg, still NOT closed!) */
        cmds[0].forwardmove = -200;
        for (i = 0; i < 4; i++)
        {
            VectorSet(dp1->s.origin, -36.0f, 0.0f, 24.0f);
            dll_gi_linkentity(dp1);
            dll_step_clients_and_frame(ge, 2, cmds);
        }
        assert(door->moveinfo.state == STATE_DOWN);
        assert(fabsf(door->s.angles[1]) > 5.0f);

        /* Release Activate BEFORE passing 0 deg! */
        cmds[0].buttons = 0;
        cmds[0].forwardmove = 0;
        dll_exec_cmd(ge, dp1, "-activate");
        dll_step_clients_and_frame(ge, 2, cmds);
        assert(door->s.sound == 202); /* sound_middle2 active during remaining close! */
        for (i = 0; i < 20; i++)
        {
            dll_step_clients_and_frame(ge, 2, cmds);
            if (door->moveinfo.state == STATE_BOTTOM)
                break;
        }
        assert(door->moveinfo.state == STATE_BOTTOM);
        assert(fabsf(door->s.angles[1]) < 0.5f);
        for (k = 0; k < g_dll_stuff_log_count; k++)
            if (strstr(g_dll_stuff_log[k], "sndofs") && strstr(g_dll_stuff_log[k], " 201 "))
                found_close_ofs = 1;
        for (k = 0; k < g_dll_sound_log_count; k++)
            if (g_dll_sound_log[k] == 203)
                found_close_end = 1;
        assert(found_close_ofs == 1); /* Remaining closing door SFX played! */
        assert(found_close_end == 1); /* Close-end sound played! */

        /* 30D: Outward -> wait -> walk backward -> PASS 0 deg -> LET GO AFTER -> opens inward + plays open SFX + open-end sound! */
        g_dll_sound_log_count = 0;
        g_dll_stuff_log_count = 0;
        cmds[0].buttons = BUTTON_ACTIVATE;
        cmds[0].forwardmove = 0;
        dll_step_clients_and_frame(ge, 2, cmds);
        dll_exec_cmd(ge, dp1, "+activate");
        for (i = 0; i < 8; i++)
        {
            VectorSet(dp1->s.origin, -36.0f, 0.0f, 24.0f);
            dll_gi_linkentity(dp1);
            dll_step_clients_and_frame(ge, 2, cmds);
        }
        {
            float init_yaw = door->s.angles[1];
            cmds[0].forwardmove = -200;
            /* Hold until it crosses 0 deg and opens ~15 deg into the opposite side */
            for (i = 0; i < 25; i++)
            {
                VectorSet(dp1->s.origin, -36.0f, 0.0f, 24.0f);
                dll_gi_linkentity(dp1);
                dll_step_clients_and_frame(ge, 2, cmds);
                if (door->moveinfo.state == STATE_UP && door->s.angles[1] * init_yaw < -150.0f)
                    break;
            }
            assert(door->moveinfo.state == STATE_UP);
            assert(door->s.angles[1] * init_yaw < -150.0f);

            /* Release Activate AFTER passing 0 deg! */
            cmds[0].buttons = 0;
            cmds[0].forwardmove = 0;
            dll_exec_cmd(ge, dp1, "-activate");
            dll_step_clients_and_frame(ge, 2, cmds);
            assert(door->s.sound == 102); /* sound_middle active during remaining open! */
            for (i = 0; i < 25; i++)
            {
                dll_step_clients_and_frame(ge, 2, cmds);
                if (door->moveinfo.state == STATE_TOP)
                    break;
            }
            assert(door->moveinfo.state == STATE_TOP);
            assert(door->s.angles[1] * init_yaw < -1500.0f);
            for (k = 0; k < g_dll_stuff_log_count; k++)
                if (strstr(g_dll_stuff_log[k], "sndofs") && strstr(g_dll_stuff_log[k], " 101 "))
                    found_open_ofs = 1;
            for (k = 0; k < g_dll_sound_log_count; k++)
                if (g_dll_sound_log[k] == 103)
                    found_open_end = 1;
            assert(found_open_ofs == 1); /* Remaining opening door SFX played! */
            assert(found_open_end == 1); /* Fully-open sound played! */
        }

        /* 30E: Teamed double doors swing through 0 deg together in lockstep! */
        VectorSet(dp1->s.origin, 164.0f, 0.0f, 24.0f);
        VectorSet(dp1->client->v_angle, 0.0f, 0.0f, 0.0f);
        VectorSet(dp1->client->ps.viewangles, 0.0f, 0.0f, 0.0f);
        dll_gi_linkentity(dp1);
        cmds[0].buttons = BUTTON_ACTIVATE;
        cmds[0].forwardmove = 0;
        dll_step_clients_and_frame(ge, 2, cmds);
        dll_exec_cmd(ge, dp1, "+activate");
        for (i = 0; i < 10; i++)
        {
            VectorSet(dp1->s.origin, 164.0f, 0.0f, 24.0f);
            dll_gi_linkentity(dp1);
            dll_step_clients_and_frame(ge, 2, cmds);
        }
        {
            float ly0 = dbl_l->s.angles[1];
            float ry0 = dbl_r->s.angles[1];
            assert(fabsf(ly0) >= 15.0f && fabsf(ry0) >= 15.0f);
            assert(ly0 * ry0 < 0.0f); /* Leaves swing symmetrically outward! */
            cmds[0].forwardmove = -200;
            for (i = 0; i < 65; i++)
            {
                VectorSet(dp1->s.origin, 164.0f, 0.0f, 24.0f);
                dll_gi_linkentity(dp1);
                dll_step_clients_and_frame(ge, 2, cmds);
                if (dbl_l->moveinfo.state == STATE_TOP && dbl_r->moveinfo.state == STATE_TOP)
                    break;
            }
            assert(dbl_l->moveinfo.state == STATE_TOP && dbl_r->moveinfo.state == STATE_TOP);
            assert(dbl_l->s.angles[1] * ly0 < -1500.0f);
            assert(dbl_r->s.angles[1] * ry0 < -1500.0f);
        }

        printf("  [%s] 30 Quiet+inward swing-through (fwd/back, early-release close SFX+end, late-release open SFX+end, double doors): OK!\n", label);

        /* ===== TEST 31: Extended Ground Kick Stride Window + Airborne Jump-Kick Hold & Pre-Landing Retraction ===== */
        {
            int bash_sound_idx, bash_hits, found_air_hold = 0, found_ckickend = 0;

            /* Reset single door to closed at x=0 */
            VectorClear(door->s.angles);
            VectorClear(door->avelocity);
            door->moveinfo.state = STATE_BOTTOM;
            door->think = NULL;
            door->nextthink = 0;
            door->activate_flags &= ~(ACTIVATE_PULL_OPEN | ACTIVATE_PULLED_THIS_SWING | ACTIVATE_STEALTH_OPEN);
            dll_gi_linkentity(door);

            /* 31A: Running ground kick started 95u away (whiffs on t=0) connects on stride tick t=0.1..0.2s and bashes door ONCE! */
            g_dll_sound_log_count = 0;
            g_dll_stuff_log_count = 0;
            VectorSet(dp1->s.origin, -95.0f, 32.0f, 24.0f);
            VectorSet(dp1->velocity, 300.0f, 0.0f, 0.0f);
            VectorSet(dp1->client->v_angle, 0.0f, 0.0f, 0.0f);
            dp1->groundentity = ge->edicts;
            dp1->client->kpx_kick_next_time = 0.0f;
            dll_gi_linkentity(dp1);
            VectorSet(dp2->s.origin, 400.0f, 0.0f, 24.0f);
            dll_gi_linkentity(dp2);

            dll_exec_cmd(ge, dp1, "+kick");
            assert(door->moveinfo.state == STATE_BOTTOM); /* Too far at t=0 */
            assert(dp1->client->kpx_kick_active == true);
            assert(dp1->client->kpx_kick_airborne == false);

            /* Stride forward into door range on tick 1 (-48u) -> active kick window opens door at 3x speed! */
            VectorSet(dp1->s.origin, -48.0f, 32.0f, 24.0f);
            VectorSet(dp1->velocity, 300.0f, 0.0f, 0.0f);
            dll_gi_linkentity(dp1);
            dll_step_clients_and_frame(ge, 2, NULL);
            assert(door->moveinfo.state == STATE_UP);
            assert(fabsf(door->avelocity[1]) >= 250.0f); /* 3x sprint kick speed */

            /* Step 2 more ticks right next to door -> must NOT play duplicate bash sound! */
            bash_sound_idx = dll_gi_soundindex("world/boardbreak.wav");
            for (i = 0; i < 2; i++)
            {
                VectorSet(dp1->s.origin, -48.0f, 32.0f, 24.0f);
                dll_gi_linkentity(dp1);
                dll_step_clients_and_frame(ge, 2, NULL);
            }
            bash_hits = 0;
            for (k = 0; k < g_dll_sound_log_count; k++)
                if (g_dll_sound_log[k] == bash_sound_idx)
                    bash_hits++;
            assert(bash_hits == 1);

            /* After 0.3s total, ground kick active window has expired cleanly */
            dll_step_clients_and_frame(ge, 2, NULL);
            assert(dp1->client->kpx_kick_active == false);

            /* 31B: Airborne jump-kick holds extended across full jump arc, kicks enemy mid-flight, retracts just before landing! */
            g_dll_sound_log_count = 0;
            g_dll_stuff_log_count = 0;
            VectorSet(dp1->s.origin, -200.0f, 200.0f, 96.0f);
            VectorSet(dp1->velocity, 260.0f, 0.0f, 200.0f);
            VectorSet(dp1->client->v_angle, 0.0f, 0.0f, 0.0f);
            dp1->groundentity = NULL;
            dp1->client->kpx_kick_next_time = 0.0f;
            dll_gi_linkentity(dp1);

            dll_exec_cmd(ge, dp1, "+kick");
            assert(dp1->client->kpx_kick_active == true);
            assert(dp1->client->kpx_kick_airborne == true);
            for (k = 0; k < g_dll_stuff_log_count; k++)
                if (strstr(g_dll_stuff_log[k], "ckick ") && strstr(g_dll_stuff_log[k], " 1\n"))
                    found_air_hold = 1;
            assert(found_air_hold == 1); /* Sent airborne hold flag! */

            /* Stay high in air for 4 frames (0.4s > ground 0.26s window!) -> kick MUST remain active and NOT send ckickend! */
            for (i = 0; i < 4; i++)
            {
                VectorSet(dp1->s.origin, -200.0f, 200.0f, 110.0f - (float)(i * 4));
                VectorSet(dp1->velocity, 260.0f, 0.0f, 120.0f - (float)(i * 80));
                dp1->groundentity = NULL;
                dll_gi_linkentity(dp1);
                dll_step_clients_and_frame(ge, 2, NULL);
                assert(dp1->client->kpx_kick_active == true);
                assert(dp1->client->kpx_kick_airborne == true);
            }

            /* At t=0.4s mid-air, fly into range of dp2 -> kick force STILL applies ONCE with full airborne sprint momentum! */
            VectorSet(dp2->s.origin, -152.0f, 200.0f, 98.0f);
            VectorClear(dp2->velocity);
            dp2->health = 100;
            dll_gi_linkentity(dp2);
            VectorSet(dp1->s.origin, -200.0f, 200.0f, 98.0f);
            VectorSet(dp1->velocity, 260.0f, 0.0f, -80.0f);
            dp1->groundentity = NULL;
            dll_gi_linkentity(dp1);
            dll_step_clients_and_frame(ge, 2, NULL);
            assert(dp2->velocity[0] >= 500.0f); /* Flying sprint kick force applied! */
            assert(dp2->health == 100);
            {
                float vx_after_first = dp2->velocity[0];
                /* Next tick while still airborne near dp2 -> MUST NOT double-hit dp2! */
                VectorSet(dp1->s.origin, -200.0f, 200.0f, 90.0f);
                VectorSet(dp1->velocity, 260.0f, 0.0f, -120.0f);
                dp1->groundentity = NULL;
                dll_gi_linkentity(dp1);
                dll_step_clients_and_frame(ge, 2, NULL);
                assert(fabsf(dp2->velocity[0] - vx_after_first) < 1.0f);
            }

            /* Now fall to ~16u above floor (origin.z=40, mins.z=-24 -> feet at z=16) at vz=-200 -> ~80ms before landing! */
            VectorSet(dp1->s.origin, -200.0f, 200.0f, 40.0f);
            VectorSet(dp1->velocity, 260.0f, 0.0f, -200.0f);
            dp1->groundentity = NULL;
            dll_gi_linkentity(dp1);
            dll_step_clients_and_frame(ge, 2, NULL);
            assert(dp1->client->kpx_kick_active == false);
            assert(dp1->client->kpx_kick_airborne == false);
            for (k = 0; k < g_dll_stuff_log_count; k++)
                if (strstr(g_dll_stuff_log[k], "ckickend "))
                    found_ckickend = 1;
            assert(found_ckickend == 1); /* Sent pre-landing ckickend! */

            printf("  [%s] 31 Extended ground kick stride window (door bash once) + airborne jump-kick hold & pre-landing retract: OK!\n", label);
        }
    }

    /* ===== TEST 34 (JoyBots Live DLL): Real vip_felicity_ext_b6.bsp func_explosive Barriers (Round 1 + Round 2 Negative-Health Respawn!) ===== */
    if (is_joybots_dll)
    {
        static const char *felicity_ents =
            "{\n\"classname\" \"worldspawn\"\n\"message\" \"vip_felicity_unit\"\n}\n"
            "{\n\"classname\" \"info_player_deathmatch\"\n\"origin\" \"-675 600 24\"\n}\n"
            "{\n\"classname\" \"info_crash_start\"\n\"origin\" \"-675 600 24\"\n\"angle\" \"90\"\n}\n"
            "{\n\"classname\" \"info_gang_start\"\n\"origin\" \"-980 1450 624\"\n\"angle\" \"270\"\n}\n"
            "{\n\"classname\" \"trigger_vip\"\n\"model\" \"*1\"\n\"origin\" \"-675 400 24\"\n}\n"
            /* Real vip_felicity_ext_b6.bsp ent#8 horizontal floor grill (health=1, dmg=0, spawnflags=8) */
            "{\n\"classname\" \"func_explosive\"\n\"model\" \"*2\"\n\"health\" \"1\"\n\"spawnflags\" \"8\"\n}\n"
            /* Real vip_felicity_ext_b6.bsp ent#702 vertical duct grate (health=10, dmg=0) */
            "{\n\"classname\" \"func_explosive\"\n\"model\" \"*3\"\n\"health\" \"10\"\n}\n";
        edict_t *cp1 = NULL, *mbot = NULL, *ent8 = NULL, *ent702 = NULL;
        int round_pass, ticks;

        g_dll_trace_mode = 3;
        dll_gi_cvar_set("jb_enable", "1");
        dll_gi_cvar_set("jb_autofill", "0");
        dll_gi_cvar_set("jb_save_knowledge", "0");
        dll_gi_cvar_set("jb_explore_pacifist", "0");
        dll_gi_cvar_set("crash_round_hold", "0");
        dll_gi_cvar_set("timelimit", "10");
        dll_gi_cvar_set("map_timelimit", "30");

        ge->SpawnEntities("vip_felicity_unit", (char *)felicity_ents, "");
        for (i = 0; i < 4; i++) ge->RunFrame();

        for (i = 1; i < ge->num_edicts; i++)
        {
            edict_t *e = dll_ent(ge, i);
            if (!e->inuse || !e->classname || strcmp(e->classname, "func_explosive") != 0)
                continue;
            if (e->model && strcmp(e->model, "*2") == 0) ent8 = e;
            else if (e->model && strcmp(e->model, "*3") == 0) ent702 = e;
        }
        assert(ent8 != NULL && ent702 != NULL);
        assert(ent8->solid == SOLID_BSP && ent8->health == 1 && ent8->takedamage == DAMAGE_YES);
        assert(ent702->solid == SOLID_BSP && ent702->health == 10 && ent702->takedamage == DAMAGE_YES);

        /* Connect 1 Crash human (slot 0) and spawn 1 live Mafia JoyBot via ServerCommand! */
        cp1 = dll_ent(ge, 1);
        dll_connect_client(ge, 0, "CrashVipHost", "");
        dll_exec_cmd(ge, cp1, "join crash");
        dll_exec_svcmd(ge, "sv jb_add generic 2 1.2");

        /* Find the live Mafia JoyBot slot */
        for (i = 2; i <= 8; i++)
        {
            edict_t *e = dll_ent(ge, i);
            if (e->inuse && e->client && e->jb_is_bot) { mbot = e; break; }
        }
        assert(mbot != NULL);

        for (round_pass = 1; round_pass <= 2; round_pass++)
        {
            float max_pitch_seen = 0.0f;

            /* Wait until MATCH round is active and Mafia JoyBot is spawned with a ready firearm! */
            for (ticks = 0; ticks < 400; ticks++)
            {
                dll_step_clients_and_frame(ge, 1, NULL);
                if (cp1->playing_ingame == TRUE && mbot->playing_ingame == TRUE &&
                    mbot->deadflag == DEAD_NO && mbot->client->pers.weapon &&
                    mbot->client->weaponstate == WEAPON_READY &&
                    cp1->client->showscores == NO_SCOREBOARD)
                    break;
            }
            assert(cp1->playing_ingame == TRUE && mbot->playing_ingame == TRUE);
            assert(mbot->client->pers.weapon != NULL);

            if (round_pass == 2)
            {
                /* CRITICAL REAL-ENGINE CHECK: Crash 0.6d's respawn_breakables() -> SP_func_explosive()
                 * MUST have restored solid=SOLID_BSP & takedamage=DAMAGE_YES while leaving NEGATIVE overkill health! */
                assert(ent8->solid == SOLID_BSP && ent8->takedamage == DAMAGE_YES && ent8->health < 0);
                assert(ent702->solid == SOLID_BSP && ent702->takedamage == DAMAGE_YES && ent702->health < 0);
            }

            /* Step past round-hold (10 frames with crash_round_hold=0) */
            for (ticks = 0; ticks < 16; ticks++)
                dll_step_clients_and_frame(ge, 1, NULL);

            /* Phase A: Mafia JoyBot standing ON horizontal floor grill ent#8 (-780.5, 1106.5, 627.1)
             * MUST detect it underfoot, pitch steeply downward (>55 deg old clamp!), shoot, and shatter it! */
            assert(ent8->solid == SOLID_BSP && ent702->solid == SOLID_BSP);
            VectorSet(mbot->s.origin, -780.5f, 1106.5f, 627.1f);
            VectorClear(mbot->velocity);
            VectorSet(mbot->client->v_angle, 0.0f, 270.0f, 0.0f);
            mbot->groundentity = ent8;
            dll_gi_linkentity(mbot);

            for (ticks = 0; ticks < 70 && ent8->solid != SOLID_NOT; ticks++)
            {
                /* Keep bot centered above grill if it nudges slightly before braking, simulating standing over the shaft */
                if (mbot->s.origin[2] < 626.0f) mbot->s.origin[2] = 627.1f;
                dll_step_clients_and_frame(ge, 1, NULL);
                if (mbot->client->v_angle[PITCH] > max_pitch_seen)
                    max_pitch_seen = mbot->client->v_angle[PITCH];
            }
            assert(ent8->solid == SOLID_NOT);
            assert(ent8->health < 0);
            assert(max_pitch_seen > 55.0f); /* Strictly exceeds old +55 deg breakable pitch clamp! */

            /* Phase B: Mafia JoyBot in front of vertical duct grate ent#702 (-675.5, 1212.0, 624.0)
             * heading South toward Crash/VIP objective -> MUST aim through duct trim, shoot, and shatter ent#702! */
            VectorSet(mbot->s.origin, -675.5f, 1212.0f, 624.0f);
            VectorClear(mbot->velocity);
            VectorSet(mbot->client->v_angle, 0.0f, 270.0f, 0.0f);
            mbot->groundentity = ge->edicts;
            dll_gi_linkentity(mbot);

            for (ticks = 0; ticks < 70 && ent702->solid != SOLID_NOT; ticks++)
            {
                dll_step_clients_and_frame(ge, 1, NULL);
            }
            assert(ent702->solid == SOLID_NOT);
            assert(ent702->health < 0);

            if (round_pass == 1)
            {
                /* End Round 1 naturally so Crash 0.6d triggers CrashRoundRestart -> respawn_breakables() -> SP_func_explosive()! */
                cp1->movetype = MOVETYPE_TOSS;
                cp1->deadflag = DEAD_DEAD;
                cp1->health = 0;
                cp1->client->respawn_time = 0.0f;
                for (ticks = 0; ticks < 150; ticks++)
                {
                    dll_step_clients_and_frame(ge, 1, NULL);
                    if (ent8->solid == SOLID_BSP && ent702->solid == SOLID_BSP)
                        break;
                }
            }
        }

        g_dll_trace_mode = 0;
        dll_gi_cvar_set("jb_enable", "0");
        printf("  [%s] 34 Live JoyBot shatters vip_felicity ent#8 floor grill + ent#702 duct grate in Round 1 AND Round 2 (health<0 respawn!): OK!\n", label);
    }

    ge->Shutdown();
    g_dll_ge = NULL;
    FreeLibrary(hmod);
    remove("build-crash\\crash.cfg");
}

static void init_mock_items(void)
{
    static const struct { const char *name; const char *ammo; } defs[] = {
        { NULL, NULL },
        { "bomb", NULL },
        { "defuse", NULL },
        { "desert", "desertAmmo" },
        { "desertAmmo", NULL },
        { "Crowbar", NULL },
        { "m4a1", "m4a1Ammo" },
        { "m4a1Ammo", NULL },
        { "dragunov", "dragAmmo" },
        { "dragAmmo", NULL },
        { "awsm", "awsmAmmo" },
        { "awsmAmmo", NULL },
        { "mp5", "mp5Ammo" },
        { "mp5Ammo", NULL },
        { "uzi", "uziAmmo" },
        { "uziAmmo", NULL },
        { "Shotgun", "Shells" },
        { "Shells", NULL },
        { "pistol", "Bullets" },
        { "Bullets", NULL },
        { "Pipe", NULL },
        { "grenade", NULL },
        { "molotov", NULL },
        { "msg90", "msg90Ammo" },
        { "msg90Ammo", NULL }
    };
    int i;
    memset(itemlist, 0, sizeof(itemlist));
    for (i = 1; i < (int)(sizeof(defs) / sizeof(defs[0])); i++)
    {
        itemlist[i].pickup_name = (char *)defs[i].name;
        itemlist[i].ammo = (char *)defs[i].ammo;
        itemlist[i].use = Use_Weapon;
    }
}

static edict_t *setup_player(int slot, int team, qboolean is_bot, int ctype, float x, float y, float z)
{
    edict_t *e = &mock_edicts[slot + 1];
    memset(e, 0, sizeof(*e));
    memset(&mock_clients[slot], 0, sizeof(mock_clients[slot]));
    e->inuse = true;
    e->client = &mock_clients[slot];
    e->playing_ingame = TRUE;
    e->radio_power = 1;
    e->health = 100;
    e->viewheight = 22;
    e->solid = SOLID_BBOX;
    VectorSet(e->mins, -16.0f, -16.0f, -24.0f);
    VectorSet(e->maxs, 16.0f, 16.0f, 48.0f);
    e->groundentity = &mock_edicts[0];
    e->jb_is_bot = is_bot;
    e->crashType = ctype;
    e->client->pers.connected = 1;
    e->client->pers.spectator = PLAYING;
    e->client->pers.team = team;
    Com_sprintf(e->client->pers.netname, sizeof(e->client->pers.netname), is_bot ? "+Bot%d" : "Human%d", slot);
    VectorSet(e->s.origin, x, y, z);

    if (is_bot)
    {
        memset(&jb_bots[slot], 0, sizeof(jb_bots[slot]));
        jb_bots[slot].active = true;
        jb_bots[slot].skill_mult = 1.0f;
        jb_bots[slot].profile.skill = 1.10f;
        jb_bots[slot].profile.cr_skill = 1.10f;
        jb_bots[slot].profile.cr_aggression = 0.55f;
        jb_bots[slot].profile.cr_patience = 0.55f;
        jb_bots[slot].profile.cr_plant_drive = 0.80f;
        jb_bots[slot].profile.cr_defuse_drive = 0.80f;
        jb_bots[slot].profile.cr_vip_caution = 0.70f;
        jb_bots[slot].profile.cr_w[JB_CR_W_M4A1] = 0.50f;
        jb_bots[slot].profile.cr_w[JB_CR_W_DRAGUNOV] = 0.50f;
        jb_bots[slot].profile.cr_w[JB_CR_W_UZI] = 0.35f;
        jb_bots[slot].profile.cr_w[JB_CR_W_MP5] = 0.35f;
        jb_bots[slot].profile.move_pace = 1.0f;
        jb_bots[slot].profile.strafe_freq = 0.6f;
        jb_bots[slot].profile.aim_turn_speed = 420.0f;
        jb_bots[slot].strafe_dir = 1.0f;
        jb_bots[slot].cr_target_site = -1;
        jb_bots[slot].flank_partner = -1;
    }
    return e;
}

/* =========================================================================
 * Custom Trace Hooks for Geometry Scenarios
 * ========================================================================= */

/* Scenario A: Low prop blocking standing chest z+18 (z=42) to crouched defuser, while crouched chest z+8 (z=32) is clear! */
static edict_t *g_test_world = &mock_edicts[0];
static edict_t *g_test_ff_blocker = NULL;
static edict_t *g_test_explosive = NULL;
static edict_t *g_test_crusher = NULL;
static int      g_test_low_cover_mode = 0; /* 1 = blocks waist z<=30 only; 2 = blocks waist & crouch z<=40, clears stand z>=44 */
static qboolean g_test_cover_wall_right = false;

static trace_t trace_crusher_and_hill(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *passent, int mask)
{
    trace_t tr;
    (void)mins; (void)maxs; (void)passent; (void)mask;
    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    VectorCopy(end, tr.endpos);

    /* Overhead crusher hit on upward trace when inside crusher XY box */
    if (g_test_crusher && end[2] > start[2] + 40.0f &&
        start[0] >= g_test_crusher->absmin[0] && start[0] <= g_test_crusher->absmax[0] &&
        start[1] >= g_test_crusher->absmin[1] && start[1] <= g_test_crusher->absmax[1])
    {
        tr.fraction = 0.40f;
        tr.ent = g_test_crusher;
        tr.plane.normal[2] = -1.0f;
        tr.endpos[0] = start[0];
        tr.endpos[1] = start[1];
        tr.endpos[2] = start[2] + (end[2] - start[2]) * 0.40f;
        return tr;
    }

    /* Smooth 27-degree hill surface: ground_z(x) = 24 + 0.5 * x for x in [0..200], normal = (-0.447, 0, 0.894) */
    if (!g_test_crusher && end[2] < start[2] - 4.0f)
    {
        float gx = start[0];
        float ground_z = (gx <= 0.0f) ? 24.0f : ((gx >= 200.0f) ? 124.0f : (24.0f + 0.5f * gx));
        if (end[2] <= ground_z && start[2] >= ground_z)
        {
            tr.fraction = (start[2] - ground_z) / (start[2] - end[2]);
            tr.ent = g_test_world;
            tr.plane.normal[0] = -0.4472f;
            tr.plane.normal[1] = 0.0f;
            tr.plane.normal[2] = 0.8944f;
            tr.endpos[0] = start[0];
            tr.endpos[1] = start[1];
            tr.endpos[2] = ground_z;
            return tr;
        }
    }
    return tr;
}

static int g_test_pacifist_geom = 0; /* 1 = low crawl duct ahead (+X), 2 = jumpable 34u crate ahead (+X) */

static trace_t trace_pacifist_duct_and_crate(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *passent, int mask)
{
    trace_t tr;
    float max_z_off = maxs ? maxs[2] : 0.0f;
    (void)mins; (void)passent; (void)mask;
    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    VectorCopy(end, tr.endpos);

    /* Downward floor probes -> flat solid ground at z=0, or crate top at z=34 for x=12..100 in mode 2 */
    if (end[2] < start[2] - 20.0f && fabsf(end[0] - start[0]) < 2.0f && fabsf(end[1] - start[1]) < 2.0f)
    {
        float min_z_off = mins ? mins[2] : 0.0f;
        float top_z = (g_test_pacifist_geom == 2 && start[0] >= 12.0f && start[0] <= 100.0f && fabsf(start[1]) < 48.0f) ? 34.0f : 0.0f;
        float hit_origin_z = top_z - min_z_off;
        if (start[2] >= hit_origin_z && end[2] <= hit_origin_z)
        {
            tr.fraction = (start[2] - hit_origin_z) / (start[2] - end[2]);
            if (tr.fraction < 0.0f) tr.fraction = 0.0f;
            tr.ent = g_test_world;
            tr.plane.normal[2] = 1.0f;
            tr.endpos[0] = start[0];
            tr.endpos[1] = start[1];
            tr.endpos[2] = hit_origin_z;
        }
        return tr;
    }

    if (g_test_pacifist_geom == 1)
    {
        /* Mode 1: Low crouch duct along +X (x=36..140, |y|<40): lintel sits at z=54 (blocks standing maxs[2]>28,
         * clears crouched maxs[2]<=24!), and solid walls flank the corridor so bot crawls through +X duct! */
        if (end[0] > 36.0f && fabsf(end[1]) < 40.0f && (start[2] + max_z_off) > 54.0f)
        {
            float dx = end[0] - start[0];
            tr.fraction = (dx > 1.0f) ? ((36.0f - start[0]) / dx) : 0.0f;
            if (tr.fraction < 0.0f) tr.fraction = 0.0f;
            if (tr.fraction > 1.0f) tr.fraction = 1.0f;
            tr.ent = g_test_world;
            tr.plane.normal[0] = -1.0f;
            tr.endpos[0] = start[0] + dx * tr.fraction;
            tr.endpos[1] = start[1] + (end[1] - start[1]) * tr.fraction;
            tr.endpos[2] = start[2];
            return tr;
        }
        if (fabsf(end[1]) > 38.0f)
        {
            tr.fraction = 0.25f;
            tr.ent = g_test_world;
            tr.plane.normal[1] = (end[1] > 0.0f) ? -1.0f : 1.0f;
            tr.endpos[0] = start[0] + (end[0] - start[0]) * 0.25f;
            tr.endpos[1] = start[1] + (end[1] - start[1]) * 0.25f;
            tr.endpos[2] = start[2];
            return tr;
        }
    }
    else if (g_test_pacifist_geom == 2)
    {
        /* Mode 2: 34u tall jumpable crate at x=12..100, z=0..34 (blocks swept hulls whose bottom z < 34,
         * clears lifted jump hull mins[2]=16 -> bottom z=40!). */
        float min_z_off = mins ? mins[2] : 0.0f;
        if (end[0] > 12.0f && start[0] < 12.0f && fabsf(end[1]) < 48.0f && (start[2] + min_z_off) < 34.0f)
        {
            float dx = end[0] - start[0];
            tr.fraction = (dx > 1.0f) ? ((12.0f - start[0]) / dx) : 0.0f;
            if (tr.fraction < 0.0f) tr.fraction = 0.0f;
            if (tr.fraction > 1.0f) tr.fraction = 1.0f;
            tr.ent = g_test_world;
            tr.plane.normal[0] = -1.0f;
            tr.endpos[0] = start[0] + dx * tr.fraction;
            tr.endpos[1] = start[1] + (end[1] - start[1]) * tr.fraction;
            tr.endpos[2] = start[2];
            return tr;
        }
    }
    return tr;
}

static trace_t trace_crouch_defuser_and_ff(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *passent, int mask)
{
    trace_t tr;
    (void)mins; (void)maxs; (void)passent;
    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    VectorCopy(end, tr.endpos);

    /* Friendly-fire ray check hits g_test_ff_blocker halfway */
    if ((mask & MASK_SHOT) == MASK_SHOT && g_test_ff_blocker)
    {
        tr.fraction = 0.45f;
        tr.ent = g_test_ff_blocker;
        tr.endpos[0] = start[0] + (end[0] - start[0]) * 0.45f;
        tr.endpos[1] = start[1] + (end[1] - start[1]) * 0.45f;
        tr.endpos[2] = start[2] + (end[2] - start[2]) * 0.45f;
        return tr;
    }

    /* Prop blocking high z>=40 (standing chest +18 on z=24 -> 42), while crouched target z<=38 is open! */
    if (end[2] >= 40.0f)
    {
        tr.fraction = 0.50f;
        tr.ent = g_test_world;
        tr.endpos[0] = 0.5f * (start[0] + end[0]);
        tr.endpos[1] = 0.5f * (start[1] + end[1]);
        tr.endpos[2] = 0.5f * (start[2] + end[2]);
    }
    return tr;
}

static trace_t trace_low_cover_scenario(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *passent, int mask)
{
    trace_t tr;
    (void)mins; (void)maxs; (void)passent;
    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    VectorCopy(end, tr.endpos);

    /* Downward floor check -> hit floor cleanly so spot isn't flagged as cliff/water */
    if (end[2] < start[2] - 40.0f)
    {
        tr.fraction = 0.25f;
        tr.ent = g_test_world;
        tr.endpos[0] = start[0];
        tr.endpos[1] = start[1];
        tr.endpos[2] = start[2] - 24.0f;
        return tr;
    }

    /* Side cover pillar at y > 40 blocks enemy LOS from (cand_x, cand_y > 40) to enemy at (300, 0) */
    if (g_test_cover_wall_right && (mask & MASK_OPAQUE) == MASK_OPAQUE && start[1] > 40.0f && end[0] > 150.0f)
    {
        tr.fraction = 0.35f;
        tr.ent = g_test_world;
        return tr;
    }

    /* Low obstacle in front of bot at x=64 (bot at x=0, z=24) */
    if (g_test_low_cover_mode == 1)
    {
        /* Waist ray (z=28) hits low barrier at x=64; crouched eye (z=38) & stand eye (z=46) clear! */
        if (start[2] <= 31.0f && end[0] > 64.0f)
        {
            tr.fraction = 0.45f;
            tr.ent = g_test_world;
            tr.endpos[0] = 64.0f;
            tr.endpos[1] = start[1];
            tr.endpos[2] = start[2];
        }
    }
    else if (g_test_low_cover_mode == 2)
    {
        /* Waist (z=28) AND crouch eye (z=38) hit waist-high barrier; stand eye (z=46) clears! */
        if (start[2] <= 40.0f && end[0] > 64.0f)
        {
            tr.fraction = 0.45f;
            tr.ent = g_test_world;
            tr.endpos[0] = 64.0f;
            tr.endpos[1] = start[1];
            tr.endpos[2] = start[2];
        }
    }
    return tr;
}

static trace_t trace_explosive_grate(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *passent, int mask)
{
    trace_t tr;
    (void)mins; (void)maxs; (void)passent; (void)mask;
    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    VectorCopy(end, tr.endpos);

    if (g_test_explosive && g_test_explosive->inuse && g_test_explosive->solid != SOLID_NOT)
    {
        /* Ray intersects explosive brush box [absmin..absmax] on X/Y/Z */
        float ex = 0.5f * (g_test_explosive->absmin[0] + g_test_explosive->absmax[0]);
        if (start[0] < ex && end[0] >= g_test_explosive->absmin[0])
        {
            float t = (g_test_explosive->absmin[0] - start[0]) / (end[0] - start[0] + 0.0001f);
            float iy = start[1] + (end[1] - start[1]) * t;
            float iz = start[2] + (end[2] - start[2]) * t;
            if (t >= 0.0f && t <= 1.0f &&
                iy >= g_test_explosive->absmin[1] && iy <= g_test_explosive->absmax[1] &&
                iz >= g_test_explosive->absmin[2] && iz <= g_test_explosive->absmax[2])
            {
                tr.fraction = t;
                tr.ent = g_test_explosive;
                tr.endpos[0] = g_test_explosive->absmin[0];
                tr.endpos[1] = iy;
                tr.endpos[2] = iz;
                return tr;
            }
        }
    }
    return tr;
}

static trace_t trace_wall_blocks_los(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *passent, int mask)
{
    trace_t tr;
    (void)start; (void)mins; (void)maxs; (void)end; (void)passent; (void)mask;
    memset(&tr, 0, sizeof(tr));
    tr.fraction = 0.4f;
    tr.ent = g_test_world;
    VectorCopy(start, tr.endpos);
    return tr;
}

/* Faithful Quake2/Kingpin swept-AABB brush intersection helper (with DIST_EPSILON=0.03125f) */
static qboolean test_clip_aabb(const vec3_t start, const vec3_t mins, const vec3_t maxs,
                               const vec3_t end, const float box[6],
                               float *best_t, vec3_t best_norm, qboolean *best_startsolid)
{
    float t_enter = -1e9f, t_exit = 1e9f;
    int hit_axis = -1, a;
    float hit_sign = 0.0f;
    qboolean inside_all = true;
    vec3_t d;
    float dlen;

    d[0] = end[0] - start[0];
    d[1] = end[1] - start[1];
    d[2] = end[2] - start[2];
    dlen = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);

    for (a = 0; a < 3; a++)
    {
        float lo = box[a]     - (maxs ? maxs[a] : 0.0f);
        float hi = box[a + 3] - (mins ? mins[a] : 0.0f);
        if (start[a] <= lo + 1e-4f || start[a] >= hi - 1e-4f)
            inside_all = false;
        if (fabsf(d[a]) < 1e-6f)
        {
            if (start[a] <= lo + 1e-4f || start[a] >= hi - 1e-4f)
                return false;
        }
        else
        {
            float inv = 1.0f / d[a];
            float t1 = (lo - start[a]) * inv;
            float t2 = (hi - start[a]) * inv;
            float sgn = -1.0f;
            if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; sgn = 1.0f; }
            if (t1 > t_enter) { t_enter = t1; hit_axis = a; hit_sign = sgn; }
            if (t2 < t_exit) t_exit = t2;
            if (t_enter > t_exit)
                return false;
        }
    }

    if (t_enter < 0.0f)
    {
        if (!inside_all)
            return false; /* Grazing outward touch, not penetrating */
        if (0.0f <= *best_t)
        {
            *best_t = 0.0f;
            *best_startsolid = true;
            VectorClear(best_norm);
            if (hit_axis >= 0) best_norm[hit_axis] = hit_sign;
            return true;
        }
        return false;
    }

    if (t_enter < *best_t && t_enter <= 1.0f)
    {
        float t = t_enter;
        if (dlen > 0.05f)
        {
            t -= 0.03125f / dlen;
            if (t < 0.0f) t = 0.0f;
        }
        if (t < *best_t)
        {
            *best_t = t;
            *best_startsolid = false;
            VectorClear(best_norm);
            if (hit_axis >= 0) best_norm[hit_axis] = hit_sign;
            return true;
        }
    }
    return false;
}

/* Scenario for TEST 32: Exact vip_felicity_ext_b6.bsp roof barriers (ent#8 floor grill + ent#702 duct grate) */
static edict_t *g_fel_ent8 = NULL;
static edict_t *g_fel_ent702 = NULL;
static qboolean g_fel_ent8_pure_alpha = false;

static trace_t trace_vip_felicity_exact(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *passent, int mask)
{
    static const float fel_world[][6] = {
        { -1600.0f,   600.0f, 592.0f,  -807.0f, 1600.0f, 600.0f },
        {  -807.0f,   600.0f, 592.0f,  -754.0f, 1080.0f, 600.0f },
        {  -807.0f,  1133.0f, 592.0f,  -754.0f, 1600.0f, 600.0f },
        {  -754.0f,   600.0f, 592.0f,  -698.0f, 1600.0f, 600.0f },
        {  -698.0f,   600.0f, 592.0f,  -653.0f, 1133.0f, 600.0f },
        {  -698.0f,  1186.0f, 592.0f,  -653.0f, 1600.0f, 600.0f },
        {  -653.0f,   600.0f, 592.0f,   400.0f, 1600.0f, 600.0f },
        /* Solid duct trim framing ent#702 at X<=-696 and X>=-653 */
        {  -716.0f,  1184.0f, 592.0f,  -696.0f, 1194.0f, 692.0f },
        {  -653.0f,  1184.0f, 592.0f,  -632.0f, 1194.0f, 692.0f },
        /* Bathroom floor below at Z=400 */
        { -1600.0f,   600.0f, 384.0f,   400.0f, 1600.0f, 400.0f }
    };
    trace_t tr;
    float best_t = 1.0f;
    vec3_t best_norm = { 0, 0, 0 };
    qboolean best_ss = false;
    edict_t *best_ent = NULL;
    int best_contents = 0;
    int i;
    (void)passent;

    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    VectorCopy(end, tr.endpos);

    for (i = 0; i < (int)(sizeof(fel_world) / sizeof(fel_world[0])); i++)
    {
        if (test_clip_aabb(start, mins, maxs, end, fel_world[i], &best_t, best_norm, &best_ss))
        {
            best_ent = g_test_world;
            best_contents = CONTENTS_SOLID;
        }
    }
    if (g_fel_ent8 && g_fel_ent8->inuse && g_fel_ent8->solid != SOLID_NOT)
    {
        qboolean mask_hits = g_fel_ent8_pure_alpha ? ((mask & CONTENTS_ALPHA) != 0)
                                                   : ((mask & (CONTENTS_WINDOW | CONTENTS_ALPHA | MASK_PLAYERSOLID)) != 0);
        if (mask_hits)
        {
            float box8[6];
            box8[0] = g_fel_ent8->absmin[0]; box8[1] = g_fel_ent8->absmin[1]; box8[2] = g_fel_ent8->absmin[2];
            box8[3] = g_fel_ent8->absmax[0]; box8[4] = g_fel_ent8->absmax[1]; box8[5] = g_fel_ent8->absmax[2];
            if (test_clip_aabb(start, mins, maxs, end, box8, &best_t, best_norm, &best_ss))
            {
                best_ent = g_fel_ent8;
                best_contents = g_fel_ent8_pure_alpha ? CONTENTS_ALPHA
                                                      : (CONTENTS_WINDOW | CONTENTS_ALPHA | CONTENTS_TRANSLUCENT);
            }
        }
    }
    if (g_fel_ent702 && g_fel_ent702->inuse && g_fel_ent702->solid != SOLID_NOT &&
        (mask & (MASK_SHOT | MASK_SOLID | MASK_PLAYERSOLID)))
    {
        float box702[6];
        box702[0] = g_fel_ent702->absmin[0]; box702[1] = g_fel_ent702->absmin[1]; box702[2] = g_fel_ent702->absmin[2];
        box702[3] = g_fel_ent702->absmax[0]; box702[4] = g_fel_ent702->absmax[1]; box702[5] = g_fel_ent702->absmax[2];
        if (test_clip_aabb(start, mins, maxs, end, box702, &best_t, best_norm, &best_ss))
        {
            best_ent = g_fel_ent702;
            best_contents = CONTENTS_SOLID;
        }
    }
    if (best_ent)
    {
        tr.fraction = best_t;
        tr.startsolid = best_ss;
        tr.allsolid = best_ss;
        tr.endpos[0] = start[0] + (end[0] - start[0]) * best_t;
        tr.endpos[1] = start[1] + (end[1] - start[1]) * best_t;
        tr.endpos[2] = start[2] + (end[2] - start[2]) * best_t;
        VectorCopy(best_norm, tr.plane.normal);
        tr.contents = best_contents;
        tr.ent = best_ent;
    }
    return tr;
}

/* Scenario for TEST 33: Exact bom_550hope.bsp HatchBasement Ladder #3 (b#1527) + 3-sided guardrails + 80x80 hatch hole */
static trace_t trace_bom_550hope_ladder(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *passent, int mask)
{
    /* Exact extracted BSP brush coordinates from bom_550hope.bsp around b#1527 */
    static const float hope_ladder[6] = { -722.0f, 453.0f, -224.0f, -686.0f, 454.0f, 12.0f };
    static const float hope_solid[][6] = {
        /* Basement floor at Z=-288 */
        { -1200.0f,   0.0f, -320.0f,  -200.0f, 900.0f, -288.0f },
        /* Solid vertical ladder side rails b#1387 / b#1388 (float 64u above basement floor at Z=-224!) */
        {  -722.0f, 454.0f, -224.0f,  -720.0f, 462.0f,   16.0f },
        {  -688.0f, 454.0f, -224.0f,  -686.0f, 462.0f,   16.0f },
        /* Top curved handles b#1389..1394 (32u spacing = 0u clearance for 32u player!) */
        {  -722.0f, 454.0f,    0.0f,  -720.0f, 486.0f,   22.0f },
        {  -688.0f, 454.0f,    0.0f,  -686.0f, 486.0f,   22.0f },
        /* Street floor slab Z=[-32, 0] surrounding 80x80 open hatch hole X=(-744,-664), Y=(384,464) */
        { -1200.0f,   0.0f,  -32.0f,  -744.0f, 900.0f,    0.0f }, /* West slab */
        {  -664.0f,   0.0f,  -32.0f,  -200.0f, 900.0f,    0.0f }, /* East slab */
        {  -744.0f,   0.0f,  -32.0f,  -664.0f, 384.0f,    0.0f }, /* South slab (open exit!) */
        {  -744.0f, 464.0f,  -32.0f,  -664.0f, 900.0f,    0.0f }, /* North slab */
        /* 3-sided solid guardrails around hatch (West, East, North; South Y<384 is open!) */
        {  -752.0f, 384.0f,    0.0f,  -748.0f, 470.0f,   48.0f }, /* West guardrail (leaves 4u rim X=[-748,-744]) */
        {  -660.0f, 384.0f,    0.0f,  -656.0f, 470.0f,   48.0f }, /* East guardrail (leaves 4u rim X=[-664,-660]) */
        {  -752.0f, 468.0f,    0.0f,  -656.0f, 472.0f,   48.0f }, /* North guardrail (15u behind ladder face!) */
        /* Solid North building wall behind hatch */
        { -1200.0f, 496.0f,  -32.0f,  -200.0f, 520.0f,  160.0f }
    };
    trace_t tr;
    float best_t = 1.0f;
    vec3_t best_norm = { 0, 0, 0 };
    qboolean best_ss = false;
    int best_contents = 0;
    int i;
    (void)passent;

    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    VectorCopy(end, tr.endpos);

    if (mask & (MASK_SOLID | MASK_PLAYERSOLID | MASK_SHOT | MASK_OPAQUE))
    {
        for (i = 0; i < (int)(sizeof(hope_solid) / sizeof(hope_solid[0])); i++)
        {
            if (test_clip_aabb(start, mins, maxs, end, hope_solid[i], &best_t, best_norm, &best_ss))
                best_contents = CONTENTS_SOLID;
        }
    }
    if (mask & CONTENTS_LADDER)
    {
        if (test_clip_aabb(start, mins, maxs, end, hope_ladder, &best_t, best_norm, &best_ss))
            best_contents = CONTENTS_LADDER;
    }
    if (best_contents)
    {
        tr.fraction = best_t;
        tr.startsolid = best_ss;
        tr.allsolid = best_ss;
        tr.endpos[0] = start[0] + (end[0] - start[0]) * best_t;
        tr.endpos[1] = start[1] + (end[1] - start[1]) * best_t;
        tr.endpos[2] = start[2] + (end[2] - start[2]) * best_t;
        VectorCopy(best_norm, tr.plane.normal);
        tr.contents = best_contents;
        tr.ent = g_test_world;
    }
    return tr;
}

/* Faithful Kingpin Pmove ladder + step-slide simulator (matches pmove_response.c & pmove_locomotion.c) */
static void sim_kp_pmove_step(edict_t *ent, const vec3_t angles, const usercmd_t *cmd, float dt, qboolean *out_on_ladder)
{
    vec3_t flat_fwd, right, check_end, wishvel, step_up, step_fwd, step_dn;
    float yaw = angles[YAW] * (3.14159265358979323846f / 180.0f);
    float cy = cosf(yaw), sy = sinf(yaw);
    qboolean on_ladder = false;
    trace_t tr;

    /* Crouch / stand hull update */
    VectorSet(ent->mins, -16.0f, -16.0f, -24.0f);
    if (cmd->upmove < 0)
    {
        VectorSet(ent->maxs, 16.0f, 16.0f, 24.0f);
        ent->client->ps.pmove.pm_flags |= PMF_DUCKED;
    }
    else
    {
        vec3_t stand_max = { 16.0f, 16.0f, 48.0f };
        tr = gi.trace(ent->s.origin, ent->mins, stand_max, ent->s.origin, ent, MASK_PLAYERSOLID);
        if (!tr.startsolid)
        {
            VectorCopy(stand_max, ent->maxs);
            ent->client->ps.pmove.pm_flags &= ~PMF_DUCKED;
        }
    }

    flat_fwd[0] = cy; flat_fwd[1] = sy; flat_fwd[2] = 0.0f;
    right[0] = sy; right[1] = -cy; right[2] = 0.0f;

    /* PM_CheckSpecialMovement: 1.0u trace along flatforward for CONTENTS_LADDER */
    VectorMA(ent->s.origin, 1.0f, flat_fwd, check_end);
    tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, check_end, ent, MASK_PLAYERSOLID | CONTENTS_LADDER);
    if (tr.fraction < 1.0f && (tr.contents & CONTENTS_LADDER))
        on_ladder = true;
    if (out_on_ladder) *out_on_ladder = on_ladder;

    if (on_ladder)
    {
        float fscale = (float)cmd->forwardmove * 0.75f;
        float sscale = (float)cmd->sidemove * 0.75f;
        wishvel[0] = flat_fwd[0] * fscale + right[0] * sscale;
        wishvel[1] = flat_fwd[1] * fscale + right[1] * sscale;
        /* kp_pmove_add_currents: clamp horizontal ladder speed to +-25 u/s */
        if (wishvel[0] >  25.0f) wishvel[0] =  25.0f;
        if (wishvel[0] < -25.0f) wishvel[0] = -25.0f;
        if (wishvel[1] >  25.0f) wishvel[1] =  25.0f;
        if (wishvel[1] < -25.0f) wishvel[1] = -25.0f;

        if (cmd->upmove > 0)
            wishvel[2] = 200.0f;
        else if (cmd->upmove < 0)
            wishvel[2] = -200.0f;
        else if (cmd->forwardmove > 0 && angles[PITCH] <= -15.0f)
            wishvel[2] = 200.0f;
        else if (cmd->forwardmove > 0 && angles[PITCH] >= 15.0f)
            wishvel[2] = -200.0f;
        else
            wishvel[2] = 0.0f;

        ent->velocity[0] = wishvel[0];
        ent->velocity[1] = wishvel[1];
        /* Active vertical braking at 800*dt toward wishvel[2] */
        if (ent->velocity[2] < wishvel[2])
        {
            ent->velocity[2] += 800.0f * dt;
            if (ent->velocity[2] > wishvel[2]) ent->velocity[2] = wishvel[2];
        }
        else if (ent->velocity[2] > wishvel[2])
        {
            ent->velocity[2] -= 800.0f * dt;
            if (ent->velocity[2] < wishvel[2]) ent->velocity[2] = wishvel[2];
        }
    }
    else
    {
        float maxspd = (ent->client->ps.pmove.pm_flags & PMF_DUCKED) ? 150.0f : 300.0f;
        float fm = (float)cmd->forwardmove, sm = (float)cmd->sidemove;
        float mag = sqrtf(fm * fm + sm * sm);
        if (mag > maxspd) { fm *= maxspd / mag; sm *= maxspd / mag; }
        if (ent->groundentity)
        {
            ent->velocity[0] = flat_fwd[0] * fm + right[0] * sm;
            ent->velocity[1] = flat_fwd[1] * fm + right[1] * sm;
            if (cmd->upmove > 0)
            {
                ent->velocity[2] = 270.0f;
                ent->groundentity = NULL;
            }
        }
        else
        {
            /* Air control + gravity */
            ent->velocity[0] += (flat_fwd[0] * fm + right[0] * sm - ent->velocity[0]) * 0.25f;
            ent->velocity[1] += (flat_fwd[1] * fm + right[1] * sm - ent->velocity[1]) * 0.25f;
            ent->velocity[2] -= 800.0f * dt;
        }
    }

    /* Sub-stepped slide + 18u STEPSIZE lift (matches kp_pmove_step_slide) */
    {
        vec3_t start_pos, dst, clipped_vel;
        int iter;
        float time_left = dt;
        VectorCopy(ent->s.origin, start_pos);
        VectorCopy(ent->velocity, clipped_vel);

        /* Direct slide move */
        for (iter = 0; iter < 3 && time_left > 1e-4f; iter++)
        {
            VectorMA(ent->s.origin, time_left, clipped_vel, dst);
            tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, dst, ent, MASK_PLAYERSOLID);
            VectorCopy(tr.endpos, ent->s.origin);
            if (tr.fraction >= 1.0f) break;
            time_left *= (1.0f - tr.fraction);
            {
                float backoff = DotProduct(clipped_vel, tr.plane.normal);
                if (backoff < 0.0f)
                {
                    clipped_vel[0] -= tr.plane.normal[0] * backoff;
                    clipped_vel[1] -= tr.plane.normal[1] * backoff;
                    clipped_vel[2] -= tr.plane.normal[2] * backoff;
                }
            }
        }

        /* Try 18u step-up if horizontal motion was blocked (e.g. stepping from ladder onto top floor rim!) */
        {
            float direct_xy = sqrtf((ent->s.origin[0] - start_pos[0]) * (ent->s.origin[0] - start_pos[0]) +
                                    (ent->s.origin[1] - start_pos[1]) * (ent->s.origin[1] - start_pos[1]));
            float want_xy = sqrtf(ent->velocity[0] * ent->velocity[0] + ent->velocity[1] * ent->velocity[1]) * dt;
            if (want_xy > 0.5f && direct_xy < want_xy * 0.85f)
            {
                VectorCopy(start_pos, step_up);
                step_up[2] += 18.0f;
                tr = gi.trace(start_pos, ent->mins, ent->maxs, step_up, ent, MASK_PLAYERSOLID);
                VectorCopy(tr.endpos, step_up);
                VectorSet(step_fwd, step_up[0] + ent->velocity[0] * dt, step_up[1] + ent->velocity[1] * dt, step_up[2]);
                tr = gi.trace(step_up, ent->mins, ent->maxs, step_fwd, ent, MASK_PLAYERSOLID);
                VectorCopy(tr.endpos, step_fwd);
                VectorSet(step_dn, step_fwd[0], step_fwd[1], step_fwd[2] - 18.0f);
                tr = gi.trace(step_fwd, ent->mins, ent->maxs, step_dn, ent, MASK_PLAYERSOLID);
                {
                    float step_xy = sqrtf((tr.endpos[0] - start_pos[0]) * (tr.endpos[0] - start_pos[0]) +
                                          (tr.endpos[1] - start_pos[1]) * (tr.endpos[1] - start_pos[1]));
                    if (step_xy > direct_xy + 0.25f)
                        VectorCopy(tr.endpos, ent->s.origin);
                }
            }
        }
        VectorCopy(clipped_vel, ent->velocity);
    }

    /* Ground categorization */
    {
        vec3_t down;
        VectorSet(down, ent->s.origin[0], ent->s.origin[1], ent->s.origin[2] - 0.5f);
        tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, down, ent, MASK_PLAYERSOLID);
        if (tr.fraction < 1.0f && tr.plane.normal[2] >= 0.7f && ent->velocity[2] <= 50.0f)
        {
            ent->groundentity = tr.ent ? tr.ent : g_test_world;
            if (ent->velocity[2] < 0.0f) ent->velocity[2] = 0.0f;
        }
        else
        {
            ent->groundentity = NULL;
        }
    }
}

/* Exact kpded2/qcommon/pmove.c simulator (sv_easy_ladders=1 + pm_airaccelerate=0):
 * - On ladder: into-wall normal speed clamped to -25 u/s, tangential sideways speed clamped to
 *   tan_max = (cmd->sidemove != 0) ? 64.0f : 28.0f (reproduces the exact live VPS sideways launch!).
 * - In air: PM_Accelerate(wishdir, wishspeed, 1.0f) -> +30 u/s per 0.1s tick! */
static void sim_kpded2_pmove_step(edict_t *ent, const vec3_t angles, const usercmd_t *cmd, float dt, qboolean *out_on_ladder)
{
    vec3_t flat_fwd, right, check_end, lad_norm, wishvel, step_up, step_fwd, step_dn;
    float yaw = angles[YAW] * (3.14159265358979323846f / 180.0f);
    float cy = cosf(yaw), sy = sinf(yaw);
    qboolean on_ladder = false;
    trace_t tr;

    VectorSet(ent->mins, -16.0f, -16.0f, -24.0f);
    VectorSet(ent->maxs,  16.0f,  16.0f,  48.0f);
    ent->client->ps.pmove.pm_flags &= ~PMF_DUCKED;

    flat_fwd[0] = cy; flat_fwd[1] = sy; flat_fwd[2] = 0.0f;
    right[0] = sy; right[1] = -cy; right[2] = 0.0f;
    VectorClear(lad_norm);

    VectorMA(ent->s.origin, 1.0f, flat_fwd, check_end);
    tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, check_end, ent, MASK_PLAYERSOLID | CONTENTS_LADDER);
    if (tr.fraction < 1.0f && (tr.contents & CONTENTS_LADDER))
    {
        on_ladder = true;
        VectorCopy(tr.plane.normal, lad_norm);
        lad_norm[2] = 0.0f;
        if (VectorLength(lad_norm) > 0.1f)
            VectorNormalize(lad_norm);
    }
    if (out_on_ladder) *out_on_ladder = on_ladder;

    if (on_ladder)
    {
        float fscale = (float)cmd->forwardmove * 0.75f;
        float sscale = (float)cmd->sidemove * 0.75f;
        vec3_t tang;
        float into_v, tan_v;
        float tan_max = (cmd->sidemove != 0) ? 64.0f : 28.0f;

        wishvel[0] = flat_fwd[0] * fscale + right[0] * sscale;
        wishvel[1] = flat_fwd[1] * fscale + right[1] * sscale;
        if (VectorLength(lad_norm) > 0.5f)
        {
            VectorSet(tang, -lad_norm[1], lad_norm[0], 0.0f);
            into_v = wishvel[0] * lad_norm[0] + wishvel[1] * lad_norm[1];
            tan_v  = wishvel[0] * tang[0] + wishvel[1] * tang[1];
            if (into_v < -25.0f) into_v = -25.0f;
            if (into_v >  80.0f) into_v =  80.0f;
            if (tan_v >  tan_max) tan_v =  tan_max;
            if (tan_v < -tan_max) tan_v = -tan_max;
            wishvel[0] = lad_norm[0] * into_v + tang[0] * tan_v;
            wishvel[1] = lad_norm[1] * into_v + tang[1] * tan_v;
        }
        else
        {
            if (wishvel[0] >  tan_max) wishvel[0] =  tan_max;
            if (wishvel[0] < -tan_max) wishvel[0] = -tan_max;
            if (wishvel[1] >  tan_max) wishvel[1] =  tan_max;
            if (wishvel[1] < -tan_max) wishvel[1] = -tan_max;
        }

        if (cmd->upmove > 0)
            wishvel[2] = 200.0f;
        else if (cmd->upmove < 0)
            wishvel[2] = -200.0f;
        else if (cmd->forwardmove > 0 && angles[PITCH] <= -15.0f)
            wishvel[2] = 200.0f;
        else if (cmd->forwardmove > 0 && angles[PITCH] >= 15.0f)
            wishvel[2] = -200.0f;
        else
            wishvel[2] = 0.0f;

        ent->velocity[0] = wishvel[0];
        ent->velocity[1] = wishvel[1];
        ent->velocity[2] = wishvel[2];
    }
    else
    {
        float fm = (float)cmd->forwardmove, sm = (float)cmd->sidemove;
        vec3_t wv, wd;
        float wlen;
        wv[0] = flat_fwd[0] * fm + right[0] * sm;
        wv[1] = flat_fwd[1] * fm + right[1] * sm;
        wv[2] = 0.0f;
        wlen = VectorLength(wv);
        if (wlen > 300.0f)
        {
            VectorScale(wv, 300.0f / wlen, wv);
            wlen = 300.0f;
        }
        if (ent->groundentity)
        {
            ent->velocity[0] = wv[0];
            ent->velocity[1] = wv[1];
            if (cmd->upmove > 0)
            {
                ent->velocity[2] = 270.0f;
                ent->groundentity = NULL;
            }
        }
        else
        {
            /* Exact Quake 2 / kpded2 pm_airaccelerate=0 -> PM_Accelerate(wishdir, wishspeed, 1.0f)! */
            if (wlen > 0.1f)
            {
                float cur_spd, add_spd, acc_spd;
                VectorScale(wv, 1.0f / wlen, wd);
                cur_spd = ent->velocity[0] * wd[0] + ent->velocity[1] * wd[1];
                add_spd = wlen - cur_spd;
                if (add_spd > 0.0f)
                {
                    acc_spd = 1.0f * dt * wlen;
                    if (acc_spd > add_spd) acc_spd = add_spd;
                    ent->velocity[0] += acc_spd * wd[0];
                    ent->velocity[1] += acc_spd * wd[1];
                }
            }
            ent->velocity[2] -= 800.0f * dt;
        }
    }

    {
        vec3_t start_pos, dst, clipped_vel;
        int iter;
        float time_left = dt;
        VectorCopy(ent->s.origin, start_pos);
        VectorCopy(ent->velocity, clipped_vel);

        for (iter = 0; iter < 3 && time_left > 1e-4f; iter++)
        {
            VectorMA(ent->s.origin, time_left, clipped_vel, dst);
            tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, dst, ent, MASK_PLAYERSOLID);
            VectorCopy(tr.endpos, ent->s.origin);
            if (tr.fraction >= 1.0f) break;
            time_left *= (1.0f - tr.fraction);
            {
                float backoff = DotProduct(clipped_vel, tr.plane.normal);
                if (backoff < 0.0f)
                {
                    clipped_vel[0] -= tr.plane.normal[0] * backoff;
                    clipped_vel[1] -= tr.plane.normal[1] * backoff;
                    clipped_vel[2] -= tr.plane.normal[2] * backoff;
                }
            }
        }

        /* 18u STEPSIZE lift */
        {
            float direct_xy = sqrtf((ent->s.origin[0] - start_pos[0]) * (ent->s.origin[0] - start_pos[0]) +
                                    (ent->s.origin[1] - start_pos[1]) * (ent->s.origin[1] - start_pos[1]));
            float want_xy = sqrtf(ent->velocity[0] * ent->velocity[0] + ent->velocity[1] * ent->velocity[1]) * dt;
            if (want_xy > 0.5f && direct_xy < want_xy * 0.85f)
            {
                VectorCopy(start_pos, step_up);
                step_up[2] += 18.0f;
                tr = gi.trace(start_pos, ent->mins, ent->maxs, step_up, ent, MASK_PLAYERSOLID);
                VectorCopy(tr.endpos, step_up);
                VectorSet(step_fwd, step_up[0] + ent->velocity[0] * dt, step_up[1] + ent->velocity[1] * dt, step_up[2]);
                tr = gi.trace(step_up, ent->mins, ent->maxs, step_fwd, ent, MASK_PLAYERSOLID);
                VectorCopy(tr.endpos, step_fwd);
                VectorSet(step_dn, step_fwd[0], step_fwd[1], step_fwd[2] - 18.0f);
                tr = gi.trace(step_fwd, ent->mins, ent->maxs, step_dn, ent, MASK_PLAYERSOLID);
                {
                    float step_xy = sqrtf((tr.endpos[0] - start_pos[0]) * (tr.endpos[0] - start_pos[0]) +
                                          (tr.endpos[1] - start_pos[1]) * (tr.endpos[1] - start_pos[1]));
                    if (step_xy > direct_xy + 0.25f)
                        VectorCopy(tr.endpos, ent->s.origin);
                }
            }
        }
        VectorCopy(clipped_vel, ent->velocity);
    }

    {
        vec3_t down;
        VectorSet(down, ent->s.origin[0], ent->s.origin[1], ent->s.origin[2] - 0.5f);
        tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, down, ent, MASK_PLAYERSOLID);
        if (tr.fraction < 1.0f && tr.plane.normal[2] >= 0.7f && ent->velocity[2] <= 50.0f)
        {
            ent->groundentity = tr.ent ? tr.ent : g_test_world;
            if (ent->velocity[2] < 0.0f) ent->velocity[2] = 0.0f;
        }
        else
        {
            ent->groundentity = NULL;
        }
    }
}

/* Scenario for TEST 35: Exact vip_no_mercy.bsp ladders b#934 (flush), b#950 (32u parapet), b#962 (flush) */
static trace_t trace_vip_no_mercy_ladders(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *passent, int mask)
{
    static const float nm_ladders[][6] = {
        {   301.0f,   896.0f, -688.0f,   345.0f,   903.0f, -512.0f }, /* b#934: facing -Y */
        { -1031.0f,  -363.0f, -496.0f, -1024.0f,  -319.0f, -288.0f }, /* b#950: facing +X */
        {  -363.0f, -1047.0f, -688.0f,  -319.0f, -1040.0f, -512.0f }  /* b#962: facing +Y */
    };
    static const float nm_solids[][6] = {
        /* b#934 region: lower floor Z=-688 & flush wall/deck b#169 Y=[448,896], Z=[-1024,-512] */
        {   100.0f,   896.0f, -720.0f,   600.0f,  1200.0f, -688.0f },
        {   100.0f,   448.0f, -720.0f,   600.0f,   896.0f, -512.0f },
        /* b#950 region: lower floor Z=-496, 32u parapet b#553 X=[-1024,-1000], Z=[-320,-288], roof X=[-1000,-700], Z=[-520,-320] */
        { -1300.0f,  -600.0f, -520.0f, -1024.0f,  -100.0f, -496.0f },
        { -1024.0f,  -600.0f, -520.0f, -1000.0f,  -100.0f, -288.0f },
        { -1000.0f,  -600.0f, -520.0f,  -700.0f,  -100.0f, -320.0f },
        /* b#962 region: lower floor Z=-688 & flush wall/deck b#870 Y=[-1040,-640], Z=[-1024,-512] */
        {  -600.0f, -1300.0f, -720.0f,   500.0f, -1040.0f, -688.0f },
        {  -600.0f, -1040.0f, -720.0f,   500.0f,  -640.0f, -512.0f }
    };
    trace_t tr;
    float best_t = 1.0f;
    vec3_t best_norm = { 0, 0, 0 };
    qboolean best_ss = false;
    int best_contents = 0;
    int i;
    (void)passent;

    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    VectorCopy(end, tr.endpos);

    if (mask & (MASK_SOLID | MASK_PLAYERSOLID | MASK_SHOT | MASK_OPAQUE))
    {
        for (i = 0; i < (int)(sizeof(nm_solids) / sizeof(nm_solids[0])); i++)
        {
            if (test_clip_aabb(start, mins, maxs, end, nm_solids[i], &best_t, best_norm, &best_ss))
                best_contents = CONTENTS_SOLID;
        }
    }
    if (mask & CONTENTS_LADDER)
    {
        for (i = 0; i < (int)(sizeof(nm_ladders) / sizeof(nm_ladders[0])); i++)
        {
            if (test_clip_aabb(start, mins, maxs, end, nm_ladders[i], &best_t, best_norm, &best_ss))
                best_contents = CONTENTS_LADDER;
        }
    }
    if (best_contents)
    {
        tr.fraction = best_t;
        tr.startsolid = best_ss;
        tr.allsolid = best_ss;
        tr.endpos[0] = start[0] + (end[0] - start[0]) * best_t;
        tr.endpos[1] = start[1] + (end[1] - start[1]) * best_t;
        tr.endpos[2] = start[2] + (end[2] - start[2]) * best_t;
        VectorCopy(best_norm, tr.plane.normal);
        tr.contents = best_contents;
        tr.ent = g_test_world;
    }
    return tr;
}

/* Scenario for TEST 37A: Exact vip_imswat2.bsp truck around trigger_vip (X=[1424,1520], Y=[-1484,-1380], Z=[-96,-40]) */
static trace_t trace_vip_imswat2_truck(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *passent, int mask)
{
    static const float trk_solids[][6] = {
        /* Street floor at Z=-136 */
        { 1100.0f, -1900.0f, -160.0f, 1850.0f, -1000.0f, -136.0f },
        /* Truck bed floor b#76/83/86 at Z=-101 (+35u above street) */
        { 1408.0f, -1520.0f, -136.0f, 1536.0f, -1380.0f, -101.0f },
        /* Solid West truck side wall */
        { 1408.0f, -1520.0f, -101.0f, 1424.0f, -1380.0f,  -15.0f },
        /* Solid East truck side wall */
        { 1520.0f, -1520.0f, -101.0f, 1536.0f, -1380.0f,  -15.0f },
        /* Solid South front truck cab */
        { 1408.0f, -1662.0f, -136.0f, 1536.0f, -1484.0f,  -15.0f },
        /* Truck roof b#105/148 at Z=[-21,-15] (80u interior headroom above Z=-101) */
        { 1408.0f, -1520.0f,  -21.0f, 1536.0f, -1380.0f,  -15.0f },
        /* Open North rear door wings b#1836 / b#1842 extending North to Y=-1298 */
        { 1420.0f, -1380.0f, -101.0f, 1428.0f, -1298.0f,  -21.0f },
        { 1516.0f, -1380.0f, -101.0f, 1524.0f, -1298.0f,  -21.0f }
    };
    trace_t tr;
    float best_t = 1.0f;
    vec3_t best_norm = { 0, 0, 0 };
    qboolean best_ss = false;
    int i;
    (void)passent; (void)mask;

    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    VectorCopy(end, tr.endpos);
    for (i = 0; i < (int)(sizeof(trk_solids) / sizeof(trk_solids[0])); i++)
        test_clip_aabb(start, mins, maxs, end, trk_solids[i], &best_t, best_norm, &best_ss);
    if (best_t < 1.0f || best_ss)
    {
        tr.fraction = best_t;
        tr.startsolid = best_ss;
        tr.allsolid = best_ss;
        tr.endpos[0] = start[0] + (end[0] - start[0]) * best_t;
        tr.endpos[1] = start[1] + (end[1] - start[1]) * best_t;
        tr.endpos[2] = start[2] + (end[2] - start[2]) * best_t;
        VectorCopy(best_norm, tr.plane.normal);
        tr.contents = CONTENTS_SOLID;
        tr.ent = g_test_world;
    }
    return tr;
}

/* Scenario for TEST 37B: Exact vip_no_mercy.bsp helicopter around trigger_vip (X=[-656,-532], Y=[-136,-16], Z=[-102,-2]) */
static edict_t *g_nm_door_e = NULL;
static edict_t *g_nm_door_w = NULL;

static trace_t trace_vip_no_mercy_heli(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *passent, int mask)
{
    static const float heli_solids[][6] = {
        /* Roof deck b#370 at Z=-144 */
        { -1000.0f, -400.0f, -180.0f, -200.0f,  200.0f, -144.0f },
        /* Helicopter cabin floor b#60 at Z=-103 (+41.0u above roof!) */
        {  -660.0f, -144.0f, -144.0f, -528.0f,  -12.0f, -103.0f },
        /* Helicopter ceiling b#59 at Z=[17,21] */
        {  -660.0f, -144.0f,   17.0f, -528.0f,  -12.0f,   21.0f },
        /* Solid North cabin rear wall & South nose wall */
        {  -660.0f,  -16.0f, -103.0f, -528.0f,    0.0f,   17.0f },
        {  -660.0f, -156.0f, -103.0f, -528.0f, -140.0f,   17.0f },
        /* Solid East/West rear fuselage walls b#65/66 at Y=[-70,-16] (doors are off-center at Y=[-140,-70]!) */
        {  -532.0f,  -70.0f, -103.0f, -524.0f,  -16.0f,   17.0f },
        {  -664.0f,  -70.0f, -103.0f, -656.0f,  -16.0f,   17.0f }
    };
    trace_t tr;
    float best_t = 1.0f;
    vec3_t best_norm = { 0, 0, 0 };
    qboolean best_ss = false;
    edict_t *best_ent = NULL;
    int i;
    (void)mask;

    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    VectorCopy(end, tr.endpos);
    for (i = 0; i < (int)(sizeof(heli_solids) / sizeof(heli_solids[0])); i++)
    {
        if (test_clip_aabb(start, mins, maxs, end, heli_solids[i], &best_t, best_norm, &best_ss))
            best_ent = g_test_world;
    }
    if (g_nm_door_e && g_nm_door_e->inuse && g_nm_door_e->solid != SOLID_NOT && passent != g_nm_door_e)
    {
        float b[6] = { g_nm_door_e->absmin[0], g_nm_door_e->absmin[1], g_nm_door_e->absmin[2],
                       g_nm_door_e->absmax[0], g_nm_door_e->absmax[1], g_nm_door_e->absmax[2] };
        if (test_clip_aabb(start, mins, maxs, end, b, &best_t, best_norm, &best_ss))
            best_ent = g_nm_door_e;
    }
    if (g_nm_door_w && g_nm_door_w->inuse && g_nm_door_w->solid != SOLID_NOT && passent != g_nm_door_w)
    {
        float b[6] = { g_nm_door_w->absmin[0], g_nm_door_w->absmin[1], g_nm_door_w->absmin[2],
                       g_nm_door_w->absmax[0], g_nm_door_w->absmax[1], g_nm_door_w->absmax[2] };
        if (test_clip_aabb(start, mins, maxs, end, b, &best_t, best_norm, &best_ss))
            best_ent = g_nm_door_w;
    }
    if (best_ent)
    {
        tr.fraction = best_t;
        tr.startsolid = best_ss;
        tr.allsolid = best_ss;
        tr.endpos[0] = start[0] + (end[0] - start[0]) * best_t;
        tr.endpos[1] = start[1] + (end[1] - start[1]) * best_t;
        tr.endpos[2] = start[2] + (end[2] - start[2]) * best_t;
        VectorCopy(best_norm, tr.plane.normal);
        tr.contents = CONTENTS_SOLID;
        tr.ent = best_ent;
    }
    return tr;
}

/* Scenario for TEST 38B: func_wall, opaque CONTENTS_WINDOW, translucent glass & solid-behind-glass */
static int g_item9_mode = 0;
static csurface_t g_surf_opaque = { "opaque_shutter", 0, 0 };
static csurface_t g_surf_glass  = { "clear_glass", SURF_TRANS33, 0 };

static trace_t trace_item9_occlusion(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, edict_t *passent, int mask)
{
    static const float wall_mid[6]  = { 120.0f, -100.0f, -200.0f, 136.0f, 100.0f, 300.0f };
    static const float wall_back[6] = { 210.0f, -100.0f, -200.0f, 226.0f, 100.0f, 300.0f };
    trace_t tr;
    float best_t = 1.0f;
    vec3_t best_norm = { 0, 0, 0 };
    qboolean best_ss = false;
    int hit_kind = 0; /* 1=solid func_wall, 2=opaque window, 3=translucent glass */
    (void)passent;

    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    VectorCopy(end, tr.endpos);

    if (g_item9_mode == 1 && (mask & MASK_OPAQUE))
    {
        if (test_clip_aabb(start, mins, maxs, end, wall_mid, &best_t, best_norm, &best_ss))
            hit_kind = 1;
    }
    else if (g_item9_mode == 2 && (mask & CONTENTS_WINDOW))
    {
        if (test_clip_aabb(start, mins, maxs, end, wall_mid, &best_t, best_norm, &best_ss))
            hit_kind = 2;
    }
    else if (g_item9_mode == 3 && (mask & CONTENTS_WINDOW))
    {
        if (test_clip_aabb(start, mins, maxs, end, wall_mid, &best_t, best_norm, &best_ss))
            hit_kind = 3;
    }
    else if (g_item9_mode == 4)
    {
        if ((mask & CONTENTS_WINDOW) &&
            test_clip_aabb(start, mins, maxs, end, wall_mid, &best_t, best_norm, &best_ss))
            hit_kind = 3;
        if ((mask & MASK_OPAQUE) &&
            test_clip_aabb(start, mins, maxs, end, wall_back, &best_t, best_norm, &best_ss))
            hit_kind = 1;
    }

    if (hit_kind)
    {
        tr.fraction = best_t;
        tr.startsolid = best_ss;
        tr.allsolid = best_ss;
        tr.endpos[0] = start[0] + (end[0] - start[0]) * best_t;
        tr.endpos[1] = start[1] + (end[1] - start[1]) * best_t;
        tr.endpos[2] = start[2] + (end[2] - start[2]) * best_t;
        VectorCopy(best_norm, tr.plane.normal);
        tr.ent = g_test_world;
        if (hit_kind == 1)
        {
            tr.contents = CONTENTS_SOLID;
            tr.surface = &g_surf_opaque;
        }
        else if (hit_kind == 2)
        {
            tr.contents = CONTENTS_WINDOW;
            tr.surface = &g_surf_opaque;
        }
        else
        {
            tr.contents = CONTENTS_WINDOW;
            tr.surface = &g_surf_glass;
        }
    }
    return tr;
}

static void reset_world(int gametype)
{
    int i;
    memset(mock_edicts, 0, sizeof(mock_edicts));
    memset(mock_clients, 0, sizeof(mock_clients));
    memset(jb_bots, 0, sizeof(jb_bots));
    memset(&level, 0, sizeof(level));
    mock_edicts[0].inuse = true;
    mock_edicts[0].classname = "worldspawn";
    level.crash_gametype = gametype;
    level.time = 10.0f;
    level.framenum = 100;
    globals.num_edicts = 48;
    for (i = 0; i < MAX_CLIENTS; i++)
    {
        jb_bots[i].flank_partner = -1;
        jb_bots[i].cur_node = -1;
        jb_bots[i].prev_node = -1;
        jb_bots[i].goal_item_idx = -1;
        jb_bots[i].goal_best_dist = 1e9f;
    }
}

static void equip_weapon(edict_t *ent, const char *weap_name, const char *ammo_name, int clip, int reserve)
{
    gitem_t *w = FindItem((char *)weap_name);
    gitem_t *a = ammo_name ? FindItem((char *)ammo_name) : NULL;
    if (w)
    {
        ent->client->pers.inventory[ITEM_INDEX(w)] = 1;
        ent->client->pers.weapon = w;
        ent->client->weaponstate = WEAPON_READY;
        ent->client->pers.weapon_clip[QweryClipIndex(w)] = clip;
    }
    if (a)
    {
        ent->client->pers.inventory[ITEM_INDEX(a)] = reserve;
        ent->client->ammo_index = ITEM_INDEX(a);
    }
}

int main(void)
{
    jb_crash_sitrep_t sr;
    usercmd_t ucmd;
    edict_t *cs1, *cs2, *cm1, *cm2, *vip, *bomb_site, *esc_zone, *trig_u, *locked_door, *armed_bomb;
    gitem_t *it;

    setvbuf(stdout, NULL, _IONBF, 0);
    memset(&gi, 0, sizeof(gi));
    gi.trace = mock_trace;
    gi.inPVS = mock_inPVS;
    gi.pointcontents = mock_pointcontents;
    gi.dprintf = mock_dprintf;
    gi.cprintf = mock_cprintf;
    gi.soundindex = mock_soundindex;
    gi.WriteByte = mock_writebyte;
    gi.WriteShort = mock_writeshort;
    gi.unicast = mock_unicast;
    gi.unlinkentity = mock_unlinkentity;

    g_edicts = mock_edicts;
    globals.num_edicts = 48;
    cvar_maxclients.value = 8.0f;
    cvar_teamplay.value = 4.0f;
    cvar_chat.value = 1.0f;
    cvar_skill.value = 1.0f;
    cvar_timelimit.value = 4.0f;
    cvar_dmflags.value = 0.0f; /* Friendly fire ON */
    cvar_sv_reload_cancel.value = 1.0f;
    cvar_flood_msgs.value = 0.0f;
    cvar_crash_round_hold.value = 1.0f;
    init_mock_items();

    printf("=== TEST 1: Landmark Discovery (trigger_bomb, trigger_vip, trigger_unlock) ===\n");
    memset(mock_edicts, 0, sizeof(mock_edicts));
    memset(&jb_nav, 0, sizeof(jb_nav));
    memset(&level, 0, sizeof(level));
    level.time = 20.0f;
    level.framenum = 200;
    level.modeset = MATCH;
    level.is_spawn = true;
    level.crash_gametype = BOMB_MAP;

    bomb_site = &mock_edicts[12];
    bomb_site->inuse = true; bomb_site->classname = "trigger_bomb";
    VectorSet(bomb_site->absmin, 400, 400, 0); VectorSet(bomb_site->absmax, 520, 520, 96);

    esc_zone = &mock_edicts[13];
    esc_zone->inuse = true; esc_zone->classname = "trigger_vip";
    VectorSet(esc_zone->absmin, -500, 200, 0); VectorSet(esc_zone->absmax, -380, 320, 96);

    trig_u = &mock_edicts[14];
    trig_u->inuse = true; trig_u->classname = "trigger_unlock"; trig_u->target = "gate_a";
    VectorSet(trig_u->absmin, 100, 100, 0); VectorSet(trig_u->absmax, 140, 140, 80);

    locked_door = &mock_edicts[15];
    locked_door->inuse = true; locked_door->classname = "func_door"; locked_door->targetname = "gate_a";
    locked_door->key = -1;
    VectorSet(locked_door->absmin, 200, 100, 0); VectorSet(locked_door->absmax, 216, 180, 96);

    JB_CrashLevelInit();
    assert(jb_nav.num_cr_bomb_sites == 1);
    assert(jb_nav.num_cr_vip_zones == 1);
    assert(jb_nav.num_cr_unlocks == 1);
    assert(jb_nav.cr_unlocks[0].door_ent == locked_door);
    printf("  1 Landmarks discovered cleanly: OK!\n");

    printf("\n=== TEST 2: Crouched 4s Bomb Plant & Locked Door Redirect (Clear Site) ===\n");
    cm1 = setup_player(0, 2, true, CRASH_BOMBHOLDER, 460.0f, 460.0f, 24.0f);
    it = FindItem("bomb"); cm1->client->pers.inventory[ITEM_INDEX(it)] = 1;
    it = FindItem("dragunov"); cm1->client->pers.inventory[ITEM_INDEX(it)] = 1;
    it = FindItem("dragAmmo"); cm1->client->pers.inventory[ITEM_INDEX(it)] = 48;
    cm1->client->pers.weapon_clip[QweryClipIndex(FindItem("dragunov"))] = 24;
    cm1->client->pers.weapon = FindItem("dragunov");
    cm1->at_target_frame = level.framenum;
    cm1->client->ps.pmove.pm_flags = PMF_DUCKED;

    assert(JB_CrashCheckLockedDoor(cm1, &jb_bots[0], locked_door) == true);
    assert(jb_bots[0].cr_unlock_until > level.time);
    jb_bots[0].cr_unlock_until = 0.0f;

    JB_CrashBuildSitrep(cm1, &jb_bots[0], &sr);
    assert(JB_CrashSelectGoal(cm1, &jb_bots[0], &sr) == true);
    assert(jb_bots[0].goal_type == JB_GOAL_CR_PLANT);
    memset(&ucmd, 0, sizeof(ucmd));
    assert(JB_CrashApplyObjectiveControls(cm1, &jb_bots[0], &sr, 0.1f, &ucmd) == true);
    assert(jb_bots[0].cr_planting == true);
    assert(ucmd.upmove == -400);
    assert(cm1->client->pers.weapon == FindItem("bomb"));
    assert((ucmd.buttons & BUTTON_ATTACK) != 0);
    printf("  2 Clear-site crouched plant holds bomb + upmove=-400 + BUTTON_ATTACK: OK!\n");

    printf("\n=== TEST 3: Bomb Plant & Defuse Caution When Enemies Are Nearby (Item 4) ===\n");
    /* 3A: Solo bomber with nearby enemy threat -> MUST defer plant and switch off bomb to real gun! */
    cs1 = setup_player(1, 1, true, CRASH_NORMAL, 860.0f, 460.0f, 24.0f); /* Enemy 400u away */
    it = FindItem("m4a1"); cs1->client->pers.inventory[ITEM_INDEX(it)] = 1;
    it = FindItem("m4a1Ammo"); cs1->client->pers.inventory[ITEM_INDEX(it)] = 48;
    cs1->client->pers.weapon_clip[QweryClipIndex(FindItem("m4a1"))] = 24;
    cs1->client->pers.weapon = FindItem("m4a1");

    JB_CrashBuildSitrep(cm1, &jb_bots[0], &sr);
    assert(JB_CrashShouldDeferPlant(cm1, &jb_bots[0], &sr, jb_nav.cr_bomb_sites[0].center) == true);
    memset(&ucmd, 0, sizeof(ucmd));
    assert(JB_CrashApplyObjectiveControls(cm1, &jb_bots[0], &sr, 0.1f, &ucmd) == false);
    assert(jb_bots[0].cr_planting == false);
    assert(cm1->client->pers.weapon == FindItem("dragunov")); /* Switched off bomb immediately! */

    /* 3B: Covered planter with non-visible enemy 600u away -> allowed to plant! */
    cm2 = setup_player(2, 2, true, CRASH_NORMAL, 540.0f, 460.0f, 24.0f); /* Covering teammate 80u away */
    VectorSet(cs1->s.origin, 1060.0f, 460.0f, 24.0f);
    mock_trace_hook = trace_wall_blocks_los; /* Wall blocks enemy LOS */
    jb_bots[0].threat_time = level.time - 1.0f;
    VectorSet(jb_bots[0].threat_pos, 1060.0f, 460.0f, 24.0f);
    JB_CrashBuildSitrep(cm1, &jb_bots[0], &sr);
    assert(JB_CrashCountCoveringTeammates(cm1, jb_nav.cr_bomb_sites[0].center, 500.0f) == 1);
    assert(JB_CrashShouldDeferPlant(cm1, &jb_bots[0], &sr, jb_nav.cr_bomb_sites[0].center) == false);
    mock_trace_hook = NULL;
    cm2->inuse = false; jb_bots[2].active = false;

    /* 3C: Solo defuser with plenty of fuse & enemy recently spotted/visible -> MUST defer defuse! */
    VectorSet(cs1->s.origin, 462.0f, 460.0f, 24.0f);
    it = FindItem("defuse"); cs1->client->pers.inventory[ITEM_INDEX(it)] = 1;
    cs1->deactivate_frame = level.framenum;
    cs1->client->ps.pmove.pm_flags = PMF_DUCKED;
    VectorSet(cm1->s.origin, 720.0f, 460.0f, 24.0f);

    armed_bomb = &mock_edicts[16];
    armed_bomb->inuse = true; armed_bomb->classname = "weapon_bomb";
    armed_bomb->armed = TRUE;
    armed_bomb->armframe = level.framenum;
    VectorSet(armed_bomb->s.origin, 460.0f, 460.0f, 24.0f);
    level.bomb_activated = 1;

    jb_bots[1].enemy = cm1;
    jb_bots[1].enemy_lost_time = 0.0f;
    JB_CrashBuildSitrep(cs1, &jb_bots[1], &sr);
    assert(JB_CrashSelectGoal(cs1, &jb_bots[1], &sr) == true);
    assert(jb_bots[1].goal_type == JB_GOAL_CR_DEFUSE);
    memset(&ucmd, 0, sizeof(ucmd));
    assert(JB_CrashApplyObjectiveControls(cs1, &jb_bots[1], &sr, 0.1f, &ucmd) == false);
    assert(jb_bots[1].cr_defusing == false);

    /* 3D: Desperate <8s fuse: sticks when NO clear enemy LOS, aborts when solo under clear enemy LOS! */
    level.framenum = 735; /* 53.5s elapsed -> 6.5s remaining (< 8.0s!) */
    cs1->deactivate_frame = level.framenum;
    JB_CrashBuildSitrep(cs1, &jb_bots[1], &sr);
    assert(sr.bomb_fuse_rem < 8.0f);
    /* Still visible to solo defuser -> must fight back! */
    assert(JB_CrashShouldDeferDefuse(cs1, &jb_bots[1], &sr, sr.bomb_pos) == true);
    /* Enemy loses LOS behind cover -> desperate <8s defuse sticks! */
    jb_bots[1].enemy = NULL;
    jb_bots[1].threat_time = level.time - 1.0f;
    VectorCopy(cm1->s.origin, jb_bots[1].threat_pos);
    mock_trace_hook = trace_wall_blocks_los;
    memset(&ucmd, 0, sizeof(ucmd));
    assert(JB_CrashApplyObjectiveControls(cs1, &jb_bots[1], &sr, 0.1f, &ucmd) == true);
    assert(jb_bots[1].cr_defusing == true);
    assert(ucmd.upmove == -400);
    assert(cs1->client->pers.weapon == FindItem("defuse"));
    assert((ucmd.buttons & BUTTON_ATTACK) != 0);
    mock_trace_hook = NULL;
    printf("  3 Bomb plant/defuse caution (solo defer, covered plant, <8s no-LOS stick): OK!\n");

    printf("\n=== TEST 4: VIP Deagle-Only Weapon Selection & Crowbar Fallback ===\n");
    level.crash_gametype = VIP_MAP;
    level.bomb_activated = 0;
    armed_bomb->inuse = false;
    vip = setup_player(2, 1, true, CRASH_VIP, 0.0f, 0.0f, 24.0f);
    it = FindItem("desert"); vip->client->pers.inventory[ITEM_INDEX(it)] = 1;
    it = FindItem("desertAmmo"); vip->client->pers.inventory[ITEM_INDEX(it)] = 14;
    it = FindItem("Crowbar"); vip->client->pers.inventory[ITEM_INDEX(it)] = 1;
    vip->client->pers.weapon = FindItem("Crowbar");
    assert(JB_CrashSelectWeapon(vip, &jb_bots[2], 320.0f) == true);
    assert(vip->client->pers.weapon == FindItem("desert"));
    vip->client->pers.inventory[ITEM_INDEX(FindItem("desertAmmo"))] = 0;
    vip->client->pers.weapon_clip[QweryClipIndex(FindItem("desert"))] = 0;
    assert(JB_CrashSelectWeapon(vip, &jb_bots[2], 120.0f) == true);
    assert(vip->client->pers.weapon == FindItem("Crowbar"));
    printf("  4 VIP picks Desert Eagle while ammo remains and Crowbar when dry: OK!\n");

    printf("\n=== TEST 5: Human Radio Command Adherence ===\n");
    cs2 = setup_player(3, 1, false, CRASH_NORMAL, 50.0f, 50.0f, 24.0f); /* Human teammate */
    JB_CrashOnRadio(cs2, "follow");
    jb_bots[1].cr_defusing = false;
    JB_CrashBuildSitrep(cs1, &jb_bots[1], &sr);
    assert(sr.radio_order == JB_CR_RADIO_FOLLOW && sr.radio_sender == cs2);
    assert(JB_CrashSelectGoal(cs1, &jb_bots[1], &sr) == true);
    assert(jb_bots[1].cr_radio_obeyed >= 1);
    printf("  5 Human 'follow' radio command obeyed cleanly (obeyed=%d): OK!\n", jb_bots[1].cr_radio_obeyed);

    printf("\n=== TEST 6: Dynamic crash_round_hold (30 vs 10 frames) Freeze-Time & Round-End Hooks ===\n");
    cvar_crash_round_hold.value = 1.0f;
    assert(Crash_RoundHoldFrames() == 30);
    assert(MATCH_HOLD_DELAY == 30);
    level.modeset = MATCH;
    level.is_spawn = true;
    level.startframe = 100;
    level.framenum = 129;
    assert(Crash_IsRoundHoldActive() == true);
    assert(JB_MOD_IS_FREEZE_TIME() == true);
    assert(JB_ModCanBotAct(cs1) == false);
    level.framenum = 130;
    assert(Crash_IsRoundHoldActive() == false);
    assert(JB_MOD_IS_FREEZE_TIME() == false);
    assert(JB_ModCanBotAct(cs1) == true);

    /* crash_round_hold = 0 -> 10 frames (1.0s) */
    cvar_crash_round_hold.value = 0.0f;
    assert(Crash_RoundHoldFrames() == 10);
    assert(MATCH_HOLD_DELAY == 10);
    level.framenum = 109;
    assert(Crash_IsRoundHoldActive() == true);
    assert(JB_MOD_IS_FREEZE_TIME() == true);
    assert(JB_ModCanBotAct(cs1) == false);
    level.framenum = 110;
    assert(Crash_IsRoundHoldActive() == false);
    assert(JB_MOD_IS_FREEZE_TIME() == false);
    assert(JB_ModCanBotAct(cs1) == true);
    cvar_crash_round_hold.value = 1.0f;

    JB_CrashOnRoundEnd(TIMELIMIT_HIT_BOM);
    JB_CrashOnRoundEnd(TIMELIMIT_HIT_VIP);
    printf("  6 crash_round_hold (1->30f/3s, 0->10f/1s) & Crash round-end hooks verified: OK!\n");

    printf("\n=== TEST 7: BUG #1 â€” 2v2 Mafia Firing Fix (No Dry-Clip Ping-Pong, Crouched Defuser, FF) ===\n");
    level.crash_gametype = BOMB_MAP;
    level.bomb_activated = 1;
    level.time = 50.0f;
    level.framenum = 500;
    JB_CrashOnRoundStart();

    /* 7A: Dry-clip Dragunov + loaded Uzi must switch ONCE to Uzi and NEVER ping-pong back! */
    cm1 = setup_player(0, 2, true, CRASH_NORMAL, 0.0f, 0.0f, 24.0f);
    cm2 = setup_player(4, 2, true, CRASH_NORMAL, 40.0f, -80.0f, 24.0f);
    cs1 = setup_player(1, 1, true, CRASH_NORMAL, 300.0f, 0.0f, 24.0f); /* Crouched defuser */
    cs2 = setup_player(3, 1, true, CRASH_NORMAL, 340.0f, 90.0f, 24.0f); /* Second Crash player (2v2!) */
    vip->inuse = false; jb_bots[2].active = false;

    it = FindItem("dragunov"); cm1->client->pers.inventory[ITEM_INDEX(it)] = 1;
    it = FindItem("dragAmmo"); cm1->client->pers.inventory[ITEM_INDEX(it)] = 48;
    cm1->client->pers.weapon_clip[QweryClipIndex(FindItem("dragunov"))] = 0; /* DRY CLIP! */
    it = FindItem("uzi"); cm1->client->pers.inventory[ITEM_INDEX(it)] = 1;
    it = FindItem("uziAmmo"); cm1->client->pers.inventory[ITEM_INDEX(it)] = 72;
    cm1->client->pers.weapon_clip[QweryClipIndex(FindItem("uzi"))] = 36; /* LOADED BACKUP! */
    cm1->client->pers.weapon = FindItem("dragunov");
    cm1->client->ammo_index = ITEM_INDEX(FindItem("dragAmmo"));
    jb_bots[0].enemy = cs1;
    jb_bots[0].enemy_lost_time = 0.0f;

    mock_use_weapon_calls = 0;
    {
        int t;
        for (t = 0; t < 10; t++)
        {
            level.time += 0.1f;
            JB_CombatSelectWeapon(cm1, &jb_bots[0], 300.0f);
            assert(cm1->client->pers.weapon == FindItem("uzi")); /* Must stay on loaded Uzi! */
        }
        assert(mock_use_weapon_calls == 1); /* Switched ONCE, ZERO ping-pong! */
    }

    /* 7B: Crouched defuser behind low prop blocking z+18 -> still visible, aimed at crouched height & SHOT! */
    cs1->client->ps.pmove.pm_flags = PMF_DUCKED;
    cs1->viewheight = 14;
    cs1->deactivate_frame = level.framenum;
    cm1->client->pers.weapon = FindItem("uzi");
    cm1->client->ammo_index = ITEM_INDEX(FindItem("uziAmmo"));
    cm1->client->weaponstate = WEAPON_READY;
    jb_bots[0].enemy = NULL;
    jb_bots[0].cur_angles[YAW] = 0.0f;
    jb_bots[0].cur_angles[PITCH] = 0.0f;
    g_test_ff_blocker = NULL;
    mock_trace_hook = trace_crouch_defuser_and_ff;

    JB_CombatUpdateTarget(cm1, &jb_bots[0], 0.1f);
    assert(jb_bots[0].enemy == cs1); /* Sees crouched defuser despite z+18 blocked! */
    jb_bots[0].enemy_first_seen = level.time - 1.0f;
    jb_bots[0].target_switch_until = 0.0f;
    memset(&ucmd, 0, sizeof(ucmd));
    JB_CombatAimAndFire(cm1, &jb_bots[0], 0.1f, &ucmd);
    assert((ucmd.buttons & BUTTON_ATTACK) != 0); /* MUST FIRE at crouched defuser! */
    assert(jb_bots[0].ideal_angles[PITCH] > 0.0f); /* Aiming slightly down at crouched height, not up over head! */

    /* 7C: Friendly-fire: LIVE teammate blocks shot & triggers lateral sidestep; DEAD teammate does NOT block! */
    g_test_ff_blocker = cm2;
    cm2->health = 100; cm2->deadflag = DEAD_NO; cm2->playing_ingame = TRUE;
    memset(&ucmd, 0, sizeof(ucmd));
    JB_CombatAimAndFire(cm1, &jb_bots[0], 0.1f, &ucmd);
    assert((ucmd.buttons & BUTTON_ATTACK) == 0);
    assert(jb_bots[0].ff_blocked_time == level.time);
    JB_CombatMoveModifier(cm1, &jb_bots[0], 0.1f, &ucmd);
    assert(ucmd.sidemove != 0); /* Sidesteps laterally to clear teammate! */

    cm2->health = 0; cm2->deadflag = DEAD_DEAD; cm2->playing_ingame = FALSE;
    memset(&ucmd, 0, sizeof(ucmd));
    JB_CombatAimAndFire(cm1, &jb_bots[0], 0.1f, &ucmd);
    assert((ucmd.buttons & BUTTON_ATTACK) != 0); /* Dead corpse never suppresses shots! */
    g_test_ff_blocker = NULL;

    /* 7D: Dry clip with reserve ammo releases BUTTON_ATTACK and sets reload_weapon for Shotgun/Desert auto-reload */
    cm1->client->pers.weapon_clip[QweryClipIndex(FindItem("uzi"))] = 0;
    cm1->client->reload_weapon = false;
    memset(&ucmd, 0, sizeof(ucmd));
    JB_CombatAimAndFire(cm1, &jb_bots[0], 0.1f, &ucmd);
    assert((ucmd.buttons & BUTTON_ATTACK) == 0);
    assert(cm1->client->reload_weapon == true);
    cm1->client->pers.weapon_clip[QweryClipIndex(FindItem("uzi"))] = 36;
    mock_trace_hook = NULL;
    printf("  7 2v2 Mafia firing fix (no weapon ping-pong, crouched defuser shot, FF lane clear, dry reload): OK!\n");

    printf("\n=== TEST 8: Crash Tactical Cover, Low-Obstacle Duck-Fire & Hurt/Reload Retreat (Item 2) ===\n");
    cm1 = setup_player(0, 2, true, CRASH_NORMAL, 0.0f, 0.0f, 24.0f);
    cs1 = setup_player(1, 1, true, CRASH_NORMAL, 300.0f, 0.0f, 24.0f);
    it = FindItem("dragunov"); cm1->client->pers.inventory[ITEM_INDEX(it)] = 1;
    it = FindItem("dragAmmo"); cm1->client->pers.inventory[ITEM_INDEX(it)] = 48;
    cm1->client->pers.weapon_clip[QweryClipIndex(FindItem("dragunov"))] = 24;
    cm1->client->pers.weapon = FindItem("dragunov");
    cm1->client->ammo_index = ITEM_INDEX(FindItem("dragAmmo"));
    jb_bots[0].enemy = cs1;
    jb_bots[0].enemy_first_seen = level.time - 1.0f;
    jb_bots[0].enemy_lost_time = 0.0f;
    jb_bots[0].cur_angles[YAW] = 0.0f;
    jb_bots[0].cur_angles[PITCH] = 0.0f;

    /* 8A: Low barrier blocks waist while crouch-eye clears -> crouch-fire (upmove = -400 + BUTTON_ATTACK)! */
    g_test_low_cover_mode = 1;
    g_test_cover_wall_right = false;
    mock_trace_hook = trace_low_cover_scenario;
    assert(JB_CrashClassifyLowCover(cm1, cs1) == 1);
    memset(&ucmd, 0, sizeof(ucmd));
    JB_CombatAimAndFire(cm1, &jb_bots[0], 0.1f, &ucmd);
    JB_CombatMoveModifier(cm1, &jb_bots[0], 0.1f, &ucmd);
    assert(ucmd.upmove == -400);
    assert((ucmd.buttons & BUTTON_ATTACK) != 0);

    /* 8B: Waist-high barrier blocks crouch-eye, clears standing -> when hurt/reloading, ducks behind cover! */
    g_test_low_cover_mode = 2;
    assert(JB_CrashClassifyLowCover(cm1, cs1) == 2);
    cm1->health = 42;
    jb_bots[0].last_hurt_time = level.time - 0.2f;
    jb_bots[0].cr_cover_peek_until = 0.0f;
    memset(&ucmd, 0, sizeof(ucmd));
    JB_CombatAimAndFire(cm1, &jb_bots[0], 0.1f, &ucmd);
    assert(ucmd.upmove == -400);
    assert((ucmd.buttons & BUTTON_ATTACK) == 0); /* Ducks safely behind obstacle while hurt! */

    /* 8C: Hurt / reloading in open with cover wall nearby -> finds cover & retreats behind it! */
    g_test_low_cover_mode = 0;
    g_test_cover_wall_right = true;
    cm1->health = 40;
    jb_bots[0].cover_duck_until = 0.0f;
    jb_bots[0].cr_low_cover_state = 0;
    {
        vec3_t cov;
        assert(JB_CrashFindNearbyCover(cm1, cs1, cov) == true);
        assert(cov[1] > 40.0f);
    }
    memset(&ucmd, 0, sizeof(ucmd));
    JB_CombatMoveModifier(cm1, &jb_bots[0], 0.1f, &ucmd);
    assert(jb_bots[0].cover_duck_until > level.time);
    mock_trace_hook = NULL;
    g_test_cover_wall_right = false;
    printf("  8 Crash low-cover crouch-fire, waist-high duck & hurt/reload cover retreat: OK!\n");

    printf("\n=== TEST 9: Radio Chatter Deduplication Within Radius + Zero Bot cprintf (Item 3) ===\n");
    level.time = 80.0f;
    JB_CrashOnRoundStart();
    cs2 = setup_player(3, 1, false, CRASH_NORMAL, 0.0f, 0.0f, 24.0f);     /* Human caller */
    cs1 = setup_player(1, 1, true, CRASH_NORMAL, 350.0f, 0.0f, 24.0f);    /* Nearby bot (350u <= 900u) */
    vip = setup_player(2, 1, true, CRASH_NORMAL, 1500.0f, 0.0f, 24.0f);   /* Distant bot (1500u > 900u) */
    mock_bot_cprintf_count = 0;
    mock_bot_unicast_count = 0;
    mock_human_cprintf_count = 0;

    Radio_f(cs2, "icenemy");
    assert(mock_bot_cprintf_count == 0);   /* ZERO cprintf to bot entities! */
    assert(mock_bot_unicast_count == 0);   /* ZERO unicast to bot entities! */
    assert(mock_human_cprintf_count == 1); /* Human receives chat */
    assert(jb_bots[1].threat_time == level.time); /* Nearby bot absorbed enemy callout awareness! */
    assert(JB_CrashRadioShouldSuppress(cs1, "icenemy") == true);  /* Same category suppressed! */
    assert(JB_CrashRadioShouldSuppress(cs1, "kill") == true);     /* Equivalent combat category suppressed! */
    assert(JB_CrashRadioShouldSuppress(cs1, "clear") == false);   /* Distinct category allowed! */
    assert(JB_CrashRadioShouldSuppress(vip, "icenemy") == false); /* Distant bot (>900u) NOT suppressed! */

    /* Global radio ("letsgo") suppresses even distant teammates during cooldown! */
    Radio_f(cs1, "letsgo");
    assert(JB_CrashRadioShouldSuppress(vip, "letsgo") == true);
    /* After 12.5s cooldown expiry -> allowed again! */
    level.time += 12.5f;
    assert(JB_CrashRadioShouldSuppress(cs1, "icenemy") == false);
    assert(JB_CrashRadioShouldSuppress(vip, "letsgo") == false);
    printf("  9 Radio ring-buffer dedup (radius 900u, global letsgo, cooldown, zero bot cprintf): OK!\n");

    printf("\n=== TEST 10: VIP Defensive Caution (Item 5) ===\n");
    level.crash_gametype = VIP_MAP;
    level.time = 100.0f;
    JB_CrashOnRoundStart();
    vip = setup_player(2, 1, true, CRASH_VIP, 0.0f, 0.0f, 24.0f);
    cs1 = setup_player(1, 1, true, CRASH_NORMAL, -180.0f, 60.0f, 24.0f);  /* Guard screening toward esc (-440,260) */
    cm1 = setup_player(0, 2, true, CRASH_NORMAL, -260.0f, 160.0f, 24.0f); /* Mafia assassin ahead! */
    cs2->inuse = false;
    it = FindItem("desert"); vip->client->pers.inventory[ITEM_INDEX(it)] = 1;
    it = FindItem("desertAmmo"); vip->client->pers.inventory[ITEM_INDEX(it)] = 14;
    vip->client->pers.weapon_clip[QweryClipIndex(FindItem("desert"))] = 7;
    vip->client->pers.weapon = FindItem("desert");
    vip->client->ammo_index = ITEM_INDEX(FindItem("desertAmmo"));

    /* 10A: Enemy visible ahead + alive guard -> VIP retreats/hides behind guard & holds long-range Deagle fire! */
    jb_bots[2].enemy = cm1;
    jb_bots[2].enemy_lost_time = 0.0f;
    jb_bots[2].enemy_first_seen = level.time - 1.0f;
    jb_bots[2].last_hurt_time = level.time - 0.5f;
    JB_CrashBuildSitrep(vip, &jb_bots[2], &sr);
    assert(JB_CrashSelectGoal(vip, &jb_bots[2], &sr) == true);
    assert(jb_bots[2].goal_type == JB_GOAL_RETREAT);
    assert(jb_bots[2].goal_ent == cs1);

    /* Distant enemy (380u) & unhurt with alive guard -> VIP holds fire instead of peeking riflemen! */
    VectorSet(cm1->s.origin, 380.0f, 0.0f, 24.0f);
    jb_bots[2].last_hurt_time = 0.0f;
    jb_bots[2].cur_angles[YAW] = 0.0f;
    jb_bots[2].cur_angles[PITCH] = 0.0f;
    memset(&ucmd, 0, sizeof(ucmd));
    JB_CombatAimAndFire(vip, &jb_bots[2], 0.1f, &ucmd);
    assert((ucmd.buttons & BUTTON_ATTACK) == 0);

    /* 10B: Alone (0 alive guards) -> VIP makes solo break straight to escape zone! */
    cs1->inuse = false; jb_bots[1].active = false;
    jb_bots[2].enemy = NULL;
    JB_CrashBuildSitrep(vip, &jb_bots[2], &sr);
    assert(JB_CrashSelectGoal(vip, &jb_bots[2], &sr) == true);
    assert(jb_bots[2].goal_type == JB_GOAL_CR_VIP_ESCAPE);
    assert(jb_bots[2].goal_ent == esc_zone);
    printf("  10 VIP trails/retreats behind guards, avoids duels, breaks solo when alone: OK!\n");

    printf("\n=== TEST 11: Unknown-Level Explorer ('Wanderer') Per-Team Assignment (Item 6) ===\n");
    level.crash_gametype = BOMB_MAP;
    level.time = 120.0f;
    JB_CrashOnRoundStart();
    {
        static jb_node_t mock_nodes[140];
        int ni;
        memset(mock_nodes, 0, sizeof(mock_nodes));
        jb_nav.nodes = mock_nodes;
        jb_nav.num_nodes = 140;
        jb_nav.loaded_nod = false;
        for (ni = 0; ni < 140; ni++)
        {
            VectorSet(mock_nodes[ni].origin, (float)((ni % 14) * 140), (float)((ni / 14) * 140), 24.0f);
            mock_nodes[ni].num_edges = (ni == 120) ? 1 : 3;
            mock_nodes[ni].visits = (ni < 40) ? 8 : 0; /* >70% unvisited -> unfamiliar map! */
        }
        assert(JB_CrashIsMapUnfamiliar() == true);

        cm1 = setup_player(0, 2, true, CRASH_BOMBHOLDER, 0.0f, 0.0f, 24.0f);
        cm2 = setup_player(4, 2, true, CRASH_NORMAL, 80.0f, 0.0f, 24.0f);
        cs1 = setup_player(1, 1, true, CRASH_NORMAL, 100.0f, 100.0f, 24.0f);
        cs2 = setup_player(3, 1, true, CRASH_NORMAL, 140.0f, 100.0f, 24.0f);
        vip->inuse = false; jb_bots[2].active = false;

        /* Team 2: bomber MUST NOT be wanderer; normal teammate cm2 MUST be assigned wanderer! */
        JB_CrashBuildSitrep(cm2, &jb_bots[4], &sr);
        assert(JB_CrashSelectGoal(cm2, &jb_bots[4], &sr) == true);
        assert(jb_bots[0].cr_is_wanderer == false);
        assert(jb_bots[4].cr_is_wanderer == true);
        assert(jb_bots[4].goal_type == JB_GOAL_EXPLORE);
        /* Verify wanderer picked an unvisited node! */
        {
            int picked = -1;
            for (ni = 0; ni < 140; ni++)
                if (jb_cr_dist3d(jb_bots[4].goal_pos, mock_nodes[ni].origin) < 2.0f) { picked = ni; break; }
            assert(picked >= 0 && mock_nodes[picked].visits == 0);
        }

        /* Team 1: at least 1 alive normal bot assigned wanderer! */
        JB_CrashBuildSitrep(cs1, &jb_bots[1], &sr);
        JB_CrashSelectGoal(cs1, &jb_bots[1], &sr);
        assert(jb_bots[1].cr_is_wanderer || jb_bots[3].cr_is_wanderer);

        /* Well-known map -> unfamiliar returns false and clears wanderers! */
        jb_nav.loaded_nod = true;
        for (ni = 0; ni < 140; ni++) mock_nodes[ni].visits = 6;
        assert(JB_CrashIsMapUnfamiliar() == false);
        JB_CrashSelectGoal(cm2, &jb_bots[4], &sr);
        assert(jb_bots[4].cr_is_wanderer == false);

        jb_nav.nodes = NULL;
        jb_nav.num_nodes = 0;
    }
    printf("  11 Unknown-level wanderer assigned per team (non-VIP/non-bomber) & picks unvisited frontier: OK!\n");

    printf("\n=== TEST 12: Shooting func_explosive Blockers (vip_felicity Barricades/Vents) (Item 7) ===\n");
    {
        edict_t *exp_ent = &mock_edicts[20];
        edict_t *found_ent = NULL;
        vec3_t steer_dir = { 1.0f, 0.0f, 0.0f };
        vec3_t aim_ctr;

        cm1 = setup_player(0, 2, true, CRASH_NORMAL, 0.0f, 0.0f, 24.0f);
        memset(exp_ent, 0, sizeof(*exp_ent));
        exp_ent->inuse = true;
        exp_ent->classname = "func_explosive";
        exp_ent->solid = SOLID_BSP;
        exp_ent->takedamage = DAMAGE_YES;
        exp_ent->health = 150;
        exp_ent->dmg = 80;
        /* Low grate/barricade sitting at z=16..34 (old single z+18=42 ray MISSED it!) */
        VectorSet(exp_ent->absmin, 96.0f, -32.0f, 16.0f);
        VectorSet(exp_ent->absmax, 112.0f, 32.0f, 34.0f);
        g_test_explosive = exp_ent;
        mock_trace_hook = trace_explosive_grate;

        assert(JB_NavFindBlockingBreakableEx(cm1, &jb_bots[0], steer_dir, NULL, &found_ent, aim_ctr) == true);
        assert(found_ent == exp_ent);
        assert(fabsf(aim_ctr[0] - 104.0f) < 10.0f);
        assert(fabsf(aim_ctr[2] - 25.0f) < 10.0f);

        /* Non-damageable, broken (SOLID_NOT), or hidden (SVF_NOCLIENT) func_explosive is ignored */
        exp_ent->takedamage = DAMAGE_NO;
        assert(JB_NavFindBlockingBreakableEx(cm1, &jb_bots[0], steer_dir, NULL, &found_ent, aim_ctr) == false);
        exp_ent->takedamage = DAMAGE_YES;
        exp_ent->solid = SOLID_NOT;
        assert(JB_NavFindBlockingBreakableEx(cm1, &jb_bots[0], steer_dir, NULL, &found_ent, aim_ctr) == false);
        exp_ent->solid = SOLID_BSP;
        exp_ent->svflags = SVF_NOCLIENT;
        assert(JB_NavFindBlockingBreakableEx(cm1, &jb_bots[0], steer_dir, NULL, &found_ent, aim_ctr) == false);

        /* Crash 0.6d Round 2+ respawned func_explosive retains negative overkill health while SOLID_BSP + DAMAGE_YES:
         * MUST STILL BE DETECTED so bots shoot barriers in Round 2+! */
        exp_ent->svflags = 0;
        exp_ent->health = -34;
        assert(JB_NavFindBlockingBreakableEx(cm1, &jb_bots[0], steer_dir, NULL, &found_ent, aim_ctr) == true);
        assert(found_ent == exp_ent);

        g_test_explosive = NULL;
        mock_trace_hook = NULL;
    }
    printf("  12 func_explosive low/high blocker detection, broken states & Round-2+ negative-health respawn: OK!\n");

    printf("\n=== TEST 13: Crash Team-Skin Consistency (Team 1 = 056 057, Team 2 = 031 031) ===\n");
    {
        jb_persona_t p;
        const char *s1, *s2;
        memset(&p, 0, sizeof(p));
        strcpy(p.skin_dragons, "male_thug/009 091 058");
        strcpy(p.skin_nikki, "female_chick/012 032 033");
        s1 = JB_GetPersonaSkin(&p, 1);
        s2 = JB_GetPersonaSkin(&p, 2);
        assert(strcmp(s1, "male_thug/009 056 057") == 0);
        assert(strcmp(s2, "female_chick/012 031 031") == 0);
        printf("  13 Team skins strictly matched (T1='%s', T2='%s'): OK!\n", s1, s2);
    }

    printf("\n=== TEST 14: Human-Name Collision Prevention (+Joyeuse Bug) ===\n");
    {
        edict_t *hum = setup_player(5, 1, false, CRASH_NORMAL, 0.0f, 0.0f, 24.0f);
        edict_t *bot_other = setup_player(6, 2, true, CRASH_NORMAL, 50.0f, 0.0f, 24.0f);
        strcpy(hum->client->pers.netname, "Joyeuse");
        strcpy(bot_other->client->pers.netname, "+elfor");

        /* Active human "Joyeuse" blocks both "Joyeuse", "+Joyeuse", and case-variants */
        assert(JB_NameMatchesConnectedHuman("Joyeuse") == true);
        assert(JB_NameMatchesConnectedHuman("+Joyeuse") == true);
        assert(JB_NameMatchesConnectedHuman("joyeuse") == true);
        /* Spectator human (team == 0, still connected) ALSO blocks bot spawn with same name! */
        hum->client->pers.team = 0;
        hum->playing_ingame = FALSE;
        hum->client->pers.spectator = SPECTATING;
        assert(JB_NameMatchesConnectedHuman("Joyeuse") == true);
        /* Clan-tagged human "[KP]Joyeuse" blocks base persona "Joyeuse" */
        strcpy(hum->client->pers.netname, "[KP]Joyeuse");
        assert(JB_NameMatchesConnectedHuman("Joyeuse") == true);
        /* Unrelated names & other bots do NOT collide */
        assert(JB_NameMatchesConnectedHuman("elfor") == false);
        assert(JB_NameMatchesConnectedHuman("zslayer") == false);
        /* Disconnected human slot does NOT block */
        hum->client->pers.connected = 0;
        assert(JB_NameMatchesConnectedHuman("Joyeuse") == false);

        hum->inuse = false;
        bot_other->inuse = false; jb_bots[6].active = false;
        printf("  14 Human-name collision guard (exact, +prefix, case, spectator, clan tag): OK!\n");
    }

    printf("\n=== TEST 15: Dead Bot Chatter (dead) Prefix Formatting ===\n");
    {
        char chat_line[128];
        edict_t *b1 = setup_player(1, 1, true, CRASH_NORMAL, 0.0f, 0.0f, 24.0f);
        strcpy(b1->client->pers.netname, "+elfor");

        /* Alive bot -> no (dead) prefix */
        b1->playing_ingame = TRUE; b1->deadflag = DEAD_NO; b1->health = 100;
        JB_FormatSayLine(b1, "nice shot", chat_line, sizeof(chat_line));
        assert(strcmp(chat_line, ":+elfor: nice shot\n") == 0);

        /* Dead Crash spectator (playing_ingame == FALSE, on team 1) -> :(dead) prefix! */
        b1->playing_ingame = FALSE; b1->deadflag = DEAD_NO; b1->health = 100;
        JB_FormatSayLine(b1, "gg", chat_line, sizeof(chat_line));
        assert(strcmp(chat_line, ":(dead)+elfor: gg\n") == 0);

        /* Just-killed bot (health <= 0 / deadflag != 0, on team 2) -> :(dead) prefix! */
        b1->client->pers.team = 2;
        b1->playing_ingame = TRUE; b1->deadflag = DEAD_DEAD; b1->health = 0;
        JB_FormatSayLine(b1, "ns", chat_line, sizeof(chat_line));
        assert(strcmp(chat_line, ":(dead)+elfor: ns\n") == 0);

        /* Untamed spectator (team == 0) matches Crash Cmd_Say_f -> no (dead) prefix */
        b1->client->pers.team = 0; b1->playing_ingame = FALSE;
        JB_FormatSayLine(b1, "hi", chat_line, sizeof(chat_line));
        assert(strcmp(chat_line, ":+elfor: hi\n") == 0);
        printf("  15 Dead bot chat formatting matches Crash :(dead) prefix: OK!\n");
    }

    printf("\n=== TEST 16: VIP Exit Urgency & Escort Anti-Deadlock ===\n");
    {
        level.crash_gametype = VIP_MAP;
        level.time = 150.0f;
        JB_CrashOnRoundStart();
        vip = setup_player(2, 1, true, CRASH_VIP, 600.0f, 0.0f, 24.0f);
        cs1 = setup_player(1, 1, true, CRASH_NORMAL, 640.0f, 30.0f, 24.0f); /* Guard initially behind VIP! */
        cm1 = setup_player(0, 2, true, CRASH_NORMAL, -1200.0f, 1200.0f, 24.0f); /* Distant Mafia */
        cs2->inuse = false; jb_bots[3].active = false;
        cm2->inuse = false; jb_bots[4].active = false;

        /* 16A: Clear route with stationary guard behind VIP -> VIP advances directly toward escape zone! */
        JB_CrashBuildSitrep(vip, &jb_bots[2], &sr);
        assert(JB_CrashSelectGoal(vip, &jb_bots[2], &sr) == true);
        assert(jb_bots[2].goal_type == JB_GOAL_CR_VIP_ESCAPE);
        assert(jb_bots[2].goal_ent == esc_zone);
        assert(jb_cr_dist3d(jb_bots[2].goal_pos, jb_nav.cr_vip_zones[0].center) < 5.0f);

        /* 16B: Escort point scout pushes AHEAD toward escape zone instead of waiting next to VIP! */
        JB_CrashBuildSitrep(cs1, &jb_bots[1], &sr);
        assert(JB_CrashSelectGoal(cs1, &jb_bots[1], &sr) == true);
        assert(jb_bots[1].goal_type == JB_GOAL_CR_ESCORT_VIP);
        assert(jb_cr_dist3d(jb_bots[1].goal_pos, jb_nav.cr_vip_zones[0].center) < 5.0f);

        /* 16C: Late-round VIP urgency (>= 45s elapsed) commits to exit even with threat near midpoint! */
        level.time = 200.0f; /* 50s since round start at t=150 */
        jb_bots[2].threat_time = level.time - 1.0f;
        VectorSet(jb_bots[2].threat_pos, 100.0f, 100.0f, 24.0f);
        JB_CrashBuildSitrep(vip, &jb_bots[2], &sr);
        assert(JB_CrashSelectGoal(vip, &jb_bots[2], &sr) == true);
        assert(jb_bots[2].goal_type == JB_GOAL_CR_VIP_ESCAPE);
        assert(jb_bots[2].goal_ent == esc_zone);
        printf("  16 VIP advances decisively & escorts push ahead without deadlocking: OK!\n");
    }

    printf("\n=== TEST 17: Reload Loop Guard, Throwable No-Crouch, Roaming & Crusher/Hill Nav ===\n");
    {
        edict_t *c1, *c2, *c3, *c4, *m1;
        level.crash_gametype = BOMB_MAP;
        level.bomb_activated = 0;
        level.time = 240.0f;
        JB_CrashOnRoundStart();

        /* 17A: Reload loop guard: NEVER set reload_weapon when reloading/activating/dropping/full/empty-reserve/throwable */
        c1 = setup_player(0, 1, true, CRASH_NORMAL, 0.0f, 0.0f, 24.0f);
        m1 = setup_player(4, 2, true, CRASH_NORMAL, 320.0f, 0.0f, 24.0f);
        it = FindItem("m4a1"); c1->client->pers.inventory[ITEM_INDEX(it)] = 1;
        it = FindItem("m4a1Ammo"); c1->client->pers.inventory[ITEM_INDEX(it)] = 48;
        c1->client->pers.weapon = FindItem("m4a1");
        c1->client->ammo_index = ITEM_INDEX(FindItem("m4a1Ammo"));
        c1->client->pers.weapon_clip[QweryClipIndex(FindItem("m4a1"))] = 0;

        c1->client->weaponstate = WEAPON_RELOADING;
        assert(JB_BotShouldRequestReload(c1, true) == false);
        c1->client->weaponstate = WEAPON_RELOAD_CYCLE;
        assert(JB_BotShouldRequestReload(c1, true) == false);
        c1->client->weaponstate = WEAPON_ACTIVATING;
        assert(JB_BotShouldRequestReload(c1, true) == false);
        c1->client->weaponstate = WEAPON_DROPPING;
        assert(JB_BotShouldRequestReload(c1, true) == false);
        c1->client->weaponstate = WEAPON_FIRING;
        assert(JB_BotShouldRequestReload(c1, true) == false);
        /* WEAPON_READY with dry clip + reserve -> true! */
        c1->client->weaponstate = WEAPON_READY;
        assert(JB_BotShouldRequestReload(c1, true) == true);
        /* Full clip -> false! */
        c1->client->pers.weapon_clip[QweryClipIndex(FindItem("m4a1"))] = 24;
        assert(JB_BotShouldRequestReload(c1, false) == false);
        /* Dry clip + ZERO reserve -> false! */
        c1->client->pers.weapon_clip[QweryClipIndex(FindItem("m4a1"))] = 0;
        c1->client->pers.inventory[ITEM_INDEX(FindItem("m4a1Ammo"))] = 0;
        assert(JB_BotShouldRequestReload(c1, true) == false);
        /* Non-reloadable molotov -> false! */
        it = FindItem("molotov"); c1->client->pers.inventory[ITEM_INDEX(it)] = 1;
        c1->client->pers.weapon = it;
        assert(JB_BotShouldRequestReload(c1, true) == false);

        /* 17B: Dry m4a1 + loaded pistol in combat -> swaps ONCE to loaded pistol, NEVER flips back to dry m4a1! */
        c1->client->pers.inventory[ITEM_INDEX(FindItem("m4a1Ammo"))] = 48;
        c1->client->pers.weapon_clip[QweryClipIndex(FindItem("m4a1"))] = 0;
        it = FindItem("pistol"); c1->client->pers.inventory[ITEM_INDEX(it)] = 1;
        it = FindItem("Bullets"); c1->client->pers.inventory[ITEM_INDEX(it)] = 30;
        c1->client->pers.weapon_clip[QweryClipIndex(FindItem("pistol"))] = 10;
        c1->client->pers.weapon = FindItem("m4a1");
        c1->client->weaponstate = WEAPON_READY;
        jb_bots[0].enemy = m1;
        jb_bots[0].enemy_lost_time = 0.0f;
        jb_bots[0].profile.cr_w[JB_CR_W_M4A1] = 0.45f;
        jb_bots[0].profile.cr_w[JB_CR_W_PISTOL] = 0.04f;
        jb_bots[0].next_weap_switch = 0.0f;
        mock_use_weapon_calls = 0;
        JB_CrashSelectWeapon(c1, &jb_bots[0], 300.0f);
        assert(c1->client->pers.weapon == FindItem("pistol"));
        /* Even after switch cooldown expires, loaded pistol MUST NOT flip back to dry m4a1 mid-fight! */
        level.time += 3.0f;
        JB_CrashSelectWeapon(c1, &jb_bots[0], 300.0f);
        assert(c1->client->pers.weapon == FindItem("pistol"));
        assert(mock_use_weapon_calls == 1);

        /* 17C: Holding molotov/grenade NEVER crouches in combat! */
        c1->client->pers.weapon = FindItem("molotov");
        c1->client->weaponstate = WEAPON_READY;
        jb_bots[0].enemy_first_seen = level.time - 1.0f;
        jb_bots[0].cur_angles[YAW] = 0.0f;
        jb_bots[0].cur_angles[PITCH] = 0.0f;
        jb_bots[0].profile.crouch_rate = 0.95f;
        jb_bots[0].profile.crouch_tap_rate = 0.95f;
        jb_bots[0].crouch_until = level.time + 2.0f;
        jb_bots[0].crouch_tap_until = level.time + 2.0f;
        g_test_low_cover_mode = 1;
        mock_trace_hook = trace_low_cover_scenario;
        memset(&ucmd, 0, sizeof(ucmd));
        JB_CombatAimAndFire(c1, &jb_bots[0], 0.1f, &ucmd);
        JB_CombatMoveModifier(c1, &jb_bots[0], 0.1f, &ucmd);
        assert(ucmd.upmove >= 0);
        mock_trace_hook = NULL;

        /* 17D: Crash Squad pre-plant roaming (extra teammates roam instead of stacking at bomb sites!) */
        c1 = setup_player(0, 1, true, CRASH_NORMAL, 460.0f, 460.0f, 24.0f);
        c2 = setup_player(1, 1, true, CRASH_NORMAL, -460.0f, -460.0f, 24.0f);
        c3 = setup_player(2, 1, true, CRASH_NORMAL, 0.0f, 0.0f, 24.0f);
        c4 = setup_player(3, 1, true, CRASH_NORMAL, 50.0f, 50.0f, 24.0f);
        jb_bots[0].goal_type = JB_GOAL_CR_HOLD_SITE; jb_bots[0].cr_target_site = 0;
        jb_bots[1].goal_type = JB_GOAL_CR_HOLD_SITE; jb_bots[1].cr_target_site = 1;
        jb_bots[2].threat_time = level.time - 1.0f;
        VectorSet(jb_bots[2].threat_pos, 300.0f, -200.0f, 24.0f);
        JB_CrashBuildSitrep(c3, &jb_bots[2], &sr);
        assert(JB_CrashSelectGoal(c3, &jb_bots[2], &sr) == true);
        assert(jb_bots[2].goal_type == JB_GOAL_HUNT || jb_bots[2].goal_type == JB_GOAL_EXPLORE || jb_bots[2].goal_type == JB_GOAL_FLANK);
        (void)c4;

        /* 17E: Running speed pacing (hurt bot / VIP / far from threats runs full speed, NOT walking everywhere!) */
        {
            vec3_t target_far = { 1200.0f, 0.0f, 24.0f };
            vec3_t wish_out;
            c3->health = 40; /* Hurt bot must NOT walk everywhere across the map! */
            jb_bots[2].enemy = NULL;
            jb_bots[2].threat_time = 0.0f;
            jb_bots[2].goal_type = JB_GOAL_EXPLORE;
            jb_bots[2].profile.move_pace = 1.0f;
            jb_bots[2].cur_angles[YAW] = 0.0f;
            memset(&ucmd, 0, sizeof(ucmd));
            JB_NavSteer(c3, &jb_bots[2], 0.1f, target_far, true, &ucmd, wish_out);
            assert(ucmd.forwardmove > 250); /* Full running speed (> 200u/s walk anim threshold)! */
        }

        printf("  17 Reload guard, dry-clip anti-ping-pong, no throwable crouch, roaming & pacing: OK!\n");
    }

    printf("\n=== TEST 18: Crusher/Squish Evasion (bom_carrier_b2) & Smooth Hill Traversal (bom_soviet_b1) ===\n");
    {
        edict_t *crusher = &mock_edicts[25];
        edict_t *walker = setup_player(1, 1, true, CRASH_NORMAL, 0.0f, 0.0f, 24.0f);
        vec3_t wish_dir = { 0.0f, 0.0f, 0.0f };
        float spd = 0.0f;

        /* 18A: Standing idle under a descending func_door -> JB_NavAvoidCrusher immediately sprints out! */
        memset(crusher, 0, sizeof(*crusher));
        crusher->inuse = true;
        crusher->classname = "func_door";
        crusher->solid = SOLID_BSP;
        crusher->movetype = MOVETYPE_PUSH;
        crusher->velocity[2] = -60.0f;
        VectorSet(crusher->absmin, -32.0f, -32.0f, 64.0f);
        VectorSet(crusher->absmax,  32.0f,  32.0f, 96.0f);
        g_test_crusher = crusher;
        mock_trace_hook = trace_crusher_and_hill;

        assert(JB_NavAvoidCrusher(walker, &jb_bots[1], wish_dir, &spd) == true);
        assert(spd >= 360.0f);
        assert(VectorLength(wish_dir) > 0.9f);

        /* 18B: Smooth downhill & uphill 27-degree hill slope (normal.z = 0.894) -> JB_NavCanWalkDirect succeeds! */
        g_test_crusher = NULL;
        {
            vec3_t hill_bot = { 0.0f, 0.0f, 24.0f };
            vec3_t hill_top = { 160.0f, 0.0f, 104.0f };
            assert(JB_NavCanWalkDirect(walker, hill_bot, hill_top) == true);
            assert(JB_NavCanWalkDirect(walker, hill_top, hill_bot) == true);
        }
        mock_trace_hook = NULL;
        printf("  18 Overhead crusher evasion & uphill/downhill smooth hill traversal: OK!\n");
    }

    printf("\n=== TEST 19: Partnered Flanking Duo Pairing, Off-Axis Route & VIP/Bomber Exclusions ===\n");
    {
        static jb_node_t flank_nodes[18];
        int ni;
        edict_t *f_bomber, *f_lead, *f_buddy, *f_anchor, *f_vip, *f_guard;
        vec3_t primary_tgt = { 800.0f, 0.0f, 24.0f };

        memset(flank_nodes, 0, sizeof(flank_nodes));
        jb_nav.nodes = flank_nodes;
        jb_nav.num_nodes = 18;
        jb_nav.loaded_nod = true;
        /* Main lane (y=0) + North flank corridor (y=+420) + South flank corridor (y=-420) */
        for (ni = 0; ni < 6; ni++)
        {
            VectorSet(flank_nodes[ni].origin, (float)(ni * 160), 0.0f, 24.0f);
            flank_nodes[ni].num_edges = 2;
            VectorSet(flank_nodes[6 + ni].origin, (float)(ni * 160), 420.0f, 24.0f);
            flank_nodes[6 + ni].num_edges = 2;
            VectorSet(flank_nodes[12 + ni].origin, (float)(ni * 160), -420.0f, 24.0f);
            flank_nodes[12 + ni].num_edges = 2;
        }

        level.crash_gametype = BOMB_MAP;
        level.bomb_activated = 0;
        level.time = 300.0f;
        JB_CrashOnRoundStart();

        /* Clear slots 0..7 */
        for (ni = 0; ni < 8; ni++)
        {
            mock_edicts[1 + ni].inuse = false;
            jb_bots[ni].active = false;
        }
        f_bomber = setup_player(0, 2, true, CRASH_BOMBHOLDER, 40.0f, 0.0f, 24.0f);
        f_lead   = setup_player(1, 2, true, CRASH_NORMAL, 80.0f, 20.0f, 24.0f);
        f_buddy  = setup_player(2, 2, true, CRASH_NORMAL, 140.0f, -20.0f, 24.0f);
        f_anchor = setup_player(3, 2, true, CRASH_NORMAL, 100.0f, 60.0f, 24.0f);
        jb_bots[3].goal_type = JB_GOAL_CR_HOLD_SITE; /* Anchoring a site -> MUST NOT be pulled! */

        assert(JB_TryAssignFlankDuo(f_lead, &jb_bots[1], primary_tgt, 20.0f) == true);
        assert(jb_bots[1].goal_type == JB_GOAL_FLANK);
        /* Paired symmetrically with f_buddy (slot 2), NEVER with bomber (slot 0) or site anchor (slot 3)! */
        assert(jb_bots[1].flank_partner == 2);
        assert(jb_bots[2].flank_partner == 1);
        assert(jb_bots[2].goal_type == JB_GOAL_FLANK);
        assert(jb_bots[0].flank_partner == -1);
        assert(jb_bots[3].flank_partner == -1);
        /* Both share exact same off-axis flank waypoint away from main y=0 corridor! */
        assert(fabsf(jb_bots[1].flank_wp[1]) >= 180.0f);
        assert(jb_cr_dist3d(jb_bots[1].flank_wp, jb_bots[2].flank_wp) < 1.0f);
        assert(jb_cr_dist3d(jb_bots[1].flank_target, primary_tgt) < 1.0f);

        /* Partner reaches flank_wp -> BOTH partners advance synchronously onto primary flank_target! */
        VectorCopy(jb_bots[2].flank_wp, f_buddy->s.origin);
        assert(JB_StepFlankGoal(f_buddy, &jb_bots[2]) == true);
        assert(jb_bots[2].flank_reached_wp == true);
        assert(jb_bots[1].flank_reached_wp == true);
        assert(jb_cr_dist3d(jb_bots[1].goal_pos, primary_tgt) < 1.0f);

        /* Partner dies -> lead gracefully clears flank_partner and continues solo to flank_target! */
        f_buddy->health = 0;
        f_buddy->deadflag = DEAD_DEAD;
        f_buddy->playing_ingame = FALSE;
        assert(JB_StepFlankGoal(f_lead, &jb_bots[1]) == true);
        assert(jb_bots[1].flank_partner == -1);

        /* Lead arrives at flank_target -> flank cleanly completes! */
        VectorCopy(primary_tgt, f_lead->s.origin);
        assert(JB_StepFlankGoal(f_lead, &jb_bots[1]) == false);

        /* VIP MUST NEVER be recruited as a flank partner! */
        f_vip   = setup_player(4, 1, true, CRASH_VIP, 60.0f, 0.0f, 24.0f);
        f_guard = setup_player(5, 1, true, CRASH_NORMAL, 90.0f, 10.0f, 24.0f);
        assert(JB_TryAssignFlankDuo(f_guard, &jb_bots[5], primary_tgt, 20.0f) == true);
        assert(jb_bots[5].flank_partner == -1);
        assert(jb_bots[4].flank_partner == -1);
        (void)f_bomber; (void)f_anchor; (void)f_vip;

        jb_nav.nodes = NULL;
        jb_nav.num_nodes = 0;
        printf("  19 Partnered flanking duo pairing, off-axis route, sync pivot & VIP/bomber exclusions: OK!\n");
    }

    printf("\n=== TEST 20: Admin jb_explore_pacifist Mode (Pacifism, 3D Anti-Clumping, Crawl/Jump/Crouch Edge) ===\n");
    {
        static jb_node_t pac_nodes[10];
        int ni, n0, n1, n2, plen;
        int path_out[16];
        edict_t *p0, *p1, *p2, *pe;
        vec3_t wish_out;

        cvar_explore_pacifist.value = 1.0f;
        assert(JB_IsExplorePacifist() == true);

        level.crash_gametype = BOMB_MAP;
        level.bomb_activated = 0;
        level.time = 350.0f;
        JB_CrashOnRoundStart();
        for (ni = 0; ni < 8; ni++)
        {
            mock_edicts[1 + ni].inuse = false;
            jb_bots[ni].active = false;
        }

        /* 20A: Total pacifism — zero targeting, zero firing, zero grenades/molotovs, zero objective camping/planting */
        p0 = setup_player(0, 1, true, CRASH_NORMAL, 0.0f, 0.0f, 24.0f);
        p1 = setup_player(1, 1, true, CRASH_NORMAL, 40.0f, 0.0f, 24.0f);
        p2 = setup_player(2, 1, true, CRASH_NORMAL, 80.0f, 0.0f, 24.0f);
        pe = setup_player(3, 2, true, CRASH_BOMBHOLDER, 180.0f, 0.0f, 24.0f);
        it = FindItem("m4a1"); p0->client->pers.inventory[ITEM_INDEX(it)] = 1;
        it = FindItem("m4a1Ammo"); p0->client->pers.inventory[ITEM_INDEX(it)] = 48;
        p0->client->pers.weapon = FindItem("m4a1");
        p0->client->pers.weapon_clip[QweryClipIndex(FindItem("m4a1"))] = 24;
        p0->client->weaponstate = WEAPON_READY;
        it = FindItem("molotov"); p0->client->pers.inventory[ITEM_INDEX(it)] = 1;

        JB_CombatUpdateTarget(p0, &jb_bots[0], 0.1f);
        assert(jb_bots[0].enemy == NULL);
        jb_bots[0].enemy = pe;
        jb_bots[0].enemy_lost_time = 0.0f;
        jb_bots[0].enemy_first_seen = level.time - 1.0f;
        memset(&ucmd, 0, sizeof(ucmd));
        ucmd.buttons = BUTTON_ATTACK;
        JB_CombatAimAndFire(p0, &jb_bots[0], 0.1f, &ucmd);
        assert((ucmd.buttons & BUTTON_ATTACK) == 0);
        JB_CrashSelectWeapon(p0, &jb_bots[0], 220.0f);
        assert(p0->client->pers.weapon == FindItem("m4a1")); /* Never switches to molotov/grenade! */
        JB_CrashBuildSitrep(pe, &jb_bots[3], &sr);
        assert(JB_CrashSelectGoal(pe, &jb_bots[3], &sr) == false);
        memset(&ucmd, 0, sizeof(ucmd));
        assert(JB_CrashApplyObjectiveControls(pe, &jb_bots[3], &sr, 0.1f, &ucmd) == false);
        jb_bots[0].enemy = NULL;

        /* 20B: Anti-clumping 3D map-wide spread across distinct unvisited/ladder/elevated nodes */
        memset(pac_nodes, 0, sizeof(pac_nodes));
        jb_nav.nodes = pac_nodes;
        jb_nav.num_nodes = 6;
        VectorSet(pac_nodes[0].origin,    0.0f,    0.0f,  24.0f); pac_nodes[0].num_edges = 2; pac_nodes[0].visits = 5;
        VectorSet(pac_nodes[1].origin,  900.0f,    0.0f,  24.0f); pac_nodes[1].num_edges = 1; pac_nodes[1].visits = 0;
        VectorSet(pac_nodes[2].origin, -900.0f,    0.0f, 160.0f); pac_nodes[2].num_edges = 1; pac_nodes[2].visits = 0; pac_nodes[2].type = JB_NODE_LADDER;
        VectorSet(pac_nodes[3].origin,    0.0f,  950.0f, 140.0f); pac_nodes[3].num_edges = 1; pac_nodes[3].visits = 0;
        VectorSet(pac_nodes[4].origin,    0.0f, -950.0f,  24.0f); pac_nodes[4].num_edges = 1; pac_nodes[4].visits = 0;
        VectorSet(pac_nodes[5].origin,  500.0f,  500.0f, 180.0f); pac_nodes[5].num_edges = 2; pac_nodes[5].visits = 0; pac_nodes[5].type = JB_NODE_JUMP;

        n0 = JB_NavPickExplorationNode(p0, &jb_bots[0]);
        assert(n0 > 0);
        VectorCopy(pac_nodes[n0].origin, jb_bots[0].goal_pos);
        n1 = JB_NavPickExplorationNode(p1, &jb_bots[1]);
        assert(n1 > 0 && n1 != n0);
        VectorCopy(pac_nodes[n1].origin, jb_bots[1].goal_pos);
        n2 = JB_NavPickExplorationNode(p2, &jb_bots[2]);
        assert(n2 > 0 && n2 != n0 && n2 != n1);

        /* 20C: Active crawling (low duct -> upmove == -400), jumping (34u crate -> upmove > 0), and JB_EDGE_CROUCH A* */
        jb_bots[0].profile.move_pace = 1.0f;
        jb_bots[0].cur_angles[YAW] = 0.0f;
        jb_bots[0].jump_cooldown = 0.0f;
        jb_bots[0].crouch_until = 0.0f;
        jb_bots[0].path_len = 0;
        {
            vec3_t ahead_tgt = { 160.0f, 0.0f, 24.0f };
            g_test_pacifist_geom = 1; /* Low crouch duct */
            mock_trace_hook = trace_pacifist_duct_and_crate;
            memset(&ucmd, 0, sizeof(ucmd));
            JB_NavSteer(p0, &jb_bots[0], 0.1f, ahead_tgt, true, &ucmd, wish_out);
            assert(ucmd.upmove == -400);

            g_test_pacifist_geom = 2; /* Jumpable 34u crate */
            jb_bots[0].crouch_until = 0.0f;
            jb_bots[0].jump_cooldown = 0.0f;
            memset(&ucmd, 0, sizeof(ucmd));
            JB_NavSteer(p0, &jb_bots[0], 0.1f, ahead_tgt, true, &ucmd, wish_out);
            assert(ucmd.upmove > 0);
            mock_trace_hook = NULL;
            g_test_pacifist_geom = 0;
        }

        /* JB_EDGE_CROUCH routing preference in A* + automatic crouch along JB_EDGE_CROUCH path edge:
         * Direct crouch edge = 180u vs walk detour = 160u:
         *   - Normal play (pacifist=0): 180*1.12=201.6 > 160 -> takes walk detour (plen=2: [2, 1])!
         *   - Pacifist mode (pacifist=1): 180*0.72=129.6 < 160 -> takes JB_EDGE_CROUCH duct (plen=1: [1])! */
        memset(pac_nodes, 0, sizeof(pac_nodes));
        jb_nav.num_nodes = 3;
        VectorSet(pac_nodes[0].origin,   0.0f,  0.0f, 24.0f);
        VectorSet(pac_nodes[1].origin, 120.0f,  0.0f, 24.0f);
        VectorSet(pac_nodes[2].origin,  60.0f, 52.0f, 24.0f);
        pac_nodes[0].edges[0].to = 1; pac_nodes[0].edges[0].dist = 180.0f; pac_nodes[0].edges[0].move_type = JB_EDGE_CROUCH;
        pac_nodes[0].edges[1].to = 2; pac_nodes[0].edges[1].dist =  80.0f; pac_nodes[0].edges[1].move_type = JB_EDGE_WALK;
        pac_nodes[0].num_edges = 2;
        pac_nodes[2].edges[0].to = 1; pac_nodes[2].edges[0].dist =  80.0f; pac_nodes[2].edges[0].move_type = JB_EDGE_WALK;
        pac_nodes[2].num_edges = 1;

        cvar_explore_pacifist.value = 0.0f;
        plen = JB_NavFindPath(&jb_bots[0], 0, 1, path_out, 16);
        assert(plen == 2 && path_out[0] == 2 && path_out[1] == 1);

        cvar_explore_pacifist.value = 1.0f;
        plen = JB_NavFindPath(&jb_bots[0], 0, 1, path_out, 16);
        assert(plen == 1 && path_out[0] == 1);

        jb_bots[0].path[0] = 1;
        jb_bots[0].path_len = 1; jb_bots[0].path_idx = 0; jb_bots[0].prev_node = 0;
        jb_bots[0].crouch_until = 0.0f;
        memset(&ucmd, 0, sizeof(ucmd));
        JB_NavSteer(p0, &jb_bots[0], 0.1f, pac_nodes[1].origin, true, &ucmd, wish_out);
        assert(ucmd.upmove == -400);

        jb_nav.nodes = NULL;
        jb_nav.num_nodes = 0;
        cvar_explore_pacifist.value = 0.0f;
        assert(JB_IsExplorePacifist() == false);
        printf("  20 jb_explore_pacifist pacifism, anti-clumping spread, crawl/jump & JB_EDGE_CROUCH: OK!\n");
    }

    printf("\n=== TEST 21: Fair Spawn-Distance Earshot Round-Start Sprint Timing (Small vs Large Map) ===\n");
    {
        edict_t *t1_sp, *t2_sp, *b_ent, *silent_enemy;
        vec3_t wish_out, ahead_tgt;

        /* 21A: Small map (spawn distance 700u -> (700 - 520) / 320 = 0.5625s safe sprint window) */
        memset(mock_edicts, 0, sizeof(mock_edicts));
        memset(&jb_nav, 0, sizeof(jb_nav));
        memset(&level, 0, sizeof(level));
        globals.num_edicts = 48;
        level.crash_gametype = BOMB_MAP;
        level.modeset = MATCH;
        level.is_spawn = true;
        level.time = 100.0f;
        level.startframe = 900;
        level.framenum = 1000; /* Well past MATCH_HOLD_DELAY */

        t1_sp = &mock_edicts[20]; t1_sp->inuse = true; t1_sp->classname = "info_crash_start";
        VectorSet(t1_sp->s.origin, 0.0f, 0.0f, 24.0f);
        t2_sp = &mock_edicts[21]; t2_sp->inuse = true; t2_sp->classname = "info_gang_start";
        VectorSet(t2_sp->s.origin, 700.0f, 0.0f, 24.0f);

        JB_CrashLevelInit();
        JB_CrashOnRoundStart();

        b_ent = setup_player(0, 1, true, CRASH_NORMAL, 0.0f, 0.0f, 24.0f);
        jb_bots[0].profile.cr_patience = 0.85f;
        jb_bots[0].profile.bm_raid_stealth = 0.80f;
        jb_bots[0].profile.move_pace = 0.85f;
        jb_bots[0].goal_type = JB_GOAL_FLANK;
        jb_bots[0].cur_angles[YAW] = 0.0f;
        VectorSet(ahead_tgt, 400.0f, 0.0f, 24.0f);

        /* t = 0.0s: min_d = 700, feasible = 700 > 520 -> full sprint! */
        assert(fabsf(JB_CrashMinEnemySpawnDist(b_ent->s.origin, 1) - 700.0f) < 1.0f);
        assert(JB_CrashCanSprintOutOfSpawn(b_ent, &jb_bots[0]) == true);
        memset(&ucmd, 0, sizeof(ucmd));
        JB_NavSteer(b_ent, &jb_bots[0], 0.1f, ahead_tgt, true, &ucmd, wish_out);
        assert(ucmd.forwardmove >= 360);

        /* t = 0.4s: feasible = 700 - 128 = 572 > 520 -> still sprinting! */
        level.time = 100.4f;
        assert(JB_CrashCanSprintOutOfSpawn(b_ent, &jb_bots[0]) == true);

        /* t = 0.6s: feasible = 700 - 192 = 508 <= 520 -> transitions to caution / quiet walk! */
        level.time = 100.6f;
        assert(JB_CrashCanSprintOutOfSpawn(b_ent, &jb_bots[0]) == false);
        memset(&ucmd, 0, sizeof(ucmd));
        JB_NavSteer(b_ent, &jb_bots[0], 0.1f, ahead_tgt, true, &ucmd, wish_out);
        assert(ucmd.forwardmove <= 190);

        /* 21B: Large map (spawn distance 2600u -> (2600 - 520) / 320 = 6.50s safe sprint window) */
        VectorSet(t2_sp->s.origin, 2600.0f, 0.0f, 24.0f);
        level.time = 200.0f;
        JB_CrashLevelInit();
        JB_CrashOnRoundStart();
        b_ent = setup_player(0, 1, true, CRASH_NORMAL, 0.0f, 0.0f, 24.0f);
        jb_bots[0].profile.cr_patience = 0.85f;
        jb_bots[0].profile.bm_raid_stealth = 0.80f;
        jb_bots[0].profile.move_pace = 0.85f;
        jb_bots[0].goal_type = JB_GOAL_FLANK;
        jb_bots[0].cur_angles[YAW] = 0.0f;

        /* Place a SILENT enemy right nearby at x=180 WITHOUT any legitimate sensory event:
         * fair spawn-distance model MUST NOT peek at real enemy coordinates! */
        silent_enemy = setup_player(1, 2, true, CRASH_NORMAL, 180.0f, 0.0f, 24.0f);
        (void)silent_enemy;

        /* Verify MATCH_HOLD_DELAY freeze-time does NOT burn sprint window prematurely */
        level.startframe = 2000;
        level.framenum = 2020; /* 2.0s into 3.0s freeze-time */
        level.time = 202.0f;
        JB_CrashBuildSitrep(b_ent, &jb_bots[0], &sr);
        assert(JB_CrashGetRoundElapsed() == 0.0f);

        /* Freeze ends at framenum = 2030 (t = 203.0s -> elapsed = 0.0s) */
        level.framenum = 2030;
        level.time = 203.0f;
        JB_CrashBuildSitrep(b_ent, &jb_bots[0], &sr);
        assert(JB_CrashCanSprintOutOfSpawn(b_ent, &jb_bots[0]) == true);

        /* t = +6.4s after Go (level.time = 209.4s): feasible = 2600 - 2048 = 552 > 520 -> STILL full sprint! */
        level.time = 209.4f;
        assert(JB_CrashCanSprintOutOfSpawn(b_ent, &jb_bots[0]) == true);
        memset(&ucmd, 0, sizeof(ucmd));
        JB_NavSteer(b_ent, &jb_bots[0], 0.1f, ahead_tgt, true, &ucmd, wish_out);
        assert(ucmd.forwardmove >= 360);

        /* t = +6.55s after Go (level.time = 209.55s): feasible = 2600 - 2096 = 504 <= 520 -> transitions to caution! */
        level.time = 209.55f;
        assert(JB_CrashCanSprintOutOfSpawn(b_ent, &jb_bots[0]) == false);
        memset(&ucmd, 0, sizeof(ucmd));
        JB_NavSteer(b_ent, &jb_bots[0], 0.1f, ahead_tgt, true, &ucmd, wish_out);
        assert(ucmd.forwardmove <= 190);

        /* Advancing closer to enemy spawn shrinks min_enemy_spawn_dist naturally (at x=1200, t=+3.0s: 1400 - 960 = 440 <= 520) */
        level.time = 206.0f;
        b_ent->s.origin[0] = 0.0f;
        assert(JB_CrashCanSprintOutOfSpawn(b_ent, &jb_bots[0]) == true);
        b_ent->s.origin[0] = 1200.0f;
        assert(JB_CrashCanSprintOutOfSpawn(b_ent, &jb_bots[0]) == false);

        /* Genuine non-omniscient sensory event (heard gunshot / radio callout) overrides sprint immediately */
        b_ent->s.origin[0] = 0.0f;
        level.time = 204.0f;
        assert(JB_CrashCanSprintOutOfSpawn(b_ent, &jb_bots[0]) == true);
        jb_bots[0].threat_time = level.time;
        assert(JB_CrashCanSprintOutOfSpawn(b_ent, &jb_bots[0]) == false);
        jb_bots[0].threat_time = 0.0f;
        assert(JB_CrashCanSprintOutOfSpawn(b_ent, &jb_bots[0]) == true);

        /* Verify crash_round_hold=0 switches bot move-start tracking dynamically to 10 frames (1.0s) */
        cvar_crash_round_hold.value = 0.0f;
        level.time = 300.0f;
        JB_CrashOnRoundStart();
        level.startframe = 3000;
        level.framenum = 3009;
        level.time = 300.9f;
        JB_CrashBuildSitrep(b_ent, &jb_bots[0], &sr);
        assert(JB_CrashGetRoundElapsed() == 0.0f);
        level.framenum = 3010;
        level.time = 301.0f;
        JB_CrashBuildSitrep(b_ent, &jb_bots[0], &sr);
        assert(JB_CrashCanSprintOutOfSpawn(b_ent, &jb_bots[0]) == true);
        level.time = 302.0f;
        assert(fabsf(JB_CrashGetRoundElapsed() - 1.0f) < 0.05f);
        cvar_crash_round_hold.value = 1.0f;

        printf("  21 Fair spawn-distance earshot sprint timing (small 700u, large 2600u, no-peek, freeze-hold 3s/1s, sensory): OK!\n");
    }

    printf("\n=== TEST 22: jb_crash_bot_vip & jb_crash_bot_bomb Selection Rules ===\n");
    {
        edict_t *t1_b0, *t1_b1, *t1_h, *t2_b0, *t2_b1, *t2_h;
        int r, bot_vip_picks, hum_vip_picks, bot_bomb_picks, hum_bomb_picks;

        memset(mock_edicts, 0, sizeof(mock_edicts));
        memset(&level, 0, sizeof(level));
        cvar_maxclients.value = 8.0f;

        /* 22A: jb_crash_bot_vip = 0 with 1 human + 2 bots on Team 1 -> NEVER picks a bot! */
        t1_b0 = setup_player(0, 1, true,  CRASH_NORMAL, 0.0f, 0.0f, 24.0f);
        t1_b1 = setup_player(1, 1, true,  CRASH_NORMAL, 40.0f, 0.0f, 24.0f);
        t1_h  = setup_player(2, 1, false, CRASH_NORMAL, 80.0f, 0.0f, 24.0f);
        cvar_jb_crash_bot_vip.value = 0.0f;
        for (r = 0; r < 5; r++)
        {
            Assign_VIP();
            assert(t1_h->crashType == CRASH_VIP);
            assert(t1_b0->crashType == CRASH_NORMAL);
            assert(t1_b1->crashType == CRASH_NORMAL);
        }

        /* 22B: jb_crash_bot_vip = 1 with 1 human + 2 bots on Team 1 -> allows bots AND rotates cleanly! */
        t1_b0->pastVIP = FALSE; t1_b1->pastVIP = FALSE; t1_h->pastVIP = FALSE;
        cvar_jb_crash_bot_vip.value = 1.0f;
        bot_vip_picks = 0; hum_vip_picks = 0;
        for (r = 0; r < 3; r++)
        {
            Assign_VIP();
            if (t1_b0->crashType == CRASH_VIP || t1_b1->crashType == CRASH_VIP) bot_vip_picks++;
            if (t1_h->crashType == CRASH_VIP) hum_vip_picks++;
        }
        assert(bot_vip_picks == 2 && hum_vip_picks == 1);

        /* 22C: jb_crash_bot_vip = 0 with ZERO humans on Team 1 -> ignores cvar & picks bots so round has a VIP! */
        t1_h->inuse = false;
        t1_b0->pastVIP = FALSE; t1_b1->pastVIP = FALSE;
        cvar_jb_crash_bot_vip.value = 0.0f;
        Assign_VIP();
        assert(t1_b0->crashType == CRASH_VIP && t1_b1->crashType == CRASH_NORMAL);
        Assign_VIP();
        assert(t1_b1->crashType == CRASH_VIP && t1_b0->crashType == CRASH_NORMAL);

        /* 22D: jb_crash_bot_bomb = 0 with 1 human + 2 bots on Team 2 -> NEVER picks a bot! */
        t2_b0 = setup_player(3, 2, true,  CRASH_NORMAL, 500.0f, 0.0f, 24.0f);
        t2_b1 = setup_player(4, 2, true,  CRASH_NORMAL, 540.0f, 0.0f, 24.0f);
        t2_h  = setup_player(5, 2, false, CRASH_NORMAL, 580.0f, 0.0f, 24.0f);
        cvar_jb_crash_bot_bomb.value = 0.0f;
        for (r = 0; r < 5; r++)
        {
            Assign_BOMBHOLDER();
            assert(t2_h->crashType == CRASH_BOMBHOLDER);
            assert(t2_b0->crashType == CRASH_NORMAL);
            assert(t2_b1->crashType == CRASH_NORMAL);
        }

        /* 22E: jb_crash_bot_bomb = 1 with 1 human + 2 bots on Team 2 -> allows bots AND rotates cleanly! */
        t2_b0->pastVIP = FALSE; t2_b1->pastVIP = FALSE; t2_h->pastVIP = FALSE;
        cvar_jb_crash_bot_bomb.value = 1.0f;
        bot_bomb_picks = 0; hum_bomb_picks = 0;
        for (r = 0; r < 3; r++)
        {
            Assign_BOMBHOLDER();
            if (t2_b0->crashType == CRASH_BOMBHOLDER || t2_b1->crashType == CRASH_BOMBHOLDER) bot_bomb_picks++;
            if (t2_h->crashType == CRASH_BOMBHOLDER) hum_bomb_picks++;
        }
        assert(bot_bomb_picks == 2 && hum_bomb_picks == 1);

        /* 22F: jb_crash_bot_bomb = 0 with ZERO humans on Team 2 -> ignores cvar & picks bots so round has a bomber! */
        t2_h->inuse = false;
        t2_b0->pastVIP = FALSE; t2_b1->pastVIP = FALSE;
        cvar_jb_crash_bot_bomb.value = 0.0f;
        Assign_BOMBHOLDER();
        assert(t2_b0->crashType == CRASH_BOMBHOLDER && t2_b1->crashType == CRASH_NORMAL);
        Assign_BOMBHOLDER();
        assert(t2_b1->crashType == CRASH_BOMBHOLDER && t2_b0->crashType == CRASH_NORMAL);

        printf("  22 jb_crash_bot_vip & jb_crash_bot_bomb (0/1 with humans & 0-human fallback): OK!\n");
    }

    printf("\n=== TEST 32: vip_felicity_ext_b6.bsp Exact func_explosive Barriers (ent#8 Floor Grill & ent#702 Duct Grate) ===\n");
    {
        static jb_node_t fel_nodes[4];
        edict_t *mb, *ent8, *ent702, *found_ent = NULL;
        vec3_t steer_dir, aim_ctr, eye, dir_b, ang_b;
        int t;

        memset(mock_edicts, 0, sizeof(mock_edicts));
        memset(&jb_nav, 0, sizeof(jb_nav));
        memset(&level, 0, sizeof(level));
        globals.num_edicts = 48;
        level.crash_gametype = VIP_MAP;
        level.time = 400.0f;

        /* Exact extracted BSP brush bounds from vip_felicity_ext_b6.bsp */
        ent8 = &mock_edicts[20];
        ent8->inuse = true;
        ent8->classname = "func_explosive";
        ent8->solid = SOLID_BSP;
        ent8->takedamage = DAMAGE_YES;
        ent8->health = 1;
        ent8->dmg = 0;
        VectorSet(ent8->absmin, -807.0f, 1080.0f, 599.0f);
        VectorSet(ent8->absmax, -754.0f, 1133.0f, 603.0f);

        ent702 = &mock_edicts[21];
        ent702->inuse = true;
        ent702->classname = "func_explosive";
        ent702->solid = SOLID_BSP;
        ent702->takedamage = DAMAGE_YES;
        ent702->health = 10;
        ent702->dmg = 0;
        VectorSet(ent702->absmin, -698.0f, 1186.0f, 592.0f);
        VectorSet(ent702->absmax, -653.0f, 1190.0f, 692.0f);

        g_fel_ent8 = ent8;
        g_fel_ent702 = ent702;
        g_fel_ent8_pure_alpha = false;
        mock_trace_hook = trace_vip_felicity_exact;

        /* Exact live .jbk nodes from vip_felicity_ext_b6.jbk: N149 above ent#8 -> N144 bathroom floor below */
        memset(fel_nodes, 0, sizeof(fel_nodes));
        VectorSet(fel_nodes[0].origin, -764.8f, 1132.4f, 627.1f); /* N149 */
        VectorSet(fel_nodes[1].origin, -776.2f, 1116.9f, 423.1f); /* N144 drop target */
        VectorSet(fel_nodes[2].origin, -679.9f, 1193.0f, 616.1f); /* N259 front of ent#702 */
        VectorSet(fel_nodes[3].origin, -679.9f, 1149.1f, 423.1f); /* N260 behind ent#702 */
        jb_nav.nodes = fel_nodes;
        jb_nav.num_nodes = 4;

        /* 32A: Bot standing dead-center ON horizontal floor grill ent#8 with ZERO horizontal steer_dir! */
        mb = setup_player(0, 2, true, CRASH_NORMAL, -780.5f, 1106.5f, 627.1f);
        mb->groundentity = ent8;
        jb_bots[0].path[0] = 1; jb_bots[0].path_len = 1; jb_bots[0].path_idx = 0;
        VectorCopy(fel_nodes[1].origin, jb_bots[0].goal_pos);
        VectorClear(steer_dir);

        assert(JB_NavFindBlockingBreakableEx(mb, &jb_bots[0], steer_dir, NULL, &found_ent, aim_ctr) == true);
        assert(found_ent == ent8);
        assert(aim_ctr[0] >= -807.0f && aim_ctr[0] <= -754.0f);
        assert(aim_ctr[1] >= 1080.0f && aim_ctr[1] <= 1133.0f);
        assert(fabsf(aim_ctr[2] - 601.0f) <= 6.0f);

        /* Pure CONTENTS_ALPHA grill + Crash Round 2+ negative overkill health (-34) STILL detected! */
        g_fel_ent8_pure_alpha = true;
        ent8->health = -34;
        found_ent = NULL;
        assert(JB_NavFindBlockingBreakableEx(mb, &jb_bots[0], steer_dir, NULL, &found_ent, aim_ctr) == true);
        assert(found_ent == ent8);

        /* Verify steep downward aim pitch (>78 deg old clamp, >55 deg old gaze clamp!) reaches ent#8 underfoot! */
        VectorCopy(mb->s.origin, eye); eye[2] += 22.0f;
        VectorSubtract(aim_ctr, eye, dir_b);
        vectoangles(dir_b, ang_b);
        while (ang_b[PITCH] > 180.0f) ang_b[PITCH] -= 360.0f;
        assert(ang_b[PITCH] >= 80.0f); /* Straight-down floor grill requires >= 80 deg pitch! */
        VectorSet(jb_bots[0].cur_angles, 0.0f, 0.0f, 0.0f);
        VectorSet(jb_bots[0].ideal_angles, ang_b[PITCH] > 86.0f ? 86.0f : ang_b[PITCH], ang_b[YAW], 0.0f);
        for (t = 0; t < 10; t++)
            JB_SmoothAnglesEx(&jb_bots[0], 0.1f, JB_GAZE_COMBAT, 600.0f);
        assert(jb_bots[0].cur_angles[PITCH] >= 82.0f); /* Cleared both old +55 and +78 clamps! */

        /* Also works from N149 lip (-764.8, 1132.4, 627.1) NOT standing directly on ent#8 (groundentity = world)! */
        VectorSet(mb->s.origin, -764.8f, 1132.4f, 627.1f);
        mb->groundentity = g_test_world;
        VectorSet(steer_dir, -0.59f, -0.80f, 0.0f);
        found_ent = NULL;
        assert(JB_NavFindBlockingBreakableEx(mb, &jb_bots[0], steer_dir, NULL, &found_ent, aim_ctr) == true);
        assert(found_ent == ent8);

        /* Broken ent#8 (SOLID_NOT + DAMAGE_NO) is cleanly ignored */
        ent8->solid = SOLID_NOT;
        ent8->takedamage = DAMAGE_NO;
        assert(JB_NavFindBlockingBreakableEx(mb, &jb_bots[0], steer_dir, NULL, &found_ent, aim_ctr) == false);

        /* 32B: Framed vertical duct grate ent#702 from N259 AND oblique angle (-642, 1216, 616) in Round 1 & Round 2+! */
        VectorSet(mb->s.origin, -642.0f, 1216.0f, 616.0f);
        mb->groundentity = g_test_world;
        jb_bots[0].path[0] = 3; jb_bots[0].path_len = 1; jb_bots[0].path_idx = 0;
        VectorCopy(fel_nodes[3].origin, jb_bots[0].goal_pos);
        VectorSet(steer_dir, -0.49f, -0.87f, 0.0f);

        ent702->health = 10;
        found_ent = NULL;
        assert(JB_NavFindBlockingBreakableEx(mb, &jb_bots[0], steer_dir, NULL, &found_ent, aim_ctr) == true);
        assert(found_ent == ent702);
        {
            trace_t tr_los;
            VectorCopy(mb->s.origin, eye); eye[2] += 22.0f;
            tr_los = gi.trace(eye, vec3_origin, vec3_origin, aim_ctr, mb, MASK_SHOT | MASK_ALPHA);
            assert(tr_los.ent == ent702); /* Clear inset aim point avoids flanking solid duct trim! */
        }
        ent702->health = -25; /* Round 2+ respawned negative overkill health! */
        found_ent = NULL;
        assert(JB_NavFindBlockingBreakableEx(mb, &jb_bots[0], steer_dir, NULL, &found_ent, aim_ctr) == true);
        assert(found_ent == ent702);

        g_fel_ent8 = NULL;
        g_fel_ent702 = NULL;
        g_fel_ent8_pure_alpha = false;
        mock_trace_hook = NULL;
        jb_nav.nodes = NULL;
        jb_nav.num_nodes = 0;
        printf("  32 vip_felicity_ext_b6 ent#8 floor grill (pure ALPHA, 85deg pitch, R2 health<0) & ent#702 framed duct grate: OK!\n");
    }

    printf("\n=== TEST 33: bom_550hope.bsp Exact HatchBasement Ladder #3 (b#1527) Closed-Loop Climb & Guardrail Dismount ===\n");
    {
        static jb_node_t hope_nodes[6];
        edict_t *lb;
        vec3_t wish_out, lad_dir;
        jb_ladder_info_t lp;
        int tick;
        qboolean reached_top = false, exited_hatch = false, fell_back = false;

        memset(mock_edicts, 0, sizeof(mock_edicts));
        memset(&jb_nav, 0, sizeof(jb_nav));
        memset(&level, 0, sizeof(level));
        globals.num_edicts = 48;
        level.crash_gametype = BOMB_MAP;
        level.time = 500.0f;
        mock_trace_hook = trace_bom_550hope_ladder;

        /* Exact real .jbk ladder nodes from vps_bom_550hope.jbk (including off-center N374 and direct N371->N370 over hatch hole!) */
        memset(hope_nodes, 0, sizeof(hope_nodes));
        VectorSet(hope_nodes[0].origin, -718.0f, 406.0f, -264.0f); hope_nodes[0].type = JB_NODE_WALK;   /* Basement approach */
        VectorSet(hope_nodes[1].origin, -730.0f, 421.0f, -153.0f); hope_nodes[1].type = JB_NODE_LADDER; /* Real off-center N374! */
        VectorSet(hope_nodes[2].origin, -704.0f, 437.0f,  -70.0f); hope_nodes[2].type = JB_NODE_LADDER; /* Mid-shaft N373 */
        VectorSet(hope_nodes[3].origin, -704.0f, 437.0f,   24.0f); hope_nodes[3].type = JB_NODE_LADDER; /* Top N371 */
        VectorSet(hope_nodes[4].origin, -702.0f, 296.0f,   24.0f); hope_nodes[4].type = JB_NODE_WALK;   /* Street N370 (direct across hole!) */
        jb_nav.nodes = hope_nodes;
        jb_nav.num_nodes = 5;

        /* 33A: Approaching floating ladder (Z=-224, 64u off floor) MUST NOT trigger auto-crouch crawl-under! */
        lb = setup_player(0, 1, true, CRASH_NORMAL, -704.0f, 404.0f, -264.0f);
        jb_bots[0].cur_angles[YAW] = 90.0f;
        jb_bots[0].path[0] = 1; jb_bots[0].path[1] = 2; jb_bots[0].path[2] = 3; jb_bots[0].path[3] = 4;
        jb_bots[0].path_len = 4; jb_bots[0].path_idx = 0;
        VectorCopy(hope_nodes[4].origin, jb_bots[0].goal_pos);
        memset(&ucmd, 0, sizeof(ucmd));
        JB_NavSteer(lb, &jb_bots[0], 0.1f, hope_nodes[1].origin, true, &ucmd, wish_out);
        assert(ucmd.upmove >= 0); /* NEVER ducks under the 64u floating ladder! */

        /* 33B: Off-center West edge (-732, 437, -264) MUST pick broad +Y face (0,1,0) over 1u +X razor edge, with East lat_corr! */
        VectorSet(lb->s.origin, -732.0f, 437.0f, -264.0f);
        assert(jb_probe_ladder_info(lb, true, &lp) == true);
        assert(lp.ladder_dir[1] > 0.9f && fabsf(lp.ladder_dir[0]) < 0.1f); /* Broad +Y face, NOT 1u +X side edge! */
        assert(lp.thin_side_only == false);
        /* tang = (-ldir.y, ldir.x) = (-1, 0) West -> tang * lat_corr must push +X East toward ladder center X=-704! */
        assert((-lp.ladder_dir[1] * lp.lat_corr) > 0.25f);

        /* 33C: Full closed-loop 10Hz Kingpin Pmove climb from basement (-718, 406, -264) through off-center N374,
         * top blocked-North-guardrail side-dismount onto 4u rim, and shaft-avoiding exit South to street N370! */
        lb = setup_player(0, 1, true, CRASH_NORMAL, -718.0f, 406.0f, -264.0f);
        jb_bots[0].cur_angles[YAW] = 90.0f;
        jb_bots[0].cur_angles[PITCH] = 0.0f;
        jb_bots[0].path[0] = 1; jb_bots[0].path[1] = 2; jb_bots[0].path[2] = 3; jb_bots[0].path[3] = 4;
        jb_bots[0].path_len = 4; jb_bots[0].path_idx = 0;
        VectorCopy(hope_nodes[4].origin, jb_bots[0].goal_pos);

        for (tick = 0; tick < 160; tick++)
        {
            vec3_t cur_wp;
            int wp_idx = jb_bots[0].path[jb_bots[0].path_idx];
            qboolean on_lad_pm = false;
            float turn_spd;
            int gmode;

            level.time += 0.1f;
            VectorCopy(hope_nodes[wp_idx].origin, cur_wp);

            /* Match jb_brain.c waypoint advancement (including off-center ladder node pass-through!) */
            while (jb_bots[0].path_idx < jb_bots[0].path_len - 1)
            {
                int ni = jb_bots[0].path[jb_bots[0].path_idx];
                float dx = hope_nodes[ni].origin[0] - lb->s.origin[0];
                float dy = hope_nodes[ni].origin[1] - lb->s.origin[1];
                float dz = hope_nodes[ni].origin[2] - lb->s.origin[2];
                float d2d = sqrtf(dx * dx + dy * dy);
                qboolean is_lad = (hope_nodes[ni].type == JB_NODE_LADDER) ? true : false;
                qboolean on_lad_recent = (jb_bots[0].ladder_time > 0.0f && (level.time - jb_bots[0].ladder_time) <= 0.25f) ? true : false;
                float r2d = (is_lad && on_lad_recent) ? 44.0f : 34.0f;
                float rz  = is_lad ? 26.0f : 52.0f;
                qboolean passed_lad_z = false;
                if (is_lad && on_lad_recent && d2d < 64.0f)
                {
                    int nnext = jb_bots[0].path[jb_bots[0].path_idx + 1];
                    float nz = hope_nodes[nnext].origin[2];
                    if (nz > hope_nodes[ni].origin[2] + 8.0f && lb->s.origin[2] >= hope_nodes[ni].origin[2] - 12.0f)
                        passed_lad_z = true;
                    else if (fabsf(nz - hope_nodes[ni].origin[2]) <= 36.0f && lb->s.origin[2] >= hope_nodes[ni].origin[2] - 6.0f)
                        passed_lad_z = true;
                }
                if ((d2d < r2d && fabsf(dz) < rz) || passed_lad_z)
                {
                    jb_bots[0].prev_node = ni;
                    jb_bots[0].path_idx++;
                    VectorCopy(hope_nodes[jb_bots[0].path[jb_bots[0].path_idx]].origin, cur_wp);
                }
                else
                    break;
            }

            memset(&ucmd, 0, sizeof(ucmd));
            JB_NavSteer(lb, &jb_bots[0], 0.1f, cur_wp, true, &ucmd, wish_out);

            /* Match jb_update_gaze speed mode: JB_GAZE_COMBAT on active ladder, JB_GAZE_ALERT during ladder approach/grace */
            if (jb_bots[0].ladder_time > 0.0f && (level.time - jb_bots[0].ladder_time) <= 0.05f)
            {
                gmode = JB_GAZE_COMBAT;
                turn_spd = 520.0f;
            }
            else
            {
                float wy = JB_AngleMod(vectoyaw(wish_out));
                jb_bots[0].ideal_angles[YAW] = wy;
                jb_bots[0].ideal_angles[PITCH] = 0.0f;
                gmode = JB_GAZE_ALERT;
                turn_spd = 420.0f;
            }
            JB_SmoothAnglesEx(&jb_bots[0], 0.1f, gmode, turn_spd);

            /* Project world-space move intent onto current facing angles just like JB_NavSteer/ClientThink */
            sim_kp_pmove_step(lb, jb_bots[0].cur_angles, &ucmd, 0.1f, &on_lad_pm);

            if (lb->groundentity && lb->s.origin[2] >= 23.5f)
                reached_top = true;
            if (reached_top && lb->s.origin[2] < -40.0f)
                fell_back = true;
            if (reached_top && lb->groundentity && lb->s.origin[2] >= 23.5f && lb->s.origin[1] <= 340.0f)
            {
                exited_hatch = true;
                break;
            }
        }
        assert(reached_top == true);
        assert(fell_back == false); /* NEVER overshoots top or walks diagonally back into 288u hatch hole! */
        assert(exited_hatch == true);
        assert(jb_bots[0].escape_until <= level.time);

        /* 33D: Razor side-edge wrap-around (-738.5, 453.5, -264) & back-rail approach (-704, 478, -264) */
        lb = setup_player(0, 1, true, CRASH_NORMAL, -738.5f, 453.5f, -264.0f);
        jb_bots[0].cur_angles[YAW] = 0.0f;
        jb_bots[0].path[0] = 3; jb_bots[0].path_len = 1; jb_bots[0].path_idx = 0;
        memset(&ucmd, 0, sizeof(ucmd));
        JB_NavSteer(lb, &jb_bots[0], 0.1f, hope_nodes[3].origin, true, &ucmd, wish_out);
        assert(jb_probe_ladder_info(lb, true, &lp) == true && lp.thin_side_only == true);
        assert(wish_out[1] < -0.2f); /* Wraps cleanly South toward front face instead of climbing 1u edge! */
        (void)lad_dir;

        lb = setup_player(0, 1, true, CRASH_NORMAL, -700.0f, 478.0f, -264.0f);
        jb_bots[0].cur_angles[YAW] = 270.0f;
        jb_bots[0].path[0] = 1; jb_bots[0].path_len = 1; jb_bots[0].path_idx = 0;
        memset(&ucmd, 0, sizeof(ucmd));
        JB_NavSteer(lb, &jb_bots[0], 0.1f, hope_nodes[1].origin, true, &ucmd, wish_out);
        assert(fabsf(wish_out[0]) > 0.25f); /* Back-of-ladder feelers route laterally around solid back rails! */

        mock_trace_hook = NULL;
        jb_nav.nodes = NULL;
        jb_nav.num_nodes = 0;
        printf("  33 bom_550hope b#1527 floating ladder (no crawl-under, broad +Y lock, guardrail rim dismount & hole exit): OK!\n");
    }

    /* =========================================================================
     * TEST 35: Item 2 — vip_no_mercy.bsp Ladders (b#934 flush, b#950 32u parapet, b#962 no-node)
     *          Full closed-loop kpded2 (sv_easy_ladders=1, pm_airaccelerate=0) climb & top dismount!
     * ========================================================================= */
    printf("\n=== TEST 35: Item 2 — vip_no_mercy.bsp Ladders Closed-Loop kpded2 Climb & Top Dismount ===\n");
    {
        int c;
        mock_trace_hook = trace_vip_no_mercy_ladders;
        jb_nav.nodes = NULL;
        jb_nav.num_nodes = 0;

        for (c = 0; c < 3; c++)
        {
            edict_t *lb;
            vec3_t target_p, wish_out;
            int tick;
            qboolean landed_top = false, fell_off = false;
            float min_top_z = (c == 1) ? -300.0f : -492.0f;

            if (c == 0)
            {
                /* 35A: b#934 flush wall ladder facing -Y with sideways -X next target N286 (Stigma R8 failure!) */
                lb = setup_player(0, 1, true, CRASH_NORMAL, 323.0f, 922.0f, -664.0f);
                jb_bots[0].cur_angles[YAW] = 270.0f;
                VectorSet(target_p, 160.0f, 840.0f, -488.0f);
            }
            else if (c == 1)
            {
                /* 35B: b#950 32u parapet ladder facing +X with roof target 33u below parapet top (Stigma R9 failure!) */
                lb = setup_player(0, 1, true, CRASH_NORMAL, -1050.0f, -341.0f, -472.0f);
                jb_bots[0].cur_angles[YAW] = 0.0f;
                VectorSet(target_p, -920.0f, -332.0f, -296.0f);
            }
            else
            {
                /* 35C: b#962 flush wall ladder facing +Y with far sideways +X target & 0 local nodes (KORE R15 failure!) */
                lb = setup_player(0, 1, true, CRASH_NORMAL, -341.0f, -1066.0f, -664.0f);
                jb_bots[0].cur_angles[YAW] = 90.0f;
                VectorSet(target_p, 380.0f, -900.0f, -488.0f);
            }
            jb_bots[0].cur_angles[PITCH] = 0.0f;
            jb_bots[0].path_len = 0;
            jb_bots[0].path_idx = 0;
            jb_bots[0].ladder_time = 0.0f;
            jb_bots[0].ladder_was_climbing = false;
            jb_bots[0].ladder_fwd_clear = false;
            VectorCopy(target_p, jb_bots[0].goal_pos);

            for (tick = 0; tick < 140; tick++)
            {
                qboolean on_lad_pm = false;
                int gmode;
                float turn_spd;

                level.time += 0.1f;
                memset(&ucmd, 0, sizeof(ucmd));
                JB_NavSteer(lb, &jb_bots[0], 0.1f, target_p, true, &ucmd, wish_out);

                if (jb_bots[0].ladder_time > 0.0f &&
                    ((level.time - jb_bots[0].ladder_time) <= 0.10f ||
                     (!lb->groundentity && jb_bots[0].ladder_was_climbing && jb_bots[0].ladder_fwd_clear &&
                      (level.time - jb_bots[0].ladder_time) < 0.70f)))
                {
                    gmode = JB_GAZE_COMBAT;
                    turn_spd = 520.0f;
                }
                else
                {
                    jb_bots[0].ideal_angles[YAW] = JB_AngleMod(vectoyaw(wish_out));
                    jb_bots[0].ideal_angles[PITCH] = 0.0f;
                    gmode = JB_GAZE_ALERT;
                    turn_spd = 420.0f;
                }
                JB_SmoothAnglesEx(&jb_bots[0], 0.1f, gmode, turn_spd);
                sim_kpded2_pmove_step(lb, jb_bots[0].cur_angles, &ucmd, 0.1f, &on_lad_pm);

                if (lb->groundentity && lb->s.origin[2] >= min_top_z)
                {
                    if ((c == 0 && lb->s.origin[1] <= 876.0f) ||
                        (c == 1 && lb->s.origin[0] >= -990.0f) ||
                        (c == 2 && lb->s.origin[1] >= -1020.0f))
                    {
                        landed_top = true;
                        break;
                    }
                }
                if (landed_top && lb->s.origin[2] < min_top_z - 80.0f)
                    fell_off = true;
            }
            assert(landed_top == true);
            assert(fell_off == false);
        }
        mock_trace_hook = NULL;
        printf("  35 vip_no_mercy b#934 (flush+sideways), b#950 (32u parapet+low roof), b#962 (no-node+far X): OK!\n");
    }

    /* =========================================================================
     * TEST 36: Item 3 — "Hold this ground" Radio Consistency & Sustained Hold
     * ========================================================================= */
    printf("\n=== TEST 36: Item 3 — 'Hold this ground' Radio Consistency & Sustained Hold ===\n");
    {
        int k;
        edict_t *site_e = &mock_edicts[25];
        reset_world(BOMB_MAP);
        memset(site_e, 0, sizeof(*site_e));
        site_e->inuse = true;
        site_e->classname = "trigger_bomb";
        VectorSet(site_e->absmin, 600, -40, 0);
        VectorSet(site_e->absmax, 680,  40, 64);
        JB_CrashLevelInit();
        JB_CrashOnRoundStart();
        level.time = jb_cr_round_start_time + 4.0f;

        cs1 = setup_player(0, 1, true, CRASH_NORMAL, 0, 0, 24);
        cs2 = setup_player(1, 1, true, CRASH_NORMAL, 620, 0, 24);
        cm1 = setup_player(2, 2, true, CRASH_BOMBHOLDER, -500, 0, 24);
        cvar_chat.value = 1.0f;

        /* 36A: Team 1 bot pushing/escorting or still 640u away from bomb site MUST NEVER emit "hold"! */
        jb_bots[0].goal_type = JB_GOAL_CR_ESCORT_VIP;
        VectorSet(jb_bots[0].goal_pos, 640, 0, 24);
        JB_CrashBuildSitrep(cs1, &jb_bots[0], &sr);
        assert(JB_CrashCanCallHold(cs1, &jb_bots[0], &sr) == false);

        jb_bots[0].goal_type = JB_GOAL_CR_HOLD_SITE;
        VectorSet(jb_bots[0].goal_pos, 640, 0, 24); /* 640u away from site! */
        assert(JB_CrashCanCallHold(cs1, &jb_bots[0], &sr) == false);

        memset(jb_cr_radio, 0, sizeof(jb_cr_radio));
        memset(jb_cr_radio_ring, 0, sizeof(jb_cr_radio_ring));
        for (k = 0; k < 250; k++)
        {
            jb_bots[0].cr_next_radio_time = 0.0f;
            JB_CrashUpdateRadioEmit(cs1, &jb_bots[0], &sr);
            assert(jb_cr_radio[1].order != JB_CR_RADIO_HOLD);
        }
        assert(jb_cr_radio[1].order == JB_CR_RADIO_LETSGO);

        /* 36B: Team 1 anchor ALREADY on-site (<240u) CAN call "hold", locking sustained hold timer! */
        jb_bots[1].goal_type = JB_GOAL_CR_HOLD_SITE;
        jb_bots[1].cr_target_site = 0;
        VectorSet(jb_bots[1].goal_pos, 640, 0, 24);
        JB_CrashBuildSitrep(cs2, &jb_bots[1], &sr);
        assert(JB_CrashCanCallHold(cs2, &jb_bots[1], &sr) == true);

        memset(jb_cr_radio, 0, sizeof(jb_cr_radio));
        memset(jb_cr_radio_ring, 0, sizeof(jb_cr_radio_ring));
        for (k = 0; k < 400 && jb_bots[1].cr_hold_callout_until <= level.time; k++)
        {
            jb_bots[1].cr_next_radio_time = 0.0f;
            JB_CrashUpdateRadioEmit(cs2, &jb_bots[1], &sr);
        }
        assert(jb_cr_radio[1].order == JB_CR_RADIO_HOLD);
        assert(jb_bots[1].cr_hold_callout_until >= level.time + 7.5f);
        assert(jb_bots[1].anchor_hold_until == jb_bots[1].cr_hold_callout_until);

        /* Even if wanderer/roam pressure exists, bot honors its own "hold" callout instead of running off! */
        jb_bots[1].cr_is_wanderer = true;
        level.time += 1.0f;
        JB_CrashBuildSitrep(cs2, &jb_bots[1], &sr);
        assert(JB_CrashSelectGoal(cs2, &jb_bots[1], &sr) == true);
        assert(jb_bots[1].goal_type == JB_GOAL_CR_HOLD_SITE);
        assert(jb_cr_dist3d(jb_bots[1].goal_pos, jb_bots[1].cr_hold_callout_pos) < 1.0f);

        /* 36C: Urgent planted bomb with 0 defusers cleanly breaks hold commitment! */
        armed_bomb = &mock_edicts[26];
        memset(armed_bomb, 0, sizeof(*armed_bomb));
        armed_bomb->inuse = true;
        armed_bomb->classname = "weapon_bomb";
        armed_bomb->armed = true;
        armed_bomb->nextthink = level.time + 12.0f;
        VectorSet(armed_bomb->s.origin, 540, 0, 24); /* Closest to cs2 -> cs2 breaks hold to defuse! */
        level.bomb_activated = true;
        JB_CrashBuildSitrep(cs2, &jb_bots[1], &sr);
        assert(JB_CrashSelectGoal(cs2, &jb_bots[1], &sr) == true);
        assert(jb_bots[1].goal_type == JB_GOAL_CR_DEFUSE);
        assert(jb_bots[1].cr_hold_callout_until == 0.0f);
        printf("  36 'Hold this ground' blocked for pushers/far bots, sustained hold enforced & urgent-defuse override: OK!\n");
    }

    /* =========================================================================
     * TEST 37: Item 4 — Enclosed Truck (vip_imswat2) & Helicopter Rotating Doors (vip_no_mercy)
     * ========================================================================= */
    printf("\n=== TEST 37: Item 4 — Enclosed Truck Entry (vip_imswat2) & Helicopter Door/Jump (vip_no_mercy) ===\n");
    {
        /* 37A: Exact vip_imswat2.bsp truck around trigger_vip */
        jb_node_t trk_nodes[2];
        int trk_grid[2];
        vec3_t resolved_pos;
        int resolved_node = -1;
        qboolean needs_jump = false, step_ok = false, haz = false;
        edict_t *tvip = &mock_edicts[27];

        reset_world(VIP_MAP);
        memset(trk_nodes, 0, sizeof(trk_nodes));
        VectorSet(trk_nodes[0].origin, 1572.0f, -1408.0f, -112.0f); /* N106: closer to center, behind SOLID East wall! */
        trk_nodes[0].type = JB_NODE_WALK;
        VectorSet(trk_nodes[1].origin, 1480.0f, -1224.0f, -112.0f); /* N58: open North rear approach! */
        trk_nodes[1].type = JB_NODE_WALK;
        jb_nav.nodes = trk_nodes;
        jb_nav.grid_next = trk_grid;
        jb_nav.num_nodes = 2;
        VectorSet(jb_nav.bounds_min, 1000.0f, -2000.0f, -200.0f);
        VectorSet(jb_nav.bounds_max, 2000.0f, -1000.0f,  200.0f);
        jb_grid_rebuild();

        memset(tvip, 0, sizeof(*tvip));
        tvip->inuse = true;
        tvip->classname = "trigger_vip";
        VectorSet(tvip->absmin, 1424.0f, -1484.0f, -96.0f);
        VectorSet(tvip->absmax, 1520.0f, -1380.0f, -40.0f);

        mock_trace_hook = trace_vip_imswat2_truck;
        JB_CrashLevelInit();
        assert(jb_nav.num_cr_vip_zones == 1);
        assert(jb_nav.cr_vip_zones[0].enclosed == true);
        assert(jb_nav.cr_vip_zones[0].num_entries == 1);
        assert(jb_nav.cr_vip_zones[0].entry_in_dir[0][1] < -0.9f); /* Open North rear pointing South into truck! */
        assert(jb_nav.cr_vip_zones[0].entry_pos[0][1] > -1310.0f); /* Clear outside open rear door wings! */
        assert(jb_nav.cr_vip_zones[0].entry_needs_jump[0] == true);
        assert(jb_nav.cr_vip_zones[0].node == 1); /* Picked N58 at open North back, NOT N106 on solid East wall! */

        /* VIP on East, South, and West solid sides MUST route around to open North approach first! */
        vip = setup_player(0, 1, true, CRASH_VIP, 1580.0f, -1432.0f, -112.0f);
        assert(JB_CrashResolveSiteTarget(vip, &jb_nav.cr_vip_zones[0], resolved_pos, &resolved_node, &needs_jump) == true);
        assert(resolved_pos[1] > -1310.0f && resolved_node == 1 && needs_jump == false);

        VectorSet(vip->s.origin, 1472.0f, -1720.0f, -112.0f); /* South front cab */
        assert(JB_CrashResolveSiteTarget(vip, &jb_nav.cr_vip_zones[0], resolved_pos, &resolved_node, &needs_jump) == true);
        assert(resolved_pos[1] > -1310.0f && resolved_node == 1);

        VectorSet(vip->s.origin, 1360.0f, -1432.0f, -112.0f); /* West solid side */
        assert(JB_CrashResolveSiteTarget(vip, &jb_nav.cr_vip_zones[0], resolved_pos, &resolved_node, &needs_jump) == true);
        assert(resolved_pos[1] > -1310.0f && resolved_node == 1);

        /* Once aligned outside open North back -> routes straight INTO truck interior + jumpable +35u tailgate! */
        VectorSet(vip->s.origin, 1472.0f, -1310.0f, -112.0f);
        assert(JB_CrashResolveSiteTarget(vip, &jb_nav.cr_vip_zones[0], resolved_pos, &resolved_node, &needs_jump) == true);
        assert(resolved_pos[1] < -1380.0f && resolved_node == -1 && needs_jump == true);

        VectorSet(vip->s.origin, 1472.0f, -1356.0f, -112.0f);
        jb_probe_dir_water(vip, 270.0f, 84.0f, &step_ok, &haz, NULL, NULL);
        assert(step_ok == true && haz == false); /* Detects +35u truck tailgate jump! */

        /* 37B: Exact vip_no_mercy.bsp helicopter (+41u cabin floor + off-center rotating doors ent#336/337) */
        reset_world(VIP_MAP);
        jb_nav.nodes = NULL;
        jb_nav.grid_next = NULL;
        jb_nav.num_nodes = 0;

        memset(tvip, 0, sizeof(*tvip));
        tvip->inuse = true;
        tvip->classname = "trigger_vip";
        VectorSet(tvip->absmin, -656.0f, -136.0f, -102.0f);
        VectorSet(tvip->absmax, -532.0f,  -16.0f,   -2.0f);

        g_nm_door_e = &mock_edicts[28];
        memset(g_nm_door_e, 0, sizeof(*g_nm_door_e));
        g_nm_door_e->inuse = true;
        g_nm_door_e->classname = "func_door_rotating";
        g_nm_door_e->solid = SOLID_BSP;
        g_nm_door_e->activate_flags = ACTIVATE_GENERAL;
        g_nm_door_e->moveinfo.state = STATE_BOTTOM;
        VectorSet(g_nm_door_e->absmin, -532.0f, -140.0f, -103.0f);
        VectorSet(g_nm_door_e->absmax, -528.0f,  -70.0f,   17.0f);

        g_nm_door_w = &mock_edicts[29];
        memset(g_nm_door_w, 0, sizeof(*g_nm_door_w));
        g_nm_door_w->inuse = true;
        g_nm_door_w->classname = "func_door_rotating";
        g_nm_door_w->solid = SOLID_BSP;
        g_nm_door_w->activate_flags = ACTIVATE_GENERAL;
        g_nm_door_w->moveinfo.state = STATE_BOTTOM;
        VectorSet(g_nm_door_w->absmin, -660.0f, -140.0f, -103.0f);
        VectorSet(g_nm_door_w->absmax, -656.0f,  -70.0f,   17.0f);

        mock_trace_hook = trace_vip_no_mercy_heli;
        JB_CrashLevelInit();
        assert(jb_nav.num_cr_vip_zones == 1);
        assert(jb_nav.cr_vip_zones[0].enclosed == true);
        assert(jb_nav.cr_vip_zones[0].num_entries == 2); /* Both E & W off-center doors discovered! */
        assert(jb_nav.cr_vip_zones[0].entry_has_door[0] == true);
        assert(jb_nav.cr_vip_zones[0].entry_needs_jump[0] == true);
        assert(jb_nav.cr_vip_zones[0].entry_pos[0][1] <= -74.0f && jb_nav.cr_vip_zones[0].entry_pos[0][1] >= -136.0f);

        /* Standing on roof outside closed East door -> JB_NavFindBlockingDoor detects elevated ent#336! */
        vip = setup_player(0, 1, true, CRASH_VIP, -485.0f, -105.0f, -120.0f);
        jb_bots[0].cur_angles[YAW] = 180.0f;
        VectorCopy(jb_nav.cr_vip_zones[0].entry_inner[0], jb_bots[0].goal_pos);
        {
            vec3_t sdir = { -1.0f, 0.0f, 0.0f }, dctr;
            edict_t *hit_door = NULL;
            assert(JB_NavFindBlockingDoor(vip, &jb_bots[0], sdir, sdir, &hit_door, dctr, NULL) == true);
            assert(hit_door == g_nm_door_e);
        }

        /* With East door swung open -> jb_probe_dir_water detects +41.0u helicopter floor jump! */
        g_nm_door_e->solid = SOLID_NOT;
        VectorSet(vip->s.origin, -508.0f, -105.0f, -120.0f);
        step_ok = false; haz = false;
        jb_probe_dir_water(vip, 180.0f, 84.0f, &step_ok, &haz, NULL, NULL);
        assert(step_ok == true && haz == false); /* Previously failed at 41u because mins.z=16 only cleared 40u! */

        g_nm_door_e = NULL;
        g_nm_door_w = NULL;
        mock_trace_hook = NULL;
        jb_nav.nodes = NULL;
        jb_nav.num_nodes = 0;
        printf("  37 vip_imswat2 truck open-back portal (+35u jump, N58>N106) & vip_no_mercy heli doors (+41u jump): OK!\n");
    }

    /* =========================================================================
     * TEST 38: Item 9 — Vertical FOV Cone, func_x / Window Occlusion & Reaction Delay
     * ========================================================================= */
    printf("\n=== TEST 38: Item 9 — Vertical FOV Cone, func_x / Window Occlusion & Reaction Delay ===\n");
    {
        edict_t *bot, *lamp_en;
        vec3_t p_a = { 0.0f, 0.0f, 22.0f }, p_b = { 300.0f, 0.0f, 22.0f };

        /* 38A: Vertical FOV cone — silent enemy perched high on streetlamp (+292u up, -44 deg pitch) */
        reset_world(VIP_MAP);
        mock_trace_hook = NULL;
        level.time = 10.0f;
        bot     = setup_player(0, 1, true,  CRASH_NORMAL, 0.0f, 0.0f, -112.0f);
        lamp_en = setup_player(1, 2, false, CRASH_NORMAL, 300.0f, 0.0f, 180.0f);
        lamp_en->client->weaponstate = WEAPON_READY;
        VectorClear(lamp_en->velocity);
        jb_bots[0].cur_angles[YAW] = 0.0f;
        jb_bots[0].cur_angles[PITCH] = 0.0f; /* Walking in horizontally! */

        JB_CombatUpdateTarget(bot, &jb_bots[0], 0.1f);
        assert(jb_bots[0].enemy == NULL); /* Unseen perched high above horizontal vertical FOV! */

        /* Looking UP toward the lamp -> spotted! */
        jb_bots[0].cur_angles[PITCH] = -35.0f;
        JB_CombatUpdateTarget(bot, &jb_bots[0], 0.1f);
        assert(jb_bots[0].enemy == lamp_en);

        /* Reset to horizontal gaze; enemy firing gun from lamp -> heard -> spotted! */
        jb_bots[0].enemy = NULL;
        jb_bots[0].last_seen_enemy = NULL;
        jb_bots[0].cur_angles[PITCH] = 0.0f;
        lamp_en->client->weaponstate = WEAPON_FIRING;
        JB_CombatUpdateTarget(bot, &jb_bots[0], 0.1f);
        assert(jb_bots[0].enemy == lamp_en);

        /* Reset to horizontal gaze; silent enemy hurts us -> last_attacker -> spotted! */
        jb_bots[0].enemy = NULL;
        jb_bots[0].last_seen_enemy = NULL;
        lamp_en->client->weaponstate = WEAPON_READY;
        jb_bots[0].last_attacker = lamp_en;
        jb_bots[0].last_hurt_time = level.time;
        JB_CombatUpdateTarget(bot, &jb_bots[0], 0.1f);
        assert(jb_bots[0].enemy == lamp_en);

        /* 38B: func_wall / opaque CONTENTS_WINDOW / translucent glass / solid-behind-glass LOS */
        mock_trace_hook = trace_item9_occlusion;
        g_item9_mode = 1; /* Solid func_wall */
        assert(JB_NavHasVisionLOS(p_a, p_b, bot, lamp_en) == false);
        g_item9_mode = 2; /* Opaque CONTENTS_WINDOW (no SURF_TRANS*) */
        assert(JB_NavHasVisionLOS(p_a, p_b, bot, lamp_en) == false);
        g_item9_mode = 3; /* Translucent glass (SURF_TRANS33) with clear air behind */
        assert(JB_NavHasVisionLOS(p_a, p_b, bot, lamp_en) == true);
        g_item9_mode = 4; /* Translucent glass with solid func_wall behind it -> MUST STILL BLOCK! */
        assert(JB_NavHasVisionLOS(p_a, p_b, bot, lamp_en) == false);
        mock_trace_hook = NULL;

        /* 38C: Realistic human reaction / aim-acquisition delay (zero frame-0 snap or pre-fire!) */
        reset_world(VIP_MAP);
        level.time = 20.0f;
        bot     = setup_player(0, 1, true,  CRASH_NORMAL, 0.0f, 0.0f, 24.0f);
        lamp_en = setup_player(1, 2, false, CRASH_NORMAL, 240.0f, 240.0f, 24.0f); /* +45 deg off-axis! */
        equip_weapon(bot, "m4a1", "m4a1Ammo", 30, 60);
        jb_bots[0].cur_angles[YAW] = 0.0f;
        jb_bots[0].cur_angles[PITCH] = 0.0f;
        jb_bots[0].ideal_angles[YAW] = 0.0f;
        jb_bots[0].ideal_angles[PITCH] = 0.0f;

        JB_CombatUpdateTarget(bot, &jb_bots[0], 0.1f);
        assert(jb_bots[0].enemy == lamp_en);
        assert(jb_bots[0].enemy_first_seen == 20.0f);
        assert(jb_bots[0].enemy_acq_delay >= 0.20f);

        /* Frame 0 (initial perception beat): NO snap of ideal_angles AND NO firing! */
        memset(&ucmd, 0, sizeof(ucmd));
        JB_CombatAimAndFire(bot, &jb_bots[0], 0.1f, &ucmd);
        assert((ucmd.buttons & BUTTON_ATTACK) == 0);
        assert(fabsf(jb_bots[0].ideal_angles[YAW] - 0.0f) < 0.1f);

        /* Mid-acquisition (55% of delay): turns toward enemy, STILL holds fire! */
        level.time = 20.0f + jb_bots[0].enemy_acq_delay * 0.55f;
        memset(&ucmd, 0, sizeof(ucmd));
        JB_CombatAimAndFire(bot, &jb_bots[0], 0.1f, &ucmd);
        assert((ucmd.buttons & BUTTON_ATTACK) == 0);
        assert(jb_bots[0].ideal_angles[YAW] > 20.0f);

        /* Past reaction delay with aligned crosshair -> opens fire cleanly! */
        level.time = 20.0f + jb_bots[0].enemy_acq_delay + 0.05f;
        jb_bots[0].cur_angles[YAW] = 45.0f;
        memset(&ucmd, 0, sizeof(ucmd));
        JB_CombatAimAndFire(bot, &jb_bots[0], 0.1f, &ucmd);
        assert((ucmd.buttons & BUTTON_ATTACK) != 0);
        printf("  38 Vertical FOV (lamp unseen horizontally, seen on pitch/gunfire/hurt), func_*/window LOS & reaction delay: OK!\n");
    }

    /* =========================================================================
     * TEST 39: Item 10 — Off-Graph Courtyard Re-Entry, Wide-Orbit Watchdog & 4-Node Cycle Breaker
     * ========================================================================= */
    printf("\n=== TEST 39: Item 10 — Courtyard Graph Re-Entry, Wide-Orbit Watchdog & 4-Node Cycle Breaker ===\n");
    {
        jb_node_t cy_nodes[5];
        int cy_grid[5];
        int t;
        edict_t *louie;

        reset_world(VIP_MAP);
        mock_trace_hook = NULL;
        memset(cy_nodes, 0, sizeof(cy_nodes));
        /* Mirror vip_imswat2 courtyard: ONLY N0 (N14) sits at courtyard door (-512, 50, -40);
         * N1..N4 form a 4-node square loop outside the courtyard! */
        VectorSet(cy_nodes[0].origin, -512.0f,  50.0f, -40.0f); cy_nodes[0].type = JB_NODE_WALK; cy_nodes[0].num_edges = 2;
        VectorSet(cy_nodes[1].origin, -512.0f, -200.0f, -40.0f); cy_nodes[1].type = JB_NODE_WALK; cy_nodes[1].num_edges = 2;
        VectorSet(cy_nodes[2].origin, -700.0f, -200.0f, -40.0f); cy_nodes[2].type = JB_NODE_WALK; cy_nodes[2].num_edges = 2;
        VectorSet(cy_nodes[3].origin, -700.0f,  -40.0f, -40.0f); cy_nodes[3].type = JB_NODE_WALK; cy_nodes[3].num_edges = 2;
        VectorSet(cy_nodes[4].origin, 1480.0f, -1224.0f, -112.0f); cy_nodes[4].type = JB_NODE_WALK; cy_nodes[4].num_edges = 1;
        jb_nav.nodes = cy_nodes;
        jb_nav.grid_next = cy_grid;
        jb_nav.num_nodes = 5;
        VectorSet(jb_nav.bounds_min, -1000.0f, -1600.0f, -200.0f);
        VectorSet(jb_nav.bounds_max,  2000.0f,   800.0f,  200.0f);
        jb_grid_rebuild();

        /* 39A: Louie off-graph in courtyard at (200, 350, -40) -> 770u from N0! */
        louie = setup_player(0, 1, true, CRASH_VIP, 200.0f, 350.0f, -40.0f);
        jb_bots[0].goal_type = JB_GOAL_CR_VIP_ESCAPE;
        VectorSet(jb_bots[0].goal_pos, 1480.0f, -1224.0f, -112.0f);
        jb_bots[0].cur_node = JB_NavFindNearestNode(louie->s.origin, 220.0f, true, louie);
        assert(jb_bots[0].cur_node == -1); /* Beyond normal 220u search radius! */
        assert(JB_NavFindGraphReentryNode(louie, &jb_bots[0], jb_bots[0].goal_pos, 4) == 0); /* Finds courtyard door N0! */

        /* 39B: 16-sample wide-orbit watchdog catches 800x360 courtyard orbiting over 14s WITHOUT blacklisting VIP escape! */
        JB_NavResetBoxTrap(&jb_bots[0], louie->s.origin);
        JB_NavResetMacroLoop(&jb_bots[0], louie->s.origin);
        jb_bots[0].stuck_ref_time = level.time;
        VectorCopy(louie->s.origin, jb_bots[0].stuck_ref_pos);
        jb_bots[0].macro_loop_breaks = 0;

        for (t = 1; t <= 16; t++)
        {
            float ang = (float)t * (2.0f * 3.14159265f / 7.0f);
            level.time += 1.0f;
            louie->s.origin[0] = 50.0f + cosf(ang) * 320.0f;
            louie->s.origin[1] = 240.0f + sinf(ang) * 160.0f;
            jb_update_stuck(louie, &jb_bots[0], 0.1f, true, false, 0.0f);
            if (jb_bots[0].macro_loop_breaks > 0)
                break;
        }
        assert(jb_bots[0].macro_loop_breaks >= 1);
        assert(jb_bots[0].escape_until > level.time);
        assert(jb_bots[0].escape_dir[0] < -0.5f); /* Escape heading points West back toward courtyard exit N0! */
        assert(JB_NavIsGoalBlacklisted(&jb_bots[0], -1, NULL, jb_bots[0].goal_pos) == false); /* Mandatory VIP goal NEVER blacklisted! */

        /* 39C: Non-mandatory 4-node square cycle A->B->C->D->A->B->C->D taboos all 4 loop nodes! */
        {
            static const int seq[8] = { 0, 1, 2, 3, 0, 1, 2, 3 };
            edict_t *roam = setup_player(1, 2, true, CRASH_NORMAL, -512.0f, 50.0f, -40.0f);
            jb_bots[1].goal_type = JB_GOAL_EXPLORE;
            VectorSet(jb_bots[1].goal_pos, 1480.0f, -1224.0f, -112.0f);
            JB_NavResetBoxTrap(&jb_bots[1], roam->s.origin);
            JB_NavResetMacroLoop(&jb_bots[1], roam->s.origin);
            jb_bots[1].stuck_ref_time = level.time;
            VectorCopy(roam->s.origin, jb_bots[1].stuck_ref_pos);
            for (t = 0; t < 8; t++)
            {
                level.time += 0.9f;
                jb_bots[1].cur_node = seq[t];
                VectorCopy(cy_nodes[seq[t]].origin, roam->s.origin);
                jb_update_stuck(roam, &jb_bots[1], 0.1f, true, false, 0.0f);
            }
            assert(JB_NavIsTaboo(&jb_bots[1], 0) == true);
            assert(JB_NavIsTaboo(&jb_bots[1], 1) == true);
            assert(JB_NavIsTaboo(&jb_bots[1], 2) == true);
            assert(JB_NavIsTaboo(&jb_bots[1], 3) == true);
            assert(JB_NavIsGoalBlacklisted(&jb_bots[1], -1, NULL, jb_bots[1].goal_pos) == true);
        }

        jb_nav.nodes = NULL;
        jb_nav.grid_next = NULL;
        jb_nav.num_nodes = 0;
        printf("  39 Off-graph courtyard re-entry (770u->N0), wide-orbit watchdog (mandatory safe) & 4-node cycle breaker: OK!\n");
    }

#ifdef _WIN32
    printf("\n=== TESTS 23-31 & 34: Live GetGameAPI End-to-End Verification on BOTH Crash DLLs ===\n");
    run_live_dll_suite("JoyBots Crash", "build-crash\\gamex86.dll", true);
    run_live_dll_suite("KPX Crash",     "C:\\Repos\\kpx\\deps\\crash\\build-kpx\\gamex86_kpx.dll", false);
#endif

    printf("\nALL 39 CRASH 0.6 + JOYBOTS & LIVE DUAL-DLL UNIT TESTS PASSED!\n");
    return 0;
}
