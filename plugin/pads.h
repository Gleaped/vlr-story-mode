// Reads every controller the game reads, and hides them from the game while the
// panel is in use. Working inside the game means Steam Input, wireless pads and
// the virtual pads made by streaming hosts all look the same to the panel.
#pragma once
#include "shared.h"

// Call as early as possible, after MH_Initialize.
void watch_pads(VlrShared *shared, void (*log)(const char *fmt, ...));
// Call after that, from a thread of our own: it waits until the game has started Steam.
void watch_steam_pads(void);
