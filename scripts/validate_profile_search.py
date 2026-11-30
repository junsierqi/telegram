"""Validator for profile/account and user discovery."""
from __future__ import annotations

import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from server.server.app import ServerApplication  # noqa: E402
from server.server.protocol import MessageType, make_envelope  # noqa: E402
from scripts.validate_connection_resume import Peer, local_server  # noqa: E402


class FakeClock:
    def __init__(self, start: float = 1000.0) -> None:
        self.t = start

    def __call__(self) -> float:
        return self.t


def _login(app: ServerApplication, username: str, password: str, device_id: str, seq: int) -> dict:
    return app.dispatch(
        {
            **make_envelope(MessageType.LOGIN_REQUEST, correlation_id=f"login_{seq}", sequence=seq),
            "payload": {"username": username, "password": password, "device_id": device_id},
        }
    )["payload"]


def _profile_get(app: ServerApplication, session: dict, seq: int) -> dict:
    return app.dispatch(
        {
            **make_envelope(
                MessageType.PROFILE_GET_REQUEST,
                correlation_id=f"profile_get_{seq}",
                session_id=session["session_id"],
                actor_user_id=session["user_id"],
                sequence=seq,
            ),
            "payload": {},
        }
    )


def _profile_update(app: ServerApplication, session: dict, display_name: str, seq: int) -> dict:
    return app.dispatch(
        {
            **make_envelope(
                MessageType.PROFILE_UPDATE_REQUEST,
                correlation_id=f"profile_update_{seq}",
                session_id=session["session_id"],
                actor_user_id=session["user_id"],
                sequence=seq,
            ),
            "payload": {"display_name": display_name},
        }
    )


def _search(app: ServerApplication, session: dict, query: str, seq: int, limit: int = 20) -> dict:
    return app.dispatch(
        {
            **make_envelope(
                MessageType.USER_SEARCH_REQUEST,
                correlation_id=f"user_search_{seq}",
                session_id=session["session_id"],
                actor_user_id=session["user_id"],
                sequence=seq,
            ),
            "payload": {"query": query, "limit": limit},
        }
    )


def _add_contact(app: ServerApplication, session: dict, target_user_id: str, seq: int) -> dict:
    return app.dispatch(
        {
            **make_envelope(
                MessageType.CONTACT_ADD,
                correlation_id=f"contact_{seq}",
                session_id=session["session_id"],
                actor_user_id=session["user_id"],
                sequence=seq,
            ),
            "payload": {"target_user_id": target_user_id},
        }
    )


def test_profile_get_and_update() -> None:
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    before = _profile_get(app, alice, 2)
    assert before["type"] == "profile_response", before
    assert before["payload"]["username"] == "alice"
    assert before["payload"]["display_name"] == "Alice"

    updated = _profile_update(app, alice, "Alice Updated", 3)
    assert updated["type"] == "profile_response", updated
    assert updated["payload"]["display_name"] == "Alice Updated"
    assert app.state.users["u_alice"].display_name == "Alice Updated"


def test_profile_update_validates_display_name() -> None:
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    empty = _profile_update(app, alice, "   ", 2)
    assert empty["type"] == "error"
    assert empty["payload"]["code"] == "invalid_registration_payload"
    too_long = _profile_update(app, alice, "x" * 65, 3)
    assert too_long["type"] == "error"
    assert too_long["payload"]["code"] == "invalid_registration_payload"
    invalid_type = _profile_update(app, alice, None, 4)
    assert invalid_type["type"] == "error" and invalid_type["payload"]["code"] == "invalid_registration_payload"
    with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failure")):
        rejected = _profile_update(app, alice, "Uncommitted name", 5)
    assert rejected["type"] == "error" and rejected["payload"]["code"] == "unknown"
    assert _profile_get(app, alice, 6)["payload"]["display_name"] == "Alice"


def test_user_search_finds_username_display_and_excludes_self() -> None:
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    resp = _search(app, alice, "bo", 2)
    assert resp["type"] == "user_search_response", resp
    results = resp["payload"]["results"]
    assert [item["user_id"] for item in results] == ["u_bob"]
    assert results[0]["username"] == "bob"
    assert results[0]["display_name"] == "Bob"
    assert results[0]["is_contact"] is False

    self_resp = _search(app, alice, "alice", 3)
    assert self_resp["type"] == "user_search_response"
    assert self_resp["payload"]["results"] == []


def test_user_search_contact_and_online_flags() -> None:
    clock = FakeClock()
    app = ServerApplication(clock=clock, presence_ttl_seconds=5.0)
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    _login(app, "bob", "bob_pw", "dev_bob_win", 2)
    _add_contact(app, alice, "u_bob", 3)

    online = _search(app, alice, "bob", 4)
    result = online["payload"]["results"][0]
    assert result["is_contact"] is True
    assert result["online"] is True

    clock.t += 6.0
    offline = _search(app, alice, "bob", 5)
    assert offline["payload"]["results"][0]["online"] is False


def test_profile_update_persists_json_state() -> None:
    with tempfile.NamedTemporaryFile(suffix=".json", delete=False) as f:
        path = f.name
    try:
        app = ServerApplication(state_file=path)
        alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
        _profile_update(app, alice, "Alice Persistent", 2)

        app2 = ServerApplication(state_file=path)
        assert app2.state.users["u_alice"].display_name == "Alice Persistent"
    finally:
        Path(path).unlink(missing_ok=True)


