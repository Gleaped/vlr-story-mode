#pragma once
#include <windows.h>

struct scene {
    float colour[3];   // Of the light: red, green, blue around 1.
    float balance;     // -1 = all the light is on the left, 1 = on the right.
    float brightness;  // 0 to 1.
    BOOL known;
};

// Call when the scenery is drawn and the characters are not yet. `get_proc` is wglGetProcAddress.
// FALSE if this isn't the main picture.
BOOL look_at_scene(void *get_proc);
const struct scene *scene_light(void);
