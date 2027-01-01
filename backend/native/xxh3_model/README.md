# xxh3_model — детерминированное C-ядро (C11)

Самодостаточная библиотека поверх `xxh3.h`: предиктор слов, контекстный
корректор опечаток, голосовой отпечаток и L1-хеши для памяти агентов.
Сторонних зависимостей нет; нужен только компилятор C11 и `-lm`.

## Сборка

```bash
cd backend/native/xxh3_model
make            # libxxh3_model.so + xxh3_model_builder
make test       # маленькая модель + C-тесты
make model      # model.bin из ../wrt/dict/dictionary.txt (+ CORPUS="a.txt b.txt")
make standalone # dist/xxh3_model.h — один файл с встроенным xxh3.h
```

В Python-сервисе обвязка лежит в `backend/app/services/xxh3_model.py`.
Если `.so` или `model.bin` отсутствуют, функции возвращают `None` и
`memory.py` работает как раньше.

## Формат `model.bin`

Один плоский файл, монтируется через `mmap`:

| Секция | Содержимое |
| --- | --- |
| header | magic `XXH3MDL1`, версия, размеры и смещения |
| words | `xxh3_word_t[]` (смещение, длина, частота) |
| strings | монолитный блок строк словаря |
| word_slots | открытая хеш-таблица `word_hash -> word_id` |
| pred | `xxh3_transition_t[]`: `predict_key(prev_hash) -> лучшее следующее слово` |
| pair | `xxh3_transition_t[]`: `pair_key(prev_hash, next_hash) -> счётчик` |
| del | индекс удалений одного символа для корректора (симметричное удаление) |

Все ключи считаются `XXH3_64bits_withSeed` с отдельными seed для слов,
переходов, удалений, текста, эмбеддингов и голоса.

## API (`xxh3_model.h`)

- `xxh3_model_open` / `xxh3_model_close` — mmap без копирования.
- `xxh3_model_predict` / `xxh3_model_predict_text` — следующее слово.
- `xxh3_model_correct` — исправление опечатки с учётом предыдущего слова
  (расстояние 1, включая перестановку соседних букв). Возвращает `0` для
  известного слова, `1` для исправленного, `-1` если кандидата нет.
- `xxh3_model_voice_fingerprint` — пре-эмфазис, фильтры Гёрцеля 1.8–5.8 кГц,
  битовая маска пиков и 64-битный ключ; флаги тишины и шума.
- `xxh3_model_hash_text`, `xxh3_model_hash_embedding` — `fact_xxh3` и
  `emb_xxh3` (в Python возвращаются как signed int64 для BSON).
- `xxh3_cache_*` — маленький L1-кэш точных совпадений.

## Связка с MongoDB

`store_memory` и `store_document_chunk` пишут `fact_xxh3` и `emb_xxh3`.
`ensure_vector_indexes` создаёт обычный индекс `fact_xxh3_btree`.
`search_memory` и `search_documents` сначала ищут точное совпадение по
`fact_xxh3`; только при промахе запускаются эмбеддинг и `$vectorSearch`.
