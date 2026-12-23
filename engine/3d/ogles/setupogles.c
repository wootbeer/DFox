//
//  SETUPOGLES.c
//  3D
//
//  Created by Devin Tuchsen on 11/1/15.
//  Copyright © 2015 Devin Tuchsen. All rights reserved.
//

#ifdef OGLES
#ifdef ANDROID_NDK
#include <GLES/gl.h>
#else
#include <OpenGLES/ES1/gl.h>
#endif
#include <math.h>
#include <stdlib.h>
#include "gr.h"
#include "setupogles.h"
#include "viewcontrollerc.h"
#include "3d.h"
#include "globvars.h"

void g3_ogles_start_frame() {
	GLfloat x0, x1, y0, y1;
	GLint x, y;
	GLsizei width, height;
	GLint viewWidth, viewHeight;

	getRenderBufferSize(&viewWidth, &viewHeight);
	x = (grd_curcanv->cv_bitmap.bm_x * viewWidth) / grd_curscreen->sc_w;
	y = (grd_curcanv->cv_bitmap.bm_y * viewHeight) / grd_curscreen->sc_h;
	width = (grd_curcanv->cv_bitmap.bm_w * viewWidth) / grd_curscreen->sc_w;
	height = (grd_curcanv->cv_bitmap.bm_h * viewHeight) / grd_curscreen->sc_h;
	y = viewHeight - y - height;

	glViewport(x, y, width, height);
	glEnable(GL_ALPHA_TEST);
	glAlphaFunc(GL_GEQUAL,0.02);
	glEnable(GL_DEPTH_TEST);
	glDepthFunc(GL_LEQUAL);
	glCullFace(GL_FRONT);
	glClear(GL_DEPTH_BUFFER_BIT);
	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();
	y1 = 0.01f * tan(90.0f * M_PI / 360.0f);
	y0 = -y1;
	x0 = y0;
	x1 = y1;
	glFrustumf(x0, x1, y0, y1, 0.01f, 5000.0f);
	glMatrixMode(GL_MODELVIEW);
	glHint(GL_PERSPECTIVE_CORRECTION_HINT, GL_NICEST);
}

// DFox: the view wiped to black, then everything drawn in this frame fading
// into it between start and end (world units ahead of the eye; end 0: no
// fog). After the view matrix is set, before anything is drawn.
void g3_ogles_world_fog(float start, float end) {
	GLint vp[4];
	GLfloat black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
	float zs = f2fl(Matrix_scale.z);	// the view matrix scales z by the zoom

	glGetIntegerv(GL_VIEWPORT, vp);
	glEnable(GL_SCISSOR_TEST);
	glScissor(vp[0], vp[1], vp[2], vp[3]);
	glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT);
	glDisable(GL_SCISSOR_TEST);
	if (end <= 0)
		return;
	glFogf(GL_FOG_MODE, GL_LINEAR);
	glFogfv(GL_FOG_COLOR, black);
	glFogf(GL_FOG_START, start * zs);
	glFogf(GL_FOG_END, end * zs);
	glHint(GL_FOG_HINT, GL_NICEST);
	glEnable(GL_FOG);
}

void g3_ogles_end_frame() {
	GLint viewWidth, viewHeight;

	glDisable(GL_FOG);

	getRenderBufferSize(&viewWidth, &viewHeight);
	glViewport(0, 0, viewWidth, viewHeight);
	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();
	glOrthof(-1.0f, 1.0f, -1.0f, 1.0f, -1.0f, 1.0f);
	glMatrixMode(GL_MODELVIEW);
	glLoadIdentity();
	glCullFace(GL_BACK);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_ALPHA_TEST);
}

#endif
