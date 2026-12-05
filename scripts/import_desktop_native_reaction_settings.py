"""Import the pinned, unmodified reaction-settings control icon masks."""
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
TD = '690d9209eebef6b2d4efc1778b2a100b9fa6d55f'


def digest(data):
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference-root', required=True, type=Path)
    parser.add_argument('--verify-only', action='store_true')
    args = parser.parse_args()
    assert subprocess.check_output(['git', '-C', str(args.reference_root), 'rev-parse', 'HEAD'], text=True).strip() == TD
    manifest = json.loads((desktop_asset_path(TARGET, 'manifest.json')).read_text(encoding='utf-8'))
    for entry in manifest['assets'] + manifest['support_files']:
        assert digest((desktop_asset_path(TARGET, entry['path'])).read_bytes()) == entry['sha256'], entry['path']
    prepared, records = {}, []
    for name, side in (('player/player_check', (24,24)),('chat/reactions_bubble',(21,18)),('chat/reactions_bubble_shadow',(21,18))):
        for scale in (1, 2, 3):
            suffix = '' if scale == 1 else f'@{scale}x'
            source = f'Telegram/Resources/icons/{name}{suffix}.png'
            data = subprocess.check_output(['git', '-C', str(args.reference_root), 'show', TD + ':' + source])
            image = Image.open(io.BytesIO(data))
            assert image.size == (side[0] * scale, side[1] * scale)
            path = f'icons/{name}{suffix}.png'
            prepared[path] = data
            records.append(dict(path=path, sha256=digest(data), bytes=len(data), source=source,
                                source_url=f'https://raw.githubusercontent.com/telegramdesktop/tdesktop/{TD}/{source}',
                                source_sha256=digest(data), pixel_size=list(image.size), scale=scale,
                                rgba_sha256=digest(image.convert('RGBA').tobytes()),
                                id=f'A-native-{name.replace("/", "-")}-{scale}x', type='icon-mask', required=True,
                                license='Upstream Telegram Desktop resource bundle; see NOTICE.md and upstream LEGAL',
                                source_evidence=f'Telegram Desktop {TD} reactions_settings_box.cpp / settings.style / media_player.style', status='reused',
                                handling_decision=f'Original PNG bytes and {side[0]}px canvas unchanged.' if side[0]==side[1] else f'Original PNG bytes and {side[0]}x{side[1]}px canvas unchanged.',
                                implementation_target='client/src/app_desktop/assets/native/' + path))
    positions = [i for i, entry in enumerate(manifest['assets']) if entry['path'] in prepared]
    insertion = min(positions, default=len(manifest['assets']))
    retained = [entry for entry in manifest['assets'] if entry['path'] not in prepared]
    manifest['assets'] = retained[:insertion] + records + retained[insertion:]
    manifest['asset_count'] = len(manifest['assets'])
    assert len({entry['path'] for entry in manifest['assets']}) == manifest['asset_count'] == 788
    icons = json.loads((desktop_asset_path(TARGET, 'icon-map.json')).read_text(encoding='utf-8'))
    icons.update(favorite_reaction_check='player/player_check',message_reactions_bubble='chat/reactions_bubble',message_reactions_bubble_shadow='chat/reactions_bubble_shadow')
    prepared['icon-map.json'] = (json.dumps(icons, indent=2) + '\n').encode()
    notice = (desktop_asset_path(TARGET, 'NOTICE.md')).read_text(encoding='utf-8')
    if '## Favorite reaction selection mask' not in notice:
        notice += (f'\n## Favorite reaction selection mask\n\nOriginal player_check PNG mask from Telegram Desktop {TD}\n'
                   'is preserved byte-for-byte at1x/2x/3x with its24px canvas. No redraw or resampling.\n'
                   'Run scripts/import_desktop_native_reaction_settings.py with the pinned checkout.\n')
    prepared['NOTICE.md'] = notice.encode()
    for entry in manifest['support_files']:
        if entry['path'] in prepared:
            entry['sha256'] = digest(prepared[entry['path']])
    encoded = (json.dumps(manifest, indent=2) + '\n').encode()
    if args.verify_only:
        for path, data in prepared.items():
            assert (desktop_asset_path(TARGET, path)).read_bytes() == data, path
        assert (desktop_asset_path(TARGET, 'manifest.json')).read_bytes() == encoded
    else:
        for path, data in prepared.items():
            destination = desktop_asset_path(TARGET, path)
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(data)
        (desktop_asset_path(TARGET, 'manifest.json')).write_bytes(encoded)
    print(('Verified' if args.verify_only else 'Imported') + '788 assets/22support;9original reaction-settings/strip masks')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
