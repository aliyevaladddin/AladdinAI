/*
 * xxh3_model_builder.c — compiles dictionary.txt + text corpora into model.bin.
 *
 * Usage:
 *     xxh3_model_builder -d dictionary.txt -o model.bin corpus1.txt [corpus2.txt ...]
 *
 * dictionary.txt format: one word per line, optional frequency:
 *     the 226129150
 *
 * The output layout matches xxh3_model.h exactly and is mmap-ready.
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "xxh3_model.h"

/* ── Dynamic word vector ── */
typedef struct {
    char    *word;
    uint32_t len;
    uint64_t freq; /* clamped to uint32 when stored */
    uint64_t hash;
} bword_t;

typedef struct {
    bword_t *items;
    size_t   count;
    size_t   cap;
} bwords_t;

static int bwords_push(bwords_t *w, const char *s, size_t len, uint64_t freq) {
    if (w->count == w->cap) {
        size_t ncap = w->cap ? w->cap * 2 : 1024;
        bword_t *ni = (bword_t *)realloc(w->items, ncap * sizeof(bword_t));
        if (!ni) {
            return -1;
        }
        w->items = ni;
        w->cap = ncap;
    }
    char *copy = (char *)malloc(len + 1);
    if (!copy) {
        return -1;
    }
    memcpy(copy, s, len);
    copy[len] = '\0';
    bword_t *b = &w->items[w->count];
    b->word = copy;
    b->len = (uint32_t)len;
    b->freq = freq;
    b->hash = xxh3_model_word_hash(copy, len);
    w->count++;
    return 0;
}

/* ── Open-addressed hash -> word-id map (duplicates allowed, strings verified) ── */
typedef struct {
    uint64_t hash;
    uint32_t id;
    uint32_t used;
} slot_t;

typedef struct {
    slot_t  *slots;
    size_t   cap;
    size_t   count;
} wmap_t;

static size_t pow2_at_least(size_t need) {
    size_t cap = 16;
    while (cap < need) {
        cap <<= 1;
    }
    return cap;
}

static int wmap_init(wmap_t *m, size_t cap) {
    m->cap = pow2_at_least(cap);
    m->count = 0;
    m->slots = (slot_t *)calloc(m->cap, sizeof(slot_t));
    return m->slots ? 0 : -1;
}

static int wmap_rehash(wmap_t *m, size_t ncap) {
    slot_t *ns = (slot_t *)calloc(ncap, sizeof(slot_t));
    if (!ns) {
        return -1;
    }
    size_t mask = ncap - 1;
    for (size_t k = 0; k < m->cap; k++) {
        if (!m->slots[k].used) {
            continue;
        }
        size_t i = (size_t)(m->slots[k].hash ^ (m->slots[k].hash >> 32)) & mask;
        while (ns[i].used) {
            i = (i + 1) & mask;
        }
        ns[i] = m->slots[k];
    }
    free(m->slots);
    m->slots = ns;
    m->cap = ncap;
    return 0;
}

static uint32_t wmap_id_by_hash(const wmap_t *m, const bwords_t *w,
                                uint64_t hash) {
    size_t mask = m->cap - 1;
    size_t i = (size_t)(hash ^ (hash >> 32)) & mask;
    for (size_t n = 0; n < m->cap; n++) {
        const slot_t *s = &m->slots[i];
        if (!s->used) {
            return UINT32_MAX;
        }
        if (s->hash == hash && s->id < w->count) {
            return s->id;
        }
        i = (i + 1) & mask;
    }
    return UINT32_MAX;
}

static void wmap_free(wmap_t *m) {
    free(m->slots);
    memset(m, 0, sizeof(*m));
}

/* Returns index into bwords, or UINT32_MAX if absent. */
static uint32_t bwords_find(const bwords_t *w, const wmap_t *m,
                            const char *s, size_t len, uint64_t hash) {
    size_t mask = m->cap - 1;
    size_t i = (size_t)(hash ^ (hash >> 32)) & mask;
    for (size_t n = 0; n < m->cap; n++) {
        const slot_t *slot = &m->slots[i];
        if (!slot->used) {
            return UINT32_MAX;
        }
        if (slot->hash == hash && slot->id < w->count) {
            const bword_t *b = &w->items[slot->id];
            if (b->len == len && memcmp(b->word, s, len) == 0) {
                return slot->id;
            }
        }
        i = (i + 1) & mask;
    }
    return UINT32_MAX;
}

