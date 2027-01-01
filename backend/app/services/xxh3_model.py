"""Python binding for the native xxh3_model core (libxxh3_model.so).

The shared library lives in backend/native/xxh3_model/ and is built with
`make -C backend/native/xxh3_model`. If the library or model.bin is absent,
every function here returns None and callers simply skip the fast path.
"""
from __future__ import annotations

import ctypes
import os
import threading
from pathlib import Path
from typing import Any

_NATIVE_DIR = Path(__file__).resolve().parents[2] / "native" / "xxh3_model"
_LIB_PATH = _NATIVE_DIR / "libxxh3_model.so"
_MODEL_PATH = Path(
    os.environ.get("XXH3_MODEL_PATH") or (_NATIVE_DIR / "model.bin")
)

_LOCK = threading.RLock()
_LIB: ctypes.CDLL | None = None
_LIB_TRIED = False
_MODEL: "_ModelHandle | None" = None
_MODEL_TRIED = False


class _Model(ctypes.Structure):
    _fields_ = [
        ("map", ctypes.c_void_p),
        ("map_size", ctypes.c_size_t),
        ("hdr", ctypes.c_void_p),
        ("words", ctypes.c_void_p),
        ("strings", ctypes.c_void_p),
        ("word_slots", ctypes.c_void_p),
        ("pred", ctypes.c_void_p),
        ("pair", ctypes.c_void_p),
        ("del", ctypes.c_void_p),
    ]


class _VoiceFp(ctypes.Structure):
    _fields_ = [
        ("key", ctypes.c_uint64),
        ("bitmask", ctypes.c_uint64),
        ("rms", ctypes.c_float),
        ("peak_ratio", ctypes.c_float),
        ("frames", ctypes.c_uint16),
        ("sample_rate", ctypes.c_uint16),
        ("bins", ctypes.c_uint8),
        ("active_bins", ctypes.c_uint8),
        ("is_silence", ctypes.c_uint8),
        ("is_noise", ctypes.c_uint8),
    ]


def _load_lib() -> ctypes.CDLL | None:
    global _LIB, _LIB_TRIED
    with _LOCK:
        if _LIB_TRIED:
            return _LIB
        _LIB_TRIED = True
        if not _LIB_PATH.is_file():
            return None
        try:
            lib = ctypes.CDLL(str(_LIB_PATH))
        except OSError:
            return None
        lib.xxh3_model_open.argtypes = [ctypes.c_char_p, ctypes.POINTER(_Model)]
        lib.xxh3_model_open.restype = ctypes.c_int
        lib.xxh3_model_close.argtypes = [ctypes.POINTER(_Model)]
        lib.xxh3_model_close.restype = None
        lib.xxh3_model_lookup_word.argtypes = [
            ctypes.POINTER(_Model), ctypes.c_char_p, ctypes.c_size_t,
        ]
        lib.xxh3_model_lookup_word.restype = ctypes.c_int
        lib.xxh3_model_predict.argtypes = [
            ctypes.POINTER(_Model), ctypes.c_char_p, ctypes.c_size_t,
            ctypes.c_char_p, ctypes.c_size_t,
        ]
        lib.xxh3_model_predict.restype = ctypes.c_int
        lib.xxh3_model_predict_text.argtypes = [
            ctypes.POINTER(_Model), ctypes.c_char_p, ctypes.c_size_t,
            ctypes.c_char_p, ctypes.c_size_t,
        ]
        lib.xxh3_model_predict_text.restype = ctypes.c_int
        lib.xxh3_model_correct.argtypes = [
            ctypes.POINTER(_Model), ctypes.c_char_p, ctypes.c_size_t,
            ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p,
        ]
        lib.xxh3_model_correct.restype = ctypes.c_int
        lib.xxh3_model_hash_text.argtypes = [ctypes.c_char_p, ctypes.c_size_t]
        lib.xxh3_model_hash_text.restype = ctypes.c_uint64
        lib.xxh3_model_hash_embedding.argtypes = [
            ctypes.POINTER(ctypes.c_float), ctypes.c_size_t,
        ]
        lib.xxh3_model_hash_embedding.restype = ctypes.c_uint64
        lib.xxh3_model_voice_fingerprint.argtypes = [
            ctypes.POINTER(ctypes.c_int16), ctypes.c_size_t, ctypes.c_int,
            ctypes.POINTER(_VoiceFp),
        ]
        lib.xxh3_model_voice_fingerprint.restype = ctypes.c_int
        _LIB = lib
        return _LIB


def _to_i64(value: int) -> int:
    """Convert a uint64 hash to signed int64 so BSON/MongoDB can store it.

    BSON has no unsigned 64-bit integer. Passing a value >= 2**63 to pymongo
    raises OverflowError, so wrap the bits through ctypes.c_int64.
    """
    return int(ctypes.c_int64(int(value) & 0xFFFFFFFFFFFFFFFF).value)


def _encode_text(text: str | bytes) -> bytes:
    return text if isinstance(text, bytes) else text.encode("utf-8")


