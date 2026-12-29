// Keeps an eye on how smoothly the game runs, and on how much of that is our doing.
#pragma once
#include <windows.h>

enum pace_part { PACE_TEXTURES, PACE_SHAPES, PACE_PICTURE, PACE_SCRIPT, PACE_PARTS };

LONGLONG pace_now(void);
// Adds the time since `start` to a part.
void pace_add(enum pace_part part, LONGLONG start);
// Call around handing over a finished picture. Writes a line to the log every half minute.
void pace_frame(LONGLONG before_swap, LONGLONG after_swap, void (*log)(const char *fmt, ...));
