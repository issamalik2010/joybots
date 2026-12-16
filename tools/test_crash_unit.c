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

/* Live GetGameAPI Init() cvar-default capture harness for Test 23 */
typedef struct {
    char   name[64];
    char   val[64];
    cvar_t cv;
} dll_cvar_rec_t;

static dll_cvar_rec_t g_dll_cvars[256];
static int            g_dll_cvar_count = 0;
static jmp_buf        g_dll_err_jmp;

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
static void dll_gi_bprintf(int level_p, char *fmt, ...) { (void)level_p; (void)fmt; }
static void dll_gi_cprintf(edict_t *ent, int level_p, char *fmt, ...) { (void)ent; (void)level_p; (void)fmt; }
static void dll_gi_centerprintf(edict_t *ent, char *fmt, ...) { (void)ent; (void)fmt; }
static void dll_gi_error(char *fmt, ...) { (void)fmt; longjmp(g_dll_err_jmp, 1); }
static void dll_gi_configstring(int num, char *str) { (void)num; (void)str; }
static int  dll_gi_idx(char *name) { (void)name; return 1; }
static void *dll_gi_tagmalloc(int size, int tag) { (void)tag; return calloc(1, (size_t)(size > 0 ? size : 1)); }
static void dll_gi_tagfree(void *block) { free(block); }
static void dll_gi_freetags(int tag) { (void)tag; }
static void dll_gi_addcmd(char *text) { (void)text; }
static const char *dll_get_cvar_str(const char *name)
{
    int i;
    for (i = 0; i < g_dll_cvar_count; i++)
        if (Q_stricmp(g_dll_cvars[i].name, name) == 0)
            return g_dll_cvars[i].val;
    return NULL;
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

int main(void)
{
    jb_crash_sitrep_t sr;
    usercmd_t ucmd;
    edict_t *cs1, *cs2, *cm1, *cm2, *vip, *bomb_site, *esc_zone, *trig_u, *locked_door, *armed_bomb;
    gitem_t *it;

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

    printf("\n=== TEST 6: MATCH_HOLD_DELAY (30 frames) Freeze-Time & Round-End Hooks ===\n");
    assert(MATCH_HOLD_DELAY == 30);
    level.modeset = MATCH;
    level.is_spawn = true;
    level.startframe = 100;
    level.framenum = 129;
    assert(JB_MOD_IS_FREEZE_TIME() == true);
    assert(JB_ModCanBotAct(cs1) == false);
    level.framenum = 130;
    assert(JB_MOD_IS_FREEZE_TIME() == false);
    assert(JB_ModCanBotAct(cs1) == true);
    JB_CrashOnRoundEnd(TIMELIMIT_HIT_BOM);
    JB_CrashOnRoundEnd(TIMELIMIT_HIT_VIP);
    printf("  6 MATCH_HOLD_DELAY=30 & Crash 0.6d round-end hooks verified: OK!\n");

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

        /* Non-damageable or already broken func_explosive is ignored */
        exp_ent->takedamage = DAMAGE_NO;
        assert(JB_NavFindBlockingBreakableEx(cm1, &jb_bots[0], steer_dir, NULL, &found_ent, aim_ctr) == false);
        exp_ent->takedamage = DAMAGE_YES;
        exp_ent->health = 0;
        assert(JB_NavFindBlockingBreakableEx(cm1, &jb_bots[0], steer_dir, NULL, &found_ent, aim_ctr) == false);

        g_test_explosive = NULL;
        mock_trace_hook = NULL;
    }
    printf("  12 func_explosive low/high blocker detection & center aiming verified: OK!\n");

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

        printf("  21 Fair spawn-distance earshot sprint timing (small 700u, large 2600u, no-peek, freeze-hold, sensory): OK!\n");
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

#ifdef _WIN32
    printf("\n=== TEST 23: Real build-crash/gamex86.dll InitGame() Cvar Defaults Verification ===\n");
    {
        typedef game_export_t *(*getgameapi_fn)(game_import_t *);
        void *hmod = LoadLibraryA("build-crash\\gamex86.dll");
        assert(hmod != NULL);
        {
            getgameapi_fn pGetGameAPI = (getgameapi_fn)GetProcAddress(hmod, "GetGameAPI");
            game_import_t dgi;
            game_export_t *ge;

            assert(pGetGameAPI != NULL);
            memset(&dgi, 0, sizeof(dgi));
            g_dll_cvar_count = 0;
            dgi.bprintf = dll_gi_bprintf;
            dgi.dprintf = dll_gi_dprintf;
            dgi.cprintf = dll_gi_cprintf;
            dgi.centerprintf = dll_gi_centerprintf;
            dgi.error = dll_gi_error;
            dgi.configstring = dll_gi_configstring;
            dgi.modelindex = dll_gi_idx;
            dgi.soundindex = dll_gi_idx;
            dgi.imageindex = dll_gi_idx;
            dgi.TagMalloc = dll_gi_tagmalloc;
            dgi.TagFree = dll_gi_tagfree;
            dgi.FreeTags = dll_gi_freetags;
            dgi.cvar = dll_gi_cvar;
            dgi.cvar_set = dll_gi_cvar_set;
            dgi.cvar_forceset = dll_gi_cvar_set;
            dgi.AddCommandString = dll_gi_addcmd;

            ge = pGetGameAPI(&dgi);
            assert(ge != NULL && ge->Init != NULL);
            if (setjmp(g_dll_err_jmp) == 0)
                ge->Init();

            assert(dll_get_cvar_str("crash_team_outline")    && strcmp(dll_get_cvar_str("crash_team_outline"), "0") == 0);
            assert(dll_get_cvar_str("crash_radar_teammates") && strcmp(dll_get_cvar_str("crash_radar_teammates"), "1") == 0);
            assert(dll_get_cvar_str("crash_kick")            && strcmp(dll_get_cvar_str("crash_kick"), "1") == 0);
            assert(dll_get_cvar_str("sv_stealth_doors")      && strcmp(dll_get_cvar_str("sv_stealth_doors"), "1") == 0);
            assert(dll_get_cvar_str("sv_pull_doors")         && strcmp(dll_get_cvar_str("sv_pull_doors"), "1") == 0);
            assert(dll_get_cvar_str("jb_crash_bot_vip")      && strcmp(dll_get_cvar_str("jb_crash_bot_vip"), "0") == 0);
            assert(dll_get_cvar_str("jb_crash_bot_bomb")     && strcmp(dll_get_cvar_str("jb_crash_bot_bomb"), "1") == 0);

            FreeLibrary(hmod);
        }
        printf("  23 Live gamex86.dll InitGame() defaults (outline=0, radar_tm=1, kick=1, stealth/pull=1, bot_vip=0, bot_bomb=1): OK!\n");
    }
#endif

    printf("\nALL 23 CRASH 0.6d + JOYBOTS TACTICAL AI UNIT TESTS PASSED!\n");
    return 0;
}
