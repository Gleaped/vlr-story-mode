// Lamps, screens and glowing eyes that stand out in HDR.
//
// The game paints a lamp, a white shirt and the text in the same white, and Special K shows
// all of it at the monitor's highest brightness. Nothing can go above that, so instead plain
// white takes a step back and only light sources keep the full brightness.
//
// Light sources are the bright spots of the scene that are much brighter than their
// surroundings. We remember the scene before characters and text are drawn over it; where the
// finished picture still looks the same, a bright spot is a lamp and not a collar or a letter.
#include <stddef.h>
#include <string.h>
#include "highlights.h"
#include "pace.h"
#include "textures.h"
#include "../third_party/minhook/include/MinHook.h"

enum { TEXTURE_2D = 0x0DE1, TEXTURE_BINDING = 0x8069, ACTIVE = 0x84E0, UNIT = 0x84C0, FRAMEBUFFER_BINDING = 0x8CA6, RGB8 = 0x8051 };

typedef PROC (WINAPI *get_proc_fn)(const char *name);
#define GL_10(X) \
    X(void, glPushAttrib, (unsigned)) X(void, glPopAttrib, (void)) X(void, glGetIntegerv, (unsigned, int *)) \
    X(void, glGenTextures, (int, unsigned *)) X(void, glBindTexture, (unsigned, unsigned)) \
    X(void, glTexParameteri, (unsigned, unsigned, int)) X(void, glDisable, (unsigned)) \
    X(void, glCopyTexImage2D, (unsigned, int, unsigned, int, int, int, int, int)) \
    X(void, glCopyTexSubImage2D, (unsigned, int, int, int, int, int, int, int)) \
    X(void, glDepthMask, (unsigned char)) X(void, glViewport, (int, int, int, int)) \
    X(void, glColorMask, (unsigned char, unsigned char, unsigned char, unsigned char)) \
    X(void, glBegin, (unsigned)) X(void, glEnd, (void)) X(void, glVertex2f, (float, float)) X(unsigned, glGetError, (void))
#define GL_LATER(X) \
    X(unsigned, glCreateShader, (unsigned)) X(unsigned, glCreateProgram, (void)) X(void, glGenerateMipmap, (unsigned)) \
    X(void, glShaderSource, (unsigned, int, const char *const *, const int *)) X(void, glCompileShader, (unsigned)) \
    X(void, glAttachShader, (unsigned, unsigned)) X(void, glLinkProgram, (unsigned)) X(void, glUseProgram, (unsigned)) \
    X(void, glGetProgramiv, (unsigned, unsigned, int *)) X(void, glGetShaderInfoLog, (unsigned, int, int *, char *)) \
    X(int, glGetUniformLocation, (unsigned, const char *)) X(void, glUniform1i, (int, int)) \
    X(void, glUniform4f, (int, float, float, float, float))
#define DECLARE(result, name, args) static result (WINAPI *name) args;
GL_10(DECLARE)
GL_LATER(DECLARE)
static void (WINAPI *glActiveTexture)(unsigned unit);

static const char VERTEX[] =
    "#version 120\nvoid main() { gl_Position = vec4(gl_Vertex.xy, 0.0, 1.0); }\n";

static const char FRAGMENT[] =
    "#version 120\n"
    "uniform sampler2D picture, scene;\n"
    "uniform vec4 frame;\n"  // Size of a pixel, strength, and whether there is a scene.
    "float light(vec3 c) {\n"
    " float most = max(c.r, max(c.g, c.b)), pure = 1.0 - min(c.r, min(c.g, c.b)) / max(most, 0.001);\n"
    // A pure red is dark for the eye's average, but a glowing red eye is still a light.
    " return max(mix(dot(c, vec3(0.299, 0.587, 0.114)), most, 0.6), most * smoothstep(0.5, 0.85, pure));\n"
    "}\n"
    "void main() {\n"
    " vec2 uv = gl_FragCoord.xy * frame.xy;\n"
    " vec3 c = texture2D(picture, uv).rgb;\n"
    " float lamp = 0.0;\n"
    " if (frame.w > 0.5) {\n"
    "  vec3 s = texture2D(scene, uv).rgb, d = abs(c - s);\n"
    "  float around = min(light(texture2D(scene, uv, 7.0).rgb), light(texture2D(scene, uv, 9.0).rgb));\n"
    "  lamp = smoothstep(0.70, 0.95, light(s)) * smoothstep(0.12, 0.40, light(s) - around)\n"
    "       * (1.0 - smoothstep(0.02, 0.10, max(d.r, max(d.g, d.b))));\n"
    " }\n"
    // Below 0.35 nothing changes. Above it brightness rises ever more slowly, so that white ends
    // at 0.7, about 200 nits with Special K, while differences between bright tones stay visible.
    " float m = max(c.r, max(c.g, c.b)), x = max(m - 0.35, 0.0) / 0.65;\n"
    " float bend = 0.65 / (0.65 - 0.30 * frame.z * (1.0 - lamp)) - 1.0;\n"
    " float lower = min(m, 0.35) + 0.65 * x / (1.0 + bend * x);\n"
    " gl_FragColor = vec4(c * lower / max(m, 0.001), 1.0);\n"
    "}\n";

