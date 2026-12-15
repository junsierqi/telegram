"""Actual native bot configuration/TCP/SQLite checks with explicit owned fixtures.

The trusted registrations, Premium account and injected failures are fixtures.
No delegated bot execution or production bot discovery is asserted.
"""
from __future__ import annotations

import argparse
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
service_root = (Path(sys.argv[sys.argv.index("--service-source") + 1]).resolve()
                if "--service-source" in sys.argv else ROOT)
sys.path.insert(0, str(service_root))

from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType, make_envelope


CASES = ("normal", "nonpremium", "unsupported", "empty", "initial-retry", "retry",
         "conflict", "lost", "close", "retired", "old", "private-clean", "private-dirty",
         "covered", "recipients", "policy", "unknown-retry")


def run_case(args: argparse.Namespace) -> dict:
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    database = evidence / "service.sqlite3"
    options = {"db_file": str(database), "attachment_dir": str(evidence / "blobs")}
    app = ServerApplication(**options)
    registrations = ()
    identities = {}
    if args.case != "old":
        # Import current-only fixture/schema after the old-service branch is selected.
        from scripts.validate_business_bots import registered_fixture
        registrations, identities = registered_fixture(app)
        app = ServerApplication(**options, business_bot_registrations=registrations)
    app.state.account_features.setdefault("u_alice", {})["premium"] = args.case != "nonpremium"
    app.state.save_runtime_state()
    (evidence / "business-bots-input.json").write_text(json.dumps({
        "case": args.case, "theme": args.theme, "scale": args.scale,
        "bot_id": identities.get("studio", ""),
    }), encoding="utf-8")
    settings = evidence / "Telegram-like"
    settings.mkdir()
    (settings / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
        encoding="utf-8")
    environment = dict(os.environ)
    environment.update({"XDG_CONFIG_HOME": str(evidence),
        "PATH": str(args.qt_bin.resolve()) + os.pathsep + environment.get("PATH", ""),
        "QT_PLUGIN_PATH": str(args.qt_bin.parent / "plugins"),
        "QT_QPA_PLATFORM_PLUGIN_PATH": str(args.qt_bin.parent / "plugins/platforms"),
        "QT_QPA_PLATFORM": args.platform, "QT_SCALE_FACTOR": str(args.scale)})
    environment.pop("QT_SCREEN_SCALE_FACTORS", None)
    if args.platform == "offscreen":
        screen = evidence / "screen.json"
        screen.write_text(json.dumps({"screens": [{"name": "Owned Business Bots test",
            "width": 1920 * args.scale, "height": 1080 * args.scale,
            "logicalDpi": 96, "logicalBaseDpi": 96, "dpr": 1}]}))
        environment["QT_QPA_PLATFORM"] = "offscreen:configfile=" + Path(os.path.relpath(screen, ROOT)).as_posix()
    trace = []
    failures = []
    conflicts = []
    original_dispatch = app.dispatch
    original_save = app.state.save_runtime_state
    initial_features = deepcopy(app.state.account_features)
    initial_rows = {key: len(chat.messages) for key, chat in app.state.conversations.items()}
    update_type = "business_bots_update_request"
    get_type = "business_bots_get_request"

    def save() -> None:
        if (args.case == "retry" and not failures
                and app.state.account_features["u_alice"].get("business_bots", {}).get("revision") == 1):
            failures.append("durable-save")
            raise OSError("Owned native bot settings save failure")
        original_save()

    def dispatch(message: dict, **keywords) -> dict:
        operation = message.get("type", "")
        unconfirmed_readback = (args.case == "unknown-retry"
            and app.state.account_features["u_alice"].get("business_bots", {}).get("revision") == 1)
        if (operation == get_type and not failures
                and (args.case == "initial-retry" or unconfirmed_readback)):
            failures.append("initial-load" if args.case == "initial-retry" else "unconfirmed-readback")
            result = make_envelope(MessageType.ERROR,
                correlation_id=message["correlation_id"], session_id=message["session_id"],
                actor_user_id=message["actor_user_id"], sequence=message["sequence"])
            result["payload"] = {"code": "unknown", "message": (
                "Owned initial read failure" if args.case == "initial-retry"
                else "Owned unconfirmed readback failure")}
        else:
            if args.case == "conflict" and operation == update_type and not conflicts:
                # A second authenticated TCP peer actually commits a competing policy.
                with Peer(endpoint) as other:
                    other.login("alice")
                    body = deepcopy(message["payload"])
                    body["configuration"]["permissions"] = 5
                    conflicts.append(True)
                    competing = other.request(MessageType.BUSINESS_BOTS_UPDATE_REQUEST, body)
                    assert competing["type"] == "business_bots_response", competing
            result = original_dispatch(message, **keywords)
        if operation.startswith("business_bots_"):
            trace.append({"type": operation, "payload": deepcopy(message.get("payload", {})),
                "response_type": result.get("type"), "response": deepcopy(result.get("payload", {}))})
        if (args.case in {"close", "retired"} and operation == update_type
                and result.get("type") == "business_bots_response"):
            (evidence / "business-bots-committed").write_text("ready")
            deadline = time.monotonic() + 7
            while not (evidence / "business-bots-release").exists() and time.monotonic() < deadline:
                time.sleep(0.01)
            assert (evidence / "business-bots-release").exists(), "Owned bot response barrier timed out"
            (evidence / "business-bots-returned").write_text("ready")
        return result

    dropped = []

    def configure(server) -> None:
        if args.case in {"lost", "unknown-retry"}:
            dropped.append(drop_first_reply(server,
                lambda reply: reply.get("type") == "business_bots_response"
                    and reply.get("payload", {}).get("revision") == 1, "revision"))

    worker_errors = []

    def competing_device() -> None:
        try:
            deadline = time.monotonic() + 20
            while not (evidence / "business-bots-push-ready").exists() and time.monotonic() < deadline:
                time.sleep(0.01)
            assert (evidence / "business-bots-push-ready").exists(), "Owned private hint barrier missing"
            with Peer(endpoint) as other:
                other.login("alice")
                current = other.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {})["payload"]
                configuration = deepcopy(current["configuration"])
                configuration.update({"bot_id": identities["studio"], "permissions": 5})
                reply = other.request(MessageType.BUSINESS_BOTS_UPDATE_REQUEST,
                    {"revision": current["revision"], "configuration": configuration})
                assert reply["type"] == "business_bots_response", reply
                conflicts.append("private-hint")
        except BaseException as error:
            worker_errors.append(repr(error))

    with local_server(app, configure) as endpoint:
        worker = None
        if args.case in {"private-clean", "private-dirty", "covered"}:
            worker = threading.Thread(target=competing_device)
            worker.start()
        with (patch.object(app, "dispatch", side_effect=dispatch),
              patch.object(app.state, "save_runtime_state", side_effect=save)):
            result = subprocess.run([str(args.binary.resolve()), "--ui-business-bots-smoke",
                "--host", endpoint[0], "--port", str(endpoint[1]), "--user", "alice",
                "--password", "alice_pw", "--device", "native-business-bots",
                "--cache-file", "", "--smoke-save-dir", str(evidence)],
                cwd=ROOT, env=environment, capture_output=True, text=True,
                encoding="utf-8", errors="replace", timeout=60, check=False)
        output = result.stdout + result.stderr
        (evidence / "desktop.log").write_text(output, encoding="utf-8")
        if worker:
            worker.join(timeout=5)
            assert not worker.is_alive() and not worker_errors, worker_errors
    (evidence / "private-config-trace.json").write_text(json.dumps(trace, indent=2) + "\n", encoding="utf-8")
    assert result.returncode == 0, (result.returncode, output[-1800:])
    assert re.search(r"\[qt-version\] compile=6\.11\.3 runtime=6\.11\.3", output)
    assert initial_rows == {key: len(chat.messages) for key, chat in app.state.conversations.items()}
    updates = [entry for entry in trace if entry["type"] == update_type]
    if args.case in {"old", "nonpremium", "unsupported", "empty"}:
        assert not updates and initial_features == app.state.account_features
    else:
        assert updates and all(entry["response"].get("execution_available") is False
                              for entry in trace if entry["response_type"] == "business_bots_response")
        if args.case in {"close", "retired"}:
            assert len(updates) == 1
            assert app.business_bots.get("u_alice")["configuration"]["permissions"] == 3
        else:
            assert app.business_bots.get("u_alice")["configuration"]["bot_id"] == ""
        if args.case == "retry":
            assert failures == ["durable-save"] and updates[0]["response_type"] == "error"
        if args.case == "conflict":
            assert conflicts == [True] and any(entry["response"].get("code") == "business_bots_conflict" for entry in updates)
        if args.case in {"lost", "unknown-retry"}:
            assert dropped == [[1]] and len(updates) == 2
            if args.case == "unknown-retry":
                assert failures == ["unconfirmed-readback"]
    lookups = [entry for entry in trace if entry["type"] == "business_bots_lookup_request"]
    if args.case in {"empty", "unsupported"}:
        expected_query = "legacybot" if args.case == "unsupported" else "humanbot"
        witnessed = [entry for entry in lookups if entry["payload"].get("query") == expected_query]
        assert witnessed and all(not entry["response"]["bots"] for entry in witnessed)
        assert witnessed[-1]["response"]["state"] == ("unsupported" if args.case == "unsupported" else "ready")
    if args.case in {"private-clean", "private-dirty", "covered"}:
        assert conflicts == ["private-hint"]
    if args.case in {"recipients", "covered"}:
        assert any(entry["payload"]["configuration"]["recipients"] == {
            "all_except": False, "include_types": ["new_chats"], "include_users": ["u_bob"],
            "exclude_types": [], "exclude_users": []} for entry in updates)
    if args.case == "policy":
        assert updates[0]["payload"]["configuration"]["permissions"] == 0x7fff
    restored = ServerApplication(**options, **({"business_bot_registrations": registrations}
                                             if args.case != "old" else {}))
    assert restored.state.account_features == app.state.account_features
    geometry_records = []
    images = sorted(evidence.glob("business-bots-*.png"))
    witnesses = sorted(evidence.glob("business-bots-*-geometry.json"))
    assert images and len(images) == len(witnesses), "Each original image needs a geometry witness"

    def bounds(value: dict) -> tuple[int, int, int, int]:
        assert set(value) == {"x", "y", "width", "height"}
        assert all(type(number) is int for number in value.values())
        assert value["width"] > 0 and value["height"] > 0
        return (value["x"], value["y"], value["x"] + value["width"], value["y"] + value["height"])

    for image in images:
        witness = json.loads(image.with_name(image.stem + "-geometry.json").read_text(encoding="utf-8"))
        assert witness["ready"] is True and witness["image"] == image.name
        assert witness["coordinate_space"] == "common-parent-logical-pixels"
        assert witness["image_sha256"] == hashlib.sha256(image.read_bytes()).hexdigest()
        selected_rows = 0
        for section in witness["sections"]:
            selector, help_area = bounds(section["selector"]), bounds(section["help"])
            assert selector[3] <= help_area[1], (image.name, section)
            for row in section["rows"]:
                left, top, right, bottom = bounds(row)
                assert selector[0] <= left < right <= selector[2]
                assert selector[1] <= top < bottom <= selector[3] <= help_area[1]
                selected_rows += 1
        if image.stem in {"business-bots-selected", "business-bots-reopened"}:
            assert witness["sections"], "Actual selected page must expose recipient bounds"
            if args.case in {"recipients", "covered"}:
                assert selected_rows == 2, "Both selected category and actual private peer need bounds"
        geometry_records.append({"image": image.name, "sha256": witness["image_sha256"],
            "sections": len(witness["sections"]), "selected_rows": selected_rows,
            "nonoverlap": True})
    proof = {"case": args.case, "theme": args.theme, "scale": args.scale,
        "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
        "service_source": str(service_root), "domain_requests": len(trace), "updates": len(updates),
        "failures": failures, "competing_authenticated_peer": bool(conflicts), "dropped": dropped,
        "durable_reload": True, "no_chat_messages": True, "geometry": geometry_records,
        "boundary": ("Owned registry/Premium/fault/retirement fixtures; actual native page "
                     "and typed SDK/TCP/SQLite. Automated execution unavailable.")}
    (evidence / "verification.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual native business bots", args.case, args.theme, args.scale, flush=True)
    return proof


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--service-source", type=Path)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=Path("C:/Qt/6.11.3/msvc2022_64/bin"))
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--case", choices=CASES, default="normal")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    parser.add_argument("--platform", choices=("windows", "offscreen"), default="offscreen")
    run_case(parser.parse_args())
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
