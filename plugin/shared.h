// Memory shared between the launcher and the plugin running inside the game.
#pragma once
#include <windows.h>

#define VLRSM_MAGIC 0x35534C56  // "VLS5"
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
    volatile LONG skip_maps;      // 1 to cut the walks across the map short.
    volatile LONG skip_seen;      // 1 to fast-forward by itself where the game allows it.
    volatile LONG fix_lips;       // 1: after a line, mouths return to the pose's expression. 2: they relax. 0 at the start: no fix.
    volatile RECT panel;          // Where the panel is on screen; empty while it is closed.
    volatile LONG keys[4];        // The guide's key combination, main key last.
    // Plugin to launcher.
    volatile LONG wheel;          // Mouse wheel movement over the panel; the launcher takes it.
    volatile PadReport pads[PAD_SOURCES];
    volatile LONG status;
    volatile LONG ticks;          // Rises while the game's scripts are running.
    volatile LONG seq;            // Odd while `state` is being written.
    char state[2048];
} VlrShared;
