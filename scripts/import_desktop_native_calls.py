"""Import the pinned, unmodified call-history and call-picker icon masks."""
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
    for name, side in (('calls/call_arrow_in', 16), ('calls/call_arrow_out', 16),
                       ('info/edit/group_manage_links', 24), ('info/info_media_video', 32)):
        for scale in (1, 2, 3):
            suffix = '' if scale == 1 else f'@{scale}x'
            source = f'Telegram/Resources/icons/{name}{suffix}.png'
            data = subprocess.check_output(['git', '-C', str(args.reference_root), 'show', TD + ':' + source])
            image = Image.open(io.BytesIO(data))
            assert image.size == (side * scale, side * scale)
            path = f'icons/{name}{suffix}.png'
            prepared[path] = data
            records.append(dict(path=path, sha256=digest(data), bytes=len(data), source=source,
                                source_url=f'https://raw.githubusercontent.com/telegramdesktop/tdesktop/{TD}/{source}',
                                source_sha256=digest(data), pixel_size=list(image.size), scale=scale,
                                rgba_sha256=digest(image.convert('RGBA').tobytes()),
                                id=f'A-native-{name.replace("/", "-")}-{scale}x', type='icon-mask', required=True,
                                license='Upstream Telegram Desktop resource bundle; see NOTICE.md and upstream LEGAL',
                                source_evidence=f'Telegram Desktop {TD} calls.style / boxes.style', status='reused',
                                handling_decision=f'Original PNG bytes and {side}px canvas unchanged.',
                                implementation_target='client/src/app_desktop/assets/native/' + path))
    positions = [i for i, entry in enumerate(manifest['assets']) if entry['path'] in prepared]
    insertion = min(positions, default=len(manifest['assets']))
    retained = [entry for entry in manifest['assets'] if entry['path'] not in prepared]
    manifest['assets'] = retained[:insertion] + records + retained[insertion:]
    manifest['asset_count'] = len(manifest['assets'])
    assert len({entry['path'] for entry in manifest['assets']}) == manifest['asset_count'] == 788
    icons = json.loads((desktop_asset_path(TARGET, 'icon-map.json')).read_text(encoding='utf-8'))
    icons.update(call_arrow_in='calls/call_arrow_in', call_arrow_out='calls/call_arrow_out',
                 call_create_link='info/edit/group_manage_links', call_picker_video='info/info_media_video',
                 call_show_in_chat='menu/show_in_chat')
    prepared['icon-map.json'] = (json.dumps(icons, indent=2) + '\n').encode()
    notice = (desktop_asset_path(TARGET, 'NOTICE.md')).read_text(encoding='utf-8')
    if '## Call history and picker masks' not in notice:
        notice += (f'\n## Call history and picker masks\n\nOriginal call arrows, group_manage_links and info_media_video PNG masks from Telegram Desktop {TD}\n'
                   'are preserved byte-for-byte at1x/2x/3x, retaining16px/24px/32px logical canvases.\n'
                   'No redraw, resampling or license changes. Run scripts/import_desktop_native_calls.py with the pinned checkout.\n')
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
    print(('Verified' if args.verify_only else 'Imported') + '788 assets/22support;12original call-history/picker masks')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
