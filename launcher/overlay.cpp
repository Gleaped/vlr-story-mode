// The panel along the right side of the game: puzzle guide and options.
#include "common.h"
#include <algorithm>
#include <cmath>
#include <objidl.h>
#include <gdiplus.h>
#include <string>
#include <vector>
#include <windowsx.h>
#include <xinput.h>

using namespace Gdiplus;
using std::wstring;

namespace {

struct RoomName { const char *id; const wchar_t *name; };
const RoomName kRooms[] = {
    {"ab_room", L"Elevator"},       {"ab_room2", L"Elevator"},      {"biotope", L"B. Garden"},
    {"cabin", L"Crew Quarters"},    {"chief", L"Director's Office"},{"control", L"Control Room"},
    {"data_room", L"Archives"},     {"decompression", L"Pressure Exchange Chamber"},
    {"dispensary", L"Infirmary"},   {"final", L"Q"},                {"gaulem", L"GAULEM Bay"},
    {"labo", L"Laboratory"},        {"lounge", L"Lounge"},          {"monitor", L"Security"},
    {"recreation", L"Rec Room"},    {"storehouse", L"Pantry"},      {"treat", L"Treatment Center"},
};

struct Step { wstring text; std::string grid; };

const int kMinSpeed = 10, kMaxSpeed = 1000;  // Above the maximum means instant.

struct Overlay {
    HANDLE game = NULL; DWORD pid = 0; VlrShared *shared = nullptr; wstring ini;
    HWND wnd = NULL, game_wnd = NULL;
    bool open = false, dirty = true, full = false, autoload = false, dragging = false;
    int speed = 100, steps_shown = 1, width = 0, height = 0;
    float scale = 1;
    std::string state, room;
    std::vector<Step> steps;
    RectF slider, next, all, load, close;