static int wmap_insert(wmap_t *m, const bwords_t *w, uint32_t id, uint64_t hash) {
    if (m->count * 10 >= m->cap * 6) {
        if (wmap_rehash(m, m->cap * 2) != 0) {
            return -1;
        }
    }
    size_t mask = m->cap - 1;
    size_t i = (size_t)(hash ^ (hash >> 32)) & mask;
    while (m->slots[i].used) {
        i = (i + 1) & mask;
    }
    m->slots[i].used = 1;
    m->slots[i].hash = hash;
    m->slots[i].id = id;
    m->count++;
    (void)w;
    return 0;
}

/* Ensure word exists, return its current index (may grow). */
static int64_t words_intern(bwords_t *w, wmap_t *map,
                            const char *s, size_t len, uint64_t freq,
                            int add_new_with_freq) {
    uint64_t h = xxh3_model_word_hash(s, len);
    uint32_t found = bwords_find(w, map, s, len, h);
    if (found != UINT32_MAX) {
        if (freq > w->items[found].freq) {
            w->items[found].freq = freq;
        }
        return (int64_t)found;
    }
    if (!add_new_with_freq && freq == 0) {
        return -1;
    }
    uint32_t id = (uint32_t)w->count;
    if (bwords_push(w, s, len, freq) != 0) {
        return -1;
    }
    if (wmap_insert(map, w, id, h) != 0) {
        return -1;
    }
    return (int64_t)id;
}

/* ── Pair count map: pair_key -> {next_hash, count} ── */
typedef struct {
    uint64_t key;
    uint64_t next_hash;
    uint32_t count;
    uint32_t used;
} pair_slot_t;

typedef struct {
    pair_slot_t *slots;
    size_t       cap;
    size_t       count;
} pmap_t;

static int pmap_init(pmap_t *m, size_t cap) {
    m->cap = pow2_at_least(cap);
    m->count = 0;
    m->slots = (pair_slot_t *)calloc(m->cap, sizeof(pair_slot_t));
    return m->slots ? 0 : -1;
}

static int pmap_rehash(pmap_t *m, size_t ncap) {
    pair_slot_t *ns = (pair_slot_t *)calloc(ncap, sizeof(pair_slot_t));
    if (!ns) {
        return -1;
    }
    size_t mask = ncap - 1;
    for (size_t k = 0; k < m->cap; k++) {
        if (!m->slots[k].used) {
            continue;
        }
        size_t i = (size_t)(m->slots[k].key ^ (m->slots[k].key >> 32)) & mask;
        while (ns[i].used) {
            i = (i + 1) & mask;
        }
        ns[i] = m->slots[k];
    }
    free(m->slots);
    m->slots = ns;
    m->cap = ncap;
    return 0;
}

static void pmap_free(pmap_t *m) {
    free(m->slots);
    memset(m, 0, sizeof(*m));
}

static int pmap_add(pmap_t *m, uint64_t key, uint64_t next_hash,
                    uint32_t *out_count) {
    if (m->count * 10 >= m->cap * 6) {
        if (pmap_rehash(m, m->cap * 2) != 0) {
            return -1;
        }
    }
    size_t mask = m->cap - 1;
    size_t i = (size_t)(key ^ (key >> 32)) & mask;
    for (size_t n = 0; n < m->cap; n++) {
        if (!m->slots[i].used) {
            m->slots[i].used = 1;
            m->slots[i].key = key;
            m->slots[i].next_hash = next_hash;
            m->slots[i].count = 1;
            m->count++;
            if (out_count) {
                *out_count = 1;
            }
            return 0;
        }
        if (m->slots[i].key == key) {
            if (m->slots[i].count != UINT32_MAX) {
                m->slots[i].count++;
            }
            if (out_count) {
                *out_count = m->slots[i].count;
            }
            return 0;
        }
        i = (i + 1) & mask;
    }
    return -1;
}

/* ── Prediction map: prev_hash -> best next_hash/count + total ── */
typedef struct {
    uint64_t prev_hash;
    uint64_t best_next_hash;
    uint32_t best_count;
    uint32_t total;
    uint32_t used;
} pred_slot_t;

