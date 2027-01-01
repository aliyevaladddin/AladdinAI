/*
 * xxh3_model.h — deterministic "motor memory" core for AladdinAI.
 *
 * A single-header C11 library built on top of the existing xxh3.h.
 * No third-party dependencies. Optional -lm for the voice DSP (Goertzel).
 *
 * Blocks:
 *   1. Zero-copy binary index: model.bin built by xxh3_model_builder,
 *      mounted with mmap (read-only, shared across threads/processes).
 *   2. Text predictor + context typo corrector (XXH3 word/transition keys).
 *   3. High-band voice fingerprint (2-6 kHz, pre-emphasis + Goertzel).
 *   4. L1 hash helpers for MongoDB memory: fact hash, embedding hash,
 *      small exact-match cache.
 *
 * Build the shared library:
 *     cc -O2 -std=c11 -fPIC -shared -DXXH3_MODEL_IMPLEMENTATION \
 *        xxh3_model.c -o libxxh3_model.so -lm
 * or just run `make` in this directory.
 *
 * xxh3.h lookup order:
 *     - same directory ("xxh3.h")
 *     - ../wrt/xxh3.h (this repository)
 * For a fully standalone release, run `make standalone` to inline xxh3.h.
 */
#ifndef XXH3_MODEL_H
#define XXH3_MODEL_H

#include <stdint.h>
#include <stddef.h>

#if defined(__has_include)
#  if __has_include("xxh3.h")
#    include "xxh3.h"
#  elif __has_include("../wrt/xxh3.h")
#    include "../wrt/xxh3.h"
#  else
#    error "xxh3.h not found next to xxh3_model.h or in ../wrt/"
#  endif
#else
#  include "../wrt/xxh3.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifndef XXH3_MODEL_API
#  define XXH3_MODEL_API
#endif

#define XXH3_MODEL_MAGIC        "XXH3MDL1"
#define XXH3_MODEL_VERSION      1u
#define XXH3_MODEL_MAX_WORD     64u   /* including NUL */
#define XXH3_MODEL_EMPTY_ID     0xFFFFFFFFu

/* Domain-separation seeds for all hashes in the format. */
#define XXH3_SEED_WORD          0x9E3779B97F4A7C15ULL
#define XXH3_SEED_PREDICT       0xD1B54A32D192ED03ULL
#define XXH3_SEED_DELETE        0x94D049BB133111EBULL
#define XXH3_SEED_TEXT          0xA0761D6478BD642FULL
#define XXH3_SEED_EMBED         0xE7037ED1A0B428DBULL
#define XXH3_SEED_VOICE         0x8EBC6AF09C88C6E3ULL

/* Voice fingerprint band. */
#define XXH3_VOICE_BINS         40u
#define XXH3_VOICE_FMIN         1800.0f
#define XXH3_VOICE_FMAX         5800.0f

/* ── On-disk structures (native endianness, packed by natural alignment) ── */

typedef struct {
    char     magic[8];          /* "XXH3MDL1" */
    uint32_t version;           /* XXH3_MODEL_VERSION */
    uint32_t flags;             /* reserved, 0 */
    uint32_t header_size;       /* sizeof(xxh3_model_header_t) */
    uint32_t word_count;
    uint32_t word_slot_count;   /* power of two */
    uint32_t pred_slot_count;   /* power of two */
    uint32_t pair_slot_count;   /* power of two */
    uint32_t del_slot_count;    /* power of two */
    uint32_t top_word_id;       /* most frequent word */
    uint32_t reserved0;
    uint64_t off_words;
    uint64_t off_strings;
    uint64_t len_strings;
    uint64_t off_word_slots;
    uint64_t off_pred;
    uint64_t off_pair;
    uint64_t off_del;
    uint64_t file_size;
    uint64_t total_tokens;
    uint64_t reserved[4];
} xxh3_model_header_t;

typedef struct {
    uint64_t key;       /* transition key */
    uint32_t word_id;   /* next word id; XXH3_MODEL_EMPTY_ID = empty slot */
    uint32_t count;     /* pair count (or best-next count for pred) */
    uint32_t total;     /* total outgoing count for pred table */
    uint32_t flags;     /* 1 = pred entry, 0 = pair entry */
} xxh3_transition_t;

typedef struct {
    uint32_t str_off;   /* offset into strings blob */
    uint32_t len;       /* byte length */
    uint32_t freq;      /* frequency (clamped) */
    uint32_t reserved;
} xxh3_word_t;

