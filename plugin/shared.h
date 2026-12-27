// Memory shared between the launcher and the plugin running inside the game.
#pragma once
#include <windows.h>

#define VLRSM_MAGIC 0x33534C56  // "VLS3"
#define VLRSM_MAP_NAME L"Local\\VLRStoryMode_%lu"

enum { ST_WAITING, ST_READY, ST_NO_PATTERN, ST_HOOK_FAILED };

// XInput has four controllers; the older interfaces get one entry each.
enum { PAD_DIRECTINPUT = 4, PAD_WINMM, PAD_SOURCES };

typedef struct {
    DWORD tick;      // GetTickCount when last read, 0 if never.
    DWORD buttons;   // XINPUT_GAMEPAD_* bits.
    LONG left_y, right_y;
} PadReport;

typedef struct {
    LONG magic;
    // Launcher to plugin.
    volatile LONG text_delay;     // Milliseconds per letter; the game's own value is 50.
    volatile LONG autoload_slot;  // Save slot to load at the title screen, or 0.
    volatile DWORD panel_in_use;  // GetTickCount, renewed while the controller belongs to the panel, else 0.
    volatile LONG solve;          // 1 or 2 to solve the open puzzle with that answer; the plugin clears it.
    // Plugin to launcher.
    volatile PadReport pads[PAD_SOURCES];
    volatile LONG status;
    volatile LONG ticks;          // Rises while the game's scripts are running.
    volatile LONG seq;            // Odd while `state` is being written.
    char state[2048];
} VlrShared;
