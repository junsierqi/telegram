"""Verify Qt staged attachment output using real service/SDK and durable blobs."""

from __future__ import annotations

import argparse
import json
import subprocess
from pathlib import Path

from validate_attachment_download import REPO, service_process


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", required=True, type=Path)
    parser.add_argument("--evidence-dir", required=True, type=Path)
    args = parser.parse_args()
    assert args.binary.is_file()
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    root = args.evidence_dir.resolve()
    checks = []
    pids = []
    for phase in ("prepare", "resume", "legacy"):
        service = root / ("legacy-service" if phase == "legacy" else "service")
        with service_process(service, phase, phase == "legacy") as info:
            pids.append(info["pid"])
            result = subprocess.run(
                [str(args.binary.resolve()), info["address"][0], str(info["address"][1]), str(root), phase],
                cwd=REPO, capture_output=True, text=True, timeout=90, check=False,
            )
        (root / f"{phase}.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, result.stdout + result.stderr
        assert "streamed integrity metadata/SHA and selected-file preservation passed" in result.stdout
        events = json.loads((service / f"events-{phase}.json").read_text())
        identifier = (root / "attachment.id").read_text().strip()
        ranges = [event for event in events if event["type"] == "attachment_fetch_chunk_request"
                  and event["attachment_id"] == identifier]
        full = [event for event in events if event["type"] == "attachment_fetch_request"]
        assert ranges
        if phase != "legacy":
            assert not full, "Ordinary desktop streaming fell back to a whole fetch"
            negative = [event for event in events if event["type"] == "attachment_fetch_chunk_request"
                        and event["attachment_id"] != identifier]
            assert len(negative) == 3 and [event["offset"] for event in negative] == [0, 0, 65536]
            assert negative[-1]["error_code"] == "fixture_chunk_failure"
            # Keep the original two outputs/cancel/discard/replacement sequence.
            # The new integrity match and four rejections each read three chunks
            # after those first two outputs, without publishing another file.
            original_ranges = [
                0, 65536, 131072, 0, 65536, 131072, 0,
                0, 65536, 131072, 0, 65536, 131072, 0, 65536, 131072,
            ]
            integrity_ranges = [0, 65536, 131072] * 5
            assert [event["offset"] for event in ranges] == (
                original_ranges[:6] + integrity_ranges + original_ranges[6:]
            ), ranges
        else:
            assert len(full) == 6 + 5 and len(ranges) == 6 + 5
            assert all(event["error_code"] == "unsupported_message_type" for event in ranges)
        checks.append({"phase": phase, "return_code": result.returncode,
                       "range_requests": len(ranges), "full_fetches": len(full)})
    assert len(set(pids)) == 3
    (root / "result.json").write_text(json.dumps({
        "checks": checks, "service_processes": pids, "sqlite_blob_restart": True,
        "boundary": "Real Qt/Core/SDK staged output. Native preview tests cover Main task controls separately; legacy/library fallback remains full fetch.",
    }, indent=2) + "\n", encoding="utf-8")
    print("[ok] real Qt streaming output, cancellation/selected preservation and service restart")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
