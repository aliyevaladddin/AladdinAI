#!/usr/bin/env python3
"""Backfill fact_xxh3 and emb_xxh3 for existing MongoDB Atlas documents.

Old memory records were saved before the xxh3 core existed, so they have no
fact_xxh3/emb_xxh3 fields. The L1 exact-match path cannot see them until the
hashes are added. This script computes the missing hashes from each document's
existing text and embedding — no re-embedding, no provider calls.

Usage (from backend/):
    python scripts/backfill_xxh3.py           # dry run: count only
    python scripts/backfill_xxh3.py --apply   # write the missing fields
"""
from __future__ import annotations

import argparse
import asyncio
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent.parent))

from sqlalchemy import select

from app.database import async_session
from app.models.mongo_connection import MongoConnection
from app.services import memory
from app.services.xxh3_model import hash_embedding, hash_text

COLLECTIONS = (
    memory.PRIVATE_COLLECTION,
    memory.SHARED_COLLECTION,
    memory.DOCUMENT_COLLECTION,
)


async def backfill_collection(coll, *, apply: bool, limit: int | None) -> dict[str, int]:
    stats = {"scanned": 0, "updated": 0, "skipped": 0, "failed": 0}
    query: dict = {
        "$or": [
            {"fact_xxh3": {"$exists": False}},
            {"emb_xxh3": {"$exists": False}},
        ]
    }
    cursor = coll.find(query, {"fact": 1, "text": 1, "embedding": 1, "fact_xxh3": 1, "emb_xxh3": 1})
    if limit:
        cursor = cursor.limit(limit)
    async for doc in cursor:
        stats["scanned"] += 1
        text = doc.get("fact")
        if not text:
            text = doc.get("text", "")
        vector = doc.get("embedding") or []
        update: dict = {}
        if "fact_xxh3" not in doc:
            h = hash_text(text or "")
            if h is not None:
                update["fact_xxh3"] = h
        if "emb_xxh3" not in doc:
            e = hash_embedding(vector)
            if e is not None:
                update["emb_xxh3"] = e
        if not update:
            stats["skipped"] += 1
            continue
        if apply:
            try:
                # Only fill fields that are still missing, so a concurrent write
                # is never overwritten and a second run changes nothing.
                await coll.update_one(
                    {
                        "_id": doc["_id"],
                        "$or": [{field: {"$exists": False}} for field in update],
                    },
                    {"$set": update},
                )
            except Exception as exc:  # noqa: BLE001
                stats["failed"] += 1
                print(f"    failed {doc.get('_id')}: {exc}")
                continue
        stats["updated"] += 1
    return stats


async def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--apply", action="store_true", help="write changes to Atlas")
    parser.add_argument("--limit", type=int, default=None, help="max docs per collection")
    args = parser.parse_args()

    async with async_session() as db:
        conns = (
            await db.execute(
                select(MongoConnection).where(MongoConnection.status == "connected")
            )
        ).scalars().all()
        if not conns:
            print("No connected MongoDB connections found.")
            return 1

        for conn in conns:
            print(f"Connection user_id={conn.user_id} db={conn.db_name}")
            mdb = await memory.get_mongo_db(db, conn.user_id)
            for name in COLLECTIONS:
                stats = await backfill_collection(
                    mdb[name], apply=args.apply, limit=args.limit
                )
                action = "updated" if args.apply else "would update"
                print(
                    f"  {name}: scanned={stats['scanned']} "
                    f"{action}={stats['updated']} skipped={stats['skipped']} "
                    f"failed={stats['failed']}"
                )
    if not args.apply:
        print("Dry run only. Re-run with --apply to write the hashes.")
    return 0


if __name__ == "__main__":
    raise SystemExit(asyncio.run(main()))
