#!/usr/bin/env python3
"""Layer-architecture linter.

Reads tools/layers.yaml; walks src/**/*.{c,h}; for every #include, classifies
it by the layer it points into (or by its sokol/system status); fails on any
illegal cross-layer dependency, sokol-include outside the allowlist, or
restricted-include outside the allowlist.

Each error names the include rule that was broken and explains how to fix it.

Usage:
    python3 tools/lint_layers.py [--root src] [--config tools/layers.yaml]

Exit code: 0 on success, non-zero on any violation.

The parser handles the schema in layers.yaml using the Python standard library.
"""

from __future__ import annotations

import argparse
import fnmatch
import re
import sys
from pathlib import Path

INCLUDE_RE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)([>"])')


def parse_yaml_subset(text: str) -> dict:
    """Hand-rolled parser for the *very narrow* schema in layers.yaml:
       - top-level keys: `layers`, `sokol_allowlist`, `restricted_includes`
       - `layers`: mapping name -> { path: str, allowed_deps: [str, ...] }
       - `sokol_allowlist`: list of glob strings
       - `restricted_includes`: mapping include-name -> { allowlist: [glob, ...] }
       Indentation is significant; uses 2-space indent. Comments (#) and blank
       lines are skipped. Lists may be inline `[a, b]` or block `- item`.
    """
    out: dict = {}
    section = entry = None
    for raw in text.splitlines():
        line = raw.split('#', 1)[0].rstrip()
        if not line.strip():
            continue
        field = line.lstrip(' ')
        indent = len(line) - len(field)
        if indent == 0 and field.endswith(':'):
            section = field[:-1].strip()
            entry = None
            if section in ('layers', 'restricted_includes'):
                out[section] = {}
            elif section == 'sokol_allowlist':
                out[section] = []
            continue

        if section == 'sokol_allowlist':
            if indent >= 2 and field.startswith('- '):
                out[section].append(field[2:].strip().strip('"\''))
        elif section in ('layers', 'restricted_includes'):
            if indent == 2 and field.endswith(':'):
                entry = field[:-1].strip()
                if section == 'restricted_includes':
                    entry = entry.strip('"\'')
                out[section][entry] = {}
            elif indent == 4 and ':' in field:
                key, _, value = field.partition(':')
                value = value.strip()
                if value.startswith('[') and value.endswith(']'):
                    out[section][entry][key.strip()] = [
                        item.strip().strip('"\'') for item in value[1:-1].split(',') if item.strip()
                    ]
                elif section == 'layers':
                    out[section][entry][key.strip()] = value
    return out


def strip_block_comments(text: str) -> str:
    return re.sub(r'/\*.*?\*/', '', text, flags=re.DOTALL)


def iter_includes(path: Path):
    try:
        text = path.read_text(encoding='utf-8', errors='replace')
    except OSError:
        return
    text = strip_block_comments(text)
    for line in text.splitlines():
        line = re.sub(r'//.*$', '', line)
        m = INCLUDE_RE.match(line)
        if not m:
            continue
        yield (m.group(1), m.group(2))


def file_layer(path: Path, layers: dict) -> str | None:
    p = str(path).replace('\\', '/')
    for name, info in layers.items():
        prefix = info['path']
        if p.startswith(prefix + '/'):
            return name
    return None


def fnmatch_any(path: Path, patterns) -> bool:
    p = str(path).replace('\\', '/')
    return any(fnmatch.fnmatchcase(p, pat) for pat in patterns)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--root', default='src')
    ap.add_argument('--config', default='tools/layers.yaml')
    args = ap.parse_args()

    cfg = parse_yaml_subset(Path(args.config).read_text())
    layers = cfg['layers']
    sokol_allow = cfg.get('sokol_allowlist', [])
    restricted = cfg.get('restricted_includes', {})

    src_root = Path(args.root)
    files = sorted(list(src_root.glob('**/*.c')) + list(src_root.glob('**/*.h')))

    violations = []
    enforced = 0

    for f in files:
        layer = file_layer(f, layers)
        if layer is None:
            continue
        enforced += 1
        layer_info = layers[layer]
        allowed = set(layer_info.get('allowed_deps', []) or []) | {layer}

        for kind, header in iter_includes(f):
            if kind == '"':
                first = header.split('/', 1)[0]
                if first in layers:
                    if first not in allowed:
                        violations.append(
                            f"LAYER VIOLATION: {f} includes \"{header}\"\n"
                            f"  from_layer: {layer}\n"
                            f"  to_layer:   {first}\n"
                            f"  rule:       '{layer}' may only depend on: {sorted(allowed - {layer})}\n"
                            f"\n"
                            f"  WHY: This dependency direction is forbidden by tools/layers.yaml.\n"
                            f"       Layers include only inward (AGENTS.md, Layout and hard rule 3)\n"
                            f"       so that core, input and world build and run in the host tests.\n"
                            f"\n"
                            f"  FIX OPTIONS:\n"
                            f"   1. Move the data the outer layer needs into the inner layer's\n"
                            f"      header as plain data, and have the outer layer read it.\n"
                            f"   2. Lift the shared API into 'core/' if it's truly common.\n"
                            f"   3. Update tools/layers.yaml to allow this edge if the\n"
                            f"      architecture is changing on purpose.\n"
                        )
                if header.startswith('sokol_'):
                    if not fnmatch_any(f, sokol_allow):
                        violations.append(
                            f"SOKOL LEAK: {f} includes \"{header}\" but is not in the sokol_allowlist.\n"
                            f"  rule: only these files may include sokol headers:\n" +
                            ''.join(f'    - {p}\n' for p in sokol_allow) +
                            f"\n  WHY: AGENTS.md hard rule 2: sokol stays inside graphics' .c files\n"
                            f"        and *_internal.h headers and the platform shell. gfx.h\n"
                            f"        exposes project types only, and core, input, world, audio\n"
                            f"        and app never see sokol types.\n"
                            f"\n  FIX: Move the sokol-using code into a .c file or a *_internal.h\n"
                            f"        header, OR add this file to tools/layers.yaml's sokol_allowlist.\n"
                        )
            if kind == '<':
                key = f"<{header}>"
                if key in restricted:
                    allowed_globs = restricted[key].get('allowlist', [])
                    if not fnmatch_any(f, allowed_globs):
                        violations.append(
                            f"RESTRICTED INCLUDE: {f} includes {key}\n"
                            f"  rule: only these files may include {key}:\n" +
                            ''.join(f'    - {p}\n' for p in allowed_globs) +
                            f"\n  WHY: tools/layers.yaml's restricted_includes lets only the files\n"
                            f"       listed above include it. The app runs on one thread and takes\n"
                            f"       the time from the platform shell, so the other layers give the\n"
                            f"       same results in the host tests as in the browser.\n"
                            f"\n  FIX: Either remove the include and take the time as an argument\n"
                            f"       from the platform shell (as app_frame takes now_s), or\n"
                            f"       update tools/layers.yaml's restricted_includes section\n"
                            f"       if this is a deliberate architecture change.\n"
                        )

    if violations:
        for msg in violations:
            print(msg, file=sys.stderr)
            print('---', file=sys.stderr)
        print(f"\n{len(violations)} layering violation(s).", file=sys.stderr)
        sys.exit(1)

    # A clean pass over zero enforced files is not a pass. `file_layer` matches
    # on the literal `src/<layer>/` prefix from layers.yaml, so a --root that
    # doesn't produce those paths silently skips everything and still exits 0.
    if files and enforced == 0:
        print(
            f"LINT SETUP ERROR: scanned {len(files)} file(s) under '{src_root}' "
            f"but none matched a layer declared in {args.config}.\n"
            f"  WHY: layer paths are matched as literal prefixes (e.g. 'src/core/'), "
            f"so --root must yield paths of that shape.\n"
            f"  FIX: run from the repo root with the default --root src.",
            file=sys.stderr,
        )
        sys.exit(1)

    print(f"OK: {len(files)} files scanned ({enforced} enforced), no layering violations.")


if __name__ == '__main__':
    main()
