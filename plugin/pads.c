#define DIRECTINPUT_VERSION 0x0800
#define COBJMACROS
#include <initguid.h>
#include <dinput.h>
#include <mmsystem.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <xinput.h>
#include "../third_party/minhook/include/MinHook.h"
#include "pads.h"

enum { VENDOR_SONY = 0x054C, VENDOR_NINTENDO = 0x057E };

typedef DWORD(WINAPI *xinput_fn)(DWORD, XINPUT_STATE *);
typedef MMRESULT(WINAPI *joy_fn)(UINT, JOYINFOEX *);
typedef HRESULT(WINAPI *di_state_fn)(IDirectInputDevice8A *, DWORD, void *);
typedef HRESULT(WINAPI *di_create_fn)(HINSTANCE, DWORD, REFIID, void **, IUnknown *);

static VlrShared *shared;
static xinput_fn real_xinput;
static joy_fn real_joy;
static di_state_fn real_di_state;
static void (*say)(const char *fmt, ...);

// TRUE while the controls belong to the panel.
static BOOL panel_active(void) {
    DWORD in_use = shared->panel_in_use;
    // The launcher keeps renewing this, so a crash there can't lock the controls. It may have
    // done so just after we looked at the clock, hence the signed comparison.
    return in_use && (LONG)(GetTickCount() - in_use) < 1000;
}

// Records what a controller is doing. TRUE if the game must not see it: while the
// panel is in use, and after that until everything has been let go.
static BOOL report(int source, DWORD buttons, int left_y, int right_y) {
    static BOOL draining[PAD_SOURCES];
    volatile PadReport *pad = &shared->pads[source];
    DWORD now = GetTickCount();
    pad->buttons = buttons;
    pad->left_y = left_y;
    pad->right_y = right_y;
    pad->tick = now ? now : 1;
    if (panel_active()) return draining[source] = TRUE;
    if (!buttons && abs(left_y) < 12000 && abs(right_y) < 12000) draining[source] = FALSE;
    return draining[source];
}

static DWORD WINAPI xinput_hook(DWORD user, XINPUT_STATE *state) {
    DWORD result = real_xinput(user, state);
    if (result == ERROR_SUCCESS && user < XUSER_MAX_COUNT) {
        XINPUT_GAMEPAD *g = &state->Gamepad;
        if (report(user, g->wButtons, g->sThumbLY, g->sThumbRY)) memset(g, 0, sizeof *g);
    }
    return result;
}

// Numbered buttons, as older interfaces report them, to XInput's names.
static DWORD name_buttons(DWORD pressed, DWORD pov, WORD vendor) {
    static const WORD xbox[] = {XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y,
        XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER, XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_START,
        XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB, 0, 0};
    static const WORD sony[] = {XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_Y,
        XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER, 0, 0, XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_START,
        XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB};
    static const WORD nintendo[] = {XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y,
        XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER, 0, 0, XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_START,
        XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB};
    const WORD *names = vendor == VENDOR_SONY ? sony : vendor == VENDOR_NINTENDO ? nintendo : xbox;
    DWORD out = 0;
    for (int i = 0; i < 12; i++) if (pressed & (1u << i)) out |= names[i];
    if ((pov & 0xFFFF) != 0xFFFF) {
        if (pov >= 29250 || pov <= 6750) out |= XINPUT_GAMEPAD_DPAD_UP;
        if (pov >= 2250 && pov <= 15750) out |= XINPUT_GAMEPAD_DPAD_RIGHT;
        if (pov >= 11250 && pov <= 24750) out |= XINPUT_GAMEPAD_DPAD_DOWN;
        if (pov >= 20250 && pov <= 33750) out |= XINPUT_GAMEPAD_DPAD_LEFT;
    }
    return out;
}

// These interfaces count downwards; XInput counts upwards.
static int stick(LONG value, LONG low, LONG high) {
    if (high <= low) return 0;
    return 32767 - (int)((LONGLONG)(value - low) * 65534 / (high - low));
}

static HRESULT WINAPI di_state_hook(IDirectInputDevice8A *device, DWORD size, void *data) {
    HRESULT result = real_di_state(device, size, data);
    if (FAILED(result) || (size != sizeof(DIJOYSTATE) && size != sizeof(DIJOYSTATE2))) return result;
    DIJOYSTATE *s = data;
    DIPROPRANGE range = {.diph = {sizeof range, sizeof(DIPROPHEADER), DIJOFS_Y, DIPH_BYOFFSET}};
    if (FAILED(IDirectInputDevice8_GetProperty(device, DIPROP_RANGE, &range.diph))) { range.lMin = 0; range.lMax = 65535; }
    DIPROPDWORD id = {.diph = {sizeof id, sizeof(DIPROPHEADER), 0, DIPH_DEVICE}};
    WORD vendor = SUCCEEDED(IDirectInputDevice8_GetProperty(device, DIPROP_VIDPID, &id.diph)) ? LOWORD(id.dwData) : 0;

    DWORD pressed = 0;
    for (int i = 0; i < 32; i++) if (s->rgbButtons[i] & 0x80) pressed |= 1u << i;
    LONG *right_x = vendor == VENDOR_SONY ? &s->lZ : &s->lRx, *right_y = vendor == VENDOR_SONY ? &s->lRz : &s->lRy;
    if (report(PAD_DIRECTINPUT, name_buttons(pressed, s->rgdwPOV[0], vendor),
               stick(s->lY, range.lMin, range.lMax), stick(*right_y, range.lMin, range.lMax))) {
        s->lX = s->lY = *right_x = *right_y = range.lMin + (range.lMax - range.lMin) / 2;
        memset(s->rgdwPOV, 0xFF, sizeof s->rgdwPOV);
        memset(s->rgbButtons, 0, sizeof s->rgbButtons);
    }
    return result;
}

