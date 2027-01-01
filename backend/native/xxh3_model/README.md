# xxh3_model — deterministic C core (C11)

A self-contained library on top of `xxh3.h`: a word predictor, a context-aware
typo corrector, a voice fingerprint, and L1 hashes for agent memory.
It has no third-party dependencies; it needs only a C11 compiler and `-lm`.

## Build

```bash
cd backend/native/xxh3_model
make            # libxxh3_model.so + xxh3_model_builder
make test       # small model + C tests
make model      # model.bin from ../wrt/dict/dictionary.txt (+ CORPUS="a.txt b.txt")
make standalone # dist/xxh3_model.h — one file with xxh3.h embedded
```

The Python binding lives in `backend/app/services/xxh3_model.py`.
If the `.so` or `model.bin` is missing, the functions return `None` and
`memory.py` works as before.

## `model.bin` format

One flat file, mapped with `mmap`:

| Section | Contents |
| --- | --- |
| header | magic `XXH3MDL1`, version, sizes and offsets |
| words | `xxh3_word_t[]` (offset, length, frequency) |
| strings | one contiguous block of dictionary strings |
| word_slots | open hash table `word_hash -> word_id` |
| pred | `xxh3_transition_t[]`: `predict_key(prev_hash) -> best next word` |
| pair | `xxh3_transition_t[]`: `pair_key(prev_hash, next_hash) -> count` |
| del | single-character deletion index for the corrector (symmetric deletion) |

All keys use `XXH3_64bits_withSeed` with separate seeds for words,
transitions, deletions, text, embeddings, and voice.

## API (`xxh3_model.h`)

- `xxh3_model_open` / `xxh3_model_close` — mmap without copying.
- `xxh3_model_predict` / `xxh3_model_predict_text` — next word.
- `xxh3_model_correct` — context-aware typo correction with the previous word
  (distance 1, including adjacent-letter transposition). Returns `0` for a known
  word, `1` for a corrected word, `-1` if no candidate exists.
- `xxh3_model_voice_fingerprint` — pre-emphasis, Goertzel filters at 1.8–5.8 kHz,
  peak bitmask and 64-bit key; silence and noise flags.
- `xxh3_model_hash_text`, `xxh3_model_hash_embedding` — `fact_xxh3` and
  `emb_xxh3` (returned as signed int64 for BSON in Python).
- `xxh3_cache_*` — small L1 exact-match cache.

## MongoDB integration

`store_memory` and `store_document_chunk` write `fact_xxh3` and `emb_xxh3`.
`ensure_vector_indexes` creates the regular `fact_xxh3_btree` index.
`search_memory` and `search_documents` first look for an exact match by
`fact_xxh3`; only on a miss do they call the embedding and `$vectorSearch`.