static BOOL (WINAPI *real_swap)(HDC dc);
static void (*say)(const char *fmt, ...);
static get_proc_fn get;
static float strength;
static BOOL forced, on_hdr;
static enum scene_part have_scene;
static HWND window;
static int state;  // 0 = not tried, 1 = works, -1 = doesn't.
static unsigned program, names[2];  // The finished picture, the scene.
static int width, height, at_frame;

void set_highlights(float value, BOOL force) { strength = value; forced = force; }

// Whether the screen that the game is on shows HDR right now, and Special K is there to use it.
static BOOL screen_is_hdr(void) {
    if (!GetModuleHandleA("SpecialK32.dll")) return FALSE;
    MONITORINFOEXW info;
    info.cbSize = sizeof info;
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), (MONITORINFO *)&info)) return FALSE;
    static DISPLAYCONFIG_PATH_INFO paths[32];
    static DISPLAYCONFIG_MODE_INFO modes[64];
    UINT32 path_count = 32, mode_count = 64;
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths, &mode_count, modes, NULL)) return FALSE;
    for (UINT32 i = 0; i < path_count; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME name = {.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof name,
                                                            paths[i].sourceInfo.adapterId, paths[i].sourceInfo.id}};
        if (DisplayConfigGetDeviceInfo(&name.header) || wcscmp(name.viewGdiDeviceName, info.szDevice)) continue;
        // DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO, which older headers lack. Its second bit means "on".
        struct { DISPLAYCONFIG_DEVICE_INFO_HEADER header; UINT32 flags, encoding, bits; } colour = {
            {(DISPLAYCONFIG_DEVICE_INFO_TYPE)9, sizeof colour, paths[i].targetInfo.adapterId, paths[i].targetInfo.id}, 0, 0, 0};
        if (!DisplayConfigGetDeviceInfo(&colour.header) && colour.flags & 2) return TRUE;
    }
    return FALSE;
}

static DWORD WINAPI watch_screen(void *unused) {
    (void)unused;
    // The game can move to another screen, or HDR can be switched. Asking about HDR can make
    // every program's pictures wait, so after the start only seldom.
    HMONITOR last = NULL;
    for (int i = 0;; Sleep(1000)) {
        HMONITOR screen = window ? MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST) : NULL;
        if (!screen) continue;
        if (screen != last) { last = screen; i = 0; }
        if (i++ > 3 && i % 60) continue;
        BOOL hdr = screen_is_hdr();
        if (hdr != on_hdr) say("highlights: HDR %s", hdr ? "on" : "off");
        on_hdr = hdr;
    }
    return 0;
}

static BOOL start(void) {
    if (state) return state > 0;
    state = -1;
    HMODULE dll = GetModuleHandleA("opengl32.dll");
    int missing = 0;
#define FIND_10(result, name, args) if (!(*(FARPROC *)&name = GetProcAddress(dll, #name))) missing++;
#define FIND_LATER(result, name, args) if (!(*(PROC *)&name = get(#name))) missing++;
    GL_10(FIND_10)
    GL_LATER(FIND_LATER)
    // Through the plugin's own version, which keeps track of the unit in use.
    get_proc_fn tracked = (get_proc_fn)(void *)GetProcAddress(dll, "wglGetProcAddress");
    if (!tracked || !(*(PROC *)&glActiveTexture = tracked("glActiveTexture"))) missing++;
    if (missing) { say("highlights: %d functions missing", missing); return FALSE; }
    unsigned v = glCreateShader(0x8B31), f = glCreateShader(0x8B30);
    const char *text = VERTEX;
    glShaderSource(v, 1, &text, NULL);
    text = FRAGMENT;
    glShaderSource(f, 1, &text, NULL);
    glCompileShader(v);
    glCompileShader(f);
    program = glCreateProgram();
    glAttachShader(program, v);
    glAttachShader(program, f);
    glLinkProgram(program);
    int ok = 0;
    glGetProgramiv(program, 0x8B82, &ok);
    char why[512] = "";
    glGetShaderInfoLog(f, sizeof why, NULL, why);
    say("highlights: %s %s", ok ? "ready" : "refused", why);
    if (!ok) return FALSE;
    at_frame = glGetUniformLocation(program, "frame");
    int before = 0;
    glGetIntegerv(0x8B8D, &before);
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "picture"), 0);
    glUniform1i(glGetUniformLocation(program, "scene"), 1);
    glUseProgram(before);
    glGenTextures(2, names);
    state = 1;
    return TRUE;
}

static BOOL wanted(void) { return strength > 0 && (on_hdr || forced) && window && start(); }

