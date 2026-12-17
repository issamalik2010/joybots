#include "g_local.h"
#include "file.h"
#include <stdio.h>

#define		ADD_MOTD_LINE			3 // MH: added

void fgetline (FILE* infile, char* buffer)
{
	int		i=0;
	char	ch;

	ch = fgetc(infile);

	while ( (ch != EOF) && (ch != '\n') && (i < (MAX_STRING_LENGTH-1)) )
	{
		buffer[i++] = ch;
		ch = fgetc(infile);
	}

	if ( (ch != '\n') && (ch != EOF) )	// Keep going to the eof
		ch = fgetc(infile);

	buffer[i] = '\0';
	
	return;

}


int proccess_line(char*	buffer)
{
	// Make sure the line's not empty
	if (strlen(buffer) == 0 || buffer[0] == '\n') return COMMENT_LINE;

	// Check to see if this is a comment line
	if (buffer[0] == '/' && buffer[1] == '/')	return COMMENT_LINE;

	// Check if this is the custom map keyword
	if (strstr(buffer, ADMIN_CODE_STRING)) return ADMIN_CODE_KEYWORD;

	// Check if this is the custom map keyword
	if (strstr(buffer, CUSTOM_MAP_STRING))
		return CUSTOM_MAP_KEYWORD;

	// Check if this is the default rotation keyword
	if (strstr(buffer, DEFAULT_MAP_STRING))
		return DEFAULT_MAP_KEYWORD;

	if (strstr(buffer, DEFAULT_PASSWORD_STRING))
		return DEFAULT_PASSWORD_KEYWORD;

	if (strstr(buffer, DEFAULT_TIME_STRING))
		return DEFAULT_TIME_KEYWORD;

	if (strstr(buffer, BAN_NAME_STRING))
		return BAN_NAME_KEYWORD;

	if (strstr(buffer, BAN_IP_STRING))
		return BAN_IP_KEYWORD;

	if (strstr(buffer, DISABLE_ADMIN_STRING))
		return DISABLE_ADMIN_KEYWORD;

	if (strstr(buffer, ENABLE_PASSWORD_STRING))
		return ENABLE_PASSWORD_KEYWORD;

	if (strstr(buffer, RCONX_FILE_STRING))
		return RCONX_FILE_KEYWORD;

	if (strstr(buffer, KEEP_ADMIN_STRING))
		return KEEP_ADMIN_KEYWORD;

	if (strstr(buffer, DEFAULT_MAP_TIME_STRING))
		return DEFAULT_MAP_TIME_KEYWORD;

	// MH: map voting
	if (strstr(buffer, "allow_map_voting"))
		return ALLOW_MAP_VOTING;

	return FOUND_STRING;

}

