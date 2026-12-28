// Larger copies of the painted backgrounds.
//
// The game hands each background to the graphics driver as a 960x544 picture. It is
// recognised by a checksum of its pixels and replaced by the larger copy, when a pack in
// the Textures folder has one. Nothing in the game's own folder changes.
//
// tools/upscale.py makes the packs: "VLRT", the number of pictures, then for each its
// checksum, position and size, followed by the pictures as PNG files.
//
// If a folder named "save-originals" exists next to the plugin, the originals are written
// there as <checksum>.bmp, ready for tools/upscale.py.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define COBJMACROS
#include <initguid.h>
#include <wincodec.h>
#include "textures.h"
#include "../third_party/minhook/include/MinHook.h"

enum {
    WIDTH = 960, HEIGHT = 544,  // A few pictures are twice as tall.
    MAX_PICTURES = 4096,
    GL_TEXTURE_2D_ = 0x0DE1, GL_BGRA_ = 0x80E1, GL_8888_REV = 0x8367, GL_UNSIGNED_BYTE_ = 0x1401,
    GL_ROW_LENGTH = 0x0CF2, GL_MAX_LEVEL = 0x813D, GL_MAX_SIZE = 0x0D33,
};

typedef struct { uint64_t id; uint32_t offset, size, pack; } picture;

typedef void (WINAPI *image_fn)(unsigned target, int level, int internal, int w, int h, int border, unsigned format, unsigned type, const void *data);

static void (*say)(const char *fmt, ...);
static image_fn real_image;
static void (WINAPI *get_integer)(unsigned name, int *value);
static void (WINAPI *pixel_store)(unsigned name, int value);
static void (WINAPI *tex_parameter)(unsigned target, unsigned name, int value);
static picture *pictures;
static int picture_count, pack_count;
static char folder[MAX_PATH], dump[MAX_PATH], packs[256][64];

static uint64_t checksum(const uint8_t *p, int n) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (int i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

static void save(uint64_t id, int w, int h, const void *data) {
    char path[MAX_PATH + 32];
    snprintf(path, sizeof path, "%s%08x%08x.bmp", dump, (unsigned)(id >> 32), (unsigned)id);
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) return;
    BITMAPFILEHEADER file = {.bfType = 0x4D42, .bfOffBits = sizeof file + sizeof(BITMAPINFOHEADER)};
    BITMAPINFOHEADER info = {.biSize = sizeof info, .biWidth = w, .biHeight = -h, .biPlanes = 1, .biBitCount = 32};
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

static uint8_t *read_picture(const picture *p) {
    char path[MAX_PATH + 64];
    snprintf(path, sizeof path, "%s%s", folder, packs[p->pack]);
    FILE *f = fopen(path, "rb");
    uint8_t *png = f ? malloc(p->size) : NULL;
    if (png && (fseek(f, p->offset, SEEK_SET) || fread(png, 1, p->size, f) != p->size)) { free(png); png = NULL; }
    if (f) fclose(f);
    return png;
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

static BOOL upload_larger(unsigned target, int internal, int w, int h, const void *data) {
    uint64_t id = checksum(data, w * h * 4);
    if (dump[0]) save(id, w, h, data);
    picture key = {.id = id}, *found = bsearch(&key, pictures, picture_count, sizeof key, by_id);
    if (!found) return FALSE;
    int big_w = 0, big_h = 0, limit = 0, row = 0;
    uint8_t *png = read_picture(found), *big = png ? decode(png, found->size, &big_w, &big_h) : NULL;
    free(png);
    get_integer(GL_MAX_SIZE, &limit);
    // The shape must be the same, or the picture would be stretched.
    BOOL good = big && big_w <= limit && big_h <= limit && big_w * h == big_h * w;
    if (good) {
        get_integer(GL_ROW_LENGTH, &row);
        pixel_store(GL_ROW_LENGTH, 0);
        real_image(target, 0, internal, big_w, big_h, 0, GL_BGRA_, GL_8888_REV, big);
        pixel_store(GL_ROW_LENGTH, row);
        tex_parameter(target, GL_MAX_LEVEL, 0);  // The game's smaller sizes no longer fit.
    } else {
        say("background %08x%08x: larger copy can't be used", (unsigned)(id >> 32), (unsigned)id);
    }
    free(big);
    return good;
}

static void WINAPI image_hook(unsigned target, int level, int internal, int w, int h, int border, unsigned format, unsigned type, const void *data) {
    if (data && target == GL_TEXTURE_2D_ && !level && !border && w == WIDTH && (h == HEIGHT || h == HEIGHT * 2) &&
        format == GL_BGRA_ && (type == GL_8888_REV || type == GL_UNSIGNED_BYTE_) && upload_larger(target, internal, w, h, data)) return;
    real_image(target, level, internal, w, h, border, format, type, data);
}

static void read_pack(const char *name) {
    char path[MAX_PATH + 64];
    if (pack_count == sizeof packs / sizeof packs[0] || strlen(name) >= sizeof packs[0]) return;
    snprintf(path, sizeof path, "%s%s", folder, name);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    uint32_t head[2], entry[4];
    fseek(f, 0, SEEK_END);
    uint32_t length = ftell(f);
    rewind(f);
    int before = picture_count;
    if (fread(head, 4, 2, f) == 2 && !memcmp(head, "VLRT", 4)) {
        for (uint32_t i = 0; i < head[1] && picture_count < MAX_PICTURES && fread(entry, 4, 4, f) == 4; i++) {
            if (entry[2] > length || entry[3] > length - entry[2]) break;
            pictures[picture_count++] = (picture){(uint64_t)entry[1] << 32 | entry[0], entry[2], entry[3], pack_count};
        }
    }
    fclose(f);
    if (picture_count > before) strcpy(packs[pack_count++], name);
}

static BOOL hook_uploads(void) {
    HMODULE gl = LoadLibraryA("opengl32.dll");
    void *image = gl ? (void *)GetProcAddress(gl, "glTexImage2D") : NULL;
    if (!image) return FALSE;
    get_integer = (void *)GetProcAddress(gl, "glGetIntegerv");
    pixel_store = (void *)GetProcAddress(gl, "glPixelStorei");
    tex_parameter = (void *)GetProcAddress(gl, "glTexParameteri");
    return MH_CreateHook(image, (void *)image_hook, (void **)&real_image) == MH_OK && MH_EnableHook(image) == MH_OK;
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
    if (!picture_count && !dump[0]) return;
    BOOL hooked = hook_uploads();
    say("larger backgrounds: %d in %d packs%s", picture_count, pack_count, hooked ? "" : ", but the game's pictures can't be reached");
}
