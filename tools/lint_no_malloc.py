#!/usr/bin/env python3
"""Flag malloc/calloc/realloc/free in src/ outside the platform shell and arena.

Allowed locations: src/platform/* (third-party initialization, OS bridges) and
src/core/arena.c (the arena's own implementation).

Comments and string literals are skipped to avoid false positives.

Exit code: 0 on success, non-zero on any violation.
"""

from __future__ import annotations
import re
import sys
from pathlib import Path

ALLOWED = (
    re.compile(r'^src/platform/'),
    re.compile(r'^src/core/arena\.c$'),
)
NEEDLE = re.compile(r'\b(malloc|calloc|realloc|free)\s*\(')


def strip_comments(text: str) -> str:
    text = re.sub(r'/\*.*?\*/', '', text, flags=re.DOTALL)
    out = []
    for line in text.splitlines():
        line = re.sub(r'//.*$', '', line)
        out.append(line)
    return '\n'.join(out)


def strip_strings(text: str) -> str:
    return re.sub(r'"(?:[^"\\]|\\.)*"', '""', text)


def is_allowed(p: Path) -> bool:
    s = str(p).replace('\\', '/')
    return any(rx.match(s) for rx in ALLOWED)


def main():
    src = Path('src')
    violations = []
    for f in sorted(list(src.glob('**/*.c')) + list(src.glob('**/*.h'))):
        if is_allowed(f):
            continue
        try:
            text = f.read_text(encoding='utf-8', errors='replace')
        except OSError:
            continue
        text = strip_strings(strip_comments(text))
        for i, line in enumerate(text.splitlines(), start=1):
            m = NEEDLE.search(line)
            if m:
                violations.append((f, i, m.group(1), line.strip()))

    if violations:
        for f, ln, sym, line in violations:
            print(f"NO-MALLOC VIOLATION: {f}:{ln}  '{sym}'", file=sys.stderr)
            print(f"  > {line}", file=sys.stderr)
            print(f"  rule: project code below the platform boundary uses arenas, not malloc.", file=sys.stderr)
            print(f"  fix:  allocate via arena_alloc(arena, bytes, align). See src/core/arena.h.", file=sys.stderr)
            print('---', file=sys.stderr)
        print(f"\n{len(violations)} no-malloc violation(s).", file=sys.stderr)
        sys.exit(1)

    print("OK: no malloc/calloc/realloc/free in non-platform code.")


if __name__ == '__main__':
    main()
