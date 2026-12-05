"""Verify additive custom-backend metadata and the connector boundary."""
from __future__ import annotations

from pathlib import Path
import sys

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO))

from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.state import ConversationRecord
if __package__:
    from .validate_tdesktop_parity_backend import dispatch, login
else:
    from validate_tdesktop_parity_backend import dispatch, login


def main() -> int:
    app = ServerApplication()
    alice = login(app, "alice", "alice_pw", "contract_alice", 1)
    bob = login(app, "bob", "bob_pw", "contract_bob", 2)

    full = dispatch(app, alice, MessageType.CONVERSATION_SYNC, {}, 3)["payload"]
    assert full["sync_mode"] == "snapshot"
    peer = next(c for c in full["conversations"] if c["conversation_id"] == "conv_alice_bob")
    assert peer["peer_kind"] == "user" and peer["full_snapshot"]
    print("[ok ] full sync carries explicit snapshot authority and peer kind")

    app.state.conversations["conv_alice_bob"].title = "Official Proxy Channel Bot Chat"
    renamed = app.chat_service.sync_for_user("u_alice")[0]
    assert renamed.peer_kind == "user", renamed
    group = app.chat_service.create_conversation(
        creator_user_id="u_alice", other_user_ids=["u_bob"], title="Just Alice and Bob"
    )
    assert group.peer_kind == "group", group
    print("[ok ] titles cannot change peer type; a two-member created group stays a group")

    cursor = peer["messages"][-1]["message_id"]
    no_change = dispatch(app, alice, MessageType.CONVERSATION_SYNC,
                         {"cursors": {"conv_alice_bob": cursor},
                          "versions": {"conv_alice_bob": peer["version"]}}, 4)["payload"]
    assert no_change["sync_mode"] == "delta"
    assert "conv_alice_bob" not in no_change["removed_conversation_ids"], no_change
    fallback = dispatch(app, alice, MessageType.CONVERSATION_SYNC,
                        {"cursors": {"conv_alice_bob": "unknown-cursor"}}, 5)["payload"]
    assert next(c for c in fallback["conversations"]
                if c["conversation_id"] == "conv_alice_bob")["full_snapshot"]
    app.chat_service.send_message(conversation_id="conv_alice_bob",
                                  sender_user_id="u_alice", text="new delta")
    changed = dispatch(app, alice, MessageType.CONVERSATION_SYNC,
                       {"cursors": {"conv_alice_bob": cursor},
                        "versions": {"conv_alice_bob": peer["version"]}}, 6)["payload"]
    assert not next(c for c in changed["conversations"]
                    if c["conversation_id"] == "conv_alice_bob")["full_snapshot"]
    print("[ok ] unchanged peers are not tombstones; unknown cursors replace, ordinary changes merge")

    app.state.conversations["alice_only"] = ConversationRecord(
        conversation_id="alice_only", title="Private", participant_user_ids=["u_alice"], messages=[]
    )
    removed = dispatch(app, bob, MessageType.CONVERSATION_SYNC,
                       {"cursors": {"alice_only": "old", "missing_peer": "old"}}, 7)["payload"]
    assert removed["removed_conversation_ids"] == ["alice_only", "missing_peer"], removed
    assert all(c["conversation_id"] != "alice_only" for c in removed["conversations"])
    print("[ok ] inaccessible and removed cursor peers carry tombstones without leaking content")

    header = (REPO / "client/src/chat/chat_store.h").read_text(encoding="utf-8")
    main_cpp = (REPO / "client/src/app_desktop/main.cpp").read_text(encoding="utf-8")
    assert '"transport/control_plane_client.h"' not in header
    assert 'app_desktop/' not in header and 'render_selected_timeline_html' not in header and '#include <Q' not in header
    bridge = (REPO / "client/src/app_mobile/mobile_chat_bridge.h").read_text(encoding="utf-8")
    assert '#include "chat/chat_store.h"' in bridge and 'app_desktop/' not in bridge
    assert "std::shared_ptr<backend::ChatBackend> client_" in main_cpp
    assert "backend::make_backend(provider)" in main_cpp
    assert 'setValue(QStringLiteral("auth/password")' not in main_cpp
    assert 'value(QStringLiteral("auth/password")' not in main_cpp
    print("[ok ] store header is network-independent; desktop uses backend factory and never persists passwords")
    print("passed 5/5 backend contract scenarios")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
