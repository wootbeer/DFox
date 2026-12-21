/*
 * DFox platform layer: gamepads (any controller SDL3 knows: Xbox,
 * PlayStation, Switch Pro, most generic pads). Hot-plugging works.
 *
 * Buttons become the keyboard keys the game already understands, so menus,
 * the automap and the pause screen need nothing new. The sticks are read
 * directly by the top-down flight code (platform_gamepad_stick()).
 *
 * In flight every button and trigger can be rebound (Options > Gamepad
 * Buttons, two per action; saved in gamepad.txt next to the pilots).
 * Defaults:
 *
 *            in flight                    in menus (fixed)
 *   L stick  move                         up / down / left / right
 *   R stick  aim                          -
 *   RT / LT  fire primary / secondary     -
 *   RB / LB  lift up / down (E / Q)       -
 *   A        flare                        select (Enter)
 *   X        drop bomb                    -
 *   Y / B    next primary / secondary     - / back (Esc)
 *   D-pad    up/down zoom, left/right     up / down / left / right
 *            previous / next primary
 *   Back     automap (Tab)                Tab
 *   Start    game menu (Esc)              select (Enter)
 */
#include <SDL3/SDL.h>
#include <stdbool.h>
#include <math.h>
#include <stdio.h>

#include "platform.h"

extern void key_handler(unsigned char scancode, bool down);

#define MAX_PADS 4
#define DEAD_ZONE 0.25f
#define TRIGGER_ON 0.35f

static SDL_Gamepad *pads[MAX_PADS];
static unsigned char held_key[SDL_GAMEPAD_BUTTON_COUNT];	/* key each button pressed */
static unsigned char stick_key[4];	/* left stick as arrows in menus: up, down, left, right */
static int weapon_steps[2];
static int wheel_from_pad;
static Uint64 last_pad_use, last_mouse_use;

enum { K_ESC = 0x01, K_ENTER = 0x1C, K_TAB = 0x0F, K_CTRL = 0x1D, K_SPACE = 0x39,
	   K_E = 0x12, K_Q = 0x10, K_F = 0x21, K_B = 0x30,
	   K_UP = 0xC8, K_DOWN = 0xD0, K_LEFT = 0xCB, K_RIGHT = 0xCD };

static void release_actions(void);

static SDL_Gamepad *active_pad(void)
{
	int i;
	for (i = 0; i < MAX_PADS; i++)
		if (pads[i])
			return pads[i];
	return NULL;
}

static void press(unsigned char *slot, unsigned char key)
{
	if (*slot == key)
		return;
	if (*slot)
		key_handler(*slot, false);
	*slot = key;
	if (key)
		key_handler(key, true);
}

/* Release every key a gamepad is holding (mode change, unplug). */
static void release_all(void)
{
	int i;
	for (i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; i++)
		press(&held_key[i], 0);
	for (i = 0; i < 4; i++)
		press(&stick_key[i], 0);
	release_actions();
}

static float axis(SDL_Gamepad *p, SDL_GamepadAxis a)
{
	return SDL_GetGamepadAxis(p, a) / 32767.0f;
}

/* ---- flight bindings ----------------------------------------------- */

#define IN_LT	(SDL_GAMEPAD_BUTTON_COUNT + 0)	/* triggers count as inputs too */
#define IN_RT	(SDL_GAMEPAD_BUTTON_COUNT + 1)
/* Buttons the controller mapping doesn't name -- the back paddles (M1/M2)
 * of Android handhelds, say -- come as plain joystick buttons, or as key
 * codes SDL doesn't know. Both can be bound too. */
#define IN_JOY		(SDL_GAMEPAD_BUTTON_COUNT + 2)	/* joystick button n: IN_JOY + n */
#define N_JOY		64
#define IN_KEY		(IN_JOY + N_JOY)	/* unknown key, raw code n: IN_KEY + n */
#define N_KEY		512
#define IN_COUNT	(IN_KEY + N_KEY)
#define UNBOUND	(-1)

enum { ACT_FIRE1, ACT_FIRE2, ACT_FLARE, ACT_BOMB, ACT_NEXT1, ACT_PREV1, ACT_NEXT2,
	   ACT_FASTER, ACT_SLOWER, ACT_ZOOMIN, ACT_ZOOMOUT, ACT_MAP, ACT_MENU, ACT_COUNT };

