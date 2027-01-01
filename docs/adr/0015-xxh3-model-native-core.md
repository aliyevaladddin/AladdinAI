---
adr: 0015
status: accepted
date: 2027-01-01
---

# ADR 0015: Native C11 `xxh3_model` core — predictor, typo corrector, voice fingerprint, and L1 memory search

## Context and problem

AladdinAI agents need fast local operations that must not call the network or an external LLM:

1. **Next-word prediction** from a dictionary and a corpus.
2. **Typo correction** with the previous word taken into account (distance 1, including adjacent-letter transposition).
3. **Voice fingerprint** from upper formants (2–6 kHz) without heavy ML dependencies.
4. **L1 exact-match search in MongoDB memory**: if a fact or document chunk was already seen, there is no need to build an embedding and run `$vectorSearch`.

Previously, agent memory stored only text and a 2048-dimensional embedding. Every search always required an embedding-provider call and a vector index. In addition, we need a deterministic, portable, self-contained module that can be built both as a separate `.so` and as a single header file.

Solution constraints:

- C11 only, no third-party libraries (except `-lm` for the voice DSP math).
- Build on the existing `backend/native/wrt/xxh3.h` header (XXH3).
- `model.bin` is one flat binary file mapped with `mmap` without copying.
- The module must not break existing behavior: if the `.so` or `model.bin` is missing, the Python layer returns `None` and memory works as before.

## Decision

We created the native `backend/native/xxh3_model/` core and the Python binding `backend/app/services/xxh3_model.py`.

### 1. Module structure

| File | Purpose |
| --- | --- |
| `backend/native/xxh3_model/xxh3_model.h` | Single header with declarations and implementation (`#ifdef XXH3_MODEL_IMPLEMENTATION`). Struct layouts, API, DSP, hashes, L1 cache. |
| `backend/native/xxh3_model/xxh3_model.c` | `.so` build unit (`-DXXH3_MODEL_IMPLEMENTATION`). |
| `backend/native/xxh3_model/xxh3_model_builder.c` | Compiler for dictionaries and corpora into `model.bin`. |
| `backend/native/xxh3_model/test_xxh3_model.c` | C tests with a small deterministic model. |
| `backend/native/xxh3_model/Makefile` | Targets `all`, `test`, `model`, `standalone`, `clean`. |
| `backend/native/xxh3_model/bundle.py` | Builds the standalone header `dist/xxh3_model.h` with `xxh3.h` embedded. |
| `backend/native/xxh3_model/README.md` | Brief description of the build, format, API, and MongoDB integration. |
| `backend/app/services/xxh3_model.py` | Python/ctypes binding. |
| `backend/app/services/memory.py` | Integration of `fact_xxh3`/`emb_xxh3` fields, the B-tree index, and the L1 cascade. |
| `backend/app/main.py` | Background MongoDB index check on startup. |
| `backend/scripts/ensure_xxh3_model.sh` | Builds the `.so` and `model.bin` if they are missing. |

### 2. How `model.bin` works

`model.bin` is built by `xxh3_model_builder` from:

- the dictionary `backend/native/wrt/dict/dictionary.txt` (a word plus an optional frequency on one line);
- additional text corpora (positional arguments or `CORPUS="file1 file2"`).

The format is one flat file with a native aligned layout:

| Section | Contents |
| --- | --- |
| header | magic `XXH3MDL1`, version `1`, sizes and offsets of all sections, `total_tokens` |
| words | `xxh3_word_t[]`: string offset, length, frequency, reserved |
| strings | one contiguous block of dictionary strings |
| word_slots | open hash table `word_hash -> word_id` |
| pred | `xxh3_transition_t[]`: `predict_key(prev_hash) -> best next word` |
| pair | `xxh3_transition_t[]`: `pair_key(prev_hash, next_hash) -> bigram count` |
| del | single-character deletion index for symmetric deletion (corrector) |

Details:

