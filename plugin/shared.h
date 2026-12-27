// Memory shared between the launcher and the plugin running inside the game.
#pragma once
#include <windows.h>

#define VLRSM_MAGIC 0x31534C56  // "VLS1"
#define VLRSM_MAP_NAME L"Local\\VLRStoryMode_%lu"

enum { ST_WAITING, ST_READY, ST_NO_PATTERN, ST_HOOK_FAILED };

typedef struct {
    LONG magic;
    // Launcher to plugin.
    volatile LONG text_delay;     // Milliseconds per letter; the game's own value is 50.
    volatile LONG autoload_slot;  // Save slot to load at the title screen, or 0.
    // Plugin to launcher.
    volatile LONG status;
    volatile LONG ticks;          // Rises while the game's scripts are running.
    volatile LONG seq;            // Odd while `state` is being written.
    char state[2048];
} VlrShared;
