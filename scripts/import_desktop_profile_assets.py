"""Import original profile footer and avatar masks with pinned provenance."""
from pathlib import Path
import argparse
import hashlib
import json
import subprocess

ROOT = Path(__file__).resolve().parents[1]
PIN = 'bf4f714036f21c750d535dab199c811b3f9bfdd4'
TARGET = ROOT / 'client/src/app_desktop/assets/application/profile'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference-root', type=Path, required=True)
    parser.add_argument('--verify-only', action='store_true')
    args = parser.parse_args()
    git = ['git', '-C', str(args.reference_root)]
    assert subprocess.check_output(git + ['rev-parse', 'HEAD'], text=True).strip() == PIN
    payload, assets = {}, []
    for icon in ('leave', 'report', 'upload'):
        for scale in (1, 2, 3):
            suffix = '' if scale == 1 else f'@{scale}x'
            source = (f'Telegram/Resources/icons/upload_chat_photo{suffix}.png' if icon == 'upload'
                      else f'Telegram/Resources/icons/info/info_{icon}{suffix}.png')
            data = subprocess.check_output(git + ['show', f'{PIN}:{source}'])
            assert (args.reference_root / source).read_bytes() == data, source
            name = icon + suffix + '.png'
            payload[name] = data
            assets.append(dict(path=name, upstream_path=source, sha256=hashlib.sha256(data).hexdigest(),
                               bytes=len(data), license='GPL-3.0-or-later', status='reused'))
    payload['manifest.json'] = (json.dumps(dict(upstream_commit=PIN, assets=assets), indent=2) + '\n').encode()
    payload['NOTICE.md'] = (f'# Profile footer and avatar resources\n\nOriginal Telegram Desktop commit {PIN}.\n'
        'Nine unchanged grayscale masks, copyright their Telegram Desktop authors.\n'
        'License: GPL-3.0-or-later; see https://github.com/telegramdesktop/tdesktop/blob/' + PIN + '/LEGAL.\n').encode()
    if args.verify_only:
        assert {p.name for p in TARGET.iterdir() if p.is_file()} == set(payload)
        for name, data in payload.items():
            assert (TARGET / name).read_bytes() == data, name
    else:
        TARGET.mkdir(parents=True, exist_ok=True)
        for name, data in payload.items():
            (TARGET / name).write_bytes(data)
    print('Verified nine original profile masks and pinned provenance.' if args.verify_only
          else 'Imported nine original profile masks with pinned provenance.')


if __name__ == '__main__':
    main()
