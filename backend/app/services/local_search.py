# NOTICE: This file is protected under RCF-PL
"""Simple lexical (word-overlap) search for the local xxh3 model mode.

Used when embeddings are disabled: no provider call, no vector search. It
tokenizes text and scores documents by how many query words they contain,
with light prefix matching so Russian/English word forms ("склад" vs
"склада") still match. This is not semantic search — true synonyms need
embeddings.
"""
from __future__ import annotations

import math
import re
from collections import Counter

_TOKEN_RE = re.compile(r"[0-9a-zA-Zа-яА-ЯёЁ]+")

# Very small stopword list: words that carry no topic (ru + en).
_STOPWORDS = {
    # ru
    "и", "в", "во", "не", "что", "он", "на", "я", "с", "со", "как", "а", "то",
    "все", "она", "так", "его", "но", "да", "ты", "к", "у", "же", "вы", "за",
    "бы", "по", "только", "ее", "мне", "было", "вот", "от", "меня", "еще",
    "нет", "о", "из", "ему", "теперь", "когда", "даже", "ну", "вдруг", "ли",
    "если", "уже", "или", "ни", "быть", "был", "него", "до", "вас", "нибудь",
    "опять", "уж", "вам", "ведь", "там", "потом", "себя", "ничего", "ей",
    "может", "они", "тут", "где", "есть", "надо", "ней", "для", "мы", "тебя",
    "их", "чем", "была", "сам", "чтоб", "без", "будто", "чего", "раз", "тоже",
    "себе", "под", "будет", "ж", "тогда", "кто", "этот", "того", "потому",
    "этого", "какой", "совсем", "ним", "здесь", "этом", "один", "почти",
    "мой", "тем", "чтобы", "нее", "сейчас", "были", "куда", "зачем", "всех",
    "никогда", "можно", "при", "наконец", "два", "об", "другой", "хоть",
    "после", "над", "больше", "тот", "через", "эти", "нас", "про", "всего",
    "них", "какая", "много", "разве", "три", "эту", "моя", "впрочем", "хорошо",
    "свою", "этой", "перед", "иногда", "лучше", "чуть", "том", "нельзя",
    "такой", "им", "более", "всегда", "конечно", "всю", "между", "это", "эта",
    # en
    "the", "a", "an", "and", "or", "but", "if", "then", "so", "of", "to",
    "in", "on", "at", "for", "from", "by", "with", "as", "is", "are", "was",
    "were", "be", "been", "being", "it", "its", "this", "that", "these",
    "those", "i", "you", "he", "she", "we", "they", "me", "him", "her", "us",
    "them", "my", "your", "his", "our", "their", "what", "which", "who",
    "whom", "where", "when", "why", "how", "do", "does", "did", "has", "have",
    "had", "not", "no", "can", "could", "will", "would", "should", "may",
    "might", "about", "into", "than", "too", "very", "just", "there", "here",
}


# Tiny synonym map: different words for the same concept map to one token.
# This gives a little "meaning" without embeddings.
_SYNONYMS = {
    "зовут": "имя", "зовет": "имя", "зовёт": "имя", "звать": "имя",
    "имени": "имя", "именем": "имя", "имена": "имя", "называют": "имя",
    "называется": "имя", "называться": "имя", "назвали": "имя",
    "name": "имя", "names": "имя", "named": "имя", "called": "имя",
    "пользователь": "пользователь", "пользователи": "пользователь",
    "user": "пользователь", "users": "пользователь",
    "почта": "email", "почту": "email", "mail": "email",
    "e-mail": "email", "электронка": "email",
}


def _normalize_token(tok: str) -> str:
    tok = tok.lower().replace("ё", "е")
    return _SYNONYMS.get(tok, tok)


def tokenize(text: str) -> list[str]:
    """Lowercase word tokens without stopwords and single-letter noise."""
    out: list[str] = []
    for raw in _TOKEN_RE.findall(text or ""):
        tok = _normalize_token(raw)
        if len(tok) < 2 or tok in _STOPWORDS:
            continue
        out.append(tok)
    return out


def _tokens_match(a: str, b: str) -> bool:
    if a == b:
        return True
    # Prefix match for word forms: "склад" / "склада", "login" / "logins".
    if len(a) >= 4 and len(b) >= 4 and (a.startswith(b) or b.startswith(a)):
        return True
    return False