typedef struct {
    uint64_t hash;      /* word hash */
    uint32_t word_id;
    uint32_t reserved;
} xxh3_word_slot_t;

typedef struct {
    uint64_t hash;      /* hash of a word with one character removed */
    uint32_t word_id;
    uint32_t reserved;
} xxh3_del_slot_t;

/* ── Runtime model (mmap-backed, read-only) ── */

typedef struct {
    void                    *map;
    size_t                   map_size;
    const xxh3_model_header_t *hdr;
    const xxh3_word_t       *words;
    const char              *strings;
    const xxh3_word_slot_t  *word_slots;
    const xxh3_transition_t *pred;
    const xxh3_transition_t *pair;
    const xxh3_del_slot_t   *del;
} xxh3_model_t;

typedef struct {
    uint64_t key;           /* voice fingerprint key */
    uint64_t bitmask;       /* peak formant bits */
    float    rms;           /* pre-emphasised PCM RMS */
    float    peak_ratio;    /* strongest bin / sum of bins */
    uint16_t frames;
    uint16_t sample_rate;
    uint8_t  bins;          /* active bins in this sample rate */
    uint8_t  active_bins;   /* bins above threshold */
    uint8_t  is_silence;    /* 1 = below silence threshold */
    uint8_t  is_noise;      /* 1 = no clear formant peaks */
} xxh3_voice_fp_t;

/* ── Key derivation (shared by builder and runtime) ── */

static inline uint64_t xxh3_model_word_hash(const char *word, size_t len) {
    return xxh3_XXH3_64bits_withSeed_const(word, len, XXH3_SEED_WORD);
}

static inline uint64_t xxh3_model_pair_key(uint64_t prev_hash, uint64_t next_hash) {
    return xxh3_XXH3_64bits_withSeed_const(&next_hash, sizeof(next_hash), prev_hash);
}

static inline uint64_t xxh3_model_predict_key(uint64_t prev_hash) {
    return xxh3_XXH3_64bits_withSeed_const(&prev_hash, sizeof(prev_hash), XXH3_SEED_PREDICT);
}

static inline uint64_t xxh3_model_delete_hash(const char *deleted, size_t len) {
    return xxh3_XXH3_64bits_withSeed_const(deleted, len, XXH3_SEED_DELETE);
}

static inline size_t xxh3_model_round8(size_t v) {
    return (v + 7u) & ~(size_t)7u;
}

/* ── Public API ── */

/* Zero-copy open. Returns 0 on success, -1 and sets errno on failure. */
XXH3_MODEL_API int  xxh3_model_open(const char *path, xxh3_model_t *out);
XXH3_MODEL_API void xxh3_model_close(xxh3_model_t *m);
XXH3_MODEL_API int  xxh3_model_is_open(const xxh3_model_t *m);

/* Normalise one token (ASCII lower, keeps UTF-8 bytes). Returns length. */
XXH3_MODEL_API size_t xxh3_model_normalize(const char *in, size_t len,
                                           char *out, size_t out_cap);

/* Normalise the last token of a text. Returns length, 0 if none. */
XXH3_MODEL_API size_t xxh3_model_last_word(const char *text, size_t len,
                                           char *out, size_t out_cap);

/* Word id or -1. Token must be normalised. */
XXH3_MODEL_API int xxh3_model_lookup_word(const xxh3_model_t *m,
                                          const char *word, size_t len);

/* Predict the next word after `prev` (or after the last word of `text`).
 * Returns 0 on success and NUL-terminates `out`; -1 if no prediction. */
XXH3_MODEL_API int xxh3_model_predict(const xxh3_model_t *m,
                                      const char *prev, size_t prev_len,
                                      char *out, size_t out_cap);
XXH3_MODEL_API int xxh3_model_predict_text(const xxh3_model_t *m,
                                           const char *text, size_t text_len,
                                           char *out, size_t out_cap);

/* Context typo correction (edit distance 1, incl. adjacent transposition).
 * Returns 0 if the token is already a dictionary word, 1 if corrected,
 * -1 if no candidate was found. `prev` may be NULL/empty. */
XXH3_MODEL_API int xxh3_model_correct(const xxh3_model_t *m,
                                      const char *prev, size_t prev_len,
                                      const char *token, size_t token_len,
                                      char out[XXH3_MODEL_MAX_WORD]);

/* High-band voice fingerprint of mono int16 PCM. Returns 0 or -1. */
XXH3_MODEL_API int xxh3_model_voice_fingerprint(const int16_t *pcm,
                                                size_t nsamples,
                                                int sample_rate,
                                                xxh3_voice_fp_t *out);

