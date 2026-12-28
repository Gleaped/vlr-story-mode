#pragma once
#include <stdint.h>
#include <windows.h>

// Fixes the mouth animation. Call once the game has unpacked its code.
void fix_lips(uint8_t *text, size_t size, const volatile LONG *mode, void (*log)(const char *fmt, ...));
