/*
 * DFox: About DFox (main menu). Who made it and where it lives.
 */
#include <stdio.h>
#include "types.h"
#include "gr.h"		/* leaves #pragma pack(1) on: newmenu_item must match the engine */
#include "newmenu.h"

#ifndef DFOX_VERSION
#define DFOX_VERSION "dev"
#endif
#define DFOX_URL "https://github.com/wootbeer/DFox"

int platform_open_url(const char *url);

void dfox_about(void)
{
	int choice;

	do {
		choice = nm_messagebox("About DFox", 2, "Ok", "Open GitHub",
			"DFox  (build " DFOX_VERSION ")\n"
			"Descent's levels, top-down.\n\n"
			"Made by wootbeer\n"
			"github.com/wootbeer/DFox\n\n"
			"Based on the Descent source code\n"
			"by Parallax Software. You need your\n"
			"own copy of Descent's game files.");
		if (choice == 1 && !platform_open_url(DFOX_URL))
			nm_messagebox(NULL, 1, "Ok", "Couldn't open a browser.\n\n" DFOX_URL);
	} while (choice == 1);
}
