/*
 * kpx_cutscene.c — Multiplayer-safe Kingpin cutscene camera system for MonkeyMod.
 *
 * Ported from retail Kingpin SDK (p_hud.c, g_misc.c, p_client.c, p_view.c) and
 * upgraded for deathmatch / teamplay multiplayer:
 *   - Controlled by cvar `sv_dm_cutscenes` (default 1; when 0, cutscene entities
 *     are completely inert and match stock MonkeyMod behaviour).
 *   - Applies to every in-use connected client (no hardcoded g_edicts+1).
 *   - Saves/restores per-client origin, view angles, FOV, solid, movetype,
 *     takedamage, svflags, viewoffset, pm_type, and weapon viewmodel parts.
 *   - Handles mid-cutscene joins, disconnects, respawns, spectators, dead
 *     players, 5-second button skip (via EndCutScene), and freed trigger/camera
 *     watchdogs so no client can ever be left frozen or blind.
 *   - Uses KPX 32-bit pmove coordinate helpers (KPX_SetClientPmoveOrigin /
 *     KPX_SetClientPmoveVelocity).
 */

#include "g_local.h"

typedef struct kpx_cs_extra_s
{
	qboolean	valid;
	int			old_svflags;
	int			old_pm_type;
	vec3_t		old_viewoffset;
} kpx_cs_extra_t;

static int				kpx_cut_scene_camera_switch;
static int				kpx_cut_scene_fov = 90;
static float			kpx_fadeendtime;
static edict_t			*kpx_cut_scene_camera;
static qboolean			kpx_cam_saved;
static qboolean			kpx_cam_fadeout_started;
static int				kpx_cs_end_framenum;
static kpx_cs_extra_t	kpx_cs_extra[MAX_CLIENTS];

static void CutSceneThink (edict_t *ent);

static qboolean KPX_CutscenesEnabled (void)
{
	return (sv_dm_cutscenes && sv_dm_cutscenes->value != 0.0f) ? true : false;
}

static qboolean KPX_IsNoSpecLocked (edict_t *ent)
{
	if (!ent || !ent->client)
		return false;

	if (level.modeset == MATCH && no_spec && no_spec->value &&
		ent->client->pers.spectator == SPECTATING &&
		!ent->client->pers.admin && !ent->client->pers.rconx[0])
		return true;

	return false;
}

static void KPX_CutsceneTickEndCount (void)
{
	if (level.cut_scene_end_count > 0.0f && kpx_cs_end_framenum != level.framenum)
	{
		kpx_cs_end_framenum = level.framenum;
		level.cut_scene_end_count -= 1.0f;
		if (level.cut_scene_end_count <= 0.0f)
		{
			level.cut_scene_end_count = 0.0f;
			kpx_cut_scene_camera_switch = 0;
		}
	}
}

static void KPX_CutsceneRestoreCameraTransform (edict_t *cam)
{
	if (!kpx_cam_saved)
		return;

	if (!cam)
		cam = kpx_cut_scene_camera;

	if (cam && cam->inuse)
	{
		VectorCopy (cam->save_avel, cam->s.angles);
		VectorCopy (cam->savecameraorigin, cam->s.origin);
	}

	kpx_cam_saved = false;
}

static qboolean KPX_CutsceneCheckIntegrity (void)
{
	if (!level.cut_scene_time)
		return false;

	if (!KPX_CutscenesEnabled () || level.intermissiontime)
	{
		EndCutScene (kpx_cut_scene_camera);
		return false;
	}

	if (level.cut_scene_trigger)
	{
		if (!level.cut_scene_trigger->inuse ||
			level.cut_scene_trigger->think != CutSceneThink)
		{
			EndCutScene (kpx_cut_scene_camera);
			return false;
		}
	}

	if (kpx_cut_scene_camera && !kpx_cut_scene_camera->inuse)
	{
		EndCutScene (NULL);
		return false;
	}

	/* AdjustCutSceneCamera refreshes level.cut_scene_time = level.time + 0.1 every think */
	if (level.time > level.cut_scene_time + 1.0f)
	{
		EndCutScene (kpx_cut_scene_camera);
		return false;
	}

	return true;
}

