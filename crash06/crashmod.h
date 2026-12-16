//**********************
//    crashmod.h
//**********************
void check_version(edict_t *ent);
void Cmd_fov_f(edict_t *ent);
void Cmd_usescope_f (edict_t *ent);
void killscope (edict_t *ent);
void killscope2 (edict_t *ent);
void Cmd_radiomenu_f(edict_t *ent);
void Cmd_timeleft_f(edict_t *ent);
void CrashScoreboardMessage (edict_t *ent, edict_t *killer);
void GangScoreboardMessage (edict_t *ent, edict_t *killer);
void Cmd_mapinfo_f(edict_t *ent);
void RadioToggle_f(edict_t *self);
void Radio_f(edict_t *self, char *channel);
void respawn_chair (edict_t *self);
void respawn_funcexp (edict_t *self);
void respawn_ammobox (edict_t *self);
void respawn_triggerunlock (edict_t *self);
void respawn_breakables ();
void free_dropped_ents ();
void Assign_VIP();
void Assign_BOMBHOLDER();
void add_ent_to_array(edict_t *thing);
void remove_ent_from_array(edict_t *thing);
void G_FreeEdict_2 (edict_t *ed);
void apply_kick (edict_t *ent, int amount);
// crash_gameplay.c
void MatchStart();
void Start_Match ();
void CheckStartMatch ();
void CheckAllPlayersSpawned ();
void CheckEndMatch();
void CheckVote();
void CrashRoundRestart();
void ResetServer();
int	CheckPlayerBan (char *userinfo);
int	CheckNameBan (char *name);
void CheckIdlePublicSetup ();
void CheckRestartRound ();
void RestartGame ();
void matchend_msg ();
void SpawnPlayers ();
void Cmd_ResetServer_f (edict_t *ent);

// MH: play a radio sound
void RadioSound(edict_t *self, char *file);
void CheckEndVoteTime(void);
void SetupMapVote(void);

// KPX Crash commands
void Cmd_QuickNade_f(edict_t *ent);
void Cmd_CrashKick_f(edict_t *ent);
void ChangeWeapon(edict_t *ent);
qboolean KPX_ClientUsesHypov8Weapons(const edict_t *ent);
void Crash_ApplyViewmodelArms(edict_t *ent);
void Crash_ApplyViewmodelArmsForTarget(edict_t *viewer, const edict_t *holder);
