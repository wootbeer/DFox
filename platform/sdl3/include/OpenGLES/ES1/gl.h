/* DFox: the engine's renderer was written for OpenGL ES 1 (Android/iOS).
 * On Android that is what it gets. On PC every call it makes exists in
 * desktop OpenGL 1.1 except the float variants below, so desktop GL is
 * included and those are aliased. */
#ifndef DFOX_GLES1_SHIM_H
#define DFOX_GLES1_SHIM_H
#ifdef __ANDROID__
#include <GLES/gl.h>
#else
#if defined(_WIN32) && !defined(APIENTRY)
/* Keep <windows.h> out of the engine: its byte/WORD/IN/OUT clash with
 * Descent's own types. SDL_opengl.h only needs APIENTRY from it. */
#define APIENTRY __stdcall
#endif
#include <SDL3/SDL_opengl.h>
#define glOrthof   glOrtho
#define glFrustumf glFrustum
#define glClipPlanef(p, eq) do { GLdouble dfox_eq_[4] = { (eq)[0], (eq)[1], (eq)[2], (eq)[3] }; glClipPlane((p), dfox_eq_); } while (0)
#endif
#endif
