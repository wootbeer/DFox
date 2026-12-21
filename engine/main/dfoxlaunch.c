/*
 * DFox: straight into a level from the command line (after Descent GX's
 * launcher mode, common/main/gxlaunch.c): no logos, no pilot picker, no main
 * menu on the way in.
 *
 *   -level <n>       start level n of the first mission
 *   -pilot <name>    pilot to use (made with default settings if new; "dfox")
 *   -skill <0..4>    difficulty (default: the pilot's)
 *   -nobriefing      skip the briefing screens
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "inferno.h"
#include "game.h"
#include "player.h"
#include "playsave.h"
#include "args.h"
#include "cfile.h"
#include "gameseq.h"
#include "mission.h"
#include "kconfig.h"
#include "menu.h"

extern int WriteConfigFile();
extern int Auto_leveling_on, Default_leveling_on;

static const char *arg_value(const char *name)
{
	int i = FindArg((char *)name);
	return i > 0 && i + 1 < Num_args ? Args[i + 1] : NULL;
}

int dfox_launch_level(void)
{
	const char *v = arg_value("-level");
	return v ? atoi(v) : 0;
}

int dfox_skip_briefing(void)
{
	return FindArg("-nobriefing") > 0;
}

// RegisterPlayer() with -level: the -pilot pilot, created when new
int dfox_register_pilot(void)
{
	const char *name = arg_value("-pilot");
	char path[FILENAME_MAX];
	FILE *f;

	if (!name || !*name)
		name = "dfox";
	memset(Players[Player_num].callsign, 0, sizeof(Players[Player_num].callsign));
	strncpy(Players[Player_num].callsign, name, CALLSIGN_LEN);
	sprintf(path, "%s/%s.plr", Document_path, Players[Player_num].callsign);
	f = fopen(path, "rb");
	if (f) {
		fclose(f);
		read_player_file();
	} else {
		new_player_config();
		init_game_list();
		write_player_file();
	}
	Auto_leveling_on = Default_leveling_on;
	WriteConfigFile();
	return 1;
}

// In place of the main menu, once: start the level. 0 = not launching.
int dfox_launch_game(void)
{
	static int done = 0;
	int level = dfox_launch_level();
	const char *skill = arg_value("-skill");

	if (done || level == 0)
		return 0;
	done = 1;
	if (level > Last_level || level < Last_secret_level)
		level = 1;
	Difficulty_level = skill ? atoi(skill) : Player_default_difficulty;
	if (Difficulty_level < 0) Difficulty_level = 0;
	if (Difficulty_level > 4) Difficulty_level = 4;
	StartNewGame(level);
	return 1;
}
