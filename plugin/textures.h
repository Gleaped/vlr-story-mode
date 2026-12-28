#pragma once
#include <windows.h>

// Swaps the game's pictures and textures for the larger copies in the Textures folder
// next to the plugin. Call before the game starts running.
void load_textures(HMODULE self, void (*log)(const char *fmt, ...));

// Call when the game asks the driver for its functions.
void textures_ready(PROC (WINAPI *get_proc)(const char *name));

// What the texture in use belongs to, if it is one of the larger ones.
enum texture_kind { TEXTURE_PLAIN, TEXTURE_CHARACTER, TEXTURE_EYE, TEXTURE_ROUND,  // Round: a thing in a room.
                    TEXTURE_PRINTED };  // Lettering, arrows and such: no grain.
enum texture_kind texture_kind(void);

// Call when the game turns to another texture unit, counted from 0.
void texture_unit(unsigned number);
