/*
 * DFox PC platform layer: input.
 *
 * SDL3 events are turned into the calls the engine already understands:
 * key_handler() with DOS set-1 scancodes (the KEY_* values in lib/key.h),
 * mouse_handler() for clicks in menus, and touch_dx/touch_dy for mouse
 * movement (the Android port's touch-drag deltas, read by mouse_get_delta()).
 *
 * The engine never pumps events itself (on Android a Java thread injected
 * them), so platform_pump_events() is called from the frame present and,
 * rate limited, from the timer (see engine/io/timer.c) so menu busy-waits
 * keep seeing input.
 */
#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdio.h>

#include "platform.h"

extern void key_handler(unsigned char scancode, bool down);
extern void mouse_handler(short x, short y, bool down);
extern void mouse_set_pos(short x, short y);
extern int touch_dx, touch_dy;
extern int Function_mode;
extern bool In_screen;
#define FMODE_GAME 2

static unsigned char sdl_to_dos[SDL_SCANCODE_COUNT];

static void build_keymap(void)
{
	static const struct { SDL_Scancode s; unsigned char d; } map[] = {
		{SDL_SCANCODE_ESCAPE, 0x01},
		{SDL_SCANCODE_AC_BACK, 0x01},	/* Android Back */
		{SDL_SCANCODE_1, 0x02}, {SDL_SCANCODE_2, 0x03}, {SDL_SCANCODE_3, 0x04},
		{SDL_SCANCODE_4, 0x05}, {SDL_SCANCODE_5, 0x06}, {SDL_SCANCODE_6, 0x07},
		{SDL_SCANCODE_7, 0x08}, {SDL_SCANCODE_8, 0x09}, {SDL_SCANCODE_9, 0x0A},
		{SDL_SCANCODE_0, 0x0B}, {SDL_SCANCODE_MINUS, 0x0C}, {SDL_SCANCODE_EQUALS, 0x0D},
		{SDL_SCANCODE_BACKSPACE, 0x0E}, {SDL_SCANCODE_TAB, 0x0F},
		{SDL_SCANCODE_Q, 0x10}, {SDL_SCANCODE_W, 0x11}, {SDL_SCANCODE_E, 0x12},
		{SDL_SCANCODE_R, 0x13}, {SDL_SCANCODE_T, 0x14}, {SDL_SCANCODE_Y, 0x15},
		{SDL_SCANCODE_U, 0x16}, {SDL_SCANCODE_I, 0x17}, {SDL_SCANCODE_O, 0x18},
		{SDL_SCANCODE_P, 0x19}, {SDL_SCANCODE_LEFTBRACKET, 0x1A},
		{SDL_SCANCODE_RIGHTBRACKET, 0x1B}, {SDL_SCANCODE_RETURN, 0x1C},
		{SDL_SCANCODE_LCTRL, 0x1D},
		{SDL_SCANCODE_A, 0x1E}, {SDL_SCANCODE_S, 0x1F}, {SDL_SCANCODE_D, 0x20},
		{SDL_SCANCODE_F, 0x21}, {SDL_SCANCODE_G, 0x22}, {SDL_SCANCODE_H, 0x23},
		{SDL_SCANCODE_J, 0x24}, {SDL_SCANCODE_K, 0x25}, {SDL_SCANCODE_L, 0x26},
		{SDL_SCANCODE_SEMICOLON, 0x27}, {SDL_SCANCODE_APOSTROPHE, 0x28},
		{SDL_SCANCODE_GRAVE, 0x29}, {SDL_SCANCODE_LSHIFT, 0x2A},
		{SDL_SCANCODE_BACKSLASH, 0x2B},
		{SDL_SCANCODE_Z, 0x2C}, {SDL_SCANCODE_X, 0x2D}, {SDL_SCANCODE_C, 0x2E},
		{SDL_SCANCODE_V, 0x2F}, {SDL_SCANCODE_B, 0x30}, {SDL_SCANCODE_N, 0x31},
		{SDL_SCANCODE_M, 0x32}, {SDL_SCANCODE_COMMA, 0x33}, {SDL_SCANCODE_PERIOD, 0x34},
		{SDL_SCANCODE_SLASH, 0x35}, {SDL_SCANCODE_RSHIFT, 0x36},
		{SDL_SCANCODE_KP_MULTIPLY, 0x37}, {SDL_SCANCODE_LALT, 0x38},
		{SDL_SCANCODE_SPACE, 0x39}, {SDL_SCANCODE_CAPSLOCK, 0x3A},
		{SDL_SCANCODE_F1, 0x3B}, {SDL_SCANCODE_F2, 0x3C}, {SDL_SCANCODE_F3, 0x3D},
		{SDL_SCANCODE_F4, 0x3E}, {SDL_SCANCODE_F5, 0x3F}, {SDL_SCANCODE_F6, 0x40},
		{SDL_SCANCODE_F7, 0x41}, {SDL_SCANCODE_F8, 0x42}, {SDL_SCANCODE_F9, 0x43},
		{SDL_SCANCODE_F10, 0x44}, {SDL_SCANCODE_NUMLOCKCLEAR, 0x45},
		{SDL_SCANCODE_SCROLLLOCK, 0x46},
		{SDL_SCANCODE_KP_7, 0x47}, {SDL_SCANCODE_KP_8, 0x48}, {SDL_SCANCODE_KP_9, 0x49},
		{SDL_SCANCODE_KP_MINUS, 0x4A}, {SDL_SCANCODE_KP_4, 0x4B}, {SDL_SCANCODE_KP_5, 0x4C},
		{SDL_SCANCODE_KP_6, 0x4D}, {SDL_SCANCODE_KP_PLUS, 0x4E}, {SDL_SCANCODE_KP_1, 0x4F},
		{SDL_SCANCODE_KP_2, 0x50}, {SDL_SCANCODE_KP_3, 0x51}, {SDL_SCANCODE_KP_0, 0x52},
		{SDL_SCANCODE_KP_PERIOD, 0x53}, {SDL_SCANCODE_F11, 0x57}, {SDL_SCANCODE_F12, 0x58},
		{SDL_SCANCODE_PAUSE, 0x61},
		{SDL_SCANCODE_KP_ENTER, 0x9C}, {SDL_SCANCODE_RCTRL, 0x9D},
		{SDL_SCANCODE_KP_DIVIDE, 0xB5}, {SDL_SCANCODE_PRINTSCREEN, 0xB7},
		{SDL_SCANCODE_RALT, 0xB8}, {SDL_SCANCODE_HOME, 0xC7}, {SDL_SCANCODE_UP, 0xC8},
		{SDL_SCANCODE_PAGEUP, 0xC9}, {SDL_SCANCODE_LEFT, 0xCB}, {SDL_SCANCODE_RIGHT, 0xCD},
		{SDL_SCANCODE_END, 0xCF}, {SDL_SCANCODE_DOWN, 0xD0}, {SDL_SCANCODE_PAGEDOWN, 0xD1},
		{SDL_SCANCODE_INSERT, 0xD2}, {SDL_SCANCODE_DELETE, 0xD3},
	};
	size_t i;
	for (i = 0; i < sizeof(map) / sizeof(map[0]); i++)
		sdl_to_dos[map[i].s] = map[i].d;
}