/* L1 memory cascade hashes: fact_xxh3 and emb_xxh3. */
XXH3_MODEL_API uint64_t xxh3_model_hash_text(const char *text, size_t len);
XXH3_MODEL_API uint64_t xxh3_model_hash_embedding(const float *vector,
                                                  size_t dim);

/* Small fixed-size exact-match L1 cache (hash -> value). */
typedef struct {
    uint64_t *keys;
    uint64_t *vals;
    uint8_t  *used;
    size_t    cap;      /* power of two */
    size_t    count;
} xxh3_cache_t;

XXH3_MODEL_API int  xxh3_cache_init(xxh3_cache_t *c, size_t capacity);
XXH3_MODEL_API void xxh3_cache_free(xxh3_cache_t *c);
XXH3_MODEL_API int  xxh3_cache_get(const xxh3_cache_t *c, uint64_t key,
                                   uint64_t *value);
XXH3_MODEL_API int  xxh3_cache_put(xxh3_cache_t *c, uint64_t key, uint64_t value);
XXH3_MODEL_API void xxh3_cache_clear(xxh3_cache_t *c);

#ifdef __cplusplus
}
#endif

/* ════════════════════════════════════════════════════════════════════════
 * Implementation (define XXH3_MODEL_IMPLEMENTATION in exactly one .c file)
 * ════════════════════════════════════════════════════════════════════════ */
#ifdef XXH3_MODEL_IMPLEMENTATION

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <math.h>

_Static_assert(sizeof(xxh3_transition_t) == 24, "xxh3_transition_t layout");
_Static_assert(sizeof(xxh3_word_t) == 16, "xxh3_word_t layout");
_Static_assert(sizeof(xxh3_word_slot_t) == 16, "xxh3_word_slot_t layout");
_Static_assert(sizeof(xxh3_del_slot_t) == 16, "xxh3_del_slot_t layout");

static int xxh3_model_is_pow2(uint32_t v) {
    return v != 0 && (v & (v - 1)) == 0;
}

static int xxh3_model_range_ok(uint64_t off, uint64_t len, uint64_t size) {
    return off <= size && len <= size - off;
}

static int xxh3_model_is_word_byte(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c >= 0x80;
}

static char xxh3_model_lower(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : (char)c;
}

int xxh3_model_open(const char *path, xxh3_model_t *out) {
    if (!path || !out) {
        errno = EINVAL;
        return -1;
    }
    memset(out, 0, sizeof(*out));
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return -1;
    }
    struct stat st;
    if (fstat(fd, &st) != 0) {
        int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    if (st.st_size < (off_t)sizeof(xxh3_model_header_t)) {
        close(fd);
        errno = EINVAL;
        return -1;
    }
    size_t size = (size_t)st.st_size;
    void *p = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    int saved = errno;
    close(fd);
    if (p == MAP_FAILED) {
        errno = saved;
        return -1;
    }
    const xxh3_model_header_t *h = (const xxh3_model_header_t *)p;
    int ok = memcmp(h->magic, XXH3_MODEL_MAGIC, 8) == 0 &&
             h->version == XXH3_MODEL_VERSION &&
             h->header_size == sizeof(xxh3_model_header_t) &&
             h->header_size <= size &&
             h->file_size == (uint64_t)size &&
             xxh3_model_is_pow2(h->word_slot_count) &&
             xxh3_model_is_pow2(h->pred_slot_count) &&
             xxh3_model_is_pow2(h->pair_slot_count) &&
             xxh3_model_is_pow2(h->del_slot_count) &&
             h->word_count <= h->word_slot_count &&
             h->top_word_id < h->word_count &&
             xxh3_model_range_ok(h->off_words,
                                 (uint64_t)h->word_count * sizeof(xxh3_word_t), size) &&
             xxh3_model_range_ok(h->off_strings, h->len_strings, size) &&
             xxh3_model_range_ok(h->off_word_slots,
                                 (uint64_t)h->word_slot_count * sizeof(xxh3_word_slot_t), size) &&
             xxh3_model_range_ok(h->off_pred,
                                 (uint64_t)h->pred_slot_count * sizeof(xxh3_transition_t), size) &&
             xxh3_model_range_ok(h->off_pair,
                                 (uint64_t)h->pair_slot_count * sizeof(xxh3_transition_t), size) &&
             xxh3_model_range_ok(h->off_del,
                                 (uint64_t)h->del_slot_count * sizeof(xxh3_del_slot_t), size);
    if (!ok) {
        munmap(p, size);
        errno = EINVAL;
        return -1;
    }
    out->map = p;
    out->map_size = size;
    out->hdr = h;
    out->words = (const xxh3_word_t *)((const char *)p + h->off_words);
    out->strings = (const char *)p + h->off_strings;
    out->word_slots = (const xxh3_word_slot_t *)((const char *)p + h->off_word_slots);
    out->pred = (const xxh3_transition_t *)((const char *)p + h->off_pred);
    out->pair = (const xxh3_transition_t *)((const char *)p + h->off_pair);
    out->del = (const xxh3_del_slot_t *)((const char *)p + h->off_del);
    return 0;
}

