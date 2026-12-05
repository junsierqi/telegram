"""Copy the original pinned GroupInfoBox Auto-Delete menu masks."""
from __future__ import annotations
import argparse
import hashlib
import io
import json
from pathlib import Path
import subprocess
from PIL import Image

if __package__:
    from .desktop_asset_paths import desktop_asset_path
else:
    from desktop_asset_paths import desktop_asset_path

ROOT = Path(__file__).resolve().parents[1]
TARGET = ROOT / 'client/src/app_desktop/assets/native'
COMMIT = '690d9209eebef6b2d4efc1778b2a100b9fa6d55f'

def digest(data):
    return hashlib.sha256(data).hexdigest()

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference-root', required=True, type=Path)
    parser.add_argument('--verify-only', action='store_true')
    args = parser.parse_args()
    assert subprocess.check_output(['git', '-C', str(args.reference_root), 'rev-parse', 'HEAD'], text=True).strip() == COMMIT
    manifest = json.loads((desktop_asset_path(TARGET, 'manifest.json')).read_text(encoding='utf-8'))
    for entry in manifest['assets'] + manifest['support_files']:
        assert digest((desktop_asset_path(TARGET, entry['path'])).read_bytes()) == entry['sha256'], entry['path']
    prepared, records = {}, []
    for scale in (1, 2, 3):
        suffix = '' if scale == 1 else f'@{scale}x'
        path = f'icons/menu/auto_delete{suffix}.png'
        source = 'Telegram/Resources/' + path
        data = subprocess.check_output(['git', '-C', str(args.reference_root), 'show', COMMIT + ':' + source])
        image = Image.open(io.BytesIO(data))
        assert image.size == (24 * scale, 24 * scale)
        prepared[path] = data
        url = f'https://raw.githubusercontent.com/telegramdesktop/tdesktop/{COMMIT}/{source}'
        records.append(dict(path=path, sha256=digest(data), bytes=len(data), source=source,
                            source_url=url, source_evidence='GroupInfoBox/menuIconTTL: ' + url,
                            id=f'A-native-group-auto-delete-{scale}x', type='icon-mask', required=True,
                            license='Upstream Telegram Desktop resource bundle; see NOTICE.md', status='reused',
                            handling_decision='Copy original mask bytes and dimensions unchanged.',
                            implementation_target='client/src/app_desktop/assets/native/' + path))
    paths = set(prepared)
    original = [entry for entry in manifest['assets'] if entry['path'] not in paths]
    index = next(i for i, entry in enumerate(original) if entry['path'].startswith('contact/'))
    manifest['assets'] = original[:index] + records + original[index:]
    manifest['asset_count'] = len(manifest['assets'])
    assert len({entry['path'] for entry in manifest['assets']}) == manifest['asset_count'] == 788
    icons = json.loads((desktop_asset_path(TARGET, 'icon-map.json')).read_text(encoding='utf-8'))
    icons['auto_delete'] = 'menu/auto_delete'
    prepared['icon-map.json'] = (json.dumps(icons, indent=2) + '\n').encode()
    for entry in manifest['support_files']:
        if entry['path'] in prepared:
            entry['sha256'] = digest(prepared[entry['path']])
    prepared['manifest.json'] = (json.dumps(manifest, indent=2) + '\n').encode()
    if args.verify_only:
        for path, data in prepared.items():
            assert (desktop_asset_path(TARGET, path)).read_bytes() == data, path
        print('Verified676 assets/22support; original GroupInfoBox auto-delete masks at1x/2x/3x; no files changed')
    else:
        for path, data in prepared.items():
            destination = desktop_asset_path(TARGET, path)
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(data)
        print('Imported3original GroupInfoBox auto-delete masks;788 assets/22support')
    return 0

if __name__ == '__main__':
    raise SystemExit(main())
