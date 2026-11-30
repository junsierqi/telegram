"""Verify group tag permissions, updates and removals through live TCP."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error, snapshot
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services.group_policy import GroupPermission


def verify(**storage):
    app = ServerApplication(**storage)
    tags = MessageType.GROUP_MEMBER_TAGS_REQUEST
    policy = MessageType.GROUP_POLICY_REQUEST
    app.auth_service.register(username="tag_guest", password="tag_guest_pw", display_name="Guest", device_id="tag-guest")
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as guest:
        alice.login("alice")
        bob.login("bob")
        guest.login("tag_guest")
        group = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Group tags fixture", "participant_user_ids": ["u_bob"],
        })["payload"]
        target = {"conversation_id": group["conversation_id"]}
        edit = {**target, "target_user_id": "u_bob", "tag": "Maintainer", "revision": 0}
        assert bob.request(tags, target)["payload"]["can_edit_own"] is False
        error(bob, tags, edit, "conversation_permission_denied")
        assert guest.request(tags, target)["type"] == "error"
        error(alice, tags, {**edit, "tag": "🏠" * 9}, "invalid_input_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("write failure")):
            error(alice, tags, edit, "unknown")
        assert not snapshot(bob, group["conversation_id"])["group_member_tags"]
        saved = alice.request(tags, edit)["payload"]
        assert saved["tags"] == {"u_bob": "Maintainer"} and saved["revision"] == 1
        assert bob.request(tags, target)["payload"]["tags"] == saved["tags"]
        assert any(frame["type"] == "conversation_updated" and frame["payload"]["group_member_tags"] == saved["tags"]
                   and not frame["payload"]["messages"] for frame in bob.pending)
        error(alice, tags, edit, "group_member_tag_conflict")
        initial_policy = alice.request(policy, target)["payload"]
        alice.request(policy, {**target, "revision": initial_policy["revision"], "slowmode_seconds": 0,
                               "allowed": initial_policy["allowed"] | int(GroupPermission.EDIT_OWN_TAG)})
        error(bob, tags, {**edit, "target_user_id": "u_alice", "revision": 1}, "conversation_permission_denied")
        edited = bob.request(tags, {**edit, "tag": "Reviewer", "revision": 1})["payload"]
        assert edited["can_edit_own"] and edited["tags"] == {"u_bob": "Reviewer"} and edited["revision"] == 2
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert bob.request(tags, target)["payload"] == edited
        assert snapshot(alice, group["conversation_id"])["group_member_tag_revision"] == 2
        assert alice.request(MessageType.CONVERSATION_REMOVE_PARTICIPANT,
                             {**target, "user_id": "u_bob"})["type"] == "conversation_updated"
        assert bob.request(tags, target)["type"] == "error"
        assert not alice.request(tags, target)["payload"]["tags"]
        assert alice.request(MessageType.CONVERSATION_ADD_PARTICIPANT,
                             {**target, "user_id": "u_bob"})["type"] == "conversation_updated"
        returning = bob.request(tags, target)["payload"]
        assert returning["revision"] == 3 and returning["tags"] == {}
        bob.request(tags, {**edit, "tag": "Support", "revision": 3})
        removed = bob.request(tags, {**edit, "tag": "", "revision": 4})["payload"]
        assert removed["revision"] == 5 and not removed["tags"]


if __name__ == "__main__":
    with TemporaryDirectory(prefix="group-tags-") as tmp:
        verify(db_file=str(Path(tmp) / "tags.sqlite"))
        verify(state_file=str(Path(tmp) / "tags.json"))
    print("[ok] group tag ownership, separate self permission, live member metadata, rollback and restart")
