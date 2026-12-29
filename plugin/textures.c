// Larger copies of the painted backgrounds, and of the textures on rooms and characters.
//
// The game hands every picture to the graphics driver itself. Each is recognised by a
// checksum of its pixels and replaced by the larger copy, when a pack in the Textures
// folder has one. Nothing in the game's own folder changes.
//
// tools/upscale.py makes the packs for backgrounds: "VLRT", the number of pictures, then
// for each its checksum, position and size, followed by the pictures as PNG files.
//
// tools/upscale_models.py makes the others: "VLRB", the number of pictures, then a `block`
// for each, followed by the pictures. They are in the BC7 format that graphics cards read
// directly, with every smaller size included, so loading a room takes no longer.
//
// "VLRK" is a small extra that says what some pictures are of: the number of them, then the
// checksum and the kind of each. It saves making a large pack again just for that.
//
// If a folder named "save-originals" exists next to the plugin, the originals are written
// there as <checksum>.bmp, ready for those tools.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define COBJMACROS
#include <initguid.h>
#include <wincodec.h>
#include "pace.h"
#include "textures.h"
#include "../third_party/minhook/include/MinHook.h"

enum {
    MOST_WIDE = 1024, MOST_HIGH = 1088,
    MAX_PICTURES = 8192, MAX_KINDS = 1024, NAMES = 65536,
    GL_TEXTURE_2D_ = 0x0DE1, GL_BGRA_ = 0x80E1, GL_8888_REV = 0x8367, GL_UNSIGNED_BYTE_ = 0x1401,
    GL_ROW_LENGTH = 0x0CF2, GL_MAX_LEVEL = 0x813D, GL_MAX_SIZE = 0x0D33,
    GL_BINDING = 0x8069, GL_ACTIVE = 0x84E0,
    GL_BC7 = 0x8E8C, GL_MIN_FILTER = 0x2801, GL_SMOOTH_FILTER = 0x2703, GL_MAKE_SIZES = 0x8191, GL_ANISOTROPY = 0x84FE, GL_SIZE_BIAS = 0x8501,
    SHARP_AT_AN_ANGLE = 16,  // Floors are seen at one.
};

typedef struct { uint64_t id; uint32_t offset, size, pack; uint16_t w, h; uint8_t levels, kind; } picture;
typedef struct { uint64_t id; uint32_t offset, size; uint16_t w, h, levels, kind; } block;  // As it is in the file.

typedef void (WINAPI *image_fn)(unsigned target, int level, int internal, int w, int h, int border, unsigned format, unsigned type, const void *data);

static void (*say)(const char *fmt, ...);
typedef void (WINAPI *blocks_fn)(unsigned target, int level, unsigned internal, int w, int h, int border, int size, const void *data);

static image_fn real_image;
static blocks_fn upload_blocks;
static void (WINAPI *real_parameter)(unsigned target, unsigned name, int value);
static void (WINAPI *real_bind)(unsigned target, unsigned name);
static void (WINAPI *float_parameter)(unsigned target, unsigned name, float value);
static uint8_t ours[NAMES];     // By the driver's names for textures: 1 = replaced by blocks, plus the kind of picture times two.
static uint8_t makes_sizes[NAMES];  // Textures whose smaller sizes the driver makes by itself, because the game asked.
static unsigned bound;           // The texture in use on the unit being set up.
static unsigned bounds[8], unit;  // The same for each unit; models show the one on the first.
static int blocks_found, skip_w, skip_h;
static void (WINAPI *get_integer)(unsigned name, int *value);
static void (WINAPI *pixel_store)(unsigned name, int value);
static picture *pictures;
static struct { uint64_t id; uint32_t kind, unused; } kinds[MAX_KINDS];  // As it is in the file.
static int kind_count;
static int picture_count, pack_count;
static char folder[MAX_PATH], dump[MAX_PATH];
static HANDLE packs[512];  // Kept open: opening a file can take long when a virus scanner looks at it.
static DWORD drawing_thread;
static void (WINAPI *real_unit)(unsigned unit);

