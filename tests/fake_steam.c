// Stand-in steam_api.dll: version 4 of the controller interface, with the controls of pad.txt
// (see fake_xinput.c). A button's handle is its XInput bit; the left stick's is 1.
#include <stdio.h>
#include <windows.h>

#define METHOD __attribute__((thiscall))
typedef struct { BYTE pressed, active; } Button;
#pragma pack(push, 1)
typedef struct { int mode; float x, y; BYTE active; } Stick;
#pragma pack(pop)

static void read_pad(unsigned *buttons, int *ly) {
    int ry;
    FILE *f = fopen("pad.txt", "r");
    *buttons = *ly = 0;
    if (!f) return;
    fscanf(f, "%x %d %d", buttons, ly, &ry);
    fclose(f);
}

static Button *METHOD get_button(void *self, Button *out, UINT64 pad, UINT64 control) {
    unsigned buttons;
    int ly;
    (void)self; (void)pad;
    read_pad(&buttons, &ly);
    out->pressed = (buttons & (unsigned)control) != 0;
    out->active = 1;
    return out;
}

static Stick *METHOD get_stick(void *self, Stick *out, UINT64 pad, UINT64 control) {
    unsigned buttons;
    int ly;
    (void)self; (void)pad; (void)control;
    read_pad(&buttons, &ly);
    *out = (Stick){0, 0, ly / 32767.f, 1};
    return out;
}

static void *table[16] = {[9] = (void *)get_button, [12] = (void *)get_stick};
static struct { void **table; } controller = {table};

__declspec(dllexport) int SteamAPI_GetHSteamUser(void) { return 1; }
__declspec(dllexport) int SteamAPI_GetHSteamPipe(void) { return 1; }
__declspec(dllexport) void *SteamInternal_CreateInterface(const char *version) { return strcmp(version, "SteamClient017") ? NULL : &controller; }
__declspec(dllexport) void *SteamAPI_ISteamClient_GetISteamController(void *client, int user, int pipe, const char *version) {
    (void)client; (void)user; (void)pipe;
    return strcmp(version, "SteamController004") ? NULL : &controller;
}
