"""Run the actual native Business Share page against owned persistent Python service."""
from __future__ import annotations

import argparse
from copy import deepcopy
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_link_sharing import create_link
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_desktop_story_album_sharing import cache_replacement_fault
from scripts.validate_story_album_sharing import entitlement_fixture
from scripts.validate_story_management import request
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType as T, ServiceError

CASES = ("copy", "cancel", "send", "rich", "silent", "parent-close", "load-failure",
         "sender-block", "link-deleted", "prepare-close", "prepare-covered", "prepare-switch", "cache-failure", "schedule", "reminder", "admission", "send-switch", "send-close", "recovery")


def run_case(args: argparse.Namespace, evidence: Path, storage: str, theme: str, mode: str) -> dict:
    evidence.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="native-business-sharing-") as temporary:
        path = Path(temporary)
        storage_options = {"state_file" if storage == "json" else "db_file": str(path / storage)}
        app = ServerApplication(**storage_options)
        contact = app.auth_service.register(username="businesssharetarget", password="businesssharetarget_pw",
            display_name="Owned Business Contact", device_id="owned-business-contact")["user_id"]
        dropped = []

        def configure(server) -> None:
            if mode == "recovery":
                dropped.append(drop_first_reply(server, lambda frame: (
                    frame.get("type") == "message_deliver"
                    and not frame.get("correlation_id", "").startswith("push_")
                    and frame.get("payload", {}).get("text", "").startswith("telegram-like://business/")), "message_id"))

        entitlement_fixture(app, "u_alice", True)
        with local_server(app, configure) as endpoint:
            with Peer(endpoint) as alice:
                alice.login("alice")
                link = create_link(alice)
                request(alice, T.CONTACT_ADD, {"target_user_id": contact}, "contact_list_response")
                request(alice, T.FORMATTED_DRAFT_SAVE_REQUEST, {
                    "conversation_id": "conv_alice_bob", "text": "Independent Business composer",
                    "formatting": {"spans": [], "blocks": []},
                }, "draft_save_response")
            original = app.dispatch
            observations = []
            faults = []
            errors = []
            held = []
            initial_conversations = set(app.state.conversations)
            stopped = threading.Event()

            def wait_file(name: str, seconds: float = 45) -> bool:
                deadline = time.monotonic() + seconds
                while not (evidence / name).is_file():
                    if stopped.wait(.005):
                        return False
                    if time.monotonic() > deadline:
                        raise TimeoutError("Owned Business fixture signal missing: " + name)
                return True

            def dispatch(message: dict, **kwargs) -> dict:
                kind = message.get("type")
                sending = kind in (T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value)
                hold_before = mode == "admission" and sending and not held
                if hold_before:
                    held.append("before-first-message-dispatch")
                    (evidence / "sharing-send-held").write_text("ready", encoding="utf-8")
                    assert wait_file("sharing-send-release", 3), "Owned Business send hold cancelled"
                result = original(message, **kwargs)
                if mode == "load-failure" and kind == T.BUSINESS_LINKS_GET_REQUEST.value \
                        and (evidence / "sharing-opening").exists() and not faults:
                    faults.append("owned-initial-source-response")
                    result = app._error_response(correlation_id=message["correlation_id"],
                        session_id=message["session_id"], actor_user_id=message["actor_user_id"],
                        message=ServiceError(ErrorCode.UNKNOWN, "Owned Business source read failed"))
                if kind in (T.BUSINESS_LINKS_GET_REQUEST.value, T.BUSINESS_LINK_RESOLVE_REQUEST.value,
                            T.MESSAGE_TEXT_PREFLIGHT_REQUEST.value, T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value,
                            T.CONVERSATION_OPEN_DIRECT_REQUEST.value):
                    observations.append({"type": kind, "actor": message.get("actor_user_id"),
                                         "payload": deepcopy(message.get("payload", {})), "response": deepcopy(result)})
                sends = [row for row in observations if row["type"] in (T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value)
                         and row["response"].get("type") == "message_deliver"]
                expected = 1 if mode in ("reminder", "recovery") else 3
                if len(sends) >= expected:
                    (evidence / "sharing-delivered").write_text("ready", encoding="utf-8")
                if mode in ("send-switch", "send-close") and sending and not held:
                    held.append("committed-first-message-response")
                    (evidence / "sharing-send-held").write_text("ready", encoding="utf-8")
                    assert wait_file("sharing-send-release", 3), "Owned Business committed send hold cancelled"
                if mode.startswith("prepare-") and kind == T.MESSAGE_TEXT_PREFLIGHT_REQUEST.value \
                        and message.get("payload", {}).get("text", "").startswith(link["url"] + "\n"):
                    (evidence / "sharing-preflight-held").write_text("ready", encoding="utf-8")
                    assert wait_file("sharing-preflight-release", 3), "Owned preflight hold cancelled"
                    (evidence / "sharing-preflight-released").write_text("ready", encoding="utf-8")
                return result

            def mutate_source() -> None:
                try:
                    if mode in ("sender-block", "link-deleted"):
                        if not wait_file("sharing-ready"):
                            return
                        with Peer(endpoint) as owner:
                            owner.login("alice")
                            if mode == "sender-block":
                                request(owner, T.BLOCK_USER_REQUEST, {"target_user_id": "u_bob"}, "block_user_ack")
                            else:
                                current = request(owner, T.BUSINESS_LINKS_GET_REQUEST, {}, "business_links_response")
                                request(owner, T.BUSINESS_LINK_MUTATE_REQUEST, {"operation": "delete", "id": link["id"],
                                    "revision": current["revision"]}, "business_links_response")
                        (evidence / "sharing-policy-changed").write_text("ready", encoding="utf-8")
                    elif mode == "cache-failure":
                        if not wait_file("sharing-ready"):
                            return
                        state = json.loads((evidence / "sharing-client-state.json").read_text())
                        target = Path(state["cache_path"])
                        original_bytes = target.read_bytes()
                        with cache_replacement_fault(target, evidence):
                            faults.append("owned-cache-replacement-denied")
                            (evidence / "sharing-cache-blocked").write_text("ready", encoding="utf-8")
                            if not wait_file("sharing-cache-fault-observed"):
                                return
                            assert target.read_bytes() == original_bytes
                        (evidence / "sharing-cache-released").write_text("ready", encoding="utf-8")
                except Exception as failure:
                    errors.append(type(failure).__name__ + ": " + str(failure))

            app.dispatch = dispatch
            (evidence / "business-sharing-input.json").write_text(json.dumps({"case": "share-" + mode,
                "url": link["url"], "active_draft": "Independent Business composer", "contact_user_id": contact}), encoding="utf-8")
            settings = evidence / "Telegram-like"
            settings.mkdir()
            (settings / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n", encoding="utf-8")
            env = {key: value for key, value in os.environ.items()
                   if not key.upper().startswith(("QT_", "QML_", "TELEGRAM_"))}
            env.update(XDG_CONFIG_HOME=str(evidence), QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR=str(args.scale_factor),
                QT_PLUGIN_PATH=str(args.qt_bin.parent / "plugins"),
                QT_QPA_PLATFORM_PLUGIN_PATH=str(args.qt_bin.parent / "plugins/platforms"))
            env["PATH"] = str(args.qt_bin) + os.pathsep + env.get("PATH", "")
            if os.name == "nt" and args.platform == "offscreen":
                env["QT_QPA_FONTDIR"] = str(Path(env.get("SystemRoot", "C:/Windows")) / "Fonts")
            cache = evidence / "cache" / "owned-business-cache"
            cache.parent.mkdir()
            command = [str(args.binary.resolve()), "--ui-business-link-sharing-smoke", "--host", endpoint[0],
                "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw", "--device", "native-business-sharing",
                "--cache-file", str(cache), "--smoke-save-dir", str(evidence)]
            worker = threading.Thread(target=mutate_source)
            worker.start()
            started = time.monotonic()
            status = {"exit": None, "timeout_seconds": 60, "command": command}
            output = ""
            try:
                result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True,
                    text=True, encoding="utf-8", errors="replace", timeout=60)
                output = result.stdout + result.stderr
                status.update(exit=result.returncode, seconds=time.monotonic() - started)
                if mode == "recovery" and result.returncode == 0:
                    (evidence / "first-original.log").write_text(output, encoding="utf-8")
                    (evidence / "first-original-status.json").write_text(json.dumps(status, indent=2), encoding="utf-8")
                    first_input = json.loads((evidence / "business-sharing-input.json").read_text())
                    first_input["phase"] = "restore"
                    (evidence / "business-sharing-input.json").write_text(json.dumps(first_input), encoding="utf-8")
                    restarted = time.monotonic()
                    result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True,
                        text=True, encoding="utf-8", errors="replace", timeout=60)
                    output = result.stdout + result.stderr
                    status.update(exit=result.returncode, seconds=time.monotonic() - restarted, phase="restore")
            except subprocess.TimeoutExpired as failure:
                status.update(timed_out=True, seconds=time.monotonic() - started)
                output = "".join(value.decode("utf-8", errors="replace") if isinstance(value, bytes)
                                 else value or "" for value in (failure.stdout, failure.stderr))
                raise
            finally:
                stopped.set()
                worker.join(timeout=5)
                (evidence / "original.log").write_text(output, encoding="utf-8")
                (evidence / "original-status.json").write_text(json.dumps(status, indent=2), encoding="utf-8")
                (evidence / "observations.json").write_text(json.dumps(observations, indent=2), encoding="utf-8")
            assert not errors, errors
            assert status["exit"] == 0 and "[ok] actual native Business sharing " + mode in output, output[-1800:]
            if args.expected_qt_version:
                assert "[qt-version] compile=" + args.expected_qt_version + " runtime=" + args.expected_qt_version in output
            sends = [row for row in observations if row["type"] in (T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value)]
            assert not any(row["type"] == T.BUSINESS_LINK_RESOLVE_REQUEST.value for row in observations), "Source check recorded visit"
            actual = app.business_links.list("u_alice")
            if mode == "link-deleted":
                assert not actual["links"]
            else:
                assert actual["links"][0]["clicks"] == 0
            if mode in ("send", "rich", "silent", "load-failure", "schedule", "reminder", "admission", "send-switch", "send-close", "recovery"):
                expected = 1 if mode in ("reminder", "recovery") else 3
                assert len(sends) == (2 if mode == "recovery" else expected)
                assert len({row["payload"]["request_id"] for row in sends}) == expected
                for row in sends:
                    assert row["actor"] == "u_alice"
                    payload = row["payload"]
                    assert payload["text"] == link["url"] + "\n\U0001f680Hello" and payload["clear_draft"] is False
                    assert bool(payload.get("silent")) == (mode == "silent")
                    if mode == "rich":
                        assert payload["formatting"]["spans"] == [{"offset": len(link["url"]) + 3, "length": 5, "tags": "**"}]
                    if mode in ("schedule", "reminder"):
                        assert int(time.time() * 1000) + 23 * 3600000 < payload["scheduled_at_ms"] < int(time.time() * 1000) + 25 * 3600000
                    else:
                        assert payload.get("scheduled_at_ms", 0) == 0
                assert len(app.state.message_send_receipts) == expected
                restored = ServerApplication(**storage_options)
                assert set(restored.state.message_send_receipts) == set(app.state.message_send_receipts)
                if mode == "recovery":
                    assert dropped and len(dropped[0]) == 1
                    first = json.loads((evidence / "business-recovery-first.json").read_text())
                    resumed = json.loads((evidence / "business-recovery-restore.json").read_text())
                    assert first["client_pid"] != resumed["client_pid"]
                    assert first["request_id"] == resumed["request_id"] == sends[0]["payload"]["request_id"]
                    assert sends[0]["response"]["payload"]["message_id"] == sends[1]["response"]["payload"]["message_id"]
                if mode in ("admission", "send-switch", "send-close"):
                    originals = json.loads((evidence / "sharing-original-operations.json").read_text())
                    assert {row["request_id"] for row in originals} == {row["payload"]["request_id"] for row in sends}
            else:
                assert not sends and not app.state.message_send_receipts
                if mode in ("copy", "cancel", "parent-close", "prepare-close", "prepare-covered", "prepare-switch"):
                    assert set(app.state.conversations) == initial_conversations
            with Peer(endpoint) as owner:
                owner.login("alice")
                drafts = request(owner, T.DRAFT_LIST_REQUEST, {}, "draft_list_response")["drafts"]
                assert any(row["conversation_id"] == "conv_alice_bob" and row["text"] == "Independent Business composer"
                           for row in drafts)
            assert list(evidence.glob("business-*.png")), "Actual page captures missing"
            return {"passed": True, "case": mode, "storage": storage, "theme": theme,
                    "visits_unchanged": True, "send_count": len(sends), "original_exit": status["exit"]}


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--expected-qt-version", default="")
    parser.add_argument("--scale-factor", type=float, default=1)
    parser.add_argument("--case", choices=("all", *CASES), default="all")
    parser.add_argument("--storage", choices=("both", "json", "sqlite"), default="both")
    parser.add_argument("--theme", choices=("both", "light", "dark"), default="both")
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    root = (args.evidence_dir or Path(tempfile.mkdtemp(prefix="business-native-evidence-"))).resolve()
    root.mkdir(parents=True, exist_ok=True)
    results = []
    for storage in ("json", "sqlite") if args.storage == "both" else (args.storage,):
        for theme in ("light", "dark") if args.theme == "both" else (args.theme,):
            for mode in CASES if args.case == "all" else (args.case,):
                results.append(run_case(args, root / (storage + "-" + theme + "-" + mode), storage, theme, mode))
                (root / "progress.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
                print("[ok] actual native Business sharing " + storage + " " + theme + " " + mode, flush=True)
    (root / "proof.json").write_text(json.dumps({"passed": True, "cases": results,
        "boundary": "Named actual native cases only; manual original-page inspection and overall/platform acceptance separate."},
        indent=2), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
