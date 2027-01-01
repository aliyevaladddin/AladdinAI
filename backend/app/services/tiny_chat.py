"""Tiny retrieval chat over MongoDB Atlas Vector Search.

Local footprint is only the xxh3 core plus Python glue. Knowledge lives in
MongoDB Atlas as facts with embeddings (and L1 xxh3 hashes):
  - `teach()` stores a Q&A pair via `memory.store_memory`;
  - `answer()` retrieves the best matching fact via `memory.search_memory`,
    which first tries the exact `fact_xxh3` B-tree and only then `$vectorSearch`.

No LLM call is made here: the reply is the stored answer text. This keeps the
model tiny and deterministic; add a small LLM later only if free-form
generation is needed.
"""
from __future__ import annotations

from typing import Any

from sqlalchemy.ext.asyncio import AsyncSession

from app.services import chat_learning, memory

TINY_CHAT_TAG = "tiny-chat"
DEFAULT_FALLBACK = "I do not know the answer yet. Add a fact to memory and I will remember it."
# Minimum similarity to treat a vector-search hit as an answer. Below this the
# result is usually an unrelated fact from another embedding model.
MIN_MATCH_SCORE = 0.7


def _format_fact(question: str, answer: str) -> str:
    return f"Question: {question.strip()}\nAnswer: {answer.strip()}"


def _reply_from_fact(fact: str) -> str:
    """Return the answer part of a taught fact, or the fact text itself."""
    marker = "Answer:"
    if marker in fact:
        return fact.split(marker, 1)[1].strip()
    # Legacy Q&A facts use a two-line "label: question / label: answer" layout.
    lines = [line for line in fact.strip().splitlines() if line.strip()]
    if len(lines) >= 2 and ":" in lines[-1]:
        return lines[-1].split(":", 1)[1].strip()
    return fact.strip()


async def teach(
    db: AsyncSession,
    *,
    user_id: int,
    question: str,
    answer: str,
    agent_id: int | None = None,
    visibility: str = "shared",
) -> dict[str, Any]:
    """Store one Q&A pair in Atlas so future questions find it semantically."""
    if not question.strip() or not answer.strip():
        raise memory.MemoryError("question and answer are required")
    fact = _format_fact(question, answer)
    return await memory.store_memory(
        db,
        user_id=user_id,
        agent_id=agent_id,
        fact=fact,
        visibility=visibility,
        tags=[TINY_CHAT_TAG],
        # L1 key is the bare question so exact questions match without embeddings.
        l1_text=question,
    )


async def answer(
    db: AsyncSession,
    *,
    user_id: int,
    question: str,
    agent_id: int | None = None,
    scope: str = "both",
    limit: int = 3,
    use_documents: bool = False,
) -> dict[str, Any]:
    """Find the best reply in Atlas memory (L1 exact hash -> vector search).

    Returns a dict with `reply`, `source` (`memory`, `document` or `fallback`),
    `score` and the raw `hits` for debugging.
    """
    if not question or not question.strip():
        return {"reply": DEFAULT_FALLBACK, "source": "fallback", "score": 0.0, "hits": []}

    try:
        hits = await memory.search_memory(
            db,
            user_id=user_id,
            agent_id=agent_id,
            query=question,
            scope=scope,
            limit=limit,
        )
    except Exception:  # noqa: BLE001 - keep the tiny chat alive without Atlas
        hits = []

    # Rows from the recent-facts fallback are not real matches; ignore them.
    hits = [
        h for h in hits
        if not h.get("fallback") and float(h.get("score", 0.0)) >= MIN_MATCH_SCORE
    ]

    # No embedding hit: reuse a reply learned from similar past questions.
    source = "memory"
    if not hits:
        try:
            hits = await chat_learning.search_learned(
                db,
                user_id=user_id,
                agent_id=agent_id,
                question=question,
                limit=limit,
            )
            if hits:
                source = "learned"
        except Exception:  # noqa: BLE001
            hits = []

    # Still nothing: search stored facts by word overlap (local xxh3 mode).
    if not hits:
        try:
            hits = await memory.search_memory_lexical(
                db,
                user_id=user_id,
                agent_id=agent_id,
                query=question,
                scope=scope,
                limit=limit,
            )
            if hits:
                source = "lexical"
        except Exception:  # noqa: BLE001
            hits = []

    # Still nothing: surprisal-weighted correlation over words + context pairs.
    if not hits:
        try:
            hits = await memory.search_memory_semantic(
                db,
                user_id=user_id,
                agent_id=agent_id,
                query=question,
                scope=scope,
                limit=limit,
            )
            if hits:
                source = "semantic"
        except Exception:  # noqa: BLE001
            hits = []

    if hits:
        best = max(hits, key=lambda h: h.get("score", 0.0))
        reply = _reply_from_fact(best.get("fact", ""))
        try:
            await chat_learning.record(
                db,
                user_id=user_id,
                agent_id=agent_id,
                question=question,
                reply=reply,
                source=source,
                fact_id=best.get("fact_id") or best.get("id"),
                score=float(best.get("score", 0.0)),
            )
        except Exception:  # noqa: BLE001
            pass
        return {
            "reply": reply,
            "source": source,
            "score": float(best.get("score", 0.0)),
            "hits": hits,
        }

    if use_documents:
        try:
            docs = await memory.search_documents(
                db, user_id=user_id, query=question, limit=limit
            )
        except Exception:  # noqa: BLE001
            docs = []
        if docs:
            best = max(docs, key=lambda d: d.get("score", 0.0))
            return {
                "reply": (best.get("text") or "").strip() or DEFAULT_FALLBACK,
                "source": "document",
                "score": float(best.get("score", 0.0)),
                "hits": docs,
            }

    return {"reply": DEFAULT_FALLBACK, "source": "fallback", "score": 0.0, "hits": []}
