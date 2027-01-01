# NOTICE: This file is protected under RCF-PL
"""Unit tests for tiny_chat retrieval cascade."""
from __future__ import annotations

from unittest.mock import AsyncMock, patch

import pytest

from app.services import memory, tiny_chat


@pytest.mark.asyncio
async def test_teach_validates_and_stores_with_l1_key():
    db = AsyncMock()
    with patch.object(tiny_chat.memory, "store_memory", new_callable=AsyncMock, return_value={"id": "x"}) as store:
        with pytest.raises(memory.MemoryError):
            await tiny_chat.teach(db, user_id=1, question=" ", answer="a")
        result = await tiny_chat.teach(db, user_id=1, question="What is the code?", answer="481516")
    assert result == {"id": "x"}
    kwargs = store.await_args.kwargs
    assert kwargs["fact"] == "Question: What is the code?\nAnswer: 481516"
    assert kwargs["l1_text"] == "What is the code?"
    assert kwargs["tags"] == [tiny_chat.TINY_CHAT_TAG]


def test_reply_from_fact_handles_plain_and_legacy_layouts():
    assert tiny_chat._reply_from_fact("Question: q\nAnswer: A") == "A"
    assert tiny_chat._reply_from_fact("first line\nlast: A") == "A"
    assert tiny_chat._reply_from_fact("plain fact") == "plain fact"


@pytest.mark.asyncio
async def test_answer_empty_question_returns_fallback():
    db = AsyncMock()
    res = await tiny_chat.answer(db, user_id=1, question="   ")
    assert res["source"] == "fallback"
    assert res["reply"] == tiny_chat.DEFAULT_FALLBACK


@pytest.mark.asyncio
async def test_answer_memory_hit_records_learning():
    db = AsyncMock()
    hits = [{"id": "1", "fact": "Question: q\nAnswer: A", "score": 0.95}]
    with (
        patch.object(tiny_chat.memory, "search_memory", new_callable=AsyncMock, return_value=hits),
        patch.object(tiny_chat.chat_learning, "record", new_callable=AsyncMock) as record,
    ):
        res = await tiny_chat.answer(db, user_id=1, question="q")
    assert res["reply"] == "A"
    assert res["source"] == "memory"
    assert res["score"] == 0.95
    record.assert_awaited_once()
    assert record.await_args.kwargs["source"] == "memory"


@pytest.mark.asyncio
async def test_answer_ignores_fallback_rows_and_uses_learned():
    db = AsyncMock()
    with (
        patch.object(
            tiny_chat.memory, "search_memory", new_callable=AsyncMock,
            return_value=[{"fact": "recent", "score": 1.0, "fallback": True}],
        ),
        patch.object(
            tiny_chat.chat_learning, "search_learned", new_callable=AsyncMock,
            return_value=[{"id": "l1", "fact": "learned reply", "score": 1.0}],
        ) as learned,
        patch.object(tiny_chat.chat_learning, "record", new_callable=AsyncMock),
    ):
        res = await tiny_chat.answer(db, user_id=1, question="question")
    assert res["reply"] == "learned reply"
    assert res["source"] == "learned"
    learned.assert_awaited_once()


@pytest.mark.asyncio
async def test_answer_uses_lexical_when_learned_is_empty():
    db = AsyncMock()
    with (
        patch.object(tiny_chat.memory, "search_memory", new_callable=AsyncMock, return_value=[]),
        patch.object(tiny_chat.chat_learning, "search_learned", new_callable=AsyncMock, return_value=[]),
        patch.object(
            tiny_chat.memory, "search_memory_lexical", new_callable=AsyncMock,
            return_value=[{"id": "1", "fact": "User name is Aladdin.", "score": 1.0}],
        ),
        patch.object(tiny_chat.chat_learning, "record", new_callable=AsyncMock),
    ):
        res = await tiny_chat.answer(db, user_id=1, question="name?")
    assert res["reply"] == "User name is Aladdin."
    assert res["source"] == "lexical"


