// Loaded into ze2.exe by the launcher. Runs story.lua on the game's own thread.
//
// The way the game's Lua functions are located comes from VLR.Fixes by Murugo
// (MIT license, https://github.com/Murugo/VLR.Fixes).
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../third_party/minhook/include/MinHook.h"
#include "lips.h"
#include "pace.h"
#include "pads.h"
#include "shared.h"
#include "story_lua.h"
#include "visuals.h"

typedef int (*loadbuffer_fn)(void *L, const char *buf, size_t size, const char *name);
typedef int (*pcall_fn)(void *L, int nargs, int nresults, int errfunc);
typedef const char *(*tolstring_fn)(void *L, int index, size_t *len);

static loadbuffer_fn lua_load;
static pcall_fn game_pcall, real_pcall;
static tolstring_fn lua_tostr;
static void **lua_state;
static VlrShared *shared;
static wchar_t log_path[MAX_PATH];
static int depth;
static DWORD last_tick;

static void log_line(const char *fmt, ...) {
    FILE *f = _wfopen(log_path, L"a");
    if (!f) return;
    va_list args;
    va_start(args, fmt);
    vfprintf(f, fmt, args);
    va_end(args);
    fputc('\n', f);
    fclose(f);
}

static void publish(const char *text) {
    InterlockedIncrement(&shared->seq);
    snprintf(shared->state, sizeof shared->state, "%s", text);
    InterlockedIncrement(&shared->seq);
}

static void tick(void *L) {
    static char last[64];
    char head[128], script[sizeof STORY_LUA + 128];
    snprintf(head, sizeof head, "local DELAY, SLOT, SOLVE, MAPS, SEEN = %ld, %ld, %ld, %ld, %ld ", shared->text_delay, shared->autoload_slot,
             InterlockedExchange(&shared->solve, 0), shared->skip_maps, shared->skip_seen);
    int size = snprintf(script, sizeof script, "%s%s", head, STORY_LUA);

    // Leave the Lua stack as we found it without needing lua_settop: a function
    // placed first swallows the result once we have read it.
    if (lua_load(L, "", 0, "vlrsm")) return;
    int failed = lua_load(L, script, size, "=story") || real_pcall(L, 0, 1, 0);
    const char *result = lua_tostr(L, -1, NULL);
    char copy[sizeof shared->state];
    snprintf(copy, sizeof copy, "%s%s", failed ? "error|" : "", result ? result : "?");
    real_pcall(L, 1, 0, 0);

    if (!strcmp(copy, "installed")) shared->autoload_slot = 0;
    publish(copy);
    InterlockedIncrement(&shared->ticks);
    if (strncmp(copy, last, sizeof last - 1)) {
        snprintf(last, sizeof last, "%.63s", copy);
        log_line("state: %.200s", copy);
    }
}

static WNDPROC game_proc;

static BOOL over_panel(void) {
    RECT r = {shared->panel.left, shared->panel.top, shared->panel.right, shared->panel.bottom};
    POINT at;
    return GetCursorPos(&at) && PtInRect(&r, at);
}

// The guide's own key, while the rest of its combination is down.
static BOOL guide_key(WPARAM key) {
    int last = 0;
    while (last < 3 && shared->keys[last + 1]) last++;
    if (!last || key != (WPARAM)shared->keys[last]) return FALSE;
    for (int i = 0; i < last; i++) if (GetKeyState(shared->keys[i]) >= 0) return FALSE;
    return TRUE;
}

enum { CTRL_TIMER = 0x564C };
static enum { CTRL_IDLE, CTRL_WAITING, CTRL_OURS, CTRL_PASSED } ctrl;

