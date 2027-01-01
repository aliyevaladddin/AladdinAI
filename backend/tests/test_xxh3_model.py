# NOTICE: This file is protected under RCF-PL
"""Unit tests for the Py/ctypes xxh3_model binding (no native lib required)."""
from __future__ import annotations

import ctypes
from pathlib import Path
from unittest.mock import MagicMock, patch

import pytest

from app.services import xxh3_model as m


def test_to_i64_and_normalization_helpers():
    assert m._to_i64(2**63) == -(2**63)
    assert m._to_i64(2**64 - 1) == -1
    assert m._normalize_l1_text("Hello,  WORLD  ") == b"hello, world"
    assert m._normalize_l1_text(b"  A   B ") == b"a b"
    assert m._encode_text("abc") == b"abc"
    assert m._encode_text(b"abc") == b"abc"


def test_hash_absent_lib_returns_none():
    with patch.object(m, "_load_lib", return_value=None):
        assert m.hash_text("x") is None
        assert m.hash_embedding([0.1]) is None


def test_hash_text_uses_normalized_bytes():
    lib = MagicMock()
    lib.xxh3_model_hash_text.return_value = (2**64) - 1
    with patch.object(m, "_load_lib", return_value=lib):
        assert m.hash_text(" Hello ") == -1
    args = lib.xxh3_model_hash_text.call_args.args
    assert args[0] == b"hello"
    assert args[1] == len(b"hello")


def test_hash_embedding_empty_or_lib_behavior():
    lib = MagicMock()
    lib.xxh3_model_hash_embedding.return_value = 5
    with patch.object(m, "_load_lib", return_value=lib):
        assert m.hash_embedding([]) is None
        assert m.hash_embedding([0.5, -0.5]) == 5


def test_voice_fingerprint_validates_input():
    with patch.object(m, "_load_lib", return_value=None):
        assert m.voice_fingerprint(b"\x00\x00", 16000) is None
    lib = MagicMock()
    with patch.object(m, "_load_lib", return_value=lib):
        assert m.voice_fingerprint(b"", 16000) is None
        assert m.voice_fingerprint(b"\x01\x02", 0) is None


def test_voice_fingerprint_returns_dict():
    lib = MagicMock()

    def fill(buf, nsamples, rate, out_ptr):
        fp = ctypes.cast(out_ptr, ctypes.POINTER(m._VoiceFp)).contents
        fp.key = 7
        fp.bitmask = 8
        fp.rms = 1.5
        fp.peak_ratio = 0.2
        fp.frames = 3
        fp.sample_rate = 16000
        fp.bins = 40
        fp.active_bins = 12
        fp.is_silence = 0
        fp.is_noise = 0
        return 0

    lib.xxh3_model_voice_fingerprint.side_effect = fill
    with patch.object(m, "_load_lib", return_value=lib):
        fp = m.voice_fingerprint(b"\x01\x02" * 10, 16000)
    assert fp is not None
    assert fp["key"] == 7
    assert fp["sample_rate"] == 16000
    assert fp["is_silence"] is False
    assert fp["active_bins"] == 12

    lib.xxh3_model_voice_fingerprint.side_effect = None
    lib.xxh3_model_voice_fingerprint.return_value = -1
    with patch.object(m, "_load_lib", return_value=lib):
        assert m.voice_fingerprint(b"\x01\x02", 16000) is None


def test_model_handle_lookup_and_predict():
    lib = MagicMock()
    lib.xxh3_model_open.return_value = 0
    lib.xxh3_model_lookup_word.return_value = 4
    lib.xxh3_model_predict.return_value = 0
    lib.xxh3_model_predict_text.return_value = 0
    lib.xxh3_model_correct.return_value = 1

    def write_word(buf):
        ctypes.memmove(buf, b"world", 6)

    lib.xxh3_model_predict.side_effect = lambda *a: (write_word(a[3]), 0)[1]
    lib.xxh3_model_predict_text.side_effect = lambda *a: (write_word(a[3]), 0)[1]

    def correct(handle, pdata, plen, tdata, tlen, out):
        ctypes.memmove(out, b"world", 6)
        return 1

    lib.xxh3_model_correct.side_effect = correct

    with patch.object(m, "_load_lib", return_value=lib):
        handle = m._ModelHandle(Path("fake.bin"))
    assert handle.ok
    assert handle.lookup_word("x") == 4
    assert handle.predict("hello") == "world"
    assert handle.predict_text("hello") == "world"
    assert handle.correct("hello", "wrld") == ("world", 1)
    # __del__ closes the model
    del handle
    lib.xxh3_model_close.assert_called_once()


def test_model_handle_failure_and_helpers_without_lib():
    lib = MagicMock()
    lib.xxh3_model_open.return_value = -1
    with patch.object(m, "_load_lib", return_value=lib):
        handle = m._ModelHandle(Path("fake.bin"))
    assert handle.ok is False
    assert handle.lookup_word("x") == -1
    assert handle.predict("x") is None
    assert handle.predict_text("x") is None
    assert handle.correct("x", "y") is None


def test_public_wrappers_delegate_to_model():
    model = MagicMock()
    model.predict.return_value = "next"
    model.predict_text.return_value = "last"
    model.correct.return_value = ("fixed", 1)
    with patch.object(m, "_get_model", return_value=model):
        assert m.predict_next("a") == "next"
        assert m.predict_text("a b") == "last"
        assert m.correct("a", "fixd") == "fixed"
    with patch.object(m, "_get_model", return_value=None):
        assert m.predict_next("a") is None
        assert m.predict_text("a") is None
        assert m.correct("a", "b") is None
