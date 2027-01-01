/* Tests for the xxh3_model core. Usage: test_xxh3_model <model.bin> */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "xxh3_model.h"

static int failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        failures++; \
    } \
} while (0)

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s model.bin\n", argv[0]);
        return 2;
    }
    xxh3_model_t m;
    CHECK(xxh3_model_open("/nonexistent/model.bin", &m) == -1, "open missing fails");
    CHECK(xxh3_model_open(argv[1], &m) == 0, "open model");
    if (!xxh3_model_is_open(&m)) {
        return 1;
    }

    char out[XXH3_MODEL_MAX_WORD];

    /* Lookup + prediction. */
    CHECK(xxh3_model_lookup_word(&m, "cat", 3) >= 0, "lookup cat");
    CHECK(xxh3_model_lookup_word(&m, "nope", 4) == -1, "lookup missing");
    CHECK(xxh3_model_predict(&m, "the cat", 7, out, sizeof(out)) == 0 &&
          strcmp(out, "sat") == 0, "predict after 'the cat'");
    CHECK(xxh3_model_predict_text(&m, "a cat sat on", 12, out, sizeof(out)) == 0 &&
          strcmp(out, "the") == 0, "predict_text after 'on'");
    CHECK(xxh3_model_predict(&m, "", 0, out, sizeof(out)) == 0 &&
          strcmp(out, "the") == 0, "top word for empty prev");
    CHECK(xxh3_model_predict(&m, "zzz", 3, out, sizeof(out)) == -1,
          "predict unknown prev fails");

    /* Context typo correction. */
    CHECK(xxh3_model_correct(&m, "the", 3, "cat", 3, out) == 0 &&
          strcmp(out, "cat") == 0, "exact word unchanged");
    CHECK(xxh3_model_correct(&m, "a", 1, "dat", 3, out) == 1 &&
          strcmp(out, "hat") == 0, "context picks 'hat' after 'a'");
    CHECK(xxh3_model_correct(&m, "the", 3, "dat", 3, out) == 1 &&
          strcmp(out, "mat") == 0, "context picks 'mat' after 'the'");
    CHECK(xxh3_model_correct(&m, "", 0, "cta", 3, out) == 1 &&
          strcmp(out, "cat") == 0, "transposition corrected");
    CHECK(xxh3_model_correct(&m, "", 0, "caat", 4, out) == 1 &&
          strcmp(out, "cat") == 0, "extra letter corrected");
    CHECK(xxh3_model_correct(&m, "", 0, "zzzz", 4, out) == -1,
          "unknown typo returns -1");

    /* Hash helpers. */
    uint64_t t1 = xxh3_model_hash_text("Acme renewed in March", 21);
    uint64_t t2 = xxh3_model_hash_text("Acme renewed in March", 21);
    uint64_t t3 = xxh3_model_hash_text("Acme renewed in April", 21);
    CHECK(t1 == t2 && t1 != t3, "hash_text stable and distinct");
    float vec[2048];
    for (int i = 0; i < 2048; i++) {
        vec[i] = (float)i * 0.001f;
    }
    uint64_t e1 = xxh3_model_hash_embedding(vec, 2048);
    uint64_t e2 = xxh3_model_hash_embedding(vec, 2048);
    vec[10] = 42.0f;
    uint64_t e3 = xxh3_model_hash_embedding(vec, 2048);
    CHECK(e1 == e2 && e1 != e3, "hash_embedding stable and distinct");

    /* L1 cache. */
    xxh3_cache_t cache;
    CHECK(xxh3_cache_init(&cache, 64) == 0, "cache init");
    uint64_t val = 0;
    CHECK(xxh3_cache_get(&cache, 0x1234, &val) == 0, "cache miss");
    CHECK(xxh3_cache_put(&cache, 0x1234, 77) == 0, "cache put");
    CHECK(xxh3_cache_get(&cache, 0x1234, &val) == 1 && val == 77, "cache hit");
    CHECK(xxh3_cache_put(&cache, 0x1234, 88) == 0 &&
          xxh3_cache_get(&cache, 0x1234, &val) == 1 && val == 88, "cache replace");
    xxh3_cache_clear(&cache);
    CHECK(xxh3_cache_get(&cache, 0x1234, &val) == 0, "cache cleared");
    xxh3_cache_free(&cache);

    /* Voice fingerprint. */
    enum { SR = 16000, N = 4096 };
    int16_t *pcm = (int16_t *)calloc(N, sizeof(int16_t));
    xxh3_voice_fp_t fp_silence, fp_a, fp_a2, fp_b;
    CHECK(xxh3_model_voice_fingerprint(pcm, N, SR, &fp_silence) == 0 &&
          fp_silence.is_silence == 1, "silence detected");

    for (int i = 0; i < N; i++) {
        pcm[i] = (int16_t)(8000.0 * sin(2.0 * 3.14159265 * 3000.0 * i / SR));
    }
    CHECK(xxh3_model_voice_fingerprint(pcm, N, SR, &fp_a) == 0 &&
          fp_a.is_silence == 0 && fp_a.active_bins >= 1, "tone fingerprinted");
    CHECK(xxh3_model_voice_fingerprint(pcm, N, SR, &fp_a2) == 0 &&
          fp_a.key == fp_a2.key, "voice key deterministic");
    for (int i = 0; i < N; i++) {
        pcm[i] = (int16_t)(8000.0 * sin(2.0 * 3.14159265 * 4600.0 * i / SR));
    }
    CHECK(xxh3_model_voice_fingerprint(pcm, N, SR, &fp_b) == 0 &&
          fp_b.key != fp_a.key, "different tone gives different key");
    CHECK(fp_a.bitmask != 0 && fp_b.bitmask != 0, "formant masks present");
    free(pcm);

    xxh3_model_close(&m);
    CHECK(!xxh3_model_is_open(&m), "closed model is not open");

    if (failures == 0) {
        printf("xxh3_model: all checks passed\n");
    }
    return failures ? 1 : 0;
}