// Ctrl alone switches the game's automatic reading, so it is held back until we
// know whether it belongs to one of our shortcuts. TRUE if the game mustn't see it.
static BOOL hold_back_ctrl(HWND w, UINT m, LPARAM lp) {
    if (m == WM_KEYDOWN) {
        if (ctrl == CTRL_IDLE) {
            ctrl = shared->panel.right > shared->panel.left ? CTRL_OURS : CTRL_WAITING;
            if (ctrl == CTRL_WAITING) SetTimer(w, CTRL_TIMER, 400, NULL);
        }
        return ctrl != CTRL_PASSED;
    }
    BOOL tapped = ctrl == CTRL_WAITING, passed = ctrl == CTRL_PASSED;
    KillTimer(w, CTRL_TIMER);
    ctrl = CTRL_IDLE;
    if (tapped) {  // Long enough for the game to notice.
        CallWindowProcA(game_proc, w, WM_KEYDOWN, VK_CONTROL, lp & 0x1FFFFFF);
        SetTimer(w, CTRL_TIMER + 1, 60, NULL);
    }
    return !passed;
}

// Keeps what is meant for the panel away from the game. The game takes hold of
// the mouse, so the panel's own window can't be relied on to get the clicks.
static LRESULT CALLBACK window_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK:
        if (over_panel()) return 0;
        break;
    case WM_MOUSEWHEEL:
        if (!over_panel()) break;
        InterlockedExchangeAdd(&shared->wheel, GET_WHEEL_DELTA_WPARAM(wp));
        return 0;
    case WM_TIMER:
        if (wp == CTRL_TIMER || wp == CTRL_TIMER + 1) {
            KillTimer(w, wp);
            if (wp == CTRL_TIMER + 1) CallWindowProcA(game_proc, w, WM_KEYUP, VK_CONTROL, 0xC01D0001);
            else if (ctrl == CTRL_WAITING) {
                ctrl = CTRL_PASSED;
                CallWindowProcA(game_proc, w, WM_KEYDOWN, VK_CONTROL, 0x001D0001);
            }
            return 0;
        }
        break;
    case WM_KEYUP:
        if (wp == VK_CONTROL && hold_back_ctrl(w, m, lp)) return 0;
        break;
    case WM_KEYDOWN:
        if (wp == VK_CONTROL && hold_back_ctrl(w, m, lp)) return 0;
        if (guide_key(wp)) {
            if (ctrl == CTRL_WAITING) ctrl = CTRL_OURS;
            return 0;
        }
        if (shared->panel.right > shared->panel.left && GetKeyState(VK_CONTROL) < 0 &&
            (wp == VK_RETURN || (wp >= VK_LEFT && wp <= VK_DOWN))) return 0;
        break;
    }
    return CallWindowProcA(game_proc, w, m, wp, lp);
}

static BOOL CALLBACK find_window(HWND w, LPARAM found) {
    DWORD pid;
    char cls[64];
    GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(w)) return TRUE;
    GetClassNameA(w, cls, sizeof cls);
    if (strcmp(cls, "CIrrDeviceWin32")) return TRUE;
    *(HWND *)found = w;
    return FALSE;
}

static int pcall_hook(void *L, int nargs, int nresults, int errfunc) {
    depth++;
    int result = real_pcall(L, nargs, nresults, errfunc);
    // Only between the game's own top-level script calls.
    if (--depth == 0 && L == *lua_state && GetTickCount() - last_tick >= 50) {
        last_tick = GetTickCount();
        depth++;
        LONGLONG start = pace_now();
        tick(L);
        pace_add(PACE_SCRIPT, start);
        depth--;
    }
    return result;
}

static uint8_t *find(uint8_t *text, size_t size, const uint8_t *pattern, size_t n) {
    uint8_t *hit = NULL;
    for (size_t i = 0; i + n <= size; i++) {
        if (text[i] != pattern[0] || memcmp(text + i, pattern, n)) continue;
        if (hit) return NULL;  // Ambiguous: refuse to guess.
        hit = text + i;
    }
    return hit;
}

// Target of the `call` instruction at p, or NULL if there isn't one.
static void *call_target(uint8_t *p, uint8_t *text, size_t size) {
    int32_t rel;
    if (*p != 0xE8) return NULL;
    memcpy(&rel, p + 1, 4);
    uint8_t *target = p + 5 + rel;
    return target >= text && target < text + size ? target : NULL;
}

