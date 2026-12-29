// Deeper shading on characters and sharper textures, in the game's OpenGL mode.
//
// The game draws every 3D model with one pair of shaders that only multiply the
// texture by a painted-in vertex colour. The models do carry surface directions
// (normals), so we add a few lines to those shaders as the game loads them and
// light the characters per pixel. No model, texture or colour is replaced.
//
// A third small shader rounds the characters' outlines: each triangle is split and its
// middle follows the surface directions at its corners. Corners that are meant to be sharp
// are marked by shapes.c and stay where they are.
//
// If a folder named "shader-dump" exists next to the plugin, the original sources
// are written there.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "../third_party/minhook/include/MinHook.h"
#include "scene.h"
#include "contact.h"
#include "highlights.h"
#include "pace.h"
#include "shapes.h"
#include "textures.h"
#include "visuals.h"

typedef void (WINAPI *source_fn)(unsigned shader, int count, const char **text, const int *lengths);
typedef void (WINAPI *attach_fn)(unsigned program, unsigned shader);
typedef void (WINAPI *use_fn)(unsigned program);
typedef int (WINAPI *location_fn)(unsigned program, const char *name);
typedef void (WINAPI *uniform_fn)(int location, int count, const float *values);
typedef void (WINAPI *number_fn)(int location, int value);
typedef void (WINAPI *clear_fn)(unsigned what);
typedef void (WINAPI *info_fn)(unsigned shader, unsigned name, int *value);
typedef void (WINAPI *text_fn)(unsigned shader, int size, int *length, char *text);

static void (*say)(const char *fmt, ...);
static char dump_dir[MAX_PATH], ini[MAX_PATH];
static int dumped;
// Each function exists twice, under its current name and its older ARB name.
// The game uses the older ones.
static source_fn real_source[2];
static attach_fn real_attach[2];
static use_fn real_use[2];
static number_fn real_number[2];
static clear_fn real_clear, real_unit[2];
static pointer_fn real_pointer[2];
static attach_fn real_buffer[2];
static clear_fn real_sizes[2];
static PROC (WINAPI *real_get_proc)(const char *name);
// The game's programs for 3D models and for pictures, in the order they were made.
static struct { unsigned shader, program; int location; } ours[2];
static uniform_fn set_uniform;
static int skin_location = -1, letters_location = -1, textured_location = -1;
static BOOL textured, letters, models_waiting;  // Where the game tells the program for 3D models that one is a character.
static unsigned skin_program;
static BOOL model_program;      // The program for 3D models is in use.
static BOOL new_picture;        // Nothing but scenery has been drawn since the screen was cleared.
static float scene_match = 1, smooth_shapes = 1, contact = 1;
static BOOL models_drawn, contact_done;  // Since the screen was last cleared.
static BOOL skinned;                    // The next model bends, so it is a character.
static use_fn use_again;
static enum texture_kind kind_in_use;  // As the shaders were last told.
static int extra_location;
static void (WINAPI *real_elements)(unsigned mode, int count, unsigned type, const void *indices);
static void (WINAPI *real_arrays)(unsigned mode, int first, int count);

// Settings in the order the shader reads them; see SETTINGS_DECL.
enum { TUNE = 16 };
static const float DEFAULTS[TUNE] = {
    1.00f, 0.60f, 0.25f, 0.18f,   // on, shadow depth, soft light wrap, rim light
    0.12f, 20.0f, 0.35f, 1.00f,   // highlight, its tightness, texture relief, sharper textures
    -0.45f, 0.60f, 0.66f, 1.00f,  // direction to the main light (view space), exposure
    0.00f, 0.15f, 0.88f, 0.26f,   // debug view, shading on scenery, where highlights start to roll off, surface detail
};
static float tune[TUNE];  // Filled by improve_visuals, so a missing ini still gives the defaults.
static BOOL enabled = TRUE;

#define SETTINGS_DECL "\nuniform vec4 vlrTune[6];\n"

static const char VERTEX_DECL[] = SETTINGS_DECL
    "out vec3 vlrNormal;\nout vec3 vlrEye;\nout float vlrSkin;\nout float vlrHard;\n";
static const char VERTEX_CODE[] =
    "\n{\n"
    " vec3 n = inVertexNormal.xyz;\n"
    " if (uSkinMesh > 0) {\n"
    "  ivec2 b = ivec2(inIndex.xy * 3.0);\n"
    "  n = vec3(dot(n, mix(uMatrixPalette[b.y].xyz, uMatrixPalette[b.x].xyz, inWeight.x)),\n"
    "           dot(n, mix(uMatrixPalette[b.y + 1].xyz, uMatrixPalette[b.x + 1].xyz, inWeight.x)),\n"
    "           dot(n, mix(uMatrixPalette[b.y + 2].xyz, uMatrixPalette[b.x + 2].xyz, inWeight.x)));\n"
    " } else n = (vec4(n, 0.0) * uWorldMatrix).xyz;\n"
    " vlrNormal = (vec4(n, 0.0) * uMvpMatrix).xyz;\n"
    " vlrEye = view.xyz;\n"
    " vlrSkin = uSkinMesh > 0 ? 1.0 : vlrTune[5].x;\n"
    " vlrHard = dot(inVertexNormal.xyz, inVertexNormal.xyz) < 0.5 ? 1.0 : 0.0;\n"
    "}\n";

