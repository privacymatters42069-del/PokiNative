// PokiNative: button prompts that follow the letters printed on the controller (pad_prompts.h).
#include "pad_prompts.h"
#include "input.h"
#include "input_map.h"
#include <string.h>

static int same_word(const char *a, const char *b) {   // ASCII, any case
    for (; *a && *b; a++, b++)
        if ((*a | 0x20) != (*b | 0x20)) return 0;
    return !*a && !*b;
}

int pad_prompts_style(const char *value) {
    if (value && same_word(value, "auto")) return PAD_PROMPTS_AUTO;
    if (value && same_word(value, "xbox")) return PAD_PROMPTS_XBOX;
    return PAD_PROMPTS_NINTENDO;
}

int pad_prompts_swap(int style, int layout, int a_label) {
    if (style == PAD_PROMPTS_NINTENDO) return 0;
    if (style == PAD_PROMPTS_XBOX) return layout != PAD_LAYOUT_XBOX;
    return a_label == PAD_LABEL_B;
}

int pad_prompts_decide(int style, int present, int layout, int south, int east) {
    if (style == PAD_PROMPTS_NINTENDO || !present) return 0;
    if (layout != PAD_LAYOUT_NINTENDO && layout != PAD_LAYOUT_XBOX) return -1;
    return pad_prompts_swap(style, layout, layout == PAD_LAYOUT_XBOX ? south : east);
}

#define MAX_NAMES 256      // prompt names in one archive; more is not a UI archive of this game
#define MAX_TEXTURES 1024  // texture names in its image sheets
#define MAX_DEPTH 4        // archives inside archives
#define PREFIX "icon_key_"
#define LETTER (sizeof PREFIX - 1)   // where the letter is in a prompt name

typedef struct {
    uint32_t at[MAX_NAMES], len[MAX_NAMES];   // prompt names in the lists: start and length
    uint32_t tex[MAX_TEXTURES], tex_len[MAX_TEXTURES];   // texture names in the image sheets
    int n, ntex;
    PadPromptsResult *res;
} Found;

static uint16_t rd16(const uint8_t *b, uint64_t at) { return (uint16_t)(b[at] | b[at + 1] << 8); }
static uint32_t rd32(const uint8_t *b, uint64_t at) {
    return (uint32_t)b[at] | (uint32_t)b[at + 1] << 8 | (uint32_t)b[at + 2] << 16 | (uint32_t)b[at + 3] << 24;
}
static uint64_t rd64(const uint8_t *b, uint64_t at) { return rd32(b, at) | (uint64_t)rd32(b, at + 4) << 32; }

static uint8_t partner(uint8_t c) { return c == 'a' ? 'b' : c == 'b' ? 'a' : c == 'x' ? 'y' : c == 'y' ? 'x' : 0; }

// The name at b[at] inside [at, end) (base: where b is in the archive): 0 when it is not a prompt texture, 1 (noted)
// when it is, -1 for a name that runs past the list or too many names.
static int name_at(const uint8_t *b, uint64_t base, uint64_t at, uint64_t end, Found *f) {
    uint64_t len = 0;
    while (at + len < end && b[at + len]) len++;
    if (at + len >= end) return -1;
    if (len < LETTER + 2 || memcmp(b + at, PREFIX, LETTER) || !partner(b[at + LETTER]) || b[at + LETTER + 1] != '_')
        return 0;
    for (int i = 0; i < f->n; i++)
        if (f->at[i] == base + at) return 1;   // two offsets to one name: swapped once
    if (f->n == MAX_NAMES) return -1;
    f->at[f->n] = (uint32_t)(base + at), f->len[f->n++] = (uint32_t)len;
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

// A BNTX image sheet: the names of its textures. Header 0x20 bytes, then "NX  ": u32 count, u64 offset of the array of
// u64 offsets to each texture's BRTI block; a BRTI has the u64 offset of its name (u16 length, then the characters)
// at +0x60.
static int image_sheet(const uint8_t *b, uint64_t base, uint64_t n, Found *f) {
    if (n < 0x30 || rd16(b, 0x0C) != 0xFEFF || memcmp(b + 0x20, "NX  ", 4)) return -1;
    uint64_t count = rd32(b, 0x24), info = rd64(b, 0x28);
    if (info > n || count > (n - info) / 8) return -1;
    for (uint64_t i = 0; i < count; i++) {
        uint64_t brti = rd64(b, info + 8 * i);
        if (brti > n || n - brti < 0x68 || memcmp(b + brti, "BRTI", 4)) return -1;
        uint64_t name = rd64(b, brti + 0x60);
        if (name > n || n - name < 2 || rd16(b, name) > n - name - 2) return -1;
        if (f->ntex == MAX_TEXTURES) return -1;
        f->tex[f->ntex] = (uint32_t)(base + name + 2), f->tex_len[f->ntex++] = rd16(b, name);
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
        else if (len >= 4 && !memcmp(p, "BNTX", 4)) r = image_sheet(p, base + start, len, f);
        else if (len >= 4 && !memcmp(p, "FLAN", 4)) r = layout_file(p, base + start, len, 1, f);
        else if (len >= 4 && !memcmp(p, "FLYT", 4)) {
            r = layout_file(p, base + start, len, 0, f);
            uint32_t attr = rd32(b, nodes + 16 * i + 4);
            uint64_t at = names + 4 * (uint64_t)(attr & 0xFFFF);
            char *out = f->res->layout;
            if (!out[0] && attr >> 24 && at < start)   // names come before the data
                for (size_t k = 0; k + 1 < sizeof f->res->layout && at + k < start && b[at + k] >= 32 && b[at + k] < 127;
                     k++)
                    out[k] = (char)b[at + k], out[k + 1] = 0;
        }
        if (r < 0) return -1;
    }
    return 0;
}

// 1 when an image sheet of the archive has a texture named like the prompt name at `at` with the other letter.
static int has_partner(const uint8_t *b, const Found *f, uint32_t at, uint32_t len) {
    for (int t = 0; t < f->ntex; t++) {
        const uint8_t *s = b + f->tex[t];
        if (f->tex_len[t] == len && !memcmp(s, b + at, LETTER) && s[LETTER] == partner(b[at + LETTER]) &&
            !memcmp(s + LETTER + 1, b + at + LETTER + 1, len - LETTER - 1))
            return 1;
    }
    return 0;
}

int pad_prompts_rename(uint8_t *b, uint64_t n, int apply, PadPromptsResult *res) {
    Found f;
    f.n = f.ntex = 0;
    PadPromptsResult own;
    f.res = res ? res : &own;
    memset(f.res, 0, sizeof *f.res);
    if (!b || n > UINT32_MAX || archive(b, 0, n, 0, &f) < 0) return -1;
    for (int i = 0; i < f.n; i++)
        if (!has_partner(b, &f, f.at[i], f.len[i])) {
            size_t k = 0;
            for (; k + 1 < sizeof f.res->missing && k < f.len[i]; k++) {
                uint8_t c = b[f.at[i] + k];
                f.res->missing[k] = c >= 32 && c < 127 ? (char)c : '?';
            }
            f.res->missing[k] = 0;
            if (k > LETTER) f.res->missing[LETTER] = (char)partner(b[f.at[i] + LETTER]);
            return -2;
        }
    if (apply)
        for (int i = 0; i < f.n; i++) b[f.at[i] + LETTER] = partner(b[f.at[i] + LETTER]);
    return f.n;
}
