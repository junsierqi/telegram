"""Exercise the actual owned CLI process and public factory, not a replacement server."""
from __future__ import annotations

import argparse
import base64
from collections.abc import Iterator
from contextlib import contextmanager
from dataclasses import asdict
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_notification_tones import audio_fixture, reject, upload
from scripts.validate_emoji_status import publish_status_documents
from scripts.validate_emoji_status_effects import publish_effect_documents
from scripts.validate_emoji_status_collectibles import original_bytes, publish_collectible_documents
from server.server.app import create_app
from server.server.notification_tones import NotificationToneLimits
from server.server.protocol import MessageType as T
from server.server.services.emoji_status import EmojiStatusCatalogConfig
from server.server.services.emoji_status_collectibles import read_collectible_grants


def catalog(peer: Peer) -> dict:
    result = peer.request(T.NOTIFICATION_TONES_LIST_REQUEST, {})
    assert result["type"] == "notification_tones_response", result["type"]
    return result["payload"]


def verify_factory(root: Path, decoder: str, content: bytes) -> None:
    original = create_app()
    assert original.notification_tones.list("u_alice")["limits"]["max_saved_count"] == 100
    assert not original.notification_tones.upload_available
    positional = create_app(str(root / "positional.json"), attachment_dir=str(root / "positional-blobs"))
    assert positional.notification_tones.list("u_alice")["upload_available"]
    print("[ok ] old default and positional factory behavior retained")

    options = {"state_file": str(root / "factory.json"), "attachment_dir": str(root / "factory-blobs"),
               "notification_audio_decoder": decoder,
               "notification_tone_limits": NotificationToneLimits(max_saved_count=1)}
    app = create_app(**options)
    with local_server(app) as address, Peer(address) as alice:
        alice.login("alice")
        assert catalog(alice)["limits"]["max_saved_count"] == 1
        first = upload(alice, content)
        assert first["catalog"]["revision"] == 1
        reject(alice, T.NOTIFICATION_TONE_UPLOAD_REQUEST, {
            "file_name": "different.mp3", "mime_type": "audio/mpeg",
            "content_b64": base64.b64encode(audio_fixture(440)).decode("ascii"),
        }, "notification_tone_limit")
        assert catalog(alice) == first["catalog"]
    restored = create_app(**options)
    assert restored.notification_tones.list("u_alice") == first["catalog"]
    assert restored.notification_tones.get("u_alice", first["tone"]["tone_id"])["content_b64"] \
        == base64.b64encode(content).decode("ascii")
    try:
        create_app(notification_tone_limits=NotificationToneLimits(max_saved_count=0))
    except ValueError as error:
        assert str(error) == "Invalid notification tone limits."
    else:
        raise AssertionError("Factory dropped invalid service limits")
    print("[ok ] explicit factory decoder and count limit reach real service, quota/reload/invalid limit")

    missing = create_app(attachment_dir=str(root / "missing-factory-blobs"),
                         notification_audio_decoder="owned-entrypoint-decoder-does-not-exist")
    assert not missing.notification_tones.list("u_alice")["upload_available"]
    print("[ok ] factory preserves explicitly unavailable decoder capability")


def cli_command(root: Path, storage: str, port: int = 0) -> list[str]:
    return [
        sys.executable, "-u", "-m", "server.main", "--tcp-server", "--host", "127.0.0.1",
        "--port", str(port), "--state-file", str(root / "state.json"),
        "--db-file", str(root / "state.sqlite3") if storage == "sqlite" else "",
        "--pg-dsn", "", "--attachment-dir", str(root / "blobs"),
        "--udp-port", "0", "--web-port", "0", "--metrics-port", "0",
        "--redis-url", "", "--redis-token", "", "--tls-cert-file", "", "--tls-key-file", "",
    ]