static const struct {
	const char *id, *label;
	unsigned char key;		/* held while the input is, or 0: one step per press */
	int def[2];
} actions[ACT_COUNT] = {
	{ "fire_primary",   "Fire primary",      K_CTRL,  { IN_RT, UNBOUND } },
	{ "fire_secondary", "Fire secondary",    K_SPACE, { IN_LT, UNBOUND } },
	{ "flare",          "Flare",             K_F,     { SDL_GAMEPAD_BUTTON_SOUTH, UNBOUND } },
	{ "bomb",           "Drop bomb",         K_B,     { SDL_GAMEPAD_BUTTON_WEST, UNBOUND } },
	{ "next_primary",   "Next primary",      0,       { SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_DPAD_RIGHT } },
	{ "prev_primary",   "Previous primary",  0,       { SDL_GAMEPAD_BUTTON_DPAD_LEFT, UNBOUND } },
	{ "next_secondary", "Next secondary",    0,       { SDL_GAMEPAD_BUTTON_EAST, UNBOUND } },
	{ "faster",         "Faster",            K_E,     { SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, UNBOUND } },
	{ "slower",         "Slower",            K_Q,     { SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, UNBOUND } },
	{ "zoom_in",        "Zoom in",           0,       { SDL_GAMEPAD_BUTTON_DPAD_UP, UNBOUND } },
	{ "zoom_out",       "Zoom out",          0,       { SDL_GAMEPAD_BUTTON_DPAD_DOWN, UNBOUND } },
	{ "automap",        "Automap",           K_TAB,   { SDL_GAMEPAD_BUTTON_BACK, UNBOUND } },
	{ "menu",           "Game menu",         K_ESC,   { SDL_GAMEPAD_BUTTON_START, UNBOUND } },
};

static int bind[ACT_COUNT][2];
static bool binds_loaded;
static unsigned char act_key[ACT_COUNT];	/* key each action is holding */
static bool act_was[ACT_COUNT];
static bool tapped[IN_COUNT];		/* pressed since the last update */
static int capture = -2;		/* remap: -2 off, -1 waiting, else the input */
static bool raw_down[IN_COUNT];		/* IN_JOY and IN_KEY inputs held */

static void binds_path(char *buf, size_t n)
{
	extern const char *Document_path;
	snprintf(buf, n, "%s/gamepad.txt", Document_path ? Document_path : ".");
}

static void binds_default(void)
{
	int a;
	for (a = 0; a < ACT_COUNT; a++) {
		bind[a][0] = actions[a].def[0];
		bind[a][1] = actions[a].def[1];
	}
}

static void binds_load(void)
{
	char path[1100], line[128], id[64];
	int a, b0, b1;
	FILE *f;

	binds_loaded = true;
	binds_default();
	binds_path(path, sizeof(path));
	if (!(f = fopen(path, "r")))
		return;
	while (fgets(line, sizeof(line), f)) {
		if (sscanf(line, "%63s %d %d", id, &b0, &b1) != 3)
			continue;
		for (a = 0; a < ACT_COUNT; a++) {
			if (!SDL_strcmp(id, actions[a].id)) {
				bind[a][0] = (b0 >= 0 && b0 < IN_COUNT) ? b0 : UNBOUND;
				bind[a][1] = (b1 >= 0 && b1 < IN_COUNT) ? b1 : UNBOUND;
			}
		}
	}
	fclose(f);
}

static void binds_save(void)
{
	char path[1100];
	int a;
	FILE *f;

	binds_path(path, sizeof(path));
	if (!(f = fopen(path, "w"))) {
		platform_log("can't write %s", path);
		return;
	}
	fprintf(f, "# DFox gamepad buttons: action, two inputs (-1 none). Buttons are SDL\n"
		"# gamepad button numbers; %d is the left trigger, %d the right, %d+n\n"
		"# joystick button n, %d+n key code n.\n", IN_LT, IN_RT, IN_JOY, IN_KEY);
	for (a = 0; a < ACT_COUNT; a++)
		fprintf(f, "%s %d %d\n", actions[a].id, bind[a][0], bind[a][1]);
	fclose(f);
}

