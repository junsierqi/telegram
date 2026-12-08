"""Link the portable media receipt SDK to real durable service mutations."""
from __future__ import annotations

import argparse
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import threading

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer
from scripts.validate_message_media_read import CHAT, UPDATE, stored, upload
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.media_read import MEDIA_READ_USERS

ROOT = Path(__file__).resolve().parents[1]


def verify(binary: Path, directory: Path, kind: str, fault: str) -> dict:
    directory.mkdir(parents=True)
    storage = {"state_file" if kind == "json" else "db_file": str(directory / ("service." + kind))}
    app = ServerApplication(**storage)
    original = app.dispatch
    attempts = []
    versions = []
    dropped = threading.Event()

    def dispatch(request, **options):
        response = original(request, **options)
        if request.get("type") != "message_media_read":
            return response
        attempts.append(deepcopy(request["payload"]))
        versions.append(app.state.conversations[CHAT].change_seq)
        assert response["type"] == UPDATE, response
        if len(attempts) == 1:
            if fault in ("conversation", "message", "attachment"):
                response["payload"][fault + "_id"] = "wrong-owned-body"
            elif fault in ("session", "actor"):
                response["session_id" if fault == "session" else "actor_user_id"] = "wrong-owner"
            elif fault == "string":
                response["payload"]["media_unread"] = "false"
            elif fault == "true":
                response["payload"]["media_unread"] = True
            elif fault == "missing":
                response["payload"].pop("media_unread")
        return response

    app.dispatch = dispatch
    with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
        if fault == "drop":
            original_handler = server.RequestHandlerClass

            class Stream:
                def __init__(self, stream):
                    self.stream = stream

                def write(self, frame):
                    response = json.loads(frame)
                    if (not dropped.is_set() and response.get("type") == UPDATE
                            and response.get("correlation_id", "").startswith("rpc_")):
                        dropped.set()
                        return len(frame)
                    return self.stream.write(frame)

                def __getattr__(self, name):
                    return getattr(self.stream, name)

            class Handler(original_handler):
                def setup(self):
                    super().setup()
                    self.wfile = Stream(self.wfile)

            server.RequestHandlerClass = Handler
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            with Peer(server.server_address) as alice:
                alice.login("alice")
                created = upload(alice, CHAT, "video_note" if fault == "attachment" else "voice")
            markers = dict(app.state.conversations[CHAT].read_markers)
            result = subprocess.run([
                str(binary), str(server.server_address[1]), CHAT, created["message_id"],
                created["attachment_id"], "basic" if fault == "basic" else "drop" if fault == "drop" else "malformed",
            ], cwd=ROOT, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30)
            (directory / "sdk.log").write_text(result.stdout + result.stderr, encoding="utf-8")
            assert result.returncode == 0, (fault, result.stdout, result.stderr)
            assert len(attempts) == 2 and attempts[0] == attempts[1], attempts
            assert versions[0] == versions[1], "Receipt retry mutated durable history twice"
            assert stored(app, CHAT, created["message_id"])[MEDIA_READ_USERS] == ["u_bob"]
            assert app.state.conversations[CHAT].read_markers == markers
            if fault == "drop":
                assert dropped.is_set(), "No committed reply was dropped"
        finally:
            server.shutdown()
            thread.join(5)
            assert not thread.is_alive(), "Owned service did not stop"
    restored = ServerApplication(**storage)
    assert stored(restored, CHAT, created["message_id"])[MEDIA_READ_USERS] == ["u_bob"]
    report = {"storage": kind, "fault": fault, "attempts": attempts, "versions": versions,
              "sdk_returncode": result.returncode, "dropped_after_commit": dropped.is_set(),
              "sdk_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
              "boundary": "Real C++ SDK and authenticated Python TCP/durable mutation/push/delta/cache; declared malformed/dropped post-dispatch replies only. Opaque bytes are not native playback; service reload is a new instance, not a distinct process."}
    (directory / "verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(kind, fault, "actual SDK/service/cache/retry ok", flush=True)
    return report


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    binary = args.binary.resolve()
    assert binary.is_file()
    directory = args.evidence_dir.resolve()
    assert not directory.exists(), "Use fresh evidence; preserve earlier failures"
    directory.mkdir(parents=True)
    unit = subprocess.run([str(binary)], capture_output=True, text=True, encoding="utf-8", timeout=30)
    (directory / "unit.log").write_text(unit.stdout + unit.stderr, encoding="utf-8")
    assert unit.returncode == 0, (unit.stdout, unit.stderr)
    cases = [verify(binary, directory / kind / fault, kind, fault)
             for kind in ("json", "sqlite")
             for fault in ("basic", "conversation", "message", "attachment", "session", "actor",
                           "string", "true", "missing", "drop")]
    (directory / "verification.json").write_text(json.dumps({"cases": cases, "unit_returncode": 0}, indent=2), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
