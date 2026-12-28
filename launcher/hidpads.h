#pragma once
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

// Reads PlayStation and Xbox controllers straight from Windows. Steam can stand between them and
// the game with a button layout that leaves some out; this sees what is really pressed.
void watch_hid_pads(void);

typedef struct { DWORD buttons; int left_y, right_y; } HidPad;  // As XInput has them.
HidPad read_hid_pads(void);

#ifdef __cplusplus
}
#endif