/* Window pixels -> game screen pixels (they differ on HiDPI or a resized window). */
static void to_game_coords(float wx, float wy, short *gx, short *gy)
{
	int ww = 1, wh = 1;
	SDL_GetWindowSize(platform_window, &ww, &wh);
	*gx = (short) (wx * platform_game_w / (ww > 0 ? ww : 1));
	*gy = (short) (wy * platform_game_h / (wh > 0 ? wh : 1));
}

static bool mouse_captured = false;
static SDL_Cursor *crosshair = NULL;
static bool crosshair_shown = false;
static float mouse_wx = 0, mouse_wy = 0;
static int wheel_clicks = 0;

extern int rails_active(void);

bool platform_in_flight(void)
{
	return Function_mode == FMODE_GAME && !In_screen;
}

/* On rails: the game draws its own crosshair where the mouse is, so the
 * system cursor is hidden (not captured: the mouse moves the crosshair).
 * First person (-firstperson): grab the mouse so moving it steers the ship,
 * as in DOS Descent. Menus: a normal cursor that clicks. */
static void update_mouse_capture(void)
{
	bool rails = platform_in_flight() && rails_active();
	bool want = platform_in_flight() && !rails && platform_mouse_flight;

	if (want != mouse_captured) {
		SDL_SetWindowRelativeMouseMode(platform_window, want);
		mouse_captured = want;
	}
	if (rails != crosshair_shown) {
		if (rails)
			SDL_HideCursor();
		else
			SDL_ShowCursor();
		crosshair_shown = rails;
	}
}

/* Mouse position in game-screen pixels, for the crosshair. */
void platform_get_mouse(int *x, int *y)
{
	short gx, gy;
	to_game_coords(mouse_wx, mouse_wy, &gx, &gy);
	*x = gx;
	*y = gy;
}

int platform_take_wheel(void)
{
	int w = wheel_clicks + gamepad_take_zoom();
	wheel_clicks = 0;
	return w;
}

void input_init(void)
{
	build_keymap();
}