def check_bio_persistence(**storage) -> None:
    app = ServerApplication(**storage)
    get = MessageType.PROFILE_GET_REQUEST
    update = MessageType.PROFILE_BIO_UPDATE_REQUEST
    ordinary = "🙂" * 70
    longer = "🙂" * 140
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"]["bio_limit"] == 70
        assert alice.request(update, {"bio": ordinary})["payload"]["bio"] == ordinary
        for text in (ordinary + "x", True, "null\0byte"):
            reply = alice.request(update, {"bio": text})
            assert reply["type"] == "error" and reply["payload"]["code"] == "invalid_profile_bio"
        assert bob.request(update, {"bio": "Bob\r\nBio", "user_id": "u_alice"})["payload"]["bio"] == "Bob Bio"
        assert alice.request(get, {})["payload"]["bio"] == ordinary
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            reply = alice.request(update, {"bio": "Unsaved bio"})
            assert reply["type"] == "error" and reply["payload"]["code"] == "unknown"
        assert alice.request(get, {})["payload"]["bio"] == ordinary
        app.state.account_features["u_alice"] = {"premium": True}
        saved = alice.request(update, {"bio": longer})["payload"]
        assert saved["bio"] == longer and saved["bio_limit"] == 140 and saved["display_name"] == "Alice"
    if storage:
        app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"]["bio"] == longer
        assert bob.request(get, {})["payload"]["bio"] == "Bob Bio"
        assert alice.request(update, {"bio": ""})["payload"]["bio"] == ""
    if storage:
        assert ServerApplication(**storage).state.users["u_alice"].bio == ""


def test_bio_persistence() -> None:
    with tempfile.TemporaryDirectory(prefix="profile-bio-") as directory:
        check_bio_persistence(db_file=str(Path(directory) / "bio.sqlite3"))
        check_bio_persistence(state_file=str(Path(directory) / "bio.json"))

def check_profile_username(**storage) -> None:
    app = ServerApplication(**storage)
    check = MessageType.PROFILE_USERNAME_CHECK_REQUEST
    update = MessageType.PROFILE_USERNAME_UPDATE_REQUEST
    search = MessageType.USER_SEARCH_REQUEST
    email = "username-owner@example.test"
    fixture = app.auth_service.register(username="", password="fixture_password", display_name="Email Fixture",
                                        device_id="username-email-fixture", verified_email=email)

    def login_email(peer):
        response = peer.request(MessageType.LOGIN_REQUEST, {"username": email.upper(), "password": "fixture_password",
                                                            "device_id": "username-email-fixture"})
        assert response["type"] == "login_response" and response["payload"]["user_id"] == fixture["user_id"]
        peer.credential = response["payload"]["session_id"]
        peer.actor = response["payload"]["user_id"]

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as email_owner:
        alice.login("alice")
        bob.login("bob")
        login_email(email_owner)
        get = MessageType.PROFILE_GET_REQUEST
        profile = email_owner.request(get, {})["payload"]
        assert profile["email"] == email and not profile["username"] and profile["can_change_username"]
        handle = {"username": "@ALICE_Public"}
        assert alice.request(check, handle)["payload"]["username"] == "alice_public"
        assert not bob.request(search, {"query": "@alice_public"})["payload"]["results"]
        assert alice.request(update, handle)["payload"]["username"] == "alice_public"
        match, = bob.request(search, {"query": "@ALICE_PUB"})["payload"]["results"]
        assert match["user_id"] == "u_alice" and match["username"] == "alice_public" and "email" not in match
        for operation in (check, update):
            collision = bob.request(operation, handle)
            assert collision["type"] == "error" and collision["payload"]["code"] == "username_taken"
        assert bob.request(check, {"username": "invalid@hotmail.test"})["payload"]["code"] == "invalid_profile_username"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            rejected = alice.request(update, {"username": "new_alias"})
            assert rejected["payload"]["code"] == "unknown"
        assert alice.request(get, {})["payload"]["username"] == "alice_public"
        saved = email_owner.request(update, {"username": "email_public"})["payload"]
        assert saved["username"] == "email_public" and saved["email"] == email
        assert not bob.request(search, {"query": email})["payload"]["results"]
    if storage:
        app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as email_owner, Peer(endpoint) as stranger:
        alice.login("alice")
        login_email(email_owner)
        assert email_owner.request(get, {})["payload"]["username"] == "email_public"
        assert alice.request(get, {})["payload"]["username"] == "alice_public"
        denied = stranger.request(MessageType.LOGIN_REQUEST, {"username": "email_public", "password": "fixture_password",
                                                               "device_id": "username-public-login"})
        assert denied["type"] == "error" and denied["payload"]["code"] == "invalid_credentials"
        assert email_owner.request(update, {"username": ""})["payload"]["username"] == ""
        assert not alice.request(search, {"query": "@email_public"})["payload"]["results"]


def test_profile_username() -> None:
    with tempfile.TemporaryDirectory(prefix="profile-username-") as directory:
        check_profile_username(db_file=str(Path(directory) / "username.sqlite3"))
        check_profile_username(state_file=str(Path(directory) / "username.json"))


SCENARIOS = [
    ("profile_get_and_update", test_profile_get_and_update),
    ("profile_update_validates_display_name", test_profile_update_validates_display_name),
    ("user_search_finds_username_display_and_excludes_self", test_user_search_finds_username_display_and_excludes_self),
    ("user_search_contact_and_online_flags", test_user_search_contact_and_online_flags),
    ("profile_update_persists_json_state", test_profile_update_persists_json_state),
    ("profile_bio_limits_ownership_rollback_and_storage", test_bio_persistence),
    ("public_profile_username_is_separate_from_login", test_profile_username),
]


def main() -> int:
    failures: list[str] = []
    for name, fn in SCENARIOS:
        try:
            fn()
            print(f"[ok ] {name}")
        except Exception as exc:
            failures.append(f"{name}: {exc}")
            print(f"[FAIL] {name}: {exc}")
    print(f"passed {len(SCENARIOS) - len(failures)}/{len(SCENARIOS)}")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
