"""Exercise bounded ordinary media selections through existing service operations.

Synthetic PNG/H264-AAC, captured Stash, owned response loss, capability overrides,
disconnect and instance-clock advancement are explicit fixtures. Admission is per
operation and due publication is per message. Native playback samples boundaries;
all selected members are checked for original bytes and metadata.
"""
from __future__ import annotations

import argparse
from contextlib import closing
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_bot_video import video_fixture
from scripts.validate_chat_photo_albums import PHOTOS, rejection, send as send_photo
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_media_album_uploads import (
    DOCUMENT, TARGET, native_service, parts, payload, send as send_media,
)
from scripts.validate_scheduled_media_albums import assert_member, clocked_app, storage_options
from scripts.validate_scheduled_photo_album_forward import history, photo_bytes, queue
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType

SEED_KEY = "fixture.gallery.seed"


def video_indices(shape: str, count: int) -> list[int]:
    if shape in ("photo10-video-tail", "photo10-videos"):
        return list(range(10, count))
    if shape == "video10-photos":
        return list(range(10))
    if shape == "videos":
        return list(range(count))
    return list(range(0 if shape == "video-first" else 1, count, 2))


def members(shape: str, count: int) -> list[dict]:
    video = video_fixture()[0]
    indices = video_indices(shape, count)
    result = []
    for index in range(count):
        is_video = index in indices
        photo = PHOTOS[index % len(PHOTOS)]
        body = video if is_video else photo[1]
        row = {"filename": f"part-{index}." + ("mp4" if is_video else "png"),
               "mime_type": "video/mp4" if is_video else "image/png", "body": body,
               "size_bytes": len(body), "text": f"Captured member {index}",
               "formatting": deepcopy(photo[3])}
        if is_video:
            row["document_media"] = dict(DOCUMENT)
        result.append(row)
    return result


def operation(peer: Peer, key: str, group: list[dict], options: dict) -> tuple[str, list[dict], bool]:
    if len(group) == 1:
        part = group[0]
        row = upload_document(peer, conversation_id=TARGET, filename=part["filename"],
            mime_type=part["mime_type"], contents=part["body"], document=part.get("document_media"),
            caption=part["text"], options={"clear_draft": False,
                "formatting": part["formatting"], **options}, request_id=key)
        assert not row.get("grouped_id")
        return "attachment_once", [row], row["replayed"]
    if any(part.get("document_media") for part in group):
        result = send_media(peer, key, group, **options)
        route = "media_album"
    else:
        result = send_photo(peer, key,
            [(part["filename"], part["body"], part["text"], part["formatting"]) for part in group],
            options={"clear_draft": False, **options})
        route = "photo_album"
    assert len({row["grouped_id"] for row in result["messages"]}) == 1
    assert result["message_ids"] == [row["message_id"] for row in result["messages"]]
    return route, result["messages"], result["replayed"]


def full_history(peer: Peer) -> dict[str, dict]:
    rows = {}
    cursor = ""
    seen = set()
    for _ in range(4):
        request = {"conversation_ids": [TARGET], "history_limits": {TARGET: 100}}
        if cursor:
            request["before_message_ids"] = {TARGET: cursor}
        response = peer.request(MessageType.CONVERSATION_SYNC, request)
        assert response["type"] == "conversation_sync", response
        page = response["payload"]["conversations"][0]
        for row in page["messages"]:
            assert row["message_id"] not in rows
            rows[row["message_id"]] = row
        if not page["has_more"]:
            return rows
        cursor = page["next_before_message_id"]
        assert cursor and cursor not in seen
        seen.add(cursor)
    raise AssertionError("Owned media batch exceeded four history pages")