int proccess_ini_file()
{
	FILE*	infile;		// Config file to be opened
	int	status = OK;
	int	mode = -1;
	char	buffer[MAX_STRING_LENGTH];
	char	map[32], dummy[32];
	char	filename[32],dir[32];
	cvar_t	*game_dir;


	default_map[0]=0;
	default_password[0]=0;
	admincode[0]=0;
	custom_map_filename[0]=0;
	ban_name_filename[0]=0;
	ban_ip_filename[0]=0;
	rconx_file[0]=0;

	// Set number of custom/rotation maps to 0
//	game.num_rmaps = 0;
	game.num_cmaps = 0;
	disable_admin_voting = false;
	num_maps = 0;
	num_netnames = 0;
	num_ips = 0;
	enable_password = false;
	keep_admin_status = false;
	num_MOTD_lines = 0; // MH: added
	allow_map_voting = false; // MH; added

	// Open config file
	game_dir = gi.cvar("game", "", 0);
	if (game_dir->string[0]==0)
		strcpy(dir, "main");
	else
		strcpy(dir, game_dir->string);

	Com_sprintf (filename, sizeof(filename), "%s"DIR_SLASH"crash.cfg",dir);
	infile = fopen(filename, "r");
	if (infile == NULL)	return FILE_OPEN_ERROR;
	
	// Read first line of the file
	fgetline(infile, buffer);

	while (!feof(infile))	// while there's still stuff
	{
		// MH: read MOTD
		if (mode == ADD_MOTD_LINE)
		{
			if (buffer[0] == '/' && buffer[1] == '/')
				mode = -1;
			else
			{
				if (num_MOTD_lines < 20)
				{
					strncpy(MOTD[num_MOTD_lines], buffer, sizeof(MOTD[num_MOTD_lines]) - 1);
					num_MOTD_lines++;
				}
			}
		}
		else switch (proccess_line(buffer))	// Determine what to do with the line, based offa what's in it
		{
		case ADMIN_CODE_KEYWORD:
			sscanf(buffer, "%s %s", dummy, map);	// Quick ugly hack :)
			strncpy(admincode, map, 16);
			break;
		case COMMENT_LINE:	// do nothing
			break;
		case FOUND_STRING:	// Found a string
			// MH: check MOTD start
			if (!strncmp(buffer, "MOTD", 4))
				mode = ADD_MOTD_LINE;
//			if (mode == ADD_CUSTOM)
//				add_to_custom_maps(buffer);
			break;
		case DEFAULT_MAP_KEYWORD:
			sscanf(buffer, "%s %s", dummy, map);	// Quick ugly hack :)
			strncpy(default_map, map, 32);
			gi.dprintf("Default map:                  %s\n", default_map);
			break;
		case DEFAULT_PASSWORD_KEYWORD:
			sscanf(buffer, "%s %s", dummy, map);	// Quick ugly hack :)
			strncpy(default_password, map, 16);
			break;
		case DEFAULT_TIME_KEYWORD:
			sscanf(buffer, "%s %s", dummy, map);	// Quick ugly hack :)
			strncpy(default_timelimit, map, 16);
			gi.dprintf("Default round timelimit:      %s\n", default_timelimit);
			break;
		case DEFAULT_MAP_TIME_KEYWORD:
			sscanf(buffer, "%s %s", dummy, map);	// Quick ugly hack :)
			strncpy(default_map_timelimit, map, 16);
			gi.dprintf("Default map timelimit:        %s\n", default_map_timelimit);
			break;
		case CUSTOM_MAP_KEYWORD: // add maps to custom map list
			sscanf(buffer, "%s %s", dummy, map);	// Quick ugly hack :)
			strncpy(custom_map_filename, map, 32);
			break;
		case BAN_NAME_KEYWORD: 
			sscanf(buffer, "%s %s", dummy, map);	// Quick ugly hack :)
			strncpy(ban_name_filename, map, 32);
			break;
		case BAN_IP_KEYWORD: 
			sscanf(buffer, "%s %s", dummy, map);	// Quick ugly hack :)
			strncpy(ban_ip_filename, map, 32);
			break;
		case DISABLE_ADMIN_KEYWORD:
			disable_admin_voting = true;
			break;
		case ENABLE_PASSWORD_KEYWORD:
			enable_password = true;
			break;
		case RCONX_FILE_KEYWORD:
			sscanf(buffer, "%s %s", dummy, map);	// Quick ugly hack :)
			strncpy(rconx_file, map, 32);
			break;
		case KEEP_ADMIN_KEYWORD:
			keep_admin_status = true;
			break;
		// MH: map voting
		case ALLOW_MAP_VOTING:
			allow_map_voting = true;
			break;
		default:
			gi.dprintf("Unhandled line!\n");
		}
		fgetline(infile, buffer);		// Retrieve next line from the input file
	}

	// close the ini file
	fclose(infile);

	if (ban_name_filename[0]) {
	Com_sprintf (filename, sizeof(filename), "%s"DIR_SLASH"%s",dir, ban_name_filename);
	infile = fopen(filename, "r");
	if (infile != NULL)	
	{
	// Read first line of the file
		fgetline(infile, buffer);
		num_netnames = 0;
		while (!feof(infile))	// while there's still stuff
		{
			if (strlen(buffer) == 0 || buffer[0] == '\n')
			{
				fgetline(infile, buffer);
				continue;
			}
		// Check to see if this is a comment line
			if (buffer[0] == '/' && buffer[1] == '/')
			{
				fgetline(infile, buffer);
				continue;
			}
			strncpy(netname[num_netnames].value,buffer,16);
			fgetline(infile, buffer);
			num_netnames++;
			if (num_netnames==100) break;
		}
		fclose(infile);
	}
	}

	if (ban_ip_filename[0]) {
	Com_sprintf (filename, sizeof(filename), "%s"DIR_SLASH"%s",dir, ban_ip_filename);
	infile = fopen(filename, "r");
	if (infile != NULL)	
	{
	// Read first line of the file
		fgetline(infile, buffer);
		num_ips = 0;
		while (!feof(infile))	// while there's still stuff
		{
			if (strlen(buffer) == 0 || buffer[0] == '\n')
			{
				fgetline(infile, buffer);
				continue;
			}
		// Check to see if this is a comment line
			if (buffer[0] == '/' && buffer[1] == '/')
			{
				fgetline(infile, buffer);
				continue;
			}
			strncpy(ip[num_ips].value,buffer,16);
			fgetline(infile, buffer);
			num_ips++;
			if (num_ips==100) break;
		}
		fclose(infile);
	}
	}

	if (rconx_file[0]) {
	Com_sprintf (filename, sizeof(filename), "%s"DIR_SLASH"%s",dir, rconx_file);
	infile = fopen(filename, "r");
	if (infile != NULL)	
	{
	// Read first line of the file
		fgetline(infile, buffer);
		num_rconx_pass = 0;
		while (!feof(infile))	// while there's still stuff
		{
			if (strlen(buffer) == 0 || buffer[0] == '\n')
			{
				fgetline(infile, buffer);
				continue;
			}
		// Check to see if this is a comment line
			if (buffer[0] == '/' && buffer[1] == '/')
			{
				fgetline(infile, buffer);
				continue;
			}
			strncpy(rconx_pass[num_rconx_pass].value,buffer,32);
			fgetline(infile, buffer);
			num_rconx_pass++;
			if (num_rconx_pass==100) break;
		}
		fclose(infile);
	}
	}

	return OK;
}

