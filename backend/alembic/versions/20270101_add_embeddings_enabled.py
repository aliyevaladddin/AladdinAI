"""add embeddings_enabled toggle to system_settings

Revision ID: 20270101embtog
Revises: 20260908embprov
Create Date: 2027-01-01
"""
from alembic import op
import sqlalchemy as sa

revision = "20270101embtog"
down_revision = "20260908embprov"
branch_labels = None
depends_on = None


def upgrade() -> None:
    op.add_column(
        "system_settings",
        sa.Column(
            "embeddings_enabled",
            sa.Boolean(),
            nullable=False,
            server_default=sa.true(),
        ),
    )


def downgrade() -> None:
    op.drop_column("system_settings", "embeddings_enabled")