// Rounds characters off with curved triangles (Vlachos and others, "Curved PN Triangles").
// An edge depends on nothing but its two ends, so neighbours always meet.
static const char SHAPE_SHADER[] =
    "#version 150\n" SETTINGS_DECL
    "layout(triangles) in;\nlayout(triangle_strip, max_vertices = 24) out;\n"
    "uniform mat4 uProjectionMatrix;\n"
    "in vec4 varVertexColor[];\nin vec4 varTexCoord0[];\nin vec3 vlrNormal[];\nin vec3 vlrEye[];\nin float vlrSkin[];\nin float vlrHard[];\n"
    "out vec4 vlrColorS;\nout vec4 vlrCoordS;\nout vec3 vlrNormalS;\nout vec3 vlrEyeS;\nflat out float vlrSkinS;\n"
    "vec3 P[3], N[3], E[6], M;\n"
    // The point a third of the way from corner a to corner b, moved onto a's surface.
    "vec3 third(int a, int b) {\n"
    " vec3 d = P[b] - P[a];\n"
    " float most = 0.3 * length(d);\n"
    " return (2.0 * P[a] + P[b] - (vlrHard[a] > 0.5 ? 0.0 : clamp(dot(d, N[a]), -most, most)) * N[a]) / 3.0;\n"
    "}\n"
    "void corner(vec3 w) {\n"
    " vec3 u = w * w;\n"
    " vec3 p = P[0] * u.x * w.x + P[1] * u.y * w.y + P[2] * u.z * w.z\n"
    "        + 3.0 * (E[0] * u.x * w.y + E[1] * u.y * w.x + E[2] * u.y * w.z + E[3] * u.z * w.y + E[4] * u.z * w.x + E[5] * u.x * w.z)\n"
    "        + 6.0 * M * w.x * w.y * w.z;\n"
    " vlrColorS = varVertexColor[0] * w.x + varVertexColor[1] * w.y + varVertexColor[2] * w.z;\n"
    " vlrCoordS = varTexCoord0[0] * w.x + varTexCoord0[1] * w.y + varTexCoord0[2] * w.z;\n"
    " vlrNormalS = N[0] * w.x + N[1] * w.y + N[2] * w.z;\n"
    " vlrEyeS = -p;\n"
    " vlrSkinS = vlrSkin[0];\n"
    " gl_Position = vec4(p, 1.0) * uProjectionMatrix;\n"
    " EmitVertex();\n"
    "}\n"
    "void main() {\n"
    " for (int i = 0; i < 3; i++) { P[i] = -vlrEye[i]; N[i] = dot(vlrNormal[i], vlrNormal[i]) > 1e-9 ? normalize(vlrNormal[i]) : vec3(0.0); }\n"
    " if (vlrTune[0].x * vlrTune[5].y <= 0.0 || (vlrSkin[0] < 0.5 && vlrTune[5].z < 0.5)) {\n"
    "  for (int i = 0; i < 3; i++) {\n"
    "   vlrColorS = varVertexColor[i]; vlrCoordS = varTexCoord0[i]; vlrNormalS = N[i]; vlrEyeS = vlrEye[i]; vlrSkinS = vlrSkin[i];\n"
    "   gl_Position = gl_in[i].gl_Position;\n"
    "   EmitVertex();\n"
    "  }\n"
    "  return;\n"
    " }\n"
    " E[0] = third(0, 1); E[1] = third(1, 0); E[2] = third(1, 2); E[3] = third(2, 1); E[4] = third(2, 0); E[5] = third(0, 2);\n"
    " vec3 middle = (E[0] + E[1] + E[2] + E[3] + E[4] + E[5]) / 6.0;\n"
    " M = middle + 0.5 * (middle - (P[0] + P[1] + P[2]) / 3.0);\n"
    " for (int row = 0; row < 4; row++) {\n"
    "  float a = float(row) / 4.0, b = float(row + 1) / 4.0;\n"
    "  for (int i = 0; i <= 2 * (3 - row) + 2; i++) {\n"
    "   float x = (i & 1) == 0 ? a : b, y = float(i / 2) / 4.0;\n"
    "   corner(vec3(max(0.0, 1.0 - x - y), x, y));\n"
    "  }\n"
    "  EndPrimitive();\n"
    " }\n"
    "}\n";

// What comes out of it, under the names the pixels' shader knows.
#define SHAPED "\n#define varVertexColor vlrColorS\n#define varTexCoord0 vlrCoordS\n#define vlrNormal vlrNormalS\n#define vlrEye vlrEyeS\n#define vlrSkin vlrSkinS\n"

