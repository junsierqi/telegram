"""Verify actual authenticated Story album collection order and durable rollback."""
from __future__ import annotations

import argparse
import base64
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_stories import png
from scripts.validate_story_albums import verify_presence
from scripts.validate_story_management import request
from scripts.validate_server_entrypoint import cli_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T


def albums(peer: Peer, owner: str = "") -> dict:
    return request(peer, T.STORY_ALBUMS_REQUEST, {"owner_user_id": owner}, "story_albums_response")


def reorder(peer: Peer, current: dict, ids: list[str]) -> dict:
    return request(peer, T.STORY_ALBUMS_REORDER_REQUEST,
                   {"revision": current["revision"], "album_ids": ids}, "story_albums_response")


def verify_component(storage: dict, media: Path) -> dict:
    app = ServerApplication(**storage, attachment_dir=str(media))
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as second:
        alice.login("alice")
        bob.login("bob")
        second.login("alice")
        initial = albums(alice)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned no-op sentinel")) as save:
            assert reorder(alice, initial, []) == initial
            save.assert_not_called()
        public = {"caption": "Album order fixture", "content_b64": base64.b64encode(png()).decode("ascii"),
                  "audience": "public", "on_profile": True}
        own = [request(alice, T.STORY_PUBLISH_REQUEST, public, "story_updated")["story_id"] for _ in range(2)]
        private = request(alice, T.STORY_PUBLISH_REQUEST,
                          {**public, "audience": "only_me", "on_profile": False}, "story_updated")["story_id"]
        current = initial
        members = [own[::-1], [private], []]
        for index, ids in enumerate(members):
            current = request(alice, T.STORY_ALBUM_MUTATE_REQUEST, {
                "operation": "create", "revision": current["revision"],
                "title": ["Reverse", "Private", "Empty"][index], "story_ids": ids,
            }, "story_albums_response")
        assert current["can_edit"] and current["can_reorder"] and current["revision"] == 3
        original = [row["album_id"] for row in current["albums"]]
        desired = original[::-1]
        outsider = albums(bob, "u_alice")
        assert not outsider["can_edit"] and not outsider["can_reorder"] and outsider["revision"] == 0
        assert [row["album_id"] for row in outsider["albums"]] == original[:1]
        assert [row["story_id"] for row in outsider["albums"][0]["stories"]] == own[::-1]
        for ids in (original[:-1], [original[0]] * 3, original + ["album_" + "f" * 32],
                    "all", [None], {"all": original}):
            error(alice, T.STORY_ALBUMS_REORDER_REQUEST,
                  {"revision": 3, "album_ids": ids}, "invalid_input_payload")
        for revision in (True, -1, "3", 3.5):
            error(alice, T.STORY_ALBUMS_REORDER_REQUEST,
                  {"revision": revision, "album_ids": desired}, "invalid_input_payload")
        error(bob, T.STORY_ALBUMS_REORDER_REQUEST,
              {"owner_user_id": "u_alice", "revision": 3, "album_ids": desired}, "invalid_input_payload")
        assert albums(alice) == current
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned reorder save failure")):
            error(alice, T.STORY_ALBUMS_REORDER_REQUEST,
                  {"revision": 3, "album_ids": desired}, "unknown")
        assert albums(alice) == current
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned no-op sentinel")) as save:
            assert reorder(alice, current, original) == current
            save.assert_not_called()
        changed = reorder(alice, current, desired)
        assert changed["revision"] == 4
        assert changed["albums"] == current["albums"][::-1]
        error(second, T.STORY_ALBUMS_REORDER_REQUEST,
              {"revision": 3, "album_ids": original}, "story_album_conflict")
        assert albums(second) == changed
        assert albums(bob, "u_alice")["albums"] == outsider["albums"]
    restored = ServerApplication(**storage, attachment_dir=str(media))
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert albums(alice) == changed
    return dict(passed=True, revision=4, order=desired, original_members_preserved=True,
                exact_permutation=True, foreign_isolation=True, no_op_did_not_save=True,
                rollback=True, stale_second_session=True, restart=True)


def verify_cli(root: Path, evidence: Path, kind: str) -> dict:
    root.mkdir()
    expected = None
    pids = []
    for index in range(2):
        with cli_server(root, evidence, kind + "-album-" + str(index), kind, None) as (process, endpoint):
            pids.append(process.pid)
            with Peer(endpoint) as alice:
                alice.login("alice")
                current = albums(alice)
                if expected is not None:
                    assert current == expected
                else:
                    for title in ("First", "Second", "Third"):
                        current = request(alice, T.STORY_ALBUM_MUTATE_REQUEST,
                            {"operation": "create", "revision": current["revision"],
                             "title": title, "story_ids": []}, "story_albums_response")
                    expected = reorder(alice, current, [row["album_id"] for row in current["albums"]][::-1])
        assert process.poll() is not None
    assert len(set(pids)) == 2
    return dict(passed=True, storage=kind, owned_pids=pids, all_owned_processes_stopped=True,
                public_cli_reorder_survived_replacement=True)


