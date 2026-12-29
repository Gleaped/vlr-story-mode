// Stand-in for ze2.exe: real Lua 5.1, the byte patterns the plugin looks for,
// and just enough of the game's script tables to exercise story.lua.
#include <stdio.h>
#include <windows.h>
#define DIRECTINPUT_VERSION 0x0800
#define COBJMACROS
#include <initguid.h>
#include <dinput.h>
#include <xinput.h>
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"

lua_State *g_state;
__attribute__((noinline, noclone)) int __cdecl g_pcall(lua_State *L, int a, int r, int e) { return lua_pcall(L, a, r, e); }

__asm__(
    ".text\n"
    "fake_state:\n"
    ".byte 0x8B,0x85,0xE4,0xFE,0xFF,0xFF,0x85,0xC0,0x74,0x09,0x50\n"
    ".fill fake_state + 0x18 - ., 1, 0x90\n"
    ".byte 0x8B,0x35\n .long _g_state\n"
    ".fill fake_state + 0x34 - ., 1, 0x90\n"
    "call _g_pcall\n"
    ".fill fake_state + 0x4E - ., 1, 0x90\n"
    "call _lua_tolstring\n"
    "fake_load:\n"
    ".byte 0x8A,0x01,0x41,0x84,0xC0,0x75,0xF9,0x68\n"
    ".fill fake_load + 0x17 - ., 1, 0x90\n"
    "call _luaL_loadbuffer\n");

typedef struct { BYTE pressed, active; } SteamButton;
#pragma pack(push, 1)
typedef struct { int mode; float x, y; BYTE active; } SteamStick;
#pragma pack(pop)
__declspec(dllimport) void *SteamAPI_ISteamClient_GetISteamController(void *, int, int, const char *);

static void show_steam_controls(void) {
    static void ***controller;
    static WORD last;
    static int last_y;
    if (!controller) controller = SteamAPI_ISteamClient_GetISteamController(NULL, 1, 1, "SteamController004");
    SteamButton *(__attribute__((thiscall)) *button)(void *, SteamButton *, UINT64, UINT64) = (void *)(*controller)[9];
    SteamStick *(__attribute__((thiscall)) *stick)(void *, SteamStick *, UINT64, UINT64) = (void *)(*controller)[12];
    SteamButton b;
    SteamStick s;
    WORD bits = 0;
    for (int i = 0; i < 16; i++) if (button(controller, &b, 7, 1u << i)->pressed) bits |= 1 << i;
    int y = (int)(stick(controller, &s, 7, 1)->y * 100);
    if (bits != last || y != last_y) printf("game sees steam %04x stick %d\n", last = bits, last_y = y);
}

// Prints each change in the controls the game sees, from the stand-in controller DLLs.
static void show_controls(void) {
    static IDirectInputDevice8A *device;
    static WORD last_x, last_d;
    if (!device) {
        IDirectInput8A *di;
        if (FAILED(DirectInput8Create(GetModuleHandle(NULL), 0x0800, &IID_IDirectInput8A, (void **)&di, NULL))) return;
        IDirectInput8_CreateDevice(di, &GUID_Joystick, &device, NULL);
    }
    XINPUT_STATE x = {0};
    XInputGetState(0, &x);
    if (x.Gamepad.wButtons != last_x) printf("game sees xinput %04x\n", last_x = x.Gamepad.wButtons);
    DIJOYSTATE d = {0};
    IDirectInputDevice8_GetDeviceState(device, sizeof d, &d);
    WORD bits = 0;
    for (int i = 0; i < 16; i++) if (d.rgbButtons[i]) bits |= 1 << i;
    if (bits != last_d) printf("game sees directinput %04x\n", last_d = bits);
}

int main(void) {
    freopen("out.txt", "w", stdout);
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("args: %ls\n", GetCommandLineW());
    g_state = luaL_newstate();
    luaL_openlibs(g_state);
    if (luaL_dofile(g_state, "game.lua")) { printf("%s\n", lua_tostring(g_state, -1)); return 1; }
    WNDCLASSA wc = {.lpfnWndProc = DefWindowProcA, .lpszClassName = "CIrrDeviceWin32",
                    .hbrBackground = (HBRUSH)(COLOR_APPWORKSPACE + 1)};
    RegisterClassA(&wc);
    HWND w = CreateWindowExA(0, wc.lpszClassName, "fake", WS_POPUP | WS_VISIBLE, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), 0, 0, 0, 0);
    SetForegroundWindow(w);
    int top = lua_gettop(g_state);
    for (int i = 0; i < 1100; i++) {
        show_controls();
        show_steam_controls();
        lua_getglobal(g_state, "frame");
        lua_pushinteger(g_state, i);
        if (g_pcall(g_state, 1, 0, 0)) { printf("frame error: %s\n", lua_tostring(g_state, -1)); return 1; }
        if (lua_gettop(g_state) != top) { printf("STACK LEAK\n"); return 2; }
        MSG m;
        while (PeekMessageA(&m, 0, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
        Sleep(20);
    }
    printf("done\n");
    return 0;
}
