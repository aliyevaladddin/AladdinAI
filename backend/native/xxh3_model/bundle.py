#!/usr/bin/env python3
"""Inline xxh3.h into xxh3_model.h for a single-file standalone release."""
from pathlib import Path

here = Path(__file__).resolve().parent
model_h = (here / "xxh3_model.h").read_text()
candidates = [here / "xxh3.h", here.parent / "wrt" / "xxh3.h"]
xxh3 = next((p for p in candidates if p.is_file()), None)
if xxh3 is None:
    raise SystemExit("xxh3.h not found")

start = model_h.index("#if defined(__has_include)")
end = model_h.index("#endif", start) + len("#endif")
header = xxh3.read_text()
bundled = (
    "/* Bundled release: xxh3.h inlined below, no external includes needed. */\n"
    + header
    + "\n"
    + model_h[:start]
    + model_h[end:]
)
out = here / "dist"
out.mkdir(exist_ok=True)
(out / "xxh3_model.h").write_text(bundled)
print(f"wrote {out / 'xxh3_model.h'}")
