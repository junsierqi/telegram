"""Copy the pinned photo viewer navigation and Windows title masks verbatim."""
from __future__ import annotations
import argparse, hashlib, io, json, subprocess
from pathlib import Path
from PIL import Image

if __package__:
    from .desktop_asset_paths import desktop_asset_path
else:
    from desktop_asset_paths import desktop_asset_path

ROOT = Path(__file__).resolve().parents[1]
TARGET = ROOT / 'client/src/app_desktop/assets/native'
TD = '690d9209eebef6b2d4efc1778b2a100b9fa6d55f'
FAMILIES = {
    'viewer_shadow_top': ('mediaview/shadow_top', (150, 40)),
    'viewer_shadow_bottom': ('mediaview/shadow_bottom', (1, 70)),
    'viewer_next': ('mediaview/next', (24, 24)),
    'viewer_next_shadow': ('mediaview/next_shadow', (24, 24)),
    'viewer_save': ('mediaview/download', (24, 24)),
    'viewer_save_locked': ('mediaview/download_locked', (24, 24)),
    'viewer_rotate': ('mediaview/rotate', (24, 24)),
    'viewer_share': ('mediaview/viewer_share', (24, 24)),
    **{f'viewer_title_{action}{suffix}':
       (f'mediaview/title_viewer_{kind}_{action}', (44, 32))
       for action in ('close', 'minimize', 'maximize', 'restore')
       for suffix, kind in (('', 'button'), ('_shadow', 'shadow'))},
}

def digest(data):
    return hashlib.sha256(data).hexdigest()

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference-root', type=Path, required=True)
    parser.add_argument('--verify-only', action='store_true')
    args = parser.parse_args()
    assert subprocess.check_output(['git', '-C', str(args.reference_root),
        'rev-parse', 'HEAD'], text=True).strip() == TD
    manifest = json.loads((desktop_asset_path(TARGET, 'manifest.json')).read_text())
    for item in manifest['assets'] + manifest['support_files']:
        assert digest((desktop_asset_path(TARGET, item['path'])).read_bytes()) == item['sha256'], item['path']
    prepared, records = {}, []
    icons = json.loads((desktop_asset_path(TARGET, 'icon-map.json')).read_text())
    for key, (name, size) in FAMILIES.items():
        icons[key] = name
        for scale in (1, 2, 3):
            suffix = '' if scale == 1 else f'@{scale}x'
            path = f'icons/{name}{suffix}.png'
            source = 'Telegram/Resources/' + path
            data = subprocess.check_output(['git', '-C', str(args.reference_root),
                'show', TD + ':' + source])
            image = Image.open(io.BytesIO(data))
            assert image.size == tuple(value * scale for value in size), source
            prepared[path] = data
            records.append(dict(path=path, sha256=digest(data), bytes=len(data),
                source=source, source_url=f'https://raw.githubusercontent.com/telegramdesktop/tdesktop/{TD}/{source}',
                source_sha256=digest(data), pixel_size=list(image.size), scale=scale,
                id=f'A-native-{key}-{scale}x', type='icon-mask', required=True,
                status='reused', license='Upstream Telegram Desktop resource bundle; see NOTICE.md',
                source_evidence='media/view/media_view.style navigation24px, title44x32px; original shadow layers retained.',
                handling_decision='Original PNG bytes/canvas/alpha unchanged; left navigation mirrors the original right mask at paint time.',
                implementation_target='client/src/app_desktop/assets/native/' + path))
    owned = set(prepared)
    first = next((i for i, item in enumerate(manifest['assets']) if item['path'] in owned), len(manifest['assets']))
    insert = sum(item['path'] not in owned for item in manifest['assets'][:first])
    existing = [item for item in manifest['assets'] if item['path'] not in owned]
    manifest['assets'] = existing[:insert] + records + existing[insert:]
    manifest['asset_count'] = len(manifest['assets'])
    assert len(records) == 48 and len({item['path'] for item in manifest['assets']}) == manifest['asset_count'] == 788
    prepared['icon-map.json'] = (json.dumps(icons, indent=2) + '\n').encode()
    notice = (desktop_asset_path(TARGET, 'NOTICE.md')).read_text()
    if '## Photo viewer masks' not in notice:
        notice += f'\n## Photo viewer masks\n\nOriginal Telegram Desktop {TD} media/view/media_view.style navigation and Windows title masks retain their24px and44x32px canvases and complete PNG bytes at1x/2x/3x, including original shadow layers. See upstream GPL license above.\n'
    prepared['NOTICE.md'] = notice.encode()
    for item in manifest['support_files']:
        if item['path'] in prepared:
            item['sha256'] = digest(prepared[item['path']])
    prepared['manifest.json'] = (json.dumps(manifest, indent=2) + '\n').encode()
    if args.verify_only:
        for path, data in prepared.items():
            assert (desktop_asset_path(TARGET, path)).read_bytes() == data, path
        print('Verified788 assets/22support;48 original photo viewer masks')
    else:
        for path, data in prepared.items():
            destination = desktop_asset_path(TARGET, path)
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(data)
        print('Imported48 original photo viewer masks;788 assets/22support')
    return 0

if __name__ == '__main__':
    raise SystemExit(main())
