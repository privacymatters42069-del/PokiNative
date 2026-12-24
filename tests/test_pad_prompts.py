"""Check the button prompts that follow the controller (runtime/pad_prompts.c) without game files.

Compiles runtime/pad_prompts.c and runtime/trpfs.c on their own with a small C harness (clang, or the compiler in $CC) and checks:
- which pad_prompts value, layout and controller swap the prompts (every combination), and the choice from what
  input.c reports (no controller, a layout not picked yet);
- that the A/B and X/Y prompt texture names are swapped only in the name lists of layouts (txl1) and animations (pai1),
  nested archives included, while every other byte of the archive stays as it was;
- that the swap happens only when the archive's image sheets have every texture a name is swapped to;
- that a texture whose partner the archive lacks is redrawn with the partner's letter from the four letters of another
  archive, only when it is the game's own image of its letter, and that otherwise nothing in the archive changes;
- that the file with those letters is found in tables like data.trpfd's and data.trpfs's, damaged ones included;
- that a damaged archive or table is left exactly as it was, and an archive without prompts is unchanged.
The archives are made here (SARC with FLYT, FLAN and other files laid out as the Switch UI files are) and the letters
are simple shapes; no game bytes.

  python tests/test_pad_prompts.py
"""

import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# swap STYLE LAYOUT LABEL and decide STYLE PRESENT LAYOUT SOUTH EAST: print the choice.
# rename IN OUT APPLY [ICONS]: prints "<result>|<first layout name>|<missing texture>|<redrawn>" and writes OUT; ICONS is
# the archive the four letters come from ("no icons" when it lacks them).
# find TRPFD TABLE PACK PATH: prints "<offset> <pack size> <packed size> <unpacked size> <packed bytes in hex>" or "none".
HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pad_prompts.h"
#include "trpfs.h"
static unsigned char *load(const char *path, size_t *n) {   // an allocation of just that size, for the sanitizer
    FILE *f = fopen(path, "rb");
    fseek(f, 0, SEEK_END);
    *n = (size_t)ftell(f);
    rewind(f);
    unsigned char *b = malloc(*n ? *n : 1);
    if (fread(b, 1, *n, f) != *n) exit(3);
    fclose(f);
    return b;
}
int main(int argc, char **argv) {
    if (argc == 5 && !strcmp(argv[1], "swap")) {
        printf("%d\n", pad_prompts_swap(pad_prompts_style(argv[2]), atoi(argv[3]), atoi(argv[4])));
        return 0;
    }
    if (argc == 7 && !strcmp(argv[1], "decide")) {
        printf("%d\n", pad_prompts_decide(pad_prompts_style(argv[2]), atoi(argv[3]), atoi(argv[4]), atoi(argv[5]),
                                          atoi(argv[6])));
        return 0;
    }
    if (argc == 6 && !strcmp(argv[1], "find")) {
        size_t n[3];
        unsigned char *b[3];
        for (int i = 0; i < 3; i++) b[i] = load(argv[2 + i], &n[i]);
        uint64_t file = trpfs_hash(argv[5]), pack, size, at, packed, unpacked;
        const uint8_t *data;
        if (!trpfs_find(b[0], n[0], file, &pack, &size) || !trpfs_pack_offset(b[1], n[1], pack, &at) ||
            !trpfs_packed_file(b[2], n[2], file, &data, &packed, &unpacked)) {
            puts("none");
            return 0;
        }
        printf("%d %d %d %d ", (int)at, (int)size, (int)packed, (int)unpacked);
        for (uint64_t i = 0; i < packed; i++) printf("%02x", data[i]);
        puts("");
        return 0;
    }
    if (argc < 5 || strcmp(argv[1], "rename")) return 2;
    size_t n, icons_n;
    unsigned char *b = load(argv[2], &n);
    static PadPromptsIcons icons;
    int have = argc > 5 && pad_prompts_icons(load(argv[5], &icons_n), icons_n, &icons);
    if (argc > 5 && !have) return puts("no icons"), 0;
    PadPromptsResult res;
    int r = pad_prompts_rename(b, n, atoi(argv[4]), have ? &icons : NULL, &res);
    FILE *f = fopen(argv[3], "wb");
    fwrite(b, 1, n, f);
    fclose(f);
    printf("%d|%s|%s|%d\n", r, res.layout, res.missing, res.redrawn);
    return 0;
}
'''

NINTENDO, XBOX = 0, 1                      # input_map.h PAD_LAYOUT_*
NONE, A, B, X, Y, CROSS, CIRCLE = range(7)   # input.h PAD_LABEL_*
# The label on the button that presses the game's A: east with the Nintendo layout, south with the Xbox one.
PADS = {'switch': {'south': B, 'east': A}, 'xbox': {'south': A, 'east': B}, 'steam': {'south': A, 'east': B},
        'deck': {'south': A, 'east': B}, 'playstation': {'south': CROSS, 'east': CIRCLE},
        'none': {'south': NONE, 'east': NONE}}
# Expected: does the game's A prompt need to show B?
EXPECT = {
    ('auto', NINTENDO): {'switch': 0, 'xbox': 1, 'steam': 1, 'deck': 1, 'playstation': 0, 'none': 0},
    ('auto', XBOX): {'switch': 1, 'xbox': 0, 'steam': 0, 'deck': 0, 'playstation': 0, 'none': 0},
    ('nintendo', NINTENDO): dict.fromkeys(PADS, 0), ('nintendo', XBOX): dict.fromkeys(PADS, 0),
    ('xbox', NINTENDO): dict.fromkeys(PADS, 1), ('xbox', XBOX): dict.fromkeys(PADS, 0),
}


def compiler():
    for cc in [os.environ.get('CC'), 'clang', 'cc', 'gcc']:
        if cc and shutil.which(cc):
            return cc
    sys.exit('test_pad_prompts: no C compiler (clang, cc or gcc) found')


def names_block(names):
    """u32 offsets (from the table's start) and the NUL-terminated names after them."""
    offs, blob = [], b''
    for nm in names:
        offs.append(4 * len(names) + len(blob))
        blob += nm + b'\0'
    blob += b'\0' * (-len(blob) % 4)
    return b''.join(struct.pack('<I', o) for o in offs) + blob


def section(magic, body):
    return magic + struct.pack('<I', 8 + len(body)) + body


def layout_file(magic, sections):
    body = b''.join(sections)
    return magic + struct.pack('<HHIIHH', 0xFEFF, 0x14, 0x08000000, 0x14 + len(body), len(sections), 0) + body


def flyt(textures):
    lyt1 = section(b'lyt1', b'\0' * 12)
    txl1 = section(b'txl1', struct.pack('<HH', len(textures), 0) + names_block(textures))
    return layout_file(b'FLYT', [lyt1, txl1, section(b'pan1', b'icon_key_a_but_a_pane\0\0\0')])


def flan(textures):
    pat1 = section(b'pat1', b'\0' * 12)
    pai1 = section(b'pai1', struct.pack('<HBBHHI', 30, 0, 0, len(textures), 0, 0) + names_block(textures))
    return layout_file(b'FLAN', [pat1, pai1])


def sarc(files):
    """files: [(name, data)]; laid out like the game's archives (SFAT, SFNT, data aligned to 0x80)."""
    nodes, names, offsets, data = [], b'', [], b''
    for name, blob in files:
        names_off = len(names)
        names += name.encode() + b'\0'
        names += b'\0' * (-len(names) % 4)
        data += b'\0' * (-len(data) % 0x80)
        offsets.append((names_off, len(data), len(data) + len(blob)))
        data += blob
    sfat = b'SFAT' + struct.pack('<HHI', 0xC, len(files), 0x65)
    for i, (no, start, end) in enumerate(offsets):
        sfat += struct.pack('<IIII', i, 0x01000000 | no // 4, start, end)
    sfnt = b'SFNT' + struct.pack('<HH', 8, 0) + names
    head_len = 0x14 + len(sfat) + len(sfnt)
    data_off = head_len + (-head_len % 0x80)
    out = b'SARC' + struct.pack('<HHIIHH', 0x14, 0xFEFF, data_off + len(data), data_off, 0x100, 0) + sfat + sfnt
    return out + b'\0' * (data_off - len(out)) + data


PROMPTS = [b'icon_key_a_52px_00^t', b'icon_key_b_52px_00^t', b'icon_key_x_52px_00^t', b'icon_key_y_52px_00^t']
OTHERS = [b'icon_key_lr_52px_00^t', b'icon_key_ab_52px_00^t', b'icon_key_a', b'xicon_key_a_52px', b'icon_key_zl_52px_00^t']


def bntx(textures):
    """An image sheet with these texture names and no pixels: the header, "NX  " with the texture count and the
    offset of the BRTI pointer array, one BRTI block per texture (its name's offset at +0x60), then the names
    (u16 length, characters, NUL)."""
    count = len(textures)
    info = 0x40
    brti0 = info + 8 * count
    names0 = brti0 + 0x80 * count
    names, name_offs = b'', []
    for t in textures:
        name_offs.append(names0 + len(names))
        names += struct.pack('<H', len(t)) + t + b'\0'
        names += b'\0' * (-len(names) % 2)
    head = b'BNTX' + struct.pack('<IIHBBIHHII', 0, 0x40000, 0xFEFF, 12, 64, 0, 0, 0, 0, names0 + len(names))
    nx = b'NX  ' + struct.pack('<IQ', count, info)
    out = bytearray(head + nx)
    out += b'\0' * (info - len(out))
    for i in range(count):
        out += struct.pack('<Q', brti0 + 0x80 * i)
    for i in range(count):
        blk = bytearray(b'BRTI' + b'\0' * 0x7C)
        struct.pack_into('<Q', blk, 0x60, name_offs[i])
        out += blk
    return bytes(out + names)


SHEET = bntx([b'dummy_white^d'] + PROMPTS + [b'icon_key_lr_52px_00^t'])   # the image sheet: must stay as it is


BC4, BC5 = 0x1d01, 0x1e01


def tiled(row, lines, x, y):
    """Offset of byte x of block row y in a block-linear image of row GOBs a row, blocks of lines lines."""
    gob = (y // lines * row + x // 64) * (lines // 8) + y % lines // 8
    return gob * 512 + ((x & 0x20) << 3 | (y & 6) << 5 | (x & 0x10) << 1 | (y & 1) << 4 | (x & 15))


def bc4_block(px):
    hi, lo = max(px), min(px)
    bits = 0
    for i, v in enumerate(px):
        k = round((hi - v) * 7 / (hi - lo)) if hi > lo else 0
        bits |= (0 if k == 0 else 1 if k == 7 else k + 1) << 3 * i
    return bytes([hi, lo]) + bits.to_bytes(6, 'little')


def bc4_pixels(b):
    a, c = b[0], b[1]
    pal = [a, c] + ([(a * (7 - i) + c * i) // 7 for i in range(1, 7)] if a > c else
                    [(a * (5 - i) + c * i) // 5 for i in range(1, 5)] + [0, 255])
    bits = int.from_bytes(b[2:8], 'little')
    return [pal[bits >> 3 * i & 7] for i in range(16)]


def layout_of(w, fmt, gobs):
    block = 8 if fmt == BC4 else 16
    return block, ((w + 3) // 4 * block + 63) // 64, 8 << gobs


def encode(w, h, fmt, gobs, channels):
    """Stored bytes of an image: channels are functions (x, y) -> 0..255."""
    block, row, lines = layout_of(w, fmt, gobs)
    out = bytearray(row * 64 * lines * (((h + 3) // 4 + lines - 1) // lines))
    for y in range(0, h, 4):
        for x in range(0, w, 4):
            at = tiled(row, lines, x // 4 * block, y // 4)
            out[at:at + block] = b''.join(bc4_block([c(x + i % 4, y + i // 4) for i in range(16)]) for c in channels)
    return bytes(out)


def pixels(data, w, h, gobs):
    """A BC4 image's pixels, row by row."""
    _, row, lines = layout_of(w, BC4, gobs)
    out = [0] * (w * h)
    for y in range(0, h, 4):
        for x in range(0, w, 4):
            at = tiled(row, lines, x // 4 * 8, y // 4)
            for i, v in enumerate(bc4_pixels(data[at:at + 8])):
                out[(y + i // 4) * w + x + i % 4] = v
    return out


# A stand-in for each letter: a black bar on the disc, somewhere else for each. u, v: from the disc's middle, its
# radius (25 of the 52 pixels) 1.
BARS = {'a': (-.6, -.5, .6, -.1), 'b': (-.6, .1, .6, .5), 'x': (-.5, -.6, -.1, .6), 'y': (.1, -.6, .5, .6)}


def shade(test, x, y):
    """0..255: how much of pixel (x, y) test covers."""
    return sum(test(x + (i + .5) / 4, y + (j + .5) / 4) for i in range(4) for j in range(4)) * 255 // 16


def in_bar(letter, u, v):
    x0, y0, x1, y1 = BARS[letter]
    return x0 <= u <= x1 and y0 <= v <= y1


def big_icon(letter):   # 52x70, "^t": letter, disc
    def uv(x, y):
        return (x - 26) / 25, (y - 35) / 25
    return 52, 70, BC5, 1, encode(52, 70, BC5, 1, [
        lambda x, y: shade(lambda p, q: not in_bar(letter, *uv(p, q)), x, y),
        lambda x, y: shade(lambda p, q: sum(c * c for c in uv(p, q)) <= 1, x, y)])


def small_icon(letter, side, gobs=0):   # "^s": both in one
    def inside(x, y):
        u, v = (x - side / 2) * 53 / side / 25, (y - side / 2) * 53 / side / 25
        return u * u + v * v <= 1 and not in_bar(letter, u, v)
    return side, side, BC4, gobs, encode(side, side, BC4, gobs, [lambda x, y: shade(inside, x, y)])


def image_sheet(images):
    """An image sheet with pixels: images {name: (width, height, format, block height, stored bytes)}; as bntx(), with
    each texture's fields, and the offset of its data in a table of one mip level after the names."""
    out = bytearray(bntx(list(images)))
    for i, (w, h, fmt, gobs, data) in enumerate(images.values()):
        brti = 0x40 + 8 * len(images) + 0x80 * i
        out += b'\0' * (-len(out) % 8)
        mips = len(out)
        out += b'\0' * 8
        out += b'\0' * (-len(out) % 512)
        struct.pack_into('<Q', out, mips, len(out))
        struct.pack_into('<HHHII', out, brti + 0x12, 0, 0, 1, 1, fmt)
        struct.pack_into('<IIIII', out, brti + 0x24, w, h, 1, 1, gobs)
        struct.pack_into('<I', out, brti + 0x50, len(data))
        struct.pack_into('<Q', out, brti + 0x70, mips)
        out += data
    return bytes(out)


def flatbuffer(fields):
    """A FlatBuffers table at the start of a buffer: fields are None (left out), ('q', int), ('b', int), or lists: of
    ints ('Q' vector), bytes (vector of strings) or nested field lists (vector of tables), or bytes (byte vector)."""
    out = bytearray(4)

    def put_table(fields):
        vt = len(out)
        out.extend(struct.pack('<HH', 4 + 2 * len(fields), 4 + 8 * len(fields)) + b'\0' * 2 * len(fields))
        at = len(out)
        out.extend(struct.pack('<i', at - vt) + b'\0' * 8 * len(fields))
        for i, v in enumerate(fields):
            slot = at + 4 + 8 * i
            if v is None:
                continue
            struct.pack_into('<H', out, vt + 4 + 2 * i, slot - at)
            if isinstance(v, tuple):
                struct.pack_into('<' + v[0], out, slot, v[1])
                continue
            struct.pack_into('<I', out, slot, len(out) - slot)
            out.extend(struct.pack('<I', len(v)))
            if isinstance(v, bytes):
                out.extend(v)
            elif all(isinstance(e, int) for e in v):
                out.extend(struct.pack(f'<{len(v)}Q', *v))
            else:
                first = len(out)
                out.extend(b'\0' * 4 * len(v))
                for k, e in enumerate(v):
                    if isinstance(e, bytes):
                        to = len(out)
                        out.extend(struct.pack('<I', len(e)) + e)
                    else:
                        to = put_table(e)
                    struct.pack_into('<I', out, first + 4 * k, to - first - 4 * k)
        return at

    struct.pack_into('<I', out, 0, put_table(fields))
    return bytes(out)


def fnv1a64(data):
    h = 0xCBF29CE484222645
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def swapped(name):
    return name[:9] + {b'a': b'b', b'b': b'a', b'x': b'y', b'y': b'x'}[name[9:10]] + name[10:]


def main():
    work = Path(tempfile.mkdtemp(prefix='pad_prompts_'))
    try:
        exe = work / ('harness.exe' if os.name == 'nt' else 'harness')
        (work / 'harness.c').write_text(HARNESS)
        subprocess.run([compiler(), '-std=c11', '-O1', '-Wall', '-Werror', '-I', str(ROOT / 'runtime'), '-o', str(exe),
                        str(work / 'harness.c'), str(ROOT / 'runtime' / 'pad_prompts.c'),
                        str(ROOT / 'runtime' / 'trpfs.c')], check=True)
        fails = []

        def check(ok, what):
            if not ok:
                fails.append(what)

        for style in ('auto', 'nintendo', 'xbox', 'AUTO', 'Xbox', 'bogus', ''):
            key = style.lower() if style.lower() in ('auto', 'nintendo', 'xbox') else 'nintendo'   # off by default
            for layout in (NINTENDO, XBOX):
                for pad, labels in PADS.items():
                    label = labels['east' if layout == NINTENDO else 'south']
                    got = subprocess.run([str(exe), 'swap', style, str(layout), str(label)], capture_output=True,
                                         text=True, check=True).stdout.strip()
                    want = EXPECT[(key, layout)][pad]
                    check(got == str(want), f'swap {style!r} layout {layout} {pad}: {got}, want {want}')

                    # decide: the same with a controller present and its layout picked
                    got = subprocess.run([str(exe), 'decide', style, '1', str(layout), str(labels['south']),
                                          str(labels['east'])], capture_output=True, text=True, check=True).stdout.strip()
                    check(got == str(want), f'decide {style!r} layout {layout} {pad}: {got}, want {want}')
            for present, layout, south, east, want in ((0, -1, NONE, NONE, 0), (0, NINTENDO, A, B, 0), (1, -1, A, B, -1),
                                                       (1, 7, A, B, -1)):
                want = 0 if key == 'nintendo' else want   # the game's letters need nothing from the controller
                got = subprocess.run([str(exe), 'decide', style, str(present), str(layout), str(south), str(east)],
                                     capture_output=True, text=True, check=True).stdout.strip()
                check(got == str(want), f'decide {style!r} present {present} layout {layout}: {got}, want {want}')

        def run_rename(blob, apply, icons):
            src, dst = work / 'in.bin', work / 'out.bin'
            src.write_bytes(blob)
            args = []
            if icons is not None:
                args = [str(work / 'icons.bin')]
                (work / 'icons.bin').write_bytes(icons)
            out = subprocess.run([str(exe), 'rename', str(src), str(dst), str(apply)] + args, capture_output=True,
                                 text=True, check=True).stdout.rstrip('\n')
            return out, dst.read_bytes()

        def rename(blob, apply=1, missing=False):
            line, out = run_rename(blob, apply, None)
            r, layout, miss, _ = line.split('|')
            return (int(r), layout, out) + ((miss,) if missing else ())

        # A HUD-like archive: the layout names one prompt, the animation all four and others, the sheet has them too;
        # a nested archive has a layout of its own.
        inner = sarc([('blyt/inner.bflyt', flyt([PROMPTS[2], b'icon_key_plus_52px_00^t']))])
        tex = [PROMPTS[0], b'common_bg_00^d']
        anim = PROMPTS + OTHERS
        good = sarc([('anim/hud_00_switch_button.bflan', flan(anim)), ('blyt/hud_00.bflyt', flyt(tex)),
                     ('timg/__Combined.bntx', SHEET), ('parts/inner.arc', inner)])
        r, name, out = rename(good)
        want = sarc([('anim/hud_00_switch_button.bflan', flan([swapped(n) for n in PROMPTS] + OTHERS)),
                      ('blyt/hud_00.bflyt', flyt([swapped(PROMPTS[0]), b'common_bg_00^d'])),
                      ('timg/__Combined.bntx', SHEET),
                      ('parts/inner.arc', sarc([('blyt/inner.bflyt', flyt([swapped(PROMPTS[2]),
                                                                            b'icon_key_plus_52px_00^t']))]))])
        check(r == 6, f'hud archive: {r} names swapped, want 6')
        check(name == 'blyt/hud_00.bflyt', f'hud archive: first layout {name!r}')
        check(out == want, 'hud archive: only the four prompt names of the lists changed')
        check(out.count(b'icon_key_') == good.count(b'icon_key_') and SHEET in out, 'hud archive: the sheet is unchanged')
        r, _, back = rename(out)
        check(r == 6 and back == good, 'hud archive: a second swap restores the original')
        r, _, same = rename(good, 0)
        check(r == 6 and same == good, 'hud archive: counting changes nothing')

        # Two offsets to one name: swapped once.
        shared = section(b'txl1', struct.pack('<HHII', 2, 0, 8, 8) + PROMPTS[1] + b'\0' * 3)
        r, _, out = rename(sarc([('blyt/s.bflyt', layout_file(b'FLYT', [shared])), ('timg/t.bntx', SHEET)]))
        check(r == 1 and swapped(PROMPTS[1]) in out, f'shared name: {r}')

        # A texture a name would be swapped to is missing from the sheets: -2, the archive unchanged.
        for what, files, miss in (
                ('sheet without the B texture', [('blyt/hud_00.bflyt', flyt(tex)),
                                                 ('timg/t.bntx', bntx([PROMPTS[0], PROMPTS[2], PROMPTS[3]]))],
                 PROMPTS[1]),
                ('sheet without the Y texture (the X one asked for in a nested archive)',
                 [('parts/inner.arc', inner), ('timg/t.bntx', bntx(PROMPTS[:3]))], PROMPTS[3]),
                ('other size of the same letter', [('blyt/hud_00.bflyt', flyt([b'icon_key_a_36px_00^t'])),
                                                   ('timg/t.bntx', SHEET)], b'icon_key_b_36px_00^t'),
                ('no image sheet at all', [('blyt/hud_00.bflyt', flyt(tex))], PROMPTS[1]),
                ('a sheet with only the letter the layout names (as some mod-pack archives have)',
                 [('blyt/guide_00.bflyt', flyt([b'icon_key_a_40px_00^s'])), ('timg/t.bntx', bntx([b'icon_key_a_40px_00^s']))],
                 b'icon_key_b_40px_00^s')):
            blob = sarc(files)
            r, _, out, m = rename(blob, missing=True)
            check(r == -2 and out == blob and m == miss.decode(), f'{what}: {r} {m!r}, changed {out != blob}')

        # With the four letters of another archive, a texture whose partner is missing is redrawn instead.
        letters = {f'icon_key_{c}_52px_00^t'.encode(): big_icon(c) for c in 'abxy'}
        icons = sarc([('blyt/hud.bflyt', flyt(PROMPTS)), ('timg/t.bntx', image_sheet(letters))])

        def redraw(blob, apply=1, source=icons):
            line, out = run_rename(blob, apply, source)
            r, _, miss, redrawn = line.split('|')
            return int(r), int(redrawn), miss, out

        def lone(name, image, more=()):   # an archive that shows one letter and has no other; more: sheet textures
            return sarc([('blyt/top.bflyt', flyt([name, b'common_bg_00^d'])), ('anim/top.bflan', flan([name])),
                         ('timg/t.bntx', image_sheet(dict([(b'other_00^s', small_icon('a', 24)), (name, image), *more])))])

        def difference(p, q):
            return sum(abs(a - b) for a, b in zip(p, q)) / len(p)

        for letter in 'abxy':
            other = swapped(b'icon_key_' + letter.encode()).decode()[9]
            for side, gobs in ((32, 0), (40, 0), (40, 1), (64, 2)):
                name, own = f'icon_key_{letter}_{side}px_00^s'.encode(), small_icon(letter, side, gobs)
                blob = lone(name, own)
                r, n, _, out = redraw(blob)
                at = blob.index(own[4])
                end = at + len(own[4])
                what = f'only {letter}, {side} pixels, blocks of {1 << gobs}'
                check((r, n) == (2, 2), f'{what}: {r} names, {n} redrawn, want 2 and 2')
                check(out[:at] == blob[:at] and out[end:] == blob[end:], f'{what}: only the image changed')
                got = pixels(out[at:end], side, side, gobs)
                right = difference(got, pixels(small_icon(other, side, gobs)[4], side, side, gobs))
                wrong = difference(got, pixels(own[4], side, side, gobs))
                check(right < 6 < 15 < wrong, f'{what}: differs by {right:.1f} from {other}, {wrong:.1f} from {letter}')
                r, n, miss, again = redraw(out)
                check(r == -2 and n == 0 and again == out, f'{what}: a second time changes nothing ({r})')
                r, n, _, same = redraw(blob, 0)
                check((r, n) == (2, 2) and same == blob, f'{what}: counting changes nothing')
            name = f'icon_key_{letter}_52px_00^t'.encode()
            r, n, _, out = redraw(lone(name, big_icon(letter)))
            check((r, n) == (2, 2) and out == lone(name, big_icon(other)), f'only {letter}, 52x70: the other image, exactly')

        # One archive with a full set and a lone letter (as the map's frame has): names swapped, the lone one redrawn.
        full = {f'icon_key_{c}_32px_00^s'.encode(): small_icon(c, 32) for c in 'abxy'}
        lone_y = b'icon_key_y_00^s'
        names = [*full, lone_y]
        mixed = sarc([('blyt/f.bflyt', flyt(names)), ('timg/t.bntx', image_sheet({**full, lone_y: small_icon('y', 32)}))])
        r, n, _, out = redraw(mixed)
        want = sarc([('blyt/f.bflyt', flyt([swapped(x) for x in full] + [lone_y])),
                     ('timg/t.bntx', image_sheet({**full, lone_y: small_icon('y', 32)}))])
        at = want.rindex(small_icon('y', 32)[4])
        check((r, n) == (5, 1) and out[:at] == want[:at] and out[at + 512:] == want[at + 512:] and out[at:] != want[at:],
              f'full set and a lone letter: {r} names, {n} redrawn')

        # A texture that is not the game's image of its letter, or not one that can be redrawn: nothing changes, also
        # not another lone letter of the same archive that could be.
        art = small_icon('x', 40)
        flat = (40, 40, BC4, 0, encode(40, 40, BC4, 0, [lambda x, y: 128]))
        short = small_icon('a', 40)
        for what, image in (('another letter', art), ('no letter', flat), ('another format', (40, 40, 0x1c01, 0, art[4])),
                            ('image too small for its size', short[:4] + (short[4][:1024],)),
                            ('not square', (40, 32, BC4, 0, small_icon('a', 40)[4])),
                            ('no pixels', (0, 0, BC4, 0, b'')), ('blocks too high', (40, 40, BC4, 9, short[4])),
                            ('too large', small_icon('a', 80))):
            name, x = b'icon_key_a_40px_00^s', b'icon_key_x_40px_00^s'
            blob = sarc([('blyt/t.bflyt', flyt([x, name])),
                         ('timg/t.bntx', image_sheet({x: small_icon('x', 40), name: image}))])
            r, n, miss, out = redraw(blob)
            check((r, n) == (-2, 0) and out == blob and miss == 'icon_key_b_40px_00^s', f'{what}: {r} {n} {miss!r}')
        blob = lone(b'icon_key_a_40px_00^s', small_icon('a', 40))
        sheet_at = blob.index(b'BNTX')
        for what, field, value in (('data past the sheet', None, 1 << 40), ('mip table past the sheet', 0x70, len(blob))):
            bad = bytearray(blob)
            brti = blob.index(b'BRTI', blob.index(b'BRTI') + 4)
            at = brti + 0x70 if field else sheet_at + struct.unpack_from('<Q', blob, brti + 0x70)[0]
            struct.pack_into('<Q', bad, at, value)
            r, _, _, out = redraw(bytes(bad))
            check(r == -2 and out == bad, f'{what}: {r}')

        # Redrawn images that overlap something else of the archive: nothing changes. The first is an archive whose first
        # image runs over the header of its second texture and rewrites its size (to 65535 pixel bytes, if that header
        # were read again after the first image was redrawn).
        def overlapping():
            n1, n2 = b'icon_key_a_40px_00^s', b'icon_key_x_52px_00^t'
            s = bytearray(0x40000)
            s[:0x20] = bntx([])[:0x20]
            s[0x20:0x24] = b'NX  '
            struct.pack_into('<IQ', s, 0x24, 2, 0x40)
            image, second = 0x1000, 0x1000 + 768 - 0x50
            struct.pack_into('<QQ', s, 0x40, 0x100, second)
            data = small_icon('a', 40, 1)[4]
            s[image:image + len(data)] = data

            def brti(at, w, h, fmt, size, name, mips):
                s[at:at + 4] = b'BRTI'
                struct.pack_into('<HHHII', s, at + 0x12, 0, 0, 1, 1, fmt)
                struct.pack_into('<IIIII', s, at + 0x24, w, h, 1, 1, 1)
                struct.pack_into('<I', s, at + 0x50, size)
                struct.pack_into('<Q', s, at + 0x60, name)
                struct.pack_into('<Q', s, at + 0x70, mips)

            for at, name in ((0x300, n1), (0xFEFE, n2)):
                s[at:at + 2 + len(name)] = struct.pack('<H', len(name)) + name
            struct.pack_into('<Q', s, 0x200, image)
            brti(0x100, 40, 40, BC4, 2048, 0x300, 0x200)
            struct.pack_into('<Q', s, 0xFFFF, 0x14000)
            s[0x14000:0x14000 + 8192] = letters[n2][4]
            brti(second, 52, 70, BC5, 8192, 0xFEFE, 0xFFFF)
            return sarc([('blyt/t.bflyt', flyt([n1, n2])), ('timg/t.bntx', bytes(s))])

        def moved(what):
            """A sheet with a lone A and another texture; one thing of the sheet moved into the A's image."""
            name, own = b'icon_key_a_40px_00^s', small_icon('a', 40)
            s = bytearray(image_sheet({name: own, b'other_00^s': small_icon('b', 24)}))
            at = bytes(s).index(own[4])
            hole = at + own[4].index(b'\0' * 0x100) // 8 * 8 + 8   # unused by the image's pixels, but inside its bytes
            first, second = 0x50, 0xD0   # their BRTI blocks
            if what == 'name':
                old = struct.unpack_from('<Q', s, second + 0x60)[0]
                s[hole:hole + 12] = s[old:old + 12]
                struct.pack_into('<Q', s, second + 0x60, hole)
            elif what == 'mip table':
                s[hole:hole + 8] = s[struct.unpack_from('<Q', s, second + 0x70)[0]:][:8]
                struct.pack_into('<Q', s, second + 0x70, hole)
            elif what == 'pixels':
                struct.pack_into('<Q', s, struct.unpack_from('<Q', s, second + 0x70)[0], at + 512)
            elif what == 'header':
                s[hole:hole + 0x78] = s[second:second + 0x78]
                struct.pack_into('<Q', s, 0x48, hole)
            elif what == 'table of headers':
                s[hole:hole + 16] = s[0x40:0x50]
                struct.pack_into('<Q', s, 0x28, hole)
            return sarc([('blyt/t.bflyt', flyt([name])), ('timg/t.bntx', bytes(s))])

        blob = overlapping()
        for apply in (0, 1):
            r, n, _, out = redraw(blob, apply)
            check((r, n) == (-2, 0) and out == blob, f'an image over the next header, apply {apply}: {r}, {n}')
        r, n, _, _ = redraw(moved(None))
        check((r, n) == (1, 1), f'a sheet with nothing moved: {r}, {n}')
        for what in ('name', 'mip table', 'pixels', 'header', 'table of headers'):
            blob = moved(what)
            r, n, miss, out = redraw(blob)
            check((r, n) == (-2, 0) and out == blob and miss == 'icon_key_b_40px_00^s',
                  f'{what} inside a redrawn image: {r}, {n}, {miss!r}, changed {out != blob}')
        blob = bytearray(sarc([('blyt/t.bflyt', flyt([b'icon_key_a_40px_00^s'])), ('misc/x.bin', b'\1' * 64),
                               ('timg/t.bntx', image_sheet({b'icon_key_a_40px_00^s': small_icon('a', 40)}))]))
        start = blob.index(small_icon('a', 40)[4]) - struct.unpack_from('<I', blob, 0x0C)[0]
        struct.pack_into('<II', blob, 0x14 + 0xC + 16 + 8, start + 64, start + 128)   # the second file's place
        r, _, _, out = redraw(bytes(blob))
        check(r == -2 and out == blob, f'another file inside a redrawn image: {r}')

        # Where the letters come from: all four, at their size and format.
        for what, source in (('no archive', b''), ('three letters', {k: v for k, v in letters.items() if b'_b_' not in k}),
                             ('another size', {**letters, PROMPTS[1]: (52, 52) + big_icon('b')[2:]}),
                             ('another format', {**letters, PROMPTS[1]: small_icon('b', 40)})):
            if source:
                source = sarc([('timg/t.bntx', image_sheet(source))])
            check(run_rename(blob, 1, source)[0] == 'no icons', f'letters from {what}: accepted')

        # Finding the file: tables like data.trpfd (file hashes, pack names, each file's pack, each pack's size),
        # the one of data.trpfs (pack hashes, offsets) and a pack (file hashes, files).
        path = 'appli/data/x/x_00.arc'
        file, packs = fnv1a64(path.encode()), [b'arc/one.trpak', b'arc/two.trpak']
        member = [None, ('b', 3), None, ('q', 5000), b'packed bytes']
        for which in (0, 1):
            trpfd = flatbuffer([[7, file, 9], packs, [[None], [('q', which) if which else None], [None]],
                                [[('q', 100), ('q', 1)], [('q', 200), ('q', 3)]]])
            table = flatbuffer([[fnv1a64(p) for p in reversed(packs)], [3000, 4000]])
            pack = flatbuffer([[1, file], [[None], member]])

            def find(a=trpfd, b=table, c=pack, path=path):
                files = []
                for i, blob in enumerate((a, b, c)):
                    files.append(work / f'table{i}.bin')
                    files[-1].write_bytes(blob)
                return subprocess.run([str(exe), 'find', *map(str, files), path], capture_output=True, text=True,
                                      check=True).stdout.strip()

            want = f'{(4000, 3000)[which]} {(100, 200)[which]} 12 5000 {b"packed bytes".hex()}'
            check(find() == want, f'file in pack {which}: {find()}, want {want}')
        check(find(path='appli/data/x/x_01.arc') == 'none', 'a file that is not there')
        check(find(c=flatbuffer([[1, file], [[None], [None, ('b', -1), *member[2:]]]])) == 'none', 'a file stored unpacked')
        for i, blob in enumerate((trpfd, table, pack)):
            for cut in range(0, len(blob), 7):   # cut short, or a run of bytes overwritten: an answer or none, no crash
                parts = [trpfd, table, pack]
                parts[i] = blob[:cut]
                find(*parts)
                parts[i] = blob[:cut] + b'\xff' * 4 + blob[cut + 4:]
                find(*parts)

        # No prompts: unchanged, 0.
        plain = sarc([('blyt/bg.bflyt', flyt([b'common_bg_00^d', b'icon_key_lr_52px_00^t'])),
                      ('anim/bg.bflan', flan([b'icon_key_cap_52px_00^t'])), ('timg/__Combined.bntx', SHEET)])
        r, _, out = rename(plain)
        check(r == 0 and out == plain, f'archive without prompts: {r}, changed {out != plain}')
        r, name, out = rename(sarc([('timg/__Combined.bntx', SHEET)]))
        check(r == 0 and name == '', f'archive without layouts: {r} {name!r}')

        # Damaged: each is -1 and leaves every byte as it was.
        def damaged(what, blob):
            r, _, out = rename(blob)
            check(r == -1 and out == blob, f'{what}: {r}, changed {out != blob}')

        flyt_good = flyt(PROMPTS)
        txl_at = flyt_good.index(b'txl1')
        damaged('not an archive', b'BNTX' + good[4:])
        bad_sheet = bytearray(SHEET)
        struct.pack_into('<I', bad_sheet, 0x24, 0x10000)   # more textures than the sheet holds
        damaged('image sheet count', sarc([('blyt/a.bflyt', flyt(PROMPTS)), ('timg/t.bntx', bytes(bad_sheet))]))
        bad_name = bytearray(SHEET)
        struct.pack_into('<Q', bad_name, 0x40 + 8 * 6 + 0x60, len(SHEET) - 1)   # a texture name past the sheet's end
        damaged('image sheet name', sarc([('blyt/a.bflyt', flyt(PROMPTS)), ('timg/t.bntx', bytes(bad_name))]))
        damaged('archive cut short', good[:len(good) // 2])
        damaged('archive byte order', good[:6] + b'\xfe\xff' + good[8:])
        bad_end = bytearray(good)
        struct.pack_into('<I', bad_end, 0x14 + 0xC + 12, len(good))   # first node ends past the archive
        damaged('node past the end', bytes(bad_end))
        bad_sec = bytearray(flyt_good)
        struct.pack_into('<I', bad_sec, txl_at + 4, 4)   # a section shorter than its header
        damaged('section size', sarc([('blyt/a.bflyt', flyt(PROMPTS)), ('blyt/b.bflyt', bytes(bad_sec))]))
        bad_off = bytearray(flyt_good)
        struct.pack_into('<I', bad_off, txl_at + 12, 0x1000)   # a name offset past the list
        damaged('name offset', sarc([('blyt/a.bflyt', flyt(PROMPTS)), ('blyt/b.bflyt', bytes(bad_off))]))
        bad_count = bytearray(flyt_good)
        struct.pack_into('<H', bad_count, txl_at + 8, 0x4000)   # more names than the list holds
        damaged('name count', sarc([('blyt/b.bflyt', bytes(bad_count))]))
        sec_len = struct.unpack_from('<I', flyt_good, txl_at + 4)[0]
        unterminated = bytearray(flyt_good)
        last = txl_at + sec_len
        unterminated[last - 8:last] = b'aaaaaaaa'   # the last name runs into the next section
        damaged('unterminated name', sarc([('blyt/b.bflyt', bytes(unterminated))]))
        flan_bad = bytearray(flan(PROMPTS))
        struct.pack_into('<I', flan_bad, flan_bad.index(b'pai1') + 4, 0x10)   # pai1 shorter than its header
        damaged('animation table', sarc([('blyt/a.bflyt', flyt(PROMPTS)), ('anim/b.bflan', bytes(flan_bad))]))
        nested = flyt(PROMPTS)
        nested = sarc([('blyt/deep.bflyt', nested)])
        for _ in range(5):
            nested = sarc([('deeper.arc', nested)])
        damaged('archives nested too deep', nested)
        many = sarc([('blyt/many.bflyt', flyt([PROMPTS[i % 4][:-2] + b'%03d' % i for i in range(600)]))])
        damaged('more prompt names than an archive has', many)

        if fails:
            print('test_pad_prompts: FAILED')
            for f in fails:
                print('  ' + f)
            return 1
        print('test_pad_prompts: OK (value x layout x controller table, renames, redrawn letters, damaged archives)')
        return 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == '__main__':
    sys.exit(main())