static void KPX_CutsceneRestoreWeaponModel (edict_t *ent)
{
	gclient_t	*cl;
	int			i;

	if (!ent || !ent->client)
		return;

	cl = ent->client;

	if (!cl->pers.weapon || !cl->pers.weapon->pickup_name)
	{
		cl->ps.gunindex = 0;
		cl->ps.num_parts = 0;
		memset (&(cl->ps.model_parts[0]), 0, sizeof(model_part_t) * MAX_MODEL_PARTS);
		return;
	}

	if (!strcmp (cl->pers.weapon->pickup_name, "SPistol"))
	{
		if (cl->pers.pistol_mods & WEAPON_MOD_DAMAGE)
			cl->ps.gunindex = gi.modelindex ("models/weapons/silencer_mdx/magnum.mdx");
		else
			cl->ps.gunindex = gi.modelindex (cl->pers.weapon->view_model);
	}
	else if (!strcmp (cl->pers.weapon->pickup_name, "Pistol"))
	{
		if (cl->pers.pistol_mods & WEAPON_MOD_DAMAGE)
			cl->ps.gunindex = gi.modelindex ("models/weapons/v_colt/magnum.mdx");
		else
			cl->ps.gunindex = gi.modelindex (cl->pers.weapon->view_model);
	}
	else if (!strcmp (cl->pers.weapon->pickup_name, "Shotgun"))
	{
		cl->ps.gunindex = gi.modelindex ("models/weapons/shotgun/shotgun.mdx");
	}
	else if (!strcmp (cl->pers.weapon->pickup_name, "Heavy machinegun"))
	{
		if (cl->pers.pistol_mods & WEAPON_MOD_COOLING_JACKET)
			cl->ps.gunindex = gi.modelindex ("models/weapons/v_hmgcool/hmgcool.mdx");
		else
			cl->ps.gunindex = gi.modelindex (cl->pers.weapon->view_model);
	}
	else
	{
		cl->ps.gunindex = gi.modelindex (cl->pers.weapon->view_model);
	}

	memset (&(cl->ps.model_parts[0]), 0, sizeof(model_part_t) * MAX_MODEL_PARTS);
	cl->ps.num_parts = 0;

	cl->ps.num_parts++;
	cl->ps.model_parts[PART_HEAD].modelindex = cl->ps.gunindex;
	for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
		cl->ps.model_parts[PART_HEAD].skinnum[i] = 0;

	if (!strcmp (cl->pers.weapon->pickup_name, "Shotgun"))
	{
		cl->ps.num_parts++;
		cl->ps.model_parts[PART_LEGS].modelindex = gi.modelindex ("models/weapons/shotgun/hand.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_LEGS].skinnum[i] = 0;
	}
	else if (!strcmp (cl->pers.weapon->pickup_name, "Pipe"))
	{
		cl->ps.num_parts++;
		cl->ps.model_parts[PART_BODY].modelindex = gi.modelindex ("models/weapons/blakjak/hand.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_BODY].skinnum[i] = 0;
	}
	else if (!strcmp (cl->pers.weapon->pickup_name, "Crowbar"))
	{
		cl->ps.num_parts++;
		cl->ps.model_parts[PART_BODY].modelindex = gi.modelindex ("models/weapons/crowbar/hand.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_BODY].skinnum[i] = 0;
	}
	else if (!strcmp (cl->pers.weapon->pickup_name, "FlameThrower")
		|| !strcmp (cl->pers.weapon->pickup_name, "FreezeThrower"))
	{
		cl->ps.num_parts++;
		cl->ps.model_parts[PART_BODY].modelindex = gi.modelindex ("models/weapons/v_flamegun/hand.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_BODY].skinnum[i] = 0;
	}
	else if (!strcmp (cl->pers.weapon->pickup_name, "Bazooka"))
	{
		cl->ps.num_parts++;
		cl->ps.model_parts[PART_BODY].modelindex = gi.modelindex ("models/weapons/v_rocket_launcher/hand.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_BODY].skinnum[i] = 0;

		cl->ps.num_parts++;
		cl->ps.model_parts[PART_LEGS].modelindex = gi.modelindex (
			(sv_xmas && sv_xmas->value)
				? "models/weapons/v_rocket_launcher/shell_fairy.mdx"
				: "models/weapons/v_rocket_launcher/shell_a.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_LEGS].skinnum[i] = 0;

		cl->ps.num_parts++;
		cl->ps.model_parts[PART_GUN2].modelindex = gi.modelindex ("models/weapons/v_rocket_launcher/clip.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_GUN2].skinnum[i] = 0;
	}
	else if (!strcmp (cl->pers.weapon->pickup_name, "SPistol"))
	{
		cl->ps.num_parts++;
		cl->ps.model_parts[PART_BODY].modelindex = gi.modelindex ("models/weapons/silencer_mdx/handl.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_BODY].skinnum[i] = 0;

		cl->ps.num_parts++;
		cl->ps.model_parts[PART_LEGS].modelindex = gi.modelindex ("models/weapons/silencer_mdx/handr.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_LEGS].skinnum[i] = 0;

		cl->ps.num_parts++;
		cl->ps.model_parts[PART_GUN].modelindex = gi.modelindex ("models/weapons/silencer_mdx/clip.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_GUN].skinnum[i] = 0;

		cl->ps.model_parts[PART_GUN].invisible_objects = (1 << 0 | 1 << 1);
	}
	else if (!strcmp (cl->pers.weapon->pickup_name, "Pistol"))
	{
		cl->ps.num_parts++;
		cl->ps.model_parts[PART_BODY].modelindex = gi.modelindex ("models/weapons/v_colt/handl.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_BODY].skinnum[i] = 0;

		cl->ps.num_parts++;
		cl->ps.model_parts[PART_LEGS].modelindex = gi.modelindex ("models/weapons/v_colt/handr.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_LEGS].skinnum[i] = 0;

		cl->ps.num_parts++;
		cl->ps.model_parts[PART_GUN].modelindex = gi.modelindex ("models/weapons/v_colt/clip.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_GUN].skinnum[i] = 0;
	}
	else if (!strcmp (cl->pers.weapon->pickup_name, "Tommygun"))
	{
		cl->ps.num_parts++;
		cl->ps.model_parts[PART_CIGAR].modelindex = gi.modelindex ("models/weapons/v_tomgun/lhand.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_CIGAR].skinnum[i] = 0;

		cl->ps.num_parts++;
		cl->ps.model_parts[PART_LEGS].modelindex = gi.modelindex ("models/weapons/v_tomgun/rhand.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_LEGS].skinnum[i] = 0;
	}
	else if (!strcmp (cl->pers.weapon->pickup_name, "Heavy machinegun"))
	{
		cl->ps.num_parts++;
		cl->ps.model_parts[PART_LEGS].modelindex = gi.modelindex ("models/weapons/v_hmg/lhand.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_LEGS].skinnum[i] = 0;

		cl->ps.num_parts++;
		cl->ps.model_parts[PART_BODY].modelindex = gi.modelindex ("models/weapons/v_hmg/clip.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_BODY].skinnum[i] = 0;
	}
	else if (!strcmp (cl->pers.weapon->pickup_name, "Grenade Launcher"))
	{
		cl->ps.num_parts++;
		cl->ps.model_parts[PART_LEGS].modelindex = gi.modelindex ("models/weapons/v_grenade_launcher/lhand.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_LEGS].skinnum[i] = 0;

		cl->ps.num_parts++;
		cl->ps.model_parts[PART_BODY].modelindex = gi.modelindex ("models/weapons/v_grenade_launcher/clip.mdx");
		for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
			cl->ps.model_parts[PART_BODY].skinnum[i] = 0;
	}
}

static void FollowEnt (edict_t *ent)
{
	if (ent && ent->target2_ent && ent->target2_ent->inuse)
	{
		vec3_t	avect;

		VectorSubtract (ent->target2_ent->s.origin, ent->s.origin, avect);
		VectorNormalize (avect);
		vectoangles (avect, ent->s.angles);
	}
}

static edict_t *KPX_CutsceneFindByTargetname (const char *targetname)
{
	edict_t	*e;
	int		i;

	if (!targetname || !targetname[0])
		return NULL;

	for (i = 1, e = g_edicts + 1; i < globals.num_edicts; i++, e++)
	{
		if (!e->inuse)
			continue;
		if (e->targetname && !strcmp (e->targetname, targetname))
			return e;
	}

	return NULL;
}

static void KPX_CutscenePlayCameraSound (edict_t *cam)
{
	edict_t	*talkent;
	int		i;
	int		len;

	if (!cam || !cam->name || !cam->name[0])
		return;

	/* Multi-asset precache lists contain spaces; only play single .wav paths */
	if (strchr (cam->name, ' '))
		return;

	len = (int)strlen (cam->name);
	if (len < 5 || Q_stricmp (cam->name + len - 4, ".wav"))
		return;

	if (!cam->sight_target || !cam->sight_target[0])
	{
		gi.positioned_sound (cam->s.origin, cam, CHAN_AUTO, gi.soundindex (cam->name), 1.0f, ATTN_NONE, 0);
		return;
	}

	/* MonkeyMod has no EP_GetCharacterByName; match by entity name/targetname or fall back */
	talkent = NULL;
	for (i = 1; i < globals.num_edicts; i++)
	{
		edict_t *e = &g_edicts[i];
		if (!e->inuse)
			continue;
		if ((e->name && !Q_stricmp (e->name, cam->sight_target)) ||
			(e->targetname && !Q_stricmp (e->targetname, cam->sight_target)))
		{
			talkent = e;
			break;
		}
	}

	if (talkent)
		gi.sound (talkent, CHAN_VOICE, gi.soundindex (cam->name), 1.0f, 1, 0);
	else
		gi.positioned_sound (cam->s.origin, cam, CHAN_AUTO, gi.soundindex (cam->name), 1.0f, ATTN_NONE, 0);
}

static void KPX_CutsceneUpdateAllClients (void)
{
	int		i;
	int		maxcl;
	edict_t	*cl_ent;

	if (!maxclients)
		return;

	maxcl = (int)maxclients->value;
	if (maxcl > MAX_CLIENTS)
		maxcl = MAX_CLIENTS;

	for (i = 1; i <= maxcl; i++)
	{
		cl_ent = &g_edicts[i];
		if (!cl_ent->inuse || !cl_ent->client || !cl_ent->client->pers.connected)
			continue;
		if (KPX_IsNoSpecLocked (cl_ent))
			continue;

		if (cl_ent->client->kpx_in_cutscene)
			MoveClientToCutSceneCamera (cl_ent, kpx_cut_scene_fov);
		else
			KPX_CutsceneAttachClient (cl_ent);
	}
}

/*
=================
MoveClientToCutScene
=================
*/
void MoveClientToCutScene (edict_t *ent)
{
	MoveClientToCutSceneCamera (ent, kpx_cut_scene_fov);
}

/*
=================
MoveClientToCutSceneCamera
=================
*/
void MoveClientToCutSceneCamera (edict_t *ent, int fov)
{
	gclient_t	*cl;

	if (!ent || !ent->inuse || !ent->client)
		return;

	cl = ent->client;

	if (fov <= 0)
		fov = (kpx_cut_scene_fov > 0) ? kpx_cut_scene_fov : 90;

	cl->ps.fov = (float)fov;

	VectorCopy (level.cut_scene_origin, ent->s.origin);
	VectorCopy (level.cut_scene_origin, ent->s.old_origin);
	KPX_SetClientPmoveOrigin (cl, level.cut_scene_origin);
	VectorClear (ent->velocity);
	KPX_SetClientPmoveVelocity (cl, vec3_origin);

	VectorCopy (level.cut_scene_angle, cl->ps.viewangles);
	VectorCopy (level.cut_scene_angle, ent->s.angles);
	VectorSet (cl->ps.viewoffset, 0.0f, 0.0f, 40.0f);
	VectorClear (cl->ps.kick_angles);

	cl->ps.pmove.pm_type = PM_FREEZE;

	cl->ps.gunindex = 0;
	cl->ps.num_parts = 0;
	cl->ps.blend[3] = 0.0f;
	cl->ps.rdflags &= ~RDF_UNDERWATER;

	/* clean up active powerup/grenade state like SDK */
	cl->quad_framenum = 0;
	cl->invincible_framenum = 0;
	cl->breather_framenum = 0;
	cl->enviro_framenum = 0;
	cl->grenade_blew_up = false;
	cl->grenade_time = 0.0f;
	cl->quadfire_framenum = 0.0f;

	gi.linkentity (ent);
}

/*
=================
KPX_CutsceneAttachClient
=================
*/
void KPX_CutsceneAttachClient (edict_t *ent)
{
	gclient_t	*cl;
	int			slot;

	if (!ent || !ent->inuse || !ent->client || !ent->client->pers.connected)
		return;

	if (!level.cut_scene_time || !KPX_CutscenesEnabled () || level.intermissiontime)
		return;

	if (KPX_IsNoSpecLocked (ent))
		return;

	cl = ent->client;

	if (cl->kpx_in_cutscene)
	{
		MoveClientToCutSceneCamera (ent, kpx_cut_scene_fov);
		return;
	}

	/* Exit chasecam cleanly before saving spectator state */
	if (cl->chase_target)
		ChaseStop (ent);

	VectorCopy (ent->s.origin, cl->kpx_cs_oldpos);
	VectorCopy (cl->v_angle, cl->kpx_cs_oldangles);
	cl->kpx_cs_oldfov = (cl->ps.fov >= 1.0f && cl->ps.fov <= 160.0f) ? cl->ps.fov : 90.0f;
	cl->kpx_cs_oldsolid = ent->solid;
	cl->kpx_cs_oldmovetype = ent->movetype;
	cl->kpx_cs_oldtakedamage = ent->takedamage;

	slot = (int)(ent - g_edicts) - 1;
	if (slot >= 0 && slot < MAX_CLIENTS)
	{
		kpx_cs_extra[slot].old_svflags = ent->svflags;
		kpx_cs_extra[slot].old_pm_type = cl->ps.pmove.pm_type;
		VectorCopy (cl->ps.viewoffset, kpx_cs_extra[slot].old_viewoffset);
		kpx_cs_extra[slot].valid = true;
	}

	cl->kpx_in_cutscene = true;

	/* Hide and make non-solid/invulnerable so clients at camera origin never block or hurt each other */
	ent->solid = SOLID_NOT;
	ent->movetype = MOVETYPE_NOCLIP;
	ent->takedamage = DAMAGE_NO;
	ent->svflags |= SVF_NOCLIENT;
	ent->s.effects = 0;
	ent->s.renderfx = 0;
	ent->s.sound = 0;
	cl->weapon_sound = 0;

	MoveClientToCutSceneCamera (ent, kpx_cut_scene_fov);
}

/*
=================
KPX_CutsceneDetachClient
=================
*/
void KPX_CutsceneDetachClient (edict_t *ent)
{
	gclient_t	*cl;
	int			slot;
	int			i;
	qboolean	is_spec;
	qboolean	is_dead;

	if (!ent || !ent->client)
		return;

	cl = ent->client;
	slot = (int)(ent - g_edicts) - 1;

	if (!cl->kpx_in_cutscene)
	{
		if (slot >= 0 && slot < MAX_CLIENTS)
			kpx_cs_extra[slot].valid = false;
		return;
	}

	cl->kpx_in_cutscene = false;

	is_spec = (cl->pers.spectator == SPECTATING) ? true : false;
	is_dead = (ent->deadflag != DEAD_NO) ? true : false;

	VectorCopy (cl->kpx_cs_oldpos, ent->s.origin);
	VectorCopy (cl->kpx_cs_oldpos, ent->s.old_origin);
	KPX_SetClientPmoveOrigin (cl, cl->kpx_cs_oldpos);
	VectorClear (ent->velocity);
	KPX_SetClientPmoveVelocity (cl, vec3_origin);

	VectorCopy (cl->kpx_cs_oldangles, cl->v_angle);
	VectorCopy (cl->kpx_cs_oldangles, cl->ps.viewangles);
	ent->s.angles[PITCH] = 0.0f;
	ent->s.angles[YAW] = cl->kpx_cs_oldangles[YAW];
	ent->s.angles[ROLL] = 0.0f;

	for (i = 0; i < 3; i++)
		cl->ps.pmove.delta_angles[i] = ANGLE2SHORT (cl->kpx_cs_oldangles[i] - cl->resp.cmd_angles[i]);

	cl->ps.fov = (cl->kpx_cs_oldfov >= 1.0f && cl->kpx_cs_oldfov <= 160.0f) ? cl->kpx_cs_oldfov : 90.0f;

	if (is_spec)
	{
		/* Keep spectator non-solid/invisible even if they switched to spectate mid-cutscene */
		ent->solid = SOLID_NOT;
		ent->movetype = MOVETYPE_NOCLIP;
		ent->takedamage = DAMAGE_NO;
		ent->svflags |= SVF_NOCLIENT;
		cl->ps.pmove.pm_type = PM_SPECTATOR;
		cl->ps.gunindex = 0;
		cl->ps.num_parts = 0;
		if (slot >= 0 && slot < MAX_CLIENTS)
		{
			if (kpx_cs_extra[slot].valid)
				VectorCopy (kpx_cs_extra[slot].old_viewoffset, cl->ps.viewoffset);
			kpx_cs_extra[slot].valid = false;
		}
	}
	else if (is_dead)
	{
		ent->solid = cl->kpx_cs_oldsolid;
		ent->movetype = cl->kpx_cs_oldmovetype;
		ent->takedamage = cl->kpx_cs_oldtakedamage;
		cl->ps.gunindex = 0;
		cl->ps.num_parts = 0;

		if (slot >= 0 && slot < MAX_CLIENTS && kpx_cs_extra[slot].valid)
		{
			if (kpx_cs_extra[slot].old_svflags & SVF_NOCLIENT)
				ent->svflags |= SVF_NOCLIENT;
			else
				ent->svflags &= ~SVF_NOCLIENT;
			VectorCopy (kpx_cs_extra[slot].old_viewoffset, cl->ps.viewoffset);
			cl->ps.pmove.pm_type = kpx_cs_extra[slot].old_pm_type;
			kpx_cs_extra[slot].valid = false;
		}
		else
		{
			ent->svflags &= ~SVF_NOCLIENT;
			cl->ps.pmove.pm_type = PM_DEAD;
		}

		if (cl->ps.pmove.pm_type == PM_FREEZE || cl->ps.pmove.pm_type == PM_NORMAL)
			cl->ps.pmove.pm_type = PM_DEAD;
	}
	else
	{
		ent->solid = cl->kpx_cs_oldsolid;
		ent->movetype = cl->kpx_cs_oldmovetype;
		ent->takedamage = cl->kpx_cs_oldtakedamage;

		if (slot >= 0 && slot < MAX_CLIENTS && kpx_cs_extra[slot].valid)
		{
			if (kpx_cs_extra[slot].old_svflags & SVF_NOCLIENT)
				ent->svflags |= SVF_NOCLIENT;
			else
				ent->svflags &= ~SVF_NOCLIENT;
			VectorCopy (kpx_cs_extra[slot].old_viewoffset, cl->ps.viewoffset);
			cl->ps.pmove.pm_type = kpx_cs_extra[slot].old_pm_type;
			kpx_cs_extra[slot].valid = false;
		}
		else
		{
			ent->svflags &= ~SVF_NOCLIENT;
			cl->ps.pmove.pm_type = (ent->movetype == MOVETYPE_NOCLIP) ? PM_SPECTATOR : PM_NORMAL;
		}

		if (cl->ps.pmove.pm_type == PM_FREEZE)
			cl->ps.pmove.pm_type = (ent->movetype == MOVETYPE_NOCLIP) ? PM_SPECTATOR : PM_NORMAL;
	}

	ent->s.event = EV_OTHER_TELEPORT;
	cl->ps.stats[STAT_HIDE_HUD] = 0;
	cl->latched_buttons = 0;

	if (ent->inuse)
	{
		gi.linkentity (ent);

		if (!is_spec && !is_dead && ent->solid != SOLID_NOT && cl->pers.weapon)
			KPX_CutsceneRestoreWeaponModel (ent);
	}
}

/*
=================
BeginCutScene
=================
*/
void BeginCutScene (edict_t *ent)
{
	if (!ent || !ent->inuse || !KPX_CutscenesEnabled ())
		return;

	kpx_cut_scene_camera_switch = 1;
	kpx_cut_scene_camera = ent;
	kpx_cut_scene_fov = (ent->deadticks > 0) ? ent->deadticks : 90;
	kpx_cam_fadeout_started = false;

	level.cut_scene_start_time = level.time;
	level.cut_scene_time = level.time + 0.1f;
	level.cut_scene_end_count = 0.0f;

	ent->alphalevel = level.time + ent->reactdelay;

	VectorCopy (ent->s.angles, ent->save_avel);
	VectorCopy (ent->s.origin, ent->savecameraorigin);
	kpx_cam_saved = true;

	if (ent->cameraangle[0])
		ent->s.angles[0] += ent->cameraangle[0];
	if (ent->cameraangle[1])
		ent->s.angles[1] += ent->cameraangle[1];
	if (ent->cameraangle[2])
		ent->s.angles[2] += ent->cameraangle[2];

	FollowEnt (ent);

	VectorCopy (ent->s.angles, level.cut_scene_angle);
	VectorCopy (ent->s.origin, level.cut_scene_origin);
	VectorCopy (ent->s.angles, level.cut_scene_camera_angle);
	VectorCopy (ent->s.origin, level.cut_scene_camera_origin);

	KPX_CutsceneUpdateAllClients ();
}

/*
=================
NewCutSceneCamera
=================
*/
void NewCutSceneCamera (edict_t *ent)
{
	if (!ent || !ent->inuse)
		return;

	kpx_cut_scene_camera_switch = 1;
	kpx_cut_scene_camera = ent;
	kpx_cut_scene_fov = (ent->deadticks > 0) ? ent->deadticks : 90;
	kpx_cam_fadeout_started = false;

	VectorCopy (ent->s.angles, ent->save_avel);
	VectorCopy (ent->s.origin, ent->savecameraorigin);
	kpx_cam_saved = true;

	level.cut_scene_time = level.time + 0.1f;

	ent->alphalevel = level.time + ent->reactdelay;

	if (ent->cameraangle[0])
		ent->s.angles[0] += ent->cameraangle[0];
	if (ent->cameraangle[1])
		ent->s.angles[1] += ent->cameraangle[1];
	if (ent->cameraangle[2])
		ent->s.angles[2] += ent->cameraangle[2];

	FollowEnt (ent);

	VectorCopy (ent->s.angles, level.cut_scene_angle);
	VectorCopy (ent->s.origin, level.cut_scene_origin);
	VectorCopy (ent->s.angles, level.cut_scene_camera_angle);
	VectorCopy (ent->s.origin, level.cut_scene_camera_origin);

	KPX_CutsceneUpdateAllClients ();
}

/*
=================
AdjustCutSceneCamera
=================
*/
void AdjustCutSceneCamera (edict_t *ent)
{
	if (!ent || !ent->inuse)
	{
		EndCutScene (NULL);
		return;
	}

	if (ent->accel)
	{
		if (ent->delay < (level.time - ent->timestamp))
		{
			if ((ent->delay + ent->reactdelay) < (level.time - ent->timestamp))
			{
				if (ent->speed > 0.0f)
				{
					ent->speed -= ent->decel * FRAMETIME;
					if (ent->speed < 0.0f)
						ent->speed = 0.0f;
				}
			}
			else if (ent->speed < 1.0f)
			{
				ent->speed += ent->accel * FRAMETIME;
				if (ent->speed > 1.0f)
					ent->speed = 1.0f;
			}
		}
	}

	kpx_cut_scene_camera_switch = 0;

	level.cut_scene_time = level.time + 0.1f;

	if (ent->rotate[0])
		ent->s.angles[0] += ent->rotate[0] * FRAMETIME * ent->speed;
	if (ent->rotate[1])
		ent->s.angles[1] += ent->rotate[1] * FRAMETIME * ent->speed;
	if (ent->rotate[2])
		ent->s.angles[2] += ent->rotate[2] * FRAMETIME * ent->speed;

	VectorMA (ent->s.origin, FRAMETIME * ent->speed, ent->cameravel, ent->s.origin);

	if (ent->cameravelrel[0])
	{
		vec3_t	forward;

		AngleVectors (ent->s.angles, forward, NULL, NULL);
		VectorMA (ent->s.origin, ent->cameravelrel[0] * FRAMETIME * ent->speed, forward, ent->s.origin);
	}

	if (ent->cameravelrel[1])
	{
		vec3_t	right;

		AngleVectors (ent->s.angles, NULL, right, NULL);
		VectorMA (ent->s.origin, ent->cameravelrel[1] * FRAMETIME * ent->speed, right, ent->s.origin);
	}

	if (ent->cameravelrel[2])
	{
		vec3_t	up;

		AngleVectors (ent->s.angles, NULL, NULL, up);
		VectorMA (ent->s.origin, ent->cameravelrel[2] * FRAMETIME * ent->speed, up, ent->s.origin);
	}

	FollowEnt (ent);

	VectorCopy (ent->s.angles, level.cut_scene_angle);
	VectorCopy (ent->s.origin, level.cut_scene_origin);
	VectorCopy (ent->s.angles, level.cut_scene_camera_angle);
	VectorCopy (ent->s.origin, level.cut_scene_camera_origin);

	/* Fade out */
	if (ent->duration > 0.0f && !kpx_cam_fadeout_started)
	{
		if ((level.time + ent->duration) > ent->alphalevel)
		{
			level.totalfade = ent->duration;
			kpx_fadeendtime = level.time + level.totalfade;
			level.fadeendtime = (int)(kpx_fadeendtime + 0.5f);
			level.inversefade = 1.0f;
			kpx_cam_fadeout_started = true;
		}
	}

	KPX_CutsceneUpdateAllClients ();
}

/*
=================
EndCutScene
=================
*/
void EndCutScene (edict_t *ent)
{
	int		i;
	int		maxcl;
	edict_t	*cl_ent;

	/* Restore camera start transform if still pending */
	KPX_CutsceneRestoreCameraTransform (ent);

	/* Stop the driving trigger so skipped cutscenes never re-enter CutSceneThink */
	if (level.cut_scene_trigger)
	{
		if (level.cut_scene_trigger->inuse && level.cut_scene_trigger->think == CutSceneThink)
		{
			level.cut_scene_trigger->think = NULL;
			level.cut_scene_trigger->nextthink = 0.0f;
		}
		level.cut_scene_trigger = NULL;
	}

	level.cut_scene_time = 0.0f;
	level.cut_scene_start_time = 0.0f;
	kpx_cut_scene_camera = NULL;
	kpx_cut_scene_fov = 90;
	kpx_cam_fadeout_started = false;

	/* Clear fade state so players are never left stuck on a black screen */
	level.inversefade = 0.0f;
	level.totalfade = 0.0f;
	level.fadeendtime = 0;
	kpx_fadeendtime = 0.0f;

	/* Suppress client view interpolation across the exit camera cut for 5 server frames */
	kpx_cut_scene_camera_switch = 1;
	level.cut_scene_end_count = 5.0f;
	kpx_cs_end_framenum = level.framenum;

	if (!maxclients)
		return;

	maxcl = (int)maxclients->value;
	if (maxcl > MAX_CLIENTS)
		maxcl = MAX_CLIENTS;

	for (i = 1; i <= maxcl; i++)
	{
		cl_ent = &g_edicts[i];
		if (cl_ent->client && cl_ent->client->kpx_in_cutscene)
			KPX_CutsceneDetachClient (cl_ent);
	}
}

/*
=================
KPX_CutsceneLevelReset
=================
*/
void KPX_CutsceneLevelReset (void)
{
	kpx_cut_scene_camera_switch = 0;
	kpx_cut_scene_fov = 90;
	kpx_fadeendtime = 0.0f;
	kpx_cut_scene_camera = NULL;
	kpx_cam_saved = false;
	kpx_cam_fadeout_started = false;
	kpx_cs_end_framenum = 0;
	memset (kpx_cs_extra, 0, sizeof(kpx_cs_extra));

	level.cut_scene_time = 0.0f;
	level.cut_scene_start_time = 0.0f;
	VectorClear (level.cut_scene_origin);
	VectorClear (level.cut_scene_angle);
	VectorClear (level.cut_scene_camera_origin);
	VectorClear (level.cut_scene_camera_angle);
	level.cut_scene_end_count = 0.0f;
	level.fadeendtime = 0;
	level.totalfade = 0.0f;
	level.inversefade = 0.0f;
	level.cut_scene_trigger = NULL;
}

/*
=================
KPX_CutsceneClientThink

Called near the top of ClientThink.
Returns true if the client is in a cutscene and normal movement should be skipped.
=================
*/
qboolean KPX_CutsceneClientThink (edict_t *ent, usercmd_t *ucmd)
{
	gclient_t	*cl;

	if (!ent || !ent->client)
		return false;

	cl = ent->client;

	KPX_CutsceneTickEndCount ();

	if (!level.cut_scene_time)
	{
		if (cl->kpx_in_cutscene)
			KPX_CutsceneDetachClient (ent);
		return false;
	}

	if (!KPX_CutsceneCheckIntegrity ())
		return false;

	if (KPX_IsNoSpecLocked (ent))
		return false;

	if (cl->chase_target)
		ChaseStop (ent);

	if (!cl->kpx_in_cutscene)
		KPX_CutsceneAttachClient (ent);

	cl->ps.pmove.pm_type = PM_FREEZE;
	KPX_SetClientPmoveOrigin (cl, level.cut_scene_origin);
	KPX_SetClientPmoveVelocity (cl, vec3_origin);
	VectorCopy (level.cut_scene_angle, cl->ps.viewangles);
	cl->weapon_sound = 0;
	cl->pers.idle = 0;

	/* Allow skipping after 5 seconds with any button; route through EndCutScene */
	if (ucmd && (level.time > level.cut_scene_start_time + 5.0f) &&
		(ucmd->buttons & (BUTTON_ANY | BUTTON_ATTACK | BUTTON_USE)))
	{
		EndCutScene (kpx_cut_scene_camera);
		cl->latched_buttons = 0;
		cl->oldbuttons = ucmd->buttons;
		return true;
	}

	cl->latched_buttons = 0;
	if (ucmd)
		cl->oldbuttons = ucmd->buttons;

	return true;
}

/*
=================
KPX_CutsceneEndFrame

Called in ClientEndServerFrame right before updatescore.
Enforces camera view/stats/fade and guards against freed trigger/camera entities.
=================
*/
void KPX_CutsceneEndFrame (edict_t *ent)
{
	gclient_t	*cl;

	if (!ent || !ent->inuse || !ent->client)
		return;

	cl = ent->client;

	KPX_CutsceneTickEndCount ();

	if (level.cut_scene_time)
		KPX_CutsceneCheckIntegrity ();

	if (KPX_IsNoSpecLocked (ent))
		return;

	if (level.cut_scene_time)
	{
		if (cl->chase_target)
			ChaseStop (ent);

		if (!cl->kpx_in_cutscene && cl->pers.connected)
			KPX_CutsceneAttachClient (ent);

		if (cl->kpx_in_cutscene)
		{
			VectorCopy (level.cut_scene_origin, ent->s.origin);
			KPX_SetClientPmoveOrigin (cl, level.cut_scene_origin);
			KPX_SetClientPmoveVelocity (cl, vec3_origin);

			VectorCopy (level.cut_scene_angle, cl->ps.viewangles);
			VectorCopy (level.cut_scene_angle, ent->s.angles);
			VectorSet (cl->ps.viewoffset, 0.0f, 0.0f, 40.0f);
			VectorClear (cl->ps.kick_angles);

			cl->ps.pmove.pm_type = PM_FREEZE;
			cl->ps.fov = (float)((kpx_cut_scene_fov > 0) ? kpx_cut_scene_fov : 90);
			cl->ps.gunindex = 0;
			cl->ps.num_parts = 0;
			cl->ps.rdflags &= ~RDF_UNDERWATER;
			cl->ps.blend[0] = cl->ps.blend[1] = cl->ps.blend[2] = cl->ps.blend[3] = 0.0f;

			ent->s.effects = 0;
			ent->s.renderfx = 0;
			ent->s.sound = 0;
			cl->weapon_sound = 0;
			cl->pers.idle = 0;
		}
	}
	else if (cl->kpx_in_cutscene)
	{
		KPX_CutsceneDetachClient (ent);
	}

	/* Cutscene screen fade (fade-in / fade-out) */
	if (kpx_fadeendtime > level.time && level.totalfade > 0.0f)
	{
		float	alpha;

		if (level.inversefade)
			alpha = 1.0f - ((kpx_fadeendtime - level.time) / level.totalfade);
		else
			alpha = (kpx_fadeendtime - level.time) / level.totalfade;

		if (alpha < 0.0f)
			alpha = 0.0f;
		else if (alpha > 1.0f)
			alpha = 1.0f;

		SV_AddBlend (0.0f, 0.0f, 0.0f, alpha, cl->ps.blend);
	}
	else if (level.inversefade)
	{
		if (level.cut_scene_time)
			SV_AddBlend (0.0f, 0.0f, 0.0f, 1.0f, cl->ps.blend);
		else
			level.inversefade = 0.0f;
	}

	/* Cutscene HUD hide & camera-switch interpolation suppress stats */
	if (level.cut_scene_time || (kpx_fadeendtime > level.time))
		cl->ps.stats[STAT_HIDE_HUD] = 1;
	else
		cl->ps.stats[STAT_HIDE_HUD] = 0;

	if ((level.cut_scene_time || level.cut_scene_end_count > 0.0f) && kpx_cut_scene_camera_switch)
		cl->ps.stats[STAT_SWITCH_CAMERA] = 1;
	else
		cl->ps.stats[STAT_SWITCH_CAMERA] = 0;
}

/*
=================
CutSceneThink
=================
*/
static void CutSceneThink (edict_t *ent)
{
	if (!KPX_CutscenesEnabled () || level.intermissiontime ||
		!ent->target_ent || !ent->target_ent->inuse)
	{
		ent->think = NULL;
		ent->nextthink = 0.0f;
		EndCutScene (ent->target_ent);
		return;
	}

	ent->wait -= 1.0f;
	if (ent->wait <= 0.0f)
	{
		edict_t	*next_cam;

		if (ent->debugprint)
		{
			vec3_t	neworigin;

			VectorCopy (ent->target_ent->s.origin, neworigin);
			neworigin[2] += 40.0f;
			gi.dprintf ("Camera \"%s\" end position %s\n",
				ent->target_ent->targetname ? ent->target_ent->targetname : "",
				vtos (neworigin));
			gi.dprintf ("Camera \"%s\" end angles %s\n",
				ent->target_ent->targetname ? ent->target_ent->targetname : "",
				vtos (ent->target_ent->s.angles));
		}

		/* Restore finished camera start position and angles */
		KPX_CutsceneRestoreCameraTransform (ent->target_ent);

		/* Find next chained camera */
		next_cam = KPX_CutsceneFindByTargetname (ent->target_ent->target);
		if (next_cam)
		{
			ent->target_ent = next_cam;
			ent->target_ent->target2_ent = KPX_CutsceneFindByTargetname (ent->target_ent->target2);

			ent->wait = ent->target_ent->wait * 10.0f;
			if (ent->wait <= 0.0f)
				ent->wait = 5.0f * 10.0f;

			ent->target_ent->timestamp = level.time;
			ent->target_ent->speed = (ent->target_ent->accel != 0.0f) ? 0.0f : 1.0f;

			NewCutSceneCamera (ent->target_ent);
			ent->nextthink = level.time + 0.1f;

			KPX_CutscenePlayCameraSound (ent->target_ent);
			return;
		}

		/* No more cameras or next target not found */
		ent->think = NULL;
		ent->nextthink = 0.0f;
		EndCutScene (ent->target_ent);
	}
	else
	{
		AdjustCutSceneCamera (ent->target_ent);
		if (level.cut_scene_time)
			ent->nextthink = level.time + 0.1f;
	}
}

/*
=================
CutSceneThinkStart
=================
*/
static void CutSceneThinkStart (edict_t *ent)
{
	edict_t	*cam;

	if (!ent || !KPX_CutscenesEnabled ())
		return;

	if (level.intermissiontime || level.cut_scene_time)
		return;

	if (!ent->count)
		return;

	cam = KPX_CutsceneFindByTargetname (ent->target);
	if (!cam)
		return;

	ent->target_ent = cam;

	if (ent->count > 0)
		ent->count--;

	if (ent->duration > 0.0f)
	{
		level.inversefade = 0.0f;
		level.totalfade = ent->duration;
		kpx_fadeendtime = level.time + level.totalfade;
		level.fadeendtime = (int)(kpx_fadeendtime + 0.5f);
	}

	ent->target_ent->target2_ent = KPX_CutsceneFindByTargetname (ent->target_ent->target2);

	ent->target_ent->timestamp = level.time;
	ent->target_ent->speed = (ent->target_ent->accel != 0.0f) ? 0.0f : 1.0f;

	KPX_CutscenePlayCameraSound (ent->target_ent);

	ent->wait = ent->target_ent->wait * 10.0f;
	if (ent->wait <= 0.0f)
		ent->wait = 5.0f * 10.0f;

	/* Arm trigger before BeginCutScene so integrity checks see valid trigger/think */
	ent->think = CutSceneThink;
	ent->nextthink = level.time + 0.1f;
	level.cut_scene_trigger = ent;

	BeginCutScene (ent->target_ent);
}

static void Touch_CutScene (edict_t *ent, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (!KPX_CutscenesEnabled ())
		return;

	if (!other || !other->client || other->deadflag || other->client->pers.spectator == SPECTATING)
		return;

	CutSceneThinkStart (ent);
}

static void Use_CutScene (edict_t *self, edict_t *other, edict_t *activator)
{
	if (!KPX_CutscenesEnabled ())
		return;

	CutSceneThinkStart (self);
}

/*
=================
PrecacheCutStuff
=================
*/
static void PrecacheCutStuff (char *s)
{
	char	*start;
	char	data[MAX_QPATH];
	int		len;

	if (!s || !s[0])
		return;

	while (*s)
	{
		while (*s == ' ')
			s++;
		if (!*s)
			break;

		start = s;
		while (*s && *s != ' ')
			s++;

		len = (int)(s - start);
		if (len >= MAX_QPATH || len < 5)
		{
			gi.dprintf ("PrecacheCutStuff: ignoring bad precache token\n");
			continue;
		}

		memcpy (data, start, len);
		data[len] = 0;

		if (!Q_stricmp (data + len - 3, "md2"))
			gi.modelindex (data);
		else if (!Q_stricmp (data + len - 3, "mdx"))
			gi.modelindex (data);
		else if (!Q_stricmp (data + len - 3, "wav"))
			gi.soundindex (data);
		else if (!Q_stricmp (data + len - 3, "pcx"))
			gi.imageindex (data);
	}
}

/*QUAKED misc_cutscene_trigger (0 0 1) ?

Targets a misc_cutscene_camera

  target - camera to target
  debugprint - set to 1 to print out camera end position and angles
  duration - fade in time.
*/
void SP_misc_cutscene_trigger (edict_t *self)
{
	if (!KPX_CutscenesEnabled ())
	{
		G_FreeEdict (self);
		return;
	}

	self->solid = SOLID_TRIGGER;
	if (self->model && self->model[0])
		gi.setmodel (self, self->model);
	self->svflags |= SVF_NOCLIENT;

	if (self->targetname)
		self->use = Use_CutScene;
	else
		self->touch = Touch_CutScene;

	gi.linkentity (self);

	if (!self->count)
		self->count = 1;

	PrecacheCutStuff (self->name);
}

/*QUAKED misc_use_cutscene (.5 .5 .5) (-8 -8 -8) (8 8 8)
This fixed size trigger targets a misc_cutscene_camera

  target - camera to target
  debugprint - set to 1 to print out camera end position and angles
  duration - fade in time.
*/
void SP_misc_use_cutscene (edict_t *self)
{
	if (!KPX_CutscenesEnabled ())
	{
		G_FreeEdict (self);
		return;
	}

	self->use = Use_CutScene;
	self->svflags |= SVF_NOCLIENT;

	if (!self->count)
		self->count = 1;

	PrecacheCutStuff (self->name);
}

/*QUAKED misc_cutscene_camera (0 0 1) (-16 -16 -16) (16 16 16)

Camera to be targeted from a misc_cutscene_trigger
*/
void SP_misc_cutscene_camera (edict_t *self)
{
	if (!KPX_CutscenesEnabled ())
	{
		G_FreeEdict (self);
		return;
	}

	VectorSet (self->mins, -16, -16, -16);
	VectorSet (self->maxs,  16,  16,  16);

	VectorClear (self->s.angles);

	if ((self->cameraorigin[0] != 0.0f) || (self->cameraorigin[1] != 0.0f) || (self->cameraorigin[2] != 0.0f))
	{
		VectorCopy (self->cameraorigin, self->s.origin);
		self->s.origin[2] -= 40.0f;
	}
	else
	{
		self->s.origin[0] += 8.0f;
		self->s.origin[1] += 8.0f;
		self->s.origin[2] += 8.0f;
	}

	self->solid = SOLID_NOT;
	self->svflags |= SVF_NOCLIENT;

	gi.linkentity (self);

	if (!self->deadticks)
		self->deadticks = 90;

	PrecacheCutStuff (self->name);
}
