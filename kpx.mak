OUT = build-kpx
OBJ = $(OUT)\obj

CFLAGS = /nologo /TC /O2 /Oi /GS- /MT /W3 /arch:SSE2 /fp:precise /D WIN32 /D _WINDOWS /D NDEBUG \
	/D JB_MOD_MMOD21 /D _CRT_SECURE_NO_WARNINGS /D _CRT_NONSTDC_NO_DEPRECATE /wd4244 /wd4305 /wd4018 /wd4996 \
	/wd4101 /wd4102 /wd4715
LFLAGS = /nologo /DLL /MACHINE:X86 /SUBSYSTEM:WINDOWS /DEF:..\game.def /OPT:REF /OPT:ICF /SAFESEH:NO \
	/NODEFAULTLIB:LIBC
LIBS = ..\navlib\navlib.lib legacy_stdio_definitions.lib oldnames.lib winmm.lib kernel32.lib user32.lib

OBJS = \
	$(OBJ)\ai_bum_sit.obj $(OBJ)\file.obj $(OBJ)\g_ai.obj $(OBJ)\g_cast.obj $(OBJ)\g_chase.obj \
	$(OBJ)\g_cmds.obj $(OBJ)\g_combat.obj $(OBJ)\g_func.obj $(OBJ)\g_items.obj \
	$(OBJ)\g_joe_misc.obj $(OBJ)\g_main.obj $(OBJ)\g_misc.obj $(OBJ)\g_phys.obj \
	$(OBJ)\g_save.obj $(OBJ)\g_spawn.obj $(OBJ)\g_svcmds.obj $(OBJ)\g_target.obj \
	$(OBJ)\g_teamplay.obj $(OBJ)\g_trigger.obj $(OBJ)\g_utils.obj $(OBJ)\g_weapon.obj \
	$(OBJ)\kpx_balance.obj $(OBJ)\kpx_cutscene.obj $(OBJ)\m_bbox.obj $(OBJ)\m_move.obj $(OBJ)\p_client.obj $(OBJ)\p_hud.obj \
	$(OBJ)\p_view.obj $(OBJ)\p_weapon.obj $(OBJ)\q_shared.obj $(OBJ)\tourney.obj \
	$(OBJ)\vehicles.obj $(OBJ)\voice.obj $(OBJ)\voice_bitch.obj \
	$(OBJ)\voice_punk.obj \
	$(OBJ)\jb_main.obj $(OBJ)\jb_nav.obj $(OBJ)\jb_persona.obj \
	$(OBJ)\jb_brain.obj $(OBJ)\jb_combat.obj $(OBJ)\jb_population.obj $(OBJ)\jb_crash.obj

LINK_OBJS = \
	obj\ai_bum_sit.obj obj\file.obj obj\g_ai.obj obj\g_cast.obj obj\g_chase.obj \
	obj\g_cmds.obj obj\g_combat.obj obj\g_func.obj obj\g_items.obj \
	obj\g_joe_misc.obj obj\g_main.obj obj\g_misc.obj obj\g_phys.obj \
	obj\g_save.obj obj\g_spawn.obj obj\g_svcmds.obj obj\g_target.obj \
	obj\g_teamplay.obj obj\g_trigger.obj obj\g_utils.obj obj\g_weapon.obj \
	obj\kpx_balance.obj obj\kpx_cutscene.obj obj\m_bbox.obj obj\m_move.obj obj\p_client.obj obj\p_hud.obj \
	obj\p_view.obj obj\p_weapon.obj obj\q_shared.obj obj\tourney.obj \
	obj\vehicles.obj obj\voice.obj obj\voice_bitch.obj \
	obj\voice_punk.obj \
	obj\jb_main.obj obj\jb_nav.obj obj\jb_persona.obj \
	obj\jb_brain.obj obj\jb_combat.obj obj\jb_population.obj obj\jb_crash.obj

all: dirs $(OUT)\gamex86.dll

dirs:
	@if not exist $(OBJ) mkdir $(OBJ)

$(OBJS): g_local.h q_shared.h game.h kpx_game_api.h
$(OBJ)\jb_main.obj $(OBJ)\jb_nav.obj $(OBJ)\jb_persona.obj $(OBJ)\jb_brain.obj $(OBJ)\jb_combat.obj $(OBJ)\jb_population.obj $(OBJ)\jb_crash.obj: bot\jb_bot.h bot\jb_adapter.h

$(OUT)\gamex86.dll: $(OBJS) game.def
	cd $(OUT) && link $(LFLAGS) /out:gamex86.dll $(LINK_OBJS) $(LIBS)

{.}.c{$(OBJ)}.obj::
	cl $(CFLAGS) /Fo$(OBJ)\ /c $<

{bot}.c{$(OBJ)}.obj::
	cl $(CFLAGS) /Fo$(OBJ)\ /c $<

clean:
	@if exist $(OUT) rmdir /s /q $(OUT)