def verify_sdk_metadata(binary: Path, root: Path, evidence: Path) -> dict:
    """Named response fixtures use the actual client against an owned real service."""
    rows = []
    photo = root / "metadata-photo.png"
    photo.write_bytes(png())
    for label, present, value in (("absent", False, None), ("false", True, False),
            ("null", True, None), ("integer", True, 1), ("string", True, "true"),
            ("array", True, []), ("object", True, {})):
        app = ServerApplication(db_file=str(root / ("metadata-" + label + ".sqlite")),
            attachment_dir=str(root / ("metadata-media-" + label)))
        original = app.dispatch
        observed = []

        def dispatch(message: dict, **kwargs) -> dict:
            response = original(message, **kwargs)
            if (message.get("type") == T.STORY_ALBUMS_REQUEST.value
                    and response.get("type") == T.STORY_ALBUMS_RESPONSE.value):
                payload = response["payload"]
                assert payload["has_own_stories"] is True
                observed.append(True)
                if present:
                    payload["has_own_stories"] = value
                else:
                    del payload["has_own_stories"]
            return response

        app.dispatch = dispatch
        mode = "metadata-compatible" if label in ("absent", "false") else "metadata-malformed"
        command = [str(binary.resolve()), "", "", str(photo), mode]
        with local_server(app) as endpoint:
            command[1:3] = [endpoint[0], str(endpoint[1])]
            result = subprocess.run(command, capture_output=True, text=True, timeout=60)
        log = evidence / ("sdk-metadata-" + label + ".log")
        with log.open("x", encoding="utf-8") as stream:
            stream.write(result.stdout + result.stderr)
        assert result.returncode == 0, result.stdout + result.stderr
        assert observed == [True]
        rows.append(dict(fixture=label, mode=mode, returncode=result.returncode, log=str(log),
            original_real_service_presence=True, fixture_only=True))
    return dict(passed=True, validation_type="fixture-only", compiled_core=True, cases=rows,
        boundary="Only the named response metadata is omitted/replaced after real authenticated publication. These malformed/legacy response fixtures are not real production service behavior.")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--pg-dsn")
    parser.add_argument("--binary", type=Path, help="Actual Qt-free story_albums_test")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="story-album-reorder-") as temporary:
        root = Path(temporary)
        evidence = args.evidence_dir.resolve() if args.evidence_dir else root / "evidence"
        evidence.mkdir(parents=True, exist_ok=True)
        results = {}
        for kind in ("json", "sqlite"):
            results[kind] = verify_component(
                {"state_file" if kind == "json" else "db_file": str(root / ("component." + kind))},
                root / ("media-" + kind))
            results[kind]["cli"] = verify_cli(root / ("cli-" + kind), evidence, kind)
            results[kind]["presence"] = verify_presence(
                {"state_file" if kind == "json" else "db_file": str(root / ("presence." + kind))},
                root / ("presence-media-" + kind))
            print("[ok] actual TCP " + kind + " album permutation/revision/rollback/CLI restart", flush=True)
        if args.pg_dsn:
            from scripts.validate_message_send_idempotency import disposable_pg_schema

            with disposable_pg_schema(args.pg_dsn) as dsn:
                results["postgres"] = verify_component({"pg_dsn": dsn}, root / "media-postgres")
            with disposable_pg_schema(args.pg_dsn) as presence_dsn:
                results["postgres_presence"] = verify_presence(
                    {"pg_dsn": presence_dsn}, root / "presence-media-postgres")
            print("[ok] physical PostgreSQL album order and reload; owned schema cleaned", flush=True)
        if args.binary:
            # This is a separate real client process, with no Qt dependency.
            app = ServerApplication(db_file=str(root / "sdk.sqlite"), attachment_dir=str(root / "sdk-media"))
            photo = root / "photo.png"
            photo.write_bytes(png())
            with local_server(app) as endpoint:
                result = subprocess.run([str(args.binary.resolve()), endpoint[0], str(endpoint[1]), str(photo)],
                    capture_output=True, text=True, timeout=60)
            (evidence / "sdk.log").write_text(result.stdout + result.stderr, encoding="utf-8")
            assert result.returncode == 0, result.stdout + result.stderr
            results["sdk"] = dict(passed=True, returncode=result.returncode)
            results["metadata_decode"] = verify_sdk_metadata(args.binary, root, evidence)
        (evidence / "verification.json").write_text(json.dumps(dict(passed=True, results=results,
            physical_postgresql=bool(args.pg_dsn), compiled_core=bool(args.binary),
            boundary="Actual service/durable/CLI and optional compiled Core only; native UI, hosted platforms and whole stages require separate evidence."), indent=2) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
