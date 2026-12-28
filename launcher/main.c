// Starts Virtue's Last Reward directly, skipping the 999/VLR selection window.
//
// Steam launch options:  "<path>\VLRLauncher.exe" %command%
// Steam expands %command% to the stock Launcher.exe, which tells us where the
// game is and what to run when the player asks for the original selector.
#include "common.h"
#include "hidpads.h"
#include <shellapi.h>
#include <shlobj.h>
#include <stdarg.h>
#include <stdio.h>
#include <tlhelp32.h>
#include <wchar.h>

#define PATH_CAP 1024
#define APP_ID L"477740"
#define SETTINGS_SUBDIR L"\\My Games\\Zero Escape The Nonary Games"

static wchar_t g_log_path[PATH_CAP];

void log_line(const wchar_t *fmt, ...) {
    if (!g_log_path[0]) return;
    FILE *f = _wfopen(g_log_path, L"a, ccs=UTF-8");
    if (!f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fwprintf(f, L"%04d-%02d-%02d %02d:%02d:%02d  ", t.wYear, t.wMonth, t.wDay,
             t.wHour, t.wMinute, t.wSecond);
    va_list args;
    va_start(args, fmt);
    vfwprintf(f, fmt, args);
    va_end(args);
    fputwc(L'\n', f);
    fclose(f);
}

static BOOL join(wchar_t *out, const wchar_t *a, const wchar_t *b) {
    int n = _snwprintf(out, PATH_CAP, L"%ls%ls", a, b);
    if (n < 0 || n >= PATH_CAP) { out[0] = 0; return FALSE; }
    return TRUE;
}

static BOOL is_file(const wchar_t *path) {
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static BOOL is_dir(const wchar_t *path) {
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static void strip_name(wchar_t *path) {
    wchar_t *slash = wcsrchr(path, L'\\');
    if (slash) *slash = 0;
}

static BOOL has_game(const wchar_t *dir) {
    wchar_t exe[PATH_CAP];
    return join(exe, dir, L"\\ze2.exe") && is_file(exe);
}

static BOOL find_game_dir(const wchar_t *own_dir, const wchar_t *ini,
                          int argc, wchar_t **argv, wchar_t *out) {
    for (int i = 1; i < argc; i++) {
        if (wcslen(argv[i]) >= PATH_CAP) continue;
        wcscpy(out, argv[i]);
        strip_name(out);
        if (has_game(out)) return TRUE;
    }
    GetPrivateProfileStringW(L"Launcher", L"GameFolder", L"", out, PATH_CAP, ini);
    if (out[0] && has_game(out)) return TRUE;
    wcscpy(out, own_dir);
    return has_game(out);
}

static BOOL ini_bool(const wchar_t *key, const wchar_t *ini) {
    wchar_t v[16];
    GetPrivateProfileStringW(L"RenderOption", key, L"False", v, 16, ini);
    return _wcsicmp(v, L"true") == 0 || wcscmp(v, L"1") == 0;
}

// Reproduces the argument string the stock launcher builds from launcher.ini.
static void build_game_args(const wchar_t *settings, const wchar_t *own_ini,
                            wchar_t *out, size_t cap) {
    const wchar_t *s = L"RenderOption";
    int render = GetPrivateProfileIntW(s, L"render", 0, settings);
    int window = GetPrivateProfileIntW(s, L"window", 1, settings);
    // The guide panel needs a borderless game window, not exclusive fullscreen.
    if (GetPrivateProfileIntW(L"Launcher", L"ForceBorderless", 1, own_ini)) window = 0;
    // The file stores 0 borderless, 1 windowed, 2 fullscreen; the game expects
    // 2 borderless, 1 windowed, 0 fullscreen.
    int width = GetPrivateProfileIntW(s, L"width", 960, settings);
    int height = GetPrivateProfileIntW(s, L"height", 544, settings);
    // Streaming hosts change the display to suit the device being streamed to.
    if (window == 0 && GetPrivateProfileIntW(L"Launcher", L"MatchDisplay", 1, own_ini)) {
        width = GetSystemMetrics(SM_CXSCREEN);
        height = GetSystemMetrics(SM_CYSCREEN);
    }
    int window_arg = window == 2 ? 0 : window == 1 ? 1 : 2;
    _snwprintf(out, cap,
               L"render=%d window=%d msaa=%d width=%d height=%d vsync=%d filtering=%d hint=%d",
               render, window_arg,
               GetPrivateProfileIntW(s, L"msaa", 0, settings),
               width, height,
               ini_bool(L"vsync", settings), ini_bool(L"filtering", settings),
               GetPrivateProfileIntW(s, L"hint", 0, settings));
    out[cap - 1] = 0;
}

static BOOL copy_tree(const wchar_t *from, const wchar_t *to) {
    if (!CreateDirectoryW(to, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return FALSE;
    wchar_t pattern[PATH_CAP], src[PATH_CAP], dst[PATH_CAP], name[PATH_CAP];
    if (!join(pattern, from, L"\\*")) return FALSE;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    BOOL ok = TRUE;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (!join(name, L"\\", fd.cFileName) || !join(src, from, name) || !join(dst, to, name)) {
            ok = FALSE;
        } else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            ok &= copy_tree(src, dst);
        } else {
            ok &= CopyFileW(src, dst, TRUE);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

static void newest_write(const wchar_t *dir, FILETIME *newest) {
    wchar_t pattern[PATH_CAP];
    WIN32_FIND_DATAW fd;
    if (!join(pattern, dir, L"\\*.dat")) return;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (CompareFileTime(&fd.ftLastWriteTime, newest) > 0) *newest = fd.ftLastWriteTime;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// The latest finished backup; their names sort by date.
static BOOL newest_backup(const wchar_t *root, wchar_t *out) {
    wchar_t pattern[PATH_CAP], best[64] = L"", name[PATH_CAP];
    WIN32_FIND_DATAW fd;
    if (!join(pattern, root, L"\\2*")) return FALSE;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && wcslen(fd.cFileName) < 64 && wcscmp(fd.cFileName, best) > 0)
            wcscpy(best, fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return best[0] && join(name, L"\\", best) && join(out, root, name);
}

static BOOL same_file(const wchar_t *a, const wchar_t *b) {
    FILE *x = _wfopen(a, L"rb"), *y = _wfopen(b, L"rb");
    BOOL same = x && y;
    static char p[65536], q[65536];
    while (same) {
        size_t n = fread(p, 1, sizeof p, x), m = fread(q, 1, sizeof q, y);
        same = n == m && !memcmp(p, q, n);
        if (n < sizeof p) break;
    }
    if (x) fclose(x);
    if (y) fclose(y);
    return same;
}

// TRUE if every save in `saves` has an identical copy in `backup`. The game touches
// its files at every start, so their dates say nothing.
static BOOL same_saves(const wchar_t *saves, const wchar_t *backup) {
    static const wchar_t *const languages[] = {L"\\english\\", L"\\japanese\\"};
    for (int i = 0; i < 2; i++) {
        wchar_t from[PATH_CAP], to[PATH_CAP], a[PATH_CAP], b[PATH_CAP];
        if (!join(from, saves, languages[i]) || !join(to, backup, languages[i]) || !join(a, from, L"*.dat")) return FALSE;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(a, &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        BOOL same = TRUE;
        do {
            same = join(a, from, fd.cFileName) && join(b, to, fd.cFileName) && same_file(a, b);
        } while (same && FindNextFileW(h, &fd));
        FindClose(h);
        if (!same) return FALSE;
    }
    return TRUE;
}

// Copies the VLR saves to a folder named after the current time, unless the last
// backup already holds the same ones. Never deletes. FALSE if saves exist and aren't safe.
static BOOL back_up_saves(const wchar_t *settings_dir, const wchar_t *data_dir) {
    wchar_t saves[PATH_CAP], sub[PATH_CAP], root[PATH_CAP], target[PATH_CAP], temp[PATH_CAP], last[PATH_CAP], name[64];
    FILETIME newest = {0};
    if (join(saves, settings_dir, L"\\VLR")) {
        if (join(sub, saves, L"\\english")) newest_write(sub, &newest);
        if (join(sub, saves, L"\\japanese")) newest_write(sub, &newest);
    }
    if (!newest.dwHighDateTime) {
        log_line(L"No VLR saves to back up");
        return TRUE;
    }
    if (!join(root, data_dir, L"\\save-backups")) return FALSE;
    CreateDirectoryW(root, NULL);
    if (newest_backup(root, last) && same_saves(saves, last)) {
        log_line(L"Saves unchanged since backup %ls", last);
        return TRUE;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    _snwprintf(name, 64, L"\\%04d-%02d-%02d_%02d-%02d-%02d", t.wYear, t.wMonth, t.wDay,
               t.wHour, t.wMinute, t.wSecond);
    if (!join(target, root, name)) return FALSE;
    // Copy under a temporary name so an interrupted copy never looks complete.
    _snwprintf(name, 64, L"\\incomplete-%lu-%lu", GetCurrentProcessId(), GetTickCount());
    if (!join(temp, root, name)) return FALSE;
    if (copy_tree(saves, temp) && same_saves(saves, temp) && MoveFileW(temp, target)) {
        log_line(L"Backed up saves to %ls", target);
        return TRUE;
    }
    log_line(L"Save backup FAILED (error %lu)", GetLastError());
    return FALSE;
}

// Puts back the backup chosen in the panel. The current saves are backed up first.
// TRUE if it did.
static BOOL restore_saves(const wchar_t *settings_dir, const wchar_t *data_dir, const wchar_t *own_ini) {
    static const wchar_t *const languages[] = {L"\\english\\", L"\\japanese\\"};
    wchar_t chosen[64], root[PATH_CAP], backup[PATH_CAP], saves[PATH_CAP];
    GetPrivateProfileStringW(L"Saves", L"RestoreAtLaunch", L"", chosen, 64, own_ini);
    if (!chosen[0]) return FALSE;
    WritePrivateProfileStringW(L"Saves", L"RestoreAtLaunch", L"", own_ini);  // Once only, whatever happens.
    if (chosen[0] != L'2' || wcspbrk(chosen, L"\\/:") || !join(root, data_dir, L"\\save-backups\\") || !join(backup, root, chosen) ||
        !join(saves, settings_dir, L"\\VLR") || !is_dir(backup)) {
        log_line(L"Backup %ls not found, saves left alone", chosen);
        return FALSE;
    }
    if (!back_up_saves(settings_dir, data_dir)) {
        log_line(L"Current saves could not be backed up, so nothing was restored");
        return FALSE;
    }
    for (int i = 0; i < 2; i++) {
        wchar_t from[PATH_CAP], to[PATH_CAP], a[PATH_CAP], b[PATH_CAP], c[PATH_CAP];
        if (!join(from, backup, languages[i]) || !join(to, saves, languages[i]) || !join(a, from, L"*.dat")) continue;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(a, &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            // Written beside the save and swapped in, so a save is never half written.
            BOOL ok = join(a, from, fd.cFileName) && join(b, to, fd.cFileName) && join(c, b, L".new") &&
                      CopyFileW(a, c, FALSE) && same_file(a, c) && MoveFileExW(c, b, MOVEFILE_REPLACE_EXISTING);
            if (!ok) log_line(L"Could not restore %ls (error %lu)", fd.cFileName, GetLastError());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    log_line(L"Restored saves from %ls", backup);
    return TRUE;
}

// Number of the most recently written save slot, or 0 if there are none.
static int newest_slot(const wchar_t *settings_dir) {
    wchar_t pattern[PATH_CAP];
    WIN32_FIND_DATAW fd;
    FILETIME newest = {0};
    int slot = 0;
    if (!join(pattern, settings_dir, L"\\VLR\\english\\VLRE_SaveData*_01.dat")) return 0;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        int n = _wtoi(fd.cFileName + wcslen(L"VLRE_SaveData"));
        if (n > 0 && CompareFileTime(&fd.ftLastWriteTime, &newest) > 0) {
            newest = fd.ftLastWriteTime;
            slot = n;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return slot;
}

static VlrShared *create_shared(DWORD pid) {
    wchar_t name[64];
    _snwprintf(name, 64, VLRSM_MAP_NAME, pid);
    // Kept open for the launcher's lifetime.
    HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(VlrShared), name);
    return map ? MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(VlrShared)) : NULL;
}

// Loads the plugin into the game before the game starts running.
static BOOL load_plugin(HANDLE process, const wchar_t *dll) {
    SIZE_T size = (wcslen(dll) + 1) * sizeof(wchar_t);
    void *remote = VirtualAllocEx(process, NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) return FALSE;
    DWORD module = 0;
    if (WriteProcessMemory(process, remote, dll, size, NULL)) {
        FARPROC load = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
        HANDLE t = CreateRemoteThread(process, NULL, 0, (LPTHREAD_START_ROUTINE)(void *)load, remote, 0, NULL);
        if (t) {
            if (WaitForSingleObject(t, 15000) == WAIT_OBJECT_0) GetExitCodeThread(t, &module);
            CloseHandle(t);
        }
    }
    if (module) VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    return module != 0;
}

// ReShade adds the picture effects. It reads its settings, preset and shaders from
// our own ReShade folder, so nothing in the game's folder changes.
static BOOL find_reshade(const wchar_t *own_dir, const wchar_t *own_ini, wchar_t *dll) {
    wchar_t base[PATH_CAP], config[PATH_CAP];
    if (!GetPrivateProfileIntW(L"Visuals", L"Effects", 1, own_ini)) return FALSE;
    if (!join(base, own_dir, L"\\ReShade") || !join(config, base, L"\\ReShade.ini") || !is_file(config)) return FALSE;
    GetPrivateProfileStringW(L"Visuals", L"ReShadeDll", L"", dll, PATH_CAP, own_ini);
    if (!dll[0] && !join(dll, base, L"\\ReShade32.dll")) return FALSE;
    if (!is_file(dll)) {
        log_line(L"ReShade not found at %ls", dll);
        return FALSE;
    }
    SetEnvironmentVariableW(L"RESHADE_BASE_PATH_OVERRIDE", base);
    return TRUE;
}

static BOOL is_running(const wchar_t *exe_name) {
    PROCESSENTRY32W e = {.dwSize = sizeof e};
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return FALSE;
    BOOL found = FALSE;
    for (BOOL more = Process32FirstW(snap, &e); more && !found; more = Process32NextW(snap, &e))
        found = !_wcsicmp(e.szExeFile, exe_name);
    CloseHandle(snap);
    return found;
}

// Special K gives the game HDR. Its service adds it to the game, and has to be
// running before the game opens its window. "Temp" makes it stop again by itself.
static BOOL start_special_k(const wchar_t *own_ini) {
    static const wchar_t service[] = L"SKIFsvc32.exe";
    wchar_t skif[PATH_CAP], dir[PATH_CAP], cmd[PATH_CAP * 2];
    GetPrivateProfileStringW(L"Visuals", L"SpecialK", L"", skif, PATH_CAP, own_ini);
    if (!skif[0]) return FALSE;
    if (!is_file(skif)) {
        log_line(L"Special K not found at %ls", skif);
        return FALSE;
    }
    if (!is_running(service)) {
        wcscpy(dir, skif);
        strip_name(dir);
        _snwprintf(cmd, PATH_CAP * 2, L"\"%ls\" Start Temp ServiceMode", skif);
        cmd[PATH_CAP * 2 - 1] = 0;
        STARTUPINFOW si = {.cb = sizeof si};
        PROCESS_INFORMATION pi;
        if (!CreateProcessW(skif, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
            log_line(L"Special K did not start (error %lu)", GetLastError());
            return FALSE;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        for (int i = 0; i < 80 && !is_running(service); i++) Sleep(100);
        Sleep(500);
    }
    BOOL up = is_running(service);
    log_line(up ? L"Special K is ready" : L"Special K's service did not appear");
    return up;
}

// Runs a program and stays alive until it closes, so Steam keeps counting the
// game as running. With `plugin`, also adds the in-game features.
static BOOL run_and_wait(const wchar_t *exe, const wchar_t *args, const wchar_t *dir,
                         const wchar_t *plugin, const wchar_t *reshade, const wchar_t *own_ini,
                         int slot, DWORD *code) {
    wchar_t cmd[PATH_CAP * 2];
    _snwprintf(cmd, PATH_CAP * 2, L"\"%ls\" %ls", exe, args);
    cmd[PATH_CAP * 2 - 1] = 0;
    log_line(L"Starting %ls", cmd);
    STARTUPINFOW si = {.cb = sizeof si};
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, plugin ? CREATE_SUSPENDED : 0, NULL, dir, &si, &pi)) {
        log_line(L"Could not start it (error %lu)", GetLastError());
        return FALSE;
    }
    DWORD begin = GetTickCount();
    if (plugin) {
        VlrShared *shared = create_shared(pi.dwProcessId);
        BOOL loaded = FALSE;
        if (shared) {
            shared->text_delay = text_delay_for_speed(GetPrivateProfileIntW(L"Text", L"SpeedPercent", 100, own_ini));
            shared->autoload_slot = slot;
            shared->skip_maps = GetPrivateProfileIntW(L"Story", L"SkipMapWalks", 1, own_ini) != 0;
            shared->skip_seen = GetPrivateProfileIntW(L"Story", L"FastForwardSeen", 0, own_ini) != 0;
            shared->fix_lips = GetPrivateProfileIntW(L"Story", L"FixLips", 1, own_ini);
            shared->magic = VLRSM_MAGIC;
            loaded = load_plugin(pi.hProcess, plugin);
        }
        if (reshade) log_line(load_plugin(pi.hProcess, reshade) ? L"ReShade loaded" : L"ReShade NOT loaded");
        log_line(loaded ? L"Plugin loaded, save slot to open: %d" : L"Plugin NOT loaded; the game runs without it (slot %d)", slot);
        ResumeThread(pi.hThread);
        if (loaded) run_overlay(pi.hProcess, pi.dwProcessId, shared, own_ini);
    }
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, code);
    CloseHandle(pi.hProcess);
    log_line(L"Exited with code 0x%lx after %lu s", *code, (GetTickCount() - begin) / 1000);
    return TRUE;
}

// Without this Windows reports scaled sizes and positions.
static void use_real_pixels(void) {
    BOOL (WINAPI *set)(HANDLE);
    *(FARPROC *)&set = GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    if (!set || !set((HANDLE)-4)) SetProcessDPIAware();  // -4: per monitor, version 2.
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show) {
    (void)inst; (void)prev; (void)cmdline; (void)show;
    // Read the key first: the player may let go while we are working.
    BOOL want_selector = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;

    use_real_pixels();
    int argc;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    wchar_t own_dir[PATH_CAP], own_ini[PATH_CAP], game_dir[PATH_CAP], exe[PATH_CAP];
    wchar_t data_dir[PATH_CAP] = L"", settings_dir[PATH_CAP] = L"", settings[PATH_CAP] = L"";
    wchar_t folder[MAX_PATH], args[512];
    DWORD code = 1;

    GetModuleFileNameW(NULL, own_dir, PATH_CAP);
    strip_name(own_dir);
    join(own_ini, own_dir, L"\\VLRLauncher.ini");

    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, folder)) &&
        join(data_dir, folder, L"\\VLRLauncher")) {
        CreateDirectoryW(data_dir, NULL);
        join(g_log_path, data_dir, L"\\launcher.log");
    }
    if (argv && argc == 3 && !lstrcmpW(argv[1], READ_CONTROLLERS)) {
        read_pads_for(wcstoul(argv[2], NULL, 10));
        return 0;
    }
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, folder)) &&
        join(settings_dir, folder, SETTINGS_SUBDIR)) {
        join(settings, settings_dir, L"\\launcher.ini");
    }

    if (!argv || !find_game_dir(own_dir, own_ini, argc, argv, game_dir)) {
        log_line(L"Game folder not found");
        MessageBoxW(NULL,
                    L"Couldn't find ze2.exe.\n\nSet GameFolder in VLRLauncher.ini, or use this as the "
                    L"game's Steam launch option:\n\"<path>\\VLRLauncher.exe\" %command%",
                    L"VLR Launcher", MB_ICONERROR);
        return 1;
    }

    if (want_selector) {
        log_line(L"Shift held: opening the original selector");
        join(exe, game_dir, L"\\Launcher.exe");
        return run_and_wait(exe, L"", game_dir, NULL, NULL, NULL, 0, &code) ? (int)code : 1;
    }

    // Without these the game would hand control back to Steam, which reopens the selector.
    if (!GetEnvironmentVariableW(L"SteamAppId", NULL, 0)) SetEnvironmentVariableW(L"SteamAppId", APP_ID);
    if (!GetEnvironmentVariableW(L"SteamGameId", NULL, 0)) SetEnvironmentVariableW(L"SteamGameId", APP_ID);

    BOOL back_up = data_dir[0] && settings_dir[0] && GetPrivateProfileIntW(L"Launcher", L"BackUpSaves", 1, own_ini);
    BOOL restored = data_dir[0] && settings_dir[0] && restore_saves(settings_dir, data_dir, own_ini);
    if (back_up && !restored) back_up_saves(settings_dir, data_dir);

    build_game_args(settings, own_ini, args, 512);
    join(exe, game_dir, L"\\ze2.exe");
    wchar_t plugin[PATH_CAP], reshade[PATH_CAP];
    BOOL use_plugin = GetPrivateProfileIntW(L"Launcher", L"UsePlugin", 1, own_ini) &&
                      join(plugin, own_dir, L"\\VLRStoryMode.dll") && is_file(plugin);
    // Special K brings ReShade along, so load it ourselves only without Special K.
    BOOL effects = use_plugin && find_reshade(own_dir, own_ini, reshade);
    if (start_special_k(own_ini)) effects = FALSE;
    int slot = GetPrivateProfileIntW(L"Launcher", L"LoadLatestSave", 1, own_ini) ? newest_slot(settings_dir) : 0;
    if (!run_and_wait(exe, args, game_dir, use_plugin ? plugin : NULL,
                      effects ? reshade : NULL, own_ini, slot, &code)) {
        MessageBoxW(NULL, L"Virtue's Last Reward could not be started. Details are in "
                          L"%LOCALAPPDATA%\\VLRLauncher\\launcher.log.",
                    L"VLR Launcher", MB_ICONERROR);
        return 1;
    }
    if (back_up) back_up_saves(settings_dir, data_dir);
    return (int)code;
}
