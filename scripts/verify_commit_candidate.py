"""Verify that an isolated source directory matches every file in the Git index.

Stage only the intended milestone first. This checks source identity, not build
or runtime correctness. Untracked runtime/build artifacts are outside the index.
"""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import subprocess


def verify_candidate(repository: Path, candidate: Path) -> list[str]:
    git_root = subprocess.check_output(
        ["git", "rev-parse", "--show-toplevel"], cwd=repository, text=True,
    ).strip()
    if Path(git_root).resolve() != repository.resolve():
        return ["source directory is not the Git repository root"]
    entries = subprocess.check_output(
        ["git", "ls-files", "--stage", "-z"], cwd=repository,
    ).split(b"\0")
    if not any(entries):
        return ["Git index contains no source files"]
    object_format = subprocess.check_output(
        ["git", "rev-parse", "--show-object-format"], cwd=repository, text=True,
    ).strip()
    failures = []
    for entry in entries:
        if not entry:
            continue
        metadata, encoded_path = entry.split(b"\t", 1)
        mode, expected_hash, stage = metadata.decode("ascii").split()
        name = encoded_path.decode("utf-8")
        if stage != "0" or mode not in ("100644", "100755"):
            failures.append(f"unsupported index entry: {name}")
            continue
        target = candidate / name
        if not target.is_file():
            failures.append(f"missing: {name}")
            continue
        data = target.read_bytes()
        digest = hashlib.new(object_format)
        digest.update(f"blob {len(data)}\0".encode("ascii"))
        digest.update(data)
        if digest.hexdigest() != expected_hash:
            failures.append(f"different: {name}")
    return failures


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate-root", type=Path, required=True)
    args = parser.parse_args()
    candidate = args.candidate_root.resolve()
    if not candidate.is_dir():
        parser.error("--candidate-root must be an existing source directory")
    repository = Path(__file__).resolve().parents[1]
    failures = verify_candidate(repository, candidate)
    if failures:
        for failure in failures:
            print(failure)
        print(f"[FAIL] {len(failures)} candidate source discrepancies against the Git index")
        return 1
    print("[ok] every indexed source file matches the isolated commit candidate")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
