"""Import pinned photo-editor masks and exact codegen horizontal flips."""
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
CG = 'bed44322dcf4a8e3047873a9d0085f5a968f3dfa'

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
    # codegen/style/parsed_file.cpp: image.mirrored(true, false).
    variants = [('rotate', False), ('flip', False), ('paint', False),
                ('undo', False), ('rotate', True), ('undo', True)]
    for name, flipped in variants:
        for scale in (1, 2, 3):
            suffix = '' if scale == 1 else f'@{scale}x'
            source = f'Telegram/Resources/icons/photo_editor/{name}{suffix}.png'
            original = subprocess.check_output(['git', '-C', str(args.reference_root), 'show', TD + ':' + source])
            image = Image.open(io.BytesIO(original))
            assert image.size == (32 * scale, 32 * scale)
            stem = name + ('-flip_horizontal' if flipped else '')
            path = f'icons/photo_editor/{stem}{suffix}.png'
            if flipped:
                image = image.transpose(Image.Transpose.FLIP_LEFT_RIGHT)
                output = io.BytesIO()
                image.save(output, format='PNG')
                data = output.getvalue()
            else:
                data = original
            prepared[path] = data
            url = f'https://raw.githubusercontent.com/telegramdesktop/tdesktop/{TD}/{source}'
            records.append(dict(path=path, sha256=digest(data), bytes=len(data),
                                source=source, source_url=url, source_sha256=digest(original),
                                source_evidence=f'editor.style photo controls; codegen {CG} parsed_file.cpp horizontal flip',
                                id=f'A-native-photo-editor-{stem}-{scale}x', type='icon-mask', required=True,
                                pixel_size=list(image.size), scale=scale,
                                rgba_sha256=digest(image.convert('RGBA').tobytes()),
                                license='Upstream Telegram Desktop resource bundle; see NOTICE.md',
                                status='derived' if flipped else 'reused',
                                handling_decision='Exact horizontal pixel reflection, unchanged canvas.' if flipped else 'Original PNG bytes and32px logical canvas unchanged.',
                                implementation_target='client/src/app_desktop/assets/native/' + path))
    for name in ('plain', 'framed', 'semi'):
        source = f'Telegram/Resources/icons/menu/text_style_{name}.svg'
        data = subprocess.check_output(['git', '-C', str(args.reference_root), 'show', TD + ':' + source])
        path = f'icons/photo_editor/text_style_{name}.svg'
        prepared[path] = data
        records.append(dict(path=path, sha256=digest(data), bytes=len(data), source=source,
                            source_url=f'https://raw.githubusercontent.com/telegramdesktop/tdesktop/{TD}/{source}',
                            render_logical_size=[22, 22], type='icon', required=True,
                            id=f'A-native-photo-text-style-{name}', status='reused',
                            source_evidence=f'Telegram Desktop {TD} ui/menu_icons.style text style22x22 plus0,2 offset',
                            handling_decision='Original SVG bytes; render22px at each DPR, caller retains source0,2 menu offset.',
                            implementation_target='client/src/app_desktop/assets/native/' + path))
    original_records = [entry for entry in manifest['assets'] if entry['path'] not in prepared]
    index = next(i for i, entry in enumerate(original_records) if entry['path'].startswith('icons/menu/auto_delete'))
    manifest['assets'] = original_records[:index] + records + original_records[index:]
    manifest['asset_count'] = len(manifest['assets'])
    assert len({entry['path'] for entry in manifest['assets']}) == manifest['asset_count'] == 788
    icons = json.loads((desktop_asset_path(TARGET, 'icon-map.json')).read_text(encoding='utf-8'))
    icons.update(photo_rotate='photo_editor/rotate-flip_horizontal', photo_flip='photo_editor/flip',
                 photo_paint='photo_editor/paint', photo_undo='photo_editor/undo',
                 photo_redo='photo_editor/undo-flip_horizontal')
    icons.update({f'photo_text_{name}': f'photo_editor/text_style_{name}.svg' for name in ('plain', 'framed', 'semi')})
    prepared['icon-map.json'] = (json.dumps(icons, indent=2) + '\n').encode()
    notice = (desktop_asset_path(TARGET, 'NOTICE.md')).read_text(encoding='utf-8')
    if '## Photo editor control masks' not in notice:
        notice += ('\n## Photo editor control masks\n\n'
                   f'Original32px rotate, flip, paint and undo PNGs are copied from Telegram Desktop {TD}\n'
                   'at1x/2x/3x without changing their bytes or dimensions. Horizontal rotate/redo variants\n'
                   f'follow codegen {CG} codegen/style/parsed_file.cpp:\n'
                   '`image.mirrored(true, false)`. Their RGBA pixel hashes and original source hashes\n'
                   'are recorded in manifest.json. No icon is redrawn or AI-generated.\n')
    prepared['NOTICE.md'] = notice.encode()
    if '## Photo text style icons' not in notice:
        notice += (f'\n## Photo text style icons\n\nThree original menu text_style SVGs from Telegram Desktop {TD}\n'
                   'are preserved byte-for-byte. ui/menu_icons.style requests22x22 rendering and0,2 menu offset.\n')
        prepared['NOTICE.md'] = notice.encode()
    for entry in manifest['support_files']:
        if entry['path'] in prepared:
            entry['sha256'] = digest(prepared[entry['path']])
    prepared['manifest.json'] = (json.dumps(manifest, indent=2) + '\n').encode()
    if args.verify_only:
        for path, data in prepared.items():
            assert (desktop_asset_path(TARGET, path)).read_bytes() == data, path
        print('Verified676 assets/22support;18photo-editor masks and3original text-style SVGs including exact horizontal variants; no files changed')
    else:
        for path, data in prepared.items():
            destination = desktop_asset_path(TARGET, path)
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(data)
        print('Imported18photo-editor masks and3original text-style SVGs;788 assets/22support')
    return 0

if __name__ == '__main__':
    raise SystemExit(main())
