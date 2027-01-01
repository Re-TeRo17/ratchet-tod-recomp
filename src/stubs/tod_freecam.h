/*
 * Free camera (photo mode base, issue #43): see tod_freecam.cpp. Off unless TOD_FREECAM=1.
 */
#pragma once

#include "cellPad.h"   /* has its own extern "C" */

/* One pad poll (pad thread): F6 toggles, and while the free camera is on it reads keyboard, mouse and sticks and keeps the
 * game's pad neutral. Returns nonzero while it is on: the caller must then leave `out` untouched (already neutral). */
extern "C" int tod_freecam_input(int focused, CellPadHostInput* out);

/* The F1 page owns the input: stop moving and give the cursor back (pad thread). */
extern "C" void tod_freecam_hold(void);

/* Keeps the game's HUD off screen while the free camera is on and puts it back after (unless TOD_FREECAM_HUD=1). Called by the
 * camera hook every frame; also to be called after func_00660CD8, which rewrites the HUD transform (ui_xform.cpp). */
extern "C" void tod_freecam_hud(void);

/* The effect viewer (F11, window in tod_overlay.cpp): the world stops and the camera turns around Ratchet, or around what is in
 * front of it when he is not. Any thread. */
extern "C" int  tod_viewer_allowed(void);              /* TOD_FREECAM=1 */
extern "C" int  tod_viewer_open(void);
extern "C" void tod_viewer_set(int on);
extern "C" int  tod_viewer_frozen(void);
extern "C" void tod_viewer_freeze(int on);
extern "C" void tod_viewer_center(void);               /* back on Ratchet */
extern "C" void tod_viewer_orbit(float turn, float tilt);   /* radians */
extern "C" void tod_viewer_pan(float x, float y);      /* fractions of the screen height, + = the scene goes right / down */
extern "C" void tod_viewer_zoom(float steps);          /* wheel steps, + = closer */
