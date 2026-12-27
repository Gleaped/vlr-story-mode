#pragma once
#include <windows.h>
#include "../plugin/shared.h"

#ifdef __cplusplus
extern "C" {
#endif

void log_line(const wchar_t *fmt, ...);

// Shows the guide panel when its keys are held, until the game closes.
// Settings changed in the panel are saved to `ini`.
void run_overlay(HANDLE game, DWORD game_pid, VlrShared *shared, const wchar_t *ini);

// Text speed as a percentage of the game's own; 0 means instant.
int text_delay_for_speed(int percent);

#ifdef __cplusplus
}
#endif
