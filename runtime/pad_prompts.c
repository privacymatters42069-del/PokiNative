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
    uint32_t brti[MAX_TEXTURES], sheet[MAX_TEXTURES], sheet_len[MAX_TEXTURES];   // each texture's BRTI block and sheet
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
        f->brti[f->ntex] = (uint32_t)(base + brti), f->sheet[f->ntex] = (uint32_t)base;
        f->sheet_len[f->ntex] = (uint32_t)n;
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

// 1 when texture t of the sheets is named like the prompt name at `at`, but with this letter.
static int named(const uint8_t *b, const Found *f, int t, uint32_t at, uint32_t len, uint8_t letter) {
    const uint8_t *s = b + f->tex[t];
    return f->tex_len[t] == len && !memcmp(s, b + at, LETTER) && s[LETTER] == letter &&
           !memcmp(s + LETTER + 1, b + at + LETTER + 1, len - LETTER - 1);
}

static int has_partner(const uint8_t *b, const Found *f, uint32_t at, uint32_t len) {
    for (int t = 0; t < f->ntex; t++)
        if (named(b, f, t, at, len, partner(b[at + LETTER]))) return 1;
    return 0;
}

// ---- pixels: a prompt texture without its partner in the archive gets the partner's letter drawn into it.
// The game's prompt images are BC4 ("^s": the letter cut out of a white disc) or BC5 ("^t": the letter in the first
// channel, the disc in the second), one mip level, block-linear (rows of 64x8 byte GOBs, 1 << gobs high).
#define FMT_BC4 0x1d01
#define FMT_BC5 0x1e01
#define MAX_SIDE 64   // of a texture that is redrawn

typedef struct { uint32_t w, h, format, gobs, size; uint64_t data; } Image;

// Texture t's image, when it is one of the kind above and lies inside its sheet.
static int image_of(const uint8_t *b, const Found *f, int t, Image *im) {
    const uint8_t *s = b + f->sheet[t], *r = b + f->brti[t];
    uint64_t n = f->sheet_len[t], brti = f->brti[t] - f->sheet[t];
    if (n - brti < 0x78) return 0;
    // tile mode 0 (block-linear), 1 mip level, 1 sample; depth 1, 1 layer
    if (rd16(r, 0x12) || rd16(r, 0x16) != 1 || rd32(r, 0x18) != 1 || rd32(r, 0x2C) != 1 || rd32(r, 0x30) != 1) return 0;
    im->format = rd32(r, 0x1C), im->w = rd32(r, 0x24), im->h = rd32(r, 0x28), im->gobs = rd32(r, 0x34);
    im->size = rd32(r, 0x50);
    if ((im->format != FMT_BC4 && im->format != FMT_BC5) || !im->w || !im->h || im->w > MAX_SIDE ||
        im->h > PAD_PROMPTS_ICON_H || im->gobs > 5)
        return 0;
    uint64_t mips = rd64(r, 0x70);   // the offsets of its mip levels
    if (mips > n || n - mips < 8) return 0;
    uint64_t data = rd64(s, mips);
    if (data > n || n - data < im->size) return 0;
    uint32_t row = (im->w + 3) / 4 * (im->format == FMT_BC4 ? 8 : 16), lines = 8u << im->gobs;
    uint32_t need = (row + 63) / 64 * 64 * (((im->h + 3) / 4 + lines - 1) / lines * lines);
    if (im->size < need) return 0;
    im->data = f->sheet[t] + data;
    return 1;
}

// Offset of byte column x, block row y of a block-linear image.
static uint32_t tiled(const Image *im, uint32_t x, uint32_t y) {
    uint32_t row = ((im->w + 3) / 4 * (im->format == FMT_BC4 ? 8 : 16) + 63) / 64, lines = 8u << im->gobs;
    uint32_t gob = (y / lines * row + x / 64) * (lines / 8) + y % lines / 8;
    return gob * 512 + ((x & 0x20) << 3 | (y & 6) << 5 | (x & 0x10) << 1 | (y & 1) << 4 | (x & 0xF));
}

static void bc4_read(const uint8_t *b, uint8_t px[16]) {
    int a = b[0], c = b[1], pal[8] = {a, c, 0, 0, 0, 0, 0, 255};
    for (int i = 1; i < (a > c ? 7 : 5); i++) pal[i + 1] = a > c ? (a * (7 - i) + c * i) / 7 : (a * (5 - i) + c * i) / 5;
    uint64_t bits = rd64(b, 0) >> 16;
    for (int i = 0; i < 16; i++) px[i] = (uint8_t)pal[bits >> 3 * i & 7];
}

