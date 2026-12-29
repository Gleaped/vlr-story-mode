// The panel along the right side of the game: puzzle guide and options.
#include "common.h"
#include "guide.h"
#include "hidpads.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <mmsystem.h>
#include <objidl.h>
#include <gdiplus.h>
#include <string>
#include <vector>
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

enum ItemId { ITEM_NEXT, ITEM_PREV, ITEM_ALL, ITEM_SOLVE, ITEM_SOLVE_FILE, ITEM_SPEED, ITEM_SIZE,
              ITEM_PICTURE, ITEM_SHADING, ITEM_SHARP, ITEM_LIGHTS, ITEM_ROUND, ITEM_MOUTHS, ITEM_MAPS, ITEM_SEEN, ITEM_LOAD, ITEM_RESTORE, ITEM_CLOSE };
struct Item { ItemId id; RectF box; };

const int kMinSpeed = 10, kMaxSpeed = 1000;  // Above the maximum means instant.

struct Overlay {
    HANDLE game = NULL; DWORD pid = 0; VlrShared *shared = nullptr; wstring ini;
    HWND wnd = NULL, game_wnd = NULL;
    // While the panel is open a pad works only the panel. `controller`: one is being used.
    bool open = false, controller = false, full = false, autoload = false, dragging = false;
    int speed = 100, text_size = 100, steps_shown = 1, steps_kept = 1, width = 0, height = 0;
    float scale = 1;
    bool picture = true;                     // The better picture, and its three amounts in percent.
    int shading = 100, sharpness = 100, lights = 100;
    bool round = true;                       // Rounder characters.
    std::vector<wstring> backups;            // Newest first.
    int restore = -1;                        // Which of them to put back at the next launch, or -1.
    std::string state, room, puzzle;
    std::vector<Step> steps;
    std::string step_key;  // Under which the step is remembered.
    bool dirty = true;        // The panel must be drawn again,
    bool moved = false;       // or only shows another part or another selection.
    std::vector<Item> items;  // In the order the D-pad visits them. Counted from the top of the guide, not of the screen.
    ItemId selected = ITEM_NEXT;
    RectF slider;
    RECT area = {};           // Visible part of the game window, on screen.
    int hint = 0;             // How far along holding the combination is, in percent.
    bool pad_hint = false;    // It is a controller's.
    int drawings = 0;         // How many times the panel was drawn, and how long that took.
    double drawing_ms = 0, slowest_ms = 0;
    float scroll = 0, scroll_max = 0;
    bool free_scroll = false; // The player scrolled away from the selected item.
    bool highlight = false;   // Show the selection to keyboard players too.
    wstring pad_name;

