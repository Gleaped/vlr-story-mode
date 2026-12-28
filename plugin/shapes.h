#pragma once
#include <windows.h>

struct shape { const void *normals; int stride; };

// Call right before a part of a character is drawn with these arguments for glDrawElements.
// If it returns TRUE, call finish_shape right after, to give the game its own data back.
BOOL prepare_shape(void *get_proc, unsigned mode, int count, unsigned type, const void *indices, struct shape *was);
void finish_shape(const struct shape *was);
