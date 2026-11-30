from __future__ import annotations

import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from server.server.app import ServerApplication  # noqa: E402
from server.server.protocol import MessageType, make_envelope  # noqa: E402


def dispatch(app: ServerApplication, session: dict, msg_type: MessageType, payload: dict, seq: int) -> dict:
    return app.dispatch(
        {
            **make_envelope(
                msg_type,
                correlation_id=f"tdp_{msg_type.value}_{seq}",
                session_id=session["session_id"],
                actor_user_id=session["user_id"],
                sequence=seq,
            ),
            "payload": payload,
        }
    )


def login(app: ServerApplication, username: str, password: str, device_id: str, seq: int) -> dict:
    response = app.dispatch(
        {
            **make_envelope(MessageType.LOGIN_REQUEST, correlation_id=f"login_{username}", sequence=seq),
            "payload": {"username": username, "password": password, "device_id": device_id},
        }
    )
    assert response["type"] == "login_response", response
    return response["payload"]


def scenario_contact_edit_share_delete() -> None:
    print("[scenario] contact edit/share/delete flow")
    app = ServerApplication()
    alice = login(app, "alice", "alice_pw", "dev_alice_win", 1)
    add = dispatch(app, alice, MessageType.CONTACT_ADD, {"target_user_id": "u_bob"}, 2)
    assert add["type"] == "contact_list_response", add
    edit = dispatch(
        app,
        alice,
        MessageType.CONTACT_EDIT,
        {"target_user_id": "u_bob", "display_name": "Bobby Local"},
        3,
    )
    assert edit["type"] == "contact_list_response", edit
    assert edit["payload"]["contacts"][0]["display_name"] == "Bobby Local", edit
    share = dispatch(app, alice, MessageType.CONTACT_SHARE_REQUEST, {"target_user_id": "u_bob"}, 4)
    assert share["type"] == "contact_share_response", share
    assert share["payload"]["share_text"] == "Bobby Local (@bob)", share
    delete = dispatch(app, alice, MessageType.CONTACT_REMOVE, {"target_user_id": "u_bob"}, 5)
    assert delete["type"] == "contact_list_response", delete
    assert delete["payload"]["contacts"] == [], delete
    print("[ok ] contact edit/share/delete backed by real state")


def scenario_report_leave_confirmation() -> None:
    print("[scenario] report reason + leave confirmation")
    app = ServerApplication()
    alice = login(app, "alice", "alice_pw", "dev_alice_win", 10)
    empty_report = dispatch(
        app,
        alice,
        MessageType.REPORT_CONVERSATION_REQUEST,
        {"conversation_id": "conv_alice_bob", "reason": ""},
        11,
    )
    assert empty_report["type"] == "error", empty_report
    assert empty_report["payload"]["code"] == "report_reason_required", empty_report
    report = dispatch(
        app,
        alice,
        MessageType.REPORT_CONVERSATION_REQUEST,
        {"conversation_id": "conv_alice_bob", "reason": "Spam", "comment": "test"},
        12,
    )
    assert report["type"] == "report_conversation_response", report
    assert app.state.conversation_reports[-1]["reason"] == "Spam"
    leave_denied = dispatch(
        app,
        alice,
        MessageType.CONVERSATION_LEAVE_REQUEST,
        {"conversation_id": "conv_alice_bob", "confirmed": False},
        13,
    )
    assert leave_denied["type"] == "error", leave_denied
    assert leave_denied["payload"]["code"] == "leave_confirmation_required", leave_denied
    leave = dispatch(
        app,
        alice,
        MessageType.CONVERSATION_LEAVE_REQUEST,
        {"conversation_id": "conv_alice_bob", "confirmed": True},
        14,
    )
    assert leave["type"] == "conversation_updated", leave
    assert "u_alice" not in leave["payload"]["participant_user_ids"], leave
    print("[ok ] report and leave use explicit backend contracts")


