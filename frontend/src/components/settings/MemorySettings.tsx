// NOTICE: This file is protected under RCF-PL
"use client";

import { useEffect, useState } from "react";
import { toast } from "sonner";
import { api } from "@/lib/api";
import { Button } from "@/components/ui/button";
import { Brain, RotateCw, AlertTriangle } from "lucide-react";

type StorageBackend = "local" | "mongodb";

interface SystemSettings {
  id: number | null;
  user_id: number;
  media_storage_backend: StorageBackend;
  embedding_provider_id: number | null;
  embeddings_enabled: boolean;
  created_at: string;
  updated_at: string;
}

export function MemorySettings() {
  const [settings, setSettings] = useState<SystemSettings | null>(null);
  const [loading, setLoading] = useState(true);
  const [loadError, setLoadError] = useState<string | null>(null);
  const [saving, setSaving] = useState(false);
  const [reloadKey, setReloadKey] = useState(0);

  useEffect(() => {
    let cancelled = false;
    setLoading(true);
    api
      .get<SystemSettings>("/settings", { bypassCache: true })
      .then((data) => {
        if (cancelled) return;
        setSettings(data);
        setLoadError(null);
      })
      .catch((err: unknown) => {
        if (cancelled) return;
        setLoadError(err instanceof Error ? err.message : "Failed to load memory settings");
      })
      .finally(() => {
        if (!cancelled) setLoading(false);
      });
    return () => {
      cancelled = true;
    };
  }, [reloadKey]);

  const toggleEmbeddings = async () => {
    if (!settings || saving) return;
    const prev = settings;
    const next = !prev.embeddings_enabled;
    // Optimistic update
    setSettings({ ...prev, embeddings_enabled: next });
    setSaving(true);
    try {
      const data = await api.put<SystemSettings>("/settings", {
        media_storage_backend: prev.media_storage_backend,
        embedding_provider_id: prev.embedding_provider_id,
        embeddings_enabled: next,
      });
      setSettings(data);
      toast.success(next ? "Embeddings enabled" : "Embeddings disabled");
    } catch (err) {
      setSettings(prev);
      toast.error(err instanceof Error ? err.message : "Could not update embeddings setting");
    } finally {
      setSaving(false);
    }
  };

  if (loadError) {
    return (
      <div className="space-y-5">
        <Header />
        <div
          role="alert"
          className="rounded-xl border border-[var(--color-danger)]/30 bg-[var(--color-danger-soft)] p-5 flex items-start gap-3"
        >
          <AlertTriangle size={16} className="text-[var(--color-danger)] mt-0.5 shrink-0" />
          <div className="flex-1 min-w-0">
            <p className="text-sm font-medium text-[var(--color-fg)]">Couldn&apos;t load memory settings</p>
            <p className="text-xs text-[var(--color-fg-muted)] mt-1 break-words">{loadError}</p>
          </div>
          <Button
            variant="outline"
            size="sm"
            onClick={() => setReloadKey((k) => k + 1)}
            className="shrink-0"
          >
            <RotateCw size={13} /> Retry
          </Button>
        </div>
      </div>
    );
  }

  if (loading || !settings) {
    return (
      <div className="space-y-5">
        <Header />
        <div className="rounded-xl border border-[var(--color-border)] bg-[var(--color-surface)] p-5 flex items-center gap-2 text-xs text-[var(--color-fg-subtle)]">
          <RotateCw size={13} className="storage-spin" /> Loading…
        </div>
      </div>
    );
  }

  const enabled = settings.embeddings_enabled;

  return (
    <div className="space-y-5">
      <Header />

      <div className="rounded-xl border border-[var(--color-border)] bg-[var(--color-surface)] p-5 flex items-start justify-between gap-4">
        <div className="min-w-0">
          <h3 className="text-sm font-semibold text-[var(--color-fg)]">Embeddings</h3>
          <p className="text-xs leading-relaxed text-[var(--color-fg-muted)] mt-1">
            When on, memories and documents get an embedding and can be found by meaning
            (semantic vector search). When off, no embedding calls are made; exact matches
            and typo correction still work through the local L1 hashes.
          </p>
          <p className="text-[11px] text-[var(--color-fg-subtle)] mt-2">
            Status:{" "}
            <span className={enabled ? "text-[var(--color-success)]" : "text-[var(--color-fg-muted)]"}>
              {enabled ? "Enabled" : "Disabled"}
            </span>
          </p>
        </div>

        <button
          type="button"
          role="switch"
          aria-checked={enabled}
          aria-label="Embeddings enabled"
          disabled={saving}
          onClick={toggleEmbeddings}
          className={`relative inline-flex h-6 w-11 shrink-0 cursor-pointer items-center rounded-full border transition-colors outline-none focus-visible:ring-3 focus-visible:ring-[var(--color-accent)]/40 disabled:opacity-50 disabled:pointer-events-none ${
            enabled
              ? "border-[var(--color-accent)] bg-[var(--color-accent)]"
              : "border-[var(--color-border-strong)] bg-[var(--color-surface-2)]"
          }`}
        >
          <span
            className={`inline-block h-[18px] w-[18px] rounded-full bg-white shadow transition-transform ${
              enabled ? "translate-x-[22px]" : "translate-x-[3px]"
            }`}
          />
        </button>
      </div>
    </div>
  );
}

function Header() {
  return (
    <div className="flex items-start gap-3">
      <div className="mt-0.5 p-2 rounded-lg bg-[var(--color-surface-2)] text-[var(--color-fg-muted)]">
        <Brain size={16} />
      </div>
      <div>
        <h2 className="text-sm font-semibold text-[var(--color-fg)]">Memory</h2>
        <p className="text-xs text-[var(--color-fg-muted)] mt-0.5">
          How agent memory and documents are indexed for search.
        </p>
      </div>
    </div>
  );
}
