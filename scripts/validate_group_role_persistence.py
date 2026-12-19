"""Real owned group-role recovery/permission tests; PG adapter fixture only."""
from __future__ import annotations

from contextlib import closing, ExitStack, nullcontext
import json
from pathlib import Path
import sqlite3
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import Peer, local_server, process_server
from scripts.validate_two_fa_persistence import RecordingCursor
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.repositories import PostgresStateRepository, POSTGRES_SCHEMA_VERSION
from server.server.state import InMemoryState


def peers(stack, address, credentials):
    result = [stack.enter_context(Peer(address)) for _ in credentials]
    for peer, (credential, actor) in zip(result, credentials):
        peer.credential, peer.actor = credential, actor
    return result


def create_fixture(address):
    with ExitStack() as stack:
        owner, admin, member = [stack.enter_context(Peer(address)) for _ in range(3)]
        owner.login('alice')
        admin.login('bob')
        registered = member.request(MessageType.REGISTER_REQUEST, {
            'username': 'role_fixture_carol', 'password': 'fixture_password',
            'display_name': 'Fixture Carol', 'device_id': 'role-fixture-carol'})
        assert registered['type'] == 'register_response', 'Fixture member registration failed'
        member.credential, member.actor = registered['payload']['session_id'], registered['payload']['user_id']
        created = owner.request(MessageType.CONVERSATION_CREATE, {
            'participant_user_ids': [admin.actor, member.actor], 'title': 'Role restart fixture'})
        assert created['type'] == 'conversation_updated', 'Fixture group creation failed'
        conversation = created['payload']['conversation_id']
        updated = set_role(owner, conversation, admin.actor, 'admin')
        assert updated['type'] == 'conversation_updated', 'Owner could not promote fixture admin'
        return conversation, [(p.credential, p.actor) for p in (owner, admin, member)]


def set_role(peer, conversation, target, role):
    return peer.request(MessageType.CONVERSATION_ROLE_UPDATE_REQUEST, {
        'conversation_id': conversation, 'target_user_id': target, 'role': role})


def roles(peer, conversation):
    response = peer.request(MessageType.CONVERSATION_SYNC, {})
    assert response['type'] == 'conversation_sync', 'Persisted actor credential failed'
    return next(c['roles'] for c in response['payload']['conversations'] if c['conversation_id'] == conversation)


def denied(response, code):
    assert response['type'] == 'error' and response['payload']['code'] == code, 'Recovered group permission changed'


def verify_recovered(address, conversation, credentials, *, admin_present, demote=False):
    with ExitStack() as stack:
        owner, admin, member = peers(stack, address, credentials)
        expected = {owner.actor: 'owner', **({admin.actor: 'admin'} if admin_present else {})}
        assert roles(owner, conversation) == expected, 'Owner/admin role map did not survive restart'
        denied(set_role(admin, conversation, member.actor, 'admin'), 'conversation_permission_denied')
        denied(member.request(MessageType.CONVERSATION_REMOVE_PARTICIPANT, {
            'conversation_id': conversation, 'user_id': owner.actor}), 'conversation_permission_denied')
        denied(set_role(owner, conversation, owner.actor, 'admin'), 'conversation_owner_role_immutable')
        if demote:
            updated = set_role(owner, conversation, admin.actor, 'member')
            assert updated['type'] == 'conversation_updated' and updated['payload']['roles'] == {owner.actor: 'owner'}, 'Owner lost ability to demote'
            denied(set_role(admin, conversation, member.actor, 'admin'), 'conversation_permission_denied')


def test_real_storage(mode):
    with tempfile.TemporaryDirectory(prefix='group-role-storage-') as temp:
        args = {'state_file': str(Path(temp) / 'fixture.json')} if mode == 'json' else {'db_file': str(Path(temp) / 'fixture.sqlite')}
        with local_server(ServerApplication(**args)) as address:
            conversation, credentials = create_fixture(address)
        with local_server(ServerApplication(**args)) as address:
            verify_recovered(address, conversation, credentials, admin_present=True, demote=True)
        with local_server(ServerApplication(**args)) as address:
            verify_recovered(address, conversation, credentials, admin_present=False)


def test_process_restart():
    with tempfile.TemporaryDirectory(prefix='group-role-process-') as temp:
        directory = Path(temp)
        with process_server(directory) as (address, first):
            conversation, credentials = create_fixture(address)
        with process_server(directory) as (address, second):
            assert first != second
            verify_recovered(address, conversation, credentials, admin_present=True, demote=True)
        with process_server(directory) as (address, third):
            assert second != third
            verify_recovered(address, conversation, credentials, admin_present=False)