static MMRESULT WINAPI joy_hook(UINT id, JOYINFOEX *info) {
    MMRESULT result = real_joy(id, info);
    if (result != JOYERR_NOERROR) return result;
    static JOYCAPSA caps;
    static UINT known = (UINT)-1;
    if (known != id && joyGetDevCapsA(id, &caps, sizeof caps) == JOYERR_NOERROR) known = id;
    BOOL sony = known == id && caps.wMid == VENDOR_SONY;
    DWORD *right_y = sony ? &info->dwRpos : &info->dwUpos;
    int ry = info->dwFlags & (sony ? JOY_RETURNR : JOY_RETURNU) ? stick(*right_y, 0, 65535) : 0;
    DWORD buttons = info->dwFlags & JOY_RETURNBUTTONS ? info->dwButtons : 0;
    DWORD pov = info->dwFlags & JOY_RETURNPOV ? info->dwPOV : 0xFFFF;
    if (report(PAD_WINMM, name_buttons(buttons, pov, known == id ? caps.wMid : 0),
               info->dwFlags & JOY_RETURNY ? stick(info->dwYpos, 0, 65535) : 0, ry)) {
        info->dwXpos = info->dwYpos = *right_y = 32767;
        if (sony) info->dwZpos = 32767; else info->dwRpos = 32767;
        info->dwButtons = info->dwButtonNumber = 0;
        info->dwPOV = 0xFFFF;
    }
    return result;
}

// The game asks Steam for its controls first: named ones such as BUTTON_A and Stick_L, one at a
// time, through version 4 of Steam's controller interface. None of the functions above see those.
typedef struct { BYTE pressed, active; } SteamButton;
#pragma pack(push, 1)
typedef struct { int mode; float x, y; BYTE active; } SteamStick;
#pragma pack(pop)
#define STEAM_CALL __attribute__((thiscall))
typedef SteamButton *(STEAM_CALL *steam_button_fn)(void *, SteamButton *, UINT64, UINT64);
typedef SteamStick *(STEAM_CALL *steam_stick_fn)(void *, SteamStick *, UINT64, UINT64);
enum { STEAM_BUTTON = 9, STEAM_STICK = 12 };  // Places in the interface's table.
static steam_button_fn real_steam_button;
static steam_stick_fn real_steam_stick;

// As report(), for one named control of one controller.
static BOOL hold_back(UINT64 pad, UINT64 control, BOOL stick, BOOL pressed) {
    static struct { UINT64 pad, control; BOOL stick, draining; } known[128];
    static int count;
    int i = 0;
    while (i < count && (known[i].control != control || known[i].pad != pad || known[i].stick != stick)) i++;
    if (i == count) {
        if (count == ARRAYSIZE(known)) return panel_active();
        if (!count) say("controllers: the game reads them through Steam");
        known[i].pad = pad;
        known[i].control = control;
        known[i].stick = stick;
        count++;
    }
    if (panel_active()) known[i].draining = TRUE;
    else if (!pressed) known[i].draining = FALSE;
    static BOOL said;
    if (known[i].draining && pressed && !said) { said = TRUE; say("controllers: Steam's buttons are kept for the panel"); }
    return known[i].draining;
}

static SteamButton *STEAM_CALL steam_button_hook(void *self, SteamButton *out, UINT64 pad, UINT64 control) {
    SteamButton *result = real_steam_button(self, out, pad, control);
    if (hold_back(pad, control, FALSE, result->pressed)) result->pressed = 0;
    return result;
}

static SteamStick *STEAM_CALL steam_stick_hook(void *self, SteamStick *out, UINT64 pad, UINT64 control) {
    SteamStick *result = real_steam_stick(self, out, pad, control);
    if (hold_back(pad, control, TRUE, result->x * result->x + result->y * result->y > 0.1f)) result->x = result->y = 0;
    return result;
}

static BOOL replace_entry(void **entry, void *with) {
    DWORD old;
    if (!VirtualProtect(entry, sizeof *entry, PAGE_READWRITE, &old)) return FALSE;
    *entry = with;
    VirtualProtect(entry, sizeof *entry, old, &old);
    return TRUE;
}