int read_map_file()
{

	FILE*	infile;		// Config file to be opened
	char	buffer[MAX_STRING_LENGTH];
	char	map[32], rank[32]; // MH:
	char	filename[32], dir[32];
	cvar_t	*game_dir;
	int		c; // MH:

	game_dir = gi.cvar("game", "", 0);
	if (game_dir->string[0]==0)
		strcpy(dir, "main");
	else
		strcpy(dir, game_dir->string);

	if (custom_map_filename[0]) {
	Com_sprintf (filename, sizeof(filename), "%s"DIR_SLASH"%s",dir, custom_map_filename);
	infile = fopen(filename, "r");
	if (infile == NULL)	return FILE_OPEN_ERROR;

	num_maps = 0;

	// Read first line of the file
	fgetline(infile, buffer);
	while (buffer[0] || !feof(infile))	// while there's still stuff (handles last line without trailing newline)
	{
		if (strlen(buffer) == 0 || buffer[0] == '\n')
		{
			fgetline(infile, buffer);
			continue;
		}
	// Check to see if this is a comment line
		if (buffer[0] == '/' && buffer[1] == '/')
		{
			fgetline(infile, buffer);
			continue;
		}

		// MH: support lists with or without rank (which isn't used)
		c = sscanf(buffer, "%31s %31s", rank, map);
		{
			char *cand = NULL;
			if (c == 2 && rank[0] >= '1' && rank[0] <= '9')
				cand = map;
			else if (c >= 1)
				cand = rank;

			if (cand && cand[0])
			{
				char bsp_rel[MAX_QPATH];
				char ovr_rel[MAX_QPATH];
				qboolean exists;
				const char *kp;
				qboolean is_kpq2 = false;

				for (kp = cand; kp[0] && kp[1] && kp[2] && kp[3]; kp++)
				{
					if ((kp[0] == 'k' || kp[0] == 'K') && (kp[1] == 'p' || kp[1] == 'P')
						&& (kp[2] == 'q' || kp[2] == 'Q') && kp[3] == '2')
					{
						is_kpq2 = true;
						break;
					}
				}
				if (is_kpq2)
				{
					fgetline(infile, buffer);
					continue;
				}

				Com_sprintf(bsp_rel, sizeof(bsp_rel), "maps/%s.bsp", cand);
				exists = CheckFileExists(bsp_rel) ? true : false;
				if (!exists && kpded2)
				{
					Com_sprintf(ovr_rel, sizeof(ovr_rel), "maps/%s.bsp.override", cand);
					exists = CheckFileExists(ovr_rel) ? true : false;
				}

				if (!exists)
				{
					gi.dprintf("WARNING: skipping missing map '%s' from %s (%s not found)\n",
						cand, custom_map_filename, bsp_rel);
				}
				else if (num_maps < (int)(sizeof(maplist) / sizeof(maplist[0])))
				{
					strncpy(maplist[num_maps], cand, sizeof(maplist[num_maps]) - 1);
					maplist[num_maps][sizeof(maplist[num_maps]) - 1] = 0;
					num_maps++;
				}
			}
		}
		fgetline(infile, buffer);
	}

	fclose(infile); // MH: leak fix
	}

	return OK;
}
/*
void add_to_custom_maps(char*	buffer)
{
	strncpy(custom_list[game.num_cmaps].custom_map, buffer, 16);
	game.num_cmaps++;
}*/

// Test functions

/*
int write_map_file()
{

	FILE*	outfile;
	char	temp[32],dir[32];
	int		i;

	cvar_t	*game_dir;
	game_dir = gi.cvar("game", "", 0);
	if (game_dir->string[0]==0)
		strcpy(dir, "main");
	else
		strcpy(dir, game_dir->string);

	if (custom_map_filename[0]) {
	Com_sprintf (temp, sizeof(temp), "%s"DIR_SLASH"%s",dir,custom_map_filename);
	outfile = fopen(temp, "w+");
	if (outfile == NULL)	return FILE_OPEN_ERROR;

	for (i=0; i< num_custom_maps; i++)	
		fprintf(outfile, "%d %s\n",custom_list[i].rank, custom_list[i].custom_map);

	fprintf(outfile, "\n");

	fclose(outfile);
	}

	return OK;
}
*/
// MH: check file existence
#ifdef _WIN32
#include <io.h>
#define access(a,b) _access(a,b)
#else
#include <unistd.h>
#endif

