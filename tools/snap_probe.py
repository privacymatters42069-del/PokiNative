#!/usr/bin/env python3
"""Offline snapshot discriminator: read guest-memory words out of a PokiNative rewind
snapshot.bin without running the game (the corruption-family tool).

The runs-145/147 terminal fault dereferences a corrupted [x19+0x38] node field
(f_70027a49dc, the intrusive-list destructor walk). Which value the CAPTURE holds
at that address decides pre-capture divergence (a fresh capture is needed) from a
restore-side bug (a code fix is needed) - this tool prints the capture's words.

Layout (runtime/memory.c, SNAP_MAGIC 'RWND' v1):
  SnapHead: 8 u64 {magic, heap_size, alias_bytes, alias_hi, nstack_maps,
                   run_count, content_bytes, mperm_bytes}
            + StackMap maps[MAX_STACK_MAPS] (dst, src, size u64 triples)
            + uint8 apages[ALIAS_PAGES] + aseens[ALIAS_PAGES]
  then:     mperm_bytes (one byte per data page of each module, ldr order)
            + run_count x SnapRun {addr, size} (ascending, merged)
            + content_bytes (the runs' concatenated bytes)
            + the CRC footer (RWCR).

Usage: snap_probe.py <snapshot.bin> [addr ...]
"""
import mmap
import struct
import sys

SNAP_MAGIC = 0x52574E4400000001
MAX_STACK_MAPS = 4096
PAGE = 0x1000
ALIAS_SIZE = 64 << 30
HEAD_SIZE = 8 * 8 + MAX_STACK_MAPS * 24 + 2 * (ALIAS_SIZE // PAGE)


def find_run(runs, a):
    for i, (addr, size) in enumerate(runs):   # linear: the walk's run order is not guaranteed ascending
        if addr <= a < addr + size:
            return i
    return -1


def words(buf, base, lo, hi, step=8):
    out = []
    a = lo - lo % step
    while a < hi:
        off = base + (a - lo)
        chunk = buf[off:off + step] if 0 <= off and off + step <= len(buf) else b""
        out.append((a, chunk.hex()))
        a += step
    return out


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    path = sys.argv[1]
    addrs = [int(a, 0) for a in sys.argv[2:]]
    f = open(path, "rb")
    mm = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
    magic, heap, alias_bytes, alias_hi, nmaps, run_count, content_bytes, mperm = \
        struct.unpack_from("<8Q", mm, 0)
    print(f"magic      {magic:#018x} ({'RWND v1' if magic == SNAP_MAGIC else 'UNKNOWN'})")
    print(f"heap_size  {heap:#x}  alias_bytes {alias_bytes:#x}  alias_hi {alias_hi:#x}")
    print(f"nstack_maps {nmaps}  run_count {run_count}  content {content_bytes:#x}  mperm {mperm:#x}")
    if magic != SNAP_MAGIC:
        sys.exit("not a snapshot (bad magic)")
    runs_off = HEAD_SIZE + mperm
    content_off = runs_off + run_count * 16
    total = content_off + content_bytes
    print(f"layout     head {HEAD_SIZE:#x} runs {runs_off:#x} content {content_off:#x} "
          f"total-expected {total:#x} file {len(mm):#x}")
    if len(mm) < total:
        sys.exit("file shorter than the layout claims")
    runs = [struct.unpack_from("<2Q", mm, runs_off + i * 16) for i in range(run_count)]
    covered = sum(size for _, size in runs)
    print(f"runs       {run_count} covering {covered:#x} ({covered / (1024 ** 2):.1f} MiB); "
          f"span {runs[0][0]:#x} .. {runs[-1][0] + runs[-1][1]:#x}")
    for a in addrs:
        r = find_run(runs, a)
        if r < 0:
            print(f"\n{a:#x}  UNCOVERED by the capture")
            continue
        addr, size = runs[r]
        off = content_off + sum(s for _, s in runs[:r]) + (a - addr)
        q = struct.unpack_from("<Q", mm, off)[0]
        note = " ZERO" if q == 0 else ""
        print(f"\n{a:#x}  = {q:#018x}{note}   (run {r}: {addr:#x}+{size:#x})")
        for wa, hx in words(mm, content_off + sum(s for _, s in runs[:r]), addr, addr + size):
            if abs(wa - a) <= 0x20 and wa % 8 == 0:
                mark = " <-" if wa == a else ""
                print(f"  {wa:#x}  {hx}{mark}")


if __name__ == "__main__":
    main()