// Catmull-Rom sampling: keeps edges crisp where a small texture is stretched over
// many pixels. `extra` pushes the edges a little further; used for the painted backgrounds.
#define TEXTURE_CODE \
    "vec4 vlrTexture(sampler2D t, vec2 uv, float extra) {\n" \
    " vec4 plain = texture2D(t, uv);\n" \
    " vec2 size = vec2(textureSize(t, 0));\n" \
    " vec2 rate = fwidth(uv) * size;\n" \
    " float near = vlrTune[0].x * vlrTune[1].w * clamp(2.0 * (1.0 - max(rate.x, rate.y)), 0.0, 1.0);\n" \
    " if (near <= 0.0) return plain;\n" \
    " vec2 p = uv * size - 0.5, f = fract(p), c = floor(p) + 0.5;\n" \
    " vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (1.5 * f - 2.5);\n" \
    " vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (0.5 * f - 0.5), w12 = w1 + w2;\n" \
    " vec2 a = (c - 1.0) / size, b = (c + w2 / w12) / size, d = (c + 2.0) / size;\n" \
    " vec4 s = texture2D(t, vec2(b.x, a.y)) * (w12.x * w0.y) + texture2D(t, vec2(a.x, b.y)) * (w0.x * w12.y)\n" \
    "        + texture2D(t, b) * (w12.x * w12.y) + texture2D(t, vec2(d.x, b.y)) * (w3.x * w12.y)\n" \
    "        + texture2D(t, vec2(b.x, d.y)) * (w12.x * w3.y);\n" \
    " s /= w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;\n" \
    " return mix(plain, clamp(s + (s - plain) * extra, 0.0, 1.0), near);\n" \
    "}\n"

static const char FRAGMENT_DECL[] = SHAPED SETTINGS_DECL
    "in vec3 vlrNormal;\nin vec3 vlrEye;\nflat in float vlrSkin;\n"
    TEXTURE_CODE
    // How much a colour looks like skin: reddish, but neither grey nor strongly coloured.
    "float vlrIsSkin(vec3 c) {\n"
    " float most = max(c.r, 1e-3), sat = (c.r - c.b) / most;\n"
    " return smoothstep(0.04, 0.12, sat) * (1.0 - smoothstep(0.55, 0.75, sat)) * smoothstep(0.0, 0.05, (c.r - c.g) / most);\n"
    "}\n"
    "float vlrHash(vec2 p) {\n"
    " vec3 q = fract(vec3(p.xyx) * 0.1031);\n"
    " q += dot(q, q.yzx + 33.33);\n"
    " return fract((q.x + q.y) * q.z);\n"
    "}\n"
    "float vlrNoise(vec2 p) {\n"
    " vec2 c = floor(p), f = p - c;\n"
    " f = f * f * (3.0 - 2.0 * f);\n"
    " return mix(mix(vlrHash(c), vlrHash(c + vec2(1.0, 0.0)), f.x),\n"
    "            mix(vlrHash(c + vec2(0.0, 1.0)), vlrHash(c + vec2(1.0, 1.0)), f.x), f.y) * 2.0 - 1.0;\n"
    "}\n"
    // Fine grain for walls and floors seen closer than their painted textures can show. It averages
    // out to nothing, fades where it would be too small to see, and leaves evenly coloured surfaces alone.
    "float vlrGrain(sampler2D t, vec2 uv) {\n"
    " vec2 size = vec2(textureSize(t, 0));\n"
    " if (min(size.x, size.y) < 512.0) return 0.0;\n"
    " size *= 0.25;\n"  // The larger textures are four times the game's own.
    " vec2 p = uv * size, dx = dFdx(p), dy = dFdy(p);\n"
    " float across = length(dx), down = length(dy), rate = sqrt(max(across, down) * sqrt(across * down));\n"
    // The calmest spots nearby decide, so arrows, stripes and lettering don't count as rough.
    " vec4 near;\n"
    " for (int i = 0; i < 4; i++) {\n"
    "  vec2 at = uv + vec2((i & 1) * 2 - 1, (i & 2) - 1) * 5.0 / size;\n"
    "  near[i] = dot(abs(textureLod(t, at, 2.0).rgb - textureLod(t, at, 4.0).rgb), vec3(0.3333));\n"
    " }\n"
    " near = vec4(min(near.xy, near.zw), max(near.xy, near.zw));\n"
    " float rough = min(max(near.x, near.y), min(near.z, near.w));\n"  // The second smallest, or close to it.
    " float sum = 0.0, cell = 3.1, share = 0.8;\n"
    " for (int i = 0; i < 5; i++) {\n"
    "  float seen = 1.0 - smoothstep(0.3, 0.8, rate / cell);\n"
    "  if (seen > 0.0) sum += seen * share * vlrNoise(mat2(0.8, 0.6, -0.6, 0.8) * p / cell + float(i) * 17.3);\n"
    "  p = p.yx; cell *= 0.53; share *= 0.95;\n"
    " }\n"
    " return sum * smoothstep(0.003, 0.012, rough);\n"
    "}\n";

// Menus and text are drawn from small textures, which stay as they are.
static const char PICTURE_DECL[] = SETTINGS_DECL TEXTURE_CODE
    "vec4 vlrPicture(sampler2D t, vec2 uv) {\n"
    " ivec2 size = textureSize(t, 0);\n"
    " return min(size.x, size.y) >= 512 ? vlrTexture(t, uv, 0.8) : texture2D(t, uv);\n"
    "}\n";

