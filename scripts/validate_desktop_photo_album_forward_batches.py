"""Verify native multiple original photo groups against owned durable services.

Generated PNGs, exact fixture upload keys, indexed committed-reply loss and an
owned comment-response gate are explicit fixtures. Native controls, protected
Core snapshots, current Python authority and recipient bytes perform the work.
"""
from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_desktop_photo_album_forward import PHOTOS, Peer, open_chat, send_album, service
from server.server.app import ServerApplication
from server.server.protocol import MessageType

PEER = "conv_alice_bob"
CASES = {
    "normal": ([2, 2], 0),
    "large": ([10, 10], 2),
    "three": ([2, 2, 2], 1),
    "max-selection": ([10] * 10, 0),
    "stash": ([2, 2], 1),
    "first-loss": ([2, 2], 0),
    "text-loss": ([2, 2], 0),
    "source-gone": ([2, 2], 0),
    "cancel-first": ([2, 2], 0),
    "cancel-last": ([2, 2], 0),
    "closed": ([2, 2], 0),
    "modal-retry": ([2, 2], 2),
    "cache": ([2, 2], 0),
    "mixed": ([2, 2], 0),
    "singleton": ([2, 2], 0),
    "over-limit": ([10] * 10 + [2], 0),
}


def verify(args: argparse.Namespace) -> dict:
    binary = args.binary.resolve()
    evidence = args.evidence_dir.resolve()
    qt_bin = args.qt_bin.resolve()
    assert binary.is_file() and qt_bin.is_dir()
    evidence.mkdir(parents=True, exist_ok=False)
    sources = (
        "client/src/app_desktop/main.cpp", "client/src/chat/chat_store.h", "client/src/chat/chat_store.cpp",
        "client/src/accounts/account_session.cpp", "client/src/transport/control_plane_client.cpp",
        "client/src/app_desktop/tests/photo_album_forward_batch_smoke.h",
        "client/src/app_desktop/tests/photo_album_forward_batch_smoke.cpp",
        "scripts/validate_desktop_photo_album_forward.py", "scripts/validate_desktop_photo_album_forward_batches.py",
        "server/server/services/chat.py", "server/server/app.py",
    )
    sha = lambda path: hashlib.sha256(path.read_bytes()).hexdigest()
    source_hashes = {name: sha(ROOT / name) for name in sources}
    digest = sha(binary)
    environment = os.environ.copy()
    environment.update(QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1", PYTHONIOENCODING="utf-8")
    environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    records = []
    for case, (counts, options) in CASES.items():
        if args.case and case not in args.case:
            continue
        destination = evidence / case
        destination.mkdir()
        rejected = case in {"mixed", "singleton", "over-limit"}
        first_only = rejected or case in {"cache", "cancel-first", "cancel-last", "closed", "modal-retry"}
        fault = "" if first_only and case != "modal-retry" else "text" if case == "text-loss" else "group"
        drop_index = 0 if case == "first-loss" else len(counts) - 1
        fixture_keys = tuple(f"native-forward-source-{index}" for index in range(len(counts)))
        with tempfile.TemporaryDirectory(prefix="owned-native-forward-groups-") as temporary:
            directory = Path(temporary).resolve()
            ui = directory / "ui"
            preferences = ui / "Telegram-like"
            preferences.mkdir(parents=True)
            (preferences / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
                encoding="utf-8")
            database = directory / "service.sqlite"
            config = {"record_case": case, "case": "batch-retry" if case == "modal-retry" else case,
                      "count": sum(counts), "options": options, "comment": "Original forward comment",
                      "entry": "batch" if case == "modal-retry" else "stash" if case == "stash" else "ordinary",
                      "independent_source": False, "expect_rejected": rejected}
            versions = []

            def launch(phase: str, port: int) -> dict:
                (ui / "album-forward-input.json").write_text(json.dumps({**config, "phase": phase}), encoding="utf-8")
                command = [str(binary), "--ui-photo-album-forward-smoke", "--host", "127.0.0.1", "--port", str(port),
                           "--user", "alice", "--password", "alice_pw", "--device", "owned-native-forward-groups",
                           "--cache-file", str(ui / "owned-forward-group-cache"), "--smoke-save-dir", str(ui)]
                with (destination / f"{phase}.log").open("w", encoding="utf-8") as log:
                    result = subprocess.run(command, cwd=ROOT, env=environment, stdout=log,
                                            stderr=subprocess.STDOUT, timeout=120)
                for path in ui.glob("album-*"):
                    if path.is_file():
                        shutil.copy2(path, destination / path.name)
                assert result.returncode == 0, f"Native multiple forward {case}/{phase} failed; see {destination}"
                version = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)",
                                    (destination / f"{phase}.log").read_text(encoding="utf-8"))
                assert version and version[1] == version[2] == "6.11.3"
                versions.append({"compile": version[1], "runtime": version[2]})
                return json.loads((ui / f"album-batch-{phase}.json").read_text(encoding="utf-8"))

            gate = str(ui / "album-batch-comment-release") if case.startswith("cancel-") else ""
            with service(database, fault=fault, source_keys=fixture_keys, drop_group_index=drop_index,
                         hold_comment_until=gate) as first:
                first["evidence"] = destination / "first-service.json"
                with Peer(("127.0.0.1", first["port"])) as actor:
                    actor.login("alice")
                    saved = open_chat(actor, actor.actor)["conversation_id"]
                    source_groups = []
                    for key, count in zip(fixture_keys, counts):
                        uploaded = send_album(actor, key, [PHOTOS[index % 2] for index in range(count)],
                                              conversation_id=saved)
                        source_groups.append(uploaded["message_ids"])
                    ordered = [identifier for group in source_groups for identifier in group]
                    config.update(source=saved, destination=PEER, source_groups=source_groups,
                                  ordered_ids=ordered, ids=list(reversed(ordered)), pixel_ids=source_groups[-1])
                    if case == "mixed":
                        time.sleep(0.21)
                        text = actor.request(MessageType.MESSAGE_SEND,
                                             {"conversation_id": saved, "text": "Owned mixed source note"})
                        assert text["type"] == "message_deliver", text
                        config.update(ids=[*source_groups[0], text["payload"]["message_id"]],
                                      ordered_ids=[*source_groups[0], text["payload"]["message_id"]],
                                      pixel_ids=source_groups[0])
                    elif case == "singleton":
                        selected = [*source_groups[0], source_groups[1][0]]
                        config.update(ids=list(reversed(selected)), ordered_ids=selected)
                sent = launch("first", first["port"])
            observed = first["result"]
            assert observed["scalar"] == observed["new_uploads"] == 0
            for text_options in observed["text_options"]:
                assert text_options["formatting"] == {
                    "spans": [{"offset": 0, "length": 8, "tags": "**"}], "blocks": []}
                assert text_options["clear_draft"] == (False if config["entry"] in {"stash", "batch"} else None)
            if rejected or case == "cache":
                assert not observed["requests"] and not observed["groups"] and not observed["text"]
                assert sent["rejected_before_transport"] if rejected else sent["cache_refused"]
                records.append({"case": case, "passed": True, "no_forward_rpc": True})
            elif first_only:
                expected = [group for group in observed["groups"] if not group["replayed"]]
                if case.startswith("cancel-"):
                    assert len(expected) == 1
                    assert all(request != sent["removed_request"] for _, request in observed["requests"])
                    assert expected[0]["source_message_ids"] == source_groups[1 if case == "cancel-first" else 0]
                else:
                    assert len(expected) == len(source_groups)
                if case == "modal-retry":
                    assert len(observed["groups"]) == len(source_groups) + 1
                    assert observed["groups"][-1]["replayed"]
                    assert observed["groups"][-1]["request_id"] == observed["groups"][-2]["request_id"]
                assert len(observed["text"]) == 1 and sent["resolved"]
                records.append({"case": case, "passed": True, "group_count": len(source_groups), **sent})
            else:
                originals = sent["original_groups"]
                assert len(originals) == len(source_groups) and sent["protected_complete_admission"]
                assert [row["source_ids"] for row in originals] == source_groups
                keys = [row["request_id"] for row in originals]
                assert len(set(keys)) == len(keys) and sent["comment_key"] not in keys
                config["pending_requests"] = sent["pending_requests"]
                assert config["pending_requests"] and set(config["pending_requests"]) <= set(keys)
                state = ServerApplication(db_file=str(database))
                receipts = {key: state.state.message_send_receipts.get(("u_alice", key)) for key in keys}
                assert sum(bool(value) for value in receipts.values()) == len({row["request_id"] for row in observed["groups"]})
                assert observed["dropped"] == ([sent["comment_key"]] if fault == "text" else [keys[drop_index]])
                with service(database, first["port"], source_keys=fixture_keys) as restored:
                    restored["evidence"] = destination / "restore-service.json"
                    if case == "source-gone":
                        assert all(receipts.values())
                        with Peer(("127.0.0.1", restored["port"])) as actor:
                            actor.login("alice")
                            for identifier in ordered:
                                time.sleep(0.21)
                                deleted = actor.request(MessageType.MESSAGE_DELETE,
                                    {"conversation_id": saved, "message_id": identifier})
                                assert deleted["type"] == "message_deleted", deleted
                    recovered = launch("restore", restored["port"])
                assert recovered["retried_requests"] == config["pending_requests"]
                assert restored["result"]["scalar"] == restored["result"]["new_uploads"] == 0
                assert [row["request_id"] for row in restored["result"]["groups"]] == config["pending_requests"]
                assert len(restored["result"]["text"]) == (1 if fault == "text" else 0)
                assert first["pid"] != restored["pid"] and sent["client_pid"] != recovered["client_pid"]
                records.append({"case": case, "passed": True, "group_count": len(source_groups),
                                "original_keys": keys, "retry_keys": config["pending_requests"],
                                "client_pids": [sent["client_pid"], recovered["client_pid"]],
                                "service_pids": [first["pid"], restored["pid"]], "message_ids": recovered["message_ids"]})

            # Inspect independent recipient bytes and real group boundaries after
            # every successful transfer, not the sending view or pending previews.
            if not rejected and case != "cache":
                with service(database, source_keys=fixture_keys) as final:
                    with Peer(("127.0.0.1", final["port"])) as recipient:
                        recipient.login("bob")
                        synced = recipient.request(MessageType.CONVERSATION_SYNC, {"conversation_ids": [PEER]})
                        assert synced["type"] == "conversation_sync", synced
                        messages = synced["payload"]["conversations"][0]["messages"]
                        comments = [message for message in messages if message["text"] == "Original forward comment"]
                        assert len(comments) == 1 and comments[0]["formatting"] == {
                            "spans": [{"offset": 0, "length": 8, "tags": "**"}], "blocks": []}
                        photos = [message for message in messages if message.get("grouped_id")]
                        expected_groups = source_groups[1:] if case == "cancel-first" else source_groups[:-1] if case == "cancel-last" else source_groups
                        expected_count = sum(map(len, expected_groups))
                        assert len(photos) == expected_count
                        assert len({message["grouped_id"] for message in photos}) == len(expected_groups)
                        assert messages.index(comments[0]) < messages.index(photos[0])
                        offset = 0
                        seen_groups = set()
                        for expected in expected_groups:
                            members = photos[offset:offset + len(expected)]
                            group_ids = {member["grouped_id"] for member in members}
                            assert len(group_ids) == 1 and not group_ids & seen_groups
                            seen_groups.update(group_ids)
                            for index, member in enumerate(members):
                                assert member["text"] == ("" if options == 2 else PHOTOS[index % 2][2])
                                if options:
                                    assert not any(member.get(name) for name in (
                                        "forwarded_from_conversation_id", "forwarded_from_message_id",
                                        "forwarded_from_sender_user_id", "forwarded_from_name"))
                                else:
                                    assert member["forwarded_from_message_id"] == expected[index]
                                fetched = recipient.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                    {"attachment_id": member["attachment_id"]})
                                assert fetched["type"] == "attachment_fetch_response", fetched
                                assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == PHOTOS[index % 2][1]
                            offset += len(expected)
                records[-1].update(recipient_original_bytes_and_group_order=True, newer_input_preserved=True)
            records[-1]["qt_versions"] = versions
            (evidence / "completed.json").write_text(json.dumps(records, indent=2), encoding="utf-8")
            print("[ok] native multiple original groups", case, sum(counts), flush=True)
    assert source_hashes == {name: sha(ROOT / name) for name in sources}
    assert sha(binary) == digest
    return {"passed": True, "cases": records, "source_sha256": source_hashes, "binary_sha256": digest,
            "validation_type": "real-product-path native/Core/SDK/authenticated durable Python/recipient bytes",
            "fixtures": "Generated PNGs, exact seed keys, indexed reply loss and owned held-comment gate",
            "whole_stage_accepted": False, "other_platforms_accepted": False}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--platform", choices=("offscreen", "windows"), default="offscreen")
    parser.add_argument("--case", action="append", choices=tuple(CASES))
    args = parser.parse_args()
    report = verify(args)
    (args.evidence_dir / "verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
