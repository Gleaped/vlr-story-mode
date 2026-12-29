#include "pace.h"

static LONGLONG frequency, spent[PACE_PARTS], total[PACE_PARTS], in_worst[PACE_PARTS];

LONGLONG pace_now(void) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

void pace_add(enum pace_part part, LONGLONG start) { spent[part] += pace_now() - start; }

void pace_frame(LONGLONG before, LONGLONG after, void (*log)(const char *fmt, ...)) {
    static LONGLONG last, since, waited, worst;
    static int frames, slow, very_slow;
    if (!frequency) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        frequency = f.QuadPart;
    }
    double ms = 1000.0 / frequency;
    if (!last || (after - last) * ms > 2000) {  // The start, or the game was paused.
        last = since = after;
        frames = slow = very_slow = 0;
        waited = worst = 0;
        for (int i = 0; i < PACE_PARTS; i++) spent[i] = total[i] = in_worst[i] = 0;
        return;
    }
    LONGLONG took = after - last;
    last = after;
    frames++;
    waited += after - before;
    if (took * ms > 25) slow++;
    if (took * ms > 50) very_slow++;
    if (took > worst) {
        worst = took;
        for (int i = 0; i < PACE_PARTS; i++) in_worst[i] = spent[i];
    }
    for (int i = 0; i < PACE_PARTS; i++) { total[i] += spent[i]; spent[i] = 0; }
    if ((after - since) * ms < 30000) return;
    double each = ms / frames;
    log("pace: %.0f pictures a second, %d over 25 ms, %d over 50, handing over takes %.2f ms; ours: textures %.2f shapes %.2f picture %.2f script %.2f; "
        "slowest %.0f ms, ours in it: %.0f %.0f %.0f %.0f",
        frames * 1000.0 / ((after - since) * ms), slow, very_slow, waited * each, total[0] * each, total[1] * each, total[2] * each, total[3] * each,
        worst * ms, in_worst[0] * ms, in_worst[1] * ms, in_worst[2] * ms, in_worst[3] * ms);
    since = after;
    frames = slow = very_slow = 0;
    waited = worst = 0;
    for (int i = 0; i < PACE_PARTS; i++) total[i] = 0;
}