- Words are normalized: ASCII letters are lowercased, UTF-8 bytes are kept, and a token of length `>= 64` bytes is not stored.
- Word IDs are deterministic: sort by descending frequency, then lexicographically.
- All hash tables use open addressing with linear probing, and their sizes are powers of two.
- Hashes are separated by purpose with seed constants: `XXH3_SEED_WORD`, `XXH3_SEED_PREDICT`, `XXH3_SEED_DELETE`, `XXH3_SEED_TEXT`, `XXH3_SEED_EMBED`, `XXH3_SEED_VOICE`.
- A word is hashed with `XXH3_64bits_withSeed` using `XXH3_SEED_WORD`.
- A bigram: `XXH3_64bits_withSeed(next_hash, sizeof(next_hash), prev_hash)` — the previous word's hash is used as the seed.
- `xxh3_model_open` checks the magic, version, file size, that table sizes are powers of two, and the bounds of every section, then calls `mmap(..., PROT_READ, MAP_PRIVATE)`. The file is not copied into memory.
- Struct layouts are checked with `_Static_assert`: `xxh3_transition_t` is 24 bytes, `xxh3_word_t` is 16 bytes, `xxh3_word_slot_t` is 16 bytes, `xxh3_del_slot_t` is 16 bytes.

A real dictionary build gives 86,060 words and a `model.bin` of 37.98 MiB; the build takes fractions of a second.

### 3. Predictor and typo corrector

**Next-word prediction:**

- `xxh3_model_predict(model, prev)` takes the last word from `prev`, finds its `word_id`, and returns the word with the highest transition count from the `pred` table.
- `xxh3_model_predict_text(model, text)` does the same for the last word of the whole text.
- If there is no previous word or it is not found, the function returns the most frequent word (`top_word_id`) or `-1`.

**Typo correction:**

- First it looks for an exact match in the dictionary. Return codes: `0` — the word is already known, `1` — corrected, `-1` — no candidate.
- Otherwise it enumerates candidates at Levenshtein/Damerau distance `<= 1`:
  - single-character substitution (via lookup in the deletion index);
  - single-character insertion (via the `del` index, which stores the hash of a word with one letter removed);
  - single-character deletion;
  - transposition of two adjacent letters.
- Every candidate is strictly verified with `edit_le1`, so a hash collision cannot cause a false correction.
- Ranking: first the higher `(previous word, candidate)` bigram count from the `pair` table, then the higher word frequency, then the lower `word_id`.
- If a previous word is passed, the corrector uses context: for example, when the input is `hat` and the previous word is `sat`, it picks the candidate that more often follows `sat`.

Bugs fixed during development:

- `ctx.prev_hash` was `uint32_t` and truncated the 64-bit hash — replaced with `uint64_t`.
- In `edit_le1`, `j += 2` on transposition skipped a character — replaced with `j = i + 2`.
- In the Python binding, `RLock` was replaced with `threading.RLock` so `_load_lib()` does not block when called from `_get_model()`.

### 4. Voice fingerprint

The `xxh3_model_voice_fingerprint(pcm, nsamples, sample_rate, out)` algorithm:

1. Input is mono `int16` PCM, with a 512-sample frame.
2. Pre-emphasis: `y[n] = x[n] - 0.97 * x[n-1]`.
3. Hann window on each frame.
4. Goertzel filters at 40 frequencies in the 1800–5800 Hz range (uniform step). Bins with frequency `>= 0.45 * sample_rate` are dropped.
5. Bin energy is summed over frames.
6. Peaks are normalized to the maximum bin:
   - an active bin has `energy / peak >= 0.25`;
   - quantization into 0..255;
   - bitmask of active bins (64 bits).
7. `rms` is computed on the pre-emphasized signal.
8. The packed string `mask (8 bytes) + 40 quantized bins` is hashed with `XXH3_64bits_withSeed` and `XXH3_SEED_VOICE` — that is the `key`.

Calibration on 16 kHz files produced with `ffmpeg -ar 16000 -ac 1 -f s16le` (three `flite` voices: `slt`, `kal`, `awb`, a quiet voice, a voice mixed with noise, pink/white noise, and silence):