static const char FRAGMENT_CODE[] =
    "\n{\n"
    " if (vlrTune[0].x * vlrTune[3].w > 0.0 && vlrSkin < 0.5 && vlrTune[5].z < 0.5 && vlrTune[5].w > 0.5)\n"
    "  outColor.rgb *= max(0.0, 1.0 + vlrTune[3].w * vlrGrain(uTextureUnit, varTexCoord0.xy));\n"
    " float amount = vlrTune[0].x * mix(vlrTune[3].y, 1.0, vlrSkin);\n"
    " if (amount > 0.0 && dot(vlrNormal, vlrNormal) > 1e-6) {\n"
    "  vec3 N = normalize(vlrNormal), V = normalize(vlrEye);\n"
    "  if (dot(N, V) < 0.0) N = -N;\n"
    "  vec3 base = outColor.rgb;\n"
    // Let the painted texture catch the light a little, as if it had relief.
    "  float h = dot(textureColor.rgb, vec3(0.3, 0.59, 0.11)) * vlrTune[1].z;\n"
    "  vec3 dx = dFdx(-vlrEye), dy = dFdy(-vlrEye);\n"
    "  vec3 r1 = cross(dy, N), r2 = cross(N, dx);\n"
    "  float det = dot(dx, r1);\n"
    "  vec3 g = sign(det) * (clamp(dFdx(h), -0.1, 0.1) * r1 + clamp(dFdy(h), -0.1, 0.1) * r2);\n"
    "  float px = length(dx) + length(dy);\n"
    "  vec3 B = normalize(abs(det) * N - g * px * 1.5 + N * 1e-9);\n"
    "  vec3 L = normalize(vlrTune[2].xyz);\n"
    "  float wrap = vlrTune[0].z;\n"
    "  float key = clamp((dot(B, L) + wrap) / (1.0 + wrap), 0.0, 1.0);\n"
    "  float sky = 0.5 + 0.5 * B.y;\n"
    // Surfaces facing the player keep the game's own colour (0.6 is about what they get from
    // these lights), so shading adds depth without repainting anybody.
    "  float light = (1.0 + vlrTune[0].y * 1.2 * (0.75 * key + 0.25 * sky - 0.6)) * vlrTune[2].w;\n"
    "  float skin = vlrIsSkin(base);\n"
    // The highlights painted on cheeks and noses are white: they count as skin if skin surrounds them.
    "  float white = smoothstep(0.55, 0.75, min(base.r, min(base.g, base.b))) * vlrSkin;\n"
    "  if (white > 0.0 && skin < 1.0) {\n"
    "   float around = 0.0;\n"
    "   for (int i = 0; i < 8; i++) {\n"
    "    float turn = float(i) * 0.7854;\n"
    "    around += vlrIsSkin(textureLod(uTextureUnit, varTexCoord0.xy + 0.05 * vec2(cos(turn), sin(turn)), 0.0).rgb * varVertexColor.rgb);\n"
    "   }\n"
    "   skin = max(skin, white * smoothstep(3.0, 6.0, around));\n"
    "  }\n"
    "  skin *= vlrSkin;\n"
    // Skin takes lighter shadows, kept a touch warm: a neutral one looks grey on it.
    "  float shade = clamp(1.0 - light, 0.0, 1.0);\n"
    "  light = mix(light, 1.0 - shade * 0.6 + max(light - 1.0, 0.0) * 0.5, skin);\n"
    // So does anything painted white, such as white hair, which would turn grey.
    "  if (light < 1.0) light = mix(light, 1.0 - shade * 0.55, smoothstep(0.75, 0.92, min(base.r, min(base.g, base.b))) * (1.0 - skin));\n"
    "  vec3 tint = mix(vec3(1.0), vec3(1.02, 0.99, 0.965), skin * clamp(shade * 2.5, 0.0, 1.0));\n"
    // Shaded parts take on a little of the room's colour, and so does the light along the edges.
    "  vec3 room = mix(vec3(1.0), vlrTune[4].rgb, vlrTune[4].a * vlrSkin);\n"
    "  tint *= mix(vec3(1.0), room, clamp(shade * 2.0, 0.0, 1.0) * mix(0.7, 0.3, skin));\n"
    "  float fres = pow(1.0 - clamp(dot(N, V), 0.0, 1.0), 4.0);\n"
    "  float rim = fres * smoothstep(-0.3, 0.9, N.y) * vlrTune[0].w * (1.0 - 0.6 * skin);\n"
    "  float spec = pow(max(dot(B, normalize(L + V)), 0.0), vlrTune[1].y) * vlrTune[1].x * key;\n"
    "  vec3 lit = base * light * tint;\n"
    "  lit += (rim * room + spec) * mix(vec3(dot(base, vec3(0.3, 0.59, 0.11))), base, 0.5);\n"
    // Roll off softly instead of clipping, and keep the hue while doing so.
    "  float top = max(lit.r, max(lit.g, max(lit.b, 1e-4))), knee = min(0.995, max(vlrTune[3].z, max(base.r, max(base.g, base.b))));\n"
    "  if (top > knee) lit *= (knee + (1.0 - knee) * (1.0 - exp((knee - top) / (1.0 - knee)))) / top;\n"
    "  outColor.rgb = clamp(mix(outColor.rgb, lit, amount), 0.0, 1.0);\n"
    "  if (vlrTune[3].x > 0.5) outColor.rgb = vlrTune[3].x > 1.5 ? vec3(vlrSkin, light * 0.5, rim) : N * 0.5 + 0.5;\n"
    " }\n"
    "}\n";

static void dump(const char *text) {
    if (!dump_dir[0]) return;
    char path[MAX_PATH + 32];
    snprintf(path, sizeof path, "%s\\%02d.txt", dump_dir, ++dumped);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fputs(text, f);
    fclose(f);
}

