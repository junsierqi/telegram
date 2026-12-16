"""Owned real JSON/SQLite/TCP second-factor restart regressions.

The PostgreSQL cursor scenario checks adapter statements/parameters only;
it is deliberately not evidence of an actual PostgreSQL deployment.
No generated enrollment secret, code or bearer credential is printed.
"""
from __future__ import annotations

from contextlib import closing, nullcontext
import json
from pathlib import Path
import sqlite3
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import Peer, local_server, process_server
from server.server.app import ServerApplication
from server.server.crypto import hash_password
from server.server.protocol import MessageType
from server.server.repositories import POSTGRES_SCHEMA_VERSION, PostgresStateRepository
from server.server.services.two_fa import generate_totp_code


def auth(peer, code=None):
    payload = {'username': 'alice', 'password': 'alice_pw',
               'device_id': 'twofa-persistence-' + str(peer.sequence)}
    if code is not None:
        payload['two_fa_code'] = code
    return peer.request(MessageType.LOGIN_REQUEST, payload)


def error(response, expected):
    assert response['type'] == 'error' and response['payload']['code'] == expected, 'Second-factor requirement changed'


def enroll(peer):
    peer.login('alice')
    response = peer.request(MessageType.TWO_FA_ENABLE_REQUEST, {})
    assert response['type'] == 'two_fa_enable_response', 'Enrollment failed'
    secret = response['payload']['secret']
    response = peer.request(MessageType.TWO_FA_VERIFY_REQUEST, {'code': generate_totp_code(secret)})
    assert response['type'] == 'two_fa_verify_response' and response['payload']['enabled'], 'Enrollment not confirmed'
    error(auth(peer), 'two_fa_required')
    return secret


def verify_and_disable(peer, secret):
    error(auth(peer), 'two_fa_required')
    error(auth(peer, 'not-a-code'), 'invalid_two_fa_code')
    response = auth(peer, generate_totp_code(secret))
    assert response['type'] == 'login_response', 'Valid second factor failed after restart'
    peer.credential = response['payload']['session_id']
    peer.actor = response['payload']['user_id']
    disabled = peer.request(MessageType.TWO_FA_DISABLE_REQUEST, {'code': generate_totp_code(secret)})
    assert disabled['type'] == 'two_fa_disable_response' and not disabled['payload']['enabled'], 'Disable failed'


def test_real_storage_lifecycle(mode):
    with tempfile.TemporaryDirectory(prefix='twofa-storage-') as temp:
        args = {'state_file': str(Path(temp) / 'fixture.json')} if mode == 'json' else {'db_file': str(Path(temp) / 'fixture.sqlite')}
        app = ServerApplication(**args)
        with local_server(app) as address, Peer(address) as peer:
            secret = enroll(peer)
        restored = ServerApplication(**args)
        assert restored.two_fa_service.is_enabled('u_alice'), 'Confirmed enrollment disappeared'
        with local_server(restored) as address, Peer(address) as peer:
            verify_and_disable(peer, secret)
        disabled = ServerApplication(**args)
        assert not disabled.two_fa_service.is_enabled('u_alice'), 'Disabled enrollment returned'
        with local_server(disabled) as address, Peer(address) as peer:
            assert auth(peer)['type'] == 'login_response', 'Disabled second factor still required'


def test_old_json_without_field():
    with tempfile.TemporaryDirectory(prefix='twofa-old-json-') as temp:
        path = Path(temp) / 'fixture.json'
        payload = ServerApplication().state._runtime_payload()
        for user in payload['users']:
            user.pop('two_fa_secret', None)
        path.write_text(json.dumps(payload), encoding='utf-8')
        app = ServerApplication(state_file=str(path))
        assert not app.two_fa_service.is_enabled('u_alice')
        with local_server(app) as address, Peer(address) as peer:
            assert auth(peer)['type'] == 'login_response', 'Legacy JSON credentials changed'


def test_old_sqlite_additive_migration():
    with tempfile.TemporaryDirectory(prefix='twofa-old-sqlite-') as temp:
        path = Path(temp) / 'fixture.sqlite'
        original_hash = hash_password('alice_pw')
        with closing(sqlite3.connect(path)) as connection:
            connection.execute('CREATE TABLE users (user_id TEXT PRIMARY KEY, username TEXT NOT NULL, password_hash TEXT NOT NULL, display_name TEXT NOT NULL)')
            connection.execute('INSERT INTO users VALUES (?, ?, ?, ?)', ('u_alice', 'alice', original_hash, 'Original fixture name'))
            connection.commit()
        app = ServerApplication(db_file=str(path))
        assert app.state.users['u_alice'].password_hash == original_hash
        assert app.state.users['u_alice'].display_name == 'Original fixture name'
        assert not app.two_fa_service.is_enabled('u_alice')
        with closing(sqlite3.connect(path)) as connection:
            assert connection.execute('SELECT two_fa_secret FROM users WHERE user_id = ?', ('u_alice',)).fetchone() == ('',), 'Legacy SQL migration did not use empty default'
        with local_server(app) as address, Peer(address) as peer:
            secret = enroll(peer)
        # Repeat migration on the populated new schema must not reset secret.
        restored = ServerApplication(db_file=str(path))
        assert restored.state.users['u_alice'].two_fa_secret == secret, 'Repeated migration erased enrollment'


