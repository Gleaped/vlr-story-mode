#include "hidpads.h"
#include <initguid.h>
#include <hidclass.h>
#include <hidsdi.h>
#include <setupapi.h>
#include <stdlib.h>
#include <xinput.h>
#include "common.h"

enum { SONY = 0x054C, DUALSENSE = 0x0CE6, DUALSENSE_EDGE = 0x0DF2, DS4 = 0x05C4, DS4_SLIM = 0x09CC, DS4_DONGLE = 0x0BA0 };
enum { MOST = 4 };

static struct { volatile LONG used, buttons, left_y, right_y, tick; wchar_t path[260]; WORD maker, product; } pads[MOST];

static int stick(BYTE value) { return 32767 - value * 65534 / 255; }  // They count downwards.

// Both generations keep their buttons in the same order, at different places.
static BOOL decode(int slot, const BYTE *r, DWORD size) {
    BOOL new_pad = pads[slot].product == DUALSENSE || pads[slot].product == DUALSENSE_EDGE;
    int sticks, keys;
    if (r[0] == 0x01 && size >= 64 && new_pad) { sticks = 1; keys = 8; }  // DualSense by USB.
    else if (r[0] == 0x31 && size >= 12) { sticks = 2; keys = 9; }        // DualSense by Bluetooth.
    else if (r[0] == 0x11 && size >= 10) { sticks = 3; keys = 7; }        // DualShock 4 by Bluetooth.
    else if (r[0] == 0x01 && size >= 8) { sticks = 1; keys = 5; }         // DualShock 4 by USB; either, in simple mode.
    else return FALSE;
    static const WORD pov[] = {1, 1 | 8, 8, 8 | 2, 2, 2 | 4, 4, 4 | 1};  // XInput: up 1, down 2, left 4, right 8.
    static const WORD face[] = {XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_Y};
    static const WORD rest[] = {XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER, 0, 0,
        XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_START, XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB};
    DWORD out = (r[keys] & 15) < 8 ? pov[r[keys] & 15] : 0;
    for (int i = 0; i < 4; i++) if (r[keys] & (0x10 << i)) out |= face[i];
    for (int i = 0; i < 8; i++) if (r[keys + 1] & (1 << i)) out |= rest[i];
    pads[slot].buttons = out;
    pads[slot].left_y = stick(r[sticks + 1]);
    pads[slot].right_y = stick(r[sticks + 3]);
    pads[slot].tick = GetTickCount() | 1;
    return TRUE;
}

// Xbox controllers, real or from a streaming app, describe their reports to Windows.
static BOOL decode_xbox(int slot, char *report, DWORD size, PHIDP_PREPARSED_DATA layout) {
    static const WORD order[] = {XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y,
        XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER, XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_START,
        XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB};
    static const WORD pov[] = {1, 1 | 8, 8, 8 | 2, 2, 2 | 4, 4, 4 | 1};
    USAGE pressed[32];
    ULONG count = 32, hat = 0;
    DWORD out = 0;
    if (HidP_GetUsages(HidP_Input, HID_USAGE_PAGE_BUTTON, 0, pressed, &count, layout, report, size) != HIDP_STATUS_SUCCESS) return FALSE;
    for (ULONG i = 0; i < count; i++) if (pressed[i] >= 1 && pressed[i] <= 10) out |= order[pressed[i] - 1];
    if (HidP_GetUsageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, HID_USAGE_GENERIC_HATSWITCH, &hat, layout, report, size) == HIDP_STATUS_SUCCESS &&
        hat >= 1 && hat <= 8) out |= pov[hat - 1];
    pads[slot].buttons = out;
    pads[slot].tick = GetTickCount() | 1;
    return TRUE;
}

