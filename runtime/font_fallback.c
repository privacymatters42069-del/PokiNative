// PokiNative's own. Free fallback fonts for the nn::pl shared fonts (ov_system.c font_data).
//
// A base game as NSP or NUP comes without the console's system fonts, and a player without a firmware dump has no other
// source for them. When a shared font file is missing, ov_system.c loads the free font named here from the
// fallback-fonts folder next to pokinative.exe (tools/build_game.py copies runtime/fonts there) and hands it to the game in
// the layout pl writes into its shared memory: an 8-byte header, then the plain TrueType or OpenType font.
//
//   0 Standard                      Noto Sans CJK JP (Latin, Greek, Cyrillic, kana and kanji: the console's standard
//                                   font carries Japanese too)
//   1 Chinese Simplified            Noto Sans CJK SC
//   2 Chinese Simplified extension  Noto Sans CJK SC (the same file)
//   3 Chinese Traditional           Noto Sans CJK TC
//   4 Korean                        Noto Sans CJK KR
//   5 Nintendo extension            Noto Sans CJK JP as a placeholder (the smallest bundled font; the copy loaded
//                                   for type 0 is shared): the button icons have no free equivalent, so they are
//                                   missing (blank or a box) instead of a fatal stop
//
// The fonts are under the SIL Open Font License 1.1 (runtime/fonts/OFL-NotoSansCJK.txt). Standard C only, so
// tests/test_font_fallback.py compiles this file on its own.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "font_fallback.h"

#define PL_FONT_KEY 0x49621806u
#define PL_FONT_MAGIC 0x18029a7fu
#define FALLBACK_MAX (64 << 20)

static const char *const fallback_files[OV_SHARED_FONT_TYPES] = {
    "NotoSansJP-Regular.otf", "NotoSansSC-Regular.otf", "NotoSansSC-Regular.otf",
    "NotoSansTC-Regular.otf", "NotoSansKR-Regular.otf", "NotoSansJP-Regular.otf"};

const char *ov_fallback_font_file(int type) {
    return type >= 0 && type < OV_SHARED_FONT_TYPES ? fallback_files[type] : NULL;
}

// The header pl writes in front of each decoded font: the magic little-endian and the size big-endian, both XORed with
// the fixed key (the layout libnx's plGetSharedFont reads).
void ov_pl_font_header(uint8_t head[8], uint32_t size) {
    uint32_t magic = PL_FONT_MAGIC ^ PL_FONT_KEY, s = size ^ PL_FONT_KEY;
    for (int k = 0; k < 4; k++) {
        head[k] = (uint8_t)(magic >> (8 * k));
        head[4 + k] = (uint8_t)(s >> (24 - 8 * k));
    }
}

// 1 when p holds an sfnt font whose table directory lies inside it: TrueType (0x00010000 or 'true') or OpenType CFF
// ('OTTO'). A cut or foreign file is refused here rather than handed to the game's font library.
static int sfnt_ok(const uint8_t *p, uint64_t n) {
    if (n < 12) return 0;
    uint32_t tag = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    if (tag != 0x00010000u && tag != 0x4f54544fu && tag != 0x74727565u) return 0;
    uint32_t tables = (uint32_t)p[4] << 8 | p[5];
    if (!tables || 12 + 16ull * tables > n) return 0;
    for (uint32_t i = 0; i < tables; i++) {
        const uint8_t *r = p + 12 + 16 * i;
        uint64_t off = (uint32_t)r[8] << 24 | (uint32_t)r[9] << 16 | (uint32_t)r[10] << 8 | r[11];
        uint64_t len = (uint32_t)r[12] << 24 | (uint32_t)r[13] << 16 | (uint32_t)r[14] << 8 | r[15];
        if (off + len > n) return 0;
    }
    return 1;
}

uint64_t ov_fallback_font_load(const char *dir, int type, void *(*alloc)(uint64_t), uint8_t **out, char *path,
                               size_t path_len) {
    *out = NULL;
    const char *name = ov_fallback_font_file(type);
    if (!name || !dir) return 0;
    snprintf(path, path_len, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    long len = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    if (len < 12 || len > FALLBACK_MAX || fseek(f, 0, SEEK_SET)) { fclose(f); return 0; }
    uint8_t *p = alloc((uint64_t)len + 8);
    if (!p) { fclose(f); return 0; }
    size_t got = fread(p + 8, 1, (size_t)len, f);
    fclose(f);
    if (got != (size_t)len || !sfnt_ok(p + 8, (uint64_t)len)) return 0;   // the guest allocation stays unused
    ov_pl_font_header(p, (uint32_t)len);
    *out = p;
    return (uint64_t)len;
}