def score_text(query_tokens: list[str], doc_tokens: list[str]) -> tuple[float, int]:
    """Return (recall 0..1, count of matched query tokens)."""
    if not query_tokens or not doc_tokens:
        return 0.0, 0
    unique_q = list(dict.fromkeys(query_tokens))
    doc_counts = Counter(doc_tokens)
    matched = 0
    for q in unique_q:
        if any(_tokens_match(q, d) for d in doc_counts):
            matched += 1
    return matched / len(unique_q), matched


def _feature_set(text: str, window: int = 2) -> set[str]:
    """Text features for surprisal-weighted correlation.

    Unigrams plus unordered neighbour pairs within `window` tokens. The pairs
    carry context, so a word can match a different word form/synonym that
    shares its neighbours.
    """
    toks = tokenize(text)
    feats: set[str] = set(toks)
    for i, tok in enumerate(toks):
        for j in range(i + 1, min(i + window + 1, len(toks))):
            other = toks[j]
            a, b = (tok, other) if tok <= other else (other, tok)
            feats.add(f"{a}|{b}")
    return feats


def rank_semantic(
    query: str,
    docs: list[tuple[str, str]],
    *,
    min_score: float = 0.25,
    limit: int = 3,
) -> list[tuple[str, float]]:
    """Surprisal-weighted cosine over text features (RCF correlation formula).

    corr(A, B) = sum_f w(f)[f in A][f in B]
                 / sqrt(sum_f w(f)[f in A]^2 * sum_f w(f)[f in B]^2)

    w(f) = -log P(f) estimated from document frequency across the corpus.
    """
    q_feats = _feature_set(query)
    if not q_feats:
        return []
    doc_feats = {doc_id: _feature_set(text) for doc_id, text in docs}
    n_docs = max(len(docs), 1)

    # w(f) = -log((df + 1) / (N + 1)) = log((N + 1) / (df + 1))
    df: Counter[str] = Counter()
    for feats in doc_feats.values():
        for f in feats:
            df[f] += 1
    weights = {
        f: math.log((n_docs + 1) / (df.get(f, 0) + 1)) + 0.5
        for f in q_feats
    }
    # Also weight doc-only features for the denominator.
    def _w(f: str) -> float:
        if f in weights:
            return weights[f]
        return math.log((n_docs + 1) / (df.get(f, 0) + 1)) + 0.5

    q_norm = math.sqrt(sum(_w(f) for f in q_feats))
    if q_norm <= 0:
        return []

    scored: list[tuple[str, float]] = []
    for doc_id, feats in doc_feats.items():
        if not feats:
            continue
        shared = q_feats & feats
        if not shared:
            continue
        d_norm = math.sqrt(sum(_w(f) for f in feats))
        if d_norm <= 0:
            continue
        score = sum(_w(f) for f in shared) / (q_norm * d_norm)
        if score >= min_score:
            scored.append((doc_id, round(score, 4)))

    scored.sort(key=lambda x: x[1], reverse=True)
    return scored[:limit]


def rank_texts(
    query: str,
    docs: list[tuple[str, str]],
    *,
    min_score: float = 0.5,
    limit: int = 3,
) -> list[tuple[str, float]]:
    """Rank (id, text) docs by query word overlap.

    Returns [(id, score), ...] sorted by score desc. Score combines recall
    (share of query words found in the doc) with an IDF weight so common
    words count less than rare ones.
    """
    q_tokens = tokenize(query)
    if not q_tokens:
        return []
    unique_q = list(dict.fromkeys(q_tokens))
    doc_tokens = {doc_id: tokenize(text) for doc_id, text in docs}

    # Document frequency for each query token.
    df: dict[str, int] = {}
    for q in unique_q:
        df[q] = sum(
            1 for toks in doc_tokens.values()
            if any(_tokens_match(q, t) for t in toks)
        )
    n_docs = max(len(docs), 1)

    scored: list[tuple[str, float]] = []
    for doc_id, text in docs:
        toks = doc_tokens[doc_id]
        if not toks:
            continue
        total_weight = 0.0
        matched_weight = 0.0
        for q in unique_q:
            weight = math.log((n_docs + 1) / (df.get(q, 0) + 1)) + 0.5
            total_weight += weight
            if any(_tokens_match(q, t) for t in toks):
                matched_weight += weight
        if total_weight <= 0:
            continue
        score = matched_weight / total_weight
        if score >= min_score:
            scored.append((doc_id, round(score, 4)))

    scored.sort(key=lambda x: x[1], reverse=True)
    return scored[:limit]
