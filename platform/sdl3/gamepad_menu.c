/*
 * DFox: Options > Gamepad Buttons. Pick a flight action and press the
 * button or trigger that should do it: that becomes its main input and the
 * one it had stays as a second (Esc on the keyboard, or waiting 5 seconds,
 * clears the action). The bindings themselves
 * live in gamepad.c. Menus always use A / B / D-pad.
 */
#include <stdio.h>
#include <string.h>
#include "types.h"
#include "gr.h"		/* leaves #pragma pack(1) on: newmenu_item must match the engine */
#include "newmenu.h"
#include "key.h"
#include "timer.h"

int gamepad_action_count(void);
const char *gamepad_action_label(int a);
int gamepad_binding(int a, int slot);
void gamepad_set_binding(int a, int slot, int in);
void gamepad_reset_bindings(void);
void gamepad_capture_start(void);
int gamepad_capture_poll(void);
void gamepad_capture_end(void);
int gamepad_connected(void);
const char *gamepad_input_name(int in);

#define MAX_ACTIONS 16
#define WAIT_SECONDS 5

static fix capture_until;

static void capture_poll(int nitems, newmenu_item *items, int *last_key, int citem)
{
	(void) nitems; (void) items; (void) citem;
	if (gamepad_capture_poll() >= 0 || timer_get_fixed_seconds() > capture_until)
		*last_key = -2;		/* close the prompt */
}

/* Ask for a press; returns the input, or -1 (cleared / timed out). */
static int capture_input(const char *label)
{
	newmenu_item m;
	char text[96];
	int in;

	snprintf(text, sizeof(text), "Press a button or trigger\nfor %s\n\n(Esc or wait: none)", label);
	m.type = NM_TYPE_TEXT;
	m.text = "";
	gamepad_capture_start();
	capture_until = timer_get_fixed_seconds() + i2f(WAIT_SECONDS);
	newmenu_do(NULL, text, 1, &m, capture_poll);
	in = gamepad_capture_poll();
	gamepad_capture_end();
	key_flush();
	return in;
}

/* Bind a newly pressed input to an action: it becomes the action's main
 * input and the previous one is kept as the second. -1 clears both. */
static void rebind(int a, int in)
{
	int old = gamepad_binding(a, 0);
	if (in < 0) {
		gamepad_set_binding(a, 0, -1);
		gamepad_set_binding(a, 1, -1);
		return;
	}
	if (old == in)
		return;
	gamepad_set_binding(a, 0, in);		/* (takes it from any other action) */
	gamepad_set_binding(a, 1, gamepad_binding(a, 0) == in && old >= 0 ? old : -1);
}

void dfox_gamepad_menu(void)
{
	newmenu_item m[MAX_ACTIONS + 2];
	char text[MAX_ACTIONS][80];
	int n = gamepad_action_count(), a, choice = 0, count, b0, b1;

	if (n > MAX_ACTIONS)
		n = MAX_ACTIONS;
	if (!gamepad_connected()) {
		nm_messagebox(NULL, 1, "Ok", "No gamepad connected.");
		return;
	}
	do {
		count = 0;
		for (a = 0; a < n; a++) {
			b0 = gamepad_binding(a, 0);
			b1 = gamepad_binding(a, 1);
			if (b0 >= 0 && b1 >= 0)
				snprintf(text[a], sizeof(text[a]), "%s:\t%s, %s", gamepad_action_label(a),
					gamepad_input_name(b0), gamepad_input_name(b1));
			else
				snprintf(text[a], sizeof(text[a]), "%s:\t%s", gamepad_action_label(a),
					gamepad_input_name(b0 >= 0 ? b0 : b1));
			m[count].type = NM_TYPE_MENU;
			m[count].text = text[a];
			count++;
		}
		m[count].type = NM_TYPE_TEXT;	m[count].text = "";	count++;
		m[count].type = NM_TYPE_MENU;	m[count].text = "Reset to defaults";	count++;

		choice = newmenu_do1(NULL, "Gamepad Buttons", count, m, NULL, choice);
		if (choice >= 0 && choice < n)
			rebind(choice, capture_input(gamepad_action_label(choice)));
		else if (choice == count - 1)
			gamepad_reset_bindings();
	} while (choice >= 0);
}
