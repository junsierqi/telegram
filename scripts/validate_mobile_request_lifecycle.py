"""Actual Qt bridge account/lifetime checks with controlled real TCP barriers."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import queue
import subprocess
import sys
import threading

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO))
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer


@contextmanager
def local_server(app):
    failures = []
    with ThreadedControlPlaneServer(('127.0.0.1', 0), app) as server:
        # Drain our owned handlers at teardown, after releasing every barrier
        # and ending the C++ child. Socket resets are expected in destroy cases.
        server.daemon_threads = False

        def handle_error(_request, _address):
            error = sys.exception()
            if not isinstance(error, ConnectionError):
                failures.append(type(error).__name__)

        server.handle_error = handle_error
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            yield server.server_address
        finally:
            server.shutdown()
            thread.join(5)
            assert not thread.is_alive(), 'Owned accept thread did not stop'
    assert not failures, 'Unexpected owned server handler errors: ' + ', '.join(failures)


def find_binary():
    explicit = os.environ.get('TELEGRAM_MOBILE_LIFECYCLE_BINARY')
    if explicit:
        return Path(explicit)
    for build in sorted(REPO.glob('build*')):
        for config in ('', 'Release', 'Debug'):
            suffix = '.exe' if sys.platform == 'win32' else ''
            candidate = build / 'client' / 'src' / config / ('mobile_request_lifecycle_test' + suffix)
            if candidate.is_file():
                return candidate
    return None


def check(binary, mode):
    app = ServerApplication()
    dispatch = app.dispatch
    reached, release = threading.Event(), threading.Event()
    hold_login = mode in ('login', 'destroy-login')
    observed_types = []

    def controlled(message, **dispatch_options):
        observed_types.append(message.get('type'))
        if ((hold_login and message.get('type') == 'login_request' and
             message.get('payload', {}).get('username') == 'alice') or
            (not hold_login and message.get('type') == 'profile_get_request' and
             message.get('actor_user_id') == 'u_alice')):
            reached.set()
            assert release.wait(15), 'Owned held request did not get released'
        return dispatch(message, **dispatch_options)

    app.dispatch = controlled
    output = []
    lines = queue.Queue()
    with local_server(app) as address:
        child = subprocess.Popen([str(binary), str(address[1]), mode], cwd=REPO,
                                 stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                 stderr=subprocess.STDOUT, text=True, encoding='utf-8')

        def read():
            for line in child.stdout:
                output.append(line.rstrip())
                lines.put(line.rstrip())
            lines.put(None)

        reader = threading.Thread(target=read, daemon=True)
        reader.start()

        def command(value):
            child.stdin.write(value + '\n')
            child.stdin.flush()

        def expect(value):
            try:
                actual = lines.get(timeout=10)
            except queue.Empty:
                raise AssertionError('Owned Qt bridge checkpoint timed out') from None
            assert actual == value, 'Unexpected Qt bridge lifecycle checkpoint: ' + str(actual)

        try:
            expect('ready')
            command('alice')
            if not hold_login:
                expect('identity u_alice')
                command('profile')
            assert reached.wait(10), (
                f'Actual {mode} RPC did not reach controlled server '
                f'(child status: {child.poll()}, request types: {observed_types})'
            )
            if mode.startswith('destroy'):
                command('destroy')
                expect('destroyed')
                release.set()
            else:
                command('bob')
                expect('identity u_bob')
                release.set()
                if mode == 'profile':
                    command('profile')
                    expect('profile u_bob')
            command('finish')
            child.stdin.close()
            expect('complete')
            assert child.wait(timeout=8) == 0, 'Qt bridge lifecycle process failed'
            reader.join(5)
            assert not reader.is_alive(), 'Owned Qt fixture output reader did not finish'
        except Exception:
            # The C++ fixture emits only public identity/checkpoint values.
            print('\n'.join(output), file=sys.stderr)
            raise
        finally:
            release.set()
            if child.poll() is None:
                child.terminate()  # Only the child created by this fixture.
                try:
                    child.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait(timeout=5)
            if not child.stdin.closed:
                child.stdin.close()
            reader.join(5)
            child.stdout.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', type=Path, default=find_binary())
    args = parser.parse_args()
    if args.binary is None or not args.binary.is_file():
        parser.error('Build mobile_request_lifecycle_test and provide --binary')
    for mode in ('login', 'profile', 'destroy-login', 'destroy-profile'):
        check(args.binary.resolve(), mode)
        print('[ok] actual Qt bridge ' + mode + '; context epoch/receiver/drain checks included')
    print('passed 4/4 real TCP/Qt lifecycle scenarios; no native device or full cancellation claim')


if __name__ == '__main__':
    main()