// Adds `decl` after the #version line and `code` at the end of main().
static char *extend(const char *text, const char *decl, const char *code) {
    const char *version = strstr(text, "#version"), *line = version ? strchr(version, '\n') : NULL;
    const char *end = strrchr(text, '}');
    if (!line || !end || end < line) return NULL;
    char *out = malloc(strlen(text) + strlen(decl) + strlen(code) + 1);
    if (!out) return NULL;
    size_t a = line + 1 - text, b = end - text, n = 0;
    memcpy(out, text, a); n = a;
    n += sprintf(out + n, "%s", decl);
    memcpy(out + n, text + a, b - a); n += b - a;
    n += sprintf(out + n, "%s%s", code, end);
    return out;
}

static char *improve(const char *text, BOOL *fragment) {
    if (strstr(text, "uMatrixPalette[60]") && strstr(text, "inVertexNormal") && strstr(text, "OutputView"))
        return extend(text, VERTEX_DECL, VERTEX_CODE);
    static const char sample[] = "texture2D(uTextureUnit, varTexCoord0.xy)";
    const char *at = strstr(text, sample);
    BOOL flat = strstr(text, "uRatio") != NULL;  // The shader for 2D pictures, menus and text.
    if (!at || (!flat && !strstr(text, "ivec4 uUseTexture"))) return NULL;
    const char *ours = flat ? "vlrPicture(uTextureUnit, varTexCoord0.xy)" : "vlrTexture(uTextureUnit, varTexCoord0.xy, 0.0)";
    char *swapped = malloc(strlen(text) + strlen(ours) + 1);
    if (!swapped) return NULL;
    sprintf(swapped, "%.*s%s%s", (int)(at - text), text, ours, at + sizeof sample - 1);
    char *out = flat ? extend(swapped, PICTURE_DECL, "") : extend(swapped, FRAGMENT_DECL, FRAGMENT_CODE);
    free(swapped);
    *fragment = TRUE;
    return out;
}

// The pair for 3D models only works together, and a driver can accept each half and
// still refuse the two. If so, both get the game's own source back.
static struct { unsigned shader; char *original; } pair[2];
static unsigned shape_shader;

static unsigned make_shape_shader(void) {
    unsigned (WINAPI *create)(unsigned) = (void *)real_get_proc("glCreateShader");
    source_fn source = (source_fn)(void *)real_get_proc("glShaderSource");
    void (WINAPI *compile)(unsigned) = (void *)real_get_proc("glCompileShader");
    info_fn get = (info_fn)(void *)real_get_proc("glGetShaderiv");
    text_fn log = (text_fn)(void *)real_get_proc("glGetShaderInfoLog");
    if (!create || !source || !compile || !get || !log) return 0;
    unsigned shader = create(0x8DD9);
    const char *text = SHAPE_SHADER;
    char why[1024] = "";
    int ok = 0;
    source(shader, 1, &text, NULL);
    compile(shader);
    get(shader, 0x8B81, &ok);
    log(shader, sizeof why, NULL, why);
    say("shader %u (curves): %s %s", shader, ok ? "ready" : "refused", why);
    return shader;
}

static void check_pair(source_fn real_source) {
    unsigned (WINAPI *create)(void) = (void *)real_get_proc("glCreateProgram");
    void (WINAPI *attach)(unsigned, unsigned) = (void *)real_get_proc("glAttachShader");
    void (WINAPI *link)(unsigned) = (void *)real_get_proc("glLinkProgram");
    void (WINAPI *drop)(unsigned) = (void *)real_get_proc("glDeleteProgram");
    void (WINAPI *compile)(unsigned) = (void *)real_get_proc("glCompileShader");
    info_fn get = (info_fn)(void *)real_get_proc("glGetProgramiv");
    int ok = 0;
    unsigned program = create && attach && link && drop && compile && get ? create() : 0;
    if (program) {
        attach(program, pair[0].shader);
        attach(program, pair[1].shader);
        if (!shape_shader) shape_shader = make_shape_shader();
        attach(program, shape_shader);
        link(program);
        get(program, 0x8B82, &ok);
        drop(program);
    }
    say("model shaders together: %s", ok ? "fine" : "refused");
    for (int i = 0; i < 2 && !ok; i++) {
        const char *text = pair[i].original;
        real_source(pair[i].shader, 1, &text, NULL);
        if (compile) compile(pair[i].shader);
    }
    if (!ok) shape_shader = 0;
    for (int i = 0; i < 2; i++) { free(pair[i].original); pair[i].original = NULL; }
}

