"""Check an expected validator timeout using an owned, bounded process tree."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts import _sweep_validators as sweep

TIMEOUT_SECONDS = 5


def write_programs(evidence: Path) -> Path:
    child = evidence / "owned_child.py"
    child.write_text("""from pathlib import Path
import json
import os
import sys
import time

folder = Path(sys.argv[1])
deadline = time.monotonic() + 15
(folder / "child-ready.json").write_text(json.dumps({"pid": os.getpid()}), encoding="utf-8")
print("owned child ready", flush=True)
while time.monotonic() < deadline and not (folder / "stop").exists():
    if (folder / "probe").exists() and not (folder / "probe-ready").exists():
        (folder / "child-answer.json").write_text(json.dumps({"pid": os.getpid()}), encoding="utf-8")
        (folder / "probe-ready").write_text("response closed", encoding="utf-8")
    time.sleep(.05)
(folder / "child-exited").write_text("natural or owned stop", encoding="utf-8")
""", encoding="utf-8", newline="\n")
    parent = evidence / "owned_parent.py"
    parent.write_text("""from pathlib import Path
import json
import os
import subprocess
import sys

folder = Path(sys.argv[1])
child = subprocess.Popen([sys.executable, "-u", str(folder / "owned_child.py"), str(folder)])
(folder / "owned-pids.json").write_text(
    json.dumps({"parent": os.getpid(), "child": child.pid}), encoding="utf-8")
print("owned parent waiting", flush=True)
print("owned parent stderr", file=sys.stderr, flush=True)
child.wait()
""", encoding="utf-8", newline="\n")
    return parent


def verify(evidence: Path) -> None:
    parent = write_programs(evidence)
    source = Path(sweep.__file__)
    digest = hashlib.sha256(source.read_bytes()).hexdigest()
    name = "owned-sweep-timeout-fixture.py"
    assert name not in sweep.COMMAND_TIMEOUTS
    observation = {"passed": False, "validation_type": "fixture-only",
                   "timeout_seconds": TIMEOUT_SECONDS, "source_sha256": digest}
    try:
        started = time.monotonic()
        with patch.dict(sweep.COMMAND_TIMEOUTS, {name: TIMEOUT_SECONDS}):
            status = sweep.run_plans([
                sweep.ValidationPlan(name, (sys.executable, "-u", str(parent), str(evidence))),
            ], {**os.environ, "PYTHONIOENCODING": "utf-8"}, evidence / "original-timeout.json")
        report = json.loads((evidence / "original-timeout.json").read_text(encoding="utf-8"))
        row, = report["results"]
        identity = json.loads((evidence / "owned-pids.json").read_text(encoding="utf-8"))
        ready = json.loads((evidence / "child-ready.json").read_text(encoding="utf-8"))
        assert identity["parent"] != identity["child"] == ready["pid"]
        natural_exit = (evidence / "child-exited").exists()
        (evidence / "probe").write_text("probe after the timeout returned", encoding="utf-8")
        deadline = time.monotonic() + 2
        while not natural_exit and not (evidence / "probe-ready").exists() and time.monotonic() < deadline:
            time.sleep(.02)
        child_answered = (evidence / "probe-ready").exists()
        observation.update(seconds=time.monotonic() - started, owned_pids=identity,
                           child_reached_natural_exit=natural_exit,
                           child_answered_after_timeout=child_answered,
                           original_status=status, original_report=report)
        assert status == 1 and report["completed"]
        assert (report["passed"], report["failed"], report["skipped"]) == (0, 1, 0)
        assert row["status"] == "failed"
        assert f"timed out after {TIMEOUT_SECONDS} seconds" in row["error"]
        output = Path(row["stdout"]).read_text(encoding="utf-8")
        errors = Path(row["stderr"]).read_text(encoding="utf-8")
        assert "owned parent waiting" in output and "owned child ready" in output
        assert "owned parent stderr" in errors
        assert not natural_exit and not child_answered, "Timed out validator left its owned descendant running"
        assert hashlib.sha256(source.read_bytes()).hexdigest() == digest
        assert name not in sweep.COMMAND_TIMEOUTS
        observation.update(passed=True, original_timeout_remains_failure=True,
                           partial_output_preserved=True, source_unchanged=True,
                           boundary="Owned active validator/descendant fixture only; not a GUI failure cause, "
                                    "detached daemon manager or whole-platform acceptance.")
        (evidence / "proof.json").write_text(json.dumps(observation, indent=2) + "\n", encoding="utf-8")
    except BaseException as error:
        observation["error_type"] = type(error).__name__
        (evidence / "failed-proof.json").write_text(json.dumps(observation, indent=2) + "\n", encoding="utf-8")
        raise
    finally:
        (evidence / "stop").write_text("stop only this bounded fixture child", encoding="utf-8")
    print("[ok] expected timeout remains failure; owned descendant stopped and partial logs retained")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    arguments = parser.parse_args()
    if arguments.evidence_dir is None:
        with tempfile.TemporaryDirectory(prefix="sweep-process-cleanup-") as directory:
            verify(Path(directory))
    else:
        arguments.evidence_dir.mkdir(parents=True, exist_ok=False)
        verify(arguments.evidence_dir.resolve())


if __name__ == "__main__":
    main()
