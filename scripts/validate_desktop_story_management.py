"""Run actual native profile Story management against owned real durable services.

Only staged-save failure, reply loss and a bounded committed-reply hold are
controlled fixtures. Selection, confirmations, Core, authorization and writes
remain the actual product path. No existing user process or data is replaced.
"""
from __future__ import annotations

import argparse
import base64
from contextlib import nullcontext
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
from scripts.validate_story_management import acknowledge, domain_state, publish, request
from scripts.validate_stories import png
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T
from server.server.services.story_management_receipts import FEATURE_KEY


CASES = ("delete", "archive", "rollback", "drop", "close", "covered", "switch", "pin", "pin-rollback", "pin-drop")


def run_pin_case(args: argparse.Namespace, evidence: Path, storage_kind: str, theme: str, mode: str) -> dict:
    evidence.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="native-story-pins-") as temporary:
        workspace = Path(temporary)
        storage = {"state_file" if storage_kind == "json" else "db_file": str(workspace / ("state." + storage_kind))}
        media = workspace / "media"
        app = ServerApplication(**storage, attachment_dir=str(media))
        original_dispatch = app.dispatch
        original_save = app.state.save_runtime_state
        mutations = []
        faults = []
        dropped = []

        def observed_dispatch(message: dict, **kwargs) -> dict:
            if message.get("type") == T.STORY_MANAGE_BATCH_REQUEST.value:
                mutations.append(deepcopy(message["payload"]))
                assert message["actor_user_id"] == "u_alice"
            return original_dispatch(message, **kwargs)

        def failed_save() -> None:
            if mode == "pin-rollback" and not faults and app.state.account_features.get("u_alice", {}).get("story_profile_pins"):
                faults.append("staged-pin-save")
                raise OSError("Owned native pin save failure")
            original_save()

        def configure(server) -> None:
            nonlocal dropped
            if mode == "pin-drop":
                dropped = drop_first_reply(server,
                    lambda value: value.get("type") == T.STORY_MANAGE_BATCH_RESPONSE.value, "request_id")

        with local_server(app, configure) as endpoint, Peer(endpoint) as alice:
            alice.login("alice")
            own = [publish(alice) for _ in range(3)]
            original = request(alice, T.STORY_LIST_REQUEST,
                               {"owner_user_id": "u_alice", "section": "profile"}, "story_list_response")
            selected = {row["story_id"] for row in original["stories"][1:3]}
            initial = deepcopy((app.state.story_source_orders, app.state.story_read_boundaries))
            (evidence / "profile-stories-input.json").write_text(json.dumps({"case": "manage-" + mode}), encoding="utf-8")
            settings = evidence / "Telegram-like"
            settings.mkdir()
            (settings / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n", encoding="utf-8")
            environment = {key: value for key, value in os.environ.items()
                           if not key.upper().startswith(("QT_", "QML_", "TELEGRAM_"))}
            environment.update(XDG_CONFIG_HOME=str(evidence), QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1",
                QT_PLUGIN_PATH=str(args.qt_bin.parent / "plugins"),
                QT_QPA_PLATFORM_PLUGIN_PATH=str(args.qt_bin.parent / "plugins/platforms"))
            environment["PATH"] = str(args.qt_bin.resolve()) + os.pathsep + environment.get("PATH", "")
            command = [str(args.binary.resolve()), "--ui-profile-stories-smoke", "--host", endpoint[0],
                       "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw",
                       "--device", "story-pins-native", "--cache-file", "", "--smoke-save-dir", str(evidence)]
            started = time.monotonic()
            try:
                with patch.object(app, "dispatch", side_effect=observed_dispatch), \
                        patch.object(app.state, "save_runtime_state", side_effect=failed_save):
                    result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                                            text=True, encoding="utf-8", errors="replace", timeout=60)
            except subprocess.TimeoutExpired as error:
                output = "".join(value.decode("utf-8", errors="replace") if isinstance(value, bytes)
                                 else value or "" for value in (error.stdout, error.stderr))
                (evidence / "original-native.log").write_text(output, encoding="utf-8")
                (evidence / "original-native-status.json").write_text(json.dumps(dict(
                    exit=None, timed_out=True, timeout_seconds=60, elapsed_seconds=time.monotonic() - started)) + "\n")
                raise
            output = result.stdout + result.stderr
            (evidence / "original-native.log").write_text(output, encoding="utf-8")
            status = dict(exit=result.returncode, timed_out=False, timeout_seconds=60,
                          elapsed_seconds=time.monotonic() - started)
            (evidence / "original-native-status.json").write_text(json.dumps(status, indent=2) + "\n")
            print(output, end="", flush=True)
            assert result.returncode == 0, (mode, result.returncode)
            assert "[ok] actual native Story management " + mode in output
            qt = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", output)
            assert qt and qt.groups() == (args.expected_qt_version, args.expected_qt_version)
            assert len(mutations) == (3 if mode != "pin" else 2)
            assert all(set(value["story_ids"]) == selected for value in mutations)
            assert mutations[0]["operation"] == "pin_to_top" and mutations[-1]["operation"] == "unpin_from_top"
            if mode != "pin":
                assert mutations[0] == mutations[1] and (evidence / "pin-error.png").is_file()
            assert len(faults) == int(mode == "pin-rollback") and len(dropped) == int(mode == "pin-drop")
            assert app.state.account_features["u_alice"]["story_profile_pins"] == []
            assert (app.state.story_source_orders, app.state.story_read_boundaries) == initial
        restored = ServerApplication(**storage, attachment_dir=str(media))
        assert restored.state.account_features["u_alice"]["story_profile_pins"] == []
        assert set(restored.state.stories) == set(own)
        frames = [{"name": path.name, "bytes": path.stat().st_size,
                   "sha256": hashlib.sha256(path.read_bytes()).hexdigest()} for path in sorted(evidence.glob("*.png"))]
        assert {"pin-selected.png", "pin-pinned.png", "pin-after.png"}.issubset(row["name"] for row in frames)
        proof = dict(passed=True, storage=storage_kind, theme=theme, case=mode, status=status,
                     native_requests=mutations, frames=frames, durable_reload=True, images_personally_viewed=False,
                     boundary="Actual native/Core/authenticated durable pin/unpin path; named save/drop fixtures. Other management/context and full stage checks remain separate.")
        (evidence / "verification.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
        return proof


def run_case(args: argparse.Namespace, evidence: Path, storage_kind: str, theme: str, mode: str) -> dict:
    if mode.startswith("pin"):
        return run_pin_case(args, evidence, storage_kind, theme, mode)
    evidence.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="native-story-management-") as temporary:
        workspace = Path(temporary)
        storage = {"state_file" if storage_kind == "json" else "db_file": str(workspace / ("state." + storage_kind))}
        media = workspace / "media"
        app = ServerApplication(**storage, attachment_dir=str(media))
        original_dispatch = app.dispatch
        original_save = app.state.save_runtime_state
        profile_order = []
        profile_reads = []
        requests = []
        responses = []
        save_failures = []
        dropped = []
        held = []
        fixture_errors = []
        current_payload = None
        mutation_thread = None
        stopped = threading.Event()

        def observed_dispatch(message: dict, **kwargs) -> dict:
            nonlocal current_payload, mutation_thread
            is_batch = message.get("type") == T.STORY_MANAGE_BATCH_REQUEST.value
            if is_batch:
                mutation_thread = threading.get_ident()
                current_payload = deepcopy(message.get("payload", {}))
                requests.append({"actor": message.get("actor_user_id"), "payload": current_payload})
                if not (evidence / "management-cancelled").is_file():
                    fixture_errors.append("Mutation arrived before the native cancellation checkpoint")
                if profile_order and set(current_payload.get("story_ids", [])) != set(profile_order[:2]):
                    fixture_errors.append("Native management selected different IDs from its actual first two displayed rows")
                before = domain_state(app)
            response = original_dispatch(message, **kwargs)
            payload = message.get("payload", {})
            if message.get("type") == T.STORY_LIST_REQUEST.value:
                result_payload = response.get("payload", {})
                rows = result_payload.get("stories", [])
                profile_reads.append({
                    "actor": message.get("actor_user_id"), "owner": payload.get("owner_user_id"),
                    "section": payload.get("section"), "before": payload.get("before"),
                    "response_type": response.get("type"), "code": result_payload.get("code"),
                    "next_before": result_payload.get("next_before"),
                    "pin_limit": result_payload.get("pin_limit"), "pinned_count": result_payload.get("pinned_count"),
                    "stories": [{key: row.get(key) for key in
                                 ("story_id", "owner_user_id", "on_profile", "pinned_to_top")}
                                for row in rows if isinstance(row, dict)] if isinstance(rows, list) else [],
                })
            if (not profile_order and message.get("type") == T.STORY_LIST_REQUEST.value
                    and payload.get("owner_user_id") == "u_alice" and payload.get("section") == "profile"
                    and response.get("type") == "story_list_response"):
                profile_order.extend(row["story_id"] for row in response["payload"]["stories"])
            if not is_batch:
                return response
            responses.append({"type": response.get("type"), "code": response.get("payload", {}).get("code")})
            if response.get("type") == "error":
                if domain_state(app) != before:
                    fixture_errors.append("Failed native request changed durable Story/album/receipt/read state")
                return response
            if mode in {"close", "covered", "switch"} and not held:
                held.append(True)
                (evidence / "management-held").write_text("ready", encoding="utf-8")
                deadline = time.monotonic() + 3
                while not (evidence / "management-release").exists():
                    if stopped.wait(.005) or time.monotonic() > deadline:
                        raise TimeoutError("Owned committed Story reply was not released within its RPC budget")
                (evidence / "management-released").write_text("ready", encoding="utf-8")
            return response

        def failed_save() -> None:
            if (threading.get_ident() == mutation_thread and current_payload and not save_failures
                    and all(identifier not in app.state.stories for identifier in current_payload["story_ids"])):
                staged = app.state.account_features["u_alice"]
                assert current_payload["request_id"] in staged[FEATURE_KEY]
                assert staged["story_albums"]["revision"] == 2
                save_failures.append(True)
                raise OSError("Owned native Story staged-save failure")
            original_save()

        def configure(server) -> None:
            nonlocal dropped
            if mode == "drop":
                dropped = drop_first_reply(server,
                    lambda envelope: envelope.get("type") == T.STORY_MANAGE_BATCH_RESPONSE.value, "request_id")

        try:
            with local_server(app, configure) as endpoint:
                with Peer(endpoint) as alice, Peer(endpoint) as bob:
                    alice.login("alice")
                    bob.login("bob")
                    own = [publish(alice, audience="only_me") for _ in range(3)]
                    bob_ids = [publish(bob, audience="only_me") for _ in range(2)]
                    albums = request(alice, T.STORY_ALBUM_MUTATE_REQUEST, {
                        "operation": "create", "revision": 0, "title": "Actual native references", "story_ids": own,
                    }, "story_albums_response")
                    assert albums["revision"] == 1
                boundary = deepcopy(app.state.story_read_boundaries)
                orders = deepcopy(app.state.story_source_orders)
                (evidence / "profile-stories-input.json").write_text(
                    json.dumps({"case": "manage-" + mode}), encoding="utf-8")
                settings = evidence / "Telegram-like"
                settings.mkdir()
                (settings / "app_desktop_workflow_test.ini").write_text(
                    "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n", encoding="utf-8")
                environment = {key: value for key, value in os.environ.items()
                               if not key.upper().startswith(("QT_", "QML_", "TELEGRAM_"))}
                environment["XDG_CONFIG_HOME"] = str(evidence)
                environment["PATH"] = str(args.qt_bin.resolve()) + os.pathsep + environment.get("PATH", "")
                environment["QT_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins")
                environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins/platforms")
                environment["QT_QPA_PLATFORM"] = args.platform
                environment["QT_SCALE_FACTOR"] = "1"
                command = [str(args.binary.resolve()), "--ui-profile-stories-smoke", "--host", endpoint[0],
                           "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw",
                           "--device", "story-management-native", "--cache-file", "", "--smoke-save-dir", str(evidence)]
                started = time.monotonic()
                try:
                    with patch.object(app, "dispatch", side_effect=observed_dispatch), \
                            (patch.object(app.state, "save_runtime_state", side_effect=failed_save)
                             if mode == "rollback" else nullcontext()):
                        result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                                                text=True, encoding="utf-8", errors="replace", timeout=60)
                except subprocess.TimeoutExpired as error:
                    text = "".join(value.decode("utf-8", errors="replace") if isinstance(value, bytes)
                                   else value or "" for value in (error.stdout, error.stderr))
                    (evidence / "original-native.log").write_text(text, encoding="utf-8")
                    (evidence / "original-native-status.json").write_text(json.dumps({
                        "exit": None, "timed_out": True, "timeout_seconds": 60,
                        "elapsed_seconds": time.monotonic() - started,
                    }, indent=2) + "\n", encoding="utf-8")
                    raise
                text = result.stdout + result.stderr
                (evidence / "original-native.log").write_text(text, encoding="utf-8")
                status = {"exit": result.returncode, "timed_out": False, "timeout_seconds": 60,
                          "windows_exit_hex": f"0x{result.returncode & 0xffffffff:08X}" if sys.platform == "win32" else None,
                          "elapsed_seconds": time.monotonic() - started}
                (evidence / "original-native-status.json").write_text(json.dumps(status, indent=2) + "\n", encoding="utf-8")
                print(text, end="", flush=True)
                assert result.returncode == 0, (mode, result.returncode)
                assert "[ok] actual native Story management " + mode in text
                qt = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", text)
                assert qt and qt.groups() == (args.expected_qt_version, args.expected_qt_version)
                assert not fixture_errors, fixture_errors
                assert len(profile_order) == 3 and set(profile_order) == set(own)
                assert len(requests) == (2 if mode in {"rollback", "drop"} else 1)
                assert all(row["actor"] == "u_alice" for row in requests)
                mutation = requests[0]["payload"]
                selected = set(mutation["story_ids"])
                assert selected == set(profile_order[:2])
                assert mutation["operation"] == ("remove_from_profile" if mode == "archive" else "delete")
                if mode in {"rollback", "drop"}:
                    assert requests[0] == requests[1], "Native retry did not preserve its exact account/selection/intent"
                    assert (evidence / "management-error.png").is_file()
                if mode == "rollback":
                    assert save_failures == [True] and responses[0]["code"] == "unknown"
                if mode == "drop":
                    assert dropped == [mutation["request_id"]]
                assert len(held) == int(mode in {"close", "covered", "switch"})
                assert app.state.story_read_boundaries == boundary and app.state.story_source_orders == orders
        finally:
            stopped.set()
            diagnostics = {
                "case": mode, "storage": storage_kind, "theme": theme,
                "requests": requests, "responses": responses, "profile_reads": profile_reads,
                "initial_profile_order": profile_order, "save_failures": save_failures,
                "dropped": dropped, "held": held, "fixture_errors": fixture_errors,
                "stories": [{"story_id": story.story_id, "owner": story.owner_user_id,
                             "on_profile": story.on_profile} for story in app.state.stories.copy().values()],
                "features": {owner: {key: value for key, value in features.items()
                                     if key in {FEATURE_KEY, "story_albums", "story_profile_pins"}}
                             for owner, features in app.state.account_features.copy().items()},
                "boundary": "Owned fixture state after the original native process; no credentials/media."
            }
            try:
                (evidence / "service-observations.json").write_text(
                    json.dumps(diagnostics, indent=2) + "\n", encoding="utf-8")
            except OSError as error:
                print("[unverified] Could not retain owned native service observations: " + str(error), file=sys.stderr)
        assert (evidence / "service-observations.json").is_file()
        restored = ServerApplication(**storage, attachment_dir=str(media))
        assert restored.state.story_read_boundaries == boundary and restored.state.story_source_orders == orders
        remaining = set(own) - selected
        if mode == "archive":
            assert set(restored.state.stories) == set(own + bob_ids)
            assert all(not restored.state.stories[value].on_profile for value in selected)
            assert all(restored.state.stories[value].on_profile for value in remaining)
        else:
            assert set(restored.state.stories) == remaining | set(bob_ids)
        assert all(restored.state.stories[value].owner_user_id == "u_bob" for value in bob_ids)
        features = restored.state.account_features["u_alice"]
        assert mutation["request_id"] in features[FEATURE_KEY]
        collection = features["story_albums"]
        assert collection["revision"] == (1 if mode == "archive" else 2)
        album_ids = next(iter(collection["albums"].values()))["story_ids"]
        assert album_ids == (own if mode == "archive" else [value for value in own if value not in selected])
        with local_server(restored) as endpoint, Peer(endpoint) as alice:
            alice.login("alice")
            before = domain_state(restored)
            acknowledge(alice, mutation)
            assert domain_state(restored) == before, "Native committed receipt replayed another mutation after reload"
            for identifier in selected:
                media_response = alice.request(T.STORY_PHOTO_REQUEST, {"story_id": identifier, "mark_viewed": False})
                assert media_response["type"] == ("story_photo_response" if mode == "archive" else "error")
                if mode == "archive":
                    assert base64.b64decode(media_response["payload"]["content_b64"], validate=True) == png()
                else:
                    assert media_response["payload"]["code"] == "unknown_message"
        frames = []
        for path in sorted(evidence.glob("*.png")):
            frames.append({"name": path.name, "bytes": path.stat().st_size,
                           "sha256": hashlib.sha256(path.read_bytes()).hexdigest()})
        required = {"management-before.png", "management-selected.png", "management-menu-1.png",
                    "management-menu-2.png", "management-confirmation.png"}
        required.add("management-after-close.png" if mode == "close" else
                     "management-after-switch.png" if mode == "switch" else "management-after.png")
        assert required.issubset({row["name"] for row in frames})
        if mode == "switch":
            assert (evidence / "management-account-switch.json").is_file()
        proof = {"passed": True, "storage": storage_kind, "theme": theme, "case": mode, "status": status,
                 "native_requests": requests, "native_responses": responses, "profile_row_ids": profile_order,
                 "selected_ids": sorted(selected), "durable_receipt_reloaded": True, "frames": frames,
                 "service_observations_sha256": hashlib.sha256(
                     (evidence / "service-observations.json").read_bytes()).hexdigest(),
                 "images_personally_viewed": False,
                 "boundary": "Actual native UI/Core/authenticated Python/durable state. Named failure/drop/held response controls and owned seeded accounts are fixtures. Raw frames require separate review; no full Story/pin/UI/system/install/stage acceptance."}
        (evidence / "verification.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
        return proof


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--case", choices=CASES, action="append")
    parser.add_argument("--storage", choices=("json", "sqlite"), action="append")
    parser.add_argument("--theme", choices=("light", "dark"), action="append")
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    args.qt_bin = args.qt_bin.resolve()
    if not args.binary.is_file() or not args.qt_bin.is_dir() or not (args.qt_bin.parent / "plugins/platforms").is_dir():
        parser.error("Actual App binary and selected Qt runtime/platform plugin directories are required")
    if sys.platform == "win32" and not (args.qt_bin / "Qt6Core.dll").is_file():
        parser.error("Selected Windows Qt runtime does not contain Qt6Core.dll")
    root = args.evidence_dir.resolve()
    root.mkdir(parents=True, exist_ok=True)
    rows = []
    for storage in args.storage or ("json", "sqlite"):
        for theme in args.theme or ("light", "dark"):
            for mode in args.case or CASES:
                proof = run_case(args, root / (storage + "-" + theme + "-" + mode), storage, theme, mode)
                rows.append({"case": mode, "storage": storage, "theme": theme, "passed": proof["passed"],
                             "exit": proof["status"]["exit"]})
    (root / "verification.json").write_text(json.dumps({"passed": True, "platform": sys.platform, "cases": rows,
        "boundary": "Requested actual native management matrix only; raw image review and all other functional/visual/platform/stage requirements remain separate."}, indent=2) + "\n", encoding="utf-8")
    print(f"[ok] {len(rows)} actual native Story management workflows", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
