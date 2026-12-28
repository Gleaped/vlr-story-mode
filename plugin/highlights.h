#pragma once
#include <windows.h>

// Hooks the moment a finished picture goes to the screen.
void highlights_ready(void *get_proc, void (*log)(const char *fmt, ...));

// How far plain white steps back so that lamps stand out: 0 = not at all, 1 = normal.
// `force` also does it on a screen without HDR, to look at the effect.
void set_highlights(float strength, BOOL force);

// Remembers the picture so far. Call before drawing something that is no part of the scene.
// SCENE_FLAT: before text; SCENE_ROOM: when some of a room has been drawn, which can happen in
// parts; SCENE_COMPLETE: before the first character. A later one in this list wins.
enum scene_part { SCENE_NONE, SCENE_FLAT, SCENE_ROOM, SCENE_COMPLETE };
void remember_scene(enum scene_part part);
