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
#define MAX_REDRAWN 64     // textures of one archive that are redrawn
#define PREFIX "icon_key_"
#define LETTER (sizeof PREFIX - 1)   // where the letter is in a prompt name

typedef struct { uint32_t w, h, format, gobs, size; uint64_t data; } Image;

typedef struct {
    uint32_t at[MAX_NAMES], len[MAX_NAMES];   // prompt names in the lists: start and length
    uint32_t tex[MAX_TEXTURES], tex_len[MAX_TEXTURES];   // texture names in the image sheets
    uint32_t brti[MAX_TEXTURES], sheet[MAX_TEXTURES], sheet_len[MAX_TEXTURES];   // each texture's BRTI block and sheet
    int n, ntex;
    Image image[MAX_REDRAWN];   // the images to redraw, checked before anything is changed: of texture image_tex, which
    int image_tex[MAX_REDRAWN], nimage;   // shows letter image_letter (letter_index)
    uint8_t image_letter[MAX_REDRAWN];
    PadPromptsResult *res;
} Found;

static uint16_t rd16(const uint8_t *b, uint64_t at) { return (uint16_t)(b[at] | b[at + 1] << 8); }
static uint32_t rd32(const uint8_t *b, uint64_t at) {
    return (uint32_t)b[at] | (uint32_t)b[at + 1] << 8 | (uint32_t)b[at + 2] << 16 | (uint32_t)b[at + 3] << 24;
}
static uint64_t rd64(const uint8_t *b, uint64_t at) { return rd32(b, at) | (uint64_t)rd32(b, at + 4) << 32; }

static uint8_t partner(uint8_t c) { return c == 'a' ? 'b' : c == 'b' ? 'a' : c == 'x' ? 'y' : c == 'y' ? 'x' : 0; }

// 1 when len bytes at `at` of the archive share a byte with an image that is redrawn, other than texture t's own.
static int redrawn_at(const Found *f, uint64_t at, uint64_t len, int t) {
    for (int i = 0; i < f->nimage; i++)
        if (f->image_tex[i] != t && at < f->image[i].data + f->image[i].size && f->image[i].data < at + len) return 1;
    return 0;
}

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

// Where the pixels of the texture whose BRTI is at brti are in its sheet (n bytes at s), all levels and layers.
static int pixels_of(const uint8_t *s, uint64_t n, uint64_t brti, uint64_t *data, uint32_t *size) {
    if (n - brti < 0x78) return 0;
    uint64_t mips = rd64(s, brti + 0x70);   // the offsets of its mip levels
    if (mips > n || n - mips < 8) return 0;
    *data = rd64(s, mips), *size = rd32(s, brti + 0x50);
    return *data <= n && n - *data >= *size;
}

// 1 when nothing of texture t (its BRTI, name, mip table, pixels) lies in the image of another one that is redrawn.
static int texture_clear(const uint8_t *b, uint64_t base, uint64_t n, uint64_t brti, uint64_t name, int t, const Found *f) {
    uint64_t data;
    uint32_t size;
    return pixels_of(b, n, brti, &data, &size) && !redrawn_at(f, base + data, size, t) &&
           !redrawn_at(f, base + brti, 0x78, -1) && !redrawn_at(f, base + name, 2 + (uint64_t)rd16(b, name), -1) &&
           !redrawn_at(f, base + rd64(b, brti + 0x70), 8, -1);
}

