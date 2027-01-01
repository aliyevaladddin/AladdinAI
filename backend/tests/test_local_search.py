# NOTICE: This file is protected under RCF-PL
"""Unit tests for local word-overlap and correlation search."""
from __future__ import annotations

from app.services.local_search import (
    _feature_set,
    _tokens_match,
    rank_semantic,
    rank_texts,
    score_text,
    tokenize,
)


def test_tokenize_normalizes_synonyms_and_drops_stopwords():
    toks = tokenize("What are the names of users? Mail: name!")
    assert toks == ["name", "user", "email", "name"]


def test_tokenize_empty_text_returns_empty_list():
    assert tokenize("") == []
    assert tokenize(None) == []


def test_tokens_match_handles_prefix_word_forms():
    assert _tokens_match("warehouse", "warehouses")
    assert _tokens_match("login", "logins")
    assert not _tokens_match("cat", "catalog")
    assert not _tokens_match("home", "tome")


def test_score_text_recall_and_empty_cases():
    recall, matched = score_text(["name", "user"], ["user", "name", "aladdin"])
    assert recall == 1.0
    assert matched == 2
    assert score_text([], ["x"]) == (0.0, 0)
    assert score_text(["x"], []) == (0.0, 0)


def test_feature_set_adds_words_and_neighbour_pairs():
    feats = _feature_set("name of user aladdin", window=2)
    assert "name" in feats
    assert "user" in feats
    assert "name|user" in feats
    assert "aladdin|name" in feats
    assert "aladdin|user" in feats


def test_rank_semantic_prefers_matching_doc_and_respects_threshold():
    docs = [
        ("a", "User name is Aladdin."),
        ("b", "Slack webhook URL for a workspace."),
    ]
    ranked = rank_semantic("what is the user name?", docs, min_score=0.2)
    assert ranked
    assert ranked[0][0] == "a"
    assert 0.0 < ranked[0][1] <= 1.0
    assert rank_semantic("mars", docs, min_score=0.25) == []


def test_rank_semantic_empty_query_and_limit():
    assert rank_semantic("", [("a", "fact")]) == []
    docs = [("a", "user name"), ("b", "user name"), ("c", "user name")]
    ranked = rank_semantic("name", docs, min_score=0.1, limit=2)
    assert len(ranked) == 2


def test_rank_texts_scores_prefix_and_handles_noise():
    docs = [
        ("a", "Warehouse code 481516"),
        ("b", "What about mars"),
    ]
    ranked = rank_texts("warehouse code", docs, min_score=0.5)
    assert ranked == [("a", 1.0)]
    assert rank_texts("", docs) == []
    assert rank_texts("code", [("x", "")]) == []


def test_rank_texts_threshold_can_reject_below_min():
    docs = [("a", "Warehouse code")]
    assert rank_texts("warehouse code", docs, min_score=1.1) == []
