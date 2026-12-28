#pragma once
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

// Reads PlayStation and Xbox controllers straight from Windows. Steam can stand between them and
// the game with a button layout that leaves some out; this sees what is really pressed.
void watch_hid_pads(void);

// What the second copy of the launcher does when started with this argument and the first one's process id.
#define READ_CONTROLLERS L"--read-controllers"
void read_pads_for(DWORD launcher);

// Starts a program as if it had been opened from the desktop, so outside Steam's reach.
BOOL run_from_desktop(const wchar_t *file, const wchar_t *args);

typedef struct { DWORD buttons; int left_y, right_y; } HidPad;  // As XInput has them.
HidPad read_hid_pads(void);

#ifdef __cplusplus
}
#endif