def api_checks(records: list[dict]) -> None:
    for backend in ("json", "sqlite"):
        with tempfile.TemporaryDirectory(prefix="owned-media-batch-api-") as temporary:
            storage = storage_options(Path(temporary), backend)
            offset = [0.0]
            app = clocked_app(storage, offset)
            expected = {}
            originals = []
            with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
                alice.login("alice")
                bob.login("bob")
                app.drafts_service.save("u_alice", TARGET, "Keep media batch cloud draft")
                draft = deepcopy(app.drafts_service.get("u_alice", TARGET))
                before = deepcopy(app.state._runtime_payload())
                rejection(alice.request(MessageType.MEDIA_ALBUM_UPLOAD_INIT_REQUEST,
                    payload("batch.unsplit20", members("videos", 20))))
                assert app.state._runtime_payload() == before
                records.append({"backend": backend, "case": "wire-max10", "passed": True})
                for index, (shape, count, scheduled) in enumerate((
                        ("mixed", 11, False), ("video-first", 11, True),
                        ("photo10-video-tail", 11, False), ("photo10-video-tail", 11, True),
                        ("photo10-videos", 12, True), ("video10-photos", 12, False),
                        ("videos", 20, True), ("mixed", 20, False))):
                    selected = members(shape, count)
                    options = {"silent": bool(index % 2), "reply_to_message_id": "msg_1"}
                    due = int(time.time() * 1000) + 600000 if scheduled else 0
                    if due:
                        options["scheduled_at_ms"] = due
                    identifiers = []
                    routes = []
                    for group_index, start in enumerate(range(0, count, 10)):
                        group = selected[start:start + 10]
                        key = f"batch.api.{index}.{group_index}"
                        route, rows, replayed = operation(alice, key, group, options)
                        assert not replayed and len(rows) == len(group)
                        for row, part in zip(rows, group):
                            assert_member(row, part, options)
                            assert row["scheduled"] is scheduled and row["scheduled_at_ms"] == due
                            assert photo_bytes(alice, row) == part["body"]
                            if scheduled:
                                rejection(bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                    {"attachment_id": row["attachment_id"]}), ErrorCode.ATTACHMENT_ACCESS_DENIED)
                            else:
                                assert photo_bytes(bob, row) == part["body"]
                            expected[row["message_id"]] = part["body"]
                        replay_route, replay_rows, replayed = operation(alice, key, group, options)
                        ids = [row["message_id"] for row in rows]
                        assert replayed and replay_route == route
                        assert [row["message_id"] for row in replay_rows] == ids
                        identifiers.extend(ids)
                        routes.append(route)
                        originals.append((key, group, dict(options), ids))
                    assert len(set(identifiers)) == count
                    assert app.drafts_service.get("u_alice", TARGET) == draft
                    records.append({"backend": backend, "shape": shape, "count": count,
                                    "scheduled": scheduled, "routes": routes, "passed": True})
            restored = clocked_app(storage, offset)
            assert restored.state.message_send_receipts == app.state.message_send_receipts
            offset[0] = 900
            restored.maintain()
            with local_server(restored) as address, Peer(address) as alice, Peer(address) as bob:
                alice.login("alice")
                bob.login("bob")
                assert not queue(alice)
                received = full_history(bob)
                assert set(expected).issubset(received)
                for identifier, body in expected.items():
                    assert photo_bytes(bob, received[identifier]) == body
                for key, group, options, ids in originals:
                    _, rows, replayed = operation(alice, key, group, options)
                    assert replayed and [row["message_id"] for row in rows] == ids
                    assert all(not row["scheduled"] for row in rows)
                assert restored.drafts_service.get("u_alice", TARGET) == draft
            records.append({"backend": backend, "case": "reconstructed-due-current-replay",
                            "members": len(expected), "passed": True})
            print("[ok] media batch API", backend, flush=True)