void platform_pump_events(void)
{
	static int busy = 0;
	SDL_Event ev;
	short x, y;

	if (busy)
		return;
	busy = 1;
	platform_music_poll();
	update_mouse_capture();
	while (SDL_PollEvent(&ev)) {
		switch (ev.type) {
		case SDL_EVENT_QUIT:
			/* The window's close button: the game asks with its own Yes/No
			 * box (dfox_quit_check(), from menus; in flight ReadControls()
			 * leaves for the game menu, which asks). */
			platform_log("close button");
			platform_quit_requested = 1;
			break;
		case SDL_EVENT_KEY_DOWN:
		case SDL_EVENT_KEY_UP:
			if (ev.key.scancode < SDL_SCANCODE_COUNT && sdl_to_dos[ev.key.scancode]) {
				bool down = ev.type == SDL_EVENT_KEY_DOWN;
				if (SDL_getenv("DFOX_DEBUG_KEYS")) fprintf(stderr, "key %s sc=%d dos=0x%02x\n", down ? "down" : "up", (int) ev.key.scancode, sdl_to_dos[ev.key.scancode]);
				key_handler(sdl_to_dos[ev.key.scancode], down);
			} else if (!ev.key.repeat) {
				/* no DOS key for it (a handheld's extra buttons): the
				 * gamepad code can bind it */
				gamepad_raw_key(ev.key.raw, ev.type == SDL_EVENT_KEY_DOWN);
			}
			break;
		case SDL_EVENT_MOUSE_MOTION:
			if (mouse_captured) {
				touch_dx += (int) ev.motion.xrel;
				touch_dy += (int) ev.motion.yrel;
			} else {
				gamepad_mouse_used();
				mouse_wx = ev.motion.x;
				mouse_wy = ev.motion.y;
				to_game_coords(ev.motion.x, ev.motion.y, &x, &y);
				mouse_set_pos(x, y);
			}
			break;
		case SDL_EVENT_MOUSE_WHEEL:
			wheel_clicks += (int) (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -ev.wheel.y : ev.wheel.y);
			break;
#ifdef __ANDROID__
		/* Touch: the first finger is the mouse (left button). SDL's own
		 * touch-to-mouse events are turned off in main.c. */
		case SDL_EVENT_FINGER_DOWN:
		case SDL_EVENT_FINGER_UP:
		case SDL_EVENT_FINGER_MOTION: {
			static SDL_FingerID finger;
			static int touching = 0;
			int ww = 1, wh = 1;
			SDL_GetWindowSize(platform_window, &ww, &wh);
			if (ev.type == SDL_EVENT_FINGER_DOWN && !touching) {
				finger = ev.tfinger.fingerID;
				touching = 1;
			}
			if (!touching || ev.tfinger.fingerID != finger)
				break;
			mouse_wx = ev.tfinger.x * ww;
			mouse_wy = ev.tfinger.y * wh;
			to_game_coords(mouse_wx, mouse_wy, &x, &y);
			mouse_set_pos(x, y);
			if (ev.type == SDL_EVENT_FINGER_MOTION)
				break;
			if (ev.type == SDL_EVENT_FINGER_UP)
				touching = 0;
			ev.type = ev.type == SDL_EVENT_FINGER_DOWN ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
			ev.button.button = SDL_BUTTON_LEFT;
			ev.button.x = mouse_wx;
			ev.button.y = mouse_wy;
		}
			/* fall through: a click */
#endif
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_BUTTON_UP:
			gamepad_mouse_used();
			if (platform_in_flight()) {
				/* in flight: left = fire primary (Ctrl), right = fire secondary (Space) */
				unsigned char sc = ev.button.button == SDL_BUTTON_LEFT ? 0x1D :
								   ev.button.button == SDL_BUTTON_RIGHT ? 0x39 : 0;
				if (sc)
					key_handler(sc, ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
			} else if (ev.button.button == SDL_BUTTON_LEFT) {
				to_game_coords(ev.button.x, ev.button.y, &x, &y);
				mouse_handler(x, y, ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
			}
			break;
#ifdef __ANDROID__
		case SDL_EVENT_RENDER_DEVICE_RESET:
			platform_log("GL context was lost and recreated");
			break;
		case SDL_EVENT_DID_ENTER_FOREGROUND: {
			extern int platform_resumed;
			platform_resumed = 1;
			break;
		}
#endif
		case SDL_EVENT_WINDOW_FOCUS_LOST:
			if (mouse_captured) {
				SDL_SetWindowRelativeMouseMode(platform_window, false);
				mouse_captured = false;
			}
			break;
		default:
			gamepad_handle_event(&ev);
			break;
		}
	}
	gamepad_update();
	busy = 0;
}

/* Called once per presented frame: the deltas were consumed by this frame. */
void input_end_frame(void)
{
	touch_dx = touch_dy = 0;
}

/* ---- text entry: on PC the physical keyboard is always there. On Android
 * the menus open the on-screen keyboard for text fields; SDL turns what is
 * typed on it into key events, which the keymap above handles. ---- */
#ifdef __ANDROID__
int textIsActive(void) { return SDL_TextInputActive(platform_window) ? 1 : 0; }
void activateText(void) { SDL_StartTextInput(platform_window); }
void deactivateText(void) { SDL_StopTextInput(platform_window); }
#else
int textIsActive(void) { return 0; }
void activateText(void) {}
void deactivateText(void) {}
#endif

/* Open a web page in the browser (About DFox). */
int platform_open_url(const char *url)
{
	return SDL_OpenURL(url) ? 1 : 0;
}
