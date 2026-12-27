// Stand-in DINPUT8.dll with one DualShock 4, described by ds4.txt ("<buttons hex> <pov>").
#define DIRECTINPUT_VERSION 0x0800
#include <initguid.h>
#include <dinput.h>
#include <stdio.h>

static ULONG WINAPI release(void *self) { (void)self; return 0; }

static HRESULT WINAPI get_property(IDirectInputDevice8A *self, REFGUID prop, DIPROPHEADER *out) {
    (void)self;
    if (prop == DIPROP_RANGE) { ((DIPROPRANGE *)out)->lMin = -1000; ((DIPROPRANGE *)out)->lMax = 1000; return DI_OK; }
    if (prop == DIPROP_VIDPID) { ((DIPROPDWORD *)out)->dwData = MAKELONG(0x054C, 0x09CC); return DI_OK; }
    return DIERR_UNSUPPORTED;
}

static HRESULT WINAPI get_state(IDirectInputDevice8A *self, DWORD size, void *data) {
    (void)self;
    unsigned buttons = 0;
    int pov = -1;
    FILE *f = fopen("ds4.txt", "r");
    if (!f || size != sizeof(DIJOYSTATE)) return DIERR_INPUTLOST;
    fscanf(f, "%x %d", &buttons, &pov);
    fclose(f);
    DIJOYSTATE *s = data;
    ZeroMemory(s, sizeof *s);
    for (int i = 0; i < 16; i++) s->rgbButtons[i] = buttons & (1u << i) ? 0x80 : 0;
    s->rgdwPOV[0] = (DWORD)pov;
    return DI_OK;
}

static IDirectInputDevice8AVtbl device_table;
static IDirectInput8AVtbl table;
static IDirectInputDevice8A device = {&device_table};
static IDirectInput8A input = {&table};

static HRESULT WINAPI create_device(IDirectInput8A *self, REFGUID id, IDirectInputDevice8A **out, IUnknown *outer) {
    (void)self; (void)id; (void)outer;
    *out = &device;
    return DI_OK;
}

HRESULT WINAPI DirectInput8Create(HINSTANCE inst, DWORD version, REFIID iid, void **out, IUnknown *outer) {
    (void)inst; (void)version; (void)iid; (void)outer;
    device_table.Release = (void *)release;
    device_table.GetProperty = get_property;
    device_table.GetDeviceState = get_state;
    table.Release = (void *)release;
    table.CreateDevice = create_device;
    *out = &input;
    return DI_OK;
}