def digest(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def native_cases() -> list[dict]:
    result = []
    for label, shape, count, scheduled, silent, scenario, lost in (
            ("mixed11-retry", "mixed", 11, False, True, "ordinary", True),
            ("video-tail11", "photo10-video-tail", 11, False, False, "ordinary", False),
            ("video-first11", "video-first", 11, False, True, "stash", True),
            ("video-photo12", "video10-photos", 12, False, False, "ordinary", False),
            ("mixed20", "mixed", 20, False, True, "ordinary", True),
            ("scheduled-photo-video12", "photo10-videos", 12, True, False, "ordinary", False),
            ("scheduled-videos20-stash", "videos", 20, True, True, "stash", False),
            ("scheduled-mixed20-retry", "mixed", 20, True, True, "lost-first", True),
            ("scheduled-video-tail11", "photo10-video-tail", 11, True, False, "ordinary", False),
            ("scheduled-video-first11", "video-first", 11, True, True, "ordinary", False)):
        overrides = {}
        if shape == "photo10-video-tail":
            overrides = {"media_album_send_supported": None,
                         "media_album_send_schedule_supported": None}
        elif shape == "video-first":
            overrides = {"photo_album_send_supported": None,
                         "photo_album_send_schedule_supported": None}
        result.append(dict(label=label, shape=shape, count=count, scheduled=scheduled,
                           silent=silent, scenario=scenario, lost=lost, overrides=overrides))
    result.append(dict(label="scheduled-exit-pending20", shape="mixed", count=20,
                       scheduled=True, silent=True, scenario="lost-first", lost=True,
                       overrides={}, hold_thumbnails_until_quit=True))
    for name, shape, scheduled, overrides in (
            ("photo-cap-missing", "photo10-video-tail", False, {"photo_album_send_supported": None}),
            ("photo-cap-false", "photo10-video-tail", False, {"photo_album_send_supported": False}),
            ("media-cap-invalid", "mixed", False, {"media_album_send_supported": "true"}),
            ("media-cap-false", "mixed", False, {"media_album_send_supported": False}),
            ("photo-date-missing", "photo10-video-tail", True, {"photo_album_send_schedule_supported": None}),
            ("photo-date-invalid", "photo10-video-tail", True, {"photo_album_send_schedule_supported": 1}),
            ("media-date-false", "mixed", True, {"media_album_send_schedule_supported": False}),
            ("media-date-missing", "mixed", True, {"media_album_send_schedule_supported": None})):
        result.append(dict(label=name, shape=shape, count=11, scheduled=scheduled,
                           silent=False, scenario="old-capability", lost=False,
                           overrides=overrides, refused=True))
    for name, scenario, scheduled in (("cache20", "cache-save-failure", False),
                                      ("scheduled-cancel20", "cancel", True)):
        result.append(dict(label=name, shape="mixed", count=20, scheduled=scheduled,
                           silent=False, scenario=scenario, lost=False, overrides={}, refused=True))
    return result


def preserve_native_failure(directory: Path, ui: Path, database: Path, destination: Path) -> None:
    assert directory.resolve().parent == Path(tempfile.gettempdir()).resolve()
    assert ui.resolve().parent == database.resolve().parent == directory.resolve()
    snapshot = destination / "owned-failure-state"
    snapshot.mkdir()
    for path in directory.rglob("*"):
        assert path.resolve().is_relative_to(directory.resolve())
    shutil.copytree(ui, snapshot / "ui")
    if database.exists():
        with closing(sqlite3.connect(f"file:{database.as_posix()}?mode=ro", uri=True)) as source:
            with closing(sqlite3.connect(snapshot / database.name)) as target:
                source.backup(target)
    for path in directory.iterdir():
        if path.is_dir() and path != ui:
            shutil.copytree(path, snapshot / path.name)
    (snapshot / "boundary.json").write_text(json.dumps({
        "source_directory": str(directory),
        "boundary": "Owned fixture UI/cache/inputs copied after failed client exit;SQLite uses a consistent backup of the live owned service,not a byte-for-byte original database-file copy. Other owned subdirectories copied;no user verification program touched."
    }, indent=2), encoding="utf-8")


def native_checks(args: argparse.Namespace, records: list[dict], evidence: Path) -> None:
    binary = args.binary.resolve()
    qt_bin = args.qt_bin.resolve()
    assert binary.is_file() and qt_bin.is_dir()
    binary_hash = digest(binary)
    environment = os.environ.copy()
    environment.update(QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1", PYTHONIOENCODING="utf-8")
    environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    fixture = evidence / "native-video.mp4"
    fixture.write_bytes(video_fixture()[0])
    selected = [case for case in native_cases() if not args.native_case or case["label"] in args.native_case]
    assert selected and (not args.native_case or set(args.native_case).issubset({c["label"] for c in selected}))
    for case in selected:
        destination = evidence / case["label"]
        destination.mkdir()
        with tempfile.TemporaryDirectory(prefix="owned-native-media-batch-") as temporary:
            directory = Path(temporary)
            ui = directory / "ui"
            preferences = ui / "Telegram-like"
            preferences.mkdir(parents=True)
            (preferences / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
                encoding="utf-8")
            database = directory / "service.sqlite"
            due = ((int(time.time() * 1000) + 179999) // 60000) * 60000 if case["scheduled"] else 0
            pids = []
            service_pids = []

            def launch(phase: str, port: int) -> dict:
                phase_folder = destination / phase
                phase_folder.mkdir()
                for pattern in ("photo-album-*", "media-album-video-*", "media-batch-*"):
                    for path in ui.glob(pattern):
                        if path.is_file():
                            assert path.resolve().parent == ui.resolve()
                            path.unlink()
                scenario = case["scenario"]
                if not due and not case.get("refused"):
                    scenario = "stash" if scenario == "stash" else "offline"
                config = {"phase": phase, "case": scenario, "count": case["count"],
                          "media_album": True, "media_batch": True, "video_fixture": str(fixture),
                          "video_indices": video_indices(case["shape"], case["count"]),
                          "scheduled_at_ms": due, "silent": case["silent"],
                          "expect_lost_first": case["lost"],
                          "hold_thumbnails_until_quit": case.get("hold_thumbnails_until_quit", False),
                          "schedule_control": "cancel" if scenario == "cancel" else ""}
                (ui / "photo-album-input.json").write_text(json.dumps(config), encoding="utf-8")
                command = [str(binary), "--ui-photo-album-outbox-smoke", "--host", "127.0.0.1",
                           "--port", str(port), "--user", "alice", "--password", "alice_pw",
                           "--device", "owned-native-media-batch", "--cache-file", str(ui / "owned-cache"),
                           "--smoke-save-dir", str(ui)]
                log_path = phase_folder / "runner.log"
                try:
                    with log_path.open("w", encoding="utf-8") as log:
                        process = subprocess.run(command, cwd=ROOT, env=environment, stdout=log,
                                                 stderr=subprocess.STDOUT, timeout=90)
                except BaseException:
                    preserve_native_failure(directory, ui, database, phase_folder)
                    raise
                for pattern in ("photo-album-*", "media-album-video-*", "media-batch-*"):
                    for path in ui.glob(pattern):
                        if path.is_file():
                            shutil.copy2(path, phase_folder / path.name)
                if process.returncode:
                    preserve_native_failure(directory, ui, database, phase_folder)
                assert process.returncode == 0, (case["label"], phase, str(log_path))
                assert "[qt-version] compile=6.11.3 runtime=6.11.3" in log_path.read_text("utf-8")
                if case.get("hold_thumbnails_until_quit"):
                    shutdown = json.loads((phase_folder / "media-batch-thumbnail-exit.json").read_text("utf-8"))
                    assert shutdown["pending_before"] > 0 and shutdown["held_fetched_jobs"] > 0
                    assert shutdown["pending_after"] == 0
                report = json.loads((ui / f"photo-album-{phase}.json").read_text("utf-8"))
                if "client_pid" in report:
                    pids.append(report["client_pid"])
                return report

            def cancelled_draft(port: int) -> dict:
                with Peer(("127.0.0.1", port)) as alice:
                    alice.login("alice")
                    response = alice.request(MessageType.DRAFT_LIST_REQUEST, {})
                    assert response["type"] == "draft_list_response", response
                    drafts = response["payload"]["drafts"]
                    assert len(drafts) == 1 and drafts[0]["conversation_id"] == TARGET
                    draft = drafts[0]
                    assert draft["text"] == "Album caption retained"
                    assert draft["reply_to_message_id"] == "msg_1"
                    assert not draft.get("formatting") or draft["formatting"] == {"spans": [], "blocks": []}
                    return draft

            with native_service(database, feature_overrides=case["overrides"],
                    drop=bool(due and case["lost"]), drop_excluded_request_id=SEED_KEY) as first:
                service_pids.append(first["pid"])
                if due and not case.get("refused"):
                    with Peer(("127.0.0.1", first["port"])) as alice:
                        alice.login("alice")
                        seed = parts("mixed", 2)
                        for index, part in enumerate(seed):
                            part["filename"] = f"gallery-ordinary-{index}" + Path(part["filename"]).suffix
                        send_media(alice, SEED_KEY, seed)
                sent = launch("first", first["port"])
                if case["scenario"] == "cancel":
                    retained_draft = cancelled_draft(first["port"])
            (destination / "first-service.json").write_text(json.dumps(first, indent=2), encoding="utf-8")
            if case.get("refused"):
                assert sent.get("refused") or sent.get("cache_save_failed")
                assert first["observed"] == {"init_keys": [], "replays": [], "scalar_init": 0, "dropped": []}
                assert not ServerApplication(db_file=str(database)).state.message_send_receipts
                if case["scenario"] == "cancel":
                    with native_service(database, port=first["port"]) as restored:
                        service_pids.append(restored["pid"])
                        assert restored["pid"] != first["pid"]
                        assert cancelled_draft(restored["port"]) == retained_draft
                    assert restored["observed"] == {
                        "init_keys": [], "replays": [], "scalar_init": 0, "dropped": []}
                    (destination / "cancelled-draft.json").write_text(json.dumps({
                        "draft": retained_draft, "restored_service": restored,
                        "source_service_pid": first["pid"], "real_tcp_list_and_restart_verified": True
                    }, indent=2), encoding="utf-8")
            else:
                original_path = destination / "first" / (
                    "photo-album-split-original.json" if due else "photo-album-first.json")
                originals = json.loads(original_path.read_text("utf-8"))["members"]
                keys = list(dict.fromkeys(row["request_id"] for row in originals))
                assert len(originals) == case["count"] and len(keys) == 2
                by_name = {row["filename"]: row for row in originals}
                assert len(by_name) == case["count"]
                if not due or case["lost"]:
                    with native_service(database, port=first["port"],
                            drop=bool(not due and case["lost"]),
                            feature_overrides=case["overrides"], drop_excluded_request_id=SEED_KEY) as recovery:
                        service_pids.append(recovery["pid"])
                        sent = launch("recover" if due else "restore", recovery["port"])
                    (destination / "recovery-service.json").write_text(json.dumps(recovery, indent=2), encoding="utf-8")
                    if not due and case["lost"]:
                        assert sent["remaining_count"] == 10 and recovery["observed"]["dropped"]
                        with native_service(database, port=first["port"], feature_overrides=case["overrides"]) as replay:
                            service_pids.append(replay["pid"])
                            sent = launch("replay", replay["port"])
                        (destination / "replay-service.json").write_text(json.dumps(replay, indent=2), encoding="utf-8")
                        assert replay["observed"]["replays"] == [True]
                state = ServerApplication(db_file=str(database)).state
                receipts = state.message_send_receipts
                assert set(receipts) - {("u_alice", SEED_KEY)} == {("u_alice", key) for key in keys}
                identifiers = [identifier for key in keys
                    for identifier in (receipts[("u_alice", key)].message_ids
                                       or [receipts[("u_alice", key)].message_id])]
                assert len(set(identifiers)) == case["count"]

                def verify_members(port: int, scheduled: bool) -> None:
                    with Peer(("127.0.0.1", port)) as alice, Peer(("127.0.0.1", port)) as bob:
                        alice.login("alice")
                        bob.login("bob")
                        rows = queue(alice) if scheduled else list(full_history(bob).values())
                        selected_rows = [row for row in rows if row["message_id"] in identifiers]
                        assert len(selected_rows) == case["count"]
                        received = full_history(bob)
                        if scheduled:
                            assert not set(identifiers).intersection(received) and not queue(bob)
                        for row in selected_rows:
                            expected = by_name[row["filename"]]
                            index = int(row["filename"][13:].split(".")[0])
                            video = index in video_indices(case["shape"], case["count"])
                            assert row["mime_type"] == ("video/mp4" if video else "image/png")
                            assert row.get("document_media") == (DOCUMENT if video else None)
                            captured_text = "First album caption" if index == 0 else (
                                "Album caption retained" if index == case["count"] - 1 else f"Photo {index}")
                            bold = index in (0, case["count"] - 1)
                            assert expected["text"] == captured_text and expected["bold"] is bold
                            captured_formatting = {
                                "spans": [{"offset": 0, "length": 5, "tags": "**"}], "blocks": []
                            } if bold else None
                            assert row.get("formatting") == captured_formatting
                            assert row["text"] == expected["text"]
                            assert bool((row.get("formatting") or {}).get("spans")) is expected["bold"]
                            assert row["silent"] is case["silent"] and row["reply_to_message_id"] == "msg_1"
                            assert row["scheduled"] is scheduled
                            assert row["scheduled_at_ms"] == (due if scheduled else 0)
                            group_index = index // 10
                            size = min(10, case["count"] - group_index * 10)
                            assert bool(row.get("grouped_id")) is (size > 1)
                            body = photo_bytes(alice if scheduled else bob, row)
                            assert hashlib.sha256(body).hexdigest() == expected["body_sha256"]
                            if scheduled:
                                rejection(bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                    {"attachment_id": row["attachment_id"]}), ErrorCode.ATTACHMENT_ACCESS_DENIED)

                with native_service(database, port=first["port"]) as current:
                    service_pids.append(current["pid"])
                    verify_members(current["port"], bool(due))
                if due:
                    with native_service(database, port=first["port"], clock_offset=240) as released:
                        service_pids.append(released["pid"])
                        delivered = launch("due", released["port"])
                        assert delivered["message_ids"] == identifiers
                        verify_members(released["port"], False)
                assert len(set(pids)) == len(pids) and len(set(service_pids)) == len(service_pids)
            records.append({"case": case["label"], "passed": True, "count": case["count"],
                            "scheduled": bool(due), "client_pids": pids, "service_pids": service_pids})
            (evidence / "completed.json").write_text(json.dumps(records, indent=2), encoding="utf-8")
            print("[ok] native media batch", case["label"], flush=True)
    assert digest(binary) == binary_hash


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--qt-bin", type=Path, default=Path("C:/Qt/6.11.3/msvc2022_64/bin"))
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--skip-api", action="store_true")
    parser.add_argument("--native-case", action="append")
    parser.add_argument("--platform", choices=("offscreen", "windows"), default="offscreen")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    args = parser.parse_args()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    inputs = set(subprocess.check_output(["git", "ls-files"], cwd=ROOT, text=True).splitlines())
    inputs.add(Path(__file__).resolve().relative_to(ROOT).as_posix())
    frozen = {path: digest(ROOT / path) for path in sorted(inputs) if (ROOT / path).is_file()}
    records = []
    report = {"passed": False, "cases": records, "source_sha256": frozen,
              "boundary": "Same-agent real TCP/native integration with explicit fixtures;per-operation admission,per-message due;sampled boundary playback,all member bytes/metadata;no full-stage acceptance."}
    try:
        if not args.skip_api:
            api_checks(records)
        if args.binary:
            native_checks(args, records, evidence)
        assert records
        assert frozen == {path: digest(ROOT / path) for path in frozen}
        report["passed"] = True
    except BaseException as error:
        report["error"] = {"type": type(error).__name__, "message": str(error)}
        raise
    finally:
        (evidence / "proof.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print("Media batch checks passed:", len(records), flush=True)


if __name__ == "__main__":
    main()
