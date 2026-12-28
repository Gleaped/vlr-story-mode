#pragma once
#include <windows.h>

// Darkens the places where things in a room meet, once the room is drawn and before
// characters, menus and text go over it. `projection` is the scene's, as OpenGL gives it back.
// Leaves everything about the driver's state as it was, except the program in use.
void draw_contact_shadows(void *get_proc, const float projection[16], float strength, void (*log)(const char *fmt, ...));
