# NOTICE: This file is protected under RCF-PL
"""Tests for the non-embedding memory search paths and xxh3 helpers."""
from __future__ import annotations

from types import SimpleNamespace
from unittest.mock import AsyncMock, MagicMock, patch

import pytest

from app.services import memory


class _FakeCursor:
    def __init__(self, docs):
        self._docs = list(docs)

    def sort(self, *args, **kwargs):
        return self

    def limit(self, n):
        return self

    def __aiter__(self):
        self._it = iter(self._docs)
        return self

    async def __anext__(self):
        try:
            return next(self._it)
        except StopIteration:
            raise StopAsyncIteration


class _FakeCollection:
    def __init__(self, docs=None, fail=False):
        self.docs = docs or []
        self.fail = fail
        self.find_calls = []

    def find(self, *args, **kwargs):
        if self.fail:
            raise RuntimeError("mongo down")
        self.find_calls.append((args, kwargs))
        return _FakeCursor(self.docs)


class _FakeMongo:
    def __init__(self, private=None, shared=None):
        self.private = private if private is not None else _FakeCollection()
        self.shared = shared if shared is not None else _FakeCollection()

    def __getitem__(self, name):
        if name == memory.PRIVATE_COLLECTION:
            return self.private
        if name == memory.SHARED_COLLECTION:
            return self.shared
        raise AssertionError(name)


@pytest.mark.asyncio
async def test_search_memory_semantic_ranks_facts():
    db = AsyncMock()
    shared = _FakeCollection([
        {"_id": "1", "fact": "User name is Aladdin.", "agent_id": None},
        {"_id": "2", "fact": "Slack webhook URL for a workspace.", "agent_id": None},
    ])
    mongo = _FakeMongo(shared=shared)
    with patch.object(memory, "get_mongo_db", new_callable=AsyncMock, return_value=mongo):
        hits = await memory.search_memory_semantic(
            db, user_id=1, agent_id=None, query="what is the user name?", min_score=0.2
        )
    assert hits
    assert hits[0]["id"] == "1"
    assert hits[0]["score"] > 0.2
    assert hits[0]["visibility"] == "shared"


@pytest.mark.asyncio
async def test_search_memory_lexical_collects_private_and_shared():
    db = AsyncMock()
    private = _FakeCollection([{"_id": "p1", "fact": "Warehouse code 481516"}])
    shared = _FakeCollection([{"_id": "s1", "fact": "Warehouse code 481516"}])
    mongo = _FakeMongo(private=private, shared=shared)
    with patch.object(memory, "get_mongo_db", new_callable=AsyncMock, return_value=mongo):
        hits = await memory.search_memory_lexical(
            db, user_id=1, agent_id=5, query="warehouse code"
        )
    assert {h["id"] for h in hits} == {"p1", "s1"}
    assert private.find_calls and shared.find_calls


@pytest.mark.asyncio
async def test_search_memory_local_handles_empty_and_errors():
    db = AsyncMock()
    with patch.object(memory, "get_mongo_db", new_callable=AsyncMock, return_value=_FakeMongo()):
        assert await memory.search_memory_lexical(db, user_id=1, agent_id=None, query="q") == []
        assert await memory.search_memory_semantic(db, user_id=1, agent_id=None, query="q") == []
    broken = _FakeMongo(private=_FakeCollection(fail=True), shared=_FakeCollection(fail=True))
    with patch.object(memory, "get_mongo_db", new_callable=AsyncMock, return_value=broken):
        assert await memory.search_memory_lexical(db, user_id=1, agent_id=2, query="q") == []
        assert await memory.search_memory_semantic(db, user_id=1, agent_id=2, query="q") == []


@pytest.mark.asyncio
async def test_embeddings_enabled_respects_env_and_setting():
    db = AsyncMock()
    result = MagicMock()
    result.scalar_one_or_none.return_value = SimpleNamespace(embeddings_enabled=False)
    db.execute.return_value = result

    with patch.dict("os.environ", {"MEMORY_EMBEDDINGS_ENABLED": "false"}):
        assert await memory.embeddings_enabled(db, 1) is False
    with patch.dict("os.environ", {"MEMORY_EMBEDDINGS_ENABLED": "true"}):
        assert await memory.embeddings_enabled(db, 1) is False
    result.scalar_one_or_none.return_value = SimpleNamespace(embeddings_enabled=True)
    with patch.dict("os.environ", {"MEMORY_EMBEDDINGS_ENABLED": "true"}):
        assert await memory.embeddings_enabled(db, 1) is True


@pytest.mark.asyncio
async def test_embeddings_enabled_defaults_true_on_db_error():
    db = AsyncMock()
    db.execute.side_effect = RuntimeError("db down")
    with patch.dict("os.environ", {"MEMORY_EMBEDDINGS_ENABLED": "1"}):
        assert await memory.embeddings_enabled(db, 1) is True


def test_attach_xxh3_adds_hashes_and_survives_missing_core():
    doc = {}
    with (
        patch.object(memory, "_xxh3_text_hash", return_value=11),
        patch.object(memory, "_xxh3_embedding_hash", return_value=22),
    ):
        memory._attach_xxh3(doc, "text", [0.1, 0.2])
    assert doc == {"fact_xxh3": 11, "emb_xxh3": 22}

    doc = {}
    with (
        patch.object(memory, "_xxh3_text_hash", side_effect=RuntimeError("no lib")),
        patch.object(memory, "_xxh3_embedding_hash", side_effect=RuntimeError("no lib")),
    ):
        memory._attach_xxh3(doc, "text", [0.1])
    assert doc == {}


@pytest.mark.asyncio
async def test_find_one_dict_returns_dict_or_none():
    coll = MagicMock()
    coll.find_one = AsyncMock(return_value={"_id": "1"})
    assert await memory._find_one_dict(coll, {"x": 1}) == {"_id": "1"}
    coll.find_one = AsyncMock(side_effect=RuntimeError("x"))
    assert await memory._find_one_dict(coll, {"x": 1}) is None