@contextmanager
def cli_server(root: Path, evidence: Path, name: str, storage: str, decoder: str | None,
               *, no_seed: bool = False,
               status_catalog: bool = False,
               generic_catalog: bool = False, collectibles_file: Path | None = None,
               collectibles_environment: bool = False, bots_file: Path | None = None,
               bots_environment: bool = False,
               environment_overrides: dict[str, str] | None = None,
               ) -> Iterator[tuple[subprocess.Popen, tuple[str, int]]]:
    command = cli_command(root, storage)
    if decoder is not None:
        command += ["--notification-audio-decoder", decoder]
    if no_seed:
        command.append("--no-seed-data")
    if status_catalog or generic_catalog:
        command += ["--emoji-status-catalog-owner-user-id", "u_bob"]
    if status_catalog:
        command += ["--emoji-status-default-set-short-name", "cli_status_source",
                    "--emoji-status-colored-set-short-name", "cli_status_source"]
    if generic_catalog:
        command += ["--emoji-status-generic-set-short-name", "cli_status_effects"]
    environment = {key: value for key, value in os.environ.items() if not key.startswith("TELEGRAM_")}
    if environment_overrides is not None:
        environment.update(environment_overrides)
    if collectibles_file is not None:
        if collectibles_environment:
            environment["TELEGRAM_EMOJI_STATUS_COLLECTIBLES_FILE"] = str(collectibles_file)
        else:
            command += ["--emoji-status-collectibles-file", str(collectibles_file)]
    if bots_file is not None:
        if bots_environment:
            environment["TELEGRAM_BUSINESS_BOTS_FILE"] = str(bots_file)
        else:
            command += ["--business-bots-file", str(bots_file)]
    log_path = evidence / (name + ".log")
    with log_path.open("wb") as log:
        child = subprocess.Popen(command, cwd=ROOT, env=environment, stdout=log, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + 15
            while True:
                assert child.poll() is None, f"CLI exited before listening; see {log_path.name}"
                assert time.monotonic() < deadline, f"CLI startup deadline exceeded; see {log_path.name}"
                marker = re.search(
                    r"^\[server\] listening on 127\.0\.0\.1:(\d+)$",
                    log_path.read_text(encoding="utf-8", errors="replace"), re.MULTILINE,
                )
                if marker:
                    port = int(marker.group(1))
                    assert 0 < port < 65536, "CLI did not report its actual assigned port"
                    try:
                        with socket.create_connection(("127.0.0.1", port), timeout=.2):
                            pass
                        break
                    except OSError:
                        pass
                time.sleep(.02)
            (evidence / (name + "-endpoint.json")).write_text(json.dumps({
                "pid": child.pid, "host": "127.0.0.1", "port": port,
                "requested_port": 0, "startup_deadline_seconds": 15, "log": log_path.name,
            }, indent=2) + "\n", encoding="utf-8")
            yield child, ("127.0.0.1", port)
        finally:
            if child.poll() is None:
                child.terminate()
                try:
                    child.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait(timeout=5)


def verify_cli_bind_failure(root: Path, evidence: Path) -> None:
    environment = {key: value for key, value in os.environ.items() if not key.startswith("TELEGRAM_")}
    log_path = evidence / "occupied-bind.log"
    with socket.socket() as occupied:
        occupied.bind(("127.0.0.1", 0))
        occupied.listen()
        command = cli_command(root, "json", occupied.getsockname()[1]) + ["--no-seed-data"]
        with log_path.open("wb") as log:
            result = subprocess.run(command, cwd=ROOT, env=environment, stdout=log,
                                    stderr=subprocess.STDOUT, timeout=15)
    assert result.returncode != 0, "CLI unexpectedly accepted an occupied listening port"
    assert "[server] listening on " not in log_path.read_text(encoding="utf-8"), \
        "Failed CLI bind announced readiness"
    print("[ok ] actual CLI occupied bind fails without a misleading listening marker")


def verify_cli_storage(root: Path, evidence: Path, storage: str, decoder: str, content: bytes) -> dict:
    root.mkdir()
    with cli_server(root, evidence, storage + "-first", storage, decoder) as (first_process, address):
        with Peer(address) as alice, Peer(address) as bob:
            alice.login("alice")
            bob.login("bob")
            before = catalog(alice)
            assert before["upload_available"] and before["revision"] == 0 and not before["tones"]
            first = upload(alice, content)
            identifier = first["tone"]["tone_id"]
            assert first["tone"]["sha256"] == hashlib.sha256(content).hexdigest()
            result = alice.request(T.NOTIFICATION_TONE_GET_REQUEST, {"tone_id": identifier})
            assert result["type"] == "notification_tone_response"
            assert base64.b64decode(result["payload"]["content_b64"], validate=True) == content
            reject(bob, T.NOTIFICATION_TONE_GET_REQUEST, {"tone_id": identifier}, "notification_tone_not_found")
            assert not catalog(bob)["tones"]
        first_pid = first_process.pid
    with cli_server(root, evidence, storage + "-restart", storage, decoder) as (second_process, address):
        assert second_process.pid != first_pid and first_process.poll() is not None
        with Peer(address) as alice:
            alice.login("alice")
            assert catalog(alice) == first["catalog"]
            fetched = alice.request(T.NOTIFICATION_TONE_GET_REQUEST, {"tone_id": identifier})
            assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == content
            deleted = alice.request(T.NOTIFICATION_TONE_DELETE_REQUEST, {"tone_id": identifier})
            assert deleted["type"] == "notification_tones_response"
            assert catalog(alice)["revision"] == 2 and not catalog(alice)["tones"]
        second_pid = second_process.pid
    print(f"[ok ] actual CLI {storage} upload/read/ACL/PID {first_pid}->{second_pid}/reload/delete")
    return {"first_pid": first_pid, "second_pid": second_pid, "bytes_sha256": hashlib.sha256(content).hexdigest()}


def verify_cli_status_source(root: Path, evidence: Path, storage: str) -> dict:
    root.mkdir()
    with cli_server(root, evidence, storage + "-source-first", storage, None,
                    status_catalog=True) as (first, address):
        with Peer(address) as alice, Peer(address) as bob:
            alice.login("alice")
            bob.login("bob")
            empty = alice.request(T.EMOJI_STATUS_CATALOG_REQUEST, {})
            assert empty["type"] == "emoji_status_catalog_response", empty
            assert not empty["payload"]["default"] and not empty["payload"]["colored"]
            items = publish_status_documents(bob, alice, "cli_status_source", count=9,
                                             title="CLI status source")
            selected = alice.request(T.EMOJI_STATUS_CATALOG_REQUEST, {})["payload"]
            assert selected["default"] == selected["colored"] == items
            assert not selected["recent"] and selected["current_item"] is None
        first_pid = first.pid
    with cli_server(root, evidence, storage + "-source-restart", storage, None,
                    status_catalog=True) as (second, address), Peer(address) as alice:
        assert first.poll() is not None and first_pid != second.pid
        alice.login("alice")
        assert alice.request(T.EMOJI_STATUS_CATALOG_REQUEST, {})["payload"] == selected
        second_pid = second.pid
    config = EmojiStatusCatalogConfig(owner_user_id="u_bob", default_set_short_name="cli_status_source",
                                    colored_set_short_name="cli_status_source")
    factory = create_app(state_file=str(root / "state.json"),
                         db_file=str(root / "state.sqlite3") if storage == "sqlite" else None,
                         attachment_dir=str(root / "blobs"), emoji_status_catalog=config)
    assert factory.emoji_status.catalog("u_alice", int(time.time() * 1000)) == selected
    default_factory = create_app(state_file=str(root / "state.json"),
                                 db_file=str(root / "state.sqlite3") if storage == "sqlite" else None,
                                 attachment_dir=str(root / "blobs"))
    assert not default_factory.emoji_status.catalog("u_alice", int(time.time() * 1000))["default"]
    print(f"[ok ] actual CLI {storage} three trusted status flags/factory/source order/PID restart")
    return {"first_pid": first_pid, "second_pid": second_pid, "real_documents": len(items)}


def verify_cli_generic_source(root: Path, evidence: Path, storage: str) -> dict:
    root.mkdir()
    with cli_server(root, evidence, storage + "-generic-first", storage, None,
                    generic_catalog=True) as (first, address), Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        assert not alice.request(T.EMOJI_STATUS_CATALOG_REQUEST, {})["payload"]["generic_effects"]
        items = publish_effect_documents(bob, alice, "cli_status_effects")
        selected = alice.request(T.EMOJI_STATUS_CATALOG_REQUEST, {})["payload"]
        assert selected["generic_effects"] == items
        assert not selected["default"] and not selected["colored"] and not selected["recent"]
        first_pid = first.pid
    with cli_server(root, evidence, storage + "-generic-restart", storage, None,
                    generic_catalog=True) as (second, address), Peer(address) as alice:
        assert first.poll() is not None and first_pid != second.pid
        alice.login("alice")
        assert alice.request(T.EMOJI_STATUS_CATALOG_REQUEST, {})["payload"] == selected
        second_pid = second.pid
    config = EmojiStatusCatalogConfig(owner_user_id="u_bob", generic_set_short_name="cli_status_effects")
    factory = create_app(state_file=str(root / "state.json"),
                         db_file=str(root / "state.sqlite3") if storage == "sqlite" else None,
                         attachment_dir=str(root / "blobs"), emoji_status_catalog=config)
    assert factory.emoji_status.catalog("u_alice", int(time.time() * 1000)) == selected
    print(f"[ok ] actual CLI {storage} trusted generic flag/factory/real three-format metadata/PID restart")
    return {"first_pid": first_pid, "second_pid": second_pid, "real_documents": len(items)}


def verify_cli_collectibles(root: Path, evidence: Path, storage: str) -> dict:
    root.mkdir()
    with cli_server(root, evidence, "collectibles-" + storage + "-seed", storage, None) as (seed, address):
        with Peer(address) as alice, Peer(address) as bob:
            alice.login("alice")
            bob.login("bob")
            grants, media = publish_collectible_documents(bob, alice, "cli_owned")
            empty = alice.request(T.EMOJI_STATUS_CATALOG_REQUEST, {})
            assert empty["type"] == "emoji_status_catalog_response" and not empty["payload"]["collectibles"]
        seed_pid = seed.pid
    grant_file = root / "grants.json"
    grant_file.write_text(json.dumps({"version": 1, "grants": [asdict(item) for item in grants]}), encoding="utf-8")
    with cli_server(root, evidence, "collectibles-" + storage + "-flag", storage, None,
                    collectibles_file=grant_file) as (first, address):
        with Peer(address) as alice, Peer(address) as bob:
            alice.login("alice")
            bob.login("bob")
            selected = alice.request(T.EMOJI_STATUS_CATALOG_REQUEST, {})["payload"]
            peer = bob.request(T.EMOJI_STATUS_CATALOG_REQUEST, {})["payload"]
            assert len(selected["collectibles"]) == 3 and selected["collectibles_revision"] == 1
            assert len(peer["collectibles"]) == 1 and peer["collectibles_revision"] == 1
            assert selected["collectibles"][0]["model"] == selected["collectibles"][1]["model"]
            assert selected["status"]["revision"] == empty["payload"]["status"]["revision"]
            for item in selected["collectibles"]:
                for asset in (item["model"], item["pattern"]):
                    fetched = alice.request(T.ATTACHMENT_FETCH_REQUEST, {"attachment_id": asset["id"]})
                    assert fetched["type"] == "attachment_fetch_response", fetched
                    assert base64.b64decode(fetched["payload"]["content_b64"]) == original_bytes(asset)
        first_pid = first.pid
    with cli_server(root, evidence, "collectibles-" + storage + "-environment", storage, None,
                    collectibles_file=grant_file, collectibles_environment=True) as (second, address):
        assert second.pid != first_pid and first.poll() is not None and seed.poll() is not None
        with Peer(address) as alice, Peer(address) as bob:
            alice.login("alice")
            bob.login("bob")
            assert alice.request(T.EMOJI_STATUS_CATALOG_REQUEST, {})["payload"] == selected
            assert bob.request(T.EMOJI_STATUS_CATALOG_REQUEST, {})["payload"] == peer
        second_pid = second.pid
    factory = create_app(state_file=str(root / "state.json"),
                         db_file=str(root / "state.sqlite3") if storage == "sqlite" else None,
                         attachment_dir=str(root / "blobs"),
                         emoji_status_collectible_grants=read_collectible_grants(grant_file))
    assert factory.emoji_status.catalog("u_alice", int(time.time() * 1000)) == selected
    invalid = root / "invalid-grants.json"
    invalid.write_text(json.dumps({"version": 1, "grants": [{**asdict(grants[0]), "center_color": True}]}))
    environment = {key: value for key, value in os.environ.items() if not key.startswith("TELEGRAM_")}
    failed = subprocess.run([sys.executable, "-m", "server.main", "--emoji-status-collectibles-file", str(invalid),
        "--udp-port", "0", "--web-port", "0", "--metrics-port", "0", "--redis-url", "", "--redis-token", "",
        "--state-file", str(root / "invalid-state.json"), "--db-file", "", "--pg-dsn", ""],
        cwd=ROOT, env=environment, capture_output=True, text=True, timeout=15)
    (evidence / ("collectibles-" + storage + "-invalid.log")).write_text(failed.stdout + failed.stderr)
    assert failed.returncode == 2 and "Collectible colors" in failed.stderr
    print(f"[ok ] actual CLI {storage} owned file/env/factory, private real media, idempotent PID restart and invalid input")
    return {"seed_pid": seed_pid, "first_pid": first_pid, "second_pid": second_pid,
            "real_documents": len(media), "owned": 3, "peer": 1, "revision": 1, "invalid_exit": 2}


def verify_cli_business_bots(root: Path, evidence: Path, storage: str) -> dict:
    from server.server.services.business_bots import (
        BusinessBotRegistration, read_business_bot_registrations,
    )

    root.mkdir()
    registrations = (BusinessBotRegistration("u_bob", "u_alice"),)
    source = root / "business-bots.json"
    source.write_text(json.dumps({"version": 1, "registrations": [asdict(item) for item in registrations]}))
    pids = []
    for environment_mode in (False, True):
        with cli_server(root, evidence, f"bots-{storage}-{environment_mode}", storage, None,
                        bots_file=source, bots_environment=environment_mode) as (child, address):
            with Peer(address) as alice:
                alice.login("alice")
                settings = alice.request(T.BUSINESS_BOTS_GET_REQUEST, {})
                assert settings["type"] == "business_bots_response"
                assert settings["payload"]["execution_available"] is False
                lookup = alice.request(T.BUSINESS_BOTS_LOOKUP_REQUEST, {"query": "bob"})
                assert lookup["type"] == "business_bots_lookup_response", lookup
                bots = lookup["payload"]["bots"]
                assert len(bots) == 1 and bots[0]["id"] == "u_bob" and bots[0]["own_result"]
                pids.append(child.pid)
    assert len(set(pids)) == 2
    factory = create_app(state_file=str(root / "state.json"),
                         db_file=str(root / "state.sqlite3") if storage == "sqlite" else None,
                         attachment_dir=str(root / "blobs"),
                         business_bot_registrations=read_business_bot_registrations(source))
    assert factory.business_bots.lookup("u_alice", "bob")["bots"] == bots
    invalid = root / "invalid-bots.json"
    invalid.write_text(json.dumps({"version": 1, "registrations": [{"user_id": "u_bob", "supports_business": 1}]}))
    environment = {key: value for key, value in os.environ.items() if not key.startswith("TELEGRAM_")}
    failed = subprocess.run([sys.executable, "-m", "server.main", "--business-bots-file", str(invalid),
        "--udp-port", "0", "--web-port", "0", "--metrics-port", "0", "--redis-url", "", "--redis-token", "",
        "--state-file", str(root / "invalid-state.json"), "--db-file", "", "--pg-dsn", ""],
        cwd=ROOT, env=environment, capture_output=True, text=True, timeout=15)
    (evidence / ("bots-" + storage + "-invalid.log")).write_text(failed.stdout + failed.stderr)
    assert failed.returncode == 2 and "business bot registrations" in failed.stderr.lower()
    print(f"[ok ] actual CLI {storage} bot registry flag/env, PID restart, factory and invalid input")
    return {"pids": pids, "factory_lookup": True, "invalid_exit": 2}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", required=True, type=Path)
    args = parser.parse_args()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    decoder = shutil.which("ffmpeg")
    assert decoder, "Real entrypoint validation requires FFmpeg"
    content = (ROOT / "scripts/fixtures/notification-tone-short.mp3").read_bytes()
    with tempfile.TemporaryDirectory(prefix="owned-real-service-entrypoint-") as temporary:
        root = Path(temporary)
        verify_cli_bind_failure(root / "occupied", evidence)
        verify_factory(root, decoder, content)
        cases = {storage: verify_cli_storage(root / storage, evidence, storage, decoder, content)
                 for storage in ("json", "sqlite")}
        with cli_server(root / "missing", evidence, "missing-decoder", "json",
                        "owned-entrypoint-decoder-does-not-exist") as (_, address), Peer(address) as alice:
            alice.login("alice")
            before = catalog(alice)
            assert not before["upload_available"] and not before["tones"]
            reject(alice, T.NOTIFICATION_TONE_UPLOAD_REQUEST, {
                "file_name": "owned.mp3", "mime_type": "audio/mpeg",
                "content_b64": base64.b64encode(content).decode("ascii"),
            }, "notification_tone_unavailable")
            assert catalog(alice) == before
        print("[ok ] actual CLI explicitly missing decoder starts and denies upload without mutation")
        with cli_server(root / "empty", evidence, "no-seed-default", "json", None, no_seed=True) as (_, address):
            with Peer(address) as stranger:
                denied = stranger.request(T.NOTIFICATION_TONES_LIST_REQUEST, {})
                assert denied["type"] == "error"
        print("[ok ] actual CLI default decoder and no-seed mode listen; unauthenticated request rejected")
        source_cases = {storage: verify_cli_status_source(root / ("source-" + storage), evidence, storage)
                        for storage in ("json", "sqlite")}
        generic_cases = {storage: verify_cli_generic_source(root / ("generic-" + storage), evidence, storage)
                         for storage in ("json", "sqlite")}
        collectible_cases = {storage: verify_cli_collectibles(root / ("collectibles-" + storage), evidence, storage)
                             for storage in ("json", "sqlite")}
        bots_cases = {storage: verify_cli_business_bots(root / ("bots-" + storage), evidence, storage)
                      for storage in ("json", "sqlite")}
    (evidence / "proof.json").write_text(json.dumps({"passed": True, "cli_storage": cases,
        "factory_defaults_and_explicit_limits": True, "missing_decoder": True,
        "no_seed_default_decoder": True, "startup_deadline_seconds": 15,
        "occupied_bind_no_ready_marker": True, "actual_assigned_cli_endpoints": True,
        "socket_deadline_seconds": 5, "owned_processes_only": True,
        "status_source": source_cases, "generic_source": generic_cases,
        "collectible_source": collectible_cases, "business_bot_source": bots_cases}, indent=2) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