static uint64_t checksum(const uint8_t *p, int n) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (int i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

static void save(uint64_t id, int w, int h, const void *data) {
    char path[MAX_PATH + 32];
    snprintf(path, sizeof path, "%s%08x%08x.bmp", dump, (unsigned)(id >> 32), (unsigned)id);
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) return;
    BITMAPFILEHEADER file = {.bfType = 0x4D42, .bfOffBits = sizeof file + sizeof(BITMAPV4HEADER)};
    BITMAPV4HEADER info = {.bV4Size = sizeof info, .bV4Width = w, .bV4Height = -h, .bV4Planes = 1, .bV4BitCount = 32,
                           .bV4V4Compression = BI_BITFIELDS, .bV4RedMask = 0xFF0000, .bV4GreenMask = 0xFF00,
                           .bV4BlueMask = 0xFF, .bV4AlphaMask = 0xFF000000};
    file.bfSize = file.bfOffBits + w * h * 4;
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(&file, sizeof file, 1, f);
    fwrite(&info, sizeof info, 1, f);
    fwrite(data, 4, w * h, f);
    fclose(f);
}

static int by_id(const void *a, const void *b) {
    uint64_t x = ((const picture *)a)->id, y = ((const picture *)b)->id;
    return x < y ? -1 : x > y;
}

// The result stays ours and lasts until the next call. Only for the thread that hands over pictures.
static uint8_t *read_picture(const picture *p) {
    static uint8_t *room;
    static uint32_t size;
    if (size < p->size) {
        free(room);
        size = p->size + p->size / 4;
        room = malloc(size);
        if (!room) { size = 0; return NULL; }
    }
    OVERLAPPED at = {.Offset = p->offset};
    DWORD got = 0;
    return ReadFile(packs[p->pack], room, p->size, &got, &at) && got == p->size ? room : NULL;
}

// Decodes a PNG to blue, green, red, alpha. The result must be freed.
static uint8_t *decode(uint8_t *png, uint32_t size, int *w, int *h) {
    HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);  // Fails harmlessly if the game already did it.
    IWICImagingFactory *factory = NULL;
    IWICStream *stream = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *converter = NULL;
    uint8_t *out = NULL;
    UINT width, height;
    if (SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&factory)) &&
        SUCCEEDED(IWICImagingFactory_CreateStream(factory, &stream)) &&
        SUCCEEDED(IWICStream_InitializeFromMemory(stream, png, size)) &&
        SUCCEEDED(IWICImagingFactory_CreateDecoderFromStream(factory, (IStream *)stream, NULL, WICDecodeMetadataCacheOnDemand, &decoder)) &&
        SUCCEEDED(IWICBitmapDecoder_GetFrame(decoder, 0, &frame)) &&
        SUCCEEDED(IWICImagingFactory_CreateFormatConverter(factory, &converter)) &&
        SUCCEEDED(IWICFormatConverter_Initialize(converter, (IWICBitmapSource *)frame, &GUID_WICPixelFormat32bppBGRA,
                                                 WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(IWICFormatConverter_GetSize(converter, &width, &height)) && width <= 8192 && height <= 8192 &&
        (out = malloc(width * height * 4))) {
        if (SUCCEEDED(IWICFormatConverter_CopyPixels(converter, NULL, width * 4, width * height * 4, out))) {
            *w = width;
            *h = height;
        } else {
            free(out);
            out = NULL;
        }
    }
    if (converter) IWICFormatConverter_Release(converter);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    if (stream) IWICStream_Release(stream);
    if (factory) IWICImagingFactory_Release(factory);
    if (SUCCEEDED(com)) CoUninitialize();
    return out;
}

