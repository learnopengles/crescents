#!/usr/bin/env python3
"""Verify the local Sokol patch inventory and pristine bases."""

from __future__ import annotations

import hashlib
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
SOKOL = ROOT / "third_party" / "sokol"
PATCHES = SOKOL / "PATCHES.md"
EXPECTED_HEADERS = {"sokol_gfx.h", "sokol_app.h", "sokol_audio.h"}
INVENTORY_ROW = re.compile(
    r"^\| `(?P<header>sokol_[^`]+\.h)` \| `(?P<patch>[^`]+\.diff)` \| "
    r"(?P<blocks>\d+) \| `(?P<sha>[0-9a-f]{64})` \|$",
    re.MULTILINE,
)
MARKER = re.compile(r"ECLIPSE-PATCH (BEGIN|END)")

# Check every vendored header and the licence against the same upstream commit.
FAMILY_FILES = {
    "sokol_app.h", "sokol_gfx.h", "sokol_glue.h", "sokol_log.h", "sokol_audio.h", "LICENSE",
}
FAMILY_ROW = re.compile(
    r"^\| `(?P<file>sokol_[a-z]+\.h|LICENSE)` \| `(?P<sha>[0-9a-f]{64})` \|$",
    re.MULTILINE,
)
FAMILY_COMMIT = re.compile(r"pinned to upstream commit\s+`(?P<commit>[0-9a-fA-F]*)`")


def fail(message: str) -> None:
    print(f"lint_sokol_patches: FAIL — {message}", file=sys.stderr)
    raise SystemExit(1)


def load_inventory(patches_text: str) -> dict[str, tuple[str, int, str]]:
    rows = INVENTORY_ROW.findall(patches_text)
    inventory = {
        header: (patch, int(blocks), sha256) for header, patch, blocks, sha256 in rows
    }
    if len(rows) != len(inventory):
        fail(f"{PATCHES.relative_to(ROOT)} has duplicate inventory rows")
    if set(inventory) != EXPECTED_HEADERS:
        fail(
            f"{PATCHES.relative_to(ROOT)} headers are {sorted(inventory)}; "
            f"expected {sorted(EXPECTED_HEADERS)}"
        )
    return inventory


def check_markers(header: Path, expected_blocks: int) -> None:
    open_line = 0
    blocks = 0
    for line_number, line in enumerate(header.read_text(encoding="utf-8").splitlines(), 1):
        match = MARKER.search(line)
        if match is None:
            continue
        if match.group(1) == "BEGIN":
            if open_line:
                fail(f"{header.name}:{line_number}: nested block opened at line {open_line}")
            open_line = line_number
            blocks += 1
        else:
            if not open_line:
                fail(f"{header.name}:{line_number}: ECLIPSE-PATCH END has no BEGIN")
            open_line = 0
    if open_line:
        fail(f"{header.name}:{open_line}: ECLIPSE-PATCH BEGIN has no END")
    if blocks != expected_blocks:
        fail(f"{header.name}: found {blocks} ECLIPSE-PATCH blocks; expected {expected_blocks}")


def reverse_patch(header: Path, artifact: Path, expected_sha256: str) -> None:
    patch_text = artifact.read_text(encoding="utf-8")
    hunks = re.split(r"(?=^@@ )", patch_text, flags=re.MULTILINE)[1:]
    if not hunks or any(
        not any(line.startswith(" ") for line in hunk.splitlines()[1:]) for hunk in hunks
    ):
        fail(f"{header.name}: {artifact.name} must give every hunk context")

    with tempfile.TemporaryDirectory(prefix="eclipse-sokol-patch-") as temp:
        temp_root = Path(temp)
        pristine = temp_root / "third_party" / "sokol" / header.name
        pristine.parent.mkdir(parents=True)
        shutil.copyfile(header, pristine)
        result = subprocess.run(
            ["patch", "-R", "-p1", "-F0", "-f", "-s", "-i", str(artifact)],
            cwd=temp_root,
            capture_output=True,
            text=True,
            check=False,
        )
        if result.returncode != 0:
            detail = (result.stderr or result.stdout).strip()
            fail(f"{header.name}: {artifact.name} does not reverse-apply at zero fuzz: {detail}")
        actual_sha256 = hashlib.sha256(pristine.read_bytes()).hexdigest()
        if actual_sha256 != expected_sha256:
            fail(
                f"{header.name}: reversed pristine SHA-256 is {actual_sha256}; "
                f"expected {expected_sha256}"
            )
        check_fenced(header, pristine)