static void source_common(source_fn real_source, unsigned shader, int count, const char **text, const int *lengths) {
    size_t size = 1;
    for (int i = 0; i < count; i++) size += lengths && lengths[i] >= 0 ? (size_t)lengths[i] : strlen(text[i]);
    char *whole = malloc(size), *better = NULL;
    BOOL fragment = FALSE;
    if (whole) {
        size_t n = 0;
        for (int i = 0; i < count; i++) {
            size_t part = lengths && lengths[i] >= 0 ? (size_t)lengths[i] : strlen(text[i]);
            memcpy(whole + n, text[i], part);
            n += part;
        }
        whole[n] = 0;
        if (strstr(whole, "dmp_")) dump(whole);
        better = improve(whole, &fragment);
    }
    if (better) {
        const char *one = better;
        real_source(shader, 1, &one, NULL);
        // If a driver refuses our version, the game gets its own back.
        void (WINAPI *compile)(unsigned) = (void *)real_get_proc("glCompileShader");
        info_fn get = (info_fn)(void *)real_get_proc("glGetShaderiv");
        text_fn log = (text_fn)(void *)real_get_proc("glGetShaderInfoLog");
        int ok = 0;
        if (compile && get) { compile(shader); get(shader, 0x8B81, &ok); }
        char why[1024] = "";
        if (!ok && log) log(shader, sizeof why, NULL, why);
        say("shader %u (%s): %s %s", shader, fragment ? "pixels" : "shapes", ok ? "improved" : "refused", why);
        for (int i = 0; ok && fragment && i < 2; i++)
            if (!ours[i].shader) { ours[i].shader = shader; break; }
        if (!ok) real_source(shader, count, text, lengths);
        if (ok && !strstr(whole, "uRatio")) {
            free(pair[fragment].original);
            pair[fragment].shader = shader;
            pair[fragment].original = whole;
            whole = NULL;
            if (pair[0].original && pair[1].original) check_pair(real_source);
        }
    } else real_source(shader, count, text, lengths);
    free(better);
    free(whole);
}

static void attach_common(attach_fn real_attach, unsigned program, unsigned shader) {
    real_attach(program, shader);
    for (int i = 0; i < 2; i++)
        if (shader && shader == ours[i].shader) { ours[i].program = program; ours[i].location = -2; }
    if (shape_shader && shader == pair[1].shader) {
        attach_fn attach = (attach_fn)(void *)real_get_proc("glAttachShader");
        attach(program, shape_shader);
    }
}

static void read_settings(void) {
    static FILETIME seen;
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(ini, GetFileExInfoStandard, &a) || !CompareFileTime(&a.ftLastWriteTime, &seen)) return;
    seen = a.ftLastWriteTime;
    memcpy(tune, DEFAULTS, sizeof tune);
    enabled = GetPrivateProfileIntA("Visuals", "ImproveShaders", 1, ini) != 0;
    char text[256];
    // For trying out values while the game runs: replaces the built-in ones.
    GetPrivateProfileStringA("Visuals", "Tune", "", text, sizeof text, ini);
    char *p = text;
    for (int i = 0; i < TUNE && *p; i++) {
        char *next;
        float v = strtof(p, &next);
        if (next == p) break;
        tune[i] = v;
        for (p = next; *p == ',' || *p == ' '; p++) {}
    }
    float depth = GetPrivateProfileIntA("Visuals", "CharacterShading", 100, ini) / 100.0f;
    tune[1] *= depth; tune[3] *= depth; tune[4] *= depth; tune[6] *= depth;
    tune[11] = 1 + (tune[11] - 1) * (depth < 1 ? depth : 1);
    scene_match = GetPrivateProfileIntA("Visuals", "SceneLight", 100, ini) / 100.0f;
    smooth_shapes = GetPrivateProfileIntA("Visuals", "SmoothShapes", 1, ini) != 0;
    contact = GetPrivateProfileIntA("Visuals", "ContactShadows", 100, ini) / 100.0f * 0.75f;
    set_highlights(enabled ? GetPrivateProfileIntA("Visuals", "Highlights", 100, ini) / 100.0f : 0,
                   GetPrivateProfileIntA("Visuals", "HighlightsWithoutHdr", 0, ini) != 0);
    tune[15] *= GetPrivateProfileIntA("Visuals", "SurfaceDetail", 100, ini) / 100.0f;
    tune[7] *= GetPrivateProfileIntA("Visuals", "TextureSharpness", 100, ini) / 100.0f;
}

static void add_contact_shadows(void) {
    static void (WINAPI *get_values)(unsigned program, int location, float *values);
    static void (WINAPI *get)(unsigned name, int *value);
    static int projection = -2;
    contact_done = TRUE;
    if (!enabled || contact <= 0) return;
    if (projection == -2) {
        location_fn find = (location_fn)(void *)real_get_proc("glGetUniformLocation");
        get_values = (void *)real_get_proc("glGetUniformfv");
        get = (void *)GetProcAddress(GetModuleHandleA("opengl32.dll"), "glGetIntegerv");
        projection = find && get_values && get ? find(skin_program, "uProjectionMatrix") : -1;
    }
    if (projection < 0) return;
    int view[4] = {0};
    get(0x0BA2, view);
    // Portraits and the like are drawn to small pictures of their own first.
    if (view[2] * 2 < GetSystemMetrics(SM_CXSCREEN)) { models_drawn = contact_done = FALSE; return; }
    float m[16] = {0};
    get_values(skin_program, projection, m);
    LONGLONG start = pace_now();
    draw_contact_shadows((void *)real_get_proc, m, contact, say);
    pace_add(PACE_PICTURE, start);
}

