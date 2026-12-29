#pragma once
#include <windows.h>

// Swaps the game's pictures and textures for the larger copies in the Textures folder
// next to the plugin. Call before the game starts running.
void load_textures(HMODULE self, void (*log)(const char *fmt, ...));

// Call when the game asks the driver for its functions.
void textures_ready(PROC (WINAPI *get_proc)(const char *name));

// What the texture in use belongs to, if it is one of the larger ones.
enum texture_kind { TEXTURE_PLAIN, TEXTURE_CHARACTER, TEXTURE_EYE, TEXTURE_ROUND,  // Round: a thing in a room.
                    TEXTURE_PRINTED,    // Lettering, arrows and such.
                    TEXTURE_ROUGH };    // Walls, floors and ceilings, the only ones to get grain.
enum texture_kind texture_kind(void);

// Whether its corners are to be rounded off.
static inline BOOL texture_is_shaped(enum texture_kind kind) { return kind >= TEXTURE_CHARACTER && kind <= TEXTURE_ROUND; }

// Call after each finished picture. Other programs draw over the game, and the textures they leave in use are news to us.
void textures_next_picture(void);

// Call when the game turns to another texture unit, counted from 0.
void texture_unit(unsigned number);

// Whether the texture in use is one of the larger ones that came with all their sizes.
BOOL texture_has_sizes(unsigned target);