void xxh3_model_close(xxh3_model_t *m) {
    if (!m) {
        return;
    }
    if (m->map && m->map_size) {
        munmap(m->map, m->map_size);
    }
    memset(m, 0, sizeof(*m));
}

int xxh3_model_is_open(const xxh3_model_t *m) {
    return m && m->map && m->hdr;
}

size_t xxh3_model_normalize(const char *in, size_t len, char *out, size_t out_cap) {
    if (!in || !out || out_cap == 0) {
        return 0;
    }
    size_t i = 0;
    while (i < len && !xxh3_model_is_word_byte((unsigned char)in[i])) {
        i++;
    }
    size_t n = 0;
    while (i < len && xxh3_model_is_word_byte((unsigned char)in[i])) {
        if (n + 1 < out_cap) {
            out[n++] = xxh3_model_lower((unsigned char)in[i]);
        } else {
            /* Too long for the dictionary: consume the rest, keep truncated. */
            n = out_cap;
            break;
        }
        i++;
    }
    if (n == out_cap && out_cap > 0) {
        /* Mark overflow by returning 0: token is longer than any stored word. */
        out[out_cap - 1] = '\0';
        return 0;
    }
    out[n] = '\0';
    return n;
}

size_t xxh3_model_last_word(const char *text, size_t len, char *out, size_t out_cap) {
    if (!text || !out || out_cap == 0) {
        return 0;
    }
    char token[XXH3_MODEL_MAX_WORD];
    size_t token_len = 0;
    size_t best = 0;
    size_t i = 0;
    while (i <= len) {
        unsigned char c = (i < len) ? (unsigned char)text[i] : 0;
        if (i < len && xxh3_model_is_word_byte(c)) {
            if (token_len + 1 < sizeof(token)) {
                token[token_len++] = xxh3_model_lower(c);
            } else {
                token_len = sizeof(token); /* overflow marker */
            }
        } else {
            if (token_len > 0 && token_len < sizeof(token)) {
                size_t copy = token_len < out_cap - 1 ? token_len : out_cap - 1;
                memcpy(out, token, copy);
                out[copy] = '\0';
                best = copy;
            }
            token_len = 0;
            if (i == len) {
                break;
            }
        }
        i++;
    }
    if (best == 0 && out_cap > 0) {
        out[0] = '\0';
    }
    return best;
}

static const xxh3_word_t *xxh3_model_word_at(const xxh3_model_t *m, uint32_t id) {
    return &m->words[id];
}

static uint32_t xxh3_model_find_word(const xxh3_model_t *m, const char *w,
                                     size_t len, uint64_t h) {
    uint32_t mask = m->hdr->word_slot_count - 1;
    uint32_t i = (uint32_t)(h ^ (h >> 32)) & mask;
    uint32_t slots = m->hdr->word_slot_count;
    for (uint32_t n = 0; n < slots; n++) {
        const xxh3_word_slot_t *s = &m->word_slots[i];
        if (s->word_id == XXH3_MODEL_EMPTY_ID) {
            return XXH3_MODEL_EMPTY_ID;
        }
        if (s->hash == h && s->word_id < m->hdr->word_count) {
            const xxh3_word_t *rec = &m->words[s->word_id];
            if (rec->len == len &&
                memcmp(m->strings + rec->str_off, w, len) == 0) {
                return s->word_id;
            }
        }
        i = (i + 1u) & mask;
    }
    return XXH3_MODEL_EMPTY_ID;
}

int xxh3_model_lookup_word(const xxh3_model_t *m, const char *word, size_t len) {
    if (!m || !m->map || !word || len == 0 || len >= XXH3_MODEL_MAX_WORD) {
        return -1;
    }
    uint32_t id = xxh3_model_find_word(m, word, len,
                                       xxh3_model_word_hash(word, len));
    return id == XXH3_MODEL_EMPTY_ID ? -1 : (int)id;
}