typedef struct {
    pred_slot_t *slots;
    size_t       cap;
    size_t       count;
} predmap_t;

static int predmap_init(predmap_t *m, size_t cap) {
    m->cap = pow2_at_least(cap);
    m->count = 0;
    m->slots = (pred_slot_t *)calloc(m->cap, sizeof(pred_slot_t));
    return m->slots ? 0 : -1;
}

static int predmap_rehash(predmap_t *m, size_t ncap) {
    pred_slot_t *ns = (pred_slot_t *)calloc(ncap, sizeof(pred_slot_t));
    if (!ns) {
        return -1;
    }
    size_t mask = ncap - 1;
    for (size_t k = 0; k < m->cap; k++) {
        if (!m->slots[k].used) {
            continue;
        }
        size_t i = (size_t)(m->slots[k].prev_hash ^ (m->slots[k].prev_hash >> 32)) & mask;
        while (ns[i].used) {
            i = (i + 1) & mask;
        }
        ns[i] = m->slots[k];
    }
    free(m->slots);
    m->slots = ns;
    m->cap = ncap;
    return 0;
}

static void predmap_free(predmap_t *m) {
    free(m->slots);
    memset(m, 0, sizeof(*m));
}

static int predmap_add(predmap_t *m, uint64_t prev_hash, uint64_t next_hash,
                       uint32_t pair_count) {
    if (m->count * 10 >= m->cap * 6) {
        if (predmap_rehash(m, m->cap * 2) != 0) {
            return -1;
        }
    }
    size_t mask = m->cap - 1;
    size_t i = (size_t)(prev_hash ^ (prev_hash >> 32)) & mask;
    for (size_t n = 0; n < m->cap; n++) {
        if (!m->slots[i].used) {
            pred_slot_t *s = &m->slots[i];
            s->used = 1;
            s->prev_hash = prev_hash;
            s->best_next_hash = next_hash;
            s->best_count = pair_count;
            s->total = 1;
            m->count++;
            return 0;
        }
        pred_slot_t *s = &m->slots[i];
        if (s->prev_hash == prev_hash) {
            if (s->total != UINT32_MAX) {
                s->total++;
            }
            if (pair_count > s->best_count) {
                s->best_count = pair_count;
                s->best_next_hash = next_hash;
            }
            return 0;
        }
        i = (i + 1) & mask;
    }
    return -1;
}

/* ── Tokenization ── */
static int is_word_byte(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c >= 0x80;
}

static char lower_ascii(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : (char)c;
}

typedef struct {
    bwords_t *words;
    wmap_t   *wmap;
    pmap_t   *pairs;
    predmap_t *preds;
    uint64_t  total_tokens;
    uint64_t  prev_hash;
    int       has_prev;
} ctx_t;

static int feed_token(ctx_t *c, const char *tok, size_t len) {
    if (len == 0 || len >= XXH3_MODEL_MAX_WORD) {
        return 0;
    }
    int64_t id = words_intern(c->words, c->wmap, tok, len, 1, 1);
    if (id < 0) {
        return -1;
    }
    uint64_t h = c->words->items[id].hash;
    if (c->has_prev) {
        uint32_t pair_count = 0;
        if (pmap_add(c->pairs, xxh3_model_pair_key(c->prev_hash, h), h,
                     &pair_count) != 0) {
            return -1;
        }
        if (predmap_add(c->preds, c->prev_hash, h, pair_count) != 0) {
            return -1;
        }
    }
    c->prev_hash = h;
    c->has_prev = 1;
    c->total_tokens++;
    return 0;
}

static int feed_corpus_file(ctx_t *c, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "xxh3_model_builder: cannot open %s: %s\n",
                path, strerror(errno));
        return -1;
    }
    char tok[XXH3_MODEL_MAX_WORD];
    size_t len = 0;
    int overflow = 0;
    int ch;
    while ((ch = fgetc(f)) != EOF) {
        unsigned char uc = (unsigned char)ch;
        if (is_word_byte(uc)) {
            if (!overflow) {
                if (len + 1 < sizeof(tok)) {
                    tok[len++] = lower_ascii(uc);
                } else {
                    overflow = 1;
                }
            }
        } else {
            if (!overflow && len > 0) {
                if (feed_token(c, tok, len) != 0) {
                    fclose(f);
                    return -1;
                }
            }
            len = 0;
            overflow = 0;
        }
    }
    if (!overflow && len > 0) {
        if (feed_token(c, tok, len) != 0) {
            fclose(f);
            return -1;
        }
    }
    fclose(f);
    return 0;
}

