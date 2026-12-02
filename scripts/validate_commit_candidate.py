"""Owned Git-index fixtures for isolated commit source verification."""
from __future__ import annotations

from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.verify_commit_candidate import verify_candidate


def verify_index_identity() -> None:
    with tempfile.TemporaryDirectory(prefix="commit-candidate-") as directory:
        root = Path(directory)
        repository = root / "repository"
        candidate = root / "candidate"
        repository.mkdir()
        candidate.mkdir()
        subprocess.run(["git", "init", "--quiet", str(repository)], check=True)
        assert verify_candidate(repository, candidate) == ["Git index contains no source files"]
        nested = repository / "nested"
        nested.mkdir()
        assert verify_candidate(nested, candidate) == [
            "source directory is not the Git repository root",
        ]
        name = "example source.cpp"
        original = b"source with exact bytes\n"
        (repository / name).write_bytes(original)
        subprocess.run(["git", "-c", "core.autocrlf=false", "add", "--", name],
                       cwd=repository, check=True)
        shutil.copyfile(repository / name, candidate / name)
        assert not verify_candidate(repository, candidate)
        # Unstaged edits in the source checkout must not change the candidate.
        (repository / name).write_bytes(b"uncommitted implementation\n")
        assert not verify_candidate(repository, candidate)
        (candidate / name).write_bytes(original.replace(b"\n", b"\r\n"))
        assert verify_candidate(repository, candidate) == [f"different: {name}"]
        (candidate / name).unlink()
        assert verify_candidate(repository, candidate) == [f"missing: {name}"]
        (candidate / name).write_bytes(original)
        (candidate / "runtime.log").write_text("local build output", encoding="utf-8")
        assert not verify_candidate(repository, candidate)
    print("[ok] candidate verification uses every indexed file, exact bytes and staged source identity")


if __name__ == "__main__":
    verify_index_identity()
