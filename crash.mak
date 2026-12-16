OUT = build-crash
OBJ = $(OUT)\obj

CFLAGS = /nologo /TC /O2 /Oi /GS- /MT /W3 /arch:SSE2 /fp:precise /D WIN32 /D _WINDOWS /D NDEBUG \
	/D JB_MOD_CRASH /I crash06 /I . \
	/D _CRT_SECURE_NO_WARNINGS /D _CRT_NONSTDC_NO_DEPRECATE /wd4244 /wd4305 /wd4018 /wd4996 \
	/wd4101 /wd4102 /wd4715 /wd4133 /wd4047
LFLAGS = /nologo /DLL /MACHINE:X86 /SUBSYSTEM:WINDOWS /DEF:..\game.def /OPT:REF /OPT:ICF /SAFESEH:NO \
	/NODEFAULTLIB:LIBC
LIBS = ..\crash06\navlib\navlib.lib legacy_stdio_definitions.lib oldnames.lib winmm.lib kernel32.lib user32.lib

OBJS = \
	$(OBJ)\ai_bitch.obj $(OBJ)\ai_bum_sit.obj $(OBJ)\ai_dog.obj $(OBJ)\ai_punk.obj \
	$(OBJ)\ai_runt.obj $(OBJ)\ai_shorty.obj $(OBJ)\ai_thug.obj $(OBJ)\ai_thug_sit.obj \
	$(OBJ)\ai_whore.obj $(OBJ)\crash_cmds.obj $(OBJ)\crash_gameplay.obj $(OBJ)\crash_hud.obj \
	$(OBJ)\crash_main.obj $(OBJ)\crash_radio.obj $(OBJ)\ep_all.obj $(OBJ)\ep_crystalpalace.obj \
	$(OBJ)\ep_log.obj $(OBJ)\ep_posionville.obj $(OBJ)\ep_radiocity.obj $(OBJ)\ep_shipyards.obj \
	$(OBJ)\ep_skidrow.obj $(OBJ)\ep_steeltown.obj $(OBJ)\ep_trainyard.obj $(OBJ)\file.obj \
	$(OBJ)\g_ai.obj $(OBJ)\g_ai_ents.obj $(OBJ)\g_ai_fight.obj $(OBJ)\g_ai_memory.obj \
	$(OBJ)\g_cast.obj $(OBJ)\g_chase.obj $(OBJ)\g_cmds.obj $(OBJ)\g_combat.obj \
	$(OBJ)\g_func.obj $(OBJ)\g_items.obj $(OBJ)\g_joe_misc.obj $(OBJ)\g_main.obj \
	$(OBJ)\g_misc.obj $(OBJ)\g_pawn.obj $(OBJ)\g_phys.obj $(OBJ)\g_save.obj \
	$(OBJ)\g_spawn.obj $(OBJ)\g_svcmds.obj $(OBJ)\g_target.obj $(OBJ)\g_teamplay.obj \
	$(OBJ)\g_trigger.obj $(OBJ)\g_utils.obj $(OBJ)\g_weapon.obj $(OBJ)\kpx_balance.obj $(OBJ)\m_bbox.obj \
	$(OBJ)\m_move.obj $(OBJ)\p_client.obj $(OBJ)\p_hud.obj $(OBJ)\p_view.obj \
	$(OBJ)\p_weapon.obj $(OBJ)\q_shared.obj $(OBJ)\unlagged.obj $(OBJ)\vehicles.obj \
	$(OBJ)\voice.obj $(OBJ)\voice_bitch.obj $(OBJ)\voice_punk.obj \
	$(OBJ)\jb_main.obj $(OBJ)\jb_nav.obj $(OBJ)\jb_persona.obj \
	$(OBJ)\jb_brain.obj $(OBJ)\jb_combat.obj $(OBJ)\jb_population.obj $(OBJ)\jb_crash.obj

LINK_OBJS = \
	obj\ai_bitch.obj obj\ai_bum_sit.obj obj\ai_dog.obj obj\ai_punk.obj \
	obj\ai_runt.obj obj\ai_shorty.obj obj\ai_thug.obj obj\ai_thug_sit.obj \
	obj\ai_whore.obj obj\crash_cmds.obj obj\crash_gameplay.obj obj\crash_hud.obj \
	obj\crash_main.obj obj\crash_radio.obj obj\ep_all.obj obj\ep_crystalpalace.obj \
	obj\ep_log.obj obj\ep_posionville.obj obj\ep_radiocity.obj obj\ep_shipyards.obj \
	obj\ep_skidrow.obj obj\ep_steeltown.obj obj\ep_trainyard.obj obj\file.obj \
	obj\g_ai.obj obj\g_ai_ents.obj obj\g_ai_fight.obj obj\g_ai_memory.obj \
	obj\g_cast.obj obj\g_chase.obj obj\g_cmds.obj obj\g_combat.obj \
	obj\g_func.obj obj\g_items.obj obj\g_joe_misc.obj obj\g_main.obj \
	obj\g_misc.obj obj\g_pawn.obj obj\g_phys.obj obj\g_save.obj \
	obj\g_spawn.obj obj\g_svcmds.obj obj\g_target.obj obj\g_teamplay.obj \
	obj\g_trigger.obj obj\g_utils.obj obj\g_weapon.obj obj\kpx_balance.obj obj\m_bbox.obj \
	obj\m_move.obj obj\p_client.obj obj\p_hud.obj obj\p_view.obj \
	obj\p_weapon.obj obj\q_shared.obj obj\unlagged.obj obj\vehicles.obj \
	obj\voice.obj obj\voice_bitch.obj obj\voice_punk.obj \
	obj\jb_main.obj obj\jb_nav.obj obj\jb_persona.obj \
	obj\jb_brain.obj obj\jb_combat.obj obj\jb_population.obj obj\jb_crash.obj

all: dirs $(OUT)\gamex86.dll

dirs:
	@if not exist $(OBJ) mkdir $(OBJ)

$(OUT)\gamex86.dll: $(OBJS) game.def
	cd $(OUT) && link $(LFLAGS) /out:gamex86.dll $(LINK_OBJS) $(LIBS)

$(OBJS): crash06\g_local.h crash06\game.h crash06\q_shared.h crash06\crashmod.h kpx_game_api.h
$(OBJ)\jb_main.obj $(OBJ)\jb_nav.obj $(OBJ)\jb_persona.obj $(OBJ)\jb_brain.obj $(OBJ)\jb_combat.obj $(OBJ)\jb_population.obj $(OBJ)\jb_crash.obj: bot\jb_bot.h bot\jb_adapter.h

{crash06}.c{$(OBJ)}.obj::
	cl $(CFLAGS) /Fo$(OBJ)\ /c $<

{bot}.c{$(OBJ)}.obj::
	cl $(CFLAGS) /Fo$(OBJ)\ /c $<

clean:
	@if exist $(OUT) rmdir /s /q $(OUT)
