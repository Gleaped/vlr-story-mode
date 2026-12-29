// Contact shadows: soft shade in the corners of a room and where things stand on or against
// each other, worked out from how far away each point of the scenery is.
//
// The game's own light never does this, so things look as if they float. For every point we
// look at 64 others around it and count how much of the view they block. Flat pictures have
// no depth, so they stay as painted.
#include <math.h>
#include <stdio.h>
#include "contact.h"

enum { TEXTURE_2D = 0x0DE1, TEXTURE_BINDING = 0x8069, ACTIVE = 0x84E0, UNIT = 0x84C0, DEPTH24 = 0x81A6, VIEWPORT = 0x0BA2 };

typedef PROC (WINAPI *get_proc_fn)(const char *name);
#define GL_10(X) \
    X(void, glPushAttrib, (unsigned)) X(void, glPopAttrib, (void)) X(void, glGetIntegerv, (unsigned, int *)) \
    X(void, glGenTextures, (int, unsigned *)) X(void, glBindTexture, (unsigned, unsigned)) \
    X(void, glTexParameteri, (unsigned, unsigned, int)) X(void, glEnable, (unsigned)) X(void, glDisable, (unsigned)) \
    X(void, glCopyTexImage2D, (unsigned, int, unsigned, int, int, int, int, int)) \
    X(void, glCopyTexSubImage2D, (unsigned, int, int, int, int, int, int, int)) \
    X(void, glBlendFunc, (unsigned, unsigned)) X(void, glDepthMask, (unsigned char)) \
    X(void, glColorMask, (unsigned char, unsigned char, unsigned char, unsigned char)) \
    X(void, glBegin, (unsigned)) X(void, glEnd, (void)) X(void, glVertex2f, (float, float)) X(unsigned, glGetError, (void))
#define GL_LATER(X) \
    X(void, glActiveTexture, (unsigned)) X(unsigned, glCreateShader, (unsigned)) X(unsigned, glCreateProgram, (void)) \
    X(void, glShaderSource, (unsigned, int, const char *const *, const int *)) X(void, glCompileShader, (unsigned)) \
    X(void, glAttachShader, (unsigned, unsigned)) X(void, glLinkProgram, (unsigned)) X(void, glUseProgram, (unsigned)) \
    X(void, glGetProgramiv, (unsigned, unsigned, int *)) X(void, glGetShaderInfoLog, (unsigned, int, int *, char *)) \
    X(int, glGetUniformLocation, (unsigned, const char *)) X(void, glUniform1i, (int, int)) \
    X(void, glUniform4f, (int, float, float, float, float))
#define DECLARE(result, name, args) static result (WINAPI *name) args;
GL_10(DECLARE)
GL_LATER(DECLARE)

static const char VERTEX[] =
    "#version 120\nvoid main() { gl_Position = vec4(gl_Vertex.xy, 0.0, 1.0); }\n";

static const char FRAGMENT[] =
    "#version 120\n"
    "uniform sampler2D depth;\n"
    "uniform vec4 lens;\n"   // Turns depth back into distance; then the width of the view.
    "uniform vec4 frame;\n"  // Size of a pixel, height of the view, strength.
    "uniform vec4 corner;\n"
    "vec3 place(vec2 uv) {\n"
    " float d = texture2D(depth, uv).r * 2.0 - 1.0;\n"
    " float z = abs(lens.y / (d * lens.z - lens.x));\n"
    " return vec3((uv * 2.0 - 1.0) * vec2(lens.w, frame.z) * z, z);\n"
    "}\n"
    "vec3 nearer(vec3 a, vec3 b) { return abs(a.z) < abs(b.z) ? a : b; }\n"
    "void main() {\n"
    " vec2 uv = (gl_FragCoord.xy - corner.xy) * frame.xy;\n"
    " if (texture2D(depth, uv).r >= 0.99999) { gl_FragColor = vec4(1.0); return; }\n"
    " vec3 p = place(uv);\n"
    " vec2 px = vec2(frame.x, 0.0), py = vec2(0.0, frame.y);\n"
    " vec3 dx = nearer(place(uv + px) - p, p - place(uv - px)), dy = nearer(place(uv + py) - p, p - place(uv - py));\n"
    " vec3 n = normalize(cross(dy, dx));\n"
    " if (n.z > 0.0) n = -n;\n"  // Towards the player, who is at zero.
    " float reach = 0.09 * frame.z * p.z, shade = 0.0;\n"
    " for (int i = 0; i < 64; i++) {\n"
    "  float r = (float(i) + 0.5) / 64.0, turn = float(i) * 2.39996;\n"
    "  vec2 at = uv + vec2(cos(turn), sin(turn)) * r * 0.045 * vec2(frame.x / frame.y, 1.0);\n"
    "  if (at.x < 0.0 || at.y < 0.0 || at.x > 1.0 || at.y > 1.0) continue;\n"
    "  vec3 v = place(at) - p;\n"
    "  float far = dot(v, v), up = dot(v, n) / sqrt(far + 1e-9);\n"
    "  float near = clamp(1.0 - far / (reach * reach), 0.0, 1.0);\n"
    // Almost flat doesn't count: models are made of flat pieces, whose edges would show.
    "  shade += near * clamp((up - 0.18) / 0.82, 0.0, 1.0);\n"
    " }\n"
    " shade = 1.0 - exp(-shade * 0.075);\n"
    " gl_FragColor = vec4(mix(vec3(1.0), vec3(0.16, 0.13, 0.14), shade * frame.w), 1.0);\n"
    "}\n";

