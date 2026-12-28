// Lets mouths ease in and out of talking instead of snapping back to a neutral
// shape, in story scenes and in escape rooms.
//
// Ported from LipAnim.cpp in VLR.Fixes, copyright (c) 2025 Murugo, MIT license:
// third_party/VLR.Fixes-LICENSE.md, https://github.com/Murugo/VLR.Fixes
#include <string.h>
#include "lips.h"

typedef struct { float *values; DWORD reserved, size; } KeyList;
typedef void (__thiscall *insert_fn)(KeyList *list, float *value, DWORD index);

static insert_fn insert_at __asm__("lips_insert_at") __attribute__((used));
static void *back_start __asm__("lips_back_start") __attribute__((used));
static void *back_end __asm__("lips_back_end") __attribute__((used));
static void *back_clamp __asm__("lips_back_clamp") __attribute__((used));
static void *back_reset __asm__("lips_back_reset") __attribute__((used));
static void *back_skip __asm__("lips_back_skip") __attribute__((used));
static void *back_escape __asm__("lips_back_escape") __attribute__((used));

// An animation holds its key times, their values and one more list, five words each apart.
static KeyList *times(DWORD *anim) { return (KeyList *)anim; }
static KeyList *weights(DWORD *anim) { return (KeyList *)(anim + 5); }

static void add_key(DWORD *anim, float time, float weight) {
    float unknown = 0;
    KeyList *third = (KeyList *)(anim + 20);
    insert_at(times(anim), &time, times(anim)->size);
    insert_at(weights(anim), &weight, weights(anim)->size);
    insert_at(third, &unknown, third->size);
}

// 2 keeps the Steam version's own habit: the neutral mouth stays on after a line.
static const volatile LONG *chosen;

// The neutral mouth fades in at the start...
static void __stdcall __attribute__((used)) start_keys(DWORD *anim) __asm__("lips_start_keys");
static void __stdcall start_keys(DWORD *anim) {
    if (!anim || *chosen == 2) return;
    weights(anim)->values[0] = 0;
    add_key(anim, 0.07f, 1);
}

// ...and out at the end.
static void __stdcall __attribute__((used)) end_keys(DWORD *anim, float *end) __asm__("lips_end_keys");
static void __stdcall end_keys(DWORD *anim, float *end) {
    if (!anim || !end || *chosen == 2) return;
    if (*end - 0.1f < 1e-5f) {  // Nothing is said.
        KeyList *w = weights(anim);
        w->values[w->size - 1] = 0;
        w->values[w->size - 2] = 0;
    } else {
        times(anim)->values[times(anim)->size - 1] = *end - 0.1f;
        add_key(anim, *end, 0);
    }
}

static void __stdcall __attribute__((used)) escape_keys(DWORD *anim) __asm__("lips_escape_keys");
static void __stdcall escape_keys(DWORD *anim) {
    if (!anim) return;
    times(anim)->values[1] = 0.2f;
    weights(anim)->values[0] = 0;
    add_key(anim, 0.4f, 0);
}

