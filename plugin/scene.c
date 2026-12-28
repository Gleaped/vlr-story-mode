// Finds out how the scene behind the characters is lit, so they can be lit to match.
//
// The game draws the scenery first and the characters over it. A few times a second,
// just before the first character, we ask the graphics card for some rows of the picture
// so far, and collect them at the next look so the game never has to wait.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "scene.h"

enum { ROWS = 8, EVERY = 200 };  // Rows per look, and milliseconds between looks.
enum { PACK_BUFFER = 0x88EB, PACK_BUFFER_BINDING = 0x88ED, VIEWPORT = 0x0BA2, BGRA = 0x80E1 };

typedef PROC (WINAPI *get_proc_fn)(const char *name);

static struct {
    void (WINAPI *gen)(int count, unsigned *names);
    void (WINAPI *bind)(unsigned target, unsigned name);
    void (WINAPI *data)(unsigned target, ptrdiff_t size, const void *data, unsigned usage);
    void *(WINAPI *map)(unsigned target, unsigned access);
    BYTE (WINAPI *unmap)(unsigned target);
    void (WINAPI *get)(unsigned name, int *value);
    void (WINAPI *read)(int x, int y, int w, int h, unsigned format, unsigned type, void *to);
} gl;

static struct scene now = {{1, 1, 1}, 0, 0.35f, FALSE};

static float luma(const float *c) { return 0.114f * c[0] + 0.587f * c[1] + 0.299f * c[2]; }  // Blue comes first.

static void study(const BYTE *p, int width) {
    float sum[3] = {0}, weight = 0, side[2] = {0}, total = 0;
    int n = ROWS * width;
    for (int i = 0; i < n; i++, p += 4) {
        float c[3] = {p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f}, l = luma(c);
        int x = i % width;
        // Bright parts say the most about the colour of the light.
        for (int k = 0; k < 3; k++) sum[k] += c[k] * l;
        weight += l;
        total += l;
        if (x * 5 < width * 2) side[0] += l;
        if (x * 5 >= width * 3) side[1] += l;
    }
    struct scene seen = {{1, 1, 1}, 0, total / n, TRUE};
    if (seen.brightness < 0.01f) return;  // A black screen, or the picture can't be read here.
    for (int k = 0; k < 3; k++) sum[k] /= weight;
    float grey = luma(sum);
    for (int k = 0; k < 3; k++) seen.colour[2 - k] = fminf(1.4f, fmaxf(0.7f, sum[k] / grey));
    seen.balance = (side[1] - side[0]) / (side[0] + side[1] + 1e-6f);
    float step = now.known ? 0.3f : 1.0f;  // Ease over, so nothing flickers.
    for (int k = 0; k < 3; k++) now.colour[k] += (seen.colour[k] - now.colour[k]) * step;
    now.balance += (seen.balance - now.balance) * step;
    now.brightness += (seen.brightness - now.brightness) * step;
    now.known = TRUE;
}

BOOL look_at_scene(void *get_proc) {
    static BOOL tried, usable;
    static unsigned buffer;
    static int asked;  // Width of the rows on their way.
    static DWORD last;
    DWORD time = GetTickCount();
    if (time - last < EVERY) return TRUE;
    if (!tried) {
        get_proc_fn get = (get_proc_fn)get_proc;
        HMODULE dll = GetModuleHandleA("opengl32.dll");
        tried = TRUE;
        *(PROC *)&gl.gen = get("glGenBuffers");
        *(PROC *)&gl.bind = get("glBindBuffer");
        *(PROC *)&gl.data = get("glBufferData");
        *(PROC *)&gl.map = get("glMapBuffer");
        *(PROC *)&gl.unmap = get("glUnmapBuffer");
        *(FARPROC *)&gl.get = GetProcAddress(dll, "glGetIntegerv");
        *(FARPROC *)&gl.read = GetProcAddress(dll, "glReadPixels");
        usable = gl.gen && gl.bind && gl.data && gl.map && gl.unmap && gl.get && gl.read;
    }
    if (!usable) return TRUE;
    int view[4] = {0}, before = 0;
    gl.get(VIEWPORT, view);
    // Portraits and the like are drawn to small pictures of their own first.
    if (view[2] * 2 < GetSystemMetrics(SM_CXSCREEN) || view[3] < 64) return FALSE;
    last = time;
    gl.get(PACK_BUFFER_BINDING, &before);
    if (!buffer) gl.gen(1, &buffer);
    gl.bind(PACK_BUFFER, buffer);
    if (asked) {
        const BYTE *p = gl.map(PACK_BUFFER, 0x88B8);
        if (p) { study(p, asked); gl.unmap(PACK_BUFFER); }
    }
    asked = view[2];
    static BYTE *black;
    static int black_width;
    if (black_width != asked) {
        free(black);
        black = calloc(asked * ROWS, 4);
        black_width = black ? asked : 0;
    }
    if (black) {
        gl.data(PACK_BUFFER, (ptrdiff_t)asked * ROWS * 4, black, 0x88E1);
        for (int i = 0; i < ROWS; i++)
            gl.read(view[0], view[1] + view[3] * (2 * i + 5) / (2 * ROWS + 6), asked, 1, BGRA, 0x1401,
                    (void *)(ULONG_PTR)(asked * 4 * i));
    } else asked = 0;
    gl.bind(PACK_BUFFER, before);
    return TRUE;
}

const struct scene *scene_light(void) { return &now; }
