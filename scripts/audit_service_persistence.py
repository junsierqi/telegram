"""Inspect representative authoritative state codecs using owned temp files.

This is a diagnostic, not a passing validator: exit 2 means durable categories
were lost. Direct trusted model fixtures test JSON/SQLite save/reload only,
not API permissions, transactions, process recovery, PostgreSQL or native UI.
The report contains category/status information and never fixture values.
"""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
from dataclasses import asdict
import json
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from server.server.state import (
    AttachmentRecord, BlockedUserEntry, CallRecord, ConversationMuteEntry,
    DraftRecord, InMemoryState, PushTokenRecord, RemoteSessionRecord, SessionRecord,
)


def populate_fixture(state: InMemoryState) -> None:
    user = state.users['u_alice']
    user.display_name = 'Codec fixture Alice'
    user.two_fa_secret = base64.b32encode(b'owned-codec-fixture!!').decode('ascii').rstrip('=')
    user.avatar_attachment_id = 'fixture-avatar'
    conversation = state.conversations['conv_alice_bob']
    conversation.title = 'Codec fixture conversation'
    conversation.avatar_attachment_id = 'fixture-group-avatar'
    conversation.roles = {'u_alice': 'owner', 'u_bob': 'member'}
    last = conversation.messages[-1]['message_id']
    conversation.read_markers = {'u_bob': last}
    conversation.change_seq = 1
    conversation.changes = [{'version': 1, 'kind': 'read_marker',
                             'reader_user_id': 'u_bob', 'last_read_message_id': last}]
    device = next(key for key, value in state.devices.items() if value.user_id == 'u_alice')
    state.sessions['fixture-session'] = SessionRecord('fixture-session', 'u_alice', device, 1700000000.25)
    bob_device = next(key for key, value in state.devices.items() if value.user_id == 'u_bob')
    state.remote_sessions['fixture-remote'] = RemoteSessionRecord(
        'fixture-remote', 'u_alice', device, 'u_bob', bob_device,
        'active', '127.0.0.1:1', 'fixture', base64.b64encode(b'x' * 32).decode('ascii'))
    state.attachments['fixture-attachment'] = AttachmentRecord(
        'fixture-attachment', 'conv_alice_bob', 'u_alice', 'fixture.txt', 'text/plain',
        3, base64.b64encode(b'abc').decode('ascii'), '')
    state.contacts = {'u_alice': ['u_bob']}
    state.contact_aliases = {'u_alice': {'u_bob': 'Codec alias'}}
    state.conversation_reports = [{'reporter_user_id': 'u_alice', 'conversation_id': 'conv_alice_bob',
                                   'reason': 'fixture', 'comment': '', 'created_at_ms': 1700000000000}]
    state.account_settings = {'u_alice': {'notifications_enabled': False}}
    state.account_features = {'u_alice': {'emoji_status': 'fixture'}}
    state.push_tokens = [PushTokenRecord('u_alice', device, 'fcm', 'fixture-not-real-token', 1700000000000)]
    state.blocked_users = {'u_alice': [BlockedUserEntry('u_bob', 1700000000000)]}
    state.conversation_mutes = {('u_alice', 'conv_alice_bob'): ConversationMuteEntry('u_alice', 'conv_alice_bob', -1)}
    state.drafts = {('u_alice', 'conv_alice_bob'): DraftRecord('u_alice', 'conv_alice_bob', 'codec draft', '', 1700000000000)}
    state.pinned_conversations = {'u_alice': {'conv_alice_bob'}}
    state.archived_conversations = {'u_alice': {'conv_alice_bob'}}
    state.calls['fixture-call'] = CallRecord('fixture-call', 'u_alice', 'fixture-device',
                                             'u_bob', 'fixture-peer', 'audio', 'ringing')


def capture(state: InMemoryState) -> dict:
    user = asdict(state.users['u_alice'])
    conversation = asdict(state.conversations['conv_alice_bob'])
    result = {
        'users_core': {k: v for k, v in user.items() if k not in ('two_fa_secret', 'avatar_attachment_id')},
        'users_two_factor': user['two_fa_secret'], 'users_avatar': user['avatar_attachment_id'],
        'conversation_core': {k: v for k, v in conversation.items() if k not in ('avatar_attachment_id', 'roles')},
        'conversation_avatar': conversation['avatar_attachment_id'], 'conversation_roles': conversation['roles'],
    }
    for name in ('devices', 'sessions', 'remote_sessions', 'contacts', 'contact_aliases',
                 'conversation_reports', 'account_settings', 'account_features', 'attachments',
                 'push_tokens', 'blocked_users', 'conversation_mutes', 'drafts',
                 'pinned_conversations', 'archived_conversations', 'calls'):
        result[name] = getattr(state, name)
    return deepcopy(result)


def audit() -> dict:
    rows = []
    with tempfile.TemporaryDirectory(prefix='service-codec-audit-') as temp:
        for mode in ('json', 'sqlite'):
            args = {'state_file': str(Path(temp) / 'fixture.json')} if mode == 'json' else {'db_file': str(Path(temp) / 'fixture.sqlite')}
            state = InMemoryState(**args)
            populate_fixture(state)
            before = capture(state)
            state.save_runtime_state()
            after = capture(InMemoryState(**args))
            for category, expected in before.items():
                rows.append({'storage': mode, 'category': category,
                             'durability': 'transient' if category == 'calls' else 'durable-required',
                             'round_trip': expected == after[category]})
    missing = {mode: [r['category'] for r in rows if r['storage'] == mode and
                      r['durability'] == 'durable-required' and not r['round_trip']]
               for mode in ('json', 'sqlite')}
    return {'audit_version': 1,
            'scope': 'trusted representative codec fixtures; real JSON/SQLite save/reload only; no API/transaction/process/PG/native acceptance',
            'missing_durable_categories': missing, 'rows': rows}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, help='Write the category-only JSON report to this file')
    args = parser.parse_args()
    report = audit()
    rendered = json.dumps(report, ensure_ascii=False, indent=2) + '\n'
    if args.output:
        args.output.write_text(rendered, encoding='utf-8')
    else:
        print(rendered, end='')
    return 2 if any(report['missing_durable_categories'].values()) else 0


if __name__ == '__main__':
    raise SystemExit(main())