- Silence: `rms < 64` (about −54 dBFS). Flags `is_silence = 1`, `is_noise = 1`.
- Noise: `active_bins < 2`, or `peak_ratio < 0.05`, or `>= 80%` of valid bins are active. Flag `is_noise = 1`.
- Results after calibration:
  - voices: `peak_ratio` 0.07–0.17, active bins 10–24, `is_silence = 0`, `is_noise = 0`;
  - a quiet voice (rms ~138) is detected the same way as a loud one, and the bitmask matches;
  - a voice with added noise keeps the voice mask;
  - pink/white noise: `peak_ratio` 0.03–0.05, active bins 33–40, `is_noise = 1`;
  - pure silence: `is_silence = 1`.
- The earlier rule `active < 2` did not catch broadband noise (it has many active bins), so checks for `peak_ratio < 0.05` and `active >= 80%` were added.

### 5. L1 search in MongoDB memory

New fields in MongoDB documents:

- `fact_xxh3` — 64-bit hash of the fact or document chunk text;
- `emb_xxh3` — 64-bit hash of the 2048-dimensional embedding.

**BSON signedness.** MongoDB/BSON does not support unsigned 64-bit integers. If a value `>= 2^63` is passed, pymongo raises `OverflowError: MongoDB can only handle up to 8-byte ints`. Therefore the Python binding returns hashes as signed int64 via `ctypes.c_int64(value & 0xFFFFFFFFFFFFFFFF).value`. Verified: `2^63` → `-9223372036854775808`, `2^64-1` → `-1`; `bson.encode({'h': ...})` succeeds. In `_attach_xxh3`, the write is wrapped in `try/except` so a missing `.so` does not break saving.

**Write.** `store_memory` and `store_document_chunk` call `_attach_xxh3(doc, text, vector)` before `insert_one`.

**Index.** `ensure_vector_indexes` creates the following for `agent_memories`, `shared_context`, and `document_chunks`:

- the vector index `vector_index` (2048 dimensions, cosine, filters on `user_id`/`agent_id`);
- the regular B-tree index `fact_xxh3_btree` on the `fact_xxh3` field.

The B-tree status is written to the result as `fact_xxh3_btree: "ready"` or `"error: ..."` and logged; previously the error was silently swallowed at the `debug` level.

**Read (cascade).**

1. First, `fact_xxh3` is computed for the query.
2. `search_memory` looks for an exact match by `fact_xxh3` in the private and/or shared collection via `_find_one_dict` (projection without `embedding`). On a hit it returns a result with `score = 1.0` — no embedding and no `$vectorSearch`.
3. `search_documents` does the same for `document_chunks`, scoped by `user_id` and an optional `filename`.
4. Only on a miss does it call `embed(...)` and `$vectorSearch` (with the previous fallback to recent records on error).

**Startup check.** In `app/main.py`, lifespan creates the background task `_ensure_mongo_indexes()`. It iterates over all `MongoConnection` records with status `connected`, calls `ensure_vector_indexes`, and logs the `fact_xxh3_btree` status for each collection. The task is background, so an unavailable Atlas does not delay backend startup.

Additional scripts:

- `backend/scripts/check_vector_indexes.py` checks that `fact_xxh3_btree` exists and prints a warning if it does not.
- `backend/scripts/init_vector_indexes.py` creates `fact_xxh3_btree` for the three collections.

### 6. Automatic `model.bin` build on deploy

`model.bin` weighs about 38 MiB and is not stored in Git (ignored by `backend/native/xxh3_model/.gitignore`). The build is automated:

- `backend/native/xxh3_model/Makefile`:
  - `make` — `libxxh3_model.so` and `xxh3_model_builder`;
  - `make model` — build `model.bin` from the dictionary (and `CORPUS`, if set);
  - `make test` — test model and C tests;
  - `make standalone` — `dist/xxh3_model.h` as one file.