static void bc4_write(uint8_t *b, const uint8_t px[16]) {
    int hi = 0, lo = 255;
    for (int i = 0; i < 16; i++) hi = px[i] > hi ? px[i] : hi, lo = px[i] < lo ? px[i] : lo;
    uint64_t bits = 0;
    for (int i = 0; i < 16 && hi > lo; i++) {
        int k = ((hi - px[i]) * 7 + (hi - lo) / 2) / (hi - lo);   // 0: hi .. 7: lo
        bits |= (uint64_t)(k == 0 ? 0 : k == 7 ? 1 : k + 1) << 3 * i;
    }
    bits = bits << 16 | (uint64_t)lo << 8 | (uint64_t)hi;
    for (int i = 0; i < 8; i++) b[i] = (uint8_t)(bits >> 8 * i);
}

static int letter_index(uint8_t c) { return c == 'a' ? 0 : c == 'b' ? 1 : c == 'x' ? 2 : 3; }

int pad_prompts_icons(const uint8_t *b, uint64_t n, PadPromptsIcons *icons) {
    static const char name[] = PREFIX "a_52px_00^t";
    Found f;
    PadPromptsResult own;
    f.n = f.ntex = 0, f.res = &own;
    memset(&own, 0, sizeof own);
    if (!b || n > UINT32_MAX || archive(b, 0, n, 0, &f) < 0) return 0;
    int have = 0;
    for (int t = 0; t < f.ntex; t++) {
        const uint8_t *s = b + f.tex[t];
        Image im;
        if (f.tex_len[t] != sizeof name - 1 || memcmp(s, name, LETTER) || !partner(s[LETTER]) ||
            memcmp(s + LETTER + 1, name + LETTER + 1, sizeof name - 1 - LETTER - 1))
            continue;
        if (!image_of(b, &f, t, &im) || im.format != FMT_BC5 || im.w != PAD_PROMPTS_ICON_W ||
            im.h != PAD_PROMPTS_ICON_H || im.size != PAD_PROMPTS_ICON_SIZE)
            return 0;
        int l = letter_index(s[LETTER]);
        icons->gobs = im.gobs;
        memcpy(icons->data[l], b + im.data, im.size);
        for (uint32_t y = 0; y < im.h; y += 4)
            for (uint32_t x = 0; x < im.w; x += 4) {
                const uint8_t *block = b + im.data + tiled(&im, x * 4, y / 4);
                uint8_t letter[16], disc[16];
                bc4_read(block, letter), bc4_read(block + 8, disc);
                for (uint32_t i = 0; i < 16; i++)
                    if (x + i % 4 < im.w && y + i / 4 < im.h)
                        icons->px[l][(y + i / 4) * im.w + x + i % 4] = (uint8_t)(letter[i] * disc[i] / 255);
            }
        have |= 1 << l;
    }
    return have == 15;
}

// Pixel (x, y) of letter l drawn side pixels wide: the disc and its margin take 53 pixels of the 52x70 image, whose
// middle is (26, 35), in every size the game has (32, 40). Bilinear, in 1/256 pixels.
static uint8_t letter_at(const PadPromptsIcons *icons, int l, int side, int x, int y) {
    int u = (2 * x + 1 - side) * 53 * 128 / side + 26 * 256 - 128, v = (2 * y + 1 - side) * 53 * 128 / side + 35 * 256 - 128;
    int umax = (PAD_PROMPTS_ICON_W - 1) * 256 - 1, vmax = (PAD_PROMPTS_ICON_H - 1) * 256 - 1;
    u = u < 0 ? 0 : u > umax ? umax : u, v = v < 0 ? 0 : v > vmax ? vmax : v;
    const uint8_t *p = icons->px[l] + v / 256 * PAD_PROMPTS_ICON_W + u / 256, *q = p + PAD_PROMPTS_ICON_W;
    int fu = u & 255, fv = v & 255;
    return (uint8_t)(((p[0] * (256 - fu) + p[1] * fu) * (256 - fv) + (q[0] * (256 - fu) + q[1] * fu) * fv) >> 16);
}

