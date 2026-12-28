"""Run real native document-status controls against a disposable SQLite service."""
from __future__ import annotations

import argparse
from copy import deepcopy
from dataclasses import replace
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO))

from scripts._desktop_runtime import require_qt_core
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_emoji_status import publish_status_documents
from scripts.validate_emoji_status_effects import publish_effect_documents
from scripts.validate_emoji_status_collectibles import publish_collectible_documents
from server.server.app import ServerApplication
from server.server.services.emoji_status import EmojiStatusCatalogConfig


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), required=True)
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    parser.add_argument("--generic-effects", choices=("configured", "none"), default="configured")
    parser.add_argument("--collectibles", choices=("configured", "none"), default="none")
    parser.add_argument("--collectible-writes-only", action="store_true")
    args = parser.parse_args()
    assert args.binary.is_file()
    require_qt_core(args.qt_bin)
    output = args.evidence_dir.resolve()
    output.mkdir(parents=True, exist_ok=True)
    binary_hash = hashlib.sha256(args.binary.read_bytes()).hexdigest()
    with tempfile.TemporaryDirectory(prefix="native-document-status-", dir=REPO / "artifacts") as directory:
        root = Path(directory)
        storage = {"db_file": str(root / "service.sqlite"), "attachment_dir": str(root / "blobs")}
        config = EmojiStatusCatalogConfig(
            owner_user_id="u_bob", default_set_short_name="native_status_symbols",
            colored_set_short_name="native_status_symbols",
            generic_set_short_name="native_status_effects" if args.generic_effects == "configured" else "")
        app = ServerApplication(**storage, emoji_status_catalog=config)
        # Explicit entitlement fixture; all document writes use the real service.
        app.state.account_features["u_alice"] = {"premium": True, "preserved": "Owner preference"}
        app.state.account_features["u_bob"] = {"premium": True, "foreign": "Peer preference"}
        with local_server(app) as endpoint, Peer(endpoint) as publisher, Peer(endpoint) as reader:
            publisher.login("bob")
            reader.login("alice")
            items = publish_status_documents(publisher, reader, "native_document_status")
            curated = publish_status_documents(publisher, reader, "native_status_symbols", count=9,
                                               title="Default status symbols")
            effects = (publish_effect_documents(publisher, reader, "native_status_effects", count=1)
                       if args.generic_effects == "configured" else [])
            owned_inventory = []
            if args.collectibles == "configured":
                grants, _ = publish_collectible_documents(publisher, reader, "native_owned")
                grants = (replace(grants[0], model_id=curated[1]["id"]),
                          replace(grants[1], model_id=curated[1]["id"]),
                          replace(grants[2], model_id=(effects[0] if effects else curated[2])["id"]),
                          grants[3])
                app.emoji_status_collectibles.apply_grants(grants)
                owned_inventory, inventory_revision = app.emoji_status_collectibles.snapshot("u_alice")
                assert len(owned_inventory) == 3 and inventory_revision == 1
            app.state.save_runtime_state()
            original_update = app.emoji_status.update
            original_history_update = app.sticker_library.update
            original_save = app.state.save_runtime_state
            attempts: list[dict] = []
            history_attempts: list[dict] = []
            failed = False
            history_failed = False
            preset_failed = False
            context_custom_failed = False
            primary_failed = False

            def update(viewer: str, text: str, duration_seconds: int, revision: int, now_ms: int,
                       document_id: str = "", *, collectible_id: str = "") -> dict:
                entry = {"actor": viewer, "document_id": document_id, "collectible_id": collectible_id,
                         "duration": duration_seconds,
                         "revision": revision, "before": deepcopy(app.state.account_features[viewer])}
                attempts.append(entry)
                try:
                    result = original_update(viewer, text, duration_seconds, revision, now_ms,
                                             document_id=document_id, collectible_id=collectible_id)
                    entry["result"] = result
                    return result
                finally:
                    entry["after"] = deepcopy(app.state.account_features[viewer])

            def history_update(actor: str, scope: str, revision: int, identifier: str,
                               operation: str, enabled: bool) -> dict:
                if actor != "u_alice" or operation != "remove_recent":
                    return original_history_update(actor, scope, revision, identifier, operation, enabled)
                entry = {"id": identifier, "scope": scope, "revision": revision,
                         "before": deepcopy(app.state.account_features[actor])}
                history_attempts.append(entry)
                try:
                    result = original_history_update(actor, scope, revision, identifier, operation, enabled)
                    entry["result"] = result
                    return result
                finally:
                    entry["after"] = deepcopy(app.state.account_features[actor])
                    library = app.state.sticker_libraries.get(actor)
                    entry["after_library_revision"] = library.revision if library else 1

            def save() -> None:
                nonlocal failed, history_failed, preset_failed, context_custom_failed, primary_failed
                features = app.state.account_features["u_alice"]
                status = features.get("emoji_status_v2", {})
                if args.collectible_writes_only:
                    if status.get("collectible_id") and status.get("revision") == 1 and not failed:
                        failed = True
                        raise OSError("Collectible status could not be saved")
                    original_save()
                    return

                if status.get("document_id") and not failed:
                    failed = True
                    raise OSError("Owned native document persistence interruption")
                if (not status.get("document_id") and status.get("revision") == 4
                        and len(features.get("emoji_status_recent", [])) == 2 and not history_failed):
                    history_failed = True
                    raise OSError("Owned native recent removal persistence interruption")
                if status.get("document_id") and status.get("revision") == 5 and not preset_failed:
                    preset_failed = True
                    raise OSError("Owned native context preset persistence interruption")
                if status.get("document_id") and status.get("revision") == 17 and not primary_failed:
                    primary_failed = True
                    raise OSError("Owned primary direct persistence interruption")
                if status.get("document_id") and status.get("revision") == 9 and not context_custom_failed:
                    context_custom_failed = True
                    raise OSError("Owned native context Custom persistence interruption")
                original_save()

            app.emoji_status.update = update
            app.sticker_library.update = history_update
            app.state.save_runtime_state = save
            preferences = output / "Telegram-like"
            preferences.mkdir(exist_ok=True)
            (preferences / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
                encoding="utf-8",
            )
            env = os.environ.copy()
            if args.collectible_writes_only:
                assert args.collectibles == "configured" and args.generic_effects == "configured"
                env["TELEGRAM_TEST_COLLECTIBLE_WRITES"] = "1"
            else:
                env.pop("TELEGRAM_TEST_COLLECTIBLE_WRITES", None)
            env["XDG_CONFIG_HOME"] = str(root)
            env["APPDATA"] = str(root)
            env["LOCALAPPDATA"] = str(root)
            env["PATH"] = str(args.qt_bin.resolve()) + os.pathsep + env.get("PATH", "")
            env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins/platforms")
            env["QT_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins")
            screen = root / "screens.json"
            screen.write_text(json.dumps({"screens": [{"name": "Document status acceptance",
                "width": 1920 * args.scale, "height": 1080 * args.scale,
                "logicalDpi": 96, "logicalBaseDpi": 96, "dpr": 1}]}), encoding="utf-8")
            env["QT_QPA_PLATFORM"] = "offscreen:configfile=" + screen.relative_to(REPO).as_posix()
            env["QT_SCALE_FACTOR"] = str(args.scale)
            env.pop("QT_SCREEN_SCALE_FACTORS", None)
            command = [str(args.binary.resolve()), "--ui-emoji-status-documents-smoke",
                       "--host", "127.0.0.1", "--port", str(endpoint[1]),
                       "--user", "alice", "--password", "alice_pw", "--device", "document-status-native",
                       "--cache-file", "", "--smoke-save-dir", str(output)]
            started = time.monotonic()
            started_ns = time.time_ns()
            try:
                result = subprocess.run(command, cwd=REPO, env=env, text=True, capture_output=True, timeout=60)
            except subprocess.TimeoutExpired as expired:
                transcript = expired.stdout or ""
                if isinstance(transcript, bytes):
                    transcript = transcript.decode("utf-8", errors="replace")
                (output / "native-timeout.log").write_text(transcript, encoding="utf-8")
                (output / "attempts.json").write_text(json.dumps(attempts, indent=2), encoding="utf-8")
                (output / "history-attempts.json").write_text(json.dumps(history_attempts, indent=2), encoding="utf-8")
                print(transcript, end="")
                raise
            transcript = result.stdout + result.stderr
            elapsed = time.monotonic() - started
            (output / "native.log").write_text(transcript, encoding="utf-8")
            (output / "attempts.json").write_text(json.dumps(attempts, indent=2), encoding="utf-8")
            (output / "history-attempts.json").write_text(json.dumps(history_attempts, indent=2), encoding="utf-8")
            print(transcript, end="")
            (output / "process-result.json").write_text(json.dumps({
                "returncode": result.returncode, "elapsed_seconds": elapsed,
                "binary_sha256": binary_hash, "theme": args.theme, "scale": args.scale,
            }, indent=2) + "\n", encoding="utf-8")
            assert result.returncode == 0, "Actual native document workflow failed"
            if args.collectible_writes_only:
                assert result.returncode == 0, transcript
                assert "[owned-status] saved=3 shared-model=2 revision=8 recent=3 source-direct/context cancel/error/conflict/editor/retired/Clear passed" in transcript
                names = ["grid", "preview", "error", "saved-0", "saved-1", "saved-2", "recent", "conflict", "clear", "peer", "editor-draft", "editor-current"]
                images = ["collectible-status-" + name + "-host.png" for name in names]
                for name in images:
                    assert (output / name).is_file() and (output / name).stat().st_mtime_ns >= started_ns
                own = [entry for entry in attempts if entry["actor"] == "u_alice"]
                assert len(own) == 10 and failed and not history_attempts, own
                assert own[0]["before"] == own[0]["after"] and "result" not in own[0]
                assert [entry["result"]["revision"] for entry in own if "result" in entry] == [1, 2, 3, 4, 5, 6, 7, 8]
                assert own[5]["before"] == own[5]["after"] and "result" not in own[5]
                assert own[1]["result"]["document"] == own[2]["result"]["document"]
                assert own[1]["result"]["collectible"]["id"] != own[2]["result"]["collectible"]["id"]
                restored = ServerApplication(**storage, emoji_status_catalog=config)
                current = restored.emoji_status.get("u_alice", int(time.time() * 1000))
                recent = restored.emoji_status.catalog("u_alice", int(time.time() * 1000))["recent_statuses"]
                assert current["revision"] == 8 and "document" not in current and "collectible" not in current
                assert [item["collectible"]["id"] for item in recent] == [owned_inventory[index]["id"] for index in (2, 0, 1)]
                assert restored.state.account_features["u_alice"].get("emoji_status_recent", []) == []
                version = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", transcript)
                assert version and version.group(1) == version.group(2) == "6.11.3"
                proof = {"passed": True, "collectible_writes_only": True, "owned_collectibles": 3,
                    "final_revision": 8, "typed_recent": 3, "attempts": len(own), "rollback_and_conflict": True,
                    "reconstructed_sqlite": True, "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
                    "compiled_qt": version.group(1), "runtime_qt": version.group(2),
                    "process_timeout_seconds": 60, "process_elapsed_seconds": elapsed,
                    "theme": args.theme, "scale": args.scale, "images": images}
                (output / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
                print("[ok ] real native owned Save/current/typed Recent/peer/error/conflict/Clear/retired and SQLite reconstruction")
                return 0
            assert ("[status-flight] actual-origin source300ms parabolic-midpoint "
                    "target-retirement policy-no-motion-save passed") in transcript
            assert (f"[status-effects] generic={len(effects)} canonical seven-copies "
                    "live-custom22 set24 clear25 passed") in transcript
            if effects:
                assert "[status-effects-media] id=" + effects[0]["id"] in transcript
            required_images = ["document-status-picker", "document-status-draft", "document-status-save-error",
                               "document-status-recent", "document-status-peer-clear",
                               "document-status-peer-expired", "document-status-self-clear",
                               "document-status-recent-error", "document-status-recent-removed",
                               "document-status-recent-reopened"]
            required_images += ["document-status-preset-error", "document-status-context-custom",
                                "document-status-context-custom-error", "document-status-context-custom-saved"]
            required_images += [f"document-status-preset-{seconds}" for seconds in (3600, 28800, 86400, 604800)]
            required_images += [f"document-status-{owner}-{index}"
                                for owner in ("self", "peer") for index in range(3)]
            required_images += ["document-status-source-order", "document-status-source-live",
                                "document-status-source-current", "document-status-source-clear-14",
                                "document-status-source-clear-16"]
            required_images += ["document-status-primary-" + name for name in (
                "open", "set", "error", "saved", "clear-18", "preset", "custom-cancel",
                "custom", "custom-saved", "clear-21", "retired")]
            required_images += ["document-status-flight-start", "document-status-flight-midpoint"]
            required_images += ["document-status-effect-center", "document-status-effect-continuation",
                                "document-status-effect-live-custom", "document-status-effect-live-set",
                                "document-status-primary-clear-23", "document-status-primary-clear-25"]
            if owned_inventory:
                assert "[owned-collectibles] browse=3 shared-model=2 revision=1 writes=0" in transcript
                required_images += ["document-status-owned-collectibles", "document-status-owned-search",
                                    "document-status-owned-search-empty"]
            for name in required_images:
                image = output / (name + "-host.png")
                assert image.is_file() and image.stat().st_mtime_ns >= started_ns, image
            menu_image = output / "document-status-recent-menu.png"
            assert menu_image.is_file() and menu_image.stat().st_mtime_ns >= started_ns
            duration_menu_image = output / "document-status-duration-menu.png"
            assert duration_menu_image.is_file() and duration_menu_image.stat().st_mtime_ns >= started_ns
            version = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", transcript)
            assert version and version.group(1) == version.group(2) == "6.11.3"
            own = [entry for entry in attempts if entry["actor"] == "u_alice"]
            assert len(own) == 29 and failed and preset_failed and context_custom_failed and primary_failed, own
            assert len(own[:25]) == 25 and own[24]["result"]["revision"] == 21
            original = own[:5]
            assert original[0]["before"] == original[0]["after"] and "result" not in original[0]
            assert original[0]["document_id"] == original[1]["document_id"] == items[0]["id"]
            assert original[0]["revision"] == original[1]["revision"] == 0
            assert original[0]["duration"] == original[1]["duration"] == 7200
            assert [entry["result"]["revision"] for entry in original[1:]] == [1, 2, 3, 4]
            assert [entry["document_id"] for entry in original[1:4]] == [item["id"] for item in items]
            for index, revision in ((5, 4), (10, 8)):
                rejected, retried = own[index:index + 2]
                assert rejected["before"] == rejected["after"] and "result" not in rejected
                assert rejected["revision"] == retried["revision"] == revision
                assert rejected["document_id"] == retried["document_id"] == items[0]["id"]
                assert retried["result"]["revision"] == revision + 1
            presets = own[6:10]
            assert [entry["duration"] for entry in presets] == [3600, 28800, 86400, 604800]
            assert [entry["result"]["revision"] for entry in presets] == [5, 6, 7, 8]
            assert all(entry["document_id"] == items[0]["id"] for entry in presets)
            assert own[10]["duration"] == own[11]["duration"] == 7200
            assert own[12]["result"]["revision"] == 10 and own[12]["document_id"] == ""
            assert [entry["result"]["revision"] for entry in own[13:19]] == list(range(11, 17))
            assert own[15]["document_id"] == curated[0]["id"]
            assert own[16]["document_id"] == own[18]["document_id"] == ""
            primary = own[19:25]
            assert primary[0]["before"] == primary[0]["after"] and "result" not in primary[0]
            assert primary[0]["document_id"] == primary[1]["document_id"] == curated[1]["id"]
            assert primary[0]["revision"] == primary[1]["revision"] == 16
            assert [entry["duration"] for entry in primary] == [0, 0, 0, 3600, 7200, 0]
            assert [entry["result"]["revision"] for entry in primary[1:]] == [17, 18, 19, 20, 21]
            assert [entry["document_id"] for entry in primary[2:]] == [
                "", curated[2]["id"], curated[0]["id"], ""]
            assert own[24]["after"]["emoji_status_recent"] == [
                curated[0]["id"], curated[2]["id"], curated[1]["id"], items[0]["id"], items[1]["id"]]
            appended = own[25:]
            assert [entry["result"]["revision"] for entry in appended] == [22, 23, 24, 25]
            assert [entry["document_id"] for entry in appended] == [curated[4]["id"], "", curated[5]["id"], ""]
            assert [entry["duration"] for entry in appended] == [7200, 0, 0, 0]
            assert history_failed and len(history_attempts) == 4
            failed_history, retried_history = history_attempts[:2]
            assert failed_history["before"] == failed_history["after"] and "result" not in failed_history
            assert failed_history["id"] == retried_history["id"] == items[-1]["id"]
            assert failed_history["revision"] == retried_history["revision"] == 1
            assert failed_history["after_library_revision"] == 1
            assert retried_history["result"]["changed"] and retried_history["result"]["revision"] == 2
            assert retried_history["before"]["emoji_status_v2"] == retried_history["after"]["emoji_status_v2"]
            assert [entry["result"]["revision"] for entry in history_attempts[2:]] == [3, 4]
            assert all(entry["before"]["emoji_status_v2"] == entry["after"]["emoji_status_v2"]
                       for entry in history_attempts[2:])
        restored = ServerApplication(**storage, emoji_status_catalog=config)
        features = restored.state.account_features["u_alice"]
        assert features["emoji_status_v2"]["revision"] == 25
        assert not features["emoji_status_v2"].get("document_id")
        assert features["emoji_status_recent"] == [curated[5]["id"], curated[4]["id"],
                                                  curated[0]["id"], curated[2]["id"], curated[1]["id"],
                                                  items[0]["id"], items[1]["id"]]
        assert restored.emoji_status.catalog("u_alice", int(time.time() * 1000))["generic_effects"] == effects
        owned_restored, owned_revision = restored.emoji_status_collectibles.snapshot("u_alice")
        assert owned_restored == owned_inventory and owned_revision == (1 if owned_inventory else 0)
        if owned_inventory:
            peer_owned, peer_revision = restored.emoji_status_collectibles.snapshot("u_bob")
            assert len(peer_owned) == 1 and peer_revision == 1
            assert not {item["id"] for item in peer_owned} & {item["id"] for item in owned_inventory}
        library = restored.state.sticker_libraries.get("u_alice")
        assert library is not None and not library.recent_ids and library.revision == 4
        assert features["preserved"] == "Owner preference"
        assert restored.state.account_features["u_bob"]["foreign"] == "Peer preference"
    assert hashlib.sha256(args.binary.read_bytes()).hexdigest() == binary_hash
    (output / "proof.json").write_text(json.dumps({
        "passed": True, "binary_sha256": binary_hash, "theme": args.theme, "scale": args.scale,
        "compiled_qt": version.group(1), "runtime_qt": version.group(2),
        "process_timeout_seconds": 60, "process_elapsed_seconds": elapsed,
        "owner_failed_revision": 0, "owner_retry_revision": 1, "owner_clear_revision": 4,
        "recent_documents": 2, "history_failed_revision": 1, "history_retry_revision": 2,
        "preset_seconds": [3600, 28800, 86400, 604800], "preset_failed_revision": 4,
        "context_custom_failed_revision": 8, "context_custom_retry_revision": 9, "final_clear_revision": 10,
        "source_clear_revisions": [14, 16], "final_source_revision": 16,
        "source_default_documents": 9, "source_colored_cap": 7, "final_history_revision": 4,
        "source_artwork": "explicit real media fixture; production source artwork not accepted",
        "primary_failed_revision": 16, "primary_direct_revision": 17,
        "primary_clear_revisions": [18, 21], "primary_preset_revision": 19,
        "primary_custom_revision": 20, "primary_final_revision": 21, "primary_recent_documents": 5,
        "status_flight": "actual rendered origin; source300ms parabola; target retirement; disabled policy save",
        "effects_final_revision": 25, "effects_recent_documents": 7,
        "generic_effect_documents": len(effects), "generic_effect_mode": args.generic_effects,
        "generic_effect_document_id": effects[0]["id"] if effects else None,
        "owned_collectibles": len(owned_inventory), "owned_collectibles_mode": args.collectibles,
        "owned_collectibles_preview_only": False, "owned_collectibles_status_writes": 0,
        "effect_continuation": "actual canonical frame; real generic media; seven copies; live Custom/set; immediate Clear",
        "primary_custom_survives_actual_selector_destruction": True,
        "primary_actual_drawer_events_and_badge_geometry": True,
        "primary_retired_scope_writes": 0,
        "storage": "SQLite", "surface": "Windows offscreen",
        "peer_real_expiry_seconds": 3,
        "images": sorted([name + "-host.png" for name in required_images]
                         + [menu_image.name, duration_menu_image.name]),
    }, indent=2) + "\n", encoding="utf-8")
    print("[ok ] native legacy/source + actual anchored primary/direct retry/Clear/preset/independent Custom/guard; SQLite status21/history4")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