static BOOL locate(uint8_t *text, size_t size, BOOL report) {
    static const uint8_t state_code[] = {0x8B, 0x85, 0xE4, 0xFE, 0xFF, 0xFF, 0x85, 0xC0, 0x74, 0x09, 0x50};
    static const uint8_t load_code[] = {0x8A, 0x01, 0x41, 0x84, 0xC0, 0x75, 0xF9, 0x68};
    uint8_t *s = find(text, size, state_code, sizeof state_code);
    uint8_t *l = find(text, size, load_code, sizeof load_code);
    if (!s || !l) {
        if (report) log_line("patterns: state=%p load=%p", (void *)s, (void *)l);
        return FALSE;
    }
    memcpy(&lua_state, s + 0x1A, 4);
    game_pcall = (pcall_fn)call_target(s + 0x34, text, size);
    lua_tostr = (tolstring_fn)call_target(s + 0x4E, text, size);
    lua_load = (loadbuffer_fn)call_target(l + 0x17, text, size);
    if (game_pcall && lua_tostr && lua_load && !IsBadReadPtr(lua_state, 4)) return TRUE;
    if (report) {
        log_line("calls: pcall=%p tolstring=%p loadbuffer=%p", (void *)game_pcall, (void *)lua_tostr, (void *)lua_load);
        char hex[3 * 96 + 1] = "";
        for (int i = 0; i < 96; i++) sprintf(hex + 3 * i, "%02X ", s[i]);
        log_line("code: %s", hex);
    }
    return FALSE;
}

static DWORD WINAPI start(void *self) {
    wchar_t name[64];
    _snwprintf(name, 64, VLRSM_MAP_NAME, GetCurrentProcessId());
    HANDLE map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
    if (!map) return 1;
    shared = MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof *shared);
    if (!shared || shared->magic != VLRSM_MAGIC) return 1;

    if (MH_Initialize() != MH_OK) {
        log_line("hook failed");
        shared->status = ST_HOOK_FAILED;
        return 1;
    }
    improve_visuals(self, log_line);
    watch_pads(shared, log_line);

    uint8_t *base = (uint8_t *)GetModuleHandleW(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    uint8_t *text = base + sec->VirtualAddress;
    size_t size = sec->Misc.VirtualSize;

    // The game unpacks its own code first, and its pages can't be run meanwhile.
    // Hooking at that moment fails, so wait for both and keep trying.
    BOOL found = FALSE;
    MH_STATUS hooked = MH_UNKNOWN;
    for (int i = 0; i < 600 && hooked != MH_OK; i++) {
        Sleep(50);
        MEMORY_BASIC_INFORMATION page;
        if (!VirtualQuery(text, &page, sizeof page)) continue;
        // Writable code may still be changing; after two seconds it isn't.
        if (!(page.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ)) && i < 40) continue;
        found = locate(text, size, i == 599);
        if (!found) continue;
        hooked = MH_CreateHook((void *)game_pcall, (void *)pcall_hook, (void **)&real_pcall);
        if (hooked == MH_OK || hooked == MH_ERROR_ALREADY_CREATED) hooked = MH_EnableHook((void *)game_pcall);
        if (hooked != MH_OK) log_line("hook: %s, trying again", MH_StatusToString(hooked));
    }
    if (hooked != MH_OK) {
        shared->status = found ? ST_HOOK_FAILED : ST_NO_PATTERN;
        return 1;
    }
    log_line("ready");
    shared->status = ST_READY;
    if (shared->fix_lips) fix_lips(text, size, &shared->fix_lips, log_line);

    HWND window = NULL;
    for (int i = 0; i < 600 && !window; i++) { Sleep(100); EnumWindows(find_window, (LPARAM)&window); }
    if (window) {
        game_proc = (WNDPROC)GetWindowLongPtrA(window, GWLP_WNDPROC);
        SetWindowLongPtrA(window, GWLP_WNDPROC, (LONG_PTR)window_proc);
    }
    log_line("window: %d", window != NULL);
    watch_steam_pads();
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE dll, DWORD reason, void *reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(dll);
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", log_path, MAX_PATH - 32);
        if (n && n < MAX_PATH - 32) wcscat(log_path, L"\\VLRLauncher\\plugin.log");
        HANDLE t = CreateThread(NULL, 0, start, dll, 0, NULL);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
