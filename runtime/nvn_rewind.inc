// Included by nvn_api_cmd.c: the archive owns no Vulkan objects. Guest addresses
// stay fixed, but recording handles and pinned texture pointers are opaque IDs.
// The native command ABI requires a matching build and trusted local captures.
typedef struct {
    uint64_t magic, count, textures, serial, crc;
} CmdHeader;
typedef struct { uint64_t id; tex_t texture; } CmdTexture;
typedef struct { uint64_t handle, lo, hi, bytes; } CmdEntry;
#define CMD_ARCHIVE_V1 0x31444d434e564eull
#define CMD_LIMIT (256ull << 20)

static int remap_texture(const tex_t **ptr, const nvn_hmap *map) {
    if (!*ptr) return 1;
    *ptr = nvn_hm_get(map, ptr);
    return *ptr != NULL;
}

static int remap_recording(uint8_t *data, size_t len, const nvn_hmap *map) {
    for (size_t pos = 0; pos < len;) {
        op_hdr *h = (op_hdr *)(data + pos);
        if (h->size < 8 || (h->size & 7) || h->size > len - pos || h->op >= OP_COUNT_ ||
            h->op == OP_CALL || h->op == OP_JUMP || (!pos != (h->op == OP_BEGIN))) return 0;
        size_t body = h->size - 8;
        void *payload = h + 1;
        switch (h->op) {
        case OP_BEGIN: if (body) return 0; break;
        case OP_END: return !body && pos + 8 == len;
        case OP_SET_RT: {
            p_set_rt *r = payload;
            if (body < sizeof *r || (unsigned)r->n > 8 || !remap_texture(&r->depth, map)) return 0;
            for (int i = 0; i < r->n; i++)
                if (!remap_texture(&r->color[i], map)) return 0;
            break;
        }
        case OP_COPY_T2T: {
            p_copy_t2t *r = payload;
            if (body < sizeof *r || !remap_texture(&r->src, map) || !remap_texture(&r->dst, map)) return 0;
            break;
        }
        case OP_COPY_B2T: case OP_COPY_T2B:
            if (body < sizeof(p_copy_b2t) || !remap_texture(&((p_copy_b2t *)payload)->tex, map)) return 0;
            break;
        case OP_CLEAR_TEX:
            if (body < sizeof(p_clear_tex) || !remap_texture(&((p_clear_tex *)payload)->tex, map)) return 0;
            break;
        }
        pos += h->size;
    }
    return 0;
}

static uint32_t archive_crc(const CmdHeader *h, size_t size) {
    return rt_crc32(h + 1, size - sizeof *h, rt_crc32(h, sizeof *h - sizeof h->crc, 0));
}

void *nvn_recordings_save(size_t *size) {
    *size = 0;
    plat_mutex_lock(&copy_lock);
    plat_mutex_lock(&pin_lock);
    size_t bytes = sizeof(CmdHeader) + pins.n * sizeof(CmdTexture) + ncopies * sizeof(CmdEntry) + copy_bytes;
    CmdHeader *h = bytes <= CMD_LIMIT ? malloc(bytes) : NULL;
    if (h) {
        *h = (CmdHeader){CMD_ARCHIVE_V1, ncopies, pins.n, nvn_serial_current(), 0};
        CmdTexture *t = (CmdTexture *)(h + 1);
        for (uint32_t i = 0; i < pins.cap; i++) {
            const tex_t *p = pins.vals[i];
            if (p) *t++ = (CmdTexture){(uintptr_t)p, *p};
        }
        uint8_t *at = (uint8_t *)t;
        for (uint32_t i = 0; i < copy_pages.cap; i++) {
            const copy_bucket *b = copy_pages.vals[i];
            if (!b) continue;
            for (uint32_t j = 0; j < b->n; j++) {
                const cmd_copy *k = &b->v[j];
                size_t len = ((copy_prefix *)k->copy - 1)->bytes;
                *(CmdEntry *)at = (CmdEntry){k->handle, k->lo, k->hi, len};
                at += sizeof(CmdEntry);
                memcpy(at, k->copy, len);
                at += len;
            }
        }
        *size = bytes;
    }
    plat_mutex_unlock(&pin_lock);
    plat_mutex_unlock(&copy_lock);
    if (h) {
        h->crc = archive_crc(h, bytes);
        rt_log("rewind: saved %llu recordings and %llu pins (%.2f MiB)", (unsigned long long)h->count,
               (unsigned long long)h->textures, bytes / 1048576.0);
    }
    return h;
}