// Can texture t, which shows letter l, be redrawn: it is the game's own image of that letter, exactly (the size kept
// in icons) or closely (a square one: a mean difference up to 10 of 255 from letter l drawn that size; the game's own
// differ by 3 to 4, another letter by 17 or more). Anything else, such as a mod's own art, is not touched.
static int can_redraw(const uint8_t *b, const PadPromptsIcons *icons, const Image *im, int l) {
    if (im->format == FMT_BC5)
        return im->w == PAD_PROMPTS_ICON_W && im->h == PAD_PROMPTS_ICON_H && im->size == PAD_PROMPTS_ICON_SIZE &&
               im->gobs == icons->gobs && !memcmp(b + im->data, icons->data[l], im->size);
    if (im->w != im->h || im->w < 16 || im->w % 4) return 0;
    uint32_t diff = 0;
    for (uint32_t y = 0; y < im->h; y += 4)
        for (uint32_t x = 0; x < im->w; x += 4) {
            uint8_t px[16];
            bc4_read(b + im->data + tiled(im, x * 2, y / 4), px);
            for (uint32_t i = 0; i < 16; i++) {
                int d = px[i] - letter_at(icons, l, (int)im->w, (int)(x + i % 4), (int)(y + i / 4));
                diff += (uint32_t)(d < 0 ? -d : d);
            }
        }
    return diff <= 10 * im->w * im->h;
}

static void redraw(uint8_t *b, const PadPromptsIcons *icons, const Image *im, int l) {
    if (im->format == FMT_BC5) {
        memcpy(b + im->data, icons->data[l], im->size);
        return;
    }
    for (uint32_t y = 0; y < im->h; y += 4)
        for (uint32_t x = 0; x < im->w; x += 4) {
            uint8_t px[16];
            for (uint32_t i = 0; i < 16; i++)
                px[i] = letter_at(icons, l, (int)im->w, (int)(x + i % 4), (int)(y + i / 4));
            bc4_write(b + im->data + tiled(im, x * 2, y / 4), px);
        }
}

// For the prompt name at `at`, whose partner the archive lacks: every texture of that name redrawn with the partner's
// letter (apply 1) or checked (apply 0). The number of textures, 0 when there is none or one can't be redrawn.
static int redraw_all(uint8_t *b, const Found *f, const PadPromptsIcons *icons, uint32_t at, uint32_t len, int apply) {
    int count = 0;
    uint8_t letter = b[at + LETTER];
    for (int t = 0; icons && t < f->ntex; t++) {
        Image im;
        if (!named(b, f, t, at, len, letter)) continue;
        if (!image_of(b, f, t, &im) || (!apply && !can_redraw(b, icons, &im, letter_index(letter)))) return 0;
        if (apply) redraw(b, icons, &im, letter_index(partner(letter)));
        count++;
    }
    return count;
}

int pad_prompts_rename(uint8_t *b, uint64_t n, int apply, const PadPromptsIcons *icons, PadPromptsResult *res) {
    Found f;
    f.n = f.ntex = 0;
    PadPromptsResult own;
    f.res = res ? res : &own;
    memset(f.res, 0, sizeof *f.res);
    if (!b || n > UINT32_MAX || archive(b, 0, n, 0, &f) < 0) return -1;
    uint8_t alone[MAX_NAMES];   // names whose partner the archive lacks: their texture is redrawn instead
    for (int i = 0; i < f.n; i++) {
        alone[i] = !has_partner(b, &f, f.at[i], f.len[i]);
        if (alone[i] && !redraw_all(b, &f, icons, f.at[i], f.len[i], 0)) {
            size_t k = 0;
            for (; k + 1 < sizeof f.res->missing && k < f.len[i]; k++) {
                uint8_t c = b[f.at[i] + k];
                f.res->missing[k] = c >= 32 && c < 127 ? (char)c : '?';
            }
            f.res->missing[k] = 0;
            if (k > LETTER) f.res->missing[LETTER] = (char)partner(b[f.at[i] + LETTER]);
            f.res->redrawn = 0;
            return -2;
        }
        f.res->redrawn += alone[i];
    }
    for (int i = 0; apply && i < f.n; i++) {
        if (alone[i]) redraw_all(b, &f, icons, f.at[i], f.len[i], 1);
        else b[f.at[i] + LETTER] = partner(b[f.at[i] + LETTER]);
    }
    return f.n;
}
