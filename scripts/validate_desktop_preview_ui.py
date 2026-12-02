"""Exercise the actual Qt frontend with its isolated in-memory provider."""
from __future__ import annotations
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
from desktop_capture_diagnostics import preserve_failed_capture
from validate_desktop_prepared_archive import verify_archive_fixtures

REPO = Path(__file__).resolve().parent.parent

def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()

def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--binary', type=Path, default=REPO / 'build-codex-verify/client/src/Debug/app_desktop.exe')
    parser.add_argument('--output-dir', type=Path)
    modes=parser.add_mutually_exclusive_group()
    modes.add_argument('--security', action='store_true', help='exercise source local passcode and cloud password frontend steps without credential persistence')
    modes.add_argument('--files', action='store_true', help='exercise prepared document confirmation, cancel, captions and actor guards')
    modes.add_argument('--stash', action='store_true', help='exercise local compose stash exchange, menus and kept draft submission')
    modes.add_argument('--timeline', action='store_true', help='exercise native timeline JumpDown thresholds, animation, unread destination and local interaction')
    modes.add_argument('--shortcuts', action='store_true', help='exercise source shortcut recording, conflicts and reset without persistent writes')
    modes.add_argument('--tray', action='store_true', help='exercise hidden native tray unread state; no shell registration')
    modes.add_argument('--boost', action='store_true', help='exercise native Boost group/channel frontend')
    modes.add_argument('--checklist', action='store_true', help='exercise native Checklist creation frontend')
    modes.add_argument('--manage', action='store_true', help='exercise creator-only group/channel information editing')
    modes.add_argument('--login', action='store_true', help='exercise welcome, countries, code, password and Back without a real account')
    modes.add_argument('--profile', action='store_true', help='exercise the same Edit Name checks as the full suite, using isolated preview only')
    modes.add_argument('--contacts', action='store_true', help='exercise shared contact-note limits with isolated preview only')
    modes.add_argument('--quotes', action='store_true', help='exercise actual collapsed quote objects, full snapshots, clipboard, undo, editor ranges and caption retention')
    modes.add_argument('--polls', action='store_true', help='exercise native poll field formatting, private clipboard, option navigation, media and retained draft')
    modes.add_argument('--gifts', action='store_true', help='exercise native gift catalog, rich message preview, retained formatting and isolated gifting')
    modes.add_argument('--format', action='store_true', help='exercise native rich text tags, menus, snapshots, undo, captions and retained unsupported transport')
    modes.add_argument('--mime', action='store_true', help='exercise actual composer clipboard,selection,owned attachment and Cancel lifecycle')
    modes.add_argument('--covers', action='store_true', help='exercise actual video cover menu/editor/cache/Cancel/stale state with a regular video fixture')
    modes.add_argument('--typing', action='store_true', help='exercise native send-action header/sidebar, groups, source clocks and isolated actor expiry')
    modes.add_argument('--power', action='store_true', help='exercise shared native Power Usage frontend with isolated preview only')
    modes.add_argument('--sharing', action='store_true', help='exercise source sharing confirmation,preview protection and stale actor guards without remote mutations')
    modes.add_argument('--notifications', action='store_true', help='exercise notification preview, split rows, positioning and local persistence without OS notifications')
    modes.add_argument('--menus', action='store_true', help='exercise native popup flags,typed surfaces,geometry and keyboard submenu;full action scenarios remain in calls/full suites')
    modes.add_argument('--calls', action='store_true', help='exercise native Calls history, menus, contact selection and isolated unavailable calls')
    modes.add_argument('--media', action='store_true', help='exercise shared native media settings with isolated device fixtures and no hardware')
    modes.add_argument('--birthday', action='store_true', help='exercise shared contact birthday drums with isolated preview only')
    modes.add_argument('--group', action='store_true', help='exercise source group options/auto-delete picker and preview creation without production mutations')
    modes.add_argument('--colors', action='store_true', help='exercise account Profile/Name color previews and isolated local style drafts')
    modes.add_argument('--proxy', action='store_true', help='exercise native proxy keyboard, type editors and sponsored content with isolated preview only')
    modes.add_argument('--photo', action='store_true', help='exercise native photo crop/transform/local preview and capability-disabled contact saving')
    modes.add_argument('--language', action='store_true', help='exercise native language search/selection and short-window scrolling without cloud packs')
    modes.add_argument('--channel', action='store_true', help='exercise source multiline channel description, limits and preview creation')
    parser.add_argument('--theme', choices=('light', 'dark'), default='light')
    parser.add_argument('--platform', choices=('offscreen', 'windows'), default='offscreen', help='Qt platform for isolated native frontend checks')
    parser.add_argument('--scale-factor', type=float, default=1, help='Qt scale for actual high-DPR controls and screenshots')
    # The expanded photo/language suite completed in301.7s in pass176.
    # Keep a bounded margin without dropping checks or changing pixel limits.
    parser.add_argument('--timeout', type=int, default=360, help='bounded time for the complete multi-page Qt interaction suite')
    parser.add_argument('--qt-bin', type=Path, default=os.environ.get('TELEGRAM_QT_BIN'), help='Qt SDK bin directory; overrides the legacy default')
    parser.add_argument('--expected-qt-version', help='Require matching compiled and loaded Qt versions')
    parser.add_argument('--video-fixture', type=Path, help='Additional local video for sustained files/editor lifecycle regression; recorded by content hash')
    parser.add_argument('--cover-video-fixture', type=Path, help='Regular video with audio for actual external-cover checks; hash-bound separately from GIFv lifecycle fixture')
    args = parser.parse_args()
    if args.video_fixture and (not args.files or not args.video_fixture.is_file()):
        parser.error('--video-fixture requires --files and an existing local video')
    if args.cover_video_fixture and (not (args.covers or args.files) or not args.cover_video_fixture.is_file()):
        parser.error('--cover-video-fixture requires --covers or --files and an existing local video')
    if args.covers and not args.cover_video_fixture:
        parser.error('--covers requires --cover-video-fixture')
    if args.qt_bin and not (args.qt_bin / 'Qt6Core.dll').is_file():
        parser.error('--qt-bin must contain Qt6Core.dll')
    if args.timeout <= 0:
        parser.error('--timeout must be positive')
    if not .5 <= args.scale_factor <= 4:
        parser.error('--scale-factor must be between 0.5 and 4')
    if not args.binary.is_file():
        raise SystemExit('Build app_desktop first.')
    suffix = '-quotes' if args.quotes else '-polls' if args.polls else '-gifts' if args.gifts else '-format' if args.format else '-timeline' if args.timeline else '-shortcuts' if args.shortcuts else ('-tray' if args.tray else '-boost' if args.boost else '-checklist' if args.checklist else '-manage' if args.manage else '-sharing' if args.sharing else '-notifications' if args.notifications else '-calls' if args.calls else '-colors' if args.colors else '-proxy' if args.proxy else '-login' if args.login else '-profile' if args.profile else '-contacts' if args.contacts else '-mime' if args.mime else '-covers' if args.covers else '-typing' if args.typing else '-power' if args.power else '-media' if args.media else '-birthday' if args.birthday else '-group' if args.group else '-photo' if args.photo else '-language' if args.language else '-channel' if args.channel else '') + ('-dark' if args.theme == 'dark' else '')
    args.output_dir = args.output_dir or REPO / ('artifacts/desktop-ui5-preview' + suffix + ('-windows' if args.platform == 'windows' else ''))
    code_extensions = {'.cpp', '.cc', '.c', '.h', '.hpp', '.inc', '.qml', '.qrc'}
    inputs = [REPO / 'CMakeLists.txt', REPO / 'client/src/CMakeLists.txt',
              REPO / 'client/core/CMakeLists.txt',
              *sorted((REPO / 'client/cmake').rglob('*.cmake')),
              *sorted((REPO / 'third_party/qrcodegen').glob('*')),
              *sorted(path for path in (REPO / 'third_party/tlottie').rglob('*')
                      if path.suffix in {'.rs', '.h'} or path.name == 'UPSTREAM.json'),
              *sorted(path for path in (REPO / 'third_party/ffmpeg').rglob('*')
                      if path.suffix == '.h' or path.name == 'UPSTREAM.json'),
              REPO / 'scripts/validate_desktop_prepared_archive.py',
              REPO / 'client/src/app_desktop/native_media_layout_cases.json',
              *sorted(path for path in (REPO / 'client/src').rglob('*') if path.suffix in code_extensions),
              *sorted((REPO / 'client/src/animation/tests/fixtures').rglob('*')),
              *sorted((REPO / 'client/src/app_desktop/assets').rglob('*'))]
    inputs = sorted({path for path in inputs if path.is_file()})
    stale = [str(path.relative_to(REPO)) for path in inputs if path.stat().st_mtime_ns > args.binary.stat().st_mtime_ns]
    if stale:
        print('[FAIL] preview binary predates source inputs: ' + ', '.join(stale))
        return 1
    source_before = {str(path.relative_to(REPO)): digest(path) for path in inputs}
    binary_before = digest(args.binary)
    runner_before = digest(Path(__file__))
    args.output_dir.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    fixture_before = digest(args.video_fixture) if args.video_fixture else None
    fixture_record = {'path': str(args.video_fixture.resolve()), 'sha256': fixture_before} if args.video_fixture else None
    cover_fixture_before = digest(args.cover_video_fixture) if args.cover_video_fixture else None
    cover_fixture_record = {'path': str(args.cover_video_fixture.resolve()), 'sha256': cover_fixture_before} if args.cover_video_fixture else None
    env.pop('TELEGRAM_DESKTOP_UI_VIDEO_COVER_FIXTURE', None)
    if args.cover_video_fixture:
        env['TELEGRAM_DESKTOP_UI_VIDEO_COVER_FIXTURE'] = str(args.cover_video_fixture.resolve())
    env.pop('TELEGRAM_DESKTOP_UI_VIDEO_FIXTURE', None)
    if args.video_fixture:
        env['TELEGRAM_DESKTOP_UI_VIDEO_FIXTURE'] = str(args.video_fixture.resolve())
    env.update(QT_QPA_PLATFORM=args.platform, QT_QPA_FONTDIR='C:/Windows/Fonts', QT_SCALE_FACTOR=format(args.scale_factor, '.6g'), TELEGRAM_LIKE_THEME=args.theme)
    qt_bin = args.qt_bin or Path('C:/Qt/6.11.0/msvc2022_64/bin')
    if qt_bin.is_dir():
        env['PATH'] = str(qt_bin) + os.pathsep + env.get('PATH', '')
        env['QT_QPA_PLATFORM_PLUGIN_PATH'] = str(qt_bin.parent / 'plugins/platforms')
        if args.qt_bin:
            env["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
            env["QML_IMPORT_PATH"] = str(qt_bin.parent / "qml")
    drop_archive_validation = None
    with tempfile.TemporaryDirectory(prefix='desktop-preview-ui-') as temporary:
        mode = '--ui-preview-quotes-smoke' if args.quotes else '--ui-preview-polls-smoke' if args.polls else '--ui-preview-gifts-smoke' if args.gifts else '--ui-preview-format-smoke' if args.format else '--ui-preview-mime-smoke' if args.mime else '--ui-preview-covers-smoke' if args.covers else '--ui-preview-security-smoke' if args.security else '--ui-preview-files-smoke' if args.files else '--ui-preview-stash-smoke' if args.stash else '--ui-preview-timeline-smoke' if args.timeline else '--ui-preview-shortcuts-smoke' if args.shortcuts else '--ui-preview-tray-smoke' if args.tray else '--ui-preview-boost-smoke' if args.boost else '--ui-preview-checklist-smoke' if args.checklist else '--ui-preview-manage-smoke' if args.manage else '--ui-preview-sharing-smoke' if args.sharing else '--ui-preview-notifications-smoke' if args.notifications else '--ui-preview-menus-smoke' if args.menus else '--ui-preview-calls-smoke' if args.calls else '--ui-preview-colors-smoke' if args.colors else '--ui-preview-proxy-smoke' if args.proxy else '--ui-preview-login-smoke' if args.login else '--ui-preview-profile-smoke' if args.profile else '--ui-preview-contacts-smoke' if args.contacts else '--ui-preview-typing-smoke' if args.typing else '--ui-preview-power-smoke' if args.power else '--ui-preview-media-smoke' if args.media else '--ui-preview-birthday-smoke' if args.birthday else '--ui-preview-group-smoke' if args.group else '--ui-preview-photo-smoke' if args.photo else '--ui-preview-language-smoke' if args.language else '--ui-preview-channel-smoke' if args.channel else '--ui-preview-smoke'
        marker = 'desktop preview quotes frontend smoke ok' if args.quotes else 'desktop preview polls frontend smoke ok' if args.polls else 'desktop preview gifts frontend smoke ok' if args.gifts else 'desktop preview format frontend smoke ok' if args.format else 'desktop preview mime frontend smoke ok' if args.mime else 'desktop preview covers frontend smoke ok' if args.covers else 'desktop preview security frontend smoke ok' if args.security else 'desktop preview files frontend smoke ok' if args.files else 'desktop preview stash frontend smoke ok' if args.stash else 'desktop preview timeline frontend smoke ok' if args.timeline else 'desktop preview shortcuts frontend smoke ok' if args.shortcuts else 'desktop preview tray frontend smoke ok' if args.tray else 'desktop preview boost frontend smoke ok' if args.boost else 'desktop preview checklist frontend smoke ok' if args.checklist else 'desktop preview management frontend smoke ok' if args.manage else 'desktop preview sharing frontend smoke ok' if args.sharing else 'desktop preview notifications frontend smoke ok' if args.notifications else 'desktop preview menus frontend smoke ok' if args.menus else 'desktop preview calls frontend smoke ok' if args.calls else 'desktop preview colors frontend smoke ok' if args.colors else 'desktop preview proxy frontend smoke ok' if args.proxy else 'desktop preview login frontend smoke ok' if args.login else 'desktop preview profile frontend smoke ok' if args.profile else 'desktop preview contacts frontend smoke ok' if args.contacts else 'desktop preview typing frontend smoke ok' if args.typing else 'desktop preview power frontend smoke ok' if args.power else 'desktop preview media frontend smoke ok' if args.media else 'desktop preview birthday frontend smoke ok' if args.birthday else 'desktop preview group frontend smoke ok' if args.group else 'desktop preview photo frontend smoke ok' if args.photo else 'desktop preview language frontend smoke ok' if args.language else 'desktop preview channel frontend smoke ok' if args.channel else 'desktop preview frontend smoke ok'
        command = [str(args.binary.resolve()), mode, '--cache-file', '', '--smoke-save-dir', temporary]
        started = time.monotonic()
        try:
            result = subprocess.run(command, cwd=REPO, env=env, text=True, encoding='utf-8', errors='replace',
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=args.timeout)
        except subprocess.TimeoutExpired as error:
            output = error.stdout or b''
            output = output.decode('utf-8', errors='replace') if isinstance(output, bytes) else output
            (args.output_dir / 'interaction.log').write_text(output, encoding='utf-8', newline='\n')
            (args.output_dir / 'run-result.json').write_text(json.dumps({'result': 'TIMEOUT', 'seconds': time.monotonic()-started, 'timeout_seconds': args.timeout, 'binary_sha256': binary_before, 'runner_sha256': runner_before, 'video_fixture': fixture_record, 'cover_video_fixture': cover_fixture_record, 'pixel_parity_accepted': False}, indent=2)+'\n', encoding='utf-8')
            print(output)
            print('[FAIL] native preview interaction timed out; no UI acceptance')
            if (Path(temporary) / "drop-archives").exists():
                shutil.copytree(Path(temporary) / "drop-archives", args.output_dir / "drop-archives", dirs_exist_ok=True)
            preserve_failed_capture(temporary, args.output_dir, 'TIMEOUT')
            return 1
        print(result.stdout, end='')
        if (Path(temporary) / "drop-archives").exists():
            shutil.copytree(Path(temporary) / "drop-archives", args.output_dir / "drop-archives", dirs_exist_ok=True)
        qt_match = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", result.stdout)
        qt_versions = {"compiled": qt_match.group(1), "runtime": qt_match.group(2)} if qt_match else None
        qt_verified = not args.expected_qt_version or bool(qt_match and qt_match.group(1) == qt_match.group(2) == args.expected_qt_version)
        if not qt_verified:
            print(f"[FAIL] expected compiled/loaded Qt {args.expected_qt_version}, observed {qt_versions}")
        args.output_dir.mkdir(parents=True, exist_ok=True)
        (args.output_dir / 'interaction.log').write_text(result.stdout, encoding='utf-8', newline='\n')
        coherent = digest(args.binary)==binary_before and digest(Path(__file__))==runner_before and all(digest(REPO / name)==value for name,value in source_before.items())
        coherent = coherent and (not args.video_fixture or digest(args.video_fixture)==fixture_before)
        coherent = coherent and (not args.cover_video_fixture or digest(args.cover_video_fixture)==cover_fixture_before)
        actual_platform = next((line[len('[qt-platform] '):].strip() for line in result.stdout.splitlines() if line.startswith('[qt-platform] ')), None)
        passed = not result.returncode and marker in result.stdout and coherent and actual_platform == args.platform and qt_verified
        passed = passed and (not args.video_fixture or 'video-fixture lifecycle ok' in result.stdout)
        passed = passed and (not args.cover_video_fixture or 'external-video-cover lifecycle ok' in result.stdout)
        archive_validation = None
        archive_expected = (mode == '--ui-preview-files-smoke'
                            or '[ok ] native archive title/context/' in result.stdout)
        if passed and archive_expected:
            try:
                if mode == '--ui-preview-files-smoke' and not (Path(temporary) / 'folder-archive-fixtures.json').is_file():
                    raise ValueError('Mandatory folder-drop archive fixture missing')
                archive_validation = verify_archive_fixtures(Path(temporary))
                print('[ok] independent ZIP/CRC/content parser:', archive_validation)
            except Exception as error:
                print(f'[FAIL] actual Qt archive verification: {error}')
                passed = False
        if passed and (mode in ('--ui-preview-mime-smoke', '--ui-preview-files-smoke')
                       or 'drop-archive lifecycle ok' in result.stdout):
            try:
                if 'drop-archive lifecycle ok' not in result.stdout:
                    raise ValueError('Mandatory actual modifier-drop lifecycle missing')
                drop_archive_validation = verify_archive_fixtures(Path(temporary) / 'drop-archives')
                print('[ok] independent actual dropped ZIP parser:', drop_archive_validation)
            except Exception as error:
                print(f'[FAIL] actual dropped ZIP verification: {error}')
                passed = False
        elapsed = time.monotonic()-started
        (args.output_dir / 'run-result.json').write_text(json.dumps({'result': 'PASS' if passed else 'FAIL', 'seconds': elapsed, 'timeout_seconds': args.timeout, 'returncode': result.returncode, 'source_coherent': coherent, 'qt_versions': qt_versions, 'expected_qt_version': args.expected_qt_version, 'qt_bin': str(qt_bin.resolve()) if qt_bin.is_dir() else None, 'qt_platform': actual_platform, 'requested_qt_platform': args.platform, 'binary_sha256': binary_before, 'runner_sha256': runner_before, 'video_fixture': fixture_record, 'cover_video_fixture': cover_fixture_record, 'pixel_parity_accepted': False}, indent=2)+'\n', encoding='utf-8')
        if not passed:
            preserve_failed_capture(temporary, args.output_dir, 'FAIL')
            if actual_platform != args.platform:
                print(f'[FAIL] requested Qt platform {args.platform}, runtime reported {actual_platform}')
            if not coherent:
                print('[FAIL] source, binary or runner changed during capture')
            return 1
        for pattern in ("invite-qr-*.txt", "profile-qr-*.txt", "*.zip", "archive-fixtures.json", "folder-archive-fixtures.json"):
            for payload in Path(temporary).glob(pattern):
                shutil.copy2(payload, args.output_dir / payload.name)
        images = {}
        for picture in Path(temporary).glob('*.png'):
            shutil.copy2(picture, args.output_dir / picture.name)
            pixels = picture.read_bytes()
            images[picture.name] = {'sha256': digest(picture), 'bytes': len(pixels),
                                    'pixel_size': [int.from_bytes(pixels[16:20], 'big'), int.from_bytes(pixels[20:24], 'big')]}
        manifest = {'validation_type': 'mock-only; actual Qt product controllers, in-memory provider',
                    'binary': str(args.binary.resolve()), 'binary_sha256': binary_before,
                    'source_sha256': source_before, 'runner_sha256': runner_before, 'duration_seconds': elapsed,
                    'settings_isolated': True, 'production_provider_used': False, 'capture_hardware_used': False,
                    'video_decoder_hardware': 'runtime selected; not independently verified',
                    'video_fixture': fixture_record, 'cover_video_fixture': cover_fixture_record,
                    'archive_validation': archive_validation, 'drop_archive_validation': drop_archive_validation,
                    'qt_versions': qt_versions, 'expected_qt_version': args.expected_qt_version, 'qt_bin': str(qt_bin.resolve()) if qt_bin.is_dir() else None, 'qt_platform': actual_platform, 'requested_qt_platform': args.platform, 'scale_factor': args.scale_factor, 'theme': args.theme, 'mode': mode,
                    'pixel_parity_accepted': False, 'screenshots': images}
        (args.output_dir / 'interaction-manifest.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    print('[ok ] isolated native preview frontend; no production provider or account data used')
    return 0

if __name__ == '__main__':
    raise SystemExit(main())