    // Hotkeys.
    int keys[4] = {0}, key_count = 0; WORD pad = 0; int hold_ms = 5000;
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
    g->pad_name = ini_text(L"Guide", L"Controller", L"L3+R3");
    for (auto &b : split(g->pad_name, L'+'))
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

// The step each room's guide was on, so it is still there after the game has been closed.
// Names hold the room and its codes, which differ between playthroughs.
wstring progress_file() {
    wchar_t folder[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", folder, MAX_PATH);
    return n && n < MAX_PATH ? wstring(folder) + L"\\VLRLauncher\\guide-progress.ini" : L"";
}

void keep_step(const std::string &key) {
    wstring file = progress_file();
    if (key.empty() || file.empty() || g->steps_shown == g->steps_kept) return;
    g->steps_kept = g->steps_shown;
    WritePrivateProfileStringW(L"Steps", wstring(key.begin(), key.end()).c_str(), std::to_wstring(g->steps_shown).c_str(), file.c_str());
}

int kept_step(const std::string &key) {
    wstring file = progress_file();
    return key.empty() || file.empty() ? 1 : (int)GetPrivateProfileIntW(L"Steps", wstring(key.begin(), key.end()).c_str(), 1, file.c_str());
}

void update_steps() {
    // room|<id>|<exit code>|<file code>|<open puzzle>|<recent touches>
    std::vector<std::string> f;
    std::string part;
    for (char c : g->state + "|") { if (c == '|') { f.push_back(part); part.clear(); } else part += c; }
    std::string room = f[0] == "room" && f.size() >= 4 ? f[1] : "";
    std::string key = room.empty() ? "" : f[1] + f[2] + f[3];
    // Empty, the number of answers, "boxes" or "file"; story.lua explains them.
    g->puzzle = "";
    for (const char *known : {"1", "2", "boxes", "file"}) if (!room.empty() && f.size() > 4 && f[4] == known) g->puzzle = known;
    static std::string last_key = "?";
    if (key == last_key) return;
    last_key = key;
    g->room = room;
    g->step_key = key;
    g->steps = room.empty() ? std::vector<Step>() : guide_steps(room, f[2], f[3]);
    g->steps_shown = std::min(std::max(1, (int)g->steps.size()), std::max(1, kept_step(key)));
    g->steps_kept = g->steps_shown;
    g->scroll = 0;
    g->selected = ITEM_NEXT;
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
    keep_step(g->step_key);
    if (direction < 0) g->full = false;
    g->dirty = true;
}

void set_text_size(int percent) {
    g->text_size = std::min(200, std::max(80, percent));
    g->dirty = true;
}

// The plugin notices when the file changes, so these work at once.
void set_amount(int *amount, const wchar_t *key, int percent) {
    *amount = std::min(150, std::max(0, percent));
    ini_save(L"Visuals", key, *amount);
    g->dirty = true;
}

void read_options() {
    auto number = [](const wchar_t *section, const wchar_t *key, int other) {
        return (int)GetPrivateProfileIntW(section, key, other, g->ini.c_str());
    };
    g->picture = number(L"Visuals", L"ImproveShaders", 1) != 0;  // F9 changes it too.
    g->round = number(L"Visuals", L"SmoothShapes", 1) != 0;
    g->shading = number(L"Visuals", L"CharacterShading", 100);
    g->sharpness = number(L"Visuals", L"TextureSharpness", 100);
    g->lights = number(L"Visuals", L"Highlights", 100);
    g->backups.clear();
    wchar_t folder[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", folder, MAX_PATH);
    WIN32_FIND_DATAW fd;
    HANDLE h = n && n < MAX_PATH ? FindFirstFileW((wstring(folder) + L"\\VLRLauncher\\save-backups\\2*").c_str(), &fd) : INVALID_HANDLE_VALUE;
    if (h != INVALID_HANDLE_VALUE) {
        do if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) g->backups.push_back(fd.cFileName);
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(g->backups.rbegin(), g->backups.rend());
    wstring chosen = ini_text(L"Saves", L"RestoreAtLaunch", L"");
    auto at = std::find(g->backups.begin(), g->backups.end(), chosen);
    g->restore = at == g->backups.end() ? -1 : (int)(at - g->backups.begin());
}

// Only notes the choice: the launcher puts the saves back before the game starts again.
void choose_restore(int index) {
    g->restore = std::min((int)g->backups.size() - 1, std::max(-1, index));
    WritePrivateProfileStringW(L"Saves", L"RestoreAtLaunch", g->restore < 0 ? L"" : g->backups[g->restore].c_str(), g->ini.c_str());
    g->dirty = true;
}

void set_open(bool open) {
    if (open) read_options();
    g->open = open;
    g->dirty = true;
    if (!open) {
        g->dragging = g->controller = g->highlight = g->free_scroll = false;
        ShowWindow(g->wnd, SW_HIDE);
        ini_save(L"Text", L"SpeedPercent", g->speed);
        ini_save(L"Guide", L"TextSize", g->text_size);
    }
    if (open) log_line(L"Panel opened");
    else log_line(L"Panel closed, drawn %d times in %.1f ms on average, %.1f at most", g->drawings, g->drawing_ms / std::max(1, g->drawings), g->slowest_ms);
    g->drawings = 0;
    g->drawing_ms = g->slowest_ms = 0;
}

void activate(ItemId id) {
    g->selected = id;
    g->dirty = true;
    switch (id) {
    case ITEM_NEXT: show_next(1); break;
    case ITEM_PREV: show_next(-1); break;
    case ITEM_ALL:
        g->full = !g->full;
        ini_save(L"Guide", L"ShowFullSolution", g->full);
        break;
    case ITEM_SOLVE: case ITEM_SOLVE_FILE:
        g->shared->solve = id == ITEM_SOLVE ? 1 : 2;
        g->selected = ITEM_NEXT;
        if (g->controller) set_open(false);  // The game carries on from here.
        break;
    case ITEM_SPEED: break;
    case ITEM_SIZE: set_text_size(g->text_size >= 200 ? 80 : g->text_size + 10); break;
    case ITEM_PICTURE:
        g->picture = !g->picture;
        ini_save(L"Visuals", L"ImproveShaders", g->picture);
        break;
    case ITEM_SHADING: set_amount(&g->shading, L"CharacterShading", g->shading >= 150 ? 0 : g->shading + 10); break;
    case ITEM_SHARP: set_amount(&g->sharpness, L"TextureSharpness", g->sharpness >= 150 ? 0 : g->sharpness + 10); break;
    case ITEM_LIGHTS: set_amount(&g->lights, L"Highlights", g->lights >= 150 ? 0 : g->lights + 10); break;
    case ITEM_ROUND:
        g->round = !g->round;
        ini_save(L"Visuals", L"SmoothShapes", g->round);
        break;
    case ITEM_MOUTHS:  // Without the fix there is nothing to choose until the next launch.
        g->shared->fix_lips = g->shared->fix_lips == 1 ? 2 : 1;
        ini_save(L"Story", L"FixLips", g->shared->fix_lips);
        break;
    case ITEM_MAPS:
        g->shared->skip_maps = !g->shared->skip_maps;
        ini_save(L"Story", L"SkipMapWalks", g->shared->skip_maps);
        break;
    case ITEM_SEEN:
        g->shared->skip_seen = !g->shared->skip_seen;
        ini_save(L"Story", L"FastForwardSeen", g->shared->skip_seen);
        break;
    case ITEM_RESTORE: choose_restore(g->restore + 1 < (int)g->backups.size() ? g->restore + 1 : -1); break;
    case ITEM_LOAD:
        g->autoload = !g->autoload;
        ini_save(L"Launcher", L"LoadLatestSave", g->autoload);
        break;
    case ITEM_CLOSE: set_open(false); break;
    }
}

int selected_index() {
    for (size_t i = 0; i < g->items.size(); i++) if (g->items[i].id == g->selected) return (int)i;
    return 0;
}

void move_selection(int direction) {
    if (g->items.empty()) return;
    int last = (int)g->items.size() - 1;
    g->selected = g->items[std::min(last, std::max(0, selected_index() + direction))].id;
    g->moved = true;
}

// Left and right change a value, or move between buttons side by side.
void adjust(int direction) {
    if (g->selected == ITEM_SPEED) nudge_speed(direction);
    else if (g->selected == ITEM_SIZE) set_text_size(g->text_size + 10 * direction);
    else if (g->selected == ITEM_SHADING) set_amount(&g->shading, L"CharacterShading", g->shading + 10 * direction);
    else if (g->selected == ITEM_SHARP) set_amount(&g->sharpness, L"TextureSharpness", g->sharpness + 10 * direction);
    else if (g->selected == ITEM_LIGHTS) set_amount(&g->lights, L"Highlights", g->lights + 10 * direction);
    else if (g->selected == ITEM_RESTORE) choose_restore(g->restore + direction);
    else {
        size_t i = selected_index(), other = i + direction;
        if (other < g->items.size() && g->items[i].box.Y == g->items[other].box.Y) move_selection(direction);
    }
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
    void item(ItemId id, RectF r) {
        g->items.push_back({id, r});
    }
    void button(ItemId id, const wstring &t, float left, float width, bool on = false) {
        RectF r(x + left, y, width, 38 * s);
        SolidBrush back(on ? Color(255, 38, 122, 128) : Color(255, 44, 52, 62));
        gr.FillRectangle(&back, r);
        Font font(&family, 16 * s, FontStyleRegular, UnitPixel);
        StringFormat f;
        f.SetAlignment(StringAlignmentCenter);
        f.SetLineAlignment(StringAlignmentCenter);
        SolidBrush brush(Color(255, 240, 244, 248));
        gr.DrawString(t.c_str(), -1, &font, r, &f, &brush);
        item(id, r);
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

Color named_color(char c) {
    switch (c) {
    case 'r': return Color(255, 224, 82, 82);
    case 'b': return Color(255, 78, 134, 240);
    case 'g': return Color(255, 76, 186, 98);
    case 'y': return Color(255, 244, 208, 70);
    case 'p': return Color(255, 170, 98, 222);
    case 'o': return Color(255, 242, 146, 58);
    case 'k': return Color(255, 6, 8, 10);
    default: return Color(255, 236, 240, 244);
    }
}

// Letters and numbers in a grid, some on colored cells.
float draw_table(Painter &p, const std::string &data) {
    auto rows = split_words(data, '/');
    size_t columns = 1;
    for (auto &row : rows) columns = std::max(columns, split_words(row, ' ').size());
    bool words = false;
    for (auto &row : rows) for (auto &cell : split_words(row, ' ')) words |= cell.size() > 3;
    float h = 40 * p.s, w = words ? p.w / columns : std::min(h, p.w / columns);
    if (!words) h = w;
    Pen pen(Color(255, 92, 106, 120), 1.5f * p.s);
    Font font(&p.family, 17 * p.s, FontStyleBold, UnitPixel);
    StringFormat f;
    f.SetAlignment(StringAlignmentCenter);
    f.SetLineAlignment(StringAlignmentCenter);
    float y = p.y;
    for (auto &row : rows) {
        float x = p.x;
        for (auto &cell : split_words(row, ' ')) {
            RectF box(x, y, w, h);
            bool colored = cell.size() > 1 && cell[1] == ':';
            if (colored || cell == "#") {
                SolidBrush back(colored ? named_color(cell[0]) : Color(255, 255, 206, 92));
                p.gr.FillRectangle(&back, box);
            }
            std::string label = colored ? cell.substr(2) : cell == "#" || cell == "." ? "" : cell;
            SolidBrush ink(colored ? Color(255, 10, 14, 18) : Color(255, 240, 244, 248));
            p.gr.DrawString(wstring(label.begin(), label.end()).c_str(), -1, &font, box, &f, &ink);
            p.gr.DrawRectangle(&pen, box);
            x += w;
        }
        y += h;
    }
    return y - p.y;
}

// Lines, dots and shapes. The markup is described in guide.txt.
float draw_drawing(Painter &p, const std::string &data) {
    float w = 1, h = 1;
    sscanf(data.c_str(), "%f %f", &w, &h);
    float unit = std::min(p.w / w, 300 * p.s / h);
    for (auto &part : split_words(data, ';')) {
        auto words = split_words(part, ' ');
        if (words.size() < 3) continue;
        std::vector<PointF> points;
        for (auto &word : words) {
            float px, py;
            if (sscanf(word.c_str(), "%f,%f", &px, &py) == 2) points.push_back(PointF(p.x + px * unit, p.y + py * unit));
        }
        Color color = named_color(words[1][0]);
        SolidBrush brush(color);
        if (words[0] == "grid") {
            Pen pen(Color(255, 92, 106, 120), 1.5f * p.s);
            int columns = atoi(words[1].c_str()), rows = atoi(words[2].c_str());
            for (int i = 0; i < columns * rows; i++)
                p.gr.DrawRectangle(&pen, p.x + (i % columns) * unit, p.y + (i / columns) * unit, unit, unit);
        } else if (words[0] == "line" && points.size() > 1) {
            Pen pen(color, 6 * p.s);
            pen.SetLineJoin(LineJoinRound);
            p.gr.DrawLines(&pen, points.data(), (INT)points.size());
        } else if (words[0] == "dot" && !points.empty()) {
            float r = 13 * p.s;
            Pen ring(Color(255, 240, 244, 248), 2 * p.s);
            RectF disc(points[0].X - r, points[0].Y - r, 2 * r, 2 * r);
            p.gr.FillEllipse(&brush, disc);
            p.gr.DrawEllipse(&ring, disc);
        } else if (words[0] == "fill" && points.size() > 2) {
            Pen outline(Color(255, 16, 20, 26), 2 * p.s);
            p.gr.FillPolygon(&brush, points.data(), (INT)points.size());
            p.gr.DrawPolygon(&outline, points.data(), (INT)points.size());
        }
    }
    return h * unit;
}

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

// Returns the height it needs, which can be more than there is.
int draw(Graphics &gr, int height) {
    const Color white(255, 240, 244, 248), dim(255, 164, 176, 188), accent(255, 92, 214, 214);
    float s = g->scale, pad = 26 * s;
    gr.SetSmoothingMode(SmoothingModeAntiAlias);
    gr.SetTextRenderingHint(TextRenderingHintAntiAlias);
    gr.Clear(Color(236, 16, 20, 26));
    SolidBrush edge(accent);
    gr.FillRectangle(&edge, 0.f, 0.f, 3 * s, (float)height);
    Painter p{gr, s, pad, g->width - 2 * pad, pad};
    g->items.clear();

    wstring title = L"Guide";
    for (auto &r : kRooms) if (g->room == r.id) title = r.name;
    p.y += p.text(title, 30, white, true) + 12 * s;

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
            for (auto &figure : g->steps[i].figures) {
                if (figure.kind == Figure::TABLE) p.y += draw_table(p, figure.data) + 14 * s;
                else if (figure.kind == Figure::DRAWING) p.y += draw_drawing(p, figure.data) + 14 * s;
                else {
                    float grid = p.grid(figure.data);
                    p.text(describe(figure.data), 16, dim, false, grid + 14 * s);
                    p.y += grid + 14 * s;
                }
            }
            p.y += 8 * s;
        }
        float half = (p.w - 10 * s) / 2;
        bool more = shown < (int)g->steps.size();
        if (more) p.button(ITEM_NEXT, L"Next step", 0, half);
        else if (!g->full && shown > 1) p.button(ITEM_PREV, L"Hide last step", 0, half);
        if (g->full || more) p.button(ITEM_ALL, g->full ? L"One at a time" : L"Full solution", half + 10 * s, half);
        p.y += 48 * s;
    }
    if (!g->puzzle.empty()) {
        float half = (p.w - 10 * s) / 2;
        bool both = g->puzzle == "2" || g->puzzle == "boxes";
        if (g->puzzle != "file")
            p.button(ITEM_SOLVE, g->puzzle == "boxes" ? L"Open the next box" : both ? L"Solve for the exit" : L"Solve this puzzle",
                     0, both ? half : p.w);
        if (g->puzzle != "1") p.button(ITEM_SOLVE_FILE, L"Solve for the file", both ? half + 10 * s : 0, both ? half : p.w);
        p.y += 48 * s;
    }

    // Options sit at the bottom, or follow a guide too long to leave room for them.
    p.y = std::max(p.y, g->height - 766 * s);
    float top = p.y - 6 * s;
    p.y += p.text(L"Text speed", 18, white, true) + 4 * s;
    p.y += p.text(g->speed ? std::to_wstring(g->speed) + L"% of the game's speed" : L"Instant", 16, dim) + 10 * s;
    g->slider = RectF(p.x, p.y, p.w, 26 * s);
    SolidBrush track(Color(255, 60, 70, 82)), knob(white);
    float mid = p.y + 13 * s, at = p.x + slider_position() * p.w;
    gr.FillRectangle(&track, p.x, mid - 3 * s, p.w, 6 * s);
    gr.FillRectangle(&edge, p.x, mid - 3 * s, at - p.x, 6 * s);
    gr.FillEllipse(&knob, at - 10 * s, mid - 10 * s, 20 * s, 20 * s);
    p.y += 32 * s;
    p.item(ITEM_SPEED, RectF(p.x - 10 * s, top, p.w + 20 * s, p.y - top));
    p.y += 10 * s;
    p.button(ITEM_SIZE, L"Guide size: " + std::to_wstring(g->text_size) + L"%", 0, p.w);
    p.y += 46 * s;
    p.button(ITEM_PICTURE, wstring(L"Better picture: ") + (g->picture ? L"On" : L"Off"), 0, p.w, g->picture);
    p.y += 46 * s;
    if (g->picture) {
        p.button(ITEM_SHADING, L"Character shading: " + std::to_wstring(g->shading) + L"%", 0, p.w);
        p.y += 46 * s;
        p.button(ITEM_SHARP, L"Sharpness: " + std::to_wstring(g->sharpness) + L"%", 0, p.w);
        p.y += 46 * s;
        p.button(ITEM_LIGHTS, L"HDR highlights: " + std::to_wstring(g->lights) + L"%", 0, p.w);
        p.y += 46 * s;
        p.button(ITEM_ROUND, wstring(L"Rounder characters: ") + (g->round ? L"On" : L"Off"), 0, p.w, g->round);
        p.y += 46 * s;
    }
    if (g->shared->fix_lips) {
        p.button(ITEM_MOUTHS, wstring(L"Mouths between lines: ") + (g->shared->fix_lips == 1 ? L"As acted" : L"Relaxed"), 0, p.w);
        p.y += 46 * s;
    }
    p.button(ITEM_MAPS, wstring(L"Skip map walks: ") + (g->shared->skip_maps ? L"On" : L"Off"), 0, p.w, g->shared->skip_maps);
    p.y += 46 * s;
    p.button(ITEM_SEEN, wstring(L"Fast-forward seen scenes: ") + (g->shared->skip_seen ? L"On" : L"Off"), 0, p.w, g->shared->skip_seen);
    p.y += 46 * s;
    if (!g->backups.empty()) {
        // 2026-12-27_14-11-28 is shown as 2026-12-27 14:11.
        wstring when = g->restore < 0 ? L"" : g->backups[g->restore];
        if (when.size() >= 16) when = when.substr(0, 10) + L" " + when.substr(11, 2) + L":" + when.substr(14, 2);
        p.button(ITEM_RESTORE, g->restore < 0 ? L"Restore a save backup: No" : L"At next launch, restore " + when, 0, p.w, g->restore >= 0);
        p.y += 46 * s;
    }
    p.button(ITEM_LOAD, wstring(L"Open latest save at launch: ") + (g->autoload ? L"On" : L"Off"), 0, p.w, g->autoload);
    p.y += 46 * s;
    p.button(ITEM_CLOSE, L"Close and play", 0, p.w);
    p.y += 46 * s;
    p.y += p.text(g->controller ? wstring(L"D-pad: choose   A: select   B: close and play")
                                : wstring(L"Controller: D-pad and A. Keyboard: Ctrl + arrows and Enter."), 13, dim);
    g->scroll_max = std::max(0.f, p.y + 10 * s - g->height);
    return std::max(g->height, (int)std::ceil(p.y + 10 * s));
}

// Picks another item if the selected button has gone.
void fix_selection() {
    for (auto &item : g->items) if (item.id == g->selected) return;
    // Not "Hide last step" or a solve button, so pressing A for each new step never does more than that.
    for (auto &item : g->items) {
        if (item.id == ITEM_PREV || item.id == ITEM_SOLVE || item.id == ITEM_SOLVE_FILE) continue;
        g->selected = item.id;
        break;
    }
}

// Scrolls so that the selected item can be seen.
void reveal_selection() {
    if ((g->controller || g->highlight) && !g->free_scroll && !g->items.empty()) {
        RectF box = g->items[selected_index()].box;
        float margin = 12 * g->scale;
        if (box.Y - g->scroll < margin) g->scroll = box.Y - margin;
        else if (box.GetBottom() - g->scroll > g->height - margin) g->scroll = box.GetBottom() - g->height + margin;
    }
    g->scroll = std::min(g->scroll_max, std::max(0.f, g->scroll));
}

// The part of the game's picture that is on its display.
bool find_area(RECT *out) {
    RECT rc;
    POINT origin = {0, 0};
    MONITORINFO display = {};
    display.cbSize = sizeof display;
    if (!GetClientRect(g->game_wnd, &rc) || !ClientToScreen(g->game_wnd, &origin)) return false;
    OffsetRect(&rc, origin.x, origin.y);
    if (!GetMonitorInfoW(MonitorFromWindow(g->game_wnd, MONITOR_DEFAULTTONEAREST), &display)) return false;
    return IntersectRect(out, &rc, &display.rcMonitor);
}

// A picture in memory. Kept between uses, because making new ones makes scrolling stutter.
struct Canvas {
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bmp = NULL;
    BYTE *bits = nullptr;
    int w = 0, h = 0;

    bool resize(int width, int height) {
        if (bmp && w == width && h == height) return true;
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = width; bi.bmiHeader.biHeight = -height;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        void *at = nullptr;
        HBITMAP next = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &at, NULL, 0);
        if (!next) return false;
        SelectObject(dc, next);
        if (bmp) DeleteObject(bmp);
        bmp = next; bits = (BYTE *)at; w = width; h = height;
        return true;
    }
    template <class Paint> void paint(Paint what) {
        Bitmap canvas(w, h, w * 4, PixelFormat32bppPARGB, bits);
        Graphics gr(&canvas);
        what(gr);
        gr.Flush(FlushIntentionSync);
    }
    void show(int x, int y) {
        if (IsIconic(g->wnd)) ShowWindow(g->wnd, SW_SHOWNOACTIVATE);  // "Show desktop" minimizes it.
        POINT pos = {x, y}, zero = {0, 0};
        SIZE size = {w, h};
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(g->wnd, NULL, &pos, &size, dc, &zero, 0, &blend, ULW_ALPHA);
        if (!IsWindowVisible(g->wnd)) SetWindowPos(g->wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
};

// The whole guide is drawn once, however long it is; moving through it only copies the
// visible part and puts the frame around another button.
void render(bool redraw) {
    static Canvas page, view;
    int full = g->area.right - g->area.left, h = g->area.bottom - g->area.top;
    if (h < 100) return;
    LARGE_INTEGER start, end, frequency;
    QueryPerformanceCounter(&start);
    float size = g->text_size / 100.f, w100 = std::max(320.f, full * 0.26f);
    int w = std::min(full, (int)(w100 * size));
    g->width = w; g->height = h;
    g->scale = std::min(std::min(h / 1080.f, w100 / 460.f) * size, w / 460.f);
    if (redraw || page.w != w) {
        int need = std::max(h, page.w == w ? page.h : 0);
        for (int i = 0; i < 2; i++) {
            if (!page.resize(w, need)) return;
            page.paint([&](Graphics &gr) { need = draw(gr, page.h); });
            if (need <= page.h) break;
        }
    }
    fix_selection();
    reveal_selection();
    if (!view.resize(w, h)) return;
    int from = std::min((int)g->scroll, page.h - h);
    memcpy(view.bits, page.bits + (size_t)from * w * 4, (size_t)w * h * 4);
    if ((g->controller || g->highlight) && !g->items.empty()) {
        RectF box = g->items[selected_index()].box;
        box.Offset(0, (REAL)-from);
        view.paint([&](Graphics &gr) {
            Pen pen(Color(255, 255, 206, 92), 3 * g->scale);
            gr.DrawRectangle(&pen, box);
        });
    }
    view.show(g->area.right - w, g->area.top);
    QueryPerformanceCounter(&end);
    QueryPerformanceFrequency(&frequency);
    double ms = (end.QuadPart - start.QuadPart) * 1000.0 / frequency.QuadPart;
    g->drawings++;
    g->drawing_ms += ms;
    g->slowest_ms = std::max(g->slowest_ms, ms);
}

// A small note in the corner while the combination is being held.
void render_hint() {
    int area_h = g->area.bottom - g->area.top;
    if (area_h < 100) return;
    float s = area_h / 1080.f * g->text_size / 100.f;
    int w = (int)(330 * s), h = (int)(76 * s), gap = (int)(24 * s);
    static Canvas note;
    if (!note.resize(w, h)) return;
    note.paint([=](Graphics &gr) {
        const Color white(255, 240, 244, 248), accent(255, 92, 214, 214), dim(255, 60, 70, 82);
        gr.SetTextRenderingHint(TextRenderingHintAntiAlias);
        gr.Clear(Color(236, 16, 20, 26));
        Painter p{gr, s, 18 * s, w - 36 * s, 12 * s};
        p.text(L"Keep holding for the guide", 18, white);
        SolidBrush rest(dim), done(accent);
        gr.FillRectangle(&rest, 18 * s, 54 * s, w - 36 * s, 6 * s);
        gr.FillRectangle(&done, 18 * s, 54 * s, (w - 36 * s) * std::min(100, g->hint) / 100, 6 * s);
    });
    note.show(g->area.right - w - gap, g->area.top + gap);
}

LRESULT CALLBACK wnd_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;  // Keep the game focused.
    }
    return DefWindowProcW(w, m, wp, lp);
}

// ---- Input ----

bool down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

struct Pad { DWORD buttons; int left_y, right_y; };

int stronger(int a, int b) { return std::abs(a) > std::abs(b) ? a : b; }

// Everything pressed on any controller, seen by us or by the game.
Pad read_pads(DWORD now) {
    static DWORD retry[XUSER_MAX_COUNT];
    Pad all = {0, 0, 0};
    for (DWORD i = 0; g->get_pad && i < XUSER_MAX_COUNT; i++) {
        XINPUT_STATE xs;
        if (retry[i] && (LONG)(now - retry[i]) < 0) continue;
        retry[i] = 0;
        if (g->get_pad(i, &xs) != ERROR_SUCCESS) { retry[i] = (now + 2000) | 1; continue; }  // Asking is slow.
        all.buttons |= xs.Gamepad.wButtons;
        all.left_y = stronger(xs.Gamepad.sThumbLY, all.left_y);
        all.right_y = stronger(xs.Gamepad.sThumbRY, all.right_y);
    }
    for (int i = 0; i < PAD_SOURCES; i++) {
        volatile PadReport &p = g->shared->pads[i];
        if (!p.tick || (LONG)(now - p.tick) > 500) continue;
        all.buttons |= p.buttons;
        all.left_y = stronger(p.left_y, all.left_y);
        all.right_y = stronger(p.right_y, all.right_y);
    }
    HidPad direct = read_hid_pads();
    all.buttons |= direct.buttons;
    all.left_y = stronger(direct.left_y, all.left_y);
    all.right_y = stronger(direct.right_y, all.right_y);
    return all;
}

// Read directly, because the game keeps hold of the mouse and gets its messages.
void poll_mouse() {
    static bool was_down = false;
    LONG wheel = InterlockedExchange(&g->shared->wheel, 0);
    if (wheel) {
        g->scroll -= wheel * g->scale;
        g->moved = g->free_scroll = true;
    }
    SHORT state = GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON);
    bool held = state & 0x8000, pressed = (held || (state & 1)) && !was_down;  // Bit 0: a click since we last asked.
    was_down = held;
    if (!held) g->dragging = false;
    RECT rc;
    POINT at;
    if (!g->open || !GetWindowRect(g->wnd, &rc) || !GetCursorPos(&at)) return;
    REAL x = (REAL)(at.x - rc.left), y = (REAL)(at.y - rc.top) + g->scroll;
    if (g->dragging) { slide_to((int)x); return; }
    if (!pressed || !PtInRect(&rc, at)) return;
    if (g->slider.Contains(x, y)) { g->dragging = held; slide_to((int)x); return; }
    for (auto &item : g->items) {
        if (item.id == ITEM_SPEED || !item.box.Contains(x, y)) continue;
        activate(item.id);
        break;  // The list may have changed.
    }
}

enum { GO_UP = 1, GO_DOWN = 2, GO_LEFT = 4, GO_RIGHT = 8, GO_SELECT = 16, GO_BACK = 32 };

// The combination: held it opens the panel, tapped it closes it.
// `any`: some part of it is down.
void poll_combo(bool keys, bool pad, bool any, DWORD now) {
    static bool was_down = false, used = false;
    static DWORD since = 0, last = 0, last_any = 0;
    bool combo = keys || pad;
    // Once it has done something, it does nothing more until all of it has been let go. A stick
    // that slips for a moment would otherwise close the panel it has just opened.
    if (any) last_any = now;
    if (used && now - last_any < 200) combo = was_down = true;
    else if (used) used = was_down = false;
    // Sticks are hard to keep pressed for seconds, so a short slip doesn't count.
    if (combo) last = now;
    else if (was_down && !used && now - last < 300) combo = true;
    if (combo && !was_down) {
        since = now;
        used = g->open;
        if (g->open) set_open(false);
    }
    if (combo && !used && now - since >= (DWORD)g->hold_ms) {
        used = true;
        set_open(true);
        g->controller = pad;
    }
    // Show that the combination was noticed, once it is clearly being held.
    int held = combo && !used && !g->open ? (int)(now - since) : 0;
    int hint = held >= 400 && g->hold_ms > 800 ? std::max(1, held * 100 / g->hold_ms) : 0;
    if (hint && !g->hint) log_line(L"Holding to open the panel (%ls)", pad ? L"controller" : L"keyboard");
    if (pad || !combo) g->pad_hint = pad;
    if (hint != g->hint) { g->hint = hint; g->dirty = true; }
    was_down = combo;
}

void poll_input() {
    DWORD pid = 0, now = GetTickCount();
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (pid != g->pid) { poll_combo(false, false, false, now); return; }

    static DWORD before = now;
    DWORD polled = before;
    before = now;
    poll_mouse();
    Pad pad = read_pads(now);
    bool keys = g->key_count > 0;
    for (int i = 0; i < g->key_count; i++) keys = keys && down(g->keys[i]);
    bool pad_combo = g->pad && (pad.buttons & g->pad) == g->pad;
    bool any = pad.buttons & g->pad;
    for (int i = 0; i < g->key_count; i++) any = any || down(g->keys[i]);
    poll_combo(keys, pad_combo, any, now);

    // Buttons of the combination must be let go before they count by themselves.
    static bool settling = false, settling_all = false;
    settling = pad_combo || (settling && (pad.buttons & g->pad));

    int go = 0;
    bool touched = pad.buttons || std::abs(pad.left_y) > 20000 || std::abs(pad.right_y) > 20000;
    if (g->open && !g->controller && !settling && touched) {  // Opened with the keyboard: this first press only shows the selection.
        g->controller = g->dirty = settling_all = true;
    }
    settling_all = settling_all && touched;
    if (g->open && g->controller && !settling && !settling_all) {
        if (pad.buttons & XINPUT_GAMEPAD_DPAD_UP || pad.left_y > 20000) go |= GO_UP;
        if (pad.buttons & XINPUT_GAMEPAD_DPAD_DOWN || pad.left_y < -20000) go |= GO_DOWN;
        if (pad.buttons & XINPUT_GAMEPAD_DPAD_LEFT) go |= GO_LEFT;
        if (pad.buttons & XINPUT_GAMEPAD_DPAD_RIGHT) go |= GO_RIGHT;
        if (pad.buttons & XINPUT_GAMEPAD_A) go |= GO_SELECT;
        if (pad.buttons & XINPUT_GAMEPAD_B) go |= GO_BACK;
        if (std::abs(pad.right_y) > 9000 && g->scroll_max > 0) {
            g->scroll -= pad.right_y / 32767.f * 1.2f * std::min<DWORD>(50, now - polled) * g->scale;
            g->moved = g->free_scroll = true;
        }
    }
    if (g->open && !keys && down(VK_CONTROL)) {
        if (down(VK_UP)) go |= GO_UP;
        if (down(VK_DOWN)) go |= GO_DOWN;
        if (down(VK_LEFT)) go |= GO_LEFT;
        if (down(VK_RIGHT)) go |= GO_RIGHT;
        if (down(VK_RETURN)) go |= GO_SELECT;
        if (go && !g->highlight) g->highlight = g->moved = true;
    }

    static int last = 0;
    static DWORD next_repeat = 0;
    int fresh = go & ~last;
    if (fresh) next_repeat = now + 400;
    else if (go && (LONG)(now - next_repeat) >= 0) {  // Directions repeat while held.
        fresh = go & (GO_UP | GO_DOWN | GO_LEFT | GO_RIGHT);
        next_repeat = now + 90;
    }
    last = go;
    if (!fresh) return;
    g->free_scroll = false;
    if (fresh & GO_UP) move_selection(-1);
    if (fresh & GO_DOWN) move_selection(1);
    if (fresh & GO_LEFT) adjust(-1);
    if (fresh & GO_RIGHT) adjust(1);
    if (fresh & GO_SELECT) activate(g->selected);
    if (fresh & GO_BACK) set_open(false);
}

// Tells the plugin which part of the screen the panel covers.
void share_panel(bool showing) {
    RECT rc = {};
    if (showing) GetWindowRect(g->wnd, &rc);
    g->shared->panel.left = rc.left; g->shared->panel.top = rc.top;
    g->shared->panel.right = rc.right; g->shared->panel.bottom = rc.bottom;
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
    o.text_size = std::min(200, std::max(80, (int)GetPrivateProfileIntW(L"Guide", L"TextSize", 100, ini)));
    o.autoload = GetPrivateProfileIntW(L"Launcher", L"LoadLatestSave", 1, ini) != 0;
    read_hotkeys();
    for (int i = 0; i < o.key_count; i++) shared->keys[i] = o.keys[i];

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

    // Without these, waiting takes twice as long as asked, and the busy game goes first.
    timeBeginPeriod(1);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    watch_hid_pads();
    bool hidden = false;
    while (WaitForSingleObject(game, 0) == WAIT_TIMEOUT) {
        MsgWaitForMultipleObjects(1, &game, FALSE, o.open ? 8 : 16, QS_ALLINPUT);
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        if (!o.game_wnd || !IsWindow(o.game_wnd)) { o.game_wnd = NULL; EnumWindows(find_window, 0); continue; }
        read_state();
        poll_input();
        DWORD now = GetTickCount();
        if (!o.open) {
            static bool noted = false;
            // Holding the combination isn't meant for the game either.
            shared->panel_in_use = o.hint && o.pad_hint ? (now ? now : 1) : 0;
            share_panel(false);
            if (o.hint && o.dirty && find_area(&o.area)) { o.dirty = false; render_hint(); noted = true; }
            else if (!o.hint && noted) { noted = false; ShowWindow(o.wnd, SW_HIDE); }
            continue;
        }
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        bool hide = pid != o.pid && pid != GetCurrentProcessId();
        if (hide != hidden) {  // Don't cover other programs.
            hidden = hide;
            if (hide) ShowWindow(o.wnd, SW_HIDE); else o.dirty = true;
        }
        shared->panel_in_use = !hidden ? (now ? now : 1) : 0;
        RECT area;
        if (find_area(&area) && !EqualRect(&area, &o.area)) { o.area = area; o.dirty = true; }
        if ((o.dirty || o.moved) && !hidden) {
            bool redraw = o.dirty;
            o.dirty = o.moved = false;
            render(redraw);
        }
        share_panel(!hidden);
    }
    ini_save(L"Text", L"SpeedPercent", o.speed);
    timeEndPeriod(1);
    DestroyWindow(o.wnd);
    GdiplusShutdown(token);
}