static void use_common(use_fn real_use, unsigned program) {
    static DWORD last;
    static BOOL held;
    int i = 0;
    while (i < 2 && (!program || program != ours[i].program)) i++;
    // In rooms without characters, the scenery ends where the menus and text begin.
    if (i < 2 && program != skin_program && models_drawn) {
        if (!contact_done) add_contact_shadows();
        if (models_waiting) remember_scene(SCENE_ROOM);
        models_waiting = FALSE;
    }
    real_use(program);
    use_again = real_use;
    model_program = FALSE;
    skinned = FALSE;
    if (i == 2) return;
    DWORD now = GetTickCount();
    if (now - last >= 50) {
        last = now;
        read_settings();
        DWORD front = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &front);
        SHORT key = GetAsyncKeyState(VK_F9);  // The lowest bit is a tap since the last look.
        BOOL down = front == GetCurrentProcessId() && (key & 0x8001);
        if (down && !held) {
            enabled = !enabled;
            WritePrivateProfileStringA("Visuals", "ImproveShaders", enabled ? "1" : "0", ini);
        }
        held = down;
    }
    if (ours[i].location == -2) {
        location_fn find = (location_fn)(void *)real_get_proc("glGetUniformLocation");
        set_uniform = (uniform_fn)(void *)real_get_proc("glUniform4fv");
        ours[i].location = find ? find(program, "vlrTune") : -1;
        int skin = find ? find(program, "uSkinMesh") : -1;
        if (skin >= 0) { skin_location = skin; skin_program = program; }
        else if (find) {
            textured_location = find(program, "uUseTexture");
            letters_location = find(program, "uUseTextureColor");
        }
        say("program %u: settings at %d", program, ours[i].location);
    }
    if (!set_uniform || ours[i].location < 0) return;
    // Every time, because linking the program again would clear them.
    float values[TUNE + 8] = {0};
    memcpy(values, tune, sizeof tune);
    if (!enabled) values[0] = 0;
    const struct scene *s = scene_light();
    float match = s->known ? scene_match : 0;
    // The main light comes from the brighter side, and dark rooms give deeper shadows.
    float side = s->balance * 5, sure = side < 0 ? -side : side;
    if (sure > 1) { side /= sure; sure = 1; }
    values[8] += (side * 0.7f - values[8]) * sure * (match < 1 ? match : 1);
    values[1] *= 1 + (0.25f - 0.6f * (s->brightness < 0.6f ? s->brightness : 0.6f)) * match;
    memcpy(values + TUNE, s->colour, sizeof s->colour);
    values[TUNE + 3] = match;
    values[TUNE + 5] = smooth_shapes;
    set_uniform(ours[i].location, TUNE / 4 + 2, values);
    model_program = program == skin_program;
    kind_in_use = TEXTURE_PLAIN;
    extra_location = ours[i].location + TUNE / 4 + 1;
}

static void number_common(number_fn real_number, int location, int value) {
    if (new_picture && model_program && value > 0 && location == skin_location) {
        if (look_at_scene((void *)real_get_proc)) new_picture = FALSE;
    }
    if (model_program && location == skin_location) skinned = value > 0;
    if (!model_program && location == textured_location) textured = value > 0;
    if (!model_program && location == letters_location) letters = value <= 0;
    real_number(location, value);
}

static void WINAPI clear_hook(unsigned what) {
    if (what & 0x4000) new_picture = TRUE;  // The colours, not just the depth.
    if (what & 0x100) models_drawn = contact_done = FALSE;
    real_clear(what);
}

// Some parts of a character, such as hair, don't bend with the body. The game draws those
// like furniture; only their texture tells them apart.
static void before_draw(void) {
    if (!model_program) {
        // Letters use only the shape of their texture. Everything before them is scene.
        if (textured && letters) remember_scene(SCENE_FLAT);
        return;
    }
    enum texture_kind kind = texture_kind();
    // Only the room gets contact shadows. On faces they would look like dirt.
    BOOL character = skinned || kind == TEXTURE_CHARACTER || kind == TEXTURE_EYE;
    if (character && models_drawn && !contact_done) {
        add_contact_shadows();
        use_again(skin_program);
    }
    if (character) remember_scene(SCENE_COMPLETE);
    if (!character) models_drawn = models_waiting = TRUE;
    if (kind == kind_in_use) return;
    kind_in_use = kind;
    const float values[4] = {kind == TEXTURE_CHARACTER, smooth_shapes, texture_is_shaped(kind), kind == TEXTURE_ROUGH};
    set_uniform(extra_location, 1, values);
}

static void WINAPI elements_hook(unsigned mode, int count, unsigned type, const void *indices) {
    before_draw();
    struct shape was;
    LONGLONG start = pace_now();
    BOOL shaped = model_program && enabled && smooth_shapes > 0 && texture_is_shaped(kind_in_use) &&
                  prepare_shape(real_pointer[0] ? real_pointer[0] : real_pointer[1], mode, count, type, indices, &was);
    pace_add(PACE_SHAPES, start);
    real_elements(mode, count, type, indices);
    if (shaped) finish_shape(&was);
}

static void WINAPI arrays_hook(unsigned mode, int first, int count) {
    before_draw();
    real_arrays(mode, first, count);
}

static void WINAPI source_0(unsigned s, int n, const char **t, const int *l) { source_common(real_source[0], s, n, t, l); }
static void WINAPI source_1(unsigned s, int n, const char **t, const int *l) { source_common(real_source[1], s, n, t, l); }
static void WINAPI attach_0(unsigned p, unsigned s) { attach_common(real_attach[0], p, s); }
static void WINAPI attach_1(unsigned p, unsigned s) { attach_common(real_attach[1], p, s); }
static void WINAPI use_0(unsigned p) { use_common(real_use[0], p); }
static void WINAPI use_1(unsigned p) { use_common(real_use[1], p); }
static void WINAPI number_0(int l, int v) { number_common(real_number[0], l, v); }
static void WINAPI number_1(int l, int v) { number_common(real_number[1], l, v); }