static bool input_down(SDL_Gamepad *p, int in)
{
	if (in < 0)
		return false;
	if (tapped[in])
		return true;
	if (in >= IN_JOY)
		return raw_down[in];
	if (!p)
		return false;
	if (in == IN_LT)
		return axis(p, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > TRIGGER_ON;
	if (in == IN_RT)
		return axis(p, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > TRIGGER_ON;
	return SDL_GetGamepadButton(p, (SDL_GamepadButton) in);
}

static void release_actions(void)
{
	int a;
	for (a = 0; a < ACT_COUNT; a++) {
		press(&act_key[a], 0);
		act_was[a] = false;
	}
}

static void flight_update(SDL_Gamepad *p)
{
	int a;

	if (!binds_loaded)
		binds_load();
	for (a = 0; a < ACT_COUNT; a++) {
		bool down = input_down(p, bind[a][0]) || input_down(p, bind[a][1]);
		if (down)
			last_pad_use = SDL_GetTicks();
		if (actions[a].key)
			press(&act_key[a], down ? actions[a].key : 0);
		else if (down && !act_was[a]) {
			switch (a) {
			case ACT_NEXT1:   weapon_steps[0]++; break;
			case ACT_PREV1:   weapon_steps[0]--; break;
			case ACT_NEXT2:   weapon_steps[1]++; break;
			case ACT_ZOOMIN:  wheel_from_pad++; break;
			case ACT_ZOOMOUT: wheel_from_pad--; break;
			}
		}
		act_was[a] = down;
	}
	SDL_memset(tapped, 0, sizeof(tapped));
}

static void button(int b, bool down)
{
	unsigned char key = 0;

	last_pad_use = SDL_GetTicks();
	if (capture == -1 && down) {	/* remap screen waiting for a press */
		capture = b;
		return;
	}
	if (capture != -2)
		return;
	if (!down) {
		press(&held_key[b], 0);
		return;
	}
	if (platform_in_flight()) {
		tapped[b] = true;		/* seen by flight_update() even if let go at once */
		return;
	}
	switch (b) {
	case SDL_GAMEPAD_BUTTON_SOUTH:      key = K_ENTER; break;
	case SDL_GAMEPAD_BUTTON_EAST:       key = K_ESC; break;
	case SDL_GAMEPAD_BUTTON_START:      key = K_ENTER; break;
	case SDL_GAMEPAD_BUTTON_BACK:       key = K_TAB; break;
	case SDL_GAMEPAD_BUTTON_DPAD_UP:    key = K_UP; break;
	case SDL_GAMEPAD_BUTTON_DPAD_DOWN:  key = K_DOWN; break;
	case SDL_GAMEPAD_BUTTON_DPAD_LEFT:  key = K_LEFT; break;
	case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: key = K_RIGHT; break;
	default: break;
	}
	press(&held_key[b], key);
}

/* Is joystick button b of this device one the gamepad mapping uses? */
static bool joy_button_mapped(SDL_JoystickID which, int b)
{
	SDL_Gamepad *p = SDL_GetGamepadFromID(which);
	SDL_GamepadBinding **binds;
	int i, n = 0;
	bool mapped = false;
	if (!p)
		return true;		/* not a pad we opened */
	binds = SDL_GetGamepadBindings(p, &n);
	for (i = 0; binds && i < n; i++)
		if (binds[i]->input_type == SDL_GAMEPAD_BINDTYPE_BUTTON && binds[i]->input.button == b)
			mapped = true;
	SDL_free(binds);
	return mapped;
}

/* An IN_JOY or IN_KEY input pressed or let go. */
static void raw_input(int in, bool down)
{
	if (in < IN_JOY || in >= IN_COUNT)
		return;
	last_pad_use = SDL_GetTicks();
	raw_down[in] = down;
	if (capture == -1 && down) {
		capture = in;
		return;
	}
	if (down && capture == -2 && platform_in_flight())
		tapped[in] = true;
}

/* A key SDL has no scancode for (input.c): bindable like a pad button. */
void gamepad_raw_key(int raw, bool down)
{
	if (raw > 0 && raw < N_KEY)
		raw_input(IN_KEY + raw, down);
}

void gamepad_handle_event(const SDL_Event *ev)
{
	int i;

	switch (ev->type) {
	case SDL_EVENT_GAMEPAD_ADDED:
		for (i = 0; i < MAX_PADS; i++) {
			if (!pads[i]) {
				pads[i] = SDL_OpenGamepad(ev->gdevice.which);
				if (pads[i])
					platform_log("gamepad connected: %s", SDL_GetGamepadName(pads[i]));
				break;
			}
		}
		break;
	case SDL_EVENT_GAMEPAD_REMOVED:
		for (i = 0; i < MAX_PADS; i++) {
			if (pads[i] && SDL_GetGamepadID(pads[i]) == ev->gdevice.which) {
				platform_log("gamepad disconnected");
				SDL_CloseGamepad(pads[i]);
				pads[i] = NULL;
				release_all();
			}
		}
		break;
	case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
	case SDL_EVENT_GAMEPAD_BUTTON_UP:
		if (ev->gbutton.button < SDL_GAMEPAD_BUTTON_COUNT)
			button(ev->gbutton.button, ev->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN);
		break;
	case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
	case SDL_EVENT_JOYSTICK_BUTTON_UP:
		/* only the buttons the pad's mapping leaves out (those arrive as
		 * gamepad buttons above) */
		if (ev->jbutton.button < N_JOY && !joy_button_mapped(ev->jbutton.which, ev->jbutton.button))
			raw_input(IN_JOY + ev->jbutton.button, ev->jbutton.down);
		break;
	default:
		break;
	}
}

/* DFOX_TEST_GAMEPAD=1: attach an SDL virtual gamepad that holds the left
 * stick right and pulls the right trigger while flying (automated tests). */
static SDL_JoystickID test_pad = 0;
static void test_gamepad(bool flight)
{
	static int tried = 0;
	SDL_Joystick *j;

	if (!tried) {
		SDL_VirtualJoystickDesc desc;
		tried = 1;
		if (!SDL_getenv("DFOX_TEST_GAMEPAD"))
			return;
		SDL_INIT_INTERFACE(&desc);
		desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
		desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
		desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT + 2;	/* two the mapping leaves out */
		desc.name = "DFox test gamepad";
		test_pad = SDL_AttachVirtualJoystick(&desc);
	}
	if (!test_pad || !(j = SDL_GetJoystickFromID(test_pad)))
		return;
	/* DFOX_TEST_GAMEPAD=capture: press Y while the remap prompt waits */
	if (!SDL_strcmp(SDL_getenv("DFOX_TEST_GAMEPAD"), "capture")) {
		SDL_SetJoystickVirtualButton(j, SDL_GAMEPAD_BUTTON_NORTH, capture == -1);
		return;
	}
	/* DFOX_TEST_GAMEPAD=capture_raw: press an unmapped extra button instead */
	if (!SDL_strcmp(SDL_getenv("DFOX_TEST_GAMEPAD"), "capture_raw")) {
		SDL_SetJoystickVirtualButton(j, SDL_GAMEPAD_BUTTON_COUNT + 1, capture == -1);
		return;
	}
	SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFTX, flight ? 32767 : 0);
	SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, flight ? 32767 : -32768);
	/* DFOX_TEST_GAMEPAD=buttons: also tap each flight button in turn */
	if (flight && !SDL_strcmp(SDL_getenv("DFOX_TEST_GAMEPAD"), "buttons")) {
		static const int seq[] = { SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_EAST,
			SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_SOUTH,
			SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN,
			SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_BACK };
		static Uint64 next = 0;
		static int i = 0, down = 0;
		Uint64 now = SDL_GetTicks();
		if (!next) next = now + 3000;
		if (now >= next) {
			int b = seq[i % (int) SDL_arraysize(seq)];
			if (!down) platform_log("test pad: button %d", b);
			SDL_SetJoystickVirtualButton(j, b, !down);
			if (down) i++;
			down = !down;
			next = now + (down ? 300 : 1200);
		}
	}
}

