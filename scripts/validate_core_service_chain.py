"""Current portable C++ core + actual Python process/SQLite recovery chain.

Use --binary to select the exact build under test. CI supplies the just-built
path; the sweep explicitly skips this entry when no backing executable exists.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import queue
import re
import subprocess
import sys
import tempfile
import threading

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO))
from scripts.validate_connection_resume import Peer, process_server, send
from server.server.protocol import MessageType
from scripts.validate_sticker_library import upload_sticker


def find_binary():
    explicit = os.environ.get('TELEGRAM_CORE_SERVICE_CHAIN_BINARY')
    if explicit:
        return Path(explicit)
    # Match the sweep's build*/client/src/{configuration} inventory.
    for build in sorted(REPO.glob('build*')):
        for config in ('', 'Release', 'Debug'):
            for suffix in (('.exe',) if sys.platform == 'win32' else ('',)):
                candidate = build / 'client' / 'src' / config / ('core_service_chain_test' + suffix)
                if candidate.is_file():
                    return candidate
    return None


def wait_line(lines):
    try:
        line = lines.get(timeout=20)
    except queue.Empty:
        raise AssertionError('Owned C++ core process timed out') from None
    assert line is not None, 'Owned C++ core process ended before its next checkpoint'
    return line


def validate(binary):
    expected = 'core \u4e2d\u6587 \U0001f642 "quoted" \\path\nsecond line'
    with tempfile.TemporaryDirectory(prefix='cpp-core-service-chain-') as temp:
        directory = Path(temp)
        cache = directory / 'cache'
        cache.mkdir()
        child = None
        reader = None
        output = []
        lines = queue.Queue()
        try:
            # Seed only the first process; the replacement must load entitlement.
            with process_server(directory, premium_users=("u_alice",)) as (address, before_pid):
                with Peer(address) as publisher:
                    publisher.login("bob")
                    source = upload_sticker(publisher)
                    published = publisher.request(MessageType.STICKER_SET_PUBLISH_REQUEST, {
                        "actor": publisher.actor, "title": "Core sticker library", "short_name": "core_sticker_library",
                        "attachment_ids": [source["attachment_id"]],
                    })
                    assert published["type"] == "sticker_set_publish_response", published["payload"]
                child = subprocess.Popen([str(binary), str(address[1]), str(cache)], cwd=REPO,
                                         stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                         stderr=subprocess.STDOUT, text=True, encoding='utf-8')

                def capture():
                    for line in child.stdout:
                        output.append(line.rstrip())
                        lines.put(line.rstrip())
                    lines.put(None)

                reader = threading.Thread(target=capture, daemon=True)
                reader.start()
                ready = wait_line(lines)
                match = re.fullmatch(r'ready ([A-Za-z0-9_-]+)', ready)
                assert match, 'C++ core failed before cache/restart checkpoint'
                original = match.group(1)
                # Independently decode the real C++ cache with Python's parser.
                cache_versions = []
                for user in ('alice', 'bob'):
                    state = json.loads((cache / (user + '.json')).read_text(encoding='utf-8'))
                    assert state['account_scope'] == 'core-chain/' + user
                    assert state['current_user_id'] == 'u_' + user
                    conversation = next(c for c in state['conversations'] if c['conversation_id'] == 'conv_alice_bob')
                    messages = [m for m in conversation['messages'] if m['message_id'] == original]
                    assert len(messages) == 1 and messages[0]['text'] == expected, 'C++ cache changed canonical UTF-8/escaping'
                    assert isinstance(conversation['sync_version'], int) and conversation['sync_version'] >= 0
                    cache_versions.append(conversation['sync_version'])
                with Peer(address) as alice, Peer(address) as bob:
                    alice.login('alice')
                    bob.login('bob')
                    authoritative = alice.request(MessageType.CONVERSATION_SYNC, {})['payload']
                    conversation = next(c for c in authoritative['conversations'] if c['conversation_id'] == 'conv_alice_bob')
                    assert next(m for m in conversation['messages'] if m['message_id'] == original)['text'] == expected
                    # Ordinary sends use the message cursor; mutation version
                    # can legitimately remain zero until an edit/read change.
                    assert all(v == conversation['version'] for v in cache_versions), 'C++ cache changed authoritative mutation version'
                    edited = alice.request(MessageType.MESSAGE_EDIT_FORMATTED, {
                        'conversation_id': 'conv_alice_bob', 'message_id': original,
                        'text': 'edited while C++ disconnected',
                        'formatting': {'spans': [{'offset': 0, 'length': 6, 'tags': '__'}], 'blocks': []}})
                    assert edited['type'] == 'message_edited', 'Offline edit failed'
                    offline = send(alice, 'offline silent reply', silent=True, reply_to_message_id=original)
                    marked = bob.request(MessageType.MESSAGE_READ, {
                        'conversation_id': 'conv_alice_bob', 'message_id': offline['message_id']})
                    assert marked['type'] == 'message_read_update', 'Offline read marker failed'
            modes = ("before", "foreign", "stale", "after")
            with process_server(directory, personal_fault_modes=modes) as (address, after_pid):
                assert before_pid != after_pid, 'Actual Python service process was not replaced'
                child.stdin.write(f"{address[1]} {original} {offline['message_id']}\n")
                child.stdin.flush()
                assert wait_line(lines) == 'template restart verified', (
                    'Current C++ binary did not verify the template/bytes/cleared-receipt restart path'
                )
                assert wait_line(lines) == 'automatic sticker restart verified', (
                    'Current C++ binary did not verify the automatic rule/copy/cooldown restart path'
                )
                assert wait_line(lines) == 'GIF template restart verified', (
                    'Current C++ binary did not verify GIF asset/caption/manual-auto bytes through actual PID replacement'
                )
                assert wait_line(lines) == 'photo template restart verified', (
                    'Current C++ binary did not verify private photo upload/replay/bytes/deletion after PID replacement'
                )
                assert wait_line(lines) == 'private template range restart verified', (
                    'Current C++ binary did not verify the existing private bounded downloader and ref revocation'
                )
                assert wait_line(lines) == 'file template restart verified', (
                    'Current C++ binary did not verify original file upload/receipt/caption/recipient bytes after PID replacement'
                )
                for mode in modes:
                    assert wait_line(lines) == f'personal channel {mode} verified', (
                        f'C++ personal channel {mode} acknowledgement boundary failed'
                    )
                assert wait_line(lines) == 'personal channel persistence ready', (
                    'C++ core did not pause before its existing account deletion checks'
                )
            faults = json.loads((directory / "personal-channel-faults.json").read_text(encoding="utf-8"))
            assert [event["mode"] for event in faults] == list(modes)
            for event in faults:
                assert event["actor"] == "u_alice"
                assert event["clear_requests"] == 4, "SDK resubmitted an uncertain clear"
                increment = 0 if event["mode"] == "before" else 1
                assert event["after_revision"] == event["before_revision"] + increment
            with process_server(directory) as (address, cleared_pid):
                assert cleared_pid not in (before_pid, after_pid)
                child.stdin.write(f"{address[1]}\n")
                child.stdin.flush()
                assert wait_line(lines) == 'personal channel persistence verified', (
                    'Current C++ binary did not verify the durable cleared channel'
                )
                assert wait_line(lines) == 'complete', 'C++ cache/delta/post-restart push chain failed'
                assert child.wait(timeout=8) == 0, 'C++ core process failed after checkpoint'
            reader.join(5)
            assert not reader.is_alive(), 'Owned output reader did not finish'
            return {'service_pid_before': before_pid, 'service_pid_after': after_pid,
                    'cached_mutation_versions': cache_versions, 'personal_channel_faults': faults,
                    'personal_channel_restart_pid': cleared_pid}
        except Exception:
            # Fixtures must never expose bearer credentials, even on failure.
            for line in output:
                print(re.sub(r'sess_v2_[A-Za-z0-9_-]{43}', '[fixture-session-redacted]', line), file=sys.stderr)
            raise
        finally:
            if child is not None:
                if child.poll() is None:
                    child.terminate()  # Only this fixture's child.
                    try:
                        child.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        child.kill()
                        child.wait(timeout=5)
                child.stdin.close()
                if reader is not None:
                    reader.join(5)
                child.stdout.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', type=Path, default=find_binary())
    args = parser.parse_args()
    if args.binary is None or not args.binary.is_file():
        parser.error('Build core_service_chain_test and supply --binary; no current executable found')
    binary = args.binary.resolve()
    report = validate(binary)
    print('[ok] current C++ ChatBackend/ChatStore + Python process restart + SQLite/cache/incremental/new-push chain')
    print('binary sha256: ' + hashlib.sha256(binary.read_bytes()).hexdigest())
    print('fixture observations: ' + json.dumps(report, sort_keys=True))
    print('[ok] personal channel clear kept request-loss/foreign/stale states as failures; '
          'committed lost acknowledgement recovered without replaying the mutation; '
          'cleared state survived another actual service process restart')
    print('[ok] typed mixed sticker template and recipient bytes survived service PID replacement; '
          'cleared Saved batch replay stayed empty')
    print('[ok] mixed automatic rule, recipient copy and cooldown survived actual service PID replacement')
    print('[ok] private GIF template/caption and manual/automatic copy bytes survived actual service PID replacement')
    print('[ok] typed photo upload froze caller intent; durable replay, private/recipient bytes and '
          'deleted-template retry survived actual service PID replacement')
    print('[ok] existing bounded downloader retained private photo bytes/metadata and owner isolation; '
          'removing the final reference revoked the next range, including EOF')
    print('[ok] original opaque file upload froze caller intent and preserved forced-file recipient bytes; '
          'durable retry/current caption/deletion survived actual service PID replacement')
    print('scope: graceful service process restart and Store reload; backend credentials retained '
          'in memory; Premium is declared first-process fixture data, not a purchase flow')


if __name__ == '__main__':
    main()