def check_fenced(header: Path, pristine: Path) -> None:
    """Outside its ECLIPSE-PATCH blocks the header must be the pristine one;
    a block may stand in place of pristine lines."""
    outside: list[str] = []
    numbers: list[int] = []
    fences: set[int] = set()
    inside = False
    for line_number, line in enumerate(header.read_text(encoding="utf-8").splitlines(True), 1):
        match = MARKER.search(line)
        if match and match.group(1) == "BEGIN":
            inside = True
            fences.add(len(outside))
        if not inside:
            outside.append(line)
            numbers.append(line_number)
        if match and match.group(1) == "END":
            inside = False
    stripped = pristine.with_name("outside-fences")
    stripped.write_text("".join(outside), encoding="utf-8")
    result = subprocess.run(
        ["diff", str(pristine), str(stripped)], capture_output=True, text=True, check=False
    )
    if result.returncode > 1:
        fail(f"{header.name}: diff failed: {result.stderr.strip()}")
    for change in re.finditer(r"^\d+(?:,\d+)?([acd])(\d+)(?:,\d+)?$", result.stdout, re.MULTILINE):
        at = int(change.group(2))
        if change.group(1) != "d" or at not in fences:
            line_number = numbers[at - 1] + (change.group(1) == "d") if at else 1
            fail(f"{header.name}:{line_number}: changed outside an ECLIPSE-PATCH block")


def check_family_provenance(patches_text: str, pristine: dict[str, str]) -> None:
    """Check PATCHES.md's family-provenance table against the checkout.

    `pristine` maps each patched header to the pristine
    SHA-256 already verified by reverse_patch(); the other family
    members carry no local patch, so their table row is checked against the
    file on disk directly.
    """
    commit_match = FAMILY_COMMIT.search(patches_text)
    commit = commit_match.group("commit") if commit_match else ""
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        fail(f"{PATCHES.relative_to(ROOT)}: pinned upstream commit {commit!r} is not 40 hex digits")

    rows = FAMILY_ROW.findall(patches_text)
    family = dict(rows)
    if len(rows) != len(family):
        fail(f"{PATCHES.relative_to(ROOT)} has duplicate family-provenance rows")
    missing = FAMILY_FILES - set(family)
    if missing:
        fail(f"{PATCHES.relative_to(ROOT)} family-provenance table is missing {sorted(missing)}")

    for name, expected_sha256 in family.items():
        path = SOKOL / name
        if not path.is_file():
            fail(f"{name}: missing from {SOKOL.relative_to(ROOT)}")
        if name in pristine:
            if expected_sha256 != pristine[name]:
                fail(
                    f"{name}: family-provenance SHA-256 {expected_sha256} does not match "
                    f"the mechanical-inventory pristine SHA-256 {pristine[name]}"
                )
        else:
            actual_sha256 = hashlib.sha256(path.read_bytes()).hexdigest()
            if actual_sha256 != expected_sha256:
                fail(
                    f"{name}: SHA-256 is {actual_sha256}; expected {expected_sha256} "
                    f"from {PATCHES.relative_to(ROOT)}"
                )


def main() -> int:
    patches_text = PATCHES.read_text(encoding="utf-8")
    inventory = load_inventory(patches_text)
    pristine: dict[str, str] = {}
    for header_name, (patch_name, blocks, sha256) in inventory.items():
        header = SOKOL / header_name
        artifact = SOKOL / patch_name
        if not header.is_file() or not artifact.is_file():
            fail(f"{header_name}: missing header or {patch_name}")
        check_markers(header, blocks)
        reverse_patch(header, artifact, sha256)
        pristine[header_name] = sha256
    check_family_provenance(patches_text, pristine)
    print(f"OK: Sokol patches ({len(inventory)} headers, zero-fuzz pristine hashes verified; "
          f"{len(FAMILY_FILES)}-file family provenance verified)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