void watch_steam_pads(void) {
    typedef int(__cdecl *handle_fn)(void);
    typedef void *(__cdecl *create_fn)(const char *);
    typedef void *(__cdecl *controller_fn)(void *, int, int, const char *);
    handle_fn user = NULL, pipe = NULL;
    create_fn create = NULL;
    controller_fn get = NULL;
    HMODULE steam = GetModuleHandleW(L"steam_api.dll");
    if (steam) {
        *(FARPROC *)&user = GetProcAddress(steam, "SteamAPI_GetHSteamUser");
        *(FARPROC *)&pipe = GetProcAddress(steam, "SteamAPI_GetHSteamPipe");
        *(FARPROC *)&create = GetProcAddress(steam, "SteamInternal_CreateInterface");
        *(FARPROC *)&get = GetProcAddress(steam, "SteamAPI_ISteamClient_GetISteamController");
    }
    if (!user || !pipe || !create || !get) { say("controllers: no Steam interface"); return; }
    for (int i = 0; i < 600 && !user(); i++) Sleep(100);  // Until the game has connected to Steam.
    void *client = user() ? create("SteamClient017") : NULL;
    void *controller = client ? get(client, user(), pipe(), "SteamController004") : NULL;
    if (!controller) { say("controllers: Steam's interface can't be reached"); return; }
    void **table = *(void ***)controller;  // Shared with the object the game holds.
    real_steam_button = (steam_button_fn)table[STEAM_BUTTON];
    real_steam_stick = (steam_stick_fn)table[STEAM_STICK];
    BOOL b = replace_entry(&table[STEAM_BUTTON], (void *)steam_button_hook);
    BOOL s = replace_entry(&table[STEAM_STICK], (void *)steam_stick_hook);
    say("controllers: steam buttons=%d sticks=%d", b, s);
}

// Swaps one of the game's imported functions; returns the original. Doing it in
// the import table keeps Steam Input's own hook on the function working.
static void *replace_import(const char *dll, const char *name, WORD ordinal, void *with) {
    uint8_t *base = (uint8_t *)GetModuleHandleW(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    DWORD at = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (!at) return NULL;
    for (IMAGE_IMPORT_DESCRIPTOR *d = (void *)(base + at); d->Name; d++) {
        if (_stricmp((char *)base + d->Name, dll) || !d->OriginalFirstThunk) continue;
        IMAGE_THUNK_DATA *names = (void *)(base + d->OriginalFirstThunk), *slots = (void *)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, slots++) {
            BOOL match = IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)
                ? IMAGE_ORDINAL(names->u1.Ordinal) == ordinal
                : !strcmp((char *)((IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData))->Name, name);
            if (!match) continue;
            void *original = (void *)slots->u1.Function;
            DWORD old;
            if (!VirtualProtect(slots, sizeof *slots, PAGE_READWRITE, &old)) return NULL;
            slots->u1.Function = (DWORD)with;
            VirtualProtect(slots, sizeof *slots, old, &old);
            return original;
        }
    }
    return NULL;
}

// All DirectInput devices share one GetDeviceState, so a spare device shows where it is.
static BOOL hook_directinput(void) {
    HMODULE dll = GetModuleHandleW(L"dinput8.dll");
    di_create_fn create = NULL;
    if (dll) *(FARPROC *)&create = GetProcAddress(dll, "DirectInput8Create");
    IDirectInput8A *di = NULL;
    IDirectInputDevice8A *device = NULL;
    if (!create || FAILED(create(GetModuleHandleW(NULL), DIRECTINPUT_VERSION, &IID_IDirectInput8A, (void **)&di, NULL)))
        return FALSE;
    void *target = NULL;
    if (SUCCEEDED(IDirectInput8_CreateDevice(di, &GUID_SysKeyboard, &device, NULL))) {
        target = (void *)device->lpVtbl->GetDeviceState;
        IDirectInputDevice8_Release(device);
    }
    IDirectInput8_Release(di);
    return target && MH_CreateHook(target, (void *)di_state_hook, (void **)&real_di_state) == MH_OK &&
           MH_EnableHook(target) == MH_OK;
}

void watch_pads(VlrShared *memory, void (*log)(const char *fmt, ...)) {
    shared = memory;
    say = log;
    // Set the originals first: the game may call a replacement straight away.
    HMODULE xinput = GetModuleHandleW(L"xinput1_3.dll"), winmm = GetModuleHandleW(L"winmm.dll");
    if (xinput) *(FARPROC *)&real_xinput = GetProcAddress(xinput, (LPCSTR)2);
    if (winmm) *(FARPROC *)&real_joy = GetProcAddress(winmm, "joyGetPosEx");
    BOOL x = real_xinput && replace_import("xinput1_3.dll", "XInputGetState", 2, (void *)xinput_hook);
    BOOL j = real_joy && replace_import("winmm.dll", "joyGetPosEx", 0, (void *)joy_hook);
    log("controllers: xinput=%d directinput=%d winmm=%d", x, hook_directinput(), j);
}
