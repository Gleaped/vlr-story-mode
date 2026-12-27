// Copies the zip archives holding the game's Lua scripts out of ze2_data_en_us.bin.
// Usage: extract_scripts <ze2_data_en_us.bin> <existing output folder>
// Opens the game data read-only. Development aid: the output is game content,
// so keep it private.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VLR_KEY 0x1D153C0Au
#define MAX_SCRIPT_ZIP (64u * 1024 * 1024)

static void decrypt(uint8_t *p, size_t n, uint32_t key, uint64_t pos) {
    for (size_t i = 0; i < n; i++, pos++)
        p[i] ^= (uint8_t)(key >> (8 * (pos & 3))) ^ (uint8_t)pos;
}

static uint32_t u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t u64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

static int contains(const uint8_t *data, size_t n, const char *needle) {
    size_t len = strlen(needle);
    for (size_t i = 0; i + len <= n; i++)
        if (data[i] == (uint8_t)needle[0] && !memcmp(data + i, needle, len)) return 1;
    return 0;
}

static int fail(const char *what) {
    fprintf(stderr, "error: %s\n", what);
    return 1;
}

int main(int argc, char **argv) {
    if (argc != 3) return fail("usage: extract_scripts <ze2_data_en_us.bin> <output folder>");
    FILE *in = fopen(argv[1], "rb");
    if (!in) return fail("cannot open the game data");

    uint8_t head[32];
    if (fread(head, 1, 32, in) != 32) return fail("file too short");
    decrypt(head, 32, VLR_KEY, 0);
    if (memcmp(head, "bin.", 4)) return fail("not Virtue's Last Reward game data");
    uint32_t names = u32(head + 8);
    uint64_t data = u64(head + 12);
    if (data <= names || data > 256u * 1024 * 1024) return fail("unexpected layout");

    size_t meta_size = (size_t)(data - names);
    uint8_t *meta = malloc(meta_size);
    if (!meta || _fseeki64(in, names, SEEK_SET) || fread(meta, 1, meta_size, in) != meta_size)
        return fail("cannot read the file table");
    decrypt(meta, meta_size, VLR_KEY, names);
    uint32_t list_size = u32(meta), count = u32(meta + 4);
    if ((uint64_t)list_size + (uint64_t)count * 32 > meta_size) return fail("bad file table");

    int found = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = meta + list_size + (size_t)i * 32;
        uint64_t offset = u64(e), size = u64(e + 12);
        uint32_t key = u32(e + 8);
        uint8_t magic[4];
        if (size < 4 || _fseeki64(in, (int64_t)(data + offset), SEEK_SET) || fread(magic, 1, 4, in) != 4) continue;
        decrypt(magic, 4, key, 0);
        if (memcmp(magic, "PK\3\4", 4) || size > MAX_SCRIPT_ZIP) continue;

        uint8_t *buf = malloc((size_t)size);
        if (!buf) return fail("out of memory");
        _fseeki64(in, (int64_t)(data + offset), SEEK_SET);
        if (fread(buf, 1, (size_t)size, in) != size) return fail("short read");
        decrypt(buf, (size_t)size, key, 0);
        if (contains(buf, (size_t)size, ".lua")) {
            char path[1024];
            snprintf(path, sizeof path, "%s\\scripts_%u.zip", argv[2], i);
            FILE *out = fopen(path, "wb");
            if (!out || fwrite(buf, 1, (size_t)size, out) != size || fclose(out)) return fail("cannot write output");
            printf("%s  %llu bytes\n", path, (unsigned long long)size);
            found++;
        }
        free(buf);
    }
    printf("%u files checked, %d script archives copied\n", count, found);
    return found ? 0 : fail("no script archive found");
}
