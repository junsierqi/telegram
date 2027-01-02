"""Verify personal channel selection, permissions and durable account state over TCP."""

import argparse
import json
import sqlite3
import sys
import tempfile
import threading
from contextlib import closing
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_channel_service import AVATAR_FIXTURE, error
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage: str) -> None:
    app = ServerApplication(**storage)
    get = MessageType.PERSONAL_CHANNEL_GET_REQUEST
    update = MessageType.PERSONAL_CHANNEL_UPDATE_REQUEST
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob, Peer(address) as companion:
        alice.login("alice")
        bob.login("bob")
        companion.login("alice")
        initial = alice.request(get, {})["payload"]
        assert initial == {"user_id": alice.actor, "revision": 0, "channel": None, "choices": []}

        def create(peer: Peer, title: str, **options: object) -> str:
            reply = peer.request(MessageType.CONVERSATION_CREATE, {"title": title, **options})
            assert reply["type"] == "conversation_updated", reply.get("payload", {}).get("code")
            return reply["payload"]["conversation_id"]

        public = create(alice, "Personal public", peer_kind="channel", channel_username="personal_public")
        private = create(alice, "Private channel", peer_kind="channel")
        group = create(alice, "Ordinary group", peer_kind="group", participant_user_ids=[bob.actor])
        foreign = create(bob, "Foreign public", peer_kind="channel", channel_username="foreign_public")
        avatar = alice.request(MessageType.AVATAR_UPLOAD_REQUEST, {
            "conversation_id": public, "content_b64": AVATAR_FIXTURE,
        })["payload"]["avatar_attachment_id"]
        private_avatar = alice.request(MessageType.AVATAR_UPLOAD_REQUEST, {
            "conversation_id": private, "content_b64": AVATAR_FIXTURE,
        })["payload"]["avatar_attachment_id"]
        assert bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {
            "attachment_id": avatar,
        })["payload"]["content_b64"] == AVATAR_FIXTURE
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {
            "attachment_id": private_avatar,
        }, "conversation_access_denied")
        alice.request(MessageType.CHANNEL_USERNAME_UPDATE_REQUEST, {"conversation_id": public, "username": ""})
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {
            "attachment_id": avatar,
        }, "conversation_access_denied")
        alice.request(MessageType.CHANNEL_USERNAME_UPDATE_REQUEST, {
            "conversation_id": public, "username": "personal_public",
        })
        choices = alice.request(get, {})["payload"]["choices"]
        assert [channel["conversation_id"] for channel in choices] == [public]
        assert choices[0]["username"] == "personal_public"
        assert choices[0]["avatar_attachment_id"] == avatar
        for rejected in (private, group, foreign, "missing", 42):
            error(alice, update, {"conversation_id": rejected, "revision": 0}, "invalid_personal_channel")
        error(alice, update, {"conversation_id": public, "revision": True}, "invalid_personal_channel")
        selected = alice.request(update, {"conversation_id": public, "revision": 0})["payload"]
        assert selected["channel"]["conversation_id"] == public and selected["revision"] == 1
        assert companion.request(get, {})["payload"] == selected
        assert any(event["type"] == "personal_channel_changed" and event["payload"] == selected
                   for event in companion.pending)
        other = bob.request(get, {})["payload"]
        assert other["channel"] is None and [row["conversation_id"] for row in other["choices"]] == [foreign]
        assert not any(event["type"] == "personal_channel_changed" for event in bob.pending)
        error(companion, update, {"conversation_id": "", "revision": 0}, "personal_channel_conflict")
        assert alice.request(update, {"conversation_id": public, "revision": 1})["payload"] == selected
        post = alice.request(MessageType.MESSAGE_SEND, {"conversation_id": public, "text": "Personal channel post"})
        assert post["type"] == "message_deliver", post.get("payload", {}).get("code")
        expected = alice.request(get, {})["payload"]
        assert expected["channel"]["latest_message_id"] == post["payload"]["message_id"]
        assert expected["channel"]["latest_message_text"] == "Personal channel post"
        stored_post = next(message for message in app.state.conversations[public].messages
                           if message["message_id"] == post["payload"]["message_id"])
        with patch.dict(stored_post, {"expires_at_ms": int(app.clock() * 1000) - 1}):
            expired = app.chat_service.personal_channel(alice.actor)
            assert expired.channel is not None and not expired.channel.latest_message_id
        published = bob.request(MessageType.PEER_PROFILE_DETAILS_REQUEST, {
            "conversation_id": "conv_alice_bob",
        })["payload"]["personal_channel"]
        assert published["conversation_id"] == public
        assert published["avatar_attachment_id"] == avatar
        assert published["latest_message_text"] == "Personal channel post" and "choices" not in published

    restarted = ServerApplication(**storage)
    with local_server(restarted) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"] == expected
        assert bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {
            "attachment_id": avatar,
        })["payload"]["content_b64"] == AVATAR_FIXTURE
        with patch.object(restarted.state, "save_runtime_state", side_effect=OSError("fixture write failure")):
            error(alice, update, {"conversation_id": "", "revision": 1}, "unknown")
        assert alice.request(get, {})["payload"] == expected
        cleared = alice.request(update, {"conversation_id": "", "revision": 1})["payload"]
        assert cleared["channel"] is None and cleared["revision"] == 2
        selected = alice.request(update, {"conversation_id": public, "revision": 2})["payload"]
        assert selected["revision"] == 3
        joined = bob.request(MessageType.CHANNEL_JOIN_REQUEST, {"username": "personal_public"})
        assert joined["type"] == "conversation_updated", joined.get("payload", {}).get("code")
        transferred = alice.request(MessageType.CHANNEL_TRANSFER_OWNER_REQUEST, {
            "conversation_id": public, "target_user_id": bob.actor,
        })
        assert transferred["type"] == "conversation_updated", transferred.get("payload", {}).get("code")
        demoted = bob.request(MessageType.CONVERSATION_ROLE_UPDATE_REQUEST, {
            "conversation_id": public, "target_user_id": alice.actor, "role": "member",
        })
        assert demoted["type"] == "conversation_updated", demoted.get("payload", {}).get("code")
        revoked = alice.request(get, {})["payload"]
        assert revoked["channel"] is None and not revoked["choices"]
        assert bob.request(MessageType.PEER_PROFILE_DETAILS_REQUEST, {
            "conversation_id": "conv_alice_bob",
        })["payload"]["personal_channel"] is None
        error(alice, update, {"conversation_id": public, "revision": 3}, "invalid_personal_channel")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="personal-channel-") as directory:
        root = Path(directory)
        verify(db_file=str(root / "profile.sqlite"))
        print("[ok ] SQLite personal channel choices, isolation, conflict, rollback, restart and role revocation")
        verify(state_file=str(root / "profile.json"))
        print("[ok ] JSON personal channel choices, isolation, conflict, rollback, restart and role revocation")
        legacy_db = str(root / "legacy.sqlite")
        legacy = ServerApplication(db_file=legacy_db)
        photo, _ = legacy.chat_service.upload_avatar("u_alice", "", AVATAR_FIXTURE)
        with closing(sqlite3.connect(legacy_db)) as connection, connection:
            connection.execute("ALTER TABLE users DROP COLUMN personal_channel_id")
            connection.execute("ALTER TABLE users DROP COLUMN personal_channel_revision")
        migrated = ServerApplication(db_file=legacy_db)
        assert migrated.state.users["u_alice"].profile_photos == [photo]
        with local_server(migrated) as address, Peer(address) as alice:
            alice.login("alice")
            restored = alice.request(MessageType.PERSONAL_CHANNEL_GET_REQUEST, {})["payload"]
            assert restored["channel"] is None and restored["revision"] == 0
        print("[ok ] legacy SQLite migration retained the existing avatar history")