    // Hotkeys.
    int keys[4] = {0}, key_count = 0; WORD pad = 0; int hold_ms = 5000;
    DWORD held_since = 0; bool combo_was_down = false, wait_release = false;
    WORD last_buttons = 0; DWORD last_stick = 0; bool nav_down = false;
    DWORD (WINAPI *get_pad)(DWORD, XINPUT_STATE *) = nullptr;
};
Overlay *g;

wstring ini_text(const wchar_t *section, const wchar_t *key, const wchar_t *fallback) {
    wchar_t buf[128];
    GetPrivateProfileStringW(section, key, fallback, buf, 128, g->ini.c_str());
    return buf;
}

void ini_save(const wchar_t *section, const wchar_t *key, int value) {
    WritePrivateProfileStringW(section, key, std::to_wstring(value).c_str(), g->ini.c_str());
}

std::vector<wstring> split(wstring s, wchar_t sep) {
    std::vector<wstring> out;
    wstring part;
    for (wchar_t c : s + sep) {
        if (c == sep) { if (!part.empty()) out.push_back(part); part.clear(); }
        else if (c != L' ') part += towupper(c);
    }
    return out;
}

void read_hotkeys() {
    for (auto &k : split(ini_text(L"Guide", L"Keys", L"Ctrl+G"), L'+')) {
        int vk = 0;
        if (k == L"CTRL") vk = VK_CONTROL;
        else if (k == L"SHIFT") vk = VK_SHIFT;
        else if (k == L"ALT") vk = VK_MENU;
        else if (k == L"TAB") vk = VK_TAB;
        else if (k == L"SPACE") vk = VK_SPACE;
        else if (k.size() == 1 && iswalnum(k[0])) vk = k[0];
        else if (k[0] == L'F' && _wtoi(&k[1]) >= 1 && _wtoi(&k[1]) <= 24) vk = VK_F1 + _wtoi(&k[1]) - 1;
        if (vk && g->key_count < 4) g->keys[g->key_count++] = vk;
        else log_line(L"Unknown key in Keys: %ls", k.c_str());
    }
    const struct { const wchar_t *name; WORD bit; } buttons[] = {
        {L"L3", XINPUT_GAMEPAD_LEFT_THUMB}, {L"R3", XINPUT_GAMEPAD_RIGHT_THUMB},
        {L"LB", XINPUT_GAMEPAD_LEFT_SHOULDER}, {L"RB", XINPUT_GAMEPAD_RIGHT_SHOULDER},
        {L"BACK", XINPUT_GAMEPAD_BACK}, {L"START", XINPUT_GAMEPAD_START},
        {L"A", XINPUT_GAMEPAD_A}, {L"B", XINPUT_GAMEPAD_B}, {L"X", XINPUT_GAMEPAD_X}, {L"Y", XINPUT_GAMEPAD_Y}};
    for (auto &b : split(ini_text(L"Guide", L"Controller", L"L3+R3"), L'+'))
        for (auto &known : buttons) if (b == known.name) g->pad |= known.bit;
    g->hold_ms = std::max(0, (int)(_wtof(ini_text(L"Guide", L"HoldSeconds", L"5").c_str()) * 1000));
    for (const wchar_t *dll : {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"}) {
        HMODULE m = LoadLibraryW(dll);
        if (!m) continue;
        *(FARPROC *)&g->get_pad = GetProcAddress(m, "XInputGetState");
        break;
    }
}

BOOL CALLBACK find_window(HWND w, LPARAM) {
    DWORD pid;
    wchar_t cls[64];
    GetWindowThreadProcessId(w, &pid);
    if (pid != g->pid || !IsWindowVisible(w)) return TRUE;
    GetClassNameW(w, cls, 64);
    if (wcscmp(cls, L"CIrrDeviceWin32")) return TRUE;
    g->game_wnd = w;
    return FALSE;
}

void update_steps() {
    // room|<id>|<exit code>|<file code>|<recent touches>
    std::vector<std::string> f;
    std::string part;
    for (char c : g->state + "|") { if (c == '|') { f.push_back(part); part.clear(); } else part += c; }
    std::string room = f[0] == "room" && f.size() >= 4 ? f[1] : "";
    std::string key = room.empty() ? "" : f[1] + f[2] + f[3];
    static std::string last_key = "?";
    if (key == last_key) return;
    last_key = key;
    g->room = room;
    g->steps.clear();
    g->steps_shown = 1;
    if (!room.empty()) {
        g->steps.push_back({L"Enter this pattern on the room's safe to get out.", f[2]});
        g->steps.push_back({L"Optional: enter this second pattern on the same safe for the secret file. "
                            L"It's gold on Hard and silver on Easy.", f[3]});
    }
    g->dirty = true;
}

void set_speed(int percent) {
    percent = std::max(kMinSpeed, percent);
    if (percent > kMaxSpeed) percent = 0;
    if (percent == g->speed) return;
    g->speed = percent;
    g->shared->text_delay = text_delay_for_speed(percent);
    g->dirty = true;
}

void nudge_speed(int direction) {
    int now = g->speed ? g->speed : kMaxSpeed + 1;
    int next = (int)std::lround(now * std::pow(1.12, direction));
    if (next == now) next += direction;
    if (direction < 0 && g->speed == 0) next = kMaxSpeed;
    set_speed(next);
}

float slider_position() {
    if (!g->speed) return 1;
    return 0.95f * std::log((float)g->speed / kMinSpeed) / std::log((float)kMaxSpeed / kMinSpeed);
}

void slide_to(int x) {
    float t = std::min(1.f, std::max(0.f, (x - g->slider.X) / g->slider.Width));
    if (t > 0.975f) set_speed(kMaxSpeed + 1);
    else set_speed((int)std::lround(kMinSpeed * std::pow((float)kMaxSpeed / kMinSpeed, std::min(1.f, t / 0.95f))));
}

void show_next(int direction) {
    int most = std::max(1, (int)g->steps.size());
    g->steps_shown = std::min(most, std::max(1, g->steps_shown + direction));
    if (direction < 0) g->full = false;
    g->dirty = true;
}

void set_open(bool open) {
    g->open = open;
    g->dirty = true;
    if (!open) {
        g->dragging = false;
        ShowWindow(g->wnd, SW_HIDE);
        ini_save(L"Text", L"SpeedPercent", g->speed);
    }
    log_line(open ? L"Panel opened" : L"Panel closed");
}

// ---- Drawing ----

struct Painter {
    Graphics &gr;
    float s, x, w, y;
    FontFamily segoe{L"Segoe UI"};
    const FontFamily &family = segoe.IsAvailable() ? segoe : *FontFamily::GenericSansSerif();

    float text(const wstring &t, float size, Color c, bool bold = false, float left = 0) {
        Font font(&family, size * s, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
        RectF box(x + left, y, w - left, 4000), used;
        gr.MeasureString(t.c_str(), -1, &font, box, &used);
        SolidBrush brush(c);
        gr.DrawString(t.c_str(), -1, &font, box, NULL, &brush);
        return used.Height;
    }
    RectF button(const wstring &t, float left, float width, bool on = false) {
        RectF r(x + left, y, width, 38 * s);
        SolidBrush back(on ? Color(255, 38, 122, 128) : Color(255, 44, 52, 62));
        gr.FillRectangle(&back, r);
        Font font(&family, 16 * s, FontStyleRegular, UnitPixel);
        StringFormat f;
        f.SetAlignment(StringAlignmentCenter);
        f.SetLineAlignment(StringAlignmentCenter);
        SolidBrush brush(Color(255, 240, 244, 248));
        gr.DrawString(t.c_str(), -1, &font, r, &f, &brush);
        return r;
    }
    void symbol(char kind, float cx, float cy, float r) {
        SolidBrush brush(Color(255, 255, 206, 92));
        if (kind == '2') {  // Moon: a disc with a bite taken out.
            GraphicsPath disc, bite;
            disc.AddEllipse(cx - r, cy - r, 2 * r, 2 * r);
            bite.AddEllipse(cx - r * 0.35f, cy - r * 1.15f, 2 * r, 2 * r);
            Region region(&disc);
            region.Exclude(&bite);
            gr.FillRegion(&brush, &region);
        } else {
            int points = kind == '3' ? 5 : 12;  // Star, or sun with short rays.
            float inner = kind == '3' ? 0.42f : 0.72f;
            std::vector<PointF> p;
            for (int i = 0; i < points * 2; i++) {
                float a = (float)(i * M_PI / points - M_PI / 2), d = i % 2 ? r * inner : r;
                p.push_back(PointF(cx + d * std::cos(a), cy + d * std::sin(a)));
            }
            gr.FillPolygon(&brush, p.data(), (INT)p.size());
        }
    }
    float grid(const std::string &cells) {
        float c = std::min(66 * s, w / 5);
        Pen pen(Color(255, 92, 106, 120), 1.5f * s);
        for (int i = 0; i < 9 && i < (int)cells.size(); i++) {
            float cx = x + (i % 3) * c, cy = y + (i / 3) * c;
            gr.DrawRectangle(&pen, cx, cy, c, c);
            if (cells[i] != '1') symbol(cells[i], cx + c / 2, cy + c / 2, c * 0.32f);
        }
        return 3 * c;
    }
};

const wchar_t *symbol_word(char c) { return c == '2' ? L"moon" : c == '3' ? L"star" : L"sun"; }

wstring describe(const std::string &cells) {
    const wchar_t *rows[] = {L"Top", L"Middle", L"Bottom"}, *cols[] = {L"left", L"center", L"right"};
    wstring out;
    for (int i = 0; i < 9 && i < (int)cells.size(); i++) {
        if (cells[i] == '1') continue;
        if (!out.empty()) out += L"\n";
        out += i == 4 ? wstring(L"Center") : wstring(rows[i / 3]) + L" " + cols[i % 3];
        out += wstring(L": ") + symbol_word(cells[i]);
    }
    return out;
}

void draw(Graphics &gr) {
    const Color white(255, 240, 244, 248), dim(255, 164, 176, 188), accent(255, 92, 214, 214);
    float s = g->scale, pad = 26 * s;
    gr.SetSmoothingMode(SmoothingModeAntiAlias);
    gr.SetTextRenderingHint(TextRenderingHintAntiAlias);
    gr.Clear(Color(236, 16, 20, 26));
    SolidBrush edge(accent);
    gr.FillRectangle(&edge, 0.f, 0.f, 3 * s, (float)g->height);
    Painter p{gr, s, pad, g->width - 2 * pad, pad};

    wstring title = L"Guide";
    for (auto &r : kRooms) if (g->room == r.id) title = r.name;
    p.y += p.text(title, 30, white, true) + 12 * s;

    g->next = g->all = RectF();
    LONG status = g->shared->status;
    if (status == ST_NO_PATTERN || status == ST_HOOK_FAILED) {
        p.y += p.text(L"The guide couldn't connect to the game. The game itself is fine. "
                      L"See plugin.log in %LOCALAPPDATA%\\VLRLauncher.", 18, white) + 16 * s;
    } else if (g->state.empty() || g->state == "loading" || g->state == "installed") {
        p.y += p.text(L"Waiting for the game to finish loading.", 18, white) + 16 * s;
    } else if (g->state.compare(0, 6, "error|") == 0) {
        p.y += p.text(L"The guide ran into a problem reading the game. See plugin.log in "
                      L"%LOCALAPPDATA%\\VLRLauncher.", 18, white) + 16 * s;
    } else if (g->steps.empty()) {
        p.y += p.text(L"No puzzle right now. Solutions appear here when you're in an escape room.", 18, white) + 16 * s;
    } else {
        int shown = g->full ? (int)g->steps.size() : g->steps_shown;
        for (int i = 0; i < shown && i < (int)g->steps.size(); i++) {
            p.y += p.text(L"Step " + std::to_wstring(i + 1) + L" of " + std::to_wstring(g->steps.size()), 14, accent, true) + 2 * s;
            p.y += p.text(g->steps[i].text, 18, white) + 10 * s;
            float grid = p.grid(g->steps[i].grid);
            p.text(describe(g->steps[i].grid), 16, dim, false, grid + 14 * s);
            p.y += grid + 18 * s;
        }
        float half = (p.w - 10 * s) / 2;
        if (shown < (int)g->steps.size()) g->next = p.button(L"Next step", 0, half);
        if (g->full || shown < (int)g->steps.size())
            g->all = p.button(g->full ? L"One at a time" : L"Full solution", half + 10 * s, half);
        p.y += 48 * s;
    }

    // Options sit at the bottom.
    p.y = std::max(p.y, g->height - 262 * s);
    p.y += p.text(L"Text speed", 18, white, true) + 4 * s;
    p.y += p.text(g->speed ? std::to_wstring(g->speed) + L"% of the game's speed" : L"Instant", 16, dim) + 10 * s;
    g->slider = RectF(p.x, p.y, p.w, 26 * s);
    SolidBrush track(Color(255, 60, 70, 82)), knob(white);
    float mid = p.y + 13 * s, at = p.x + slider_position() * p.w;
    gr.FillRectangle(&track, p.x, mid - 3 * s, p.w, 6 * s);
    gr.FillRectangle(&edge, p.x, mid - 3 * s, at - p.x, 6 * s);
    gr.FillEllipse(&knob, at - 10 * s, mid - 10 * s, 20 * s, 20 * s);
    p.y += 40 * s;
    g->load = p.button(wstring(L"Open latest save at launch: ") + (g->autoload ? L"On" : L"Off"), 0, p.w, g->autoload);
    p.y += 46 * s;
    g->close = p.button(L"Close", 0, p.w);
    p.y += 46 * s;
    p.text(L"Ctrl + arrow keys, or R3 / L3 and the right stick", 13, dim);
}

void render() {
    RECT rc;
    POINT origin = {0, 0};
    if (!GetClientRect(g->game_wnd, &rc) || !ClientToScreen(g->game_wnd, &origin)) return;
    int h = rc.bottom, w = std::min((int)rc.right, std::max(320, (int)(rc.right * 0.26f)));
    if (h < 100) return;
    g->width = w; g->height = h;
    g->scale = std::min(h / 1080.f, w / 460.f);

    HDC screen = GetDC(NULL), mem = CreateCompatibleDC(screen);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    void *bits;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (bmp) {
        HGDIOBJ old = SelectObject(mem, bmp);
        {
            Bitmap canvas(w, h, w * 4, PixelFormat32bppPARGB, (BYTE *)bits);
            Graphics gr(&canvas);
            draw(gr);
            gr.Flush(FlushIntentionSync);
        }
        POINT pos = {origin.x + (int)rc.right - w, origin.y}, zero = {0, 0};
        SIZE size = {w, h};
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(g->wnd, screen, &pos, &size, mem, &zero, 0, &blend, ULW_ALPHA);
        SelectObject(mem, old);
        DeleteObject(bmp);
    }
    DeleteDC(mem);
    ReleaseDC(NULL, screen);
    SetWindowPos(g->wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

LRESULT CALLBACK wnd_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
    switch (m) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;  // Keep the game focused.
    case WM_LBUTTONDOWN:
        if (g->slider.Contains((REAL)x, (REAL)y)) { g->dragging = true; SetCapture(w); slide_to(x); }
        else if (g->next.Contains((REAL)x, (REAL)y)) show_next(1);
        else if (g->all.Contains((REAL)x, (REAL)y)) {
            g->full = !g->full;
            ini_save(L"Guide", L"ShowFullSolution", g->full);
            g->dirty = true;
        } else if (g->load.Contains((REAL)x, (REAL)y)) {
            g->autoload = !g->autoload;
            ini_save(L"Launcher", L"LoadLatestSave", g->autoload);
            g->dirty = true;
        } else if (g->close.Contains((REAL)x, (REAL)y)) set_open(false);
        return 0;
    case WM_MOUSEMOVE:
        if (g->dragging) slide_to(x);
        return 0;
    case WM_LBUTTONUP:
        if (g->dragging) { g->dragging = false; ReleaseCapture(); }
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

// ---- Input ----

bool down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

void poll_input() {
    HWND front = GetForegroundWindow();
    DWORD pid = 0, now = GetTickCount();
    GetWindowThreadProcessId(front, &pid);
    if (pid != g->pid) { g->held_since = 0; g->combo_was_down = false; return; }

    WORD buttons = 0;
    SHORT stick = 0;
    XINPUT_STATE xs;
    for (DWORD i = 0; g->get_pad && i < 4; i++) {
        if (g->get_pad(i, &xs) != ERROR_SUCCESS) continue;
        buttons |= xs.Gamepad.wButtons;
        if (std::abs(xs.Gamepad.sThumbRY) > std::abs(stick)) stick = xs.Gamepad.sThumbRY;
    }
    bool keys = g->key_count > 0;
    for (int i = 0; i < g->key_count; i++) keys = keys && down(g->keys[i]);
    bool pad = g->pad && (buttons & g->pad) == g->pad;
    bool combo = keys || pad;

    if (combo && !g->combo_was_down) {
        g->held_since = now ? now : 1;
        g->wait_release = false;
        if (g->open) { set_open(false); g->wait_release = true; }  // A tap closes it.
    }
    if (combo && !g->wait_release && !g->open && now - g->held_since >= (DWORD)g->hold_ms) {
        set_open(true);
        g->wait_release = true;
    }
    if (!combo && g->combo_was_down) g->wait_release = false;
    // Buttons let go after the combination must not count as single presses.
    static bool pad_settling = false;
    if (pad) pad_settling = true;
    if (!(buttons & g->pad)) pad_settling = false;
    g->combo_was_down = combo;

    if (g->open && !combo) {
        WORD released = g->last_buttons & ~buttons;
        static bool settled_before = false;
        if (!pad_settling && !settled_before) {
            if (released & XINPUT_GAMEPAD_RIGHT_THUMB) show_next(1);
            if (released & XINPUT_GAMEPAD_LEFT_THUMB) show_next(-1);
        }
        settled_before = pad_settling;
        if (std::abs(stick) > 16000 && now - g->last_stick > 90) {
            g->last_stick = now;
            nudge_speed(stick > 0 ? 1 : -1);
        }
        bool ctrl = down(VK_CONTROL);
        if (ctrl && (down(VK_UP) || down(VK_DOWN)) && now - g->last_stick > 90) {
            g->last_stick = now;
            nudge_speed(down(VK_UP) ? 1 : -1);
        }
        bool nav = ctrl && (down(VK_LEFT) || down(VK_RIGHT));
        if (nav && !g->nav_down) show_next(down(VK_RIGHT) ? 1 : -1);
        g->nav_down = nav;
    }
    g->last_buttons = buttons;
}

void read_state() {
    char copy[sizeof g->shared->state];
    LONG seq = g->shared->seq;
    if (seq & 1) return;
    memcpy(copy, g->shared->state, sizeof copy);
    if (g->shared->seq != seq) return;
    copy[sizeof copy - 1] = 0;
    if (g->state == copy) return;
    g->state = copy;
    g->dirty = true;
    update_steps();
}

}  // namespace

extern "C" int text_delay_for_speed(int percent) {
    if (percent <= 0) return 0;
    return std::max(1, (int)std::lround(5000.0 / percent));
}

extern "C" void run_overlay(HANDLE game, DWORD game_pid, VlrShared *shared, const wchar_t *ini) {
    Overlay o;
    o.game = game; o.pid = game_pid; o.shared = shared; o.ini = ini;
    g = &o;
    o.speed = GetPrivateProfileIntW(L"Text", L"SpeedPercent", 100, ini);
    o.full = GetPrivateProfileIntW(L"Guide", L"ShowFullSolution", 0, ini) != 0;
    o.autoload = GetPrivateProfileIntW(L"Launcher", L"LoadLatestSave", 1, ini) != 0;
    read_hotkeys();

    typedef BOOL(WINAPI * dpi_fn)(HANDLE);
    dpi_fn dpi;
    *(FARPROC *)&dpi = GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    if (!dpi || !dpi((HANDLE)-4)) SetProcessDPIAware();

    ULONG_PTR token;
    GdiplusStartupInput start;
    GdiplusStartup(&token, &start, NULL);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"VLRStoryModePanel";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassW(&wc);
    o.wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                            wc.lpszClassName, L"VLR Story Mode", WS_POPUP, 0, 0, 1, 1, NULL, NULL, wc.hInstance, NULL);

    bool hidden = false;
    while (WaitForSingleObject(game, 0) == WAIT_TIMEOUT) {
        MsgWaitForMultipleObjects(1, &game, FALSE, 16, QS_ALLINPUT);
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        if (!o.game_wnd || !IsWindow(o.game_wnd)) { o.game_wnd = NULL; EnumWindows(find_window, 0); continue; }
        read_state();
        poll_input();
        if (!o.open) continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        bool hide = pid != o.pid && pid != GetCurrentProcessId();
        if (hide != hidden) {  // Don't cover other programs.
            hidden = hide;
            if (hide) ShowWindow(o.wnd, SW_HIDE); else o.dirty = true;
        }
        if (o.dirty && !hidden) { o.dirty = false; render(); }
    }
    ini_save(L"Text", L"SpeedPercent", o.speed);
    DestroyWindow(o.wnd);
    GdiplusShutdown(token);
}
