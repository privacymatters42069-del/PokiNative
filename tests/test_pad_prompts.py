"""Check the button prompts that follow the controller (runtime/pad_prompts.c) without game files.

Compiles runtime/pad_prompts.c on its own with a small C harness (clang, or the compiler in $CC) and checks:
- which pad_prompts value, layout and controller swap the prompts (every combination);
- that the A/B and X/Y prompt texture names are swapped only in the name lists of layouts (txl1) and animations (pai1),
  nested archives included, while every other byte of the archive stays as it was;
- that a damaged archive or table is left exactly as it was, and an archive without prompts is unchanged.
The archives are made here (SARC with FLYT, FLAN and other files laid out as the Switch UI files are); no game bytes.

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

# swap STYLE LAYOUT LABEL: prints the choice. rename IN OUT APPLY: prints "<result> <first layout name>", writes OUT.
HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pad_prompts.h"
int main(int argc, char **argv) {
    if (argc == 5 && !strcmp(argv[1], "swap")) {
        printf("%d\n", pad_prompts_swap(pad_prompts_style(argv[2]), atoi(argv[3]), atoi(argv[4])));
        return 0;
    }
    if (argc != 5 || strcmp(argv[1], "rename")) return 2;
    FILE *f = fopen(argv[2], "rb");
    static unsigned char b[64 << 20];
    size_t n = fread(b, 1, sizeof b, f);
    fclose(f);
    char name[64];
    int r = pad_prompts_rename(b, n, atoi(argv[4]), name, sizeof name);
    f = fopen(argv[3], "wb");
    fwrite(b, 1, n, f);
    fclose(f);
    printf("%d %s\n", r, name);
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
SHEET = b'BNTX\0\0\0\0' + b''.join(n + b'\0' for n in PROMPTS)   # an image sheet: its names must stay


def swapped(name):
    return name[:9] + {b'a': b'b', b'b': b'a', b'x': b'y', b'y': b'x'}[name[9:10]] + name[10:]


def main():
    work = Path(tempfile.mkdtemp(prefix='pad_prompts_'))
    try:
        exe = work / ('harness.exe' if os.name == 'nt' else 'harness')
        (work / 'harness.c').write_text(HARNESS)
        subprocess.run([compiler(), '-std=c11', '-O1', '-Wall', '-Werror', '-I', str(ROOT / 'runtime'), '-o', str(exe),
                        str(work / 'harness.c'), str(ROOT / 'runtime' / 'pad_prompts.c')], check=True)
        fails = []

        def check(ok, what):
            if not ok:
                fails.append(what)

        for style in ('auto', 'nintendo', 'xbox', 'AUTO', 'Xbox', 'bogus', ''):
            key = style.lower() if style.lower() in ('auto', 'nintendo', 'xbox') else 'auto'
            for layout in (NINTENDO, XBOX):
                for pad, labels in PADS.items():
                    label = labels['east' if layout == NINTENDO else 'south']
                    got = subprocess.run([str(exe), 'swap', style, str(layout), str(label)], capture_output=True,
                                         text=True, check=True).stdout.strip()
                    want = EXPECT[(key, layout)][pad]
                    check(got == str(want), f'swap {style!r} layout {layout} {pad}: {got}, want {want}')

        def rename(blob, apply=1):
            src, dst = work / 'in.bin', work / 'out.bin'
            src.write_bytes(blob)
            out = subprocess.run([str(exe), 'rename', str(src), str(dst), str(apply)], capture_output=True, text=True,
                                 check=True).stdout.rstrip('\n').split(' ', 1)
            return int(out[0]), out[1] if len(out) > 1 else '', dst.read_bytes()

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
        r, _, out = rename(sarc([('blyt/s.bflyt', layout_file(b'FLYT', [shared]))]))
        check(r == 1 and swapped(PROMPTS[1]) in out, f'shared name: {r}')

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
        print('test_pad_prompts: OK (value x layout x controller table, renames, damaged archives)')
        return 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == '__main__':
    sys.exit(main())