def _personal_channel_state(app: ServerApplication) -> dict:
    return {
        name: deepcopy(getattr(app.state, name))
        for name in (
            "users", "account_settings", "conversations", "account_features",
            "avatar_blobs", "attachments",
        )
    }


def verify_failure_transaction(
    storage: dict[str, str], clear: bool, concurrent: bool, storage_name: str
) -> dict:
    now = 1768435200.0
    app = ServerApplication(clock=lambda: now, **storage)
    get = MessageType.PERSONAL_CHANNEL_GET_REQUEST
    update = MessageType.PERSONAL_CHANNEL_UPDATE_REQUEST
    with (
        local_server(app) as address,
        Peer(address) as owner,
        Peer(address) as companion,
        Peer(address) as other,
    ):
        owner.login("alice")
        companion.login("alice")
        other.login("bob")
        created = owner.request(MessageType.CONVERSATION_CREATE, {
            "title": "Owned personal snapshot", "peer_kind": "channel",
            "channel_username": "owned_personal_snapshot",
        })
        assert created["type"] == "conversation_updated", created
        cid = created["payload"]["conversation_id"]
        photo = owner.request(MessageType.AVATAR_UPLOAD_REQUEST, {
            "conversation_id": cid, "content_b64": AVATAR_FIXTURE,
        })
        assert photo["type"] == "avatar_upload_response", photo
        avatar = photo["payload"]["avatar_attachment_id"]
        bio = owner.request(MessageType.PROFILE_BIO_PRIVACY_UPDATE_REQUEST, {
            "revision": 0, "audience": "everybody", "always": [], "never": [],
        })
        assert bio["type"] == "profile_bio_privacy_response", bio
        if clear:
            assert owner.request(update, {
                "conversation_id": cid, "revision": 0,
            })["type"] == "personal_channel_response"
        initial = owner.request(get, {})["payload"]
        other_initial = other.request(get, {})["payload"]
        companion.request(get, {})
        companion.pending.clear()
        before = _personal_channel_state(app)
        wanted = "" if clear else cid
        request = {"conversation_id": wanted, "revision": int(clear)}
        original_save = app.state.save_runtime_state
        entered, release, started, done = (threading.Event() for _ in range(4))
        results, errors = [], []

        def fail_save():
            user = app.state.users[owner.actor]
            assert user.personal_channel_id == wanted
            assert user.personal_channel_revision == int(clear) + 1
            entered.set()
            assert release.wait(10), "Owned personal-channel pre-write barrier expired"
            raise OSError("Owned personal-channel pre-write fault")

        def mutate():
            try:
                results.append(owner.request(update, request))
            except (AssertionError, OSError, RuntimeError, ValueError) as exc:
                errors.append(exc)

        def snapshot():
            started.set()
            try:
                original_save()
            except (AssertionError, OSError, RuntimeError, ValueError) as exc:
                errors.append(exc)
            finally:
                done.set()

        worker = threading.Thread(target=mutate, name="owned-personal-channel-update")
        writer = threading.Thread(target=snapshot, name="owned-personal-channel-snapshot")
        with patch.object(app.state, "save_runtime_state", side_effect=fail_save):
            worker.start()
            try:
                assert entered.wait(10)
                if concurrent:
                    writer.start()
                    assert started.wait(10)
                    assert not done.wait(0.2), (
                        "Independent snapshot crossed a failed personal channel mutation"
                    )
            finally:
                release.set()
                worker.join(10)
                if writer.ident is not None:
                    writer.join(10)
        assert not worker.is_alive() and not writer.is_alive() and not errors, errors
        assert len(results) == 1 and results[0]["type"] == "error", results
        assert results[0]["payload"]["code"] == "unknown"
        assert _personal_channel_state(app) == before
        assert owner.request(get, {})["payload"] == initial
        companion.request(get, {})
        assert not any(frame["type"] == "personal_channel_changed" for frame in companion.pending)
        restored = ServerApplication(clock=lambda: now, **storage)
        assert _personal_channel_state(restored) == before
        accepted = owner.request(update, request)
        assert accepted["type"] == "personal_channel_response", accepted
        response = accepted["payload"]
        assert response["revision"] == int(clear) + 1
        assert (response["channel"] is None) == clear
        if not clear:
            assert response["channel"]["conversation_id"] == cid
            assert response["channel"]["avatar_attachment_id"] == avatar
        expected = deepcopy(before)
        expected["users"][owner.actor].personal_channel_id = wanted
        expected["users"][owner.actor].personal_channel_revision = int(clear) + 1
        assert _personal_channel_state(app) == expected
        companion.request(get, {})
        assert sum(frame["type"] == "personal_channel_changed" for frame in companion.pending) == 1
        assert other.request(get, {})["payload"] == other_initial
        assert other.request(MessageType.ATTACHMENT_FETCH_REQUEST, {
            "attachment_id": avatar,
        })["payload"]["content_b64"] == AVATAR_FIXTURE
        error(owner, update, request, "personal_channel_conflict")
        with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("No-op must not save")):
            assert owner.request(update, {
                "conversation_id": wanted, "revision": int(clear) + 1,
            })["payload"] == response
        assert _personal_channel_state(app) == expected
        restored = ServerApplication(clock=lambda: now, **storage)
        assert _personal_channel_state(restored) == expected
    return {
        "passed": True, "clear": clear, "concurrent": concurrent, "storage": storage_name,
        "snapshot_blocked_through_rollback": concurrent,
        "whole_users_and_dependencies_preserved": True,
        "failed_change_not_durable": True, "retry_durable": True,
        "revision_conflict_noop_and_success_only_publication_preserved": True,
        "other_account_bio_channel_avatar_and_permissions_retained": True,
    }


def verify_transactions_main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    rows = []
    with tempfile.TemporaryDirectory(prefix="personal-channel-transactions-") as directory:
        for clear in (False, True):
            for storage_name, key in (("json", "state_file"), ("sqlite", "db_file")):
                for concurrent in (False, True):
                    label = f"{storage_name}-{'clear' if clear else 'select'}-{int(concurrent)}"
                    storage = {key: str(Path(directory) / label)}
                    rows.append(verify_failure_transaction(storage, clear, concurrent, storage_name))
                    print("[ok] personal-channel transaction", label, flush=True)
    assert len(rows) == 8
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "verification.json").write_text(json.dumps({
            "passed": True, "cases": rows, "original_store_scenarios": 2,
            "legacy_avatar_migration": True,
        }, indent=2))


if __name__ == "__main__":
    main()
    verify_transactions_main()
