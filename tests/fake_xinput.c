// Stand-in XINPUT1_3.dll: controller 0 is described by pad.txt ("<buttons hex> <left y> <right y>").
#include <stdio.h>
#include <windows.h>
#include <xinput.h>

DWORD WINAPI XInputGetState(DWORD user, XINPUT_STATE *state) {
    unsigned buttons = 0;
    int ly = 0, ry = 0;
    FILE *f = user ? NULL : fopen("pad.txt", "r");
    if (!f) return ERROR_DEVICE_NOT_CONNECTED;
    fscanf(f, "%x %d %d", &buttons, &ly, &ry);
    fclose(f);
    ZeroMemory(state, sizeof *state);
    state->Gamepad.wButtons = buttons;
    state->Gamepad.sThumbLY = ly;
    state->Gamepad.sThumbRY = ry;
    return ERROR_SUCCESS;
}