// Copies the picture as it is now. Leaves the copy in use on the current unit.
static void copy(int which) {
    glBindTexture(TEXTURE_2D, names[which]);
    static int sizes[2][2];
    if (sizes[which][0] != width || sizes[which][1] != height) {
        sizes[which][0] = width;
        sizes[which][1] = height;
        glCopyTexImage2D(TEXTURE_2D, 0, RGB8, 0, 0, width, height, 0);
        glTexParameteri(TEXTURE_2D, 0x2801, which ? 0x2701 : 0x2600);  // Only the scene needs smaller sizes.
        glTexParameteri(TEXTURE_2D, 0x2800, 0x2600);
        glTexParameteri(TEXTURE_2D, 0x2802, 0x812F);
        glTexParameteri(TEXTURE_2D, 0x2803, 0x812F);
    } else glCopyTexSubImage2D(TEXTURE_2D, 0, 0, 0, 0, 0, width, height);
    if (which) glGenerateMipmap(TEXTURE_2D);
}

void remember_scene(enum scene_part part) {
    if (part < have_scene || (part == have_scene && part != SCENE_ROOM) || !wanted()) return;
    int target = 0, bound, view[4];
    glGetIntegerv(FRAMEBUFFER_BINDING, &target);
    glGetIntegerv(0x0BA2, view);
    // Portraits and the like are drawn to small pictures of their own first.
    if (target || width <= 0 || view[2] * 2 < width) return;
    LONGLONG start = pace_now();
    glGetIntegerv(TEXTURE_BINDING, &bound);
    copy(1);
    glBindTexture(TEXTURE_2D, bound);
    have_scene = part;
    pace_add(PACE_PICTURE, start);
}

static void finish_picture(void) {
    int target = 0, unit, bound[2], before;
    glGetIntegerv(FRAMEBUFFER_BINDING, &target);
    if (target) return;
    glGetIntegerv(ACTIVE, &unit);
    glGetIntegerv(0x8B8D, &before);
    glActiveTexture(UNIT + 1);
    glGetIntegerv(TEXTURE_BINDING, &bound[1]);
    if (have_scene) glBindTexture(TEXTURE_2D, names[1]);
    glActiveTexture(UNIT);
    glGetIntegerv(TEXTURE_BINDING, &bound[0]);
    static int checks = 8;  // Asking makes the graphics card and us wait for each other.
    while (checks && glGetError()) {}
    copy(0);
    unsigned error = checks ? glGetError() : 0;
    if (checks) checks--;
    if (error) {
        say("highlights: can't read the picture, 0x%x", error);
        state = -1;
    } else {
        glPushAttrib(0x4000 | 0x2000 | 0x100 | 0x800 | 0x80000 | 0x1 | 0x8);  // Colour, switches, depth, view, scissors, current, polygons.
        const unsigned off[] = {0x0B71, 0x0B44, 0x0BC0, 0x0B90, 0x0C11, 0x0BE2};
        for (int i = 0; i < 6; i++) glDisable(off[i]);
        glDepthMask(0);
        glColorMask(1, 1, 1, 0);
        glViewport(0, 0, width, height);
        glUseProgram(program);
        glUniform4f(at_frame, 1.0f / width, 1.0f / height, strength < 1.5f ? strength : 1.5f, have_scene != SCENE_NONE);
        glBegin(7);
        glVertex2f(-1, -1); glVertex2f(1, -1); glVertex2f(1, 1); glVertex2f(-1, 1);
        glEnd();
        glPopAttrib();
        glUseProgram(before);
    }
    glBindTexture(TEXTURE_2D, bound[0]);
    glActiveTexture(UNIT + 1);
    glBindTexture(TEXTURE_2D, bound[1]);
    glActiveTexture(unit);
}

static BOOL WINAPI swap_hook(HDC dc) {
    HWND w = WindowFromDC(dc);
    RECT r;
    if (w && GetClientRect(w, &r) && r.right > 64 && r.bottom > 64) {
        window = w;
        width = r.right;
        height = r.bottom;
        LONGLONG start = pace_now();
        if (wanted()) finish_picture();
        pace_add(PACE_PICTURE, start);
    }
    have_scene = SCENE_NONE;
    LONGLONG before = pace_now();
    BOOL result = real_swap(dc);
    pace_frame(before, pace_now(), say);
    textures_next_picture();
    return result;
}

void highlights_ready(void *get_proc, void (*log)(const char *fmt, ...)) {
    static BOOL done;
    if (done) return;
    done = TRUE;
    say = log;
    get = (get_proc_fn)get_proc;
    void *at = (void *)GetProcAddress(LoadLibraryA("gdi32.dll"), "SwapBuffers");
    if (!at || MH_CreateHook(at, (void *)swap_hook, (void **)&real_swap) != MH_OK || MH_EnableHook(at) != MH_OK) {
        log("highlights: can't follow the pictures");
        return;
    }
    HANDLE thread = CreateThread(NULL, 0, watch_screen, NULL, 0, NULL);
    if (thread) CloseHandle(thread);
}