static int feed_dictionary_file(ctx_t *c, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "xxh3_model_builder: cannot open %s: %s\n",
                path, strerror(errno));
        return -1;
    }
    char *line = NULL;
    size_t cap = 0;
    ssize_t n;
    while ((n = getline(&line, &cap, f)) >= 0) {
        char tok[XXH3_MODEL_MAX_WORD];
        size_t len = 0;
        ssize_t i = 0;
        while (i < n && !is_word_byte((unsigned char)line[i])) {
            i++;
        }
        int overflow = 0;
        while (i < n && is_word_byte((unsigned char)line[i])) {
            if (len + 1 < sizeof(tok)) {
                tok[len++] = lower_ascii((unsigned char)line[i]);
            } else {
                overflow = 1;
            }
            i++;
        }
        if (len == 0 || overflow) {
            continue;
        }
        while (i < n && (line[i] == ' ' || line[i] == '\t')) {
            i++;
        }
        uint64_t freq = 1;
        if (i < n && line[i] >= '0' && line[i] <= '9') {
            char *end = NULL;
            unsigned long long v = strtoull(line + i, &end, 10);
            if (end != line + i) {
                freq = (uint64_t)v;
            }
        }
        if (freq == 0) {
            freq = 1;
        }
        if (words_intern(c->words, c->wmap, tok, len, freq, 1) < 0) {
            free(line);
            fclose(f);
            return -1;
        }
    }
    free(line);
    fclose(f);
    return 0;
}

static int cmp_bword(const void *a, const void *b) {
    const bword_t *x = (const bword_t *)a;
    const bword_t *y = (const bword_t *)b;
    if (x->freq != y->freq) {
        return x->freq > y->freq ? -1 : 1;
    }
    size_t min = x->len < y->len ? x->len : y->len;
    int c = memcmp(x->word, y->word, min);
    if (c != 0) {
        return c;
    }
    return x->len < y->len ? -1 : (x->len > y->len ? 1 : 0);
}

static uint32_t clamp_u32(uint64_t v) {
    return v > UINT32_MAX ? UINT32_MAX : (uint32_t)v;
}

static int write_section(FILE *f, const void *data, size_t len,
                         size_t *cur_off, size_t target_off) {
    if (target_off > *cur_off) {
        size_t pad = target_off - *cur_off;
        static const unsigned char zeros[8] = {0};
        size_t done = 0;
        while (done < pad) {
            size_t chunk = pad - done < sizeof(zeros) ? pad - done : sizeof(zeros);
            if (fwrite(zeros, 1, chunk, f) != chunk) {
                return -1;
            }
            done += chunk;
        }
        *cur_off = target_off;
    }
    if (len > 0 && fwrite(data, 1, len, f) != len) {
        return -1;
    }
    *cur_off += len;
    return 0;
}

typedef struct {
    char    *out_path;
    char    *dict_path;
    char   **corpora;
    size_t   corpora_n;
} args_t;

static int parse_args(int argc, char **argv, args_t *a) {
    memset(a, 0, sizeof(*a));
    a->corpora = (char **)calloc((size_t)argc, sizeof(char *));
    if (!a->corpora) {
        return -1;
    }
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            a->out_path = argv[++i];
        } else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) {
            a->dict_path = argv[++i];
        } else if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
            a->corpora[a->corpora_n++] = argv[++i];
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            return 1;
        } else {
            a->corpora[a->corpora_n++] = argv[i];
        }
    }
    if (!a->out_path) {
        return 1;
    }
    return 0;
}

static void usage(void) {
    fprintf(stderr,
        "Usage: xxh3_model_builder -o model.bin [-d dictionary.txt] [-c corpus.txt ...]\n"
        "       positional arguments are treated as corpus files.\n");
}

