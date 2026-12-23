from __future__ import annotations

import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from server.server.app import ServerApplication  # noqa: E402
from server.server.protocol import ErrorCode, MessageType, make_envelope  # noqa: E402


EMOJI_STATUS = "\U0001f319"


def enable_premium_fixture(app: ServerApplication, session: dict) -> None:
    """Grant entitlement in owned test state, never through a client request."""
    with app.state.account_settings_lock, app.state.persistence_guard():
        app.state.account_features.setdefault(session["user_id"], {})["premium"] = True
        app.state.save_runtime_state()


def login(app: ServerApplication) -> dict:
    response = app.dispatch(
        {
            **make_envelope(MessageType.LOGIN_REQUEST, correlation_id="login", sequence=1),
            "payload": {"username": "alice", "password": "alice_pw", "device_id": "dev_alice_win"},
        }
    )
    assert response["type"] == "login_response", response
    return response["payload"]


def dispatch(app: ServerApplication, session: dict, msg_type: MessageType, payload: dict, seq: int) -> dict:
    return app.dispatch(
        {
            **make_envelope(
                msg_type,
                correlation_id=f"acc_{seq}",
                session_id=session["session_id"],
                actor_user_id=session["user_id"],
                sequence=seq,
            ),
            "payload": payload,
        }
    )


def scenario_account_settings_roundtrip() -> None:
    print("[scenario] settings notification/privacy/security/proxy fields persist")
    app = ServerApplication()
    alice = login(app)
    updated = dispatch(
        app,
        alice,
        MessageType.ACCOUNT_SETTINGS_UPDATE_REQUEST,
        {
            "notifications_enabled": False,
            "message_preview_enabled": False,
            "who_can_add_to_groups": "contacts",
            "phone_number_visibility": "nobody",
            "two_step_verification_enabled": True,
            "passcode_lock_enabled": True,
            "proxy_mode": "custom",
            "proxy_host": "127.0.0.1",
            "proxy_port": 1080,
            "proxy_secret": "secret",
        },
        2,
    )
    assert updated["type"] == "account_settings_response", updated
    assert updated["payload"]["notifications_enabled"] is False, updated
    assert updated["payload"]["phone_number_visibility"] == "nobody", updated
    assert updated["payload"]["proxy_host"] == "127.0.0.1", updated
    fetched = dispatch(app, alice, MessageType.ACCOUNT_SETTINGS_GET_REQUEST, {}, 3)
    assert fetched["payload"] == updated["payload"], fetched
    print("[ok ] account settings persist and fetch through backend")


def scenario_account_features_roundtrip() -> None:
    print("[scenario] legacy account metadata and permitted emoji status roundtrip")
    app = ServerApplication()
    alice = login(app)
    initial = dispatch(app, alice, MessageType.ACCOUNT_FEATURES_GET_REQUEST, {}, 4)
    assert initial["type"] == "account_features_response", initial
    assert initial["payload"]["premium"] is False, initial
    for index, (payload, code) in enumerate((
        ({"emoji_status": "star"}, ErrorCode.INVALID_INPUT_PAYLOAD),
        ({"emoji_status": "fixture"}, ErrorCode.INVALID_INPUT_PAYLOAD),
        ({"emoji_status": EMOJI_STATUS}, ErrorCode.CONVERSATION_PERMISSION_DENIED),
        ({"emoji_status": EMOJI_STATUS, "premium": True}, ErrorCode.CONVERSATION_PERMISSION_DENIED),
    )):
        sequence = 5 + index * 2
        rejected = dispatch(app, alice, MessageType.ACCOUNT_FEATURES_UPDATE_REQUEST, payload, sequence)
        assert rejected["type"] == "error" and rejected["payload"]["code"] == code.value, rejected
        unchanged = dispatch(app, alice, MessageType.ACCOUNT_FEATURES_GET_REQUEST, {}, sequence + 1)
        assert unchanged["payload"] == initial["payload"], unchanged
    print("[ok ] invalid words, non-Premium status and forged entitlement leave features unchanged")
    enable_premium_fixture(app, alice)
    update = dispatch(
        app,
        alice,
        MessageType.ACCOUNT_FEATURES_UPDATE_REQUEST,
        {
            "emoji_status": EMOJI_STATUS,
            "story_title": "Desktop Story",
            "story_text": "hello",
            "gift_title": "Telegram Gift",
            "gift_recipient_user_id": "u_bob",
        },
        13,
    )
    assert update["type"] == "account_features_response", update
    assert update["payload"]["emoji_status"] == EMOJI_STATUS, update
    assert update["payload"]["stories_count"] == 1, update
    assert update["payload"]["last_story_title"] == "Desktop Story", update
    assert update["payload"]["last_gift_title"] == "Telegram Gift", update
    fetched = dispatch(app, alice, MessageType.ACCOUNT_FEATURES_GET_REQUEST, {}, 14)
    assert fetched["payload"] == update["payload"], fetched
    print("[ok ] legacy metadata and permitted status persist; no publishing/payment/Wallet claim")


def main() -> int:
    scenario_account_settings_roundtrip()
    scenario_account_features_roundtrip()
    with tempfile.TemporaryDirectory(prefix="account-metadata-") as directory:
        from scripts.validate_tdesktop_parity_backend import dispatch as contact_dispatch
        for options in (
            {"state_file": str(Path(directory) / "state.json")},
            {"db_file": str(Path(directory) / "state.sqlite")},
        ):
            app = ServerApplication(**options)
            actor = login(app)
            settings = dispatch(app, actor, MessageType.ACCOUNT_SETTINGS_UPDATE_REQUEST,
                                {"notifications_enabled": False}, 2)
            enable_premium_fixture(app, actor)
            features = dispatch(app, actor, MessageType.ACCOUNT_FEATURES_UPDATE_REQUEST,
                                {"emoji_status": EMOJI_STATUS}, 3)
            assert settings["type"] == "account_settings_response" and features["type"] == "account_features_response"
            assert contact_dispatch(app, actor, MessageType.CONTACT_ADD, {"target_user_id": "u_bob"}, 4)["type"] == "contact_list_response"
            contact_dispatch(app, actor, MessageType.CONTACT_EDIT, {"target_user_id": "u_bob", "display_name": "Fixture alias"}, 5)
            report = dispatch(app, actor, MessageType.REPORT_CONVERSATION_REQUEST,
                              {"conversation_id": "conv_alice_bob", "reason": "Spam", "comment": "fixture only"}, 6)
            assert report["type"] == "report_conversation_response"
            reports = list(app.state.conversation_reports)
            restored = ServerApplication(**options)
            assert dispatch(restored, actor, MessageType.ACCOUNT_SETTINGS_GET_REQUEST, {}, 7)["payload"] == settings["payload"]
            assert dispatch(restored, actor, MessageType.ACCOUNT_FEATURES_GET_REQUEST, {}, 8)["payload"] == features["payload"]
            contacts = contact_dispatch(restored, actor, MessageType.CONTACT_LIST_REQUEST, {}, 9)
            assert contacts["payload"]["contacts"][0]["display_name"] == "Fixture alias"
            assert restored.state.conversation_reports == reports
    print("\nAll 3/3 tdesktop account-domain scenarios passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
