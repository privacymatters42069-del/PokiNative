// PokiNative: finds one file of the game's packed file system (arc/data.trpfd and arc/data.trpfs; formats in
// tools/trpfs.py) by the FNV-1a 64 hash of its path. Parsing only, on buffers the caller read, every offset checked:
// data_patch.c does the reading, tests/test_pad_prompts.py runs it on tables made there.
#pragma once
#include <stdint.h>

uint64_t trpfs_hash(const char *path);

// data.trpfd (n bytes at b): the pack that holds the file, as the hash of its name, and its size. 1 when found.
int trpfs_find(const uint8_t *b, uint64_t n, uint64_t file, uint64_t *pack, uint64_t *pack_size);

// The table at the end of data.trpfs (its offset is the u64 at +8 of data.trpfs): where the pack starts there.
int trpfs_pack_offset(const uint8_t *b, uint64_t n, uint64_t pack, uint64_t *offset);

// A pack: the file's packed bytes inside b, their size and the unpacked size. 1 when it is there, Oodle-packed.
int trpfs_packed_file(const uint8_t *b, uint64_t n, uint64_t file, const uint8_t **data, uint64_t *packed,
                      uint64_t *unpacked);
