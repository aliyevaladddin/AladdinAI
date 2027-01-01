// NOTICE: This file is protected under RCF-PL
"use client";

import { FormEvent, useEffect, useRef, useState } from "react";
import { api } from "@/lib/api";
import { Button } from "@/components/ui/button";
import { Brain, Send, RotateCw } from "lucide-react";

interface ChatItem {
  role: "user" | "assistant";
  content: string;
  source?: string;
  score?: number;
}

interface MessageResponse {
  reply: string;
  source: string;
  score: number;
  taught?: boolean;
}

const SOURCE_LABEL: Record<string, string> = {
  memory: "memory (L1)",
  lexical: "words (local)",
  semantic: "semantic (correlation)",
  learned: "learned (log)",
  taught: "taught",
  document: "document",
  fallback: "no match",
};

export default function ModelChatPage() {
  const [messages, setMessages] = useState<ChatItem[]>([]);
  const [input, setInput] = useState("");
  const [sending, setSending] = useState(false);
  const endRef = useRef<HTMLDivElement>(null);

  useEffect(() => {
    endRef.current?.scrollIntoView({ behavior: "smooth" });
  }, [messages]);

  const send = async (e?: FormEvent) => {
    e?.preventDefault();
    const text = input.trim();
    if (!text || sending) return;
    setInput("");
    setMessages((prev) => [...prev, { role: "user", content: text }]);
    setSending(true);
    try {
      const res = await api.post<MessageResponse>("/xxh3-chat/message", { message: text });
      setMessages((prev) => [
        ...prev,
        { role: "assistant", content: res.reply, source: res.source, score: res.score },
      ]);
    } catch (err) {
      setMessages((prev) => [
        ...prev,
        {
          role: "assistant",
          content: err instanceof Error ? err.message : "Request failed",
          source: "error",
          score: 0,
        },
      ]);
    } finally {
      setSending(false);
    }
  };

  return (
    <div className="h-full flex flex-col min-h-0">
      <div className="mb-4 flex items-start gap-3">
        <div className="mt-0.5 p-2 rounded-lg bg-[var(--color-surface-2)] text-[var(--color-fg-muted)]">
          <Brain size={16} />
        </div>
        <div>
          <h1 className="text-lg font-semibold text-[var(--color-fg)]">Model Chat</h1>
          <p className="text-xs text-[var(--color-fg-muted)] mt-0.5">
            Test chat for the local xxh3 model. No LLM, no embeddings.
          </p>
        </div>
      </div>

      <div className="rounded-xl border border-[var(--color-border)] bg-[var(--color-surface)] p-3 text-[11px] text-[var(--color-fg-subtle)] mb-3">
        To teach a new answer, write:{" "}
        <code className="font-mono text-[var(--color-fg-muted)]">remember: question =&gt; answer</code>.
        Exact questions are matched by the L1 hash; rewording needs embeddings.
      </div>

      <div className="flex-1 min-h-0 overflow-y-auto rounded-xl border border-[var(--color-border)] bg-[var(--color-surface)] p-4 space-y-3">
        {messages.length === 0 && (
          <p className="text-xs text-[var(--color-fg-subtle)] text-center py-10">
            No messages yet.
          </p>
        )}
        {messages.map((m, i) => (
          <div
            key={i}
            className={`flex gap-3 ${m.role === "user" ? "justify-end" : "justify-start"}`}
          >
            <div
              className={`max-w-[80%] rounded-xl px-3.5 py-2.5 text-sm whitespace-pre-wrap break-words ${
                m.role === "user"
                  ? "bg-gradient-to-br from-blue-500 to-violet-600 text-white"
                  : "bg-[var(--color-surface-2)] border border-[var(--color-border)] text-[var(--color-fg)]"
              }`}
            >
              <div>{m.content}</div>
              {m.role === "assistant" && m.source && (
                <div className="mt-1.5 text-[10px] text-[var(--color-fg-subtle)] font-mono">
                  {SOURCE_LABEL[m.source] || m.source}
                  {typeof m.score === "number" && m.score > 0
                    ? ` · score ${m.score.toFixed(3)}`
                    : ""}
                </div>
              )}
            </div>
          </div>
        ))}
        {sending && (
          <div className="flex items-center gap-1.5 text-xs text-[var(--color-fg-subtle)]">
            <RotateCw size={12} className="storage-spin" /> Thinking…
          </div>
        )}
        <div ref={endRef} />
      </div>

      <form onSubmit={send} className="mt-3 flex items-end gap-2">
        <textarea
          value={input}
          onChange={(e) => setInput(e.target.value)}
          onKeyDown={(e) => {
            if (e.key === "Enter" && !e.shiftKey) {
              e.preventDefault();
              send();
            }
          }}
          rows={1}
          placeholder="Ask something, or teach: remember: question => answer"
          className="input flex-1 min-h-[42px] max-h-[160px] resize-none"
        />
        <Button type="submit" disabled={sending || !input.trim()} size="sm" className="h-[42px]">
          <Send size={14} />
        </Button>
      </form>
    </div>
  );
}