def test_unconfirmed_enrollment_remains_volatile():
    with tempfile.TemporaryDirectory(prefix='twofa-pending-') as temp:
        for mode in ('json', 'sqlite'):
            args = {'state_file': str(Path(temp) / 'fixture.json')} if mode == 'json' else {'db_file': str(Path(temp) / 'fixture.sqlite')}
            app = ServerApplication(**args)
            with local_server(app) as address, Peer(address) as peer:
                peer.login('alice')
                assert peer.request(MessageType.TWO_FA_ENABLE_REQUEST, {})['type'] == 'two_fa_enable_response'
            restored = ServerApplication(**args)
            assert not restored.two_fa_service.is_enabled('u_alice'), 'Unconfirmed enrollment became active'


def test_actual_process_restart():
    with tempfile.TemporaryDirectory(prefix='twofa-process-restart-') as temp:
        directory = Path(temp)
        with process_server(directory) as (address, before):
            with Peer(address) as peer:
                secret = enroll(peer)
        with process_server(directory) as (address, after):
            assert before != after, 'Actual service process was not replaced'
            with Peer(address) as peer:
                verify_and_disable(peer, secret)
        with process_server(directory) as (address, disabled):
            assert disabled != after
            with Peer(address) as peer:
                assert auth(peer)['type'] == 'login_response', 'Disable did not survive another process restart'


class RecordingCursor:
    """Parameter/row fixture only; does not execute or interpret PostgreSQL."""
    def __init__(self):
        self.calls = []
        self.query = ''
        self.fixture_secret = 'owned-adapter-fixture-value'

    def execute(self, query, params=None):
        self.query = ' '.join(query.split())
        self.calls.append((self.query, params, False))

    def executemany(self, query, rows):
        self.calls.append((' '.join(query.split()), list(rows), True))

    def fetchall(self):
        if 'FROM users' in self.query:
            assert 'two_fa_secret' in self.query, 'PG adapter did not select enrollment field'
            return [('u_fixture', 'fixture', 'fixture-hash', 'Fixture', self.fixture_secret,
                     'fixture-avatar', 'fixture@example.test', '', '', '[]', 0, '', 0, None, None)]
        return []

    def fetchone(self):
        if self.query == "SELECT COALESCE(MAX(version), 0) FROM schema_migrations":
            return (POSTGRES_SCHEMA_VERSION - 1,)
        return None


def test_postgres_adapter_contract_only():
    cursor = RecordingCursor()
    class Connection:
        def cursor(self):
            return nullcontext(cursor)
    repository = PostgresStateRepository('unused-owned-adapter-fixture')
    with patch.object(repository, '_connect', side_effect=lambda: nullcontext(Connection())):
        record = {'user_id': 'u_fixture', 'username': 'fixture', 'password_hash': 'fixture-hash',
                  'display_name': 'Fixture', 'two_fa_secret': cursor.fixture_secret}
        repository.save({'users': [record]})
        bulk = [params for sql, params, many in cursor.calls if many and sql.startswith('INSERT INTO users')]
        assert bulk and bulk[-1][0][4] == cursor.fixture_secret, 'PG bulk arguments lost enrollment'
        restored = repository.load()
        assert restored['users'][0]['avatar_attachment_id'] == 'fixture-avatar'
        assert restored['users'][0]['two_fa_secret'] == cursor.fixture_secret, 'PG row mapping lost enrollment'
        for value, supplied in [(cursor.fixture_secret, True), ('', True), (None, False)]:
            update = dict(record)
            if supplied:
                update['two_fa_secret'] = value
            else:
                update.pop('two_fa_secret')
            repository.upsert_user(update)
            sql, params, _ = cursor.calls[-1]
            assert params['two_fa_secret'] == value and 'COALESCE(%(two_fa_secret)s, users.two_fa_secret)' in sql, 'Partial PG upsert can erase existing enrollment'
            assert ('two_fa_secret' in update) == supplied, 'PG adapter mutated caller record'
        assert any('ALTER TABLE users ADD COLUMN IF NOT EXISTS two_fa_secret' in sql for sql, _, _ in cursor.calls), 'PG additive migration missing'
        assert any('INSERT INTO schema_migrations' in sql and params[0] == POSTGRES_SCHEMA_VERSION for sql, params, _ in cursor.calls), 'PG migration version not recorded'


def main():
    cases = [lambda: test_real_storage_lifecycle('json'), lambda: test_real_storage_lifecycle('sqlite'),
             test_old_json_without_field, test_old_sqlite_additive_migration,
             test_unconfirmed_enrollment_remains_volatile, test_actual_process_restart,
             test_postgres_adapter_contract_only]
    for index, case in enumerate(cases, 1):
        case()
        print(f'[ok] second-factor persistence scenario {index}')
    print('passed 7/7; actual JSON/SQLite/TCP/process paths; PG cursor fixture is adapter-only')


if __name__ == '__main__':
    main()
