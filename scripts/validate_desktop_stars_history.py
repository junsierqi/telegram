"""Actual Stars pages/receipts against an owned durable service and explicit rows."""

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

from scripts.validate_connection_resume import local_server
from scripts.validate_contact_batch import seed_users
from scripts.validate_stars_history import fixture_records, install_fixture
from server.server.app import ServerApplication


def verify(binary: Path, qt_bin: Path, evidence: Path, storage: Path, theme: str,
           expected_qt: str) -> None:
    evidence.mkdir(parents=True, exist_ok=False)
    app = ServerApplication(db_file=str(storage))
    seed_users(app)
    app.state.account_features.setdefault("u_alice", {}).update(premium=True, stars_balance=72)
    records = fixture_records()
    install_fixture(app, "u_alice", records)
    before_balance = app.state.account_features["u_alice"]["stars_balance"]
    preferences = evidence / "Telegram-like"
    preferences.mkdir()
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
        encoding="utf-8",
    )
    original_history = app.stars_history.history
    original_receipt = app.stars_history.receipt
    first_history = threading.Event()
    held_receipt = threading.Event()
    release_receipt = threading.Event()
    stop = threading.Event()
    failures: list[str] = []
    first_lock = threading.Lock()
    read_counts = {"history": 0, "receipt": 0}

    def delayed_history(*args, **kwargs):
        with first_lock:
            read_counts["history"] += 1
            delay = not first_history.is_set()
            first_history.set()
        if delay:
            (evidence / "history-entered.marker").write_text("entered", encoding="utf-8")
            # Explicit local response-delay fixture: GUI heartbeats must run
            # between these markers, not merely before or after a blocking call.
            time.sleep(0.5)
            (evidence / "history-released.marker").write_text("released", encoding="utf-8")
        return original_history(*args, **kwargs)

    def delayed_receipt(*args, **kwargs):
        with first_lock:
            read_counts["receipt"] += 1
        if held_receipt.is_set():
            (evidence / "receipt-entered.marker").write_text("entered", encoding="utf-8")
            if not release_receipt.wait(6):
                raise AssertionError("Owned delayed receipt was not released")
            result = original_receipt(*args, **kwargs)
            (evidence / "receipt-delivered.marker").write_text("delivered", encoding="utf-8")
            return result
        return original_receipt(*args, **kwargs)

    app.stars_history.history = delayed_history
    app.stars_history.receipt = delayed_receipt

    def control() -> None:
        for action in ("change-receipt", "hold-receipt", "release-receipt"):
            request = evidence / (action + ".request")
            while not stop.wait(0.01):
                try:
                    if request.exists() and request.read_text(encoding="utf-8") == "requested":
                        break
                except PermissionError:
                    continue
            if stop.is_set():
                return
            result = "ok"
            try:
                if action == "change-receipt":
                    changed = deepcopy(records)
                    next(row for row in changed if row["id"] == "stored-max")["title"] = "Changed stored receipt"
                    install_fixture(app, "u_alice", changed, revision=2)
                elif action == "hold-receipt":
                    held_receipt.set()
                else:
                    release_receipt.set()
            except (AssertionError, OSError, ValueError, KeyError, StopIteration) as error:
                failures.append(type(error).__name__)
                result = "error"
            temporary = evidence / (action + ".result.tmp")
            temporary.write_text(result, encoding="utf-8")
            temporary.replace(evidence / (action + ".result"))

    worker = threading.Thread(target=control)
    worker.start()
    environment = dict(os.environ)
    environment.setdefault("QT_QPA_PLATFORM", "offscreen")
    environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    environment["QT_ENABLE_HIGHDPI_SCALING"] = "0"
    environment["QT_FONT_DPI"] = "96"
    try:
        with local_server(app) as address:
            command = [str(binary.resolve()), "--ui-stars-history-smoke", "--host", address[0],
                       "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                       "--device", "stars-history-native", "--cache-file", "",
                       "--smoke-save-dir", str(evidence.resolve())]
            try:
                result = subprocess.run(command, env=environment, capture_output=True, text=True,
                                        encoding="utf-8", errors="replace", timeout=90, check=False)
                output = result.stdout + result.stderr
                (evidence / "desktop.log").write_text(output, encoding="utf-8")
                assert result.returncode == 0, output[-3500:]
                assert f"[qt-version] compile={expected_qt} runtime={expected_qt}" in output
            except subprocess.TimeoutExpired as error:
                output = "".join(value.decode("utf-8", errors="replace") if isinstance(value, bytes)
                                 else value or "" for value in (error.stdout, error.stderr))
                (evidence / "desktop-timeout.log").write_text(output, encoding="utf-8")
                raise
            finally:
                stop.set()
                release_receipt.set()
                worker.join(timeout=10)
            assert not worker.is_alive() and not failures, failures
            assert read_counts["history"] >= 7 and read_counts["receipt"] >= 5
            for name in ("history-first100", "history-incoming", "history-outgoing",
                         "receipt-exact64", "receipt-changed"):
                assert (evidence / (name + ".png")).stat().st_size > 0
            assert (evidence / "receipt-delivered.marker").exists()
            assert app.state.account_features["u_alice"]["stars_balance"] == before_balance
        reloaded = ServerApplication(db_file=str(storage))
        stored = reloaded.state.account_features["u_alice"]["stars_history"]
        assert stored["revision"] == 2 and len(stored["entries"]) == 125
        assert reloaded.state.account_features["u_alice"]["stars_balance"] == before_balance
        (evidence / "verification.json").write_text(json.dumps({
            "passed": True, "qt_version": expected_qt, "theme": theme,
            "real_tcp_owner_reads": True, "read_counts": read_counts,
            "native_cpp_assertions_passed": True, "delayed_gui_heartbeat": True,
            "exact64_receipt_unclipped": True, "filters_and_paging": True,
            "fresh_copy_and_url_dispatch": True, "browser_launch_intercepted_fixture": True,
            "stale_receipt_no_copy": True, "late_account_reply_discarded": True,
            "durable_reload": True, "balance_unchanged": True,
            "nonempty_records_are_test_fixtures": True, "payment_ingestion_verified": False,
            "physical_ui_verified": False, "stages_complete": False,
        }, indent=2), encoding="utf-8")
        print("[ok] real Stars owner pages/filters/receipt/exact64, responsive delayed GUI/fresh actions/stale scope/reload")
    finally:
        stop.set()
        release_receipt.set()
        worker.join(timeout=10)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--expected-qt-version", default="6.11.3")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="desktop-stars-owned-") as directory:
        verify(args.binary, args.qt_bin, args.evidence_dir, Path(directory) / "service.sqlite3",
               args.theme, args.expected_qt_version)


if __name__ == "__main__":
    main()