@pytest.mark.asyncio
async def test_answer_uses_semantic_when_lexical_is_empty():
    db = AsyncMock()
    with (
        patch.object(tiny_chat.memory, "search_memory", new_callable=AsyncMock, return_value=[]),
        patch.object(tiny_chat.chat_learning, "search_learned", new_callable=AsyncMock, return_value=[]),
        patch.object(tiny_chat.memory, "search_memory_lexical", new_callable=AsyncMock, return_value=[]),
        patch.object(
            tiny_chat.memory, "search_memory_semantic", new_callable=AsyncMock,
            return_value=[{"id": "2", "fact": "fact", "score": 0.5}],
        ),
        patch.object(tiny_chat.chat_learning, "record", new_callable=AsyncMock),
    ):
        res = await tiny_chat.answer(db, user_id=1, question="meaning")
    assert res["reply"] == "fact"
    assert res["source"] == "semantic"


@pytest.mark.asyncio
async def test_answer_uses_documents_and_handles_empty_documents():
    db = AsyncMock()
    with (
        patch.object(tiny_chat.memory, "search_memory", new_callable=AsyncMock, return_value=[]),
        patch.object(tiny_chat.chat_learning, "search_learned", new_callable=AsyncMock, return_value=[]),
        patch.object(tiny_chat.memory, "search_memory_lexical", new_callable=AsyncMock, return_value=[]),
        patch.object(tiny_chat.memory, "search_memory_semantic", new_callable=AsyncMock, return_value=[]),
        patch.object(
            tiny_chat.memory, "search_documents", new_callable=AsyncMock,
            return_value=[{"text": "doc answer", "score": 0.8}],
        ),
    ):
        res = await tiny_chat.answer(db, user_id=1, question="doc?", use_documents=True)
    assert res["source"] == "document"
    assert res["reply"] == "doc answer"

    with (
        patch.object(tiny_chat.memory, "search_memory", new_callable=AsyncMock, return_value=[]),
        patch.object(tiny_chat.chat_learning, "search_learned", new_callable=AsyncMock, return_value=[]),
        patch.object(tiny_chat.memory, "search_memory_lexical", new_callable=AsyncMock, return_value=[]),
        patch.object(tiny_chat.memory, "search_memory_semantic", new_callable=AsyncMock, return_value=[]),
        patch.object(tiny_chat.memory, "search_documents", new_callable=AsyncMock, return_value=[]),
    ):
        res = await tiny_chat.answer(db, user_id=1, question="doc?", use_documents=True)
    assert res["source"] == "fallback"


@pytest.mark.asyncio
async def test_answer_survives_memory_errors():
    db = AsyncMock()
    with (
        patch.object(tiny_chat.memory, "search_memory", new_callable=AsyncMock, side_effect=RuntimeError("x")),
        patch.object(tiny_chat.chat_learning, "search_learned", new_callable=AsyncMock, side_effect=RuntimeError("x")),
        patch.object(tiny_chat.memory, "search_memory_lexical", new_callable=AsyncMock, side_effect=RuntimeError("x")),
        patch.object(tiny_chat.memory, "search_memory_semantic", new_callable=AsyncMock, side_effect=RuntimeError("x")),
    ):
        res = await tiny_chat.answer(db, user_id=1, question="q")
    assert res["source"] == "fallback"


@pytest.mark.asyncio
async def test_answer_records_even_when_record_fails():
    db = AsyncMock()
    hits = [{"id": "1", "fact": "A", "score": 0.95}]
    with (
        patch.object(tiny_chat.memory, "search_memory", new_callable=AsyncMock, return_value=hits),
        patch.object(tiny_chat.chat_learning, "record", new_callable=AsyncMock, side_effect=RuntimeError("fail")),
    ):
        res = await tiny_chat.answer(db, user_id=1, question="q")
    assert res["reply"] == "A"