// A BNTX image sheet: the names of its textures. Header 0x20 bytes, then "NX  ": u32 count, u64 offset of the array of
// u64 offsets to each texture's BRTI block; a BRTI has the u64 offset of its name (u16 length, then the characters)
// at +0x60.
static int image_sheet(const uint8_t *b, uint64_t base, uint64_t n, Found *f) {
    if (n < 0x30 || rd16(b, 0x0C) != 0xFEFF || memcmp(b + 0x20, "NX  ", 4)) return -1;
    uint64_t count = rd32(b, 0x24), info = rd64(b, 0x28);
    if (info > n || count > (n - info) / 8) return -1;
    if (redrawn_at(f, base, 0x30, -1) || redrawn_at(f, base + info, 8 * count, -1)) return -1;
    for (uint64_t i = 0; i < count; i++) {
        uint64_t brti = rd64(b, info + 8 * i);
        if (brti > n || n - brti < 0x68 || memcmp(b + brti, "BRTI", 4)) return -1;
        uint64_t name = rd64(b, brti + 0x60);
        if (name > n || n - name < 2 || rd16(b, name) > n - name - 2) return -1;
        if (f->ntex == MAX_TEXTURES) return -1;
        if (f->nimage && !texture_clear(b, base, n, brti, name, f->ntex, f)) return -1;
        f->brti[f->ntex] = (uint32_t)(base + brti), f->sheet[f->ntex] = (uint32_t)base;
        f->sheet_len[f->ntex] = (uint32_t)n;
        f->tex[f->ntex] = (uint32_t)(base + name + 2), f->tex_len[f->ntex++] = rd16(b, name);
    }
    return 0;
}

