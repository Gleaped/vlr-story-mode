#pragma once
#include <windows.h>

// Swaps the game's painted backgrounds for the larger copies in the Textures folder
// next to the plugin. Call before the game starts running.
void load_textures(HMODULE self, void (*log)(const char *fmt, ...));
