"""Combine isolated validator partitions without treating partial coverage as a pass."""
from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO))
from scripts import _sweep_validators as sweep


def copy_evidence(source: Path, destination: Path) -> None:
    for entry in source.rglob("*"):
        if entry.is_symlink() or not entry.resolve().is_relative_to(source.resolve()):
            raise ValueError("Evidence must remain inside its artifact directory")
        if entry.is_file():
            target = destination / entry.relative_to(source)
            target.parent.mkdir(parents=True, exist_ok=True)
            if target.exists():
                raise ValueError("Duplicate evidence path across validator partitions")
            shutil.copy2(entry, target)


def merge_shards(
    input_root: Path, output_root: Path, *, count: int, source_head: str,
    names: list[str], platform_name: str, architecture: str,
) -> dict:
    if output_root.resolve().is_relative_to(input_root.resolve()):
        raise ValueError("Aggregate output must be outside the input artifacts")
    if count < 1 or len(names) != len(set(names)) or names != sorted(names):
        raise ValueError("Expected a positive shard count and sorted unique validator inventory")
    expected = sweep.partition_plans([sweep.ValidationPlan(name) for name in names], count)
    sweep_sha = hashlib.sha256(Path(sweep.__file__).read_bytes()).hexdigest()
    inputs: dict[int, tuple[Path, dict]] = {}
    results: dict[str, dict] = {}
    origins: dict[str, int] = {}
    for path in sorted(input_root.glob("*/artifacts/platform-results.json")):
        if path.is_symlink() or not path.resolve().is_relative_to(input_root.resolve()):
            raise ValueError("Result file must remain inside its artifact directory")
        document = json.loads(path.read_text(encoding="utf-8"))
        scope = document["shard"]
        index = scope["index"]
        if type(index) is not int or not 0 <= index < count or index in inputs:
            raise ValueError("Missing, duplicate or invalid shard index")
        selected = [plan.name for plan in expected[index]]
        if (scope.get("schema") != "validator-sweep-shard/v1" or scope.get("count") != count
                or scope.get("source_head") != source_head or scope.get("platform") != platform_name
                or scope.get("architecture") != architecture or scope.get("sweep_sha256") != sweep_sha
                or scope.get("full_names") != names or scope.get("selected_names") != selected
                or scope.get("only") != []):
            raise ValueError("Shard source, architecture, inventory or selection does not match")
        rows = document["results"]
        row_names = [row["name"] for row in rows]
        if (len(row_names) != len(set(row_names)) or not set(row_names) <= set(selected)
                or document["planned"] != len(selected)
                or document["completed"] != (len(rows) == len(selected))):
            raise ValueError("Shard result coverage is inconsistent")
        for status, field in (("passed", "passed"), ("failed", "failed"), ("skipped", "skipped")):
            if document[field] != sum(row["status"] == status for row in rows):
                raise ValueError("Shard result counters do not match its rows")
        for row in rows:
            if row["status"] not in {"passed", "failed", "skipped"} or row["name"] in results:
                raise ValueError("Duplicate or invalid validator result")
            results[row["name"]] = row
            origins[row["name"]] = index
        inputs[index] = (path.parents[1], document)
    output_root.mkdir(parents=True, exist_ok=False)
    for index, (artifact, document) in inputs.items():
        selected_stems = {Path(plan.name).stem for plan in expected[index]}
        evidence = artifact / "artifacts/platform-sweep"
        if evidence.exists():
            if evidence.is_symlink() or not evidence.resolve().is_relative_to(artifact.resolve()):
                raise ValueError("Evidence must remain inside its artifact directory")
            for folder in evidence.iterdir():
                if folder.name not in selected_stems or not folder.is_dir() or folder.is_symlink():
                    raise ValueError("Unexpected validator evidence directory")
                copy_evidence(folder, output_root / "artifacts/platform-sweep" / folder.name)
        logs = artifact / "artifacts/platform-results-logs"
        if logs.exists():
            if logs.is_symlink() or not logs.resolve().is_relative_to(artifact.resolve()):
                raise ValueError("Logs must remain inside their artifact directory")
            for log in logs.iterdir():
                if log.is_symlink() or not log.resolve().is_relative_to(artifact.resolve()):
                    raise ValueError("Log must remain inside its artifact directory")
                if not any(log.name == stem + "." + stream + ".log"
                           for stem in selected_stems for stream in ("stdout", "stderr")):
                    raise ValueError("Unexpected validator log filename")
                target = output_root / "artifacts/platform-results-logs" / log.name
                target.parent.mkdir(parents=True, exist_ok=True)
                if target.exists():
                    raise ValueError("Duplicate validator log")
                shutil.copy2(log, target)
        cache = artifact / "build-core/CMakeCache.txt"
        if cache.exists():
            if cache.is_symlink() or not cache.resolve().is_relative_to(artifact.resolve()):
                raise ValueError("Build cache must remain inside its artifact directory")
            target = output_root / "build-core/shards" / str(index) / "CMakeCache.txt"
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(cache, target)
            if index == 0:
                shutil.copy2(cache, output_root / "build-core/CMakeCache.txt")
    ordered = [results[name] for name in names if name in results]
    missing_shards = sorted(set(range(count)) - inputs.keys())
    missing_names = [name for name in names if name not in results]
    report = {
        "completed": not missing_shards and not missing_names
            and all(document["completed"] for _, document in inputs.values()),
        "planned": len(names), "passed": sum(row["status"] == "passed" for row in ordered),
        "failed": sum(row["status"] == "failed" for row in ordered),
        "skipped": sum(row["status"] == "skipped" for row in ordered), "results": ordered,
        "shards": {"count": count, "source_head": source_head, "platform": platform_name,
            "architecture": architecture, "independent_builds": True,
            "missing_shards": missing_shards, "missing_names": missing_names, "origins": origins},
    }
    path = output_root / "artifacts/platform-results.json"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return report


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-root", type=Path, required=True)
    parser.add_argument("--output-root", type=Path, required=True)
    parser.add_argument("--count", type=int, required=True)
    parser.add_argument("--source-head", required=True)
    parser.add_argument("--platform", required=True)
    parser.add_argument("--architecture", required=True)
    args = parser.parse_args()
    names = sorted(path.name for path in (REPO / "scripts").glob("validate_*.py"))
    try:
        report = merge_shards(args.input_root, args.output_root, count=args.count,
            source_head=args.source_head, names=names, platform_name=args.platform,
            architecture=args.architecture)
    except (OSError, ValueError, KeyError, TypeError) as error:
        print(f"Validator shard aggregation failed: {type(error).__name__}: {error}")
        return 1
    print(f"Merged {len(report['results'])}/{report['planned']} validator results; "
          f"complete={report['completed']} failed={report['failed']} skipped={report['skipped']}")
    return 0 if report["completed"] and report["failed"] == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
