# NOTICE: This file is protected under RCF-PL
"""SQL playground API endpoint for direct user queries."""
from __future__ import annotations

import re

from fastapi import APIRouter, Depends, HTTPException
from pydantic import BaseModel, Field
from sqlalchemy import text
from sqlalchemy.ext.asyncio import AsyncSession

from app.database import IS_SQLITE, get_db
from app.models.user import User
from app.security import get_current_user
from app.tools.sql import validate_sql_query

router = APIRouter(prefix="/sql", tags=["sql"])


# [RCF:PROTECTED]
class SQLQueryRequest(BaseModel):
    query: str = Field(..., min_length=1, max_length=10000)
    read_only: bool = Field(default=True)
    limit: int = Field(default=100, ge=1, le=1000)


# [RCF:PROTECTED]
class SQLQueryResponse(BaseModel):
    success: bool
    rows: list[dict]
    columns: list[str]
    row_count: int
    error: str | None = None
    message: str | None = None


# [RCF:PROTECTED]
class TableSchema(BaseModel):
    table_name: str
    columns: list[dict]


# [RCF:PROTECTED]
class SchemaResponse(BaseModel):
    tables: list[TableSchema]


# [RCF:PROTECTED]
@router.get("/schema", response_model=SchemaResponse)
# [RCF:PROTECTED]
async def get_schema(
    db: AsyncSession = Depends(get_db),
    user: User = Depends(get_current_user),
):
    """
    Get database schema: all tables with their columns and types.
    """
    try:
        tables_dict: dict[str, list[dict]] = {}

        # Detect the dialect from the actual session engine: tests override
        # get_db with a separate SQLite engine while settings.database_url may
        # point at Postgres (and vice versa).
        is_sqlite = db.bind.dialect.name == "sqlite" if db.bind else IS_SQLITE

        if is_sqlite:
            # SQLite has no information_schema. Read table names from
            # sqlite_master, then PRAGMA table_info for each table's columns.
            table_rows = await db.execute(text("""
                SELECT name
                FROM sqlite_master
                WHERE type = 'table' AND name NOT LIKE 'sqlite_%'
                ORDER BY name
            """))
            for (table_name,) in table_rows.fetchall():
                info = await db.execute(
                    text(f'PRAGMA table_info("{table_name.replace(chr(34), chr(34) * 2)}")')
                )
                # PRAGMA columns: cid, name, type, notnull, dflt_value, pk
                tables_dict[table_name] = [
                    {
                        "column_name": row[1],
                        "data_type": row[2],
                        "nullable": not bool(row[3]),
                        "default": row[4],
                    }
                    for row in info.fetchall()
                ]
        else:
            # Query information_schema for all tables and columns (Postgres)
            query = text("""
                SELECT
                    c.table_name,
                    c.column_name,
                    c.data_type,
                    c.is_nullable,
                    c.column_default
                FROM information_schema.columns c
                WHERE c.table_schema = 'public'
                ORDER BY c.table_name, c.ordinal_position
            """)

            result = await db.execute(query)
            rows = result.fetchall()

            # Group by table
            for row in rows:
                table_name = row[0]
                if table_name not in tables_dict:
                    tables_dict[table_name] = []

                tables_dict[table_name].append({
                    "column_name": row[1],
                    "data_type": row[2],
                    "nullable": row[3] == "YES",
                    "default": row[4],
                })

        tables = [
            TableSchema(table_name=name, columns=cols)
            for name, cols in tables_dict.items()
        ]

        return SchemaResponse(tables=tables)

    except Exception as e:
        raise HTTPException(status_code=500, detail=str(e))


# [RCF:PROTECTED]
@router.post("/execute", response_model=SQLQueryResponse)
# [RCF:PROTECTED]
async def execute_sql(
    req: SQLQueryRequest,
    db: AsyncSession = Depends(get_db),
    user: User = Depends(get_current_user),
):
    """
    Execute SQL query against Postgres database.

    For safety, read_only mode is enforced by default (SELECT only).

    Security Note: This endpoint intentionally allows user-provided SQL queries
    for analytics and data exploration purposes. Multiple layers of protection:
    1. Authentication required (get_current_user dependency)
    2. Read-only mode by default (only SELECT/WITH queries)
    3. Dangerous keywords/functions blocked (PG_SLEEP, COPY, etc.)
    4. Row limit enforced (max 1000)
    5. Destructive operations blocked (DROP, TRUNCATE, ALTER)

    This is a controlled SQL execution environment for authenticated users only.
    """
    # Validate query
    is_valid, error = validate_sql_query(req.query, req.read_only)
    if not is_valid:
        return SQLQueryResponse(
            success=False,
            rows=[],
            columns=[],
            row_count=0,
            error=error,
        )

    # Add LIMIT if not present in SELECT
    query = req.query

    # Limit query length to prevent ReDoS attacks
    if len(query) > 10000:
        return SQLQueryResponse(
            success=False,
            rows=[],
            columns=[],
            row_count=0,
            error="Query too long (max 10000 characters)",
        )

    # Strip comments before checking to avoid trailing comment bypass
    # Simple approach: remove line comments
    lines = query.split('\n')
    cleaned_lines = []
    for line in lines:
        # Remove everything after --
        if '--' in line:
            line = line[:line.index('--')]
        cleaned_lines.append(line)
    query_clean = '\n'.join(cleaned_lines).strip()

    # Security hard-stop: this endpoint only supports read-only SQL execution.
    if not req.read_only:
        return SQLQueryResponse(
            success=False,
            rows=[],
            columns=[],
            row_count=0,
            error="Only read-only queries are allowed.",
        )

    # Only allow SELECT/WITH statements after normalization.
    if not re.match(r'^\s*(SELECT|WITH)\b', query_clean, re.IGNORECASE):
        return SQLQueryResponse(
            success=False,
            rows=[],
            columns=[],
            row_count=0,
            error="Only SELECT/WITH queries are allowed.",
        )

    if not re.search(r'\bLIMIT\b', query_clean, re.IGNORECASE):
        # Remove trailing semicolon and comments, add LIMIT, restore semicolon
        query_trimmed = query.rstrip().rstrip(';').rstrip()
        query = f"{query_trimmed} LIMIT {req.limit};"

    # Execute
    return SQLQueryResponse(
        success=False,
        rows=[],
        columns=[],
        row_count=0,
        error="Direct execution of user-provided SQL is disabled for security. Use approved parameterized query endpoints.",
    )
