"""Check account birthdays, optional years and recipient privacy over live TCP."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage):
    app = ServerApplication(**storage)
    get = MessageType.BIRTHDAY_GET_REQUEST
    update = MessageType.BIRTHDAY_UPDATE_REQUEST
    details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    address = {"conversation_id": "conv_alice_bob"}
    date = {"day": 29, "month": 2, "year": 0}
    request = {"revision": 0, "date": date}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as companion:
        alice.login("alice")
        bob.login("bob")
        companion.login("alice")
        assert alice.request(get, {})["payload"] == {"date": None, "audience": "contacts", "always": [], "never": [], "revision": 0}
        error(alice, update, {**request, "date": {**date, "year": 2001}}, "invalid_input_payload")
        error(alice, update, {**request, "date": {**date, "year": 2100}}, "invalid_input_payload")
        error(alice, update, {**request, "privacy": {"audience": "nobody", "always": ["u_bob"], "never": ["u_bob"]}},
              "invalid_input_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            error(alice, update, request, "unknown")
        assert not alice.request(get, {})["payload"]["date"]
        saved = alice.request(update, request)["payload"]
        assert saved["date"] == date and saved["revision"] == 1
        assert companion.request(get, {})["payload"] == saved
        assert any(event["type"] == "birthday_changed" and event["payload"] == saved for event in companion.pending)
        assert not bob.request(details, address)["payload"]["birthday"]
        app.contacts_service.add(owner_user_id="u_alice", target_user_id="u_bob")
        assert bob.request(details, address)["payload"]["birthday"] == date
        error(companion, update, request, "birthday_conflict")
        hidden = alice.request(update, {"revision": 1, "privacy": {"audience": "nobody"}})["payload"]
        assert hidden["date"] == date and not bob.request(details, address)["payload"]["birthday"]
        selected = alice.request(update, {"revision": 2, "privacy": {"audience": "nobody", "always": ["u_bob"]}})["payload"]
        assert bob.request(details, address)["payload"]["birthday"] == date
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"] == selected
        disallowed = {"audience": "everybody", "never": ["u_bob"]}
        assert alice.request(update, {"revision": 3, "privacy": disallowed})["payload"]["date"] == date
        assert not bob.request(details, address)["payload"]["birthday"]
        assert alice.request(update, {"revision": 4, "date": {}})["payload"]["date"] is None
        app.account_lifecycle_service.delete("u_bob", password="bob_pw")
        assert alice.request(get, {})["payload"] == {
            "date": None, "audience": "everybody", "always": [], "never": [], "revision": 6,
        }


if __name__ == "__main__":
    with TemporaryDirectory(prefix="birthdays-") as tmp:
        verify(db_file=str(Path(tmp) / "birthdays.sqlite"))
        verify(state_file=str(Path(tmp) / "birthdays.json"))
    print("[ok] birthdays, optional year, privacy exceptions, atomic writes and restart")
