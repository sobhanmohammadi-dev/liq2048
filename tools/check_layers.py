#!/usr/bin/env python3
"""Fails when a lower layer includes a higher one (see docs/ARCHITECTURE.md, "Layers").

Usage: python3 tools/check_layers.py   (run from the repository root; also run by CI and by `ctest`-less release checks)
"""
import re, sys, pathlib

# module -> modules it may include (besides itself). Lower layers first.
# module -> modules it may include (besides itself). Mirrors the library graph in CMakeLists.txt, which is a strict DAG:
#   base <- net, i18n, gfx, audio, save <- game <- battle <- shell (app, ui, scenes)
# app, ui and scenes form one library (the shell: window loop, UI toolkit, screens) and may include each other.
ALLOWED = {
    "core":   set(),
    "net":    {"core"},
    "i18n":   {"core"},
    "gfx":    {"core"},
    "audio":  {"core"},
    "save":   {"core"},
    "game":   {"core", "i18n", "save"},
    "battle": {"core", "net", "game", "save"},
    "ui":     {"core", "gfx", "audio", "i18n", "save", "game", "battle", "net", "scenes", "app"},
    "scenes": {"core", "gfx", "audio", "i18n", "save", "game", "battle", "net", "ui", "app"},
    "app":    {"core", "gfx", "audio", "i18n", "save", "game", "battle", "net", "ui", "scenes"},
}
bad = []
for f in sorted(pathlib.Path("src").rglob("*")):
    if f.suffix not in (".cpp", ".hpp") or len(f.parts) < 3:
        continue
    mod = f.parts[1]
    for n, line in enumerate(f.read_text(errors="ignore").splitlines(), 1):
        m = re.match(r'\s*#include\s+"([a-z0-9]+)/', line)
        if m and m.group(1) in ALLOWED and m.group(1) != mod and m.group(1) not in ALLOWED.get(mod, set()):
            bad.append(f"{f}:{n}: {mod} must not include {m.group(1)}")
print("\n".join(bad) or "layers ok")
sys.exit(1 if bad else 0)