def test_legacy_json():
    with tempfile.TemporaryDirectory(prefix='group-role-legacy-json-') as temp:
        path = Path(temp) / 'fixture.json'
        payload = InMemoryState()._runtime_payload()
        for conversation in payload['conversations']:
            conversation.pop('roles', None)
        path.write_text(json.dumps(payload), encoding='utf-8')
        restored = InMemoryState(state_file=str(path))
        assert all(not c.roles for c in restored.conversations.values()), 'Legacy data acquired a guessed owner'


def test_legacy_sqlite():
    with tempfile.TemporaryDirectory(prefix='group-role-legacy-sqlite-') as temp:
        path = Path(temp) / 'fixture.sqlite'
        fixture = InMemoryState()
        original = fixture.conversations['conv_alice_bob']
        original.title = 'Legacy fixture retained title'
        with closing(sqlite3.connect(path)) as connection:
            connection.execute("CREATE TABLE users (user_id TEXT PRIMARY KEY, username TEXT, password_hash TEXT, display_name TEXT, two_fa_secret TEXT NOT NULL DEFAULT '')")
            connection.executemany('INSERT INTO users VALUES (?, ?, ?, ?, ?)', [
                (u.user_id, u.username, u.password_hash, u.display_name, u.two_fa_secret) for u in fixture.users.values()])
            connection.execute("CREATE TABLE conversations (conversation_id TEXT PRIMARY KEY, participant_user_ids_json TEXT, messages_json TEXT, title TEXT, read_markers_json TEXT, change_seq INTEGER, changes_json TEXT)")
            connection.execute('INSERT INTO conversations VALUES (?, ?, ?, ?, ?, ?, ?)', (
                original.conversation_id, json.dumps(original.participant_user_ids), json.dumps(original.messages),
                original.title, json.dumps(original.read_markers), original.change_seq, json.dumps(original.changes)))
            connection.commit()
        restored = InMemoryState(db_file=str(path))
        legacy = restored.conversations['conv_alice_bob']
        assert not legacy.roles and legacy.title == original.title, 'Old SQL migration assigned owner or lost title'
        assert legacy.messages == original.messages and legacy.participant_user_ids == original.participant_user_ids
        restored.save_runtime_state()
        assert not InMemoryState(db_file=str(path)).conversations['conv_alice_bob'].roles


def test_postgres_adapter_only():
    expected = {'u_alice': 'owner', 'u_bob': 'admin'}
    class Cursor(RecordingCursor):
        def __init__(self, encoded):
            super().__init__()
            self.encoded = encoded

        def fetchall(self):
            if 'FROM users' in self.query:
                return [(user, user, 'owned-fixture-hash', user, '', '', '', '', '', '[]', 0, '', 0, None, None)
                        for user in ('u_alice', 'u_bob', 'u_carol')]
            if self.query.startswith('SELECT conversation_id, title, participant_user_ids'):
                assert 'change_seq, roles' in self.query, 'PG role select missing'
                return [('fixture-group', 'Fixture', ['u_alice', 'u_bob', 'u_carol'], {}, 2,
                         json.dumps(expected) if self.encoded else expected,
                         'fixture-group-avatar', 'group', '', {}, {}, '', 0, {})]
            return []
    for encoded in (False, True):
        cursor = Cursor(encoded)
        class Connection:
            def cursor(self):
                return nullcontext(cursor)
        repository = PostgresStateRepository('unused-owned-adapter-fixture')
        with patch.object(repository, '_connect', side_effect=lambda: nullcontext(Connection())):
            repository.save({'conversations': [{'conversation_id': 'fixture-group', 'roles': expected}]})
            bulk = [params for sql, params, many in cursor.calls if many and sql.startswith('INSERT INTO conversations')]
            assert bulk and json.loads(bulk[-1][0][5]) == expected, 'PG role bulk arguments lost map'
            row = repository.load()['conversations'][0]
            assert row['roles'] == expected, 'PG role row decode lost map'
            assert row['avatar_attachment_id'] == 'fixture-group-avatar'
            assert any('ALTER TABLE conversations ADD COLUMN IF NOT EXISTS roles JSONB' in sql for sql, _, _ in cursor.calls), 'PG additive role migration absent'
            assert any('INSERT INTO schema_migrations' in sql and params[0] == POSTGRES_SCHEMA_VERSION for sql, params, _ in cursor.calls)


def main():
    cases = [lambda: test_real_storage('json'), lambda: test_real_storage('sqlite'),
             test_process_restart, test_legacy_json, test_legacy_sqlite, test_postgres_adapter_only]
    for index, case in enumerate(cases, 1):
        case()
        print(f'[ok] role persistence scenario {index}')
    print('passed 6/6; real TCP/local storage/process permissions; PG adapter fixture only')


if __name__ == '__main__':
    main()
