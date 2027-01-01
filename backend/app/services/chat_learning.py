# NOTICE: This file is protected under RCF-PL
"""Online learning from local-chat logs.

Every successful exchange (question -> reply) is stored in MongoDB in the
`xxh3_chat_logs` collection. A new question is compared with past questions
using the same surprisal-weighted feature cosine as `local_search`, so a
paraphrase reuses the previous answer even when the fact text has no shared
words with the question.

Repeated matching of the same question increments `count`, which slightly
boosts it. Fallback replies are never stored.
"""
from __future__ import annotations

from datetime import datetime, timezone
from typing import Any

from sqlalchemy.ext.asyncio import AsyncSession

from app.services import memory
from app.services.local_search import rank_semantic
from app.services.xxh3_model import hash_text as _xxh3_hash_text

LOG_COLLECTION = "xxh3_chat_logs"
MAX_LOGS = 1000
MIN_LEARNED_SCORE = 0.55
# Never learn from a generic "I don't know" reply.
_SKIP_SOURCES = {"fallback", "error"}


def _now() -> datetime:
    return datetime.now(timezone.utc)


def _normalize_question(text: str) -> str:
    return " ".join((text or "").lower().split())


def _q_hash(question: str) -> int:
    return int(_xxh3_hash_text(_normalize_question(question)) or 0)


async def record(
    db: AsyncSession,
    *,
    user_id: int,
    question: str,
    reply: str,
    agent_id: int | None = None,
    source: str = "",
    fact_id: str | None = None,
    score: float = 0.0,
) -> None:
    """Store or reinforce one successful question -> reply pair."""
    question = (question or "").strip()
    reply = (reply or "").strip()
    if not question or not reply or source in _SKIP_SOURCES:
        return
    try:
        mdb = await memory.get_mongo_db(db, user_id)
        now = _now()
        await mdb[LOG_COLLECTION].update_one(
            {
                "user_id": user_id,
                "agent_id": agent_id,
                "q_hash": _q_hash(question),
            },
            {
                "$set": {
                    "user_id": user_id,
                    "agent_id": agent_id,
                    "q_hash": _q_hash(question),
                    "question": question,
                    "reply": reply,
                    "source": source,
                    "fact_id": fact_id,
                    "score": float(score),
                    "updated_at": now,
                },
                "$setOnInsert": {"created_at": now},
                "$inc": {"count": 1},
            },
            upsert=True,
        )
    except Exception:  # noqa: BLE001 - learning must never break answering
        memory.log.exception("Failed to record chat-learning log")


async def search_learned(
    db: AsyncSession,
    *,
    user_id: int,
    question: str,
    agent_id: int | None = None,
    limit: int = 3,
    min_score: float = MIN_LEARNED_SCORE,
    max_logs: int = MAX_LOGS,
) -> list[dict[str, Any]]:
    """Find a reply learned from similar past questions."""
    if not (question or "").strip():
        return []
    try:
        mdb = await memory.get_mongo_db(db, user_id)
        filter_: dict[str, Any] = {"user_id": user_id}
        if agent_id is not None:
            filter_["agent_id"] = {"$in": [agent_id, None]}
        cursor = (
            mdb[LOG_COLLECTION]
            .find(
                filter_,
                projection={"question": 1, "reply": 1, "count": 1, "source": 1, "fact_id": 1},
            )
            .sort("updated_at", -1)
            .limit(max_logs)
        )
        logs: dict[str, dict[str, Any]] = {}
        async for doc in cursor:
            logs[str(doc["_id"])] = doc
    except Exception:  # noqa: BLE001
        memory.log.exception("Chat-learning lookup failed")
        return []

    if not logs:
        return []
    ranked = rank_semantic(
        question,
        [(lid, d.get("question", "")) for lid, d in logs.items()],
        min_score=min_score * 0.8,
        limit=max(limit * 3, 10),
    )
    out: list[dict[str, Any]] = []
    for lid, raw_score in ranked:
        doc = logs[lid]
        count = int(doc.get("count") or 1)
        # Reinforced answers get a small boost, capped so one log cannot dominate.
        boost = 1.0 + 0.05 * min(count - 1, 10)
        score = min(1.0, float(raw_score) * boost)
        if score < min_score:
            continue
        out.append(
            {
                "id": lid,
                "fact": doc.get("reply", ""),
                "question": doc.get("question", ""),
                "score": round(score, 4),
                "raw_score": raw_score,
                "count": count,
                "source": doc.get("source", ""),
                "fact_id": doc.get("fact_id"),
            }
        )
    out.sort(key=lambda h: h["score"], reverse=True)
    return out[:limit]
