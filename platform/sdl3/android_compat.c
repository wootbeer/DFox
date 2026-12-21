/*
 * DFox PC platform layer: things the engine calls that only mean something
 * on Android (touch controls, gyroscope, in-app restarts, the Android
 * gamepad remapper, the system file picker). On PC they are no-ops or
 * fixed values, so the shared engine code stays unchanged.
 */
#include <stdbool.h>
#include "types.h"
#include "newmenu.h"

/* ---- touch controls (no touch screen on PC) ---- */
ubyte Config_touch_control_scale = 2;
void touch_control_scale_changed(void) {}

/* ---- gyroscope ---- */
int haveGyroscope(void) { return 0; }
void startMotion(void) {}
void stopMotion(void) {}
void getRotationRate(double *x, double *y, double *z) { *x = *y = *z = 0.0; }

/* ---- Android gamepad remapper: bindings are still saved in the .plr
 * file, so keep the array the same size as gamepad_remap.c's (22). ---- */
#define GP_NUM_ACTIONS 22
#define GP_UNBOUND (-1)
int Gamepad_bound_keycodes[GP_NUM_ACTIONS];
int Gamepad_stick_layout = 0;

void gamepad_remap_reset_to_defaults(void)
{
	int i;
	for (i = 0; i < GP_NUM_ACTIONS; i++)
		Gamepad_bound_keycodes[i] = GP_UNBOUND;
}

int gamepad_menu_confirm_poll(void) { return 0; }

void do_remap_gamepad_menu(void)
{
	nm_messagebox(NULL, 1, "Ok", "Gamepad remapping is not\navailable on PC yet.\nUse Customize Controls.");
}

/* ---- display options: the window is resized instead ---- */
void setRenderScaleIndex(int index) { (void) index; }
void setAspectRatio43(int on) { (void) on; }
void restartAppForSettingsChange(void) {}

/* ---- mission packs: on PC just copy .MSN + .HOG next to DESCENT.HOG ---- */
void openMissionPackPicker(void)
{
	nm_messagebox(NULL, 1, "Ok", "Copy the mission's .MSN and .HOG\nfiles into the game data folder.");
}
