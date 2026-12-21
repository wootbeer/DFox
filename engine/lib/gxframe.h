/* Smooth motion for Descent and Descent II: see gxframe.c. */
#ifndef GXFRAME_H
#define GXFRAME_H

/* At the start of a game (game()): forget the last game's frames */
void gx_frame_reset(void);

/* Around drawing a frame: the time and frame count the drawing sees, and every object moved to
 * where it is between the last two game steps */
void gx_frame_render_begin(void);
void gx_frame_render_end(void);

/* Whether the game's logic steps now (after the frame went to the screen) */
int gx_frame_logic_due(void);

/* The time the step being run covers (calc_frame_time(): the measured one, outside these) */
#include "fix.h"
fix gx_frame_step_time(fix measured);

/* Around a step of the game's logic */
void gx_frame_logic_begin(void);
void gx_frame_logic_end(void);

/* Around a step run outside the pacing (GameLoop(0, ...) from a menu in the middle of a step):
 * it gets the measured time */
void gx_frame_unpaced_begin(void);
void gx_frame_unpaced_end(void);

/* 0 / 1 alternately, per frame drawn (Descent's dynamic light updates half its vertices a frame) */
int gx_frame_render_parity(void);

#endif