// Uploads a picture that is stored the way the graphics card wants it, all sizes included.
static BOOL upload_block_picture(const picture *p, unsigned target, int w, int h) {
    int limit = 0;
    get_integer(GL_MAX_SIZE, &limit);
    if (!upload_blocks || p->w > limit || p->h > limit || p->w * h != p->h * w || bound >= NAMES) return FALSE;
    uint8_t *data = read_picture(p), *at = data, *end = data + p->size;
    if (!data) return FALSE;
    // The game can only use so much memory. If it is getting tight, leave out the largest size.
    // Ours come with their smaller sizes. Left to itself, the driver would unpack, shrink and
    // pack every large texture again, which takes up to a quarter of a second each.
    if (makes_sizes[bound]) real_parameter(target, GL_MAKE_SIZES, 0);
    MEMORYSTATUSEX memory = {.dwLength = sizeof memory};
    int first = GlobalMemoryStatusEx(&memory) && memory.ullAvailVirtual < 700u << 20 && p->levels > 3 ? 1 : 0;
    for (int i = 0; i < p->levels; i++) {
        int lw = p->w >> i, lh = p->h >> i;
        if (lw < 1) lw = 1;
        if (lh < 1) lh = 1;
        int size = (lw + 3) / 4 * ((lh + 3) / 4) * 16;
        if (at + size > end) return FALSE;
        if (i >= first) upload_blocks(target, i - first, GL_BC7, lw, lh, 0, size, at);
        at += size;
    }
    real_parameter(target, GL_MAX_LEVEL, p->levels - first - 1);
    real_parameter(target, GL_MIN_FILTER, GL_SMOOTH_FILTER);
    real_parameter(target, GL_ANISOTROPY, SHARP_AT_AN_ANGLE);
    if (float_parameter) float_parameter(target, GL_SIZE_BIAS, -0.5f);  // Lean towards the larger sizes.
    ours[bound] = 1 | p->kind << 1;
    skip_w = w;  // The game's own smaller sizes come next.
    skip_h = h;
    return TRUE;
}

enum texture_kind texture_kind(void) { return bounds[0] < NAMES ? ours[bounds[0]] >> 1 : TEXTURE_PLAIN; }

void textures_next_picture(void) {
    drawing_thread = GetCurrentThreadId();
    if (!get_integer) return;
    int value = 0;
    get_integer(GL_ACTIVE, &value);
    unit = value - 0x84C0;
    get_integer(GL_BINDING, &value);
    bound = value;
    if (unit < 8) bounds[unit] = bound;
    if (!unit || !real_unit) return;
    real_unit(0x84C0);
    get_integer(GL_BINDING, &value);
    bounds[0] = value;
    real_unit(unit + 0x84C0);
}

// The same picture handed over again and again is a film or lettering, not worth a look each time.
static BOOL keeps_changing(void) {
    static struct { unsigned name, times; DWORD since; } seen[64];
    DWORD now = GetTickCount();
    int i = bound % 64;
    if (seen[i].name != bound || now - seen[i].since > 2000) {
        seen[i].name = bound;
        seen[i].times = 0;
        seen[i].since = now;
    }
    if (++seen[i].times <= 10) return FALSE;
    seen[i].since = now;  // Until it has been left alone for two seconds.
    return TRUE;
}

BOOL texture_has_sizes(unsigned target) { return target == GL_TEXTURE_2D_ && bound < NAMES && ours[bound]; }

void texture_unit(unsigned number) {
    if (drawing_thread && GetCurrentThreadId() != drawing_thread) return;
    unit = number;
    bound = unit < 8 ? bounds[unit] : 0;
}

static BOOL upload_larger(unsigned target, int internal, int w, int h, const void *data) {
    uint64_t id = checksum(data, w * h * 4);
    if (dump[0]) save(id, w, h, data);
    picture key = {.id = id}, *found = bsearch(&key, pictures, picture_count, sizeof key, by_id);
    if (!found) return FALSE;
    if (found->levels) return upload_block_picture(found, target, w, h);
    int big_w = 0, big_h = 0, limit = 0, row = 0;
    uint8_t *png = read_picture(found), *big = png ? decode(png, found->size, &big_w, &big_h) : NULL;
    get_integer(GL_MAX_SIZE, &limit);
    // The shape must be the same, or the picture would be stretched.
    BOOL good = big && big_w <= limit && big_h <= limit && big_w * h == big_h * w;
    if (good) {
        get_integer(GL_ROW_LENGTH, &row);
        pixel_store(GL_ROW_LENGTH, 0);
        real_image(target, 0, internal, big_w, big_h, 0, GL_BGRA_, GL_8888_REV, big);
        pixel_store(GL_ROW_LENGTH, row);
        real_parameter(target, GL_MAX_LEVEL, 0);  // The game's smaller sizes no longer fit.
    } else {
        say("background %08x%08x: larger copy can't be used", (unsigned)(id >> 32), (unsigned)id);
    }
    free(big);
    return good;
}

