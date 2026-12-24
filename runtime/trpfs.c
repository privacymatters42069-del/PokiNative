// PokiNative: finds one file of the game's packed file system (trpfs.h).
#include "trpfs.h"
#include <string.h>

typedef struct { const uint8_t *b; uint64_t n, at, vt; uint32_t slots; } Table;   // a FlatBuffers table

static uint32_t u32(const uint8_t *b, uint64_t at) { uint32_t v; memcpy(&v, b + at, 4); return v; }
static uint64_t u64(const uint8_t *b, uint64_t at) { uint64_t v; memcpy(&v, b + at, 8); return v; }
static int in(uint64_t at, uint64_t len, uint64_t n) { return len <= n && at <= n - len; }

static int table(const uint8_t *b, uint64_t n, uint64_t at, Table *t) {
    if (!in(at, 4, n)) return 0;
    uint64_t vt = at - (uint64_t)(int64_t)(int32_t)u32(b, at);
    if (!in(vt, 4, n)) return 0;
    uint32_t size = u32(b, vt) & 0xFFFF;
    if (size < 4 || !in(vt, size, n)) return 0;
    *t = (Table){b, n, at, vt, (size - 4) / 2};
    return 1;
}

static int root(const uint8_t *b, uint64_t n, Table *t) { return n >= 4 && table(b, n, u32(b, 0), t); }

// Where field i of the table is, when it is set and size bytes there lie inside the buffer.
static int field(const Table *t, uint32_t i, uint64_t size, uint64_t *at) {
    if (i >= t->slots) return 0;
    uint64_t slot = t->vt + 4 + 2ull * i;
    uint32_t off = t->b[slot] | (uint32_t)t->b[slot + 1] << 8;
    *at = t->at + off;
    return off && in(*at, size, t->n);
}

// Vector field i of elements of size bytes: its first element and their count.
static int vector(const Table *t, uint32_t i, uint64_t size, uint64_t *first, uint64_t *count) {
    uint64_t at;
    if (!field(t, i, 4, &at)) return 0;
    at += u32(t->b, at);
    if (!in(at, 4, t->n)) return 0;
    *first = at + 4, *count = u32(t->b, at);
    return in(*first, *count * size, t->n);
}

static int element(const Table *t, uint32_t i, uint64_t k, Table *out) {   // table k of the vector of tables i
    uint64_t first, count;
    if (!vector(t, i, 4, &first, &count) || k >= count) return 0;
    return table(t->b, t->n, first + 4 * k + u32(t->b, first + 4 * k), out);
}

static int find_u64(const Table *t, uint32_t i, uint64_t v, uint64_t *k) {   // v in the vector of u64 i
    uint64_t first, count;
    if (!vector(t, i, 8, &first, &count)) return 0;
    for (*k = 0; *k < count; ++*k)
        if (u64(t->b, first + 8 * *k) == v) return 1;
    return 0;
}

static uint64_t fnv1a64(const uint8_t *p, uint64_t n) {
    uint64_t h = 0xCBF29CE484222645ull;
    for (uint64_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

uint64_t trpfs_hash(const char *path) { return fnv1a64((const uint8_t *)path, strlen(path)); }

int trpfs_find(const uint8_t *b, uint64_t n, uint64_t file, uint64_t *pack, uint64_t *pack_size) {
    Table t, info;
    uint64_t k, at, p = 0, names, count;   // a field that is 0 is left out of its table: pack 0
    if (!root(b, n, &t) || !find_u64(&t, 0, file, &k) || !element(&t, 2, k, &info)) return 0;
    if (field(&info, 0, 8, &at)) p = u64(b, at);
    if (!vector(&t, 1, 4, &names, &count) || p >= count) return 0;
    uint64_t name = names + 4 * p + u32(b, names + 4 * p);
    if (!in(name, 4, n) || !in(name + 4, u32(b, name), n)) return 0;
    if (!element(&t, 3, p, &info) || !field(&info, 0, 8, &at)) return 0;
    *pack = fnv1a64(b + name + 4, u32(b, name)), *pack_size = u64(b, at);
    return 1;
}

int trpfs_pack_offset(const uint8_t *b, uint64_t n, uint64_t pack, uint64_t *offset) {
    Table t;
    uint64_t k, first, count;
    if (!root(b, n, &t) || !find_u64(&t, 0, pack, &k) || !vector(&t, 1, 8, &first, &count) || k >= count) return 0;
    *offset = u64(b, first + 8 * k);
    return 1;
}

int trpfs_packed_file(const uint8_t *b, uint64_t n, uint64_t file, const uint8_t **data, uint64_t *packed,
                      uint64_t *unpacked) {
    Table t, e;
    uint64_t k, at, first;
    if (!root(b, n, &t) || !find_u64(&t, 0, file, &k) || !element(&t, 1, k, &e)) return 0;
    if (!field(&e, 1, 1, &at) || (int8_t)b[at] == -1) return 0;   // field 1: -1 (or none) is not packed
    if (!field(&e, 3, 8, &at) || !vector(&e, 4, 1, &first, packed)) return 0;
    *unpacked = u64(b, at), *data = b + first;
    return 1;
}
