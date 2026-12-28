// Readies the characters' corners for rounding off.
//
// Where a texture has a seam, the game stores a corner twice, often with two slightly
// different surface directions. Rounding would open a gap there, and the light shows a
// crease, which is what makes hands look folded. So copies that nearly agree get one shared
// direction. Copies that clearly disagree are a real edge, like a collar: they keep their
// own directions, marked as sharp by being half as long, and the shader leaves them alone.
//
// The game keeps its models in ordinary memory and passes them on for every picture. We
// pass on our own directions next to them and never write to the game's.
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "shapes.h"

enum { MODELS = 256, MOST_CORNERS = 8192, SLOTS = 16384 };
enum { GL_FLOATS = 0x1406, GL_SHORTS = 0x1403, GL_TRIANGLES_ = 4, NORMAL = 1 };

typedef struct { const uint8_t *corners; const void *indices; int count, corner_count; uint32_t sum; float (*directions)[3]; } model;

static model models[MODELS];
static struct {
    void (WINAPI *attribute)(unsigned index, unsigned name, int *value);
    void (WINAPI *place)(unsigned index, unsigned name, void **value);
    void (WINAPI *pointer)(unsigned index, int size, unsigned type, unsigned char normalized, int stride, const void *data);
    void (WINAPI *get)(unsigned name, int *value);
} gl;

static uint32_t mix(uint32_t h, uint32_t v) { h = (h ^ v) * 0x9E3779B1u; return h ^ h >> 15; }

static uint32_t sum_up(const uint8_t *corners, int n, int stride) {
    uint32_t h = 1;
    for (int i = 0; i < n; i++, corners += stride) {
        uint32_t v[6];
        memcpy(v, corners, sizeof v);
        for (int k = 0; k < 6; k++) h = mix(h, v[k]);
    }
    return h;
}

static void weld(model *m, int stride) {
    static int first[SLOTS], next[MOST_CORNERS];
    static BOOL done[MOST_CORNERS];
    int n = m->corner_count;
    memset(first, -1, sizeof first);
    memset(done, 0, n * sizeof *done);
    for (int i = n - 1; i >= 0; i--) {
        float p[3];
        memcpy(p, m->corners + i * stride, sizeof p);
        uint32_t h = 7;
        for (int k = 0; k < 3; k++) h = mix(h, (uint32_t)(int32_t)lrintf(p[k] * 20000));
        next[i] = first[h % SLOTS];
        first[h % SLOTS] = i;
        memcpy(m->directions[i], m->corners + i * stride + 12, 12);
        float *d = m->directions[i], length = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (length > 1e-6f) for (int k = 0; k < 3; k++) d[k] /= length;
    }
    for (int i = 0; i < n; i++) {
        if (done[i]) continue;
        float p[3], q[3], total[3] = {0};
        memcpy(p, m->corners + i * stride, sizeof p);
        int same[32], count = 0;
        BOOL sharp = FALSE;
        for (int j = i; j >= 0 && count < 32; j = next[j]) {
            memcpy(q, m->corners + j * stride, sizeof q);
            if (fabsf(p[0] - q[0]) + fabsf(p[1] - q[1]) + fabsf(p[2] - q[2]) > 1e-4f) continue;
            const float *a = m->directions[i], *b = m->directions[j];
            if (a[0] * b[0] + a[1] * b[1] + a[2] * b[2] < 0.5f) sharp = TRUE;  // More than 60 degrees apart.
            for (int k = 0; k < 3; k++) total[k] += b[k];
            same[count++] = j;
        }
        float length = sqrtf(total[0] * total[0] + total[1] * total[1] + total[2] * total[2]);
        if (length < 1e-3f) sharp = TRUE;
        for (int c = 0; c < count; c++) {
            float *d = m->directions[same[c]];
            for (int k = 0; k < 3; k++) d[k] = sharp ? d[k] * 0.5f : total[k] / length;
            done[same[c]] = TRUE;
        }
    }
}

BOOL prepare_shape(void *get_proc, unsigned mode, int count, unsigned type, const void *indices, struct shape *was) {
    PROC (WINAPI *find)(const char *) = get_proc;
    if (!gl.get) {
        gl.attribute = (void *)find("glGetVertexAttribiv");
        gl.place = (void *)find("glGetVertexAttribPointerv");
        gl.pointer = (void *)find("glVertexAttribPointer");
        gl.get = (void *)GetProcAddress(GetModuleHandleA("opengl32.dll"), "glGetIntegerv");
    }
    if (!gl.attribute || !gl.place || !gl.pointer || !gl.get || mode != GL_TRIANGLES_ || type != GL_SHORTS || !indices || count < 3) return FALSE;
    int buffer = 0, element = 0, stride = 0, kind = 0, size = 0;
    gl.get(0x8894, &buffer);
    gl.get(0x8895, &element);
    gl.attribute(NORMAL, 0x8624, &stride);
    gl.attribute(NORMAL, 0x8625, &kind);
    gl.attribute(NORMAL, 0x8623, &size);
    if (buffer || element || stride < 24 || kind != GL_FLOATS || size != 3) return FALSE;
    void *corners = NULL, *normals = NULL;
    gl.place(0, 0x8645, &corners);
    gl.place(NORMAL, 0x8645, &normals);
    if (!corners || normals != (uint8_t *)corners + 12) return FALSE;

    model *m = &models[mix(mix(3, (uint32_t)(uintptr_t)corners), (uint32_t)(uintptr_t)indices) % MODELS];
    if (m->corners != corners || m->indices != indices || m->count != count) {
        int most = 0;
        for (int i = 0; i < count; i++) if (((const uint16_t *)indices)[i] > most) most = ((const uint16_t *)indices)[i];
        free(m->directions);
        memset(m, 0, sizeof *m);
        if (most >= MOST_CORNERS || !(m->directions = malloc((most + 1) * sizeof *m->directions))) return FALSE;
        m->corners = corners;
        m->indices = indices;
        m->count = count;
        m->corner_count = most + 1;
    }
    // Faces change their shape as they talk, and memory gets used again for other models.
    uint32_t sum = sum_up(corners, m->corner_count, stride);
    if (sum != m->sum) { weld(m, stride); m->sum = sum; }
    gl.pointer(NORMAL, 3, GL_FLOATS, 0, 0, m->directions);
    *was = (struct shape){normals, stride};
    return TRUE;
}

void finish_shape(const struct shape *was) { gl.pointer(NORMAL, 3, GL_FLOATS, 0, was->stride, was->normals); }
