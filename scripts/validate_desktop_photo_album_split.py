"""Native source-sized photo groups with protected partial-ACK recovery.

Generated PNGs, explicit disconnect, one dropped committed album reply and an
owned snapshot replacement denial are fixtures. Real native controls, original
Core intents, SDK/TCP/SQLite and three fresh GUI/service processes do the work.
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

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer
from scripts.validate_desktop_photo_album_outbox import SOURCES, service
from server.server.app import ServerApplication
from server.server.protocol import MessageType

PEER = "conv_alice_bob"
INPUTS = (*SOURCES, "scripts/validate_desktop_photo_album_split.py",
          "docs/architecture/desktop-ui-delivery-plan.md")


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify(args: argparse.Namespace) -> dict:
    binary = args.binary.resolve()
    qt_bin = args.qt_bin.resolve()
    evidence = args.evidence_dir.resolve()
    assert binary.is_file() and qt_bin.is_dir()
    frozen = {name: digest(ROOT / name) for name in INPUTS}
    binary_hash = digest(binary)
    evidence.mkdir(parents=True, exist_ok=False)
    environment = os.environ.copy()
    environment.update(QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1", PYTHONIOENCODING="utf-8")
    environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    records = []
    cases = [(case, count) for case in ("ordinary", "stash") for count in (11, 12, 20)]
    cases.extend(("cache-save-failure", count) for count in (11, 20))
    cases.extend((case, count) for case in ("direct", "direct-stash") for count in (11, 20))
    for case, count in cases:
        if (args.case and case not in args.case) or (args.count and count not in args.count):
            continue
        destination = evidence / f"{case}-{count}"
        destination.mkdir()
        with tempfile.TemporaryDirectory(prefix="owned-native-photo-split-") as temporary:
            directory = Path(temporary).resolve()
            ui = directory / "ui"
            preferences = ui / "Telegram-like"
            preferences.mkdir(parents=True)
            (preferences / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
                encoding="utf-8",
            )
            database = directory / "service.sqlite"
            versions = []

            def launch(phase: str, port: int) -> dict:
                (ui / "photo-album-input.json").write_text(json.dumps({
                    "phase": phase, "case": case, "count": count,
                }), encoding="utf-8")
                command = [str(binary), "--ui-photo-album-outbox-smoke", "--host", "127.0.0.1",
                           "--port", str(port), "--user", "alice", "--password", "alice_pw",
                           "--device", "owned-native-photo-split", "--cache-file", str(ui / "owned-split-cache"),
                           "--smoke-save-dir", str(ui)]
                with (destination / f"{phase}.log").open("w", encoding="utf-8") as output:
                    result = subprocess.run(command, cwd=ROOT, env=environment, stdout=output,
                                            stderr=subprocess.STDOUT, timeout=90)
                for path in ui.glob("photo-album-*"):
                    if path.is_file():
                        shutil.copy2(path, destination / path.name)
                assert result.returncode == 0, f"Native split {case}/{count}/{phase} failed; see {destination}"
                log = (destination / f"{phase}.log").read_text(encoding="utf-8")
                version = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", log)
                assert version and version[1] == version[2] == args.expected_qt_version
                versions.append({"compile": version[1], "runtime": version[2]})
                return json.loads((ui / f"photo-album-{phase}.json").read_text(encoding="utf-8"))

            direct = case in {"direct", "direct-stash"}
            with service(database, drop=direct) as first:
                original = launch("first", first["port"])
            empty = {"init_keys": [], "replays": [], "scalar_init": 0, "dropped": []}
            if not direct:
                assert first["result"] == empty
                assert not ServerApplication(db_file=str(database)).state.message_send_receipts
            if case == "cache-save-failure":
                assert original["cache_save_failed"] and original["prepared_sheet_kept"]
                records.append({"case": case, "count": count, "passed": True,
                                "no_send_rpc": True, "complete_local_rollback": True, "qt_versions": versions})
            else:
                members = original["members"]
                assert len(members) == count and original["operation_count"] == 2
                assert original["original_sources_removed"] and original["pending_pixels_verified"]
                keys = list(dict.fromkeys(item["request_id"] for item in members))
                assert len(keys) == 2 and keys[0] != keys[1]
                assert [item["filename"] for item in members] == [f"album-source-{i}.png" for i in range(count)]
                assert [item["request_id"] for item in members] == [keys[0]] * 10 + [keys[1]] * (count - 10)
                assert len({item["grouped_id"] for item in members[:10]}) == 1
                if count == 11:
                    assert members[-1]["grouped_id"] == ""
                else:
                    assert members[-1]["grouped_id"] and members[-1]["grouped_id"] != members[0]["grouped_id"]
                album_keys = keys[:1] if count == 11 else keys
                expected_partial = {"init_keys": album_keys, "replays": [False] * len(album_keys),
                                    "scalar_init": int(count == 11), "dropped": [keys[0]]}
                client_pids = [original["client_pid"]]
                service_pids = [first["pid"]]
                if direct:
                    assert first["result"] == expected_partial and original["direct_partial_completion"]
                else:
                    with service(database, port=first["port"], drop=True) as second:
                        partial = launch("restore", second["port"])
                    assert second["result"] == expected_partial
                    assert partial["retried_keys"] == keys and partial["remaining_count"] == 10
                    assert partial["pending_pixels_verified"]
                    client_pids.append(partial["client_pid"])
                    service_pids.append(second["pid"])
                before = ServerApplication(db_file=str(database))
                receipts = dict(before.state.message_send_receipts)
                assert set(receipts) == {("u_alice", key) for key in keys}
                assert len(receipts[("u_alice", keys[0])].message_ids) == 10
                tail_receipt = receipts[("u_alice", keys[1])]
                tail_ids = list(tail_receipt.message_ids) if count != 11 else [tail_receipt.message_id]
                assert len(tail_ids) == count - 10
                identifiers = list(receipts[("u_alice", keys[0])].message_ids) + tail_ids
                with service(database, port=first["port"]) as third:
                    replayed = launch("replay", third["port"])
                    final = json.loads((ui / "photo-album-final.json").read_text(encoding="utf-8"))
                    assert final["message_ids"] == identifiers and final["canonical_pixels_verified"]
                    with Peer(("127.0.0.1", third["port"])) as bob:
                        bob.login("bob")
                        synced = bob.request(MessageType.CONVERSATION_SYNC, {"conversation_ids": [PEER]})
                        assert synced["type"] == "conversation_sync", synced
                        room = next(item for item in synced["payload"]["conversations"] if item["conversation_id"] == PEER)
                        rows = [item for item in room["messages"] if item["message_id"] in identifiers]
                        assert [row["message_id"] for row in rows] == identifiers and len(rows) == count
                        assert len(set(identifiers)) == count
                        for index, row in enumerate(rows):
                            assert row["silent"] and row["reply_to_message_id"] == "msg_1"
                            caption = "Album caption retained" if index + 1 == count else (
                                "First album caption" if index == 0 else f"Photo {index}")
                            assert row["text"] == caption and row["filename"] == members[index]["filename"]
                            assert bool(row.get("grouped_id", "")) == (count != 11 or index != 10)
                            if index in {0, count - 1}:
                                assert row["formatting"]["spans"] == [{"offset": 0, "length": 5, "tags": "**"}]
                            fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                                  {"attachment_id": row["attachment_id"]})
                            assert fetched["type"] == "attachment_fetch_response", fetched
                            body = base64.b64decode(fetched["payload"]["content_b64"], validate=True)
                            assert hashlib.sha256(body).hexdigest() == members[index]["body_sha256"]
                        assert len({row["grouped_id"] for row in rows[:10]}) == 1
                        if count == 11:
                            assert not rows[-1].get("grouped_id", "")
                        else:
                            assert len({row["grouped_id"] for row in rows[10:]}) == 1
                            assert rows[-1]["grouped_id"] != rows[0]["grouped_id"]
                assert third["result"] == {"init_keys": [keys[0]], "replays": [True], "scalar_init": 0, "dropped": []}
                assert replayed["retried_keys"] == keys[:1] and replayed["remaining_count"] == 0
                assert replayed["pending_pixels_verified"]
                assert ServerApplication(db_file=str(database)).state.message_send_receipts == receipts
                client_pids.append(replayed["client_pid"])
                service_pids.append(third["pid"])
                expected_processes = 2 if direct else 3
                assert len(set(client_pids)) == len(set(service_pids)) == expected_processes
                records.append({"case": case, "count": count, "passed": True, "operation_keys": keys,
                                "partition": [10, count - 10], "only_unfinished_retried": True,
                                "original_bytes_and_order_verified": True, "message_ids": identifiers,
                                "client_pids": client_pids, "service_pids": service_pids, "qt_versions": versions})
            (evidence / "completed.json").write_text(json.dumps(records, indent=2), encoding="utf-8")
            print("[ok]", args.theme, case, count, "native split/original bytes/partial ACK recovery", flush=True)
    assert records
    assert frozen == {name: digest(ROOT / name) for name in INPUTS} and binary_hash == digest(binary)
    return {"passed": True, "cases": records, "source_sha256": frozen, "binary_sha256": binary_hash,
            "boundary": "Immediate static photos2..20; actual Windows Qt/TCP/SQLite/protected processes. Other formats/options/larger counts/platforms/stages remain open."}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--case", action="append", choices=("ordinary", "stash", "cache-save-failure", "direct", "direct-stash"))
    parser.add_argument("--count", action="append", type=int, choices=(11, 12, 20))
    parser.add_argument("--platform", choices=("offscreen", "windows"), default="offscreen")
    args = parser.parse_args()
    report = verify(args)
    (args.evidence_dir / "verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
