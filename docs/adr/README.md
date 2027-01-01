// NOTICE: This file is protected under RCF-PL
# Architecture Decision Records

This directory contains Architecture Decision Records (ADRs) for AladdinAI.

## What is an ADR?

An Architecture Decision Record (ADR) captures an important architectural decision made along with its context and consequences. It helps teams understand:
- **Why** a decision was made
- **What** alternatives were considered
- **What** trade-offs were accepted

## Index

| ADR | Title | Status | Date |
|-----|-------|--------|------|
| [0001](0001-self-forging-training.md) | Self-Forging Model Training from Agent Traces | ✅ Accepted | 2026-06-06 |
| [0002](0002-mongodb-vs-postgres.md) | Data Storage Strategy - MongoDB vs Postgres | ✅ Accepted | 2026-06-04 |
| [0003](0003-rcf-webhook-auth.md) | RCF Protocol for Webhook Authentication | ✅ Accepted | 2026-05-30 |
| [0004](0004-nemo-guardrails-deferred.md) | NeMo Guardrails Deferred (langchain-core conflict) | ✅ Accepted | 2026-06-27 |
| [0005](0005-media-storage-abstraction.md) | Unified Media Storage (Local FS vs GridFS) | ✅ Accepted | 2026-06-04 |
| [0006](0006-open-core-edition-boundary.md) | Open-Core Edition Boundary via ALADDIN_EDITION | ✅ Accepted | 2026-06-06 |
| [0007](0007-voice-pipeline-riva.md) | Voice Pipeline on NVIDIA Riva + ffmpeg | ✅ Accepted | 2026-06-27 |
| [0008](0008-orders-status-history-in-activity-metadata.md) | Orders as a Distinct Entity; Status History in Activity Metadata | ✅ Accepted | 2026-07-14 |
| [0009](0009-golden-set-and-harness.md) | Golden Set + Evaluation Harness (Self-Forging Layers 2 & 3) | ✅ Accepted | 2026-07-14 |
| [0010](0010-native-agent-meta-search.md) | Native Agent Meta-Search Engine & Universal Tool Discovery | ✅ Accepted | 2026-07-20 |
| [0011](0011-multi-agent-swarm-and-tools.md) | Multi-Agent Swarm Orchestration & Autonomous Tools Architecture | ✅ Accepted | 2026-07-20 |
| [0012](0012-pluggable-image-gen-backends.md) | Pluggable Image Generation Backends (NIM FLUX sunset → DashScope) | ✅ Accepted | 2026-08-16 |
| [0013](0013-file-workspace-append-only-agent-safety.md) | File Workspace — Append-Only Versions & Agent Actions Under Human Membership | ✅ Accepted | 2026-08-25 |
| [0015](0015-xxh3-model-native-core.md) | Нативное C11-ядро xxh3_model: предиктор, корректор, голосовой отпечаток и L1-поиск памяти | ✅ Accepted | 2027-01-01 |

## Status Definitions

- **Proposed** - Under discussion, not yet decided
- **Accepted** - Decision made and implemented
- **Deprecated** - No longer relevant or superseded
- **Superseded by ADR-XXXX** - Replaced by a newer decision

## Creating a New ADR

1. Copy the template:
   ```bash
   cd docs/adr
   cp template.md NNNN-short-title.md
   ```

2. Fill in all sections:
   - Context: Why is this decision needed?
   - Decision: What are we doing?
   - Consequences: What are the impacts?
   - Alternatives: What else did we consider?

3. Get review from team/stakeholders

4. Update this index with the new ADR

## Guidelines

- **Be concise** - ADRs should be scannable
- **Be honest** - Document negative consequences too
- **Be specific** - Include concrete examples and code
- **Link references** - Connect to related code, issues, discussions
- **Update status** - Mark as Deprecated/Superseded when needed

## Categories

### Backend & Infrastructure
- [ADR-0001](0001-self-forging-training.md) - Self-Forging Training
- [ADR-0002](0002-mongodb-vs-postgres.md) - Database Strategy
- [ADR-0005](0005-media-storage-abstraction.md) - Media Storage (Local FS vs GridFS)
- [ADR-0006](0006-open-core-edition-boundary.md) - Open-Core Edition Boundary
- [ADR-0008](0008-orders-status-history-in-activity-metadata.md) - Orders Entity & Status History
- [ADR-0009](0009-golden-set-and-harness.md) - Golden Set + Evaluation Harness
- [ADR-0010](0010-native-agent-meta-search.md) - Native Agent Meta-Search & Universal Tool Discovery
- [ADR-0012](0012-pluggable-image-gen-backends.md) - Pluggable Image Generation Backends
- [ADR-0013](0013-file-workspace-append-only-agent-safety.md) - File Workspace: Append-Only Versions & Agent Safety
- [ADR-0014](0014-wrt-visual-editor.md) - WRT Editor Visual Mode
- [ADR-0015](0015-xxh3-model-native-core.md) - Нативное C11-ядро xxh3_model

### Safety & Voice
- [ADR-0004](0004-nemo-guardrails-deferred.md) - NeMo Guardrails Deferred
- [ADR-0007](0007-voice-pipeline-riva.md) - Voice Pipeline on NVIDIA Riva

### Security
- [ADR-0003](0003-rcf-webhook-auth.md) - RCF Protocol

---

**Template**: [template.md](template.md)
