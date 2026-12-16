/*
 * kpx_game_api.h -- KPX Layer B (GetGameAPIEx v4) dual-ABI definitions for game DLLs.
 */

#ifndef KPX_GAME_API_H
#define KPX_GAME_API_H

#include <stddef.h>

#define GAME_API_VERSION_KPX		4

#ifndef GMF_KPX_LIMITS
#define GMF_KPX_LIMITS				0x00010000u
#endif
#ifndef GMF_KPX_COORD32
#define GMF_KPX_COORD32				0x00020000u
#endif

#define KPX_MAX_LAYOUT				16384
#define KPX_DEFAULT_MAX_EDICTS		16384
#define KPX_DEFAULT_MAX_JUNIORS		16384
#define KPX_DEFAULT_MAX_OBJECT_BOUNDS	16384

typedef struct
{
	int			origin[3];		/* 29.3 fixed-point */
	int			velocity[3];	/* 29.3 fixed-point */
} kpx_pmove_coords_t;

typedef struct
{
	int			max_edicts;
	int			max_models;
	int			max_sounds;
	int			max_images;
	int			max_lightflares;
	int			max_juniors;
	int			max_clients;
	int			max_object_bounds;
	int			coord_bits;
	int			cs_models;
	int			cs_sounds;
	int			cs_images;
	int			cs_modelskins;
	int			cs_lights;
	int			cs_items;
	int			cs_playerskins;
	int			cs_lightflares;
	int			cs_juniors;
	int			cs_general;
	int			max_configstrings;
} kpx_game_limits_t;

typedef struct
{
	int					apiversion;
	int					struct_size;
	game_import_t		base;
	kpx_game_limits_t	limits;
	void				(*PmoveEx) (pmove_t *pmove, int origin32[3], int velocity32[3]);
} game_import_ex_t;

typedef struct
{
	int					apiversion;
	int					struct_size;
	game_export_t		base;
	unsigned int		kpx_flags;
	int					client_pmove_ex_offset;
} game_export_ex_t;

extern qboolean			kpx_active;
extern kpx_game_limits_t kpx_limits;
extern void				(*kpx_PmoveEx) (pmove_t *pmove, int origin32[3], int velocity32[3]);
extern int				kpx_num_flares;

game_export_ex_t *GetGameAPIEx (game_import_ex_t *import_ex);

static __inline short KPX_ClampShort (int v)
{
	if (v > 32767)
		return 32767;
	if (v < -32768)
		return -32768;
	return (short)v;
}

static __inline int KPX_FloatToCoord32 (float v)
{
	return (int)(v * 8.0f);
}

static __inline float KPX_Coord32ToFloat (int v)
{
	return (float)v * 0.125f;
}

static __inline int KPX_MAX_EDICTS (void)
{
	return kpx_active ? kpx_limits.max_edicts : MAX_EDICTS;
}

static __inline int KPX_MAX_LIGHTFLARES (void)
{
	return kpx_active ? kpx_limits.max_lightflares : MAX_LIGHTFLARES;
}

static __inline int KPX_MAX_JUNIORS (void)
{
	return kpx_active ? kpx_limits.max_juniors : MAX_JUNIOR_STRINGS;
}

static __inline int KPX_CS_MODELS (void)
{
	return kpx_active ? kpx_limits.cs_models : CS_MODELS;
}

static __inline int KPX_CS_SOUNDS (void)
{
	return kpx_active ? kpx_limits.cs_sounds : CS_SOUNDS;
}

static __inline int KPX_CS_IMAGES (void)
{
	return kpx_active ? kpx_limits.cs_images : CS_IMAGES;
}

static __inline int KPX_CS_MODELSKINS (void)
{
	return kpx_active ? kpx_limits.cs_modelskins : CS_MODELSKINS;
}

static __inline int KPX_CS_LIGHTS (void)
{
	return kpx_active ? kpx_limits.cs_lights : CS_LIGHTS;
}

static __inline int KPX_CS_ITEMS (void)
{
	return kpx_active ? kpx_limits.cs_items : CS_ITEMS;
}

static __inline int KPX_CS_PLAYERSKINS (void)
{
	return kpx_active ? kpx_limits.cs_playerskins : CS_PLAYERSKINS;
}

static __inline int KPX_CS_LIGHTFLARES (void)
{
	return kpx_active ? kpx_limits.cs_lightflares : CS_LIGHTFLARES;
}

static __inline int KPX_CS_JUNIORS (void)
{
	return kpx_active ? kpx_limits.cs_juniors : CS_JUNIORS;
}

static __inline int KPX_CS_GENERAL (void)
{
	return kpx_active ? kpx_limits.cs_general : CS_GENERAL;
}

#endif /* KPX_GAME_API_H */