int main(int argc, char **argv) {
    args_t a;
    int pr = parse_args(argc, argv, &a);
    if (pr != 0) {
        usage();
        free(a.corpora);
        return pr == 1 ? 2 : 1;
    }

    bwords_t words;
    wmap_t wmap;
    pmap_t pairs;
    predmap_t preds;
    memset(&words, 0, sizeof(words));
    memset(&wmap, 0, sizeof(wmap));
    memset(&pairs, 0, sizeof(pairs));
    memset(&preds, 0, sizeof(preds));
    if (wmap_init(&wmap, 1024) != 0 ||
        pmap_init(&pairs, 1024) != 0 ||
        predmap_init(&preds, 1024) != 0) {
        fprintf(stderr, "xxh3_model_builder: out of memory\n");
        goto fail;
    }

    ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.words = &words;
    ctx.wmap = &wmap;
    ctx.pairs = &pairs;
    ctx.preds = &preds;

    if (a.dict_path && feed_dictionary_file(&ctx, a.dict_path) != 0) {
        goto fail;
    }
    for (size_t i = 0; i < a.corpora_n; i++) {
        if (feed_corpus_file(&ctx, a.corpora[i]) != 0) {
            goto fail;
        }
    }
    if (words.count == 0 || words.count > UINT32_MAX) {
        fprintf(stderr, "xxh3_model_builder: no words loaded\n");
        goto fail;
    }

    /* Deterministic word ids: frequency desc, then lexicographic. */
    qsort(words.items, words.count, sizeof(bword_t), cmp_bword);
    wmap_free(&wmap);
    if (wmap_init(&wmap, words.count * 2 + 16) != 0) {
        goto fail;
    }
    for (size_t i = 0; i < words.count; i++) {
        words.items[i].hash = xxh3_model_word_hash(words.items[i].word,
                                                   words.items[i].len);
        if (wmap_insert(&wmap, &words, (uint32_t)i, words.items[i].hash) != 0) {
            goto fail;
        }
    }

    uint32_t word_count = (uint32_t)words.count;
    uint32_t wslot_count = (uint32_t)pow2_at_least(words.count * 2 + 1);
    uint32_t pslot_count = (uint32_t)pow2_at_least(preds.count * 2 + 1);
    uint32_t pairslot_count = (uint32_t)pow2_at_least(pairs.count * 2 + 1);

    xxh3_word_t *wrecs = (xxh3_word_t *)calloc(word_count, sizeof(xxh3_word_t));
    xxh3_word_slot_t *wslots = (xxh3_word_slot_t *)malloc((size_t)wslot_count * sizeof(xxh3_word_slot_t));
    if (!wrecs || !wslots) {
        fprintf(stderr, "xxh3_model_builder: out of memory\n");
        free(wrecs);
        free(wslots);
        goto fail;
    }
    for (uint32_t i = 0; i < wslot_count; i++) {
        wslots[i].hash = 0;
        wslots[i].word_id = XXH3_MODEL_EMPTY_ID;
        wslots[i].reserved = 0;
    }

    size_t strings_len = 0;
    for (size_t i = 0; i < words.count; i++) {
        strings_len += words.items[i].len;
    }
    char *strings = (char *)malloc(strings_len ? strings_len : 1);
    if (!strings) {
        fprintf(stderr, "xxh3_model_builder: out of memory\n");
        free(wrecs);
        free(wslots);
        goto fail;
    }
    size_t soff = 0;
    uint32_t wmask = wslot_count - 1;
    for (uint32_t i = 0; i < word_count; i++) {
        bword_t *b = &words.items[i];
        wrecs[i].str_off = (uint32_t)soff;
        wrecs[i].len = b->len;
        wrecs[i].freq = clamp_u32(b->freq);
        wrecs[i].reserved = 0;
        memcpy(strings + soff, b->word, b->len);
        soff += b->len;
        uint32_t si = (uint32_t)(b->hash ^ (b->hash >> 32)) & wmask;
        while (wslots[si].word_id != XXH3_MODEL_EMPTY_ID) {
            si = (si + 1u) & wmask;
        }
        wslots[si].hash = b->hash;
        wslots[si].word_id = i;
    }

    xxh3_transition_t *pred_tab = (xxh3_transition_t *)calloc(pslot_count, sizeof(xxh3_transition_t));
    xxh3_transition_t *pair_tab = (xxh3_transition_t *)calloc(pairslot_count, sizeof(xxh3_transition_t));
    if (!pred_tab || !pair_tab) {
        fprintf(stderr, "xxh3_model_builder: out of memory\n");
        free(wrecs); free(wslots); free(strings); free(pred_tab); free(pair_tab);
        goto fail;
    }
    for (uint32_t i = 0; i < pslot_count; i++) {
        pred_tab[i].word_id = XXH3_MODEL_EMPTY_ID;
    }
    for (uint32_t i = 0; i < pairslot_count; i++) {
        pair_tab[i].word_id = XXH3_MODEL_EMPTY_ID;
    }

    uint32_t pmask = pslot_count - 1;
    for (size_t k = 0; k < preds.cap; k++) {
        pred_slot_t *ps = &preds.slots[k];
        if (!ps->used) {
            continue;
        }
        uint32_t next_id = wmap_id_by_hash(&wmap, &words, ps->best_next_hash);
        if (next_id == UINT32_MAX) {
            continue;
        }
        uint64_t key = xxh3_model_predict_key(ps->prev_hash);
        uint32_t si = (uint32_t)(key ^ (key >> 32)) & pmask;
        while (pred_tab[si].word_id != XXH3_MODEL_EMPTY_ID) {
            if (pred_tab[si].key == key) {
                break;
            }
            si = (si + 1u) & pmask;
        }
        pred_tab[si].key = key;
        pred_tab[si].word_id = next_id;
        pred_tab[si].count = ps->best_count;
        pred_tab[si].total = ps->total;
        pred_tab[si].flags = 1;
    }

    uint32_t pairmask = pairslot_count - 1;
    for (size_t k = 0; k < pairs.cap; k++) {
        pair_slot_t *ps = &pairs.slots[k];
        if (!ps->used) {
            continue;
        }
        uint32_t next_id = wmap_id_by_hash(&wmap, &words, ps->next_hash);
        if (next_id == UINT32_MAX) {
            continue;
        }
        uint32_t si = (uint32_t)(ps->key ^ (ps->key >> 32)) & pairmask;
        while (pair_tab[si].word_id != XXH3_MODEL_EMPTY_ID) {
            if (pair_tab[si].key == ps->key) {
                break;
            }
            si = (si + 1u) & pairmask;
        }
        pair_tab[si].key = ps->key;
        pair_tab[si].word_id = next_id;
        pair_tab[si].count = ps->count;
        pair_tab[si].total = 0;
        pair_tab[si].flags = 0;
    }

    /* Deletion index (symmetric delete): every single-char deletion of every word. */
    size_t del_entries = 0;
    for (uint32_t wi = 0; wi < word_count; wi++) {
        del_entries += words.items[wi].len;
    }
    uint32_t dslot_count = (uint32_t)pow2_at_least(del_entries * 2 + 1);
    xxh3_del_slot_t *dslots = (xxh3_del_slot_t *)malloc((size_t)dslot_count * sizeof(xxh3_del_slot_t));
    if (!dslots) {
        fprintf(stderr, "xxh3_model_builder: out of memory\n");
        free(wrecs); free(wslots); free(strings); free(pred_tab); free(pair_tab);
        goto fail;
    }
    for (uint32_t i = 0; i < dslot_count; i++) {
        dslots[i].hash = 0;
        dslots[i].word_id = XXH3_MODEL_EMPTY_ID;
        dslots[i].reserved = 0;
    }
    uint32_t dmask = dslot_count - 1;
    char del[XXH3_MODEL_MAX_WORD];
    for (uint32_t wi = 0; wi < word_count; wi++) {
        const bword_t *b = &words.items[wi];
        if (b->len <= 1) {
            continue;
        }
        for (uint32_t p = 0; p < b->len; p++) {
            size_t dl = 0;
            for (uint32_t q = 0; q < b->len; q++) {
                if (q != p) {
                    del[dl++] = b->word[q];
                }
            }
            uint64_t h = xxh3_model_delete_hash(del, dl);
            uint32_t si = (uint32_t)(h ^ (h >> 32)) & dmask;
            while (dslots[si].word_id != XXH3_MODEL_EMPTY_ID) {
                si = (si + 1u) & dmask;
            }
            dslots[si].hash = h;
            dslots[si].word_id = wi;
        }
    }

    /* Layout. */
    size_t off_words = xxh3_model_round8(sizeof(xxh3_model_header_t));
    size_t off_strings = xxh3_model_round8(off_words + (size_t)word_count * sizeof(xxh3_word_t));
    size_t off_wslots = xxh3_model_round8(off_strings + strings_len);
    size_t off_pred = xxh3_model_round8(off_wslots + (size_t)wslot_count * sizeof(xxh3_word_slot_t));
    size_t off_pair = xxh3_model_round8(off_pred + (size_t)pslot_count * sizeof(xxh3_transition_t));
    size_t off_del = xxh3_model_round8(off_pair + (size_t)pairslot_count * sizeof(xxh3_transition_t));
    size_t file_size = xxh3_model_round8(off_del + (size_t)dslot_count * sizeof(xxh3_del_slot_t));

    xxh3_model_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.magic, XXH3_MODEL_MAGIC, 8);
    hdr.version = XXH3_MODEL_VERSION;
    hdr.flags = 0;
    hdr.header_size = sizeof(xxh3_model_header_t);
    hdr.word_count = word_count;
    hdr.word_slot_count = wslot_count;
    hdr.pred_slot_count = pslot_count;
    hdr.pair_slot_count = pairslot_count;
    hdr.del_slot_count = dslot_count;
    hdr.top_word_id = 0;
    hdr.off_words = off_words;
    hdr.off_strings = off_strings;
    hdr.len_strings = strings_len;
    hdr.off_word_slots = off_wslots;
    hdr.off_pred = off_pred;
    hdr.off_pair = off_pair;
    hdr.off_del = off_del;
    hdr.file_size = file_size;
    hdr.total_tokens = ctx.total_tokens;

    FILE *f = fopen(a.out_path, "wb");
    if (!f) {
        fprintf(stderr, "xxh3_model_builder: cannot write %s: %s\n",
                a.out_path, strerror(errno));
        free(wrecs); free(wslots); free(strings); free(pred_tab); free(pair_tab); free(dslots);
        goto fail;
    }
    size_t cur = 0;
    int werr = 0;
    werr |= write_section(f, &hdr, sizeof(hdr), &cur, 0);
    werr |= write_section(f, wrecs, (size_t)word_count * sizeof(xxh3_word_t), &cur, off_words);
    werr |= write_section(f, strings, strings_len, &cur, off_strings);
    werr |= write_section(f, wslots, (size_t)wslot_count * sizeof(xxh3_word_slot_t), &cur, off_wslots);
    werr |= write_section(f, pred_tab, (size_t)pslot_count * sizeof(xxh3_transition_t), &cur, off_pred);
    werr |= write_section(f, pair_tab, (size_t)pairslot_count * sizeof(xxh3_transition_t), &cur, off_pair);
    werr |= write_section(f, dslots, (size_t)dslot_count * sizeof(xxh3_del_slot_t), &cur, off_del);
    /* Tail padding to file_size. */
    static const unsigned char zeros[8] = {0};
    while (cur < file_size) {
        size_t chunk = file_size - cur < sizeof(zeros) ? file_size - cur : sizeof(zeros);
        if (fwrite(zeros, 1, chunk, f) != chunk) {
            werr = 1;
            break;
        }
        cur += chunk;
    }
    if (fclose(f) != 0) {
        werr = 1;
    }
    if (werr) {
        fprintf(stderr, "xxh3_model_builder: write error on %s\n", a.out_path);
    } else {
        fprintf(stderr,
                "xxh3_model_builder: wrote %s — %u words, %zu pairs, %zu tokens, %.2f MiB\n",
                a.out_path, word_count, pairs.count, (size_t)ctx.total_tokens,
                (double)file_size / (1024.0 * 1024.0));
    }

    free(wrecs); free(wslots); free(strings); free(pred_tab); free(pair_tab); free(dslots);
    for (size_t i = 0; i < words.count; i++) {
        free(words.items[i].word);
    }
    free(words.items);
    wmap_free(&wmap);
    pmap_free(&pairs);
    predmap_free(&preds);
    free(a.corpora);
    return werr ? 1 : 0;

fail:
    for (size_t i = 0; i < words.count; i++) {
        free(words.items[i].word);
    }
    free(words.items);
    wmap_free(&wmap);
    pmap_free(&pairs);
    predmap_free(&preds);
    free(a.corpora);
    return 1;
}
