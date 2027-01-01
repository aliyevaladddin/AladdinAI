# NOTICE: This file is protected under RCF-PL
"""Standalone test chat for the local xxh3 model.

No LLM and no embedding provider are used. A message is answered from Atlas
memory via the L1 xxh3 exact-match path (`tiny_chat.answer`). To teach a new
answer from the chat, write `remember: question => answer` (or `/teach question | answer`).
"""
from __future__ import annotations

from fastapi import APIRouter, Depends, HTTPException
from pydantic import BaseModel
from sqlalchemy.ext.asyncio import AsyncSession

from app.database import get_db
from app.models.user import User
from app.security import get_current_user
from app.services import tiny_chat

router = APIRouter(prefix="/xxh3-chat", tags=["xxh3-chat"])

_TEACH_PREFIXES = ("/teach ", "remember:", "remember ", "learn:", "learn ")
_TEACH_SEPARATORS = ("=>", "->", "|")


class MessageIn(BaseModel):
    message: str


class MessageOut(BaseModel):
    reply: str
    source: str
    score: float
    taught: bool = False


def _parse_teach(message: str) -> tuple[str, str] | None:
    text = message.strip()
    lowered = text.lower()
    for prefix in _TEACH_PREFIXES:
        if lowered.startswith(prefix):
            rest = text[len(prefix):].strip()
            for sep in _TEACH_SEPARATORS:
                if sep in rest:
                    question, answer = rest.split(sep, 1)
                    question = question.strip()
                    answer = answer.strip()
                    if question and answer:
                        return question, answer
    return None


@router.post("/message", response_model=MessageOut)
async def send_message(
    body: MessageIn,
    user: User = Depends(get_current_user),
    db: AsyncSession = Depends(get_db),
):
    """Teach a Q&A pair or answer a question with the local xxh3 model."""
    message = (body.message or "").strip()
    if not message:
        raise HTTPException(status_code=400, detail="message is required")

    pair = _parse_teach(message)
    if pair:
        question, answer = pair
        await tiny_chat.teach(
            db, user_id=user.id, question=question, answer=answer
        )
        return MessageOut(
            reply=f"Remembered: \"{question}\" -> \"{answer}\"",
            source="taught",
            score=1.0,
            taught=True,
        )

    result = await tiny_chat.answer(db, user_id=user.id, question=message)
    return MessageOut(
        reply=result["reply"],
        source=result["source"],
        score=float(result["score"]),
    )