static const xxh3_transition_t *xxh3_model_find_trans(const xxh3_transition_t *tab,
                                                      uint32_t slots,
                                                      uint64_t key) {
    if (!tab || slots == 0) {
        return NULL;
    }
    uint32_t mask = slots - 1;
    uint32_t i = (uint32_t)(key ^ (key >> 32)) & mask;
    for (uint32_t n = 0; n < slots; n++) {
        const xxh3_transition_t *e = &tab[i];
        if (e->word_id == XXH3_MODEL_EMPTY_ID) {
            return NULL;
        }
        if (e->key == key) {
            return e;
        }
        i = (i + 1u) & mask;
    }
    return NULL;
}

static int xxh3_model_copy_word(const xxh3_model_t *m, uint32_t id,
                                char *out, size_t out_cap) {
    if (!out || out_cap == 0 || id >= m->hdr->word_count) {
        return -1;
    }
    const xxh3_word_t *rec = xxh3_model_word_at(m, id);
    size_t n = rec->len < out_cap - 1 ? rec->len : out_cap - 1;
    memcpy(out, m->strings + rec->str_off, n);
    out[n] = '\0';
    return 0;
}

static int xxh3_model_predict_from_id(const xxh3_model_t *m, uint32_t prev_id,
                                      char *out, size_t out_cap) {
    const xxh3_word_t *rec = xxh3_model_word_at(m, prev_id);
    uint64_t h = xxh3_model_word_hash(m->strings + rec->str_off, rec->len);
    const xxh3_transition_t *e = xxh3_model_find_trans(
        m->pred, m->hdr->pred_slot_count, xxh3_model_predict_key(h));
    if (!e) {
        return -1;
    }
    return xxh3_model_copy_word(m, e->word_id, out, out_cap);
}

int xxh3_model_predict(const xxh3_model_t *m, const char *prev, size_t prev_len,
                       char *out, size_t out_cap) {
    if (!m || !m->map || !out || out_cap == 0) {
        return -1;
    }
    if (!prev || prev_len == 0) {
        return xxh3_model_copy_word(m, m->hdr->top_word_id, out, out_cap);
    }
    char word[XXH3_MODEL_MAX_WORD];
    size_t len = xxh3_model_last_word(prev, prev_len, word, sizeof(word));
    if (len == 0) {
        return xxh3_model_copy_word(m, m->hdr->top_word_id, out, out_cap);
    }
    uint32_t id = xxh3_model_find_word(m, word, len, xxh3_model_word_hash(word, len));
    if (id == XXH3_MODEL_EMPTY_ID) {
        return -1;
    }
    return xxh3_model_predict_from_id(m, id, out, out_cap);
}

int xxh3_model_predict_text(const xxh3_model_t *m, const char *text, size_t text_len,
                            char *out, size_t out_cap) {
    if (!m || !m->map || !text || !out || out_cap == 0) {
        return -1;
    }
    char last[XXH3_MODEL_MAX_WORD];
    size_t len = xxh3_model_last_word(text, text_len, last, sizeof(last));
    if (len == 0) {
        return xxh3_model_copy_word(m, m->hdr->top_word_id, out, out_cap);
    }
    return xxh3_model_predict(m, last, len, out, out_cap);
}

static int xxh3_model_edit_le1(const char *a, size_t la,
                               const char *b, size_t lb) {
    if (la > lb) {
        const char *t = a; a = b; b = t;
        size_t tl = la; la = lb; lb = tl;
    }
    if (lb - la > 1) {
        return 0;
    }
    if (la == lb) {
        size_t i = 0;
        while (i < la && a[i] == b[i]) {
            i++;
        }
        if (i == la) {
            return 1;
        }
        size_t j = i + 1;
        while (j < la && a[j] == b[j]) {
            j++;
        }
        if (j == la) {
            return 1;
        }
        if (j == i + 1 && a[i] == b[i + 1] && a[i + 1] == b[i]) {
            j = i + 2;
            while (j < la && a[j] == b[j]) {
                j++;
            }
            return j == la;
        }
        return 0;
    }
    /* lb == la + 1: one character inserted in b */
    size_t i = 0;
    while (i < la && a[i] == b[i]) {
        i++;
    }
    size_t j = i;
    while (j < la && a[j] == b[j + 1]) {
        j++;
    }
    return j == la;
}

typedef struct {
    int      found;
    uint32_t id;
    uint32_t bg;
    uint32_t freq;
} xxh3_best_candidate_t;

