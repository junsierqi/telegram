"""Exercise real native own archive through Core and owned durable TCP services.

Only past publication time, staged save failure, reply loss, capability failure
and bounded reply holds are named fixtures. Original native exits and raw images
are retained; raw image generation does not imply personal visual acceptance.
"""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_story_archive import archive_rows, seed_archive
from scripts.validate_story_management import acknowledge, domain_state, publish
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType as T, ServiceError
from server.server.services.story_management_receipts import FEATURE_KEY

CASES = ("post", "archive", "delete", "pin", "rollback", "drop", "capability-failure",
         "pagination", "media", "first-frame-handoff", "close", "covered", "switch", "empty")


def run_case(args: argparse.Namespace, evidence: Path, kind: str, theme: str, mode: str) -> dict:
    evidence.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="native-story-archive-") as temporary:
        workspace = Path(temporary)
        storage = {"state_file" if kind == "json" else "db_file": str(workspace / ("state." + kind))}
        media = workspace / "media"
        app = ServerApplication(**storage, attachment_dir=str(media))
        original_dispatch, original_save = app.dispatch, app.state.save_runtime_state
        requests, reads, faults, dropped, held, capability_failures = [], [], [], [], [], []
        media_reads = []
        stopped = threading.Event()
        current = [None]
        mutation_thread = [None]

        def dispatch(message: dict, **kwargs) -> dict:
            payload = message.get("payload", {})
            is_batch = message.get("type") == T.STORY_MANAGE_BATCH_REQUEST.value
            if is_batch:
                assert message["actor_user_id"] == "u_alice"
                mutation_thread[0] = threading.get_ident()
                current[0] = deepcopy(payload)
                requests.append(deepcopy(payload))
                assert mode == "pin" or (evidence / "management-cancelled").is_file()
            if (mode == "capability-failure" and not capability_failures
                    and (evidence / "archive-entry-ready").is_file()
                    and message.get("type") == T.STORY_LIST_REQUEST.value
                    and payload.get("section") == "profile"):
                capability_failures.append(True)
                return app._error_response(correlation_id=message["correlation_id"],
                    session_id=message["session_id"], actor_user_id=message["actor_user_id"],
                    message=ServiceError(ErrorCode.UNKNOWN, "Owned capability read failure"))
            before = domain_state(app) if is_batch else None
            response = original_dispatch(message, **kwargs)
            if message.get("type") == T.STORY_LIST_REQUEST.value:
                result = response.get("payload", {})
                reads.append(dict(actor=message.get("actor_user_id"), section=payload.get("section"),
                    before=payload.get("before"), ids=[row["story_id"] for row in result.get("stories", [])]))
            if message.get("type") in {"story_media_request", "story_photo_request"}:
                result = response.get("payload", {})
                contents = base64.b64decode(result.get("content_b64", ""), validate=True)
                media_reads.append(dict(type=message["type"], actor=message.get("actor_user_id"),
                    story_id=payload.get("story_id"), mark_viewed=payload.get("mark_viewed"),
                    response_type=response.get("type"), code=result.get("code"), mime_type=result.get("mime_type"),
                    bytes=len(contents), sha256=hashlib.sha256(contents).hexdigest()))
            if is_batch and response.get("type") == "error":
                assert domain_state(app) == before, "Failed native write changed authoritative state"
            if (is_batch and response.get("type") == T.STORY_MANAGE_BATCH_RESPONSE.value
                    and mode in {"close", "covered", "switch"} and not held):
                held.append(True)
                (evidence / "management-held").write_text("ready", encoding="utf-8")
                deadline = time.monotonic() + 3
                while not (evidence / "management-release").is_file():
                    if stopped.wait(.005) or time.monotonic() > deadline:
                        raise TimeoutError("Owned archive reply hold exceeded RPC budget")
                (evidence / "management-released").write_text("ready", encoding="utf-8")
            return response

        def save() -> None:
            payload = current[0]
            if (mode == "rollback" and not faults and payload and threading.get_ident() == mutation_thread[0]
                    and all(value not in app.state.stories for value in payload["story_ids"])):
                assert payload["request_id"] in app.state.account_features["u_alice"][FEATURE_KEY]
                faults.append(True)
                raise OSError("Owned archive staged save failure")
            original_save()

        def configure(server) -> None:
            nonlocal dropped
            if mode == "drop":
                dropped = drop_first_reply(server,
                    lambda value: value.get("type") == T.STORY_MANAGE_BATCH_RESPONSE.value, "request_id")

        with local_server(app, configure) as endpoint:
            with Peer(endpoint) as alice, Peer(endpoint) as bob:
                alice.login("alice")
                bob.login("bob")
                own = seed_archive(app, alice, 52 if mode == "pagination" else 3,
                                   video=mode in {"media", "first-frame-handoff"})
                foreign = [publish(bob, audience="only_me") for _ in range(2)]
            boundaries = deepcopy((app.state.story_source_orders, app.state.story_read_boundaries))
            (evidence / "profile-stories-input.json").write_text(json.dumps({"case": "archive-" + mode}), encoding="utf-8")
            settings = evidence / "Telegram-like"
            settings.mkdir()
            (settings / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n", encoding="utf-8")
            environment = {key: value for key, value in os.environ.items()
                           if not key.upper().startswith(("QT_", "QML_", "TELEGRAM_"))}
            environment.update(XDG_CONFIG_HOME=str(evidence), QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1",
                QT_PLUGIN_PATH=str(args.qt_bin.parent / "plugins"),
                QT_QPA_PLATFORM_PLUGIN_PATH=str(args.qt_bin.parent / "plugins/platforms"))
            environment["PATH"] = str(args.qt_bin) + os.pathsep + environment.get("PATH", "")
            command = [str(args.binary.resolve()), "--ui-profile-stories-smoke", "--host", endpoint[0],
                       "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw",
                       "--device", "story-archive-native", "--cache-file", "", "--smoke-save-dir", str(evidence)]
            started = time.monotonic()
            try:
                with patch.object(app, "dispatch", side_effect=dispatch), patch.object(app.state, "save_runtime_state", side_effect=save):
                    result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                        text=True, encoding="utf-8", errors="replace", timeout=60)
                output = result.stdout + result.stderr
                status = dict(exit=result.returncode, timed_out=False, timeout_seconds=60,
                              elapsed_seconds=time.monotonic() - started)
            except subprocess.TimeoutExpired as error:
                output = "".join(value.decode("utf-8", errors="replace") if isinstance(value, bytes)
                                 else value or "" for value in (error.stdout, error.stderr))
                status = dict(exit=None, timed_out=True, timeout_seconds=60,
                              elapsed_seconds=time.monotonic() - started)
                raise
            finally:
                stopped.set()
                if "output" in locals():
                    (evidence / "original-native.log").write_text(output, encoding="utf-8")
                    (evidence / "original-native-status.json").write_text(json.dumps(status, indent=2) + "\n", encoding="utf-8")
                (evidence / "service-observations.json").write_text(json.dumps(dict(
                    requests=requests, reads=reads, media_reads=media_reads, staged_save_failures=faults, dropped=dropped,
                    held=held, capability_failures=capability_failures), indent=2) + "\n", encoding="utf-8")
            print(output, end="", flush=True)
            assert result.returncode == 0, (mode, result.returncode)
            assert "[ok] actual native Story archive " + mode in output
            qt = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", output)
            assert qt and qt.groups() == (args.expected_qt_version, args.expected_qt_version)
            assert (app.state.story_source_orders, app.state.story_read_boundaries) == boundaries
        restored = ServerApplication(**storage, attachment_dir=str(media))
        selected = set(own if mode == "empty" else own[-2:] if mode not in {"archive", "pin"} else own[1:2])
        read_only = mode in {"pagination", "media", "first-frame-handoff", "capability-failure"}
        delete = mode not in {"post", "archive", "pin"} and not read_only
        expected = [value for value in reversed(own) if not delete or value not in selected]
        assert set(restored.state.stories) == set(foreign) | set(expected)
        with local_server(restored) as endpoint, Peer(endpoint) as alice:
            alice.login("alice")
            assert [row["story_id"] for row in archive_rows(alice)] == expected
            for payload in requests:
                before = domain_state(restored)
                acknowledge(alice, payload)
                assert domain_state(restored) == before
        if not read_only:
            assert all(set(payload["story_ids"]) == selected for payload in requests)
            assert len(requests) == (2 if mode in {"rollback", "drop", "pin"} else 1)
            assert requests[0]["operation"] == ("add_to_profile" if mode == "post" else
                "remove_from_profile" if mode == "archive" else "pin_to_top" if mode == "pin" else "delete")
            if mode in {"rollback", "drop"}:
                assert requests[0] == requests[1]
            if mode in {"post", "archive"}:
                assert all(restored.state.stories[value].on_profile == (mode == "post") for value in selected)
        else:
            assert not requests
        assert len(faults) == int(mode == "rollback") and len(dropped) == int(mode == "drop")
        assert len(held) == int(mode in {"close", "covered", "switch"})
        assert len(capability_failures) == int(mode == "capability-failure")
        if mode == "pagination":
            assert any(row["before"] for row in reads if row["section"] == "archive")
        if mode in {"media", "first-frame-handoff"}:
            video_reads = [row for row in media_reads if row["type"] == "story_media_request"]
            expected_video = hashlib.sha256((ROOT / "scripts/fixtures/story-blue.mp4").read_bytes()).hexdigest()
            assert video_reads and all(row["actor"] == "u_alice" and row["story_id"] == own[-1]
                and row["response_type"] == "story_media_response" and row["mime_type"] == "video/mp4"
                and row["sha256"] == expected_video and not row["mark_viewed"] for row in video_reads)
            if mode == "media":
                assert (evidence / "archive-media-activation.json").is_file()
            else:
                handoff = json.loads((evidence / "archive-first-frame-handoff.json").read_text())
                assert handoff["completed"] and handoff["frame_saved"] and not handoff["error"]
                assert handoff["first_start_ms"] == 0 and handoff["presented_ms"] >= handoff["duration_ms"] / 2
                assert handoff["observation_limit_ms"] == 8000
                assert handoff["blocked_until_ms"] - handoff["blocked_from_ms"] >= 1500
        frames = [dict(name=path.name, bytes=path.stat().st_size,
                       sha256=hashlib.sha256(path.read_bytes()).hexdigest()) for path in sorted(evidence.glob("*.png"))]
        required = {"archive-before.png", "archive-parent-before.png", "archive-parent-after.png"}
        if mode not in {"pagination", "media", "first-frame-handoff"}:
            required.add("archive-menu-1.png")
        assert required.issubset({row["name"] for row in frames})
        proof = dict(passed=True, case=mode, storage=kind, theme=theme, status=status, frames=frames,
            images_personally_viewed=False, durable_reload=True,
            service_observations_sha256=hashlib.sha256((evidence / "service-observations.json").read_bytes()).hexdigest(),
            boundary="Requested real native archive/Core/authenticated service/durable path with named fixtures only; full viewer, visual/system/install/platform/stage acceptance remain separate.")
        (evidence / "verification.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
        return proof


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--case", choices=CASES, action="append")
    parser.add_argument("--storage", choices=("json", "sqlite"), action="append")
    parser.add_argument("--theme", choices=("light", "dark"), action="append")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    args.qt_bin = args.qt_bin.resolve()
    if not args.binary.is_file() or not (args.qt_bin.parent / "plugins/platforms").is_dir():
        parser.error("Actual App binary and selected Qt runtime/plugins are required")
    root = args.evidence_dir.resolve()
    root.mkdir(parents=True, exist_ok=True)
    rows = []
    for kind in args.storage or ("json", "sqlite"):
        for theme in args.theme or ("light", "dark"):
            for mode in args.case or CASES:
                proof = run_case(args, root / (kind + "-" + theme + "-" + mode), kind, theme, mode)
                rows.append(dict(case=mode, storage=kind, theme=theme, exit=proof["status"]["exit"]))
    (root / "verification.json").write_text(json.dumps(dict(passed=True, cases=rows,
        boundary="Requested native archive matrix only; raw images require separate review."), indent=2) + "\n", encoding="utf-8")
    print(f"[ok] {len(rows)} actual native Story archive workflows", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