static DWORD WINAPI follow(void *at) {
    int slot = (int)(INT_PTR)at;
    HANDLE pad = CreateFileW(pads[slot].path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (pad != INVALID_HANDLE_VALUE) {
        BYTE report[1024];
        DWORD size;
        BOOL said = FALSE;
        PHIDP_PREPARSED_DATA layout = NULL;
        HIDP_CAPS caps = {0};
        if (HidD_GetPreparsedData(pad, &layout)) HidP_GetCaps(layout, &caps);
        DWORD length = caps.InputReportByteLength && caps.InputReportByteLength <= sizeof report ? caps.InputReportByteLength : sizeof report;
        while (ReadFile(pad, report, length, &size, NULL) && size) {
            BOOL known = pads[slot].maker == SONY ? decode(slot, report, size) : layout && decode_xbox(slot, (char *)report, size, layout);
            if (!said) log_line(L"Controller %04x is being read directly, report %02x of %lu bytes%ls", pads[slot].product, report[0], size, known ? L"" : L" (unknown)");
            said = TRUE;
        }
        if (layout) HidD_FreePreparsedData(layout);
        CloseHandle(pad);
    } else {
        log_line(L"Controller %04x can't be read directly (error %lu)", pads[slot].product, GetLastError());
        Sleep(60000);
    }
    pads[slot].buttons = 0;
    Sleep(2000);  // Unplugged, or not shared.
    pads[slot].used = 0;
    return 0;
}

static void look_for_pads(void) {
    GUID guid;
    HidD_GetHidGuid(&guid);
    HDEVINFO all = SetupDiGetClassDevsW(&guid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (all == INVALID_HANDLE_VALUE) return;
    SP_DEVICE_INTERFACE_DATA item = {.cbSize = sizeof item};
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(all, NULL, &guid, i, &item); i++) {
        union { SP_DEVICE_INTERFACE_DETAIL_DATA_W d; BYTE room[1024]; } detail;
        detail.d.cbSize = sizeof detail.d;
        if (!SetupDiGetDeviceInterfaceDetailW(all, &item, &detail.d, sizeof detail, NULL, NULL)) continue;
        const wchar_t *path = detail.d.DevicePath;
        int free_slot = -1;
        BOOL known = lstrlenW(path) >= 260;
        for (int s = 0; s < MOST; s++) {
            if (!pads[s].used) free_slot = s;
            else if (!lstrcmpiW(pads[s].path, path)) known = TRUE;
        }
        if (known || free_slot < 0) continue;
        HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        HIDD_ATTRIBUTES a = {.Size = sizeof a};
        BOOL ours = HidD_GetAttributes(h, &a) && (a.VendorID != SONY ? wcsstr(path, L"ig_") || wcsstr(path, L"IG_") :
            a.ProductID == DUALSENSE || a.ProductID == DUALSENSE_EDGE || a.ProductID == DS4 || a.ProductID == DS4_SLIM || a.ProductID == DS4_DONGLE);
        PHIDP_PREPARSED_DATA layout;
        HIDP_CAPS caps = {0};
        if (ours && HidD_GetPreparsedData(h, &layout)) { HidP_GetCaps(layout, &caps); HidD_FreePreparsedData(layout); }
        CloseHandle(h);
        if (caps.UsagePage != 1 || (caps.Usage != 5 && caps.Usage != 4)) continue;  // Gamepad or joystick.
        lstrcpyW(pads[free_slot].path, path);
        pads[free_slot].maker = a.VendorID;
        pads[free_slot].product = a.ProductID;
        pads[free_slot].used = 1;
        HANDLE t = CreateThread(NULL, 0, follow, (void *)(INT_PTR)free_slot, 0, NULL);
        if (t) CloseHandle(t); else pads[free_slot].used = 0;
    }
    SetupDiDestroyDeviceInfoList(all);
}

static DWORD WINAPI look(void *unused) {
    (void)unused;
    for (;;) { look_for_pads(); Sleep(3000); }
    return 0;
}

void watch_hid_pads(void) {
    HANDLE t = CreateThread(NULL, 0, look, NULL, 0, NULL);
    if (t) CloseHandle(t);
}

HidPad read_hid_pads(void) {
    HidPad all = {0, 0, 0};
    DWORD now = GetTickCount();
    for (int s = 0; s < MOST; s++) {
        if (!pads[s].used || !pads[s].tick || (pads[s].maker == SONY && now - (DWORD)pads[s].tick > 500)) continue;  // Xbox ones only report changes.
        all.buttons |= pads[s].buttons;
        if (abs(pads[s].left_y) > abs(all.left_y)) all.left_y = pads[s].left_y;
        if (abs(pads[s].right_y) > abs(all.right_y)) all.right_y = pads[s].right_y;
    }
    return all;
}
