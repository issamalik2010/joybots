/*
 * jb_adapter.h -- Thin compile-time mod adapter allowing the exact same JoyBots
 *                 AI core (bot/*.c) to compile cleanly into BOTH:
 *                   - MonkeyMod 2.0 (DM + Bagman, default)
 *                   - Crash Squad 0.6 (Bomb + VIP + Crash DM, -DJB_MOD_CRASH)
 */

#ifndef JB_ADAPTER_H
#define JB_ADAPTER_H

#ifdef JB_MOD_CRASH

/* Crash Squad 0.6 helpers & externs */
extern void Cmd_usescope_f(edict_t *ent);
extern void killscope(edict_t *ent);
extern void Radio_f(edict_t *self, char *channel);
extern void Use_Weapon(edict_t *ent, gitem_t *item);

#define JB_MOD_IS_CRASH()       (true)
#define JB_MOD_IS_BAGMAN()      (false)
#define JB_MOD_IS_TEAMPLAY()    (teamplay && teamplay->value != 0)
#define JB_MOD_IS_MATCH_LIVE()  (!level.intermissiontime && (level.modeset == MATCH || level.modeset == PRE_MATCH))
#ifdef MATCH_HOLD_DELAY
#define JB_MOD_IS_FREEZE_TIME() (level.modeset == MATCH && (level.framenum < level.startframe + MATCH_HOLD_DELAY || !level.is_spawn))
#else
#define JB_MOD_IS_FREEZE_TIME() (level.modeset == MATCH && (level.framenum < level.startframe + 10 || !level.is_spawn))
#endif
#define JB_MOD_IS_ROUND_OVER()  (level.roundover != 0 || level.intermissiontime > 0.0f)

static __inline qboolean JB_ModIsPlayerAlive(const edict_t *ent)
{
    return (ent && ent->inuse && ent->client &&
            ent->playing_ingame &&
            !ent->deadflag && ent->health > 0 &&
            ent->solid != SOLID_NOT &&
            ent->client->pers.spectator == PLAYING);
}

static __inline qboolean JB_ModIsPlayerActiveOnTeam(const edict_t *ent)
{
    /* In Crash, dead teammates become spectators until next round while keeping pers.team (1 or 2). */
    return (ent && ent->inuse && ent->client &&
            ent->client->pers.connected > 0 &&
            (ent->client->pers.team == 1 || ent->client->pers.team == 2));
}

static __inline qboolean JB_ModCanBotAct(const edict_t *ent)
{
    return (JB_ModIsPlayerAlive(ent) && !level.roundover && !JB_MOD_IS_FREEZE_TIME());
}

static __inline void JB_ModSetClientTeamMirror(edict_t *ent, int team)
{
    (void)ent;
    (void)team;
}

static __inline void JB_ModVoiceTaunt(edict_t *ent, edict_t *other, int who)
{
    (void)ent;
    (void)other;
    (void)who;
}

static __inline int JB_CrashGameType(void)
{
    return level.crash_gametype;
}

static __inline qboolean JB_CrashIsVIP(const edict_t *ent)
{
    return (ent && ent->inuse && ent->crashType == CRASH_VIP);
}

static __inline qboolean JB_CrashIsBombHolder(const edict_t *ent)
{
    return (ent && ent->inuse && ent->crashType == CRASH_BOMBHOLDER);
}

static __inline qboolean JB_CrashIsBombArmed(void)
{
    return (level.bomb_activated != 0);
}

static __inline void JB_CrashSetScope(edict_t *ent, qboolean want_scope)
{
    if (!ent || !ent->client)
        return;
    if (want_scope && !ent->scope)
        Cmd_usescope_f(ent);
    else if (!want_scope && ent->scope)
        killscope(ent);
}

static __inline void JB_CrashRadio(edict_t *ent, const char *channel)
{
    if (!ent || !ent->inuse || !ent->playing_ingame || !channel || !channel[0])
        return;
    ent->radio_power = 1;
    Radio_f(ent, (char *)channel);
}

#else /* MonkeyMod 2.0 (DM + Bagman) */

extern void Cmd_Wave_f(edict_t *ent, edict_t *other, int who);

#define JB_MOD_IS_CRASH()       (false)
#define JB_MOD_IS_BAGMAN()      (teamplay && (int)teamplay->value == TM_GRABDALOOT)
#define JB_MOD_IS_TEAMPLAY()    (teamplay && teamplay->value != 0)
#define JB_MOD_IS_MATCH_LIVE()  (!level.intermissiontime && (level.modeset == PUBLIC || level.modeset == MATCH))
#define JB_MOD_IS_FREEZE_TIME() (false)
#define JB_MOD_IS_ROUND_OVER()  (level.intermissiontime > 0.0f)

static __inline qboolean JB_ModIsPlayerAlive(const edict_t *ent)
{
    return (ent && ent->inuse && ent->client &&
            !ent->deadflag && ent->health > 0 &&
            ent->solid != SOLID_NOT &&
            ent->client->pers.spectator == PLAYING);
}

static __inline qboolean JB_ModIsPlayerActiveOnTeam(const edict_t *ent)
{
    return (ent && ent->inuse && ent->client &&
            ent->client->pers.connected > 0 &&
            ent->client->pers.spectator == PLAYING);
}

static __inline qboolean JB_ModCanBotAct(const edict_t *ent)
{
    return (JB_ModIsPlayerAlive(ent) && !level.intermissiontime);
}

static __inline void JB_ModSetClientTeamMirror(edict_t *ent, int team)
{
    if (ent && ent->client)
        ent->client->team = team;
}

static __inline void JB_ModVoiceTaunt(edict_t *ent, edict_t *other, int who)
{
    Cmd_Wave_f(ent, other, who);
}

static __inline int JB_CrashGameType(void) { return 0; }
static __inline qboolean JB_CrashIsVIP(const edict_t *ent) { (void)ent; return false; }
static __inline qboolean JB_CrashIsBombHolder(const edict_t *ent) { (void)ent; return false; }
static __inline qboolean JB_CrashIsBombArmed(void) { return false; }
static __inline void JB_CrashSetScope(edict_t *ent, qboolean want_scope) { (void)ent; (void)want_scope; }
static __inline void JB_CrashRadio(edict_t *ent, const char *channel) { (void)ent; (void)channel; }

#endif /* JB_MOD_CRASH */

#endif /* JB_ADAPTER_H */
