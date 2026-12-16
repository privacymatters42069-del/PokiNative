// PokiNative: button prompts that follow the letters printed on the controller (pad_prompts.h).
#include "pad_prompts.h"
#include "input.h"
#include "input_map.h"
#include <string.h>
#include <strings.h>

int pad_prompts_style(const char *value) {
    if (value && !strcasecmp(value, "nintendo")) return PAD_PROMPTS_NINTENDO;
    if (value && !strcasecmp(value, "xbox")) return PAD_PROMPTS_XBOX;
    return PAD_PROMPTS_AUTO;
}

int pad_prompts_swap(int style, int layout, int a_label) {
    if (style == PAD_PROMPTS_NINTENDO) return 0;
    if (style == PAD_PROMPTS_XBOX) return layout != PAD_LAYOUT_XBOX;
    return a_label == PAD_LABEL_B;
}

#define MAX_NAMES 512   // prompt names in one archive; more is not a UI archive of this game
#define MAX_DEPTH 4     // archives inside archives

typedef struct {
    uint64_t at[MAX_NAMES];   // offsets of the letters to swap
    int n;
    char *name;               // the first layout's path in the archive, for the log
    int cap;
} Found;

static uint16_t rd16(const uint8_t *b, uint64_t at) { return (uint16_t)(b[at] | b[at + 1] << 8); }
static uint32_t rd32(const uint8_t *b, uint64_t at) {
    return (uint32_t)b[at] | (uint32_t)b[at + 1] << 8 | (uint32_t)b[at + 2] << 16 | (uint32_t)b[at + 3] << 24;
}

// The name at b[at] inside [at, end): 0 when it is not a prompt texture, 1 (letter noted) when it is, -1 for a name
// that runs past the list.
static int name_at(const uint8_t *b, uint64_t base, uint64_t at, uint64_t end, Found *f) {
    static const char prefix[] = "icon_key_";
    uint64_t len = 0;
    while (at + len < end && b[at + len]) len++;
    if (at + len >= end) return -1;
    const uint64_t p = sizeof prefix - 1;
    if (len < p + 2 || memcmp(b + at, prefix, p) || b[at + p + 1] != '_') return 0;
    uint8_t c = b[at + p];
    if (c != 'a' && c != 'b' && c != 'x' && c != 'y') return 0;
    for (int i = 0; i < f->n; i++)
        if (f->at[i] == base + at + p) return 1;   // two offsets to one name: swapped once
    if (f->n == MAX_NAMES) return -1;
    f->at[f->n++] = base + at + p;
    return 1;
}

// A list of count u32 offsets at table, each from table, to names that must lie inside [table, end).
static int name_list(const uint8_t *b, uint64_t base, uint64_t table, uint64_t count, uint64_t end, Found *f) {
    if (table + 4 * count > end) return -1;
    for (uint64_t i = 0; i < count; i++) {
        uint64_t at = table + rd32(b, table + 4 * i);
        if (at < table + 4 * count || at >= end || name_at(b, base, at, end, f) < 0) return -1;
    }
    return 0;
}

// A FLYT or FLAN file (n bytes at b, which is base bytes into the archive): its txl1 or pai1 names.
static int layout_file(const uint8_t *b, uint64_t base, uint64_t n, int flan, Found *f) {
    if (n < 0x14 || rd16(b, 4) != 0xFEFF) return -1;
    uint64_t off = rd16(b, 6), count = rd16(b, 0x10);
    for (uint64_t i = 0; i < count; i++) {
        if (off + 8 > n) return -1;
        uint64_t size = rd32(b, off + 4), end = off + size;
        if (size < 8 || end > n) return -1;
        if (!flan && !memcmp(b + off, "txl1", 4)) {
            if (size < 12 || name_list(b, base, off + 12, rd16(b, off + 8), end, f) < 0) return -1;
        } else if (flan && !memcmp(b + off, "pai1", 4)) {
            if (size < 0x14 || name_list(b, base, off + 0x14, rd16(b, off + 0x0C), end, f) < 0) return -1;
        }
        off = end;
    }
    return 0;
}

static int archive(const uint8_t *b, uint64_t base, uint64_t n, int depth, Found *f) {
    if (n < 0x14 || memcmp(b, "SARC", 4) || rd16(b, 6) != 0xFEFF) return -1;
    uint64_t sfat = rd16(b, 4), data = rd32(b, 0x0C);
    if (sfat + 8 > n || memcmp(b + sfat, "SFAT", 4) || data > n) return -1;
    uint64_t nodes = sfat + rd16(b, sfat + 4), count = rd16(b, sfat + 6), sfnt = nodes + 16 * count;
    if (sfnt > n) return -1;
    uint64_t names = sfnt + 8 <= n && !memcmp(b + sfnt, "SFNT", 4) ? sfnt + rd16(b, sfnt + 4) : n;
    for (uint64_t i = 0; i < count; i++) {
        uint64_t start = data + rd32(b, nodes + 16 * i + 8), end = data + rd32(b, nodes + 16 * i + 12);
        if (start > end || end > n) return -1;
        const uint8_t *p = b + start;
        uint64_t len = end - start;
        int r = 0;
        if (len >= 4 && !memcmp(p, "SARC", 4)) r = depth < MAX_DEPTH ? archive(p, base + start, len, depth + 1, f) : -1;
        else if (len >= 4 && !memcmp(p, "FLYT", 4)) {
            r = layout_file(p, base + start, len, 0, f);
            uint32_t attr = rd32(b, nodes + 16 * i + 4);
            uint64_t at = names + 4 * (uint64_t)(attr & 0xFFFF);
            if (f->name && !f->name[0] && attr >> 24 && at < start)   // names come before the data
                for (int k = 0; k + 1 < f->cap && at + k < start && b[at + k] >= 32 && b[at + k] < 127; k++)
                    f->name[k] = (char)b[at + k], f->name[k + 1] = 0;
        } else if (len >= 4 && !memcmp(p, "FLAN", 4)) r = layout_file(p, base + start, len, 1, f);
        if (r < 0) return -1;
    }
    return 0;
}

int pad_prompts_rename(uint8_t *b, uint64_t n, int apply, char *name, int cap) {
    static const uint8_t other[256] = {['a'] = 'b', ['b'] = 'a', ['x'] = 'y', ['y'] = 'x'};
    Found f;
    f.n = 0, f.name = name && cap > 0 ? name : NULL, f.cap = cap;
    if (f.name) f.name[0] = 0;
    if (!b || archive(b, 0, n, 0, &f) < 0) return -1;
    if (apply)
        for (int i = 0; i < f.n; i++) b[f.at[i]] = other[b[f.at[i]]];
    return f.n;
}