static void xxh3_model_consider(const xxh3_model_t *m,
                                xxh3_best_candidate_t *best,
                                uint32_t id,
                                uint64_t prev_hash, int has_prev,
                                const char *token, size_t token_len) {
    if (id >= m->hdr->word_count) {
        return;
    }
    const xxh3_word_t *rec = &m->words[id];
    /* Hard verification: reject hash collisions, keep distance <= 1 only. */
    if (!xxh3_model_edit_le1(token, token_len,
                             m->strings + rec->str_off, rec->len)) {
        return;
    }
    uint32_t bg = 0;
    if (has_prev) {
        uint64_t next_hash = xxh3_model_word_hash(m->strings + rec->str_off, rec->len);
        const xxh3_transition_t *e = xxh3_model_find_trans(
            m->pair, m->hdr->pair_slot_count,
            xxh3_model_pair_key(prev_hash, next_hash));
        if (e) {
            bg = e->count;
        }
    }
    int better = !best->found ||
                 bg > best->bg ||
                 (bg == best->bg && rec->freq > best->freq) ||
                 (bg == best->bg && rec->freq == best->freq && id < best->id);
    if (better) {
        best->found = 1;
        best->id = id;
        best->bg = bg;
        best->freq = rec->freq;
    }
}

static void xxh3_model_scan_deletions(const xxh3_model_t *m,
                                      xxh3_best_candidate_t *best,
                                      uint64_t del_hash,
                                      uint64_t prev_hash, int has_prev,
                                      const char *token, size_t token_len) {
    uint32_t mask = m->hdr->del_slot_count - 1;
    uint32_t slots = m->hdr->del_slot_count;
    uint32_t i = (uint32_t)(del_hash ^ (del_hash >> 32)) & mask;
    for (uint32_t n = 0; n < slots; n++) {
        const xxh3_del_slot_t *s = &m->del[i];
        if (s->word_id == XXH3_MODEL_EMPTY_ID) {
            return;
        }
        if (s->hash == del_hash) {
            xxh3_model_consider(m, best, s->word_id, prev_hash, has_prev,
                                token, token_len);
        }
        i = (i + 1u) & mask;
    }
}

int xxh3_model_correct(const xxh3_model_t *m, const char *prev, size_t prev_len,
                       const char *token, size_t token_len,
                       char out[XXH3_MODEL_MAX_WORD]) {
    if (!m || !m->map || !token || !out) {
        return -1;
    }
    char tok[XXH3_MODEL_MAX_WORD];
    size_t len = xxh3_model_normalize(token, token_len, tok, sizeof(tok));
    if (len == 0) {
        out[0] = '\0';
        return -1;
    }
    uint64_t thash = xxh3_model_word_hash(tok, len);
    uint32_t exact = xxh3_model_find_word(m, tok, len, thash);
    if (exact != XXH3_MODEL_EMPTY_ID) {
        return xxh3_model_copy_word(m, exact, out, XXH3_MODEL_MAX_WORD) == 0 ? 0 : -1;
    }

    uint64_t prev_hash = 0;
    int has_prev = 0;
    if (prev && prev_len > 0) {
        char pword[XXH3_MODEL_MAX_WORD];
        size_t plen = xxh3_model_last_word(prev, prev_len, pword, sizeof(pword));
        if (plen > 0) {
            uint64_t ph = xxh3_model_word_hash(pword, plen);
            if (xxh3_model_find_word(m, pword, plen, ph) != XXH3_MODEL_EMPTY_ID) {
                prev_hash = ph;
                has_prev = 1;
            }
        }
    }

    xxh3_best_candidate_t best;
    memset(&best, 0, sizeof(best));

    /* Candidate one character longer: token is the deletion of a word. */
    xxh3_model_scan_deletions(m, &best, xxh3_model_delete_hash(tok, len),
                              prev_hash, has_prev, tok, len);

    if (len <= 1) {
        /* No useful single-char deletions below length 1. */
    } else {
        char del[XXH3_MODEL_MAX_WORD];
        for (size_t p = 0; p < len; p++) {
            size_t dl = 0;
            for (size_t q = 0; q < len; q++) {
                if (q != p) {
                    del[dl++] = tok[q];
                }
            }
            uint64_t dh = xxh3_model_word_hash(del, dl);
            uint32_t wid = xxh3_model_find_word(m, del, dl, dh);
            if (wid != XXH3_MODEL_EMPTY_ID) {
                xxh3_model_consider(m, &best, wid, prev_hash, has_prev, tok, len);
            }
            xxh3_model_scan_deletions(m, &best,
                                      xxh3_model_delete_hash(del, dl),
                                      prev_hash, has_prev, tok, len);
        }
    }

    if (!best.found) {
        out[0] = '\0';
        return -1;
    }
    return xxh3_model_copy_word(m, best.id, out, XXH3_MODEL_MAX_WORD) == 0 ? 1 : -1;
}