static void discard_bucket(void *ptr) {
    copy_bucket *b = ptr;
    free(b->v);
    free(b);
}

static void dispose_map(nvn_hmap *m, void (*destroy)(void *)) {
    nvn_hm_clear(m, destroy);
    free(m->keys);
    free(m->vals);
}

void nvn_recordings_drain(void) {
    gfx_backend()->finish();
    if (gfx_backend()->forget_targets) gfx_backend()->forget_targets();
}

// Validate and relocate into private storage before touching the live tables.
// The caller parks guest threads and drains the backend before installation.
int nvn_recordings_load(const void *src, size_t size, int install) {
    if (size < sizeof(CmdHeader) || size > CMD_LIMIT) return 0;
    CmdHeader *h = malloc(size);
    if (!h) return 0;
    memcpy(h, src, size);
    nvn_hmap ids = {.klen = 8}, textures = {.klen = 8}, handles = {.klen = 8};
    int ok = 0;
    if (h->magic != CMD_ARCHIVE_V1 || h->crc != archive_crc(h, size) ||
        h->textures > (size - sizeof *h) / sizeof(CmdTexture) || h->serial == UINT64_MAX) goto done;
    CmdTexture *t = (CmdTexture *)(h + 1);
    for (uint64_t i = 0; i < h->textures; ++i, ++t) {
        uint64_t serial = t->texture.serial;
        if (!serial || serial > h->serial || !t->id || nvn_hm_get(&ids, &t->id) ||
            nvn_hm_get(&textures, &serial)) goto done;
        tex_t *p = malloc(sizeof *p);
        if (!p) goto done;
        *p = t->texture;
        nvn_hm_put(&ids, &t->id, p);
        nvn_hm_put(&textures, &serial, p);
    }
    uint8_t *at = (uint8_t *)t, *end = (uint8_t *)h + size;
    for (uint64_t i = 0; i < h->count; i++) {
        if ((size_t)(end - at) < sizeof(CmdEntry)) goto done;
        CmdEntry *k = (CmdEntry *)at;
        at += sizeof *k;
        if (k->bytes < 16 || (k->bytes & 7) || k->bytes > (size_t)(end - at) ||
            !k->handle || k->hi < k->lo || k->hi - k->lo > 1 || nvn_hm_get(&handles, &k->handle) ||
            !remap_recording(at, k->bytes, &ids)) goto done;
        nvn_hm_put(&handles, &k->handle, k);
        at += k->bytes;
    }
    if (at != end) goto done;
    if (install) {
        plat_mutex_lock(&copy_lock);
        plat_mutex_lock(&pin_lock);
        free_chain(zombie_sweep(UINT64_MAX));
        nvn_hm_clear(&copy_live, free);
        nvn_hm_clear(&copy_pages, discard_bucket);
        ncopies = copy_bytes = 0;
        dispose_map(&pins, free);
        pins = textures;
        textures = (nvn_hmap){0};
        nvn_serial_advance(h->serial);
        plat_mutex_unlock(&pin_lock);
        plat_mutex_unlock(&copy_lock);
        for (uint32_t i = 0; i < handles.cap; i++) {
            CmdEntry *k = handles.vals[i];
            if (k) copy_add(k->lo, k->hi, flatten_recording((const uint8_t *)(k + 1), k->bytes), k->handle);
        }
        rt_log("rewind: restored %u recordings and %u texture pins", handles.n, ids.n);
    }
    ok = 1;
done:
    dispose_map(&handles, NULL);
    dispose_map(&ids, NULL);
    dispose_map(&textures, free);
    free(h);
    return ok;
}
