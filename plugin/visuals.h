#pragma once

// Lights the characters and sharpens textures. Call before the game starts running.
void improve_visuals(HMODULE self, void (*log)(const char *fmt, ...));
