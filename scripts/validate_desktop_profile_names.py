"""Actual desktop owner name-part editing against the Python service."""
from __future__ import annotations

import argparse
from contextlib import closing
import hashlib
import json
import os
import sqlite3
from pathlib import Path
import subprocess
import sys
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import local_server
from server.server.app import ServerApplication


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=Path("C:/Qt/6.11.3/msvc2022_64/bin"))
    parser.add_argument(
        "--restore-state", type=Path,
        help="Copy an existing owned service database before desktop launch",
    )
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--case", choices=("normal", "save-failure", "load-failure", "wrong-owner", "legacy"), default="normal")
    parser.add_argument("--scale", choices=("1", "2"), default="1")
    args = parser.parse_args()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    database = evidence / "service.sqlite3"
    restored_sha256 = None
    if args.restore_state:
        if args.case != "normal" or not args.restore_state.is_file():
            parser.error("--restore-state requires a normal case and an existing SQLite file")
        source = args.restore_state.resolve()
        restored_sha256 = hashlib.sha256(source.read_bytes()).hexdigest()
        with closing(sqlite3.connect(source.as_uri() + "?mode=ro", uri=True)) as previous:
            with closing(sqlite3.connect(database)) as restored:
                previous.backup(restored)
    app = ServerApplication(db_file=str(database))
    dispatch = app.dispatch
    trace = []
    reads = 0
    fault_seen = False
    initial = app.state.users["u_alice"]
    if args.restore_state:
        assert initial.first_name is not None, "The restart fixture has no canonical name parts"
    initial_parts = (initial.first_name, initial.last_name)
    initial_first = initial.first_name if initial.first_name is not None else initial.public_display_name
    initial_last = initial.last_name if initial.last_name is not None else ""
    (evidence / "profile-name-case.json").write_text(
        json.dumps({
            "case": args.case,
            "initial_first_name": initial_first,
            "initial_last_name": initial_last,
        }), encoding="utf-8",
    )

    def traced(message, **kwargs):
        nonlocal reads, fault_seen
        if message.get("type") == "profile_get_request":
            reads += 1
            # The last two forms exercise close and retired-context load callbacks.
            if reads >= 6:
                time.sleep(.18)
        dialog_ready = (evidence / "profile-name-dialog-ready").exists()
        if args.case == "save-failure" and not fault_seen and message.get("type") == "profile_name_parts_update_request":
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned native name save fault")):
                response = dispatch(message, **kwargs)
            assert response["type"] == "error" and app.state.users["u_alice"].display_name == "Alice"
            fault_seen = True
        else:
            response = dispatch(message, **kwargs)
        if response["type"] == "profile_response":
            if args.case == "legacy":
                for key in ("supports_name_parts", "first_name", "last_name"):
                    response["payload"].pop(key, None)
            elif args.case == "wrong-owner" and dialog_ready and not fault_seen and message.get("type") == "profile_get_request":
                for key in ("supports_name_parts", "first_name", "last_name"):
                    response["payload"].pop(key, None)
                response["payload"]["user_id"] = "u_bob"
                fault_seen = True
            elif args.case == "load-failure" and dialog_ready and not fault_seen and message.get("type") == "profile_get_request":
                response["type"] = "error"
                response["payload"] = {"code": "unknown", "message": "Owned profile load failure"}
                fault_seen = True
        if message.get("type") in ("profile_get_request", "profile_name_parts_update_request", "profile_update_request"):
            trace.append({"type": message["type"], "payload": message.get("payload"),
                          "response_type": response["type"]})
        return response

    settings = evidence / "Telegram-like"
    settings.mkdir()
    (settings / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n", encoding="utf-8")
    screen = evidence / "screen.json"
    scale = int(args.scale)
    screen.write_text(json.dumps({"screens": [{"name": "Owned profile name parts",
        "width": 1920 * scale, "height": 1080 * scale, "logicalDpi": 96,
        "logicalBaseDpi": 96, "dpr": 1}]}), encoding="utf-8")
    env = os.environ.copy()
    env["XDG_CONFIG_HOME"] = str(evidence)
    env["PATH"] = str(args.qt_bin.resolve()) + os.pathsep + env.get("PATH", "")
    env["QT_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins")
    env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins/platforms")
    env["QT_QPA_PLATFORM"] = "offscreen:configfile=" + Path(os.path.relpath(screen, ROOT)).as_posix()
    env["QT_SCALE_FACTOR"] = args.scale
    env["QT_AUTO_SCREEN_SCALE_FACTOR"] = "0"
    env["QT_SCREEN_SCALE_FACTORS"] = ""
    env["APPDATA"] = str(evidence / "appdata")
    env["LOCALAPPDATA"] = str(evidence / "localappdata")
    with patch.object(app, "dispatch", traced), local_server(app) as address:
        command = [str(args.binary.resolve()), "--host", address[0], "--port", str(address[1]),
            "--user", "alice", "--password", "alice_pw", "--conversation", "conv_alice_bob",
            "--ui-profile-names-smoke", "--smoke-save-dir", str(evidence),
            "--cache-file", str(evidence / "account.cache")]
        result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, text=True,
            encoding="utf-8", errors="replace", timeout=90)
    (evidence / "desktop.log").write_text(result.stdout + result.stderr, encoding="utf-8")
    (evidence / "requests.json").write_text(json.dumps(trace, indent=2), encoding="utf-8")
    assert result.returncode == 0, result.stdout[-2000:] + result.stderr[-3000:]
    user = app.state.users["u_alice"]
    if args.case == "legacy":
        assert user.first_name is None and user.last_name is None and user.display_name == "Legacy Provider"
        assert not any(entry["type"] == "profile_name_parts_update_request" for entry in trace)
        assert len([entry for entry in trace if entry["type"] == "profile_update_request"]) == 1
    else:
        assert (user.first_name, user.last_name) == ("Last Only", "")
        expected = 6 if args.case == "save-failure" else 5
        assert len([entry for entry in trace if entry["type"] == "profile_name_parts_update_request"]) == expected
    assert fault_seen == (args.case in ("save-failure", "load-failure", "wrong-owner"))
    frames = {image.name: hashlib.sha256(image.read_bytes()).hexdigest() for image in evidence.glob("profile-name-*.png")}
    assert len(frames) == (2 if args.case == "legacy" else 7 if fault_seen else 6)
    proof = {"ok": True, "actual_native": True, "theme": args.theme, "scale": args.scale,
        "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(), "trace": trace, "frames": frames,
        "case": args.case, "witnessed_fault": fault_seen, "initial_name_parts": initial_parts,
        "restored_source_sha256": restored_sha256}
    (evidence / "proof.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")
    print("[ok] actual desktop profile name parts:", args.theme, args.scale)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