static void WINAPI bind_hook(unsigned target, unsigned name) {
    if (target == GL_TEXTURE_2D_ && (!drawing_thread || GetCurrentThreadId() == drawing_thread)) {
        bound = name;
        if (unit < 8) bounds[unit] = name;
    }
    real_bind(target, name);
}

static void WINAPI parameter_hook(unsigned target, unsigned name, int value) {
    if (target == GL_TEXTURE_2D_ && name == GL_MAKE_SIZES && bound < NAMES) {
        makes_sizes[bound] = value != 0;
        if (ours[bound]) return;
    }
    if (target == GL_TEXTURE_2D_ && bound < NAMES && ours[bound]) {
        // Far away, a large texture needs its smaller sizes, or it flickers.
        if (name == GL_MIN_FILTER) value = GL_SMOOTH_FILTER;
        if (name == GL_ANISOTROPY) value = SHARP_AT_AN_ANGLE;
        if (name == GL_MAX_LEVEL) return;
    }
    real_parameter(target, name, value);
}

static void WINAPI image_hook(unsigned target, int level, int internal, int w, int h, int border, unsigned format, unsigned type, const void *data) {
    LONGLONG start = pace_now();
    if (target == GL_TEXTURE_2D_ && !level) {  // Rare enough to ask instead of trusting our own notes.
        int value = 0;
        get_integer(GL_BINDING, &value);
        bound = value;
    }
    if (target == GL_TEXTURE_2D_ && level && skip_w && bound < NAMES && ours[bound] &&
        w == (skip_w >> level ? skip_w >> level : 1) && h == (skip_h >> level ? skip_h >> level : 1)) return;
    if (target == GL_TEXTURE_2D_ && !level) {
        skip_w = 0;
        if (bound < NAMES && ours[bound]) { 
            ours[bound] = 0;  // Used for something else from now on.
            real_parameter(target, GL_MAX_LEVEL, 1000);
            if (makes_sizes[bound]) real_parameter(target, GL_MAKE_SIZES, 1);
            if (float_parameter) float_parameter(target, GL_SIZE_BIAS, 0);
        }
    }
    if (data && target == GL_TEXTURE_2D_ && !level && !border && w > 0 && h > 0 && w <= MOST_WIDE && h <= MOST_HIGH &&
        format == GL_BGRA_ && (type == GL_8888_REV || type == GL_UNSIGNED_BYTE_) && !keeps_changing() &&
        upload_larger(target, internal, w, h, data)) { pace_add(PACE_TEXTURES, start); return; }
    pace_add(PACE_TEXTURES, start);
    real_image(target, level, internal, w, h, border, format, type, data);
}

static void read_pack(const char *name) {
    char path[MAX_PATH + 64];
    if (pack_count == sizeof packs / sizeof packs[0] ) return;
    snprintf(path, sizeof path, "%s%s", folder, name);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    uint32_t head[2], entry[4];
    fseek(f, 0, SEEK_END);
    uint32_t length = ftell(f);
    rewind(f);
    int before = picture_count;
    BOOL read = fread(head, 4, 2, f) == 2;
    if (read && !memcmp(head, "VLRB", 4)) {
        block b;
        for (uint32_t i = 0; i < head[1] && picture_count < MAX_PICTURES && fread(&b, sizeof b, 1, f) == 1; i++) {
            if (b.offset > length || b.size > length - b.offset || !b.levels || b.levels > 16) break;
            pictures[picture_count++] = (picture){b.id, b.offset, b.size, pack_count, b.w, b.h, b.levels, b.kind & 7};
            blocks_found++;
        }
    } else if (read && !memcmp(head, "VLRK", 4)) {
        for (uint32_t i = 0; i < head[1] && kind_count < MAX_KINDS && fread(&kinds[kind_count], sizeof kinds[0], 1, f) == 1; i++) kind_count++;
    } else if (read && !memcmp(head, "VLRT", 4)) {
        for (uint32_t i = 0; i < head[1] && picture_count < MAX_PICTURES && fread(entry, 4, 4, f) == 4; i++) {
            if (entry[2] > length || entry[3] > length - entry[2]) break;
            pictures[picture_count++] = (picture){.id = (uint64_t)entry[1] << 32 | entry[0], .offset = entry[2], .size = entry[3], .pack = pack_count};
        }
    }
    fclose(f);
    if (picture_count == before) return;
    packs[pack_count] = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, NULL);
    if (packs[pack_count] == INVALID_HANDLE_VALUE) picture_count = before;
    else pack_count++;
}

