#pragma once
#include <windows.h>

typedef void (WINAPI *pointer_fn)(unsigned index, int size, unsigned type, unsigned char normalized, int stride, const void *data);

// Call with whatever the game passes to glVertexAttribPointer and glBindBuffer.
void note_pointer(unsigned index, int size, unsigned type, int stride, const void *data);
void note_buffer(unsigned target, unsigned name);

struct shape { const void *normals; int stride; };

// Call right before a part of a character is drawn with these arguments for glDrawElements.
// If it returns TRUE, call finish_shape right after, to give the game its own data back.
BOOL prepare_shape(pointer_fn pointer, unsigned mode, int count, unsigned type, const void *indices, struct shape *was);
void finish_shape(const struct shape *was);