- `backend/native/Makefile`: the `xxh3-model` target is part of `all`, and the `model` target is added.
- `backend/Dockerfile.prod`: the `native-builder` stage runs `make all && make model`; `libxxh3_model.so` and `model.bin` are copied into the runtime image. This covers startup via `npx aladdin-ai` (image or build from source).
- `backend/Dockerfile` (dev): after `make all`, it runs `make -C /app/native model`.
- `backend/scripts/ensure_xxh3_model.sh`: checks that the `.so` and `model.bin` exist and runs `make all model` if they are missing. It is called from `backend/scripts/render_init.sh` before starting `uvicorn`.

### 7. How to enable and connect

**Manual build:**

```bash
make -C backend/native/xxh3_model all model
make -C backend/native/xxh3_model test
make -C backend/native/xxh3_model standalone   # optional: dist/xxh3_model.h
```

Build with an additional corpus:

```bash
make -C backend/native/xxh3_model model CORPUS="/path/corpus1.txt /path/corpus2.txt"
```

The model path can be overridden with the `XXH3_MODEL_PATH` environment variable; the default is `backend/native/xxh3_model/model.bin`. If the `.so` or `model.bin` is missing, the module does not crash: all Python functions return `None`/`False`, and `memory.py` works as before.

**Build check without Docker:**

```bash
./backend/scripts/ensure_xxh3_model.sh
```

**Use from Python:**

```python
from app.services.xxh3_model import (
    hash_text, hash_embedding, predict_next, predict_text, correct, voice_fingerprint,
)

h = hash_text("Acme renewed in March")      # signed int64 for BSON
e = hash_embedding([0.1] * 2048)            # signed int64
predict_next("sat")                         # next word after "sat"
predict_text("the cat sat on the")          # prediction from the last word
correct("sat", "hat")                       # ("mat", 1) — context correction
correct("sat", "mat")                       # ("mat", 0) — word already known

raw = open("voice.raw", "rb").read()        # 16000 Hz, mono, int16le
fp = voice_fingerprint(raw, 16000)
# fp: key, bitmask, rms, peak_ratio, frames, sample_rate, bins,
#     active_bins, is_silence, is_noise
```

**Prepare voice with ffmpeg:**

```bash
ffmpeg -i input.ogg -ar 16000 -ac 1 -f s16le voice.raw
```

**Connect to MongoDB Atlas:**

1. The user adds a connection through the UI/API (`POST /api/mongodb`) and clicks test (`POST /api/mongodb/{id}/test`). The test calls `ensure_vector_indexes`, which creates `vector_index` and `fact_xxh3_btree`.
2. Indexes can be created again via `POST /api/mongodb/vector-indexes`.
3. On backend startup, the background task checks the indexes of all connected users; the status is visible in the log.
4. Manual diagnostics:
   ```bash
   python backend/scripts/check_vector_indexes.py
   python backend/scripts/init_vector_indexes.py   # if MONGODB_URI is set manually
   ```
5. After facts/documents are written, `store_memory`/`store_document_chunk` store `fact_xxh3` and `emb_xxh3`. A repeated search for the same text goes through the B-tree without an embedding and `$vectorSearch`; new text uses the normal vector path.

**How the standalone variant works:**

```bash
cd backend/native/xxh3_model
make standalone
# dist/xxh3_model.h — one file with xxh3.h already embedded
```

You can copy it to another project: include `xxh3_model.h`, define `XXH3_MODEL_IMPLEMENTATION` in one `.c` file, and compile with `-std=c11 -lm`.

## Consequences

### Positive

- Agent memory is faster: exact repeats do not spend embedding calls and `$vectorSearch`.
- The core has no network or external dependencies; the `.so` ships with the image.
- `model.bin` is mapped with `mmap`, shared across processes and threads, without copying 38 MiB into the heap.
- Prediction and correction work offline and deterministically.
- The voice fingerprint separates speech from silence and broadband noise without ML models.
- `model.bin` does not bloat Git and is built on deploy.
- Degradation is safe: without the `.so`/`model.bin`, existing logic remains.

### Negative