int xxh3_model_voice_fingerprint(const int16_t *pcm, size_t nsamples,
                                 int sample_rate, xxh3_voice_fp_t *out) {
    if (!pcm || !out || sample_rate <= 0) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (nsamples < 64) {
        out->is_silence = 1;
        return -1;
    }
    const size_t frame_len = 512;
    const double alpha = 0.97;
    const double pi = 3.14159265358979323846;

    double coef[XXH3_VOICE_BINS];
    int valid_bins = 0;
    for (size_t k = 0; k < XXH3_VOICE_BINS; k++) {
        double f = XXH3_VOICE_FMIN +
                   (XXH3_VOICE_FMAX - XXH3_VOICE_FMIN) *
                   ((double)k / (double)(XXH3_VOICE_BINS - 1));
        if (f < (double)sample_rate * 0.45) {
            coef[k] = 2.0 * cos(2.0 * pi * f / (double)sample_rate);
            valid_bins++;
        } else {
            coef[k] = 0.0;
        }
    }
    if (valid_bins < 2) {
        out->is_silence = 1;
        return -1;
    }

    double energy[XXH3_VOICE_BINS];
    double window[512];
    for (size_t i = 0; i < frame_len; i++) {
        window[i] = 0.5 - 0.5 * cos(2.0 * pi * (double)i / (double)(frame_len - 1));
    }
    memset(energy, 0, sizeof(energy));

    double sum_sq = 0.0;
    double prev_in = 0.0;
    size_t frames = 0;
    for (size_t off = 0; off < nsamples; off += frame_len) {
        size_t n = nsamples - off < frame_len ? nsamples - off : frame_len;
        double buf[512];
        for (size_t i = 0; i < n; i++) {
            double x = (double)pcm[off + i];
            double y = x - alpha * prev_in;
            prev_in = x;
            sum_sq += y * y;
            buf[i] = y;
        }
        for (size_t k = 0; k < XXH3_VOICE_BINS; k++) {
            if (coef[k] == 0.0) {
                continue;
            }
            double s0 = 0.0, s1 = 0.0, s2 = 0.0;
            for (size_t i = 0; i < n; i++) {
                double s = buf[i] * window[i];
                s0 = s + coef[k] * s1 - s2;
                s2 = s1;
                s1 = s0;
            }
            energy[k] += s1 * s1 + s2 * s2 - coef[k] * s1 * s2;
        }
        frames++;
    }

    double rms = sqrt(sum_sq / (double)nsamples);
    out->rms = (float)rms;
    out->frames = (uint16_t)(frames > 65535 ? 65535 : frames);
    out->sample_rate = (uint16_t)(sample_rate > 65535 ? 65535 : sample_rate);
    out->bins = (uint8_t)valid_bins;

    double peak = 0.0;
    double total = 0.0;
    for (size_t k = 0; k < XXH3_VOICE_BINS; k++) {
        if (energy[k] < 0.0) {
            energy[k] = 0.0;
        }
        if (energy[k] > peak) {
            peak = energy[k];
        }
        total += energy[k];
    }

    /* Silence: below ~-54 dBFS on the pre-emphasised signal. Calibrated on
     * 16 kHz ffmpeg speech plus pink/white noise: quiet speech sits at rms
     * ~140, while room noise is ~75 and still gets caught by the noise check. */
    if (rms < 64.0 || peak <= 0.0 || total <= 0.0) {
        out->is_silence = 1;
        out->is_noise = 1;
        out->peak_ratio = 0.0f;
        return 0;
    }

    uint64_t mask = 0;
    uint8_t active = 0;
    unsigned char quant[XXH3_VOICE_BINS];
    memset(quant, 0, sizeof(quant));
    for (size_t k = 0; k < XXH3_VOICE_BINS; k++) {
        if (coef[k] == 0.0) {
            continue;
        }
        double rel = energy[k] / peak;
        double q = rel * 255.0;
        if (q > 255.0) {
            q = 255.0;
        }
        quant[k] = (unsigned char)(q + 0.5);
        if (rel >= 0.25) {
            mask |= (uint64_t)1u << k;
            active++;
        }
    }
    out->bitmask = mask;
    out->active_bins = active;
    double peak_ratio = peak / total;
    out->peak_ratio = (float)peak_ratio;
    /* Noise: too few or too many active bins, or a flat spectrum (no clear
     * formant peaks). Speech measured 0.07-0.17 peak_ratio and 10-24 active
     * bins; pink/white noise measured 0.03-0.05 and 33-40 active bins. */
    if (active < 2 || peak_ratio < 0.05 ||
        (uint32_t)active * 5u >= (uint32_t)valid_bins * 4u) {
        out->is_noise = 1;
    }

    unsigned char packed[8 + XXH3_VOICE_BINS];
    for (size_t i = 0; i < 8; i++) {
        packed[i] = (unsigned char)((mask >> (8u * i)) & 0xFFu);
    }
    memcpy(packed + 8, quant, XXH3_VOICE_BINS);
    out->key = xxh3_XXH3_64bits_withSeed_const(packed, sizeof(packed),
                                               XXH3_SEED_VOICE);
    return 0;
}