void draw_contact_shadows(void *get_proc, const float m[16], float strength, void (*log)(const char *fmt, ...)) {
    static int state;  // 0 = not tried, 1 = works, -1 = doesn't.
    static unsigned program, texture;
    static int width, height, at_lens, at_frame, at_corner;
    if (state < 0 || strength <= 0) return;
    if (!state) {
        state = -1;
        HMODULE dll = GetModuleHandleA("opengl32.dll");
        get_proc_fn later = (get_proc_fn)get_proc;
        int missing = 0;
#define FIND_10(result, name, args) if (!(*(FARPROC *)&name = GetProcAddress(dll, #name))) missing++;
#define FIND_LATER(result, name, args) if (!(*(PROC *)&name = later(#name))) missing++;
        GL_10(FIND_10)
        GL_LATER(FIND_LATER)
        // This one through the plugin's own version, which keeps track of the unit in use.
        get_proc_fn tracked = (get_proc_fn)(void *)GetProcAddress(dll, "wglGetProcAddress");
        if (tracked) *(PROC *)&glActiveTexture = tracked("glActiveTexture");
        if (!glActiveTexture) missing++;
        if (missing) { log("contact shadows: %d functions missing", missing); return; }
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
        log("contact shadows: %s %s", ok ? "ready" : "refused", why);
        if (!ok) return;
        at_lens = glGetUniformLocation(program, "lens");
        at_frame = glGetUniformLocation(program, "frame");
        at_corner = glGetUniformLocation(program, "corner");
        state = 1;
    }
    // Clip depth is a*z + b and clip w is s*z. A flat view has no s, and nothing to do here.
    float a = m[10], b = m[11], s = m[14], sx = m[0], sy = m[5];
    if (fabsf(s) < 1e-6f || fabsf(b) < 1e-9f || fabsf(sx) < 1e-6f || fabsf(sy) < 1e-6f) return;
    int view[4], unit, bound;
    glGetIntegerv(VIEWPORT, view);
    glGetIntegerv(ACTIVE, &unit);
    glActiveTexture(UNIT);
    glGetIntegerv(TEXTURE_BINDING, &bound);
    static int checks = 8;  // Asking makes the graphics card and us wait for each other.
    while (checks && glGetError()) {}
    if (!texture) glGenTextures(1, &texture);
    glBindTexture(TEXTURE_2D, texture);
    if (width != view[2] || height != view[3]) {
        width = view[2];
        height = view[3];
        glCopyTexImage2D(TEXTURE_2D, 0, DEPTH24, view[0], view[1], width, height, 0);
        const int settings[][2] = {{0x2801, 0x2600}, {0x2800, 0x2600}, {0x2802, 0x812F}, {0x2803, 0x812F}, {0x884C, 0}};
        for (int i = 0; i < 5; i++) glTexParameteri(TEXTURE_2D, settings[i][0], settings[i][1]);
        log("contact shadows: %dx%d, lens %g %g %g, %g %g", width, height, a, b, s, sx, sy);
    } else glCopyTexSubImage2D(TEXTURE_2D, 0, 0, 0, view[0], view[1], width, height);
    unsigned error = checks ? glGetError() : 0;
    if (checks) checks--;
    if (error) {
        log("contact shadows: can't read the depth, 0x%x", error);
        state = -1;
    } else {
        glPushAttrib(0x4000 | 0x2000 | 0x100 | 0x1 | 0x8);  // Colour, switches, depth, current, polygons.
        // Depth, culling, alpha, stencil. Not the scissors: scenes with two characters side by
        // side are drawn one half after the other.
        const unsigned off[] = {0x0B71, 0x0B44, 0x0BC0, 0x0B90};
        for (int i = 0; i < 4; i++) glDisable(off[i]);
        glEnable(0x0BE2);
        glBlendFunc(0x0306, 0);  // Multiply.
        glDepthMask(0);
        glColorMask(1, 1, 1, 0);
        glUseProgram(program);
        glUniform4f(at_lens, a, b, s, 1 / fabsf(sx));
        glUniform4f(at_frame, 1.0f / width, 1.0f / height, 1 / fabsf(sy), strength);
        glUniform4f(at_corner, (float)view[0], (float)view[1], 0, 0);
        glBegin(7);
        glVertex2f(-1, -1); glVertex2f(1, -1); glVertex2f(1, 1); glVertex2f(-1, 1);
        glEnd();
        glPopAttrib();
    }
    glBindTexture(TEXTURE_2D, bound);
    glActiveTexture(unit);
}
