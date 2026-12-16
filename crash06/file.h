#define		ADMIN_CODE_STRING		"admin_code"
#define		CUSTOM_MAP_STRING		"custom_map_file"
#define		DEFAULT_MAP_STRING		"default_servermap"
#define		DEFAULT_PASSWORD_STRING	"default_password"
#define		DEFAULT_TIME_STRING		"default_timelimit"
#define		DEFAULT_MAP_TIME_STRING	"default_maptimelimit"
#define		BAN_NAME_STRING			"ban_name_filename"
#define		BAN_IP_STRING			"ban_ip_filename"
#define		DISABLE_ADMIN_STRING	"disable_admin_voting"
#define		ENABLE_PASSWORD_STRING	"enable_password"
#define		RCONX_FILE_STRING		"rconx_file"
#define		KEEP_ADMIN_STRING		"keep_admin_status"


#define		MAX_STRING_LENGTH	100
#define		FILE_OPEN_ERROR		0
#define		OK					1

// Mode Definitions

#define		COMMENT_LINE				0
//#define		ADD_CUSTOM					1
#define		CUSTOM_MAP_KEYWORD			2
#define		ADMIN_CODE_KEYWORD			3
#define		FOUND_STRING				4
#define		DEFAULT_MAP_KEYWORD			5
#define		DEFAULT_PASSWORD_KEYWORD	6
#define		DEFAULT_TIME_KEYWORD		7
#define		BAN_NAME_KEYWORD			8
#define		BAN_IP_KEYWORD				9
#define		DISABLE_ADMIN_KEYWORD		10
#define		ENABLE_PASSWORD_KEYWORD		11
#define		RCONX_FILE_KEYWORD			12
#define		KEEP_ADMIN_KEYWORD			13
#define		DEFAULT_MAP_TIME_KEYWORD	14
#define		ALLOW_MAP_VOTING			15 // MH: map voting


int read_map_file();
int write_map_file();
int read_admin_code(char* buffer);
void fgetline (FILE* infile, char* buffer);
int proccess_line(char*	buffer);
int proccess_ini_file();
void test_write();

//void add_to_custom_maps(char*	buffer);

int CheckFileExists(char *file); // MH: check file existence