static qboolean KPX_PakContainsFile (const char *pakpath, const char *relpath)
{
	FILE	*f;
	byte	hdr[12];
	int		dirofs, dirlen, count, i;
	byte	entry[64];

	f = fopen(pakpath, "rb");
	if (!f)
		return false;
	if (fread(hdr, 1, 12, f) != 12 || memcmp(hdr, "PACK", 4) != 0)
	{
		fclose(f);
		return false;
	}
	dirofs = (int)(hdr[4] | (hdr[5] << 8) | (hdr[6] << 16) | (hdr[7] << 24));
	dirlen = (int)(hdr[8] | (hdr[9] << 8) | (hdr[10] << 16) | (hdr[11] << 24));
	if (dirofs < 12 || dirlen <= 0 || (dirlen % 64) != 0 || dirlen > 64 * 16384)
	{
		fclose(f);
		return false;
	}
	if (fseek(f, dirofs, SEEK_SET) != 0)
	{
		fclose(f);
		return false;
	}
	count = dirlen / 64;
	for (i = 0; i < count; i++)
	{
		char name[57];
		int k;
		if (fread(entry, 1, 64, f) != 64)
			break;
		memcpy(name, entry, 56);
		name[56] = 0;
		for (k = 0; name[k]; k++)
		{
			if (name[k] == '\\')
				name[k] = '/';
		}
		if (!Q_stricmp(name, relpath))
		{
			fclose(f);
			return true;
		}
	}
	fclose(f);
	return false;
}

static qboolean KPX_DirHasFile (const char *root, const char *subdir, const char *relpath)
{
	char	buf[260];
	int		p;

	if (!subdir || !subdir[0] || !relpath || !relpath[0])
		return false;

	if (root && root[0] && strcmp(root, ".") != 0)
		Com_sprintf(buf, sizeof(buf), "%s/%s/%s", root, subdir, relpath);
	else
		Com_sprintf(buf, sizeof(buf), "%s/%s", subdir, relpath);
	if (!access(buf, 4))
		return true;

	for (p = 0; p <= 9; p++)
	{
		if (root && root[0] && strcmp(root, ".") != 0)
			Com_sprintf(buf, sizeof(buf), "%s/%s/pak%d.pak", root, subdir, p);
		else
			Com_sprintf(buf, sizeof(buf), "%s/pak%d.pak", subdir, p);
		if (!access(buf, 4) && KPX_PakContainsFile(buf, relpath))
			return true;
	}
	return false;
}

int CheckFileExists(char *file)
{
	cvar_t	*game_dir = gi.cvar("game", "", 0);
	cvar_t	*write_dir = gi.cvar("kp_writedir", "", 0);
	cvar_t	*base_dir = gi.cvar("basedir", "", 0);
	const char *gdir = (game_dir && game_dir->string && game_dir->string[0]) ? game_dir->string : NULL;
	const char *wdir = (write_dir && write_dir->string && write_dir->string[0]) ? write_dir->string : NULL;
	const char *bdir = (base_dir && base_dir->string && base_dir->string[0] && strcmp(base_dir->string, ".") != 0) ? base_dir->string : NULL;

	if (!file || !file[0])
		return false;

	if (gdir)
	{
		if (KPX_DirHasFile(NULL, gdir, file))
			return true;
		if (wdir && KPX_DirHasFile(wdir, gdir, file))
			return true;
		if (bdir && KPX_DirHasFile(bdir, gdir, file))
			return true;
	}
	if (KPX_DirHasFile(NULL, "main", file))
		return true;
	if (bdir && KPX_DirHasFile(bdir, "main", file))
		return true;

	// fallback: assume kpdm1-5 and team_pv/rc/sr are available if pak0.pak exists
	if (!Q_stricmp(file, "maps/kpdm1.bsp") || !Q_stricmp(file, "maps/kpdm2.bsp") || !Q_stricmp(file, "maps/kpdm3.bsp") || !Q_stricmp(file, "maps/kpdm4.bsp") || !Q_stricmp(file, "maps/kpdm5.bsp")
		|| !Q_stricmp(file, "maps/team_pv.bsp") || !Q_stricmp(file, "maps/teamp_rc.bsp") || !Q_stricmp(file, "maps/team_sr.bsp"))
		return !access("main/pak0.pak", 4);
	return false;
}
