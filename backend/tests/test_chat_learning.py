# NOTICE: This file is protected under RCF-PL
"""Unit tests for online learning from local-chat logs."""
from __future__ import annotations

from unittest.mock import AsyncMock, patch

import pytest

from app.services import chat_learning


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
    def __init__(self, docs=None):
        self.docs = docs or []
        self.update_one = AsyncMock()
        self.find_args = None

    def find(self, *args, **kwargs):
        self.find_args = (args, kwargs)
        return _FakeCursor(self.docs)


class _FakeMongo:
    def __init__(self, docs=None):
        self.coll = _FakeCollection(docs)

    def __getitem__(self, name):
        assert name == chat_learning.LOG_COLLECTION
        return self.coll


@pytest.mark.asyncio
async def test_record_skips_empty_and_fallback():
    db = AsyncMock()
    with patch.object(chat_learning.memory, "get_mongo_db", new_callable=AsyncMock) as get_db:
        await chat_learning.record(db, user_id=1, question="", reply="a", source="lexical")
        await chat_learning.record(db, user_id=1, question="q", reply="", source="lexical")
        await chat_learning.record(db, user_id=1, question="q", reply="a", source="fallback")
        await chat_learning.record(db, user_id=1, question="q", reply="a", source="error")
    get_db.assert_not_called()


@pytest.mark.asyncio
async def test_record_upserts_and_swallows_errors():
    db = AsyncMock()
    mongo = _FakeMongo()
    with (
        patch.object(chat_learning.memory, "get_mongo_db", new_callable=AsyncMock, return_value=mongo),
        patch.object(chat_learning, "_xxh3_hash_text", return_value=123),
    ):
        await chat_learning.record(
            db, user_id=1, agent_id=2, question="  What is the name?  ", reply=" Aladdin ",
            source="lexical", fact_id="f1", score=0.9,
        )
    update_one = mongo.coll.update_one
    update_one.assert_awaited_once()
    filt, update = update_one.await_args.args
    assert filt == {"user_id": 1, "agent_id": 2, "q_hash": 123}
    assert update["$set"]["question"] == "What is the name?"
    assert update["$set"]["reply"] == "Aladdin"
    assert update["$set"]["fact_id"] == "f1"
    assert update["$inc"] == {"count": 1}
    assert "upsert" in update_one.await_args.kwargs


@pytest.mark.asyncio
async def test_record_does_not_raise_when_db_fails():
    db = AsyncMock()
    with patch.object(
        chat_learning.memory, "get_mongo_db",
        new_callable=AsyncMock, side_effect=RuntimeError("down"),
    ):
        await chat_learning.record(db, user_id=1, question="q", reply="a", source="lexical")


@pytest.mark.asyncio
async def test_search_learned_empty_question_returns_empty():
    db = AsyncMock()
    assert await chat_learning.search_learned(db, user_id=1, question="  ") == []


@pytest.mark.asyncio
async def test_search_learned_returns_matching_reply_and_applies_boost():
    docs = [
        {"_id": "1", "question": "what is the user name", "reply": "Aladdin", "count": 5, "source": "lexical", "fact_id": "f1"},
        {"_id": "2", "question": "slack webhook url", "reply": "URL", "count": 1, "source": "lexical", "fact_id": "f2"},
    ]
    mongo = _FakeMongo(docs)
    db = AsyncMock()
    with patch.object(chat_learning.memory, "get_mongo_db", new_callable=AsyncMock, return_value=mongo):
        hits = await chat_learning.search_learned(db, user_id=1, question="what is the user name now?")
    assert hits
    assert hits[0]["fact"] == "Aladdin"
    assert hits[0]["count"] == 5
    assert hits[0]["score"] > hits[0]["raw_score"]
    assert hits[0]["fact_id"] == "f1"


@pytest.mark.asyncio
async def test_search_learned_filters_by_agent_and_handles_no_logs():
    mongo = _FakeMongo([])
    db = AsyncMock()
    with patch.object(chat_learning.memory, "get_mongo_db", new_callable=AsyncMock, return_value=mongo):
        assert await chat_learning.search_learned(db, user_id=1, agent_id=7, question="question") == []
    args, _ = mongo.coll.find_args
    assert args[0]["agent_id"] == {"$in": [7, None]}


@pytest.mark.asyncio
async def test_search_learned_does_not_raise_when_db_fails():
    db = AsyncMock()
    with patch.object(
        chat_learning.memory, "get_mongo_db",
        new_callable=AsyncMock, side_effect=RuntimeError("down"),
    ):
        assert await chat_learning.search_learned(db, user_id=1, question="question") == []
