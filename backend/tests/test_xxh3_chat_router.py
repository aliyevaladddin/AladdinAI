# NOTICE: This file is protected under RCF-PL
"""Tests for the local xxh3 chat router."""
from __future__ import annotations

from unittest.mock import AsyncMock, patch


def test_chat_message_requires_text(client, auth_headers):
    res = client.post("/api/xxh3-chat/message", json={"message": "   "}, headers=auth_headers)
    assert res.status_code == 400


def test_chat_teaches_and_answers(client, auth_headers):
    with patch("app.routers.xxh3_chat.tiny_chat.teach", new_callable=AsyncMock, return_value={"id": "m1"}) as teach:
        res = client.post(
            "/api/xxh3-chat/message",
            json={"message": "remember: What is the warehouse code? => 481516"},
            headers=auth_headers,
        )
    assert res.status_code == 200, res.text
    body = res.json()
    assert body["taught"] is True
    assert body["source"] == "taught"
    assert "What is the warehouse code?" in body["reply"]
    teach.assert_awaited_once()
    assert teach.await_args.kwargs["question"] == "What is the warehouse code?"
    assert teach.await_args.kwargs["answer"] == "481516"

    with patch(
        "app.routers.xxh3_chat.tiny_chat.answer",
        new_callable=AsyncMock,
        return_value={"reply": "481516", "source": "learned", "score": 0.9, "hits": []},
    ) as answer:
        res = client.post(
            "/api/xxh3-chat/message",
            json={"message": "what is the warehouse code?"},
            headers=auth_headers,
        )
    assert res.status_code == 200
    assert res.json() == {"reply": "481516", "source": "learned", "score": 0.9, "taught": False}
    answer.assert_awaited_once()


def test_chat_teach_accepts_slash_pipe_and_arrow(client, auth_headers):
    cases = [
        ("/teach Question | Answer", "Question", "Answer"),
        ("learn: Question -> Answer", "Question", "Answer"),
        ("remember Question => Answer", "Question", "Answer"),
    ]
    for text, q, a in cases:
        with patch("app.routers.xxh3_chat.tiny_chat.teach", new_callable=AsyncMock) as teach:
            res = client.post(
                "/api/xxh3-chat/message", json={"message": text}, headers=auth_headers
            )
        assert res.status_code == 200, (text, res.text)
        teach.assert_awaited_once()
        assert teach.await_args.kwargs["question"] == q
        assert teach.await_args.kwargs["answer"] == a


def test_chat_teach_without_separator_is_sent_as_question(client, auth_headers):
    with patch(
        "app.routers.xxh3_chat.tiny_chat.answer",
        new_callable=AsyncMock,
        return_value={"reply": "ok", "source": "lexical", "score": 1.0, "hits": []},
    ) as answer:
        res = client.post(
            "/api/xxh3-chat/message", json={"message": "remember this without a separator"}, headers=auth_headers
        )
    assert res.status_code == 200
    assert res.json()["source"] == "lexical"
    answer.assert_awaited_once()