uint64_t xxh3_model_hash_text(const char *text, size_t len) {
    if (!text) {
        len = 0;
    }
    return xxh3_XXH3_64bits_withSeed_const(text ? text : "", len, XXH3_SEED_TEXT);
}

uint64_t xxh3_model_hash_embedding(const float *vector, size_t dim) {
    if (!vector || dim == 0) {
        return xxh3_XXH3_64bits_withSeed_const("", 0, XXH3_SEED_EMBED);
    }
    return xxh3_XXH3_64bits_withSeed_const(vector, dim * sizeof(float),
                                           XXH3_SEED_EMBED);
}

int xxh3_cache_init(xxh3_cache_t *c, size_t capacity) {
    if (!c || capacity == 0) {
        errno = EINVAL;
        return -1;
    }
    size_t cap = 16;
    while (cap < capacity) {
        if (cap > (SIZE_MAX / 2)) {
            errno = ENOMEM;
            return -1;
        }
        cap <<= 1;
    }
    c->keys = (uint64_t *)calloc(cap, sizeof(uint64_t));
    c->vals = (uint64_t *)calloc(cap, sizeof(uint64_t));
    c->used = (uint8_t *)calloc(cap, 1);
    if (!c->keys || !c->vals || !c->used) {
        free(c->keys);
        free(c->vals);
        free(c->used);
        memset(c, 0, sizeof(*c));
        errno = ENOMEM;
        return -1;
    }
    c->cap = cap;
    c->count = 0;
    return 0;
}

void xxh3_cache_free(xxh3_cache_t *c) {
    if (!c) {
        return;
    }
    free(c->keys);
    free(c->vals);
    free(c->used);
    memset(c, 0, sizeof(*c));
}

void xxh3_cache_clear(xxh3_cache_t *c) {
    if (!c || !c->used) {
        return;
    }
    memset(c->used, 0, c->cap);
    c->count = 0;
}

int xxh3_cache_get(const xxh3_cache_t *c, uint64_t key, uint64_t *value) {
    if (!c || !c->used || c->cap == 0 || c->count == 0) {
        return 0;
    }
    size_t mask = c->cap - 1;
    size_t i = (size_t)(key ^ (key >> 32)) & mask;
    for (size_t n = 0; n < c->cap; n++) {
        if (!c->used[i]) {
            return 0;
        }
        if (c->keys[i] == key) {
            if (value) {
                *value = c->vals[i];
            }
            return 1;
        }
        i = (i + 1u) & mask;
    }
    return 0;
}

int xxh3_cache_put(xxh3_cache_t *c, uint64_t key, uint64_t value) {
    if (!c || !c->used || c->cap == 0) {
        return -1;
    }
    if (c->count * 4 >= c->cap * 3) {
        return -1; /* full enough; caller may clear or grow */
    }
    size_t mask = c->cap - 1;
    size_t i = (size_t)(key ^ (key >> 32)) & mask;
    for (size_t n = 0; n < c->cap; n++) {
        if (!c->used[i]) {
            c->used[i] = 1;
            c->keys[i] = key;
            c->vals[i] = value;
            c->count++;
            return 0;
        }
        if (c->keys[i] == key) {
            c->vals[i] = value;
            return 0;
        }
        i = (i + 1u) & mask;
    }
    return -1;
}

#endif /* XXH3_MODEL_IMPLEMENTATION */
#endif /* XXH3_MODEL_H */