#define ASM(name, code) \
    void name(void); \
    __asm__(".text\n.globl _" #name "\n_" #name ":\n.intel_syntax noprefix\n" code ".att_syntax\n")

ASM(lips_start,
    "push dword ptr [ebp - 0x78]\n"
    "call lips_start_keys\n"
    "xor ecx, ecx\n"
    "xor edi, edi\n"
    "mov dword ptr [ebp - 0x64], ecx\n"
    "jmp dword ptr [lips_back_start]\n");

ASM(lips_end,
    "lea eax, [ebp - 0x90]\n"
    "push eax\n"
    "push dword ptr [ebp - 0x78]\n"
    "call lips_end_keys\n"
    "mov ecx, dword ptr [ebp - 0xB4]\n"
    "jmp dword ptr [lips_back_end]\n");

// Sounds must not start before the animation does.
ASM(lips_clamp,
    "movss dword ptr [ebp - 0x04], xmm0\n"
    "test dword ptr [ebp - 0x04], 0x80000000\n"
    "jz 1f\n"
    "mov dword ptr [ebp - 0x04], 0x3A83126F\n"  // 0.001
    "1: jmp dword ptr [lips_back_clamp]\n");

// A blink with closed eyes would reset the whole face, mouth included.
ASM(lips_reset,
    "cmp esi, 7\n"
    "jne 1f\n"
    "mov esi, dword ptr [esp + 0x14]\n"
    "mov ecx, dword ptr [esp + 0x20]\n"
    "push eax\n"
    "mov eax, dword ptr [esi + 0x2C]\n"
    "mov eax, dword ptr [eax + ecx * 4]\n"
    "test eax, eax\n"
    "pop eax\n"
    "jnz 2f\n"
    "push eax\n"
    "mov eax, dword ptr [esi + 0x18]\n"
    "mov eax, dword ptr [eax + ecx * 4]\n"
    "cmp eax, 0x3F800000\n"
    "pop eax\n"
    "jnz 2f\n"
    "1: mov eax, dword ptr [ebx]\n"
    "xor ecx, ecx\n"
    "mov dword ptr [esp + 0x24], ecx\n"
    "jmp dword ptr [lips_back_reset]\n"
    "2: jmp dword ptr [lips_back_skip]\n");

ASM(lips_escape,
    "push dword ptr [ebp - 0x64]\n"
    "call lips_escape_keys\n"
    "mov ecx, dword ptr [ebp - 0x8C]\n"
    "jmp dword ptr [lips_back_escape]\n");

static uint8_t *find_once(uint8_t *text, size_t size, const char *code, size_t n) {
    uint8_t *hit = NULL;
    for (size_t i = 0; i + n <= size; i++) {
        if (text[i] != (uint8_t)code[0] || memcmp(text + i, code, n)) continue;
        if (hit) return NULL;
        hit = text + i;
    }
    return hit;
}

static BOOL jump(uint8_t *from, void (*to)(void), size_t length) {
    DWORD old;
    if (!VirtualProtect(from, length, PAGE_EXECUTE_READWRITE, &old)) return FALSE;
    int32_t distance = (int32_t)((uint8_t *)(void *)to - from - 5);
    memset(from + 5, 0x90, length - 5);
    memcpy(from + 1, &distance, 4);
    from[0] = 0xE9;
    VirtualProtect(from, length, old, &old);
    FlushInstructionCache(GetCurrentProcess(), from, length);
    return TRUE;
}

void fix_lips(uint8_t *text, size_t size, const volatile LONG *mode, void (*log)(const char *fmt, ...)) {
    static const struct { const char *code; size_t n; } wanted[] = {
        {"\x33\xC9\x33\xFF\x89\x4D\x9C", 7},
        {"\x8B\x8D\x4C\xFF\xFF\xFF\x83\xEC\x08", 9},
        {"\xF3\x0F\x11\x45\xFC\xFF\x77\x08", 8},
        {"\x8B\x03\x33\xC9\x89\x4C\x24\x24", 8},
        {"\x8B\x8D\x74\xFF\xFF\xFF\x83\xEC\x08", 9},
    };
    uint8_t *at[5];
    chosen = mode;
    for (int i = 0; i < 5; i++) {
        at[i] = find_once(text, size, wanted[i].code, wanted[i].n);
        if (!at[i]) { log("lips: place %d not found, left alone", i); return; }
    }
    int32_t rel;  // The game's own "insert into list", from the call before the second place.
    memcpy(&rel, at[1] - 0x19, 4);
    uint8_t *insert = at[1] - 0x15 + rel;
    if (at[1][-0x1A] != 0xE8 || insert < text || insert >= text + size) { log("lips: helper not found, left alone"); return; }
    insert_at = (insert_fn)(void *)insert;
    back_start = at[0] + 7;
    back_end = at[1] + 6;
    back_clamp = at[2] + 5;
    back_reset = at[3] + 8;
    back_skip = at[3] + 0xDB;
    back_escape = at[4] + 6;
    BOOL ok = jump(at[0], lips_start, 7) && jump(at[1], lips_end, 6) && jump(at[2], lips_clamp, 5) &&
              jump(at[3], lips_reset, 8) && jump(at[4], lips_escape, 6);
    log(ok ? "lips: fixed" : "lips: could not patch");
}