// Collects the names and textures of an archive. With images to redraw noted (nimage), it also fails when one of them
// shares a byte with anything read here, a file that is not an image sheet, or another texture's pixels.
static int archive(const uint8_t *b, uint64_t base, uint64_t n, int depth, Found *f) {
    if (n < 0x14 || memcmp(b, "SARC", 4) || rd16(b, 6) != 0xFEFF) return -1;
    uint64_t sfat = rd16(b, 4), data = rd32(b, 0x0C);
    if (sfat + 8 > n || memcmp(b + sfat, "SFAT", 4) || data > n) return -1;
    uint64_t nodes = sfat + rd16(b, sfat + 4), count = rd16(b, sfat + 6), sfnt = nodes + 16 * count;
    if (sfnt > n) return -1;
    if (redrawn_at(f, base, 0x14, -1) || redrawn_at(f, base + sfat, sfnt + 8 - sfat, -1)) return -1;
    uint64_t names = sfnt + 8 <= n && !memcmp(b + sfnt, "SFNT", 4) ? sfnt + rd16(b, sfnt + 4) : n;
    for (uint64_t i = 0; i < count; i++) {
        uint64_t start = data + rd32(b, nodes + 16 * i + 8), end = data + rd32(b, nodes + 16 * i + 12);
        if (start > end || end > n) return -1;
        const uint8_t *p = b + start;
        uint64_t len = end - start;
        int r = 0;
        if ((len < 4 || (memcmp(p, "SARC", 4) && memcmp(p, "BNTX", 4))) && redrawn_at(f, base + start, len, -1)) return -1;
        if (len >= 4 && !memcmp(p, "SARC", 4)) r = depth < MAX_DEPTH ? archive(p, base + start, len, depth + 1, f) : -1;
        else if (len >= 4 && !memcmp(p, "BNTX", 4)) r = image_sheet(p, base + start, len, f);
        else if (len >= 4 && !memcmp(p, "FLAN", 4)) r = layout_file(p, base + start, len, 1, f);
        else if (len >= 4 && !memcmp(p, "FLYT", 4)) {
            r = layout_file(p, base + start, len, 0, f);
            uint32_t attr = rd32(b, nodes + 16 * i + 4);
            uint64_t at = names + 4 * (uint64_t)(attr & 0xFFFF);
            char *out = f->res->layout;
            if (at < start && redrawn_at(f, base + at, start - at < sizeof f->res->layout ? start - at : sizeof f->res->layout, -1))
                return -1;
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

// Texture t's image, when it is one of the kind above and lies inside its sheet.
static int image_of(const uint8_t *b, const Found *f, int t, Image *im) {
    const uint8_t *s = b + f->sheet[t], *r = b + f->brti[t];
    uint64_t n = f->sheet_len[t], brti = f->brti[t] - f->sheet[t], data;
    if (!pixels_of(s, n, brti, &data, &im->size)) return 0;
    // tile mode 0 (block-linear), 1 mip level, 1 sample; depth 1, 1 layer
    if (rd16(r, 0x12) || rd16(r, 0x16) != 1 || rd32(r, 0x18) != 1 || rd32(r, 0x2C) != 1 || rd32(r, 0x30) != 1) return 0;
    im->format = rd32(r, 0x1C), im->w = rd32(r, 0x24), im->h = rd32(r, 0x28), im->gobs = rd32(r, 0x34);
    if ((im->format != FMT_BC4 && im->format != FMT_BC5) || !im->w || !im->h || im->w > MAX_SIDE ||
        im->h > PAD_PROMPTS_ICON_H || im->gobs > 5)
        return 0;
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
    f.n = f.ntex = f.nimage = 0, f.res = &own;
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
        memcpy(b + im->data, icons->data[l], im->size < PAD_PROMPTS_ICON_SIZE ? im->size : PAD_PROMPTS_ICON_SIZE);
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

// For the prompt name at `at`, whose partner the archive lacks: notes the image of every texture of that name, to be
// redrawn with the partner's letter. 0 when there is none or one can't be redrawn.
static int redraw_note(const uint8_t *b, Found *f, const PadPromptsIcons *icons, uint32_t at, uint32_t len) {
    int count = 0, l = letter_index(b[at + LETTER]);
    for (int t = 0; icons && t < f->ntex; t++) {
        if (!named(b, f, t, at, len, b[at + LETTER])) continue;
        count++;
        int i = 0;
        while (i < f->nimage && f->image_tex[i] != t) i++;
        if (i < f->nimage) continue;   // another list has the name too
        Image im;
        if (i == MAX_REDRAWN || !image_of(b, f, t, &im) || !can_redraw(b, icons, &im, l)) return 0;
        f->image[i] = im, f->image_tex[i] = t, f->image_letter[i] = (uint8_t)l, f->nimage++;
    }
    return count;
}

// 1 when the noted images can be redrawn without changing anything else: a second walk, which finds the same as the
// first one as nothing was changed yet, fails at the first thing one of them overlaps.
static int redraw_clear(const uint8_t *b, uint64_t n, Found *f) {
    PadPromptsResult own, *res = f->res;
    if (!f->nimage) return 1;
    memset(&own, 0, sizeof own);
    f->n = f->ntex = 0, f->res = &own;
    int r = archive(b, 0, n, 0, f);
    f->res = res;
    return r == 0;
}

// -2, with the texture that is missing for name i.
static int no_partner(const uint8_t *b, const Found *f, int i) {
    size_t k = 0;
    for (; k + 1 < sizeof f->res->missing && k < f->len[i]; k++) {
        uint8_t c = b[f->at[i] + k];
        f->res->missing[k] = c >= 32 && c < 127 ? (char)c : '?';
    }
    f->res->missing[k] = 0;
    if (k > LETTER) f->res->missing[LETTER] = (char)partner(b[f->at[i] + LETTER]);
    f->res->redrawn = 0;
    return -2;
}

int pad_prompts_rename(uint8_t *b, uint64_t n, int apply, const PadPromptsIcons *icons, PadPromptsResult *res) {
    Found f;
    f.n = f.ntex = f.nimage = 0;
    PadPromptsResult own;
    f.res = res ? res : &own;
    memset(f.res, 0, sizeof *f.res);
    if (!b || n > UINT32_MAX || archive(b, 0, n, 0, &f) < 0) return -1;
    uint8_t alone[MAX_NAMES];   // names whose partner the archive lacks: their texture is redrawn instead
    int first = 0;
    for (int i = 0; i < f.n; i++) {
        alone[i] = !has_partner(b, &f, f.at[i], f.len[i]);
        if (alone[i] && !redraw_note(b, &f, icons, f.at[i], f.len[i])) return no_partner(b, &f, i);
        if (alone[i] && !f.res->redrawn++) first = i;
    }
    uint32_t at = f.n ? f.at[first] : 0, len = f.n ? f.len[first] : 0;
    if (!redraw_clear(b, n, &f)) {
        f.at[0] = at, f.len[0] = len;   // the walk stopped early
        return no_partner(b, &f, 0);
    }
    if (!apply) return f.n;
    // Only what was noted above is used from here on: the archive's own headers are not read again.
    for (int i = 0; i < f.nimage; i++) redraw(b, icons, &f.image[i], f.image_letter[i] ^ 1);   // a<->b, x<->y
    for (int i = 0; i < f.n; i++)
        if (!alone[i]) b[f.at[i] + LETTER] = partner(b[f.at[i] + LETTER]);
    return f.n;
}