def _normalize_l1_text(text: str | bytes) -> bytes:
    """Canonical form for L1 hashing: lowercase and collapsed whitespace.

    Makes "Hello, WORLD" and "hello, world  " produce the same fact_xxh3 key.
    """
    s = text.decode("utf-8", "replace") if isinstance(text, bytes) else text
    return " ".join(s.split()).lower().encode("utf-8")


def hash_text(text: str | bytes) -> int | None:
    """fact_xxh3: 64-bit XXH3 hash of normalized text, as signed int64."""
    lib = _load_lib()
    if lib is None:
        return None
    data = _normalize_l1_text(text)
    return _to_i64(lib.xxh3_model_hash_text(data, len(data)))


def hash_embedding(vector: list[float]) -> int | None:
    """emb_xxh3: 64-bit XXH3 hash of a float embedding, as signed int64."""
    lib = _load_lib()
    if lib is None or not vector:
        return None
    arr = (ctypes.c_float * len(vector))(*vector)
    return _to_i64(lib.xxh3_model_hash_embedding(arr, len(vector)))


class _ModelHandle:
    """Owns one mmap'd model.bin and is safe for concurrent reads."""

    def __init__(self, path: Path) -> None:
        self._lib = _load_lib()
        self._m = _Model()
        self._ok = False
        if self._lib is not None and self._lib.xxh3_model_open(
            str(path).encode("utf-8"), ctypes.byref(self._m)
        ) == 0:
            self._ok = True

    @property
    def ok(self) -> bool:
        return self._ok

    def __del__(self) -> None:
        try:
            if self._ok and self._lib is not None:
                self._lib.xxh3_model_close(ctypes.byref(self._m))
        except Exception:
            pass

    def lookup_word(self, word: str) -> int:
        if not self._ok:
            return -1
        data = _encode_text(word)
        return self._lib.xxh3_model_lookup_word(
            ctypes.byref(self._m), data, len(data)
        )

    def predict(self, prev: str) -> str | None:
        if not self._ok:
            return None
        data = _encode_text(prev)
        out = ctypes.create_string_buffer(64)
        rc = self._lib.xxh3_model_predict(
            ctypes.byref(self._m), data, len(data), out, 64
        )
        return out.value.decode("utf-8", "replace") if rc == 0 else None

    def predict_text(self, text: str) -> str | None:
        if not self._ok:
            return None
        data = _encode_text(text)
        out = ctypes.create_string_buffer(64)
        rc = self._lib.xxh3_model_predict_text(
            ctypes.byref(self._m), data, len(data), out, 64
        )
        return out.value.decode("utf-8", "replace") if rc == 0 else None

    def correct(self, prev: str, token: str) -> tuple[str, int] | None:
        """Return (word, status): status 0 exact, 1 corrected, -1 no candidate."""
        if not self._ok:
            return None
        pdata = _encode_text(prev or "")
        tdata = _encode_text(token)
        out = ctypes.create_string_buffer(64)
        rc = self._lib.xxh3_model_correct(
            ctypes.byref(self._m), pdata, len(pdata),
            tdata, len(tdata), out,
        )
        if rc < 0:
            return None
        return out.value.decode("utf-8", "replace"), rc


def _get_model() -> _ModelHandle | None:
    global _MODEL, _MODEL_TRIED
    with _LOCK:
        if _MODEL_TRIED:
            return _MODEL
        _MODEL_TRIED = True
        if _MODEL_PATH.is_file():
            handle = _ModelHandle(_MODEL_PATH)
            _MODEL = handle if handle.ok else None
        return _MODEL


def predict_next(prev: str) -> str | None:
    model = _get_model()
    return model.predict(prev) if model else None


def predict_text(text: str) -> str | None:
    model = _get_model()
    return model.predict_text(text) if model else None


def correct(prev: str, token: str) -> str | None:
    """Context-correct one token; returns the chosen word or None."""
    model = _get_model()
    if not model:
        return None
    result = model.correct(prev, token)
    return result[0] if result else None


def voice_fingerprint(pcm: bytes | bytearray, sample_rate: int) -> dict[str, Any] | None:
    """Fingerprint mono int16 PCM; returns None when the library is absent."""
    lib = _load_lib()
    if lib is None or sample_rate <= 0:
        return None
    nsamples = len(pcm) // 2
    if nsamples == 0:
        return None
    buf = (ctypes.c_int16 * nsamples).from_buffer_copy(bytes(pcm[: nsamples * 2]))
    fp = _VoiceFp()
    if lib.xxh3_model_voice_fingerprint(buf, nsamples, sample_rate, ctypes.byref(fp)) != 0:
        return None
    return {
        "key": fp.key,
        "bitmask": fp.bitmask,
        "rms": fp.rms,
        "peak_ratio": fp.peak_ratio,
        "frames": fp.frames,
        "sample_rate": fp.sample_rate,
        "bins": fp.bins,
        "active_bins": fp.active_bins,
        "is_silence": bool(fp.is_silence),
        "is_noise": bool(fp.is_noise),
    }