static BOOL hook(HMODULE gl, const char *name, void *ours, void **real) {
    void *at = (void *)GetProcAddress(gl, name);
    return at && MH_CreateHook(at, ours, real) == MH_OK && MH_EnableHook(at) == MH_OK;
}

static BOOL hook_uploads(void) {
    HMODULE gl = LoadLibraryA("opengl32.dll");
    if (!gl) return FALSE;
    get_integer = (void *)GetProcAddress(gl, "glGetIntegerv");
    pixel_store = (void *)GetProcAddress(gl, "glPixelStorei");
    float_parameter = (void *)GetProcAddress(gl, "glTexParameterf");
    return hook(gl, "glBindTexture", (void *)bind_hook, (void **)&real_bind) &&
           hook(gl, "glTexParameteri", (void *)parameter_hook, (void **)&real_parameter) &&
           hook(gl, "glTexImage2D", (void *)image_hook, (void **)&real_image);
}

// The driver only names this function once the game has set it up.
void textures_ready(PROC (WINAPI *get_proc)(const char *name)) {
    static BOOL asked;
    if (asked) return;
    asked = TRUE;
    real_unit = (void *)get_proc("glActiveTexture");
    const char *(WINAPI *text)(unsigned) = (void *)GetProcAddress(GetModuleHandleA("opengl32.dll"), "glGetString");
    const char *known = text ? text(0x1F03) : NULL;
    if (known && !strstr(known, "texture_compression_bptc")) { say("this graphics card can't show the larger textures"); return; }
    upload_blocks = (blocks_fn)(void *)get_proc("glCompressedTexImage2D");
}

void load_textures(HMODULE self, void (*log)(const char *fmt, ...)) {
    say = log;
    char dir[MAX_PATH - 32], pattern[MAX_PATH + 8];
    GetModuleFileNameA(self, dir, sizeof dir);
    char *slash = strrchr(dir, '\\');
    if (!slash) return;
    slash[1] = 0;
    snprintf(folder, sizeof folder, "%sTextures\\", dir);
    snprintf(dump, sizeof dump, "%ssave-originals\\", dir);
    if (GetFileAttributesA(dump) == INVALID_FILE_ATTRIBUTES) dump[0] = 0;

    pictures = malloc(MAX_PICTURES * sizeof *pictures);
    if (!pictures) return;
    snprintf(pattern, sizeof pattern, "%s*.pack", folder);
    WIN32_FIND_DATAA found;
    HANDLE search = FindFirstFileA(pattern, &found);
    if (search != INVALID_HANDLE_VALUE) {
        do read_pack(found.cFileName); while (FindNextFileA(search, &found));
        FindClose(search);
    }
    qsort(pictures, picture_count, sizeof *pictures, by_id);
    for (int i = 0; i < kind_count; i++) {
        picture key = {.id = kinds[i].id}, *of = bsearch(&key, pictures, picture_count, sizeof key, by_id);
        if (of) of->kind = kinds[i].kind & 7;
    }
    if (!picture_count && !dump[0]) return;
    BOOL hooked = hook_uploads();
    say("larger pictures: %d backgrounds and %d others in %d packs%s", picture_count - blocks_found, blocks_found, pack_count, hooked ? "" : ", but the game's pictures can't be reached");
}