def check_selected_message_reports(**storage) -> None:
    app = ServerApplication(**storage)
    alice = login(app, "alice", "alice_pw", "report_owner", 1)
    bob = login(app, "bob", "bob_pw", "report_viewer", 2)
    cid = "conv_alice_bob"
    request = MessageType.REPORT_MESSAGES_REQUEST
    target = {"conversation_id": cid, "reason": "Spam", "comment": "Selected records only"}
    sent_by_alice = dispatch(app, alice, MessageType.MESSAGE_SEND, {"conversation_id": cid, "text": "Own"}, 3)
    own = sent_by_alice["payload"]["message_id"]
    first = dispatch(app, bob, MessageType.MESSAGE_SEND, {"conversation_id": cid, "text": "First selection"}, 4)
    second = dispatch(app, bob, MessageType.MESSAGE_SEND, {"conversation_id": cid, "text": "Second selection"}, 5)
    message_ids = [first["payload"]["message_id"], second["payload"]["message_id"]]
    for seq, selected, expected in (
        (6, None, "invalid_report_payload"), (7, [], "invalid_report_payload"),
        (8, [own], "message_report_denied"), (9, ["missing-message"], "unknown_message"),
    ):
        result = dispatch(app, alice, request, {**target, "message_ids": selected}, seq)
        assert result["type"] == "error" and result["payload"]["code"] == expected
    with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
        assert dispatch(app, alice, request, {**target, "message_ids": message_ids}, 10)["type"] == "error"
    assert app.state.conversation_reports == []
    for seq, selected in ((11, message_ids), (12, list(reversed(message_ids)) + [message_ids[0]])):
        result = dispatch(app, alice, request, {**target, "message_ids": selected}, seq)
        assert result["type"] == "report_conversation_response" and result["payload"]["accepted"]
    if storage:
        app = ServerApplication(**storage)
    row, = app.state.conversation_reports
    assert row["reporter_user_id"] == "u_alice" and row["conversation_id"] == cid
    assert row["message_ids"] == sorted(message_ids) and row["comment"] == target["comment"]


def scenario_selected_message_reports() -> None:
    with TemporaryDirectory() as root:
        check_selected_message_reports(db_file=str(Path(root) / "reports.sqlite3"))
        check_selected_message_reports(state_file=str(Path(root) / "reports.json"))
    print("[ok ] selected-message reports enforce scope, retry without duplication and survive reload")


def scenario_shared_media_pagination() -> None:
    print("[scenario] shared media provider pagination")
    app = ServerApplication()
    alice = login(app, "alice", "alice_pw", "dev_alice_win", 20)
    dispatch(
        app,
        alice,
        MessageType.MESSAGE_SEND_ATTACHMENT,
        {
            "conversation_id": "conv_alice_bob",
            "caption": "photo",
            "filename": "one.png",
            "mime_type": "image/png",
            "content_b64": "aGVsbG8=",
            "size_bytes": 5,
        },
        21,
    )
    dispatch(
        app,
        alice,
        MessageType.MESSAGE_SEND_ATTACHMENT,
        {
            "conversation_id": "conv_alice_bob",
            "caption": "doc",
            "filename": "one.txt",
            "mime_type": "text/plain",
            "content_b64": "aGVsbG8=",
            "size_bytes": 5,
        },
        22,
    )
    dispatch(
        app,
        alice,
        MessageType.MESSAGE_SEND,
        {"conversation_id": "conv_alice_bob", "text": "see https://example.test/a"},
        23,
    )
    media = dispatch(
        app,
        alice,
        MessageType.SHARED_MEDIA_PAGE_REQUEST,
        {"conversation_id": "conv_alice_bob", "kind": "media", "offset": 0, "limit": 1},
        24,
    )
    assert media["type"] == "shared_media_page_response", media
    assert len(media["payload"]["entries"]) == 1, media
    files = dispatch(
        app,
        alice,
        MessageType.SHARED_MEDIA_PAGE_REQUEST,
        {"conversation_id": "conv_alice_bob", "kind": "files", "offset": 0, "limit": 10},
        25,
    )
    assert files["payload"]["entries"][0]["filename"] == "one.txt", files
    links = dispatch(
        app,
        alice,
        MessageType.SHARED_MEDIA_PAGE_REQUEST,
        {"conversation_id": "conv_alice_bob", "kind": "links", "offset": 0, "limit": 10},
        26,
    )
    assert links["payload"]["entries"][0]["link"] == "https://example.test/a", links
    print("[ok ] shared media provider filters media/files/links")


def main() -> int:
    scenarios = (
        scenario_contact_edit_share_delete,
        scenario_report_leave_confirmation,
        scenario_selected_message_reports,
        scenario_shared_media_pagination,
    )
    for scenario in scenarios:
        scenario()
    print(f"\nAll {len(scenarios)}/{len(scenarios)} tdesktop parity backend scenarios passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
