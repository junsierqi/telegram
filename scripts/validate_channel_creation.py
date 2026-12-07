"""Check actual native channel creation against an owned TCP/SQLite service."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import threading
import time
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType

CASES = ("private", "public", "skip", "create-failure", "member-failure", "late-member", "close", "retired")


def run_native(args: argparse.Namespace, evidence: Path, environment: dict[str, str],
               username: str, password: str) -> tuple[str, str]:
    try:
        result = subprocess.run([str(args.binary.resolve()), "--ui-channel-creation-smoke",
            "--host", "127.0.0.1", "--port", environment["OWNED_CHANNEL_PORT"],
            "--user", username, "--password", password, "--device", "channel-creation-native-" + username,
            "--cache-file", "", "--smoke-save-dir", str(evidence)], cwd=ROOT, env=environment,
            capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60, check=False)
    except subprocess.TimeoutExpired as error:
        output = "".join(value.decode("utf-8", errors="replace") if isinstance(value, bytes)
            else value or "" for value in (error.stdout, error.stderr))
        (evidence / "desktop.log").write_text(output)
        (evidence / "exit-timeout.json").write_text(json.dumps({"failure": "timeout", "seconds": 60}))
        raise
    output = result.stdout + result.stderr
    (evidence / "desktop.log").write_text(output)
    assert result.returncode == 0, (result.returncode, output[-1000:])
    version = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", result.stdout)
    assert version and version.groups() == ("6.11.3", "6.11.3")
    return version.groups()


def run_case(args: argparse.Namespace, scenario: str) -> dict:
    evidence = args.evidence_dir.resolve() / (args.theme + "-" + scenario)
    evidence.mkdir(parents=True, exist_ok=False)
    database = evidence / "service.sqlite3"
    app = ServerApplication(db_file=str(database))
    registered = app.auth_service.register(username="creation_member", password="creation_member_pw",
        display_name="Zed Creation Member", device_id="creation-fixture")
    member = registered["user_id"]
    guest = app.auth_service.register(username="creation_guest", password="creation_guest_pw",
        display_name="Creation Guest", device_id="creation-guest-fixture")["user_id"]
    server = ThreadedControlPlaneServer(("127.0.0.1", 0), app)
    worker = threading.Thread(target=server.serve_forever, daemon=True)
    worker.start()
    local = threading.local()
    faults = []
    remote_failures = []
    tokens = []
    original_save = app.state.save_runtime_state
    original_create = app.chat_service.create_conversation
    original_invite = app.chat_service.create_invite_link
    original_add = app.chat_service.add_participant
    original_dispatch = app.dispatch

    def failed_save() -> None:
        if getattr(local, "fail_save", False):
            local.fail_save = False
            raise OSError("Owned channel transaction failure")
        original_save()

    def create(*arguments, **keywords):
        if scenario == "create-failure" and "create" not in faults:
            faults.append("create")
            local.fail_save = True
        return original_create(*arguments, **keywords)

    def invite(*arguments, **keywords):
        if scenario == "private" and "invite" not in faults:
            faults.append("invite")
            local.fail_save = True
        return original_invite(*arguments, **keywords)

    def add(*arguments, **keywords):
        if scenario == "member-failure" and keywords.get("new_user_id") == member and "member" not in faults:
            faults.append("member")
            local.fail_save = True
        if scenario == "late-member" and keywords.get("new_user_id") == member and "late-member" not in faults:
            faults.append("late-member")
            result = original_add(*arguments, **keywords)
            time.sleep(3.5)  # The actual successful TCP reply exceeds the unchanged3000ms SDK deadline.
            return result
        return original_add(*arguments, **keywords)

    def dispatch(message: dict, **keywords) -> dict:
        result = original_dispatch(message, **keywords)
        if (scenario in {"close", "retired"} and message.get("type") == "conversation_create"
                and result.get("type") == "conversation_updated"):
            (evidence / "create-held").write_text("ready")
            deadline = time.monotonic() + 5
            while not (evidence / "create-release").exists() and time.monotonic() < deadline:
                time.sleep(.01)
            assert (evidence / "create-release").exists(), "Owned close barrier timed out"
            (evidence / "create-released").write_text("ready")
        return result

    stopped = threading.Event()

    def redeem() -> None:
        try:
            with Peer(server.server_address) as peer:
                peer.login("bob")
                while not stopped.wait(.02):
                    path = evidence / "copied-invitation"
                    if not path.exists():
                        continue
                    value = path.read_text()
                    if not re.fullmatch(r"telegram-like://join/iv1_[A-Za-z0-9_-]{32}", value):
                        continue
                    path.unlink()
                    token = value.rsplit("/", 1)[1]
                    tokens.append(token)
                    response = peer.request(MessageType.INVITE_LINK_REDEEM_REQUEST, {"token": token})
                    assert response["type"] == "invite_link_redeem_response" and response["payload"]["status"] == "joined"
                    (evidence / "invite-redeemed").write_text("ready")
                    return
        except (AssertionError, OSError, ValueError) as error:
            remote_failures.append(type(error).__name__)

    remote = None
    try:
        with Peer(server.server_address) as owner:
            owner.login("alice")
            for target in ("u_bob", member):
                assert owner.request(MessageType.CONTACT_ADD, {"target_user_id": target})["type"] != "error"
            assert owner.request(MessageType.CONVERSATION_CREATE, {"peer_kind": "channel",
                "title": "Owned existing public channel", "channel_username": "creation_taken"})["type"] == "conversation_updated"
        before = set(app.state.conversations)
        (evidence / "channel-creation-input.json").write_text(json.dumps({"case": scenario}))
        settings = evidence / "Telegram-like"
        settings.mkdir()
        (settings / "app_desktop_workflow_test.ini").write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n")
        environment = dict(os.environ)
        environment["XDG_CONFIG_HOME"] = str(evidence)
        environment["PATH"] = str(args.qt_bin.resolve()) + os.pathsep + environment.get("PATH", "")
        environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins/platforms")
        environment["QT_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins")
        environment["QT_QPA_PLATFORM"] = args.platform
        environment["QT_SCALE_FACTOR"] = "1"
        environment["OWNED_CHANNEL_PORT"] = str(server.server_address[1])
        environment.pop("QT_SCREEN_SCALE_FACTORS", None)
        if scenario == "private":
            remote = threading.Thread(target=redeem, daemon=True)
            remote.start()
        with (patch.object(app.state, "save_runtime_state", side_effect=failed_save),
              patch.object(app.chat_service, "create_conversation", side_effect=create),
              patch.object(app.chat_service, "create_invite_link", side_effect=invite),
              patch.object(app.chat_service, "add_participant", side_effect=add),
              patch.object(app, "dispatch", side_effect=dispatch)):
            version = run_native(args, evidence, environment, "alice", "alice_pw")
        assert not remote_failures, remote_failures
        native_join = False
        if scenario == "private":
            assert len(tokens) == 1
            identifier = (evidence / "setup-identity").read_text()
            with Peer(server.server_address) as outsider:
                outsider.login("creation_guest")
                hidden = outsider.request(MessageType.CONVERSATION_SYNC, {})
                assert identifier not in {peer["conversation_id"] for peer in hidden["payload"]["conversations"]}
            joined = evidence / "native-join"
            joined.mkdir()
            input_path = joined / "channel-creation-input.json"
            input_path.write_text(json.dumps({"case": "join", "link": "telegram-like://join/" + tokens[0],
                "conversation_id": identifier}))
            try:
                run_native(args, joined, environment, "creation_guest", "creation_guest_pw")
                native_join = True
            finally:
                input_path.unlink()
        created = {identifier for identifier in set(app.state.conversations) - before
                   if app.state.conversations[identifier].peer_kind == "channel"}
        assert len(created) == 1, "Setup failed, retried or duplicated channel creation"
        identifier = created.pop()
        channel = app.state.conversations[identifier]
        assert channel.peer_kind == "channel" and channel.roles == {"u_alice": "owner"}
        assert channel.title == "Owned creation " + scenario
        assert channel.channel_username == ("creation_public" if scenario == "public" else "")
        if scenario not in {"close", "retired"}:
            assert (evidence / "setup-identity").read_text() == identifier
        expected_members = {"u_alice"} if scenario in {"public", "skip", "close", "retired"} else {"u_alice", "u_bob", member}
        if scenario == "private":
            expected_members.add(guest)
        assert set(channel.participant_user_ids) == expected_members
        assert len(channel.participant_user_ids) == len(expected_members)
        assert faults == ({"private": ["invite"], "create-failure": ["create"], "member-failure": ["member"], "late-member": ["late-member"]}.get(scenario, []))
        restored = ServerApplication(db_file=str(database))
        assert restored.state.conversations[identifier] == channel
        for token in tokens:
            assert token not in json.dumps(restored.state._runtime_payload())
        proof = {"case": scenario, "theme": args.theme, "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
            "qt": list(version), "one_durable_channel": True, "same_setup_identity": True,
            "actual_members_and_restart": True, "controlled_failures": faults,
            "copied_invitation_redeemed": scenario == "private" and len(tokens) == 1,
            "native_invite_input_joined": native_join,
            "boundary": "Actual native controls/SDK/TCP/SQLite and owned API data; only save faults/held replies are fixtures. No full-page/provider/service acceptance or native exit repair inference."}
        (evidence / "verification.json").write_text(json.dumps(proof, indent=2) + "\n")
        print("[ok]", args.theme, scenario, "actual native/SDK/TCP/SQLite lifecycle, membership and restart", flush=True)
        return proof
    finally:
        stopped.set()
        if remote is not None:
            remote.join(5)
            assert not remote.is_alive(), "Owned invitation peer did not stop"
        server.shutdown()
        server.server_close()
        worker.join(5)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=Path("C:/Qt/6.11.3/msvc2022_64/bin"))
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--case", choices=(*CASES, "all"), default="all")
    parser.add_argument("--platform", default="windows")
    args = parser.parse_args()
    for scenario in CASES if args.case == "all" else (args.case,):
        run_case(args, scenario)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