static void WINAPI unit_0(unsigned unit) { texture_unit(unit - 0x84C0); real_unit[0](unit); }
static void WINAPI unit_1(unsigned unit) { texture_unit(unit - 0x84C0); real_unit[1](unit); }

#define POINTER_ARGS unsigned index, int size, unsigned type, unsigned char normalized, int stride, const void *data
static void WINAPI pointer_0(POINTER_ARGS) { note_pointer(index, size, type, stride, data); real_pointer[0](index, size, type, normalized, stride, data); }
static void WINAPI pointer_1(POINTER_ARGS) { note_pointer(index, size, type, stride, data); real_pointer[1](index, size, type, normalized, stride, data); }
static void WINAPI buffer_0(unsigned target, unsigned name) { note_buffer(target, name); real_buffer[0](target, name); }
static void WINAPI buffer_1(unsigned target, unsigned name) { note_buffer(target, name); real_buffer[1](target, name); }

// The larger textures come with all their sizes; making them again would hold up the game.
static void WINAPI sizes_0(unsigned target) { if (!texture_has_sizes(target)) real_sizes[0](target); }
static void WINAPI sizes_1(unsigned target) { if (!texture_has_sizes(target)) real_sizes[1](target); }

static PROC WINAPI get_proc_hook(const char *name) {
    PROC p = real_get_proc(name);
    if (!p || (ULONG_PTR)name < 0x10000) return p;
    textures_ready(real_get_proc);
    highlights_ready((void *)real_get_proc, say);
    static const struct { const char *name; void *ours, **real; } wanted[] = {
        {"glShaderSource", (void *)source_0, (void **)&real_source[0]},
        {"glShaderSourceARB", (void *)source_1, (void **)&real_source[1]},
        {"glAttachShader", (void *)attach_0, (void **)&real_attach[0]},
        {"glAttachObjectARB", (void *)attach_1, (void **)&real_attach[1]},
        {"glUseProgram", (void *)use_0, (void **)&real_use[0]},
        {"glUseProgramObjectARB", (void *)use_1, (void **)&real_use[1]},
        {"glActiveTexture", (void *)unit_0, (void **)&real_unit[0]},
        {"glActiveTextureARB", (void *)unit_1, (void **)&real_unit[1]},
        {"glUniform1i", (void *)number_0, (void **)&real_number[0]},
        {"glUniform1iARB", (void *)number_1, (void **)&real_number[1]},
        {"glVertexAttribPointer", (void *)pointer_0, (void **)&real_pointer[0]},
        {"glVertexAttribPointerARB", (void *)pointer_1, (void **)&real_pointer[1]},
        {"glGenerateMipmap", (void *)sizes_0, (void **)&real_sizes[0]},
        {"glGenerateMipmapEXT", (void *)sizes_1, (void **)&real_sizes[1]},
        {"glBindBuffer", (void *)buffer_0, (void **)&real_buffer[0]},
        {"glBindBufferARB", (void *)buffer_1, (void **)&real_buffer[1]},
    };
    for (size_t i = 0; i < sizeof wanted / sizeof *wanted; i++)
        if (!strcmp(name, wanted[i].name)) {
            // Handing out our own function rather than patching the driver's: NVIDIA's
            // rewrites its entry points while running, which undoes a patch.
            *wanted[i].real = (void *)p;
            return (PROC)wanted[i].ours;
        }
    return p;
}

void improve_visuals(HMODULE self, void (*log)(const char *fmt, ...)) {
    say = log;
    char dir[MAX_PATH - 32];
    GetModuleFileNameA(self, dir, sizeof dir);
    char *slash = strrchr(dir, '\\');
    if (!slash) return;
    slash[1] = 0;
    snprintf(ini, sizeof ini, "%sVLRLauncher.ini", dir);
    snprintf(dump_dir, sizeof dump_dir, "%sshader-dump", dir);
    DWORD a = GetFileAttributesA(dump_dir);
    if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) dump_dir[0] = 0;
    memcpy(tune, DEFAULTS, sizeof tune);
    read_settings();
    load_textures(self, log);
    HMODULE gl = LoadLibraryA("opengl32.dll");
    void *clear = (void *)GetProcAddress(gl, "glClear");
    if (!clear || MH_CreateHook(clear, (void *)clear_hook, (void **)&real_clear) != MH_OK || MH_EnableHook(clear) != MH_OK)
        log("visuals: the light can't follow the scene");
    const struct { const char *name; void *ours, **real; } draws[] = {
        {"glDrawElements", (void *)elements_hook, (void **)&real_elements},
        {"glDrawArrays", (void *)arrays_hook, (void **)&real_arrays},
    };
    for (int i = 0; i < 2; i++) {
        void *at = (void *)GetProcAddress(gl, draws[i].name);
        if (!at || MH_CreateHook(at, draws[i].ours, draws[i].real) != MH_OK || MH_EnableHook(at) != MH_OK) log("visuals: %s can't be followed", draws[i].name);
    }
    void *target = (void *)GetProcAddress(gl, "wglGetProcAddress");
    MH_STATUS s = target ? MH_CreateHook(target, (void *)get_proc_hook, (void **)&real_get_proc) : MH_ERROR_FUNCTION_NOT_FOUND;
    if (s == MH_OK) s = MH_EnableHook(target);
    log("visuals: %s", MH_StatusToString(s));
}