/* Called after each event pump: triggers, and the left stick in menus. */
void gamepad_update(void)
{
	static bool was_flight = false;
	SDL_Gamepad *p;
	bool flight = platform_in_flight();

	test_gamepad(flight);
	p = active_pad();

	if (flight != was_flight) {	/* don't carry held keys across modes */
		release_all();
		was_flight = flight;
	}
	if (!p) {
		if (flight && capture == -2)
			flight_update(NULL);	/* raw keys still work */
		return;
	}

	if (capture == -1) {		/* remap screen: a trigger pulled */
		if (axis(p, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 0.6f) capture = IN_LT;
		else if (axis(p, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 0.6f) capture = IN_RT;
		return;
	}
	if (capture != -2)
		return;
	if (flight) {
		flight_update(p);
	} else {
		float x = axis(p, SDL_GAMEPAD_AXIS_LEFTX), y = axis(p, SDL_GAMEPAD_AXIS_LEFTY);
		press(&stick_key[0], y < -0.6f ? K_UP : 0);
		press(&stick_key[1], y > 0.6f ? K_DOWN : 0);
		press(&stick_key[2], x < -0.6f ? K_LEFT : 0);
		press(&stick_key[3], x > 0.6f ? K_RIGHT : 0);
	}
}

int platform_gamepad_stick(int stick, float *x, float *y)
{
	SDL_Gamepad *p = active_pad();
	float ax, ay, m;

	if (!p)
		return 0;
	ax = axis(p, stick ? SDL_GAMEPAD_AXIS_RIGHTX : SDL_GAMEPAD_AXIS_LEFTX);
	ay = axis(p, stick ? SDL_GAMEPAD_AXIS_RIGHTY : SDL_GAMEPAD_AXIS_LEFTY);
	m = sqrtf(ax * ax + ay * ay);
	if (m < DEAD_ZONE)
		return 0;
	/* radial dead zone, rescaled so just past it is ~0 and full tilt is 1 */
	{
		float s = (m > 1.0f ? 1.0f : (m - DEAD_ZONE) / (1.0f - DEAD_ZONE)) / m;
		*x = ax * s;
		*y = ay * s;
	}
	last_pad_use = SDL_GetTicks();
	return 1;
}

void gamepad_mouse_used(void)
{
	last_mouse_use = SDL_GetTicks();
}

int platform_gamepad_in_use(void)
{
	return active_pad() && last_pad_use > last_mouse_use;
}

int platform_take_weapon_cycle(int secondary)
{
	int *s = &weapon_steps[secondary ? 1 : 0];
	if (*s > 0) { (*s)--; return 1; }
	if (*s < 0) { (*s)++; return -1; }
	return 0;
}

int gamepad_take_zoom(void)
{
	int z = wheel_from_pad;
	wheel_from_pad = 0;
	return z;
}

/* ---- for the Gamepad Buttons screen (gamepad_menu.c) ----------------- */

int gamepad_action_count(void) { return ACT_COUNT; }
const char *gamepad_action_label(int a) { return actions[a].label; }

int gamepad_binding(int a, int slot)
{
	if (!binds_loaded)
		binds_load();
	return bind[a][slot];
}

/* Bind an input to one slot of an action; whatever else had it loses it. */
void gamepad_set_binding(int a, int slot, int in)
{
	int b, k;
	if (!binds_loaded)
		binds_load();
	if (in >= 0)
		for (b = 0; b < ACT_COUNT; b++)
			for (k = 0; k < 2; k++)
				if (bind[b][k] == in)
					bind[b][k] = UNBOUND;
	bind[a][slot] = in;
	binds_save();
}

void gamepad_reset_bindings(void)
{
	binds_default();
	binds_loaded = true;
	binds_save();
}

/* Remap capture: start, then poll until it returns an input (>= 0). */
void gamepad_capture_start(void) { release_all(); capture = -1; }
int gamepad_capture_poll(void) { return capture >= 0 ? capture : -1; }
void gamepad_capture_end(void) { capture = -2; }
int gamepad_connected(void) { return active_pad() != NULL; }

const char *gamepad_input_name(int in)
{
	static const char *names[] = { "A", "B", "X", "Y", "Back", "Guide", "Start",
		"Left stick click", "Right stick click", "LB", "RB", "D-pad up", "D-pad down",
		"D-pad left", "D-pad right", "Misc", "Paddle R1", "Paddle L1", "Paddle R2",
		"Paddle L2", "Touchpad", "Misc 2", "Misc 3", "Misc 4", "Misc 5", "Misc 6" };
	static char buf[4][24];
	static int next;
	if (in == IN_LT) return "LT";
	if (in == IN_RT) return "RT";
	if (in >= IN_JOY && in < IN_KEY || in >= IN_KEY && in < IN_COUNT) {
		char *b = buf[next++ & 3];
		if (in < IN_KEY)
			snprintf(b, sizeof(buf[0]), "Button %d", in - IN_JOY);
		else
			snprintf(b, sizeof(buf[0]), "Key %d", in - IN_KEY);
		return b;
	}
	if (in >= 0 && in < (int) SDL_arraysize(names) && in < SDL_GAMEPAD_BUTTON_COUNT)
		return names[in];
	return in < 0 ? "-" : "?";
}
