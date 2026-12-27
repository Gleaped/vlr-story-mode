// Copies the game's Lua scripts out of ze2_data_en_us.bin: zip archives are saved
// whole, loose scripts and those in PACK archives go into room_scripts.tar, and inventory.txt
// lists every file.
// Usage: extract_scripts <ze2_data_en_us.bin> <existing output folder>
// Opens the game data read-only. Development aid: the output is game content,
// so keep it private.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VLR_KEY 0x1D153C0Au
#define MAX_SCRIPT_ZIP (64u * 1024 * 1024)
#define MAX_PACK (1024u * 1024 * 1024)

static FILE *tar, *inventory;
static int packed_scripts, bad_entries;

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

// PACK entries use FastLZ level 1 after a u32 uncompressed size. NULL if damaged.
static uint8_t *unpack(const uint8_t *in, size_t n, size_t *out_size) {
    if (n < 5) return NULL;
    size_t size = u32(in), ip = 4, op = 0;
    if (size > MAX_PACK) return NULL;
    uint8_t *out = malloc(size + 1);
    if (!out) return NULL;
    while (ip < n) {
        size_t ctrl = in[ip++];
        if (ctrl < 32) {
            size_t len = ctrl + 1;
            if (len > n - ip || len > size - op) goto bad;
            memcpy(out + op, in + ip, len);
            ip += len;
            op += len;
        } else {
            size_t len = ctrl >> 5, back = (ctrl & 31) << 8;
            if (len == 7) {
                if (ip >= n) goto bad;
                len += in[ip++];
            }
            if (ip >= n) goto bad;
            back += in[ip++] + 1u;
            len += 2;
            if (back > op || len > size - op) goto bad;
            for (; len; len--, op++) out[op] = out[op - back];
        }
    }
    if (op != size) goto bad;
    *out_size = size;
    return out;
bad:
    free(out);
    return NULL;
}

static int add_to_tar(const char *name, const uint8_t *data, size_t size) {
    static const uint8_t zero[512];
    char h[512] = {0};
    unsigned sum = 0;
    snprintf(h, 100, "%05d_%.90s", packed_scripts, name);
    for (char *c = h; *c; c++)
        if (*c == '/' || *c == '\\' || *c == ':') *c = '_';
    strcpy(h + 100, "0000644");
    strcpy(h + 108, "0000000");
    strcpy(h + 116, "0000000");
    snprintf(h + 124, 12, "%011o", (unsigned)size);
    strcpy(h + 136, "00000000000");
    memset(h + 148, ' ', 8);
    h[156] = '0';
    memcpy(h + 257, "ustar\00000", 8);
    for (int i = 0; i < 512; i++) sum += (uint8_t)h[i];
    snprintf(h + 148, 8, "%06o", sum);
    size_t pad = (512 - size % 512) % 512;
    packed_scripts++;
    return fwrite(h, 1, 512, tar) == 512 && fwrite(data, 1, size, tar) == size && fwrite(zero, 1, pad, tar) == pad;
}

// Lists the archive and saves the scripts in it. Returns 0 only if writing fails.
static int read_pack(const uint8_t *p, size_t n, const char *path, int depth) {
    if (n < 12) return 1;
    size_t data = u32(p + 4), at = 12;
    uint32_t count = u32(p + 8);
    if (data > n) { bad_entries++; return 1; }
    for (uint32_t i = 0; i < count; i++) {
        if (at + 6 > data || at + 6 + p[at + 5] > data) { bad_entries++; return 1; }
        size_t size = u32(p + at), name_len = p[at + 5];
        int packed = p[at + 4];
        char name[1024];
        snprintf(name, sizeof name, "%s/%.*s", path, (int)name_len, (const char *)p + at + 6);
        at += 6 + name_len;
        if (size > n - data) { bad_entries++; return 1; }
        const uint8_t *body = p + data, *start = body + (packed ? 5 : 0);
        data += size;

        // A compressed entry starts with literal bytes, so its type shows without unpacking.
        int known = size >= (packed ? 9u : 4u);
        int lua = known && !memcmp(start, "\x1bLua", 4), nested = known && !memcmp(start, "PACK", 4);
        size_t dot = strlen(name);
        if (dot > 4 && !strcmp(name + dot - 4, ".lua")) lua = 1;
        fprintf(inventory, "%s\t%llu\t%s\n", name, (unsigned long long)size, packed ? "packed" : "plain");
        if (!lua && !(nested && depth < 4)) continue;

        size_t full = size;
        uint8_t *copy = packed ? unpack(body, size, &full) : NULL;
        if (packed && !copy) { bad_entries++; continue; }
        const uint8_t *content = packed ? copy : body;
        const char *base = strrchr(name, '/') + 1;
        int ok = lua ? add_to_tar(base, content, full) : read_pack(content, full, name, depth + 1);
        free(copy);
        if (!ok) return 0;
    }
    return 1;
}

static FILE *create(const char *folder, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s\\%s", folder, name);
    return fopen(path, "wb");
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

    tar = create(argv[2], "room_scripts.tar");
    inventory = create(argv[2], "inventory.txt");
    if (!tar || !inventory) return fail("cannot create the output files");

    int found = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = meta + list_size + (size_t)i * 32;
        uint64_t offset = u64(e), size = u64(e + 12);
        uint32_t key = u32(e + 8);
        uint8_t magic[4];
        if (size < 4 || _fseeki64(in, (int64_t)(data + offset), SEEK_SET) || fread(magic, 1, 4, in) != 4) continue;
        decrypt(magic, 4, key, 0);
        int pack = !memcmp(magic, "PACK", 4), zip = !memcmp(magic, "PK\3\4", 4), lua = !memcmp(magic, "\x1bLua", 4);
        fprintf(inventory, "%u\t%llu\t%02x%02x%02x%02x\n", i, (unsigned long long)size, magic[0], magic[1], magic[2], magic[3]);
        if (!(pack && size <= MAX_PACK) && !((zip || lua) && size <= MAX_SCRIPT_ZIP)) continue;

        uint8_t *buf = malloc((size_t)size);
        if (!buf) { bad_entries++; continue; }
        _fseeki64(in, (int64_t)(data + offset), SEEK_SET);
        if (fread(buf, 1, (size_t)size, in) != size) return fail("short read");
        decrypt(buf, (size_t)size, key, 0);
        if (pack) {
            char name[16];
            snprintf(name, sizeof name, "%u", i);
            if (!read_pack(buf, (size_t)size, name, 0)) return fail("cannot write output");
        } else if (lua) {
            char name[16];
            snprintf(name, sizeof name, "%u.lua", i);
            if (!add_to_tar(name, buf, (size_t)size)) return fail("cannot write output");
        } else if (contains(buf, (size_t)size, ".lua")) {
            char path[1024];
            snprintf(path, sizeof path, "%s\\scripts_%u.zip", argv[2], i);
            FILE *out = fopen(path, "wb");
            if (!out || fwrite(buf, 1, (size_t)size, out) != size || fclose(out)) return fail("cannot write output");
            printf("%s  %llu bytes\n", path, (unsigned long long)size);
            found++;
        }
        free(buf);
    }
    static const uint8_t end[1024];
    if (fwrite(end, 1, sizeof end, tar) != sizeof end || fclose(tar) || fclose(inventory)) return fail("cannot write output");
    printf("%u files checked, %d script archives and %d other scripts copied, %d damaged entries\n",
           count, found, packed_scripts, bad_entries);
    return found || packed_scripts ? 0 : fail("no script archive found");
}