- The build requires a C11 compiler and `make` in the image or on the machine.
- `model.bin` depends on native struct layout and byte order; the file cannot be moved between different architectures without a rebuild.
- Words are stored only in normalized form (lowercase, length < 64 bytes); words longer than 63 bytes are ignored.
- An exact L1 match works only for byte-identical text/embedding; whitespace or case changes cause a miss and go to vector search.
- The B-tree `fact_xxh3` needs extra disk space and maintenance time on inserts.
- Voice DSP thresholds were calibrated on synthetic speech and a noise generator, not on real microphone recordings; other hardware may need tuning.
- Live Atlas and real user voice files were not tested during development (the environment had no cluster access or recordings).

### Neutral

- The `model.bin` format is versioned with a `version` field; layout changes require a version bump and a rebuild.
- C API return codes (0/1/-1) are preserved and converted to `None`/`str`/a `(word, status)` tuple in the Python binding.
- The test suite `pytest tests/test_memory.py` (28 tests) and the C tests (`make test`) remain green.

## Alternatives considered

### Alternative 1: Python only with built-in hashes

- **Description**: keep hashes and the predictor in Python (dict/`hashlib`/`blake2b`).
- **Pros**: no C code and no compiler.
- **Cons**: slower for large dictionaries and transition tables, more memory, no mmap model, harder to get a 64-bit XXH3 and a portable `.so`.
- **Why rejected**: the goal is a fast deterministic offline module with low memory use that can also be used separately.

### Alternative 2: SQLite/Redis as transition storage

- **Description**: keep the dictionary and bigrams in SQLite or Redis.
- **Pros**: easier to update, familiar tools.
- **Cons**: an extra dependency and storage layer, query overhead, no single `mmap` file, harder to guarantee determinism.
- **Why rejected**: the model must be one immutable file that maps quickly and reads the same in every process.

### Alternative 3: FFT library for voice DSP

- **Description**: use KissFFT/FFTW/NumPy for the spectrum.
- **Pros**: ready-made spectrum, less code.
- **Cons**: an external dependency; for 40 narrow bins at 1.8–5.8 kHz, Goertzel filters are simpler, more frequency-precise, and do not need a full-frame FFT.
- **Why rejected**: the module must be self-contained and build with `-lm`; Goertzel already gives the needed resolution.

### Alternative 4: Compute the hash only inside MongoDB (`$toHashedIndexKey`)

- **Description**: do not store `fact_xxh3` in the document; compute the hash in an Atlas query.
- **Pros**: no extra field and no migration.
- **Cons**: a different hash algorithm, no local cache and no single XXH3 shared with the C core, and no quick match check without a cluster query.
- **Why rejected**: we need one deterministic key on both client and server, usable for the B-tree and the local L1 cache.

## Implementation notes

- Key layouts are checked with `_Static_assert`; when fields change, update the version and the builder.
- `xxh3_model_builder` prints the number of words, bigrams, tokens, and the file size to stderr — useful in deploy logs.
- `ensure_vector_indexes` is idempotent: existing indexes are not recreated, and a repeated call changes nothing.
- No migration of old records is required: documents without `fact_xxh3` simply do not enter L1 search and are handled by the vector path; if needed, they can be re-indexed by writing them again.
- Checks left outside the local environment: live MongoDB Atlas (no credentials) and recording real human voice from a microphone (`flite` voices and the ffmpeg noise generator were used).

## Links

- [Module README](../../backend/native/xxh3_model/README.md)
- [Core source](../../backend/native/xxh3_model/xxh3_model.h)
- [Model builder](../../backend/native/xxh3_model/xxh3_model_builder.c)
- [Python binding](../../backend/app/services/xxh3_model.py)
- [Memory integration](../../backend/app/services/memory.py)
- [Index check script](../../backend/scripts/check_vector_indexes.py)
- [Model build script](../../backend/scripts/ensure_xxh3_model.sh)
- [ADR 0002: MongoDB vs Postgres](0002-mongodb-vs-postgres.md)
- [ADR 0007: Voice Pipeline on NVIDIA Riva + ffmpeg](0007-voice-pipeline-riva.md)
